//! 同一批 JSONL 逐筆套用兩份規格，保留行號及診斷，不輸出樣本值。
use super::{Audit, Schema, parse};
use anyhow::{Context, Result, bail, ensure};
use serde_json::{Value, json};
use std::{
    fs::File,
    io::{self, Read},
};

pub(crate) const ID: &str = "development.schema-migration";
pub(crate) const HELP: &str = r#"用同一批 JSONL 比較兩版 JSON Schema 對樣本的影響。request 是 JSON 字串，含 before、after（兩份 output_check 支援的規格）和 samples_jsonl（每行一份 JSON 的字串）。例如 {"before":true,"after":{"type":"integer"},"samples_jsonl":"1\n\"2\""}。filter 可選 all、regressed（新拒絕）、accepted（新通過）、passed（皆通過）、rejected（皆拒絕）。offset 從 0 開始，limit 為 1 至 16。summary 為整批統計，items 回傳原始行號與兩版首個問題。最多 64 KiB。不含樣本值，路徑仍可能有敏感欄名。結論僅適用所給樣本。"#;
const STATES: [&str; 4] = ["passed", "regressed", "accepted", "rejected"];

fn diagnose(audit: &mut Audit, schema: &Schema<'_>, sample: &Value) -> Result<Option<Value>> {
    audit.issues.clear();
    audit.count = 0;
    audit.visit(schema.0, sample, true)?;
    Ok(audit.issues.pop())
}

pub(crate) fn compare(raw: &str) -> Result<Value> {
    let req = parse(raw)?;
    let fields = req.as_object().context("請提供規格與樣本物件")?;
    ensure!(
        fields.keys().all(|k| matches!(
            k.as_str(),
            "before" | "after" | "samples_jsonl" | "filter" | "offset" | "limit"
        )),
        "含未知欄位"
    );
    let before = Schema::new(&req["before"]).context("原規格無效")?;
    let after = Schema::new(&req["after"]).context("新規格無效")?;
    let text = req["samples_jsonl"]
        .as_str()
        .context("samples_jsonl 須為 JSONL 字串")?;
    let filter = match req.get("filter") {
        None => "all",
        Some(v) => v.as_str().context("filter 須為字串")?,
    };
    ensure!(
        filter == "all" || STATES.contains(&filter),
        "不支援此篩選條件"
    );
    let param = |name: &str, default: u64| -> Result<usize> {
        let n = req
            .get(name)
            .map_or(Some(default), Value::as_u64)
            .context("分頁值須為非負整數")?;
        ensure!(n <= 65536, "分頁值超出範圍");
        Ok(n as usize)
    };
    let (offset, limit) = (param("offset", 0)?, param("limit", 12)?);
    ensure!((1..=16).contains(&limit), "每頁限 1 至 16 筆");
    // 兩份規格與所有樣本共用一次驗證額度，只保留當前頁的明細。
    let mut audit = Audit {
        first_only: true,
        ..Audit::default()
    };
    let mut counts = [0usize; 4];
    let mut matched = 0usize;
    let mut items = Vec::new();
    let mut remaining = 11264;
    for (i, line) in text.lines().enumerate() {
        if line.trim_matches([' ', '\t', '\r']).is_empty() {
            continue;
        }
        let sample = parse(line).with_context(|| format!("第 {} 行 JSON 無效", i + 1))?;
        let old = diagnose(&mut audit, &before, &sample)?;
        let new = diagnose(&mut audit, &after, &sample)?;
        let index = 2 * usize::from(old.is_some()) + usize::from(new.is_some());
        let status = STATES[index];
        counts[index] += 1;
        if filter != "all" && status != filter {
            continue;
        }
        matched += 1;
        if matched <= offset || items.len() >= limit || remaining == 0 {
            continue;
        }
        let row = json!({"line":i+1,"status":status,"before":old,"after":new});
        if let Some(size) = crate::tool_result::bounded_json_size(&row, remaining) {
            remaining -= size;
            items.push(row);
        } else {
            // 不略過過長的列，從下一頁繼續。
            remaining = 0;
        }
    }
    let total: usize = counts.iter().sum();
    ensure!(total > 0, "請提供至少一行 JSON 樣本");
    let [passed, regressed, accepted, rejected] = counts;
    let end = offset + items.len();
    Ok(json!({
        "summary":{"total":total,"before_passed":passed+regressed,"after_passed":passed+accepted,
            "regressed":regressed,"accepted":accepted,"passed":passed,"rejected":rejected},
        "filter":filter,"matched":matched,"offset":offset,"next_offset":(end<matched).then_some(end),
        "items":items
    }))
}

fn read(reader: impl Read) -> Result<String> {
    let mut text = String::new();
    reader.take(65537).read_to_string(&mut text)?;
    ensure!(text.len() <= 65536, "檔案或請求上限為 64 KiB");
    Ok(text)
}

pub(crate) fn cli(args: &[String]) -> Result<()> {
    const USAGE: &str = "agenticos --schema-migration [JSON|-] [--fail-on regression|failure|change]\nagenticos --schema-migration --before 舊版.json --after 新版.json --samples 樣本.jsonl [--filter 狀態] [--offset 起點] [--limit 筆數] [--fail-on regression|failure|change]";
    let mut args = args.iter().map(String::as_str);
    let mut parts = serde_json::Map::new();
    let (mut mode, mut inline) = (None, None);
    while let Some(flag) = args.next() {
        match flag {
            "-h" | "--help" => {
                println!("{USAGE}\n{HELP}");
                return Ok(());
            }
            "--fail-on" if mode.is_none() => {
                mode = args.next();
                ensure!(
                    matches!(mode, Some("regression" | "failure" | "change")),
                    "{USAGE}"
                );
            }
            "--before" | "--after" | "--samples" | "--filter" | "--offset" | "--limit"
                if inline.is_none() =>
            {
                let key = if flag == "--samples" {
                    "samples_jsonl"
                } else {
                    &flag[2..]
                };
                ensure!(!parts.contains_key(key), "{USAGE}");
                let arg = args.next().context(USAGE)?;
                let value = match flag {
                    "--filter" => json!(arg),
                    "--offset" | "--limit" => json!(arg.parse::<u64>().context(USAGE)?),
                    "--samples" if arg == "-" => json!(read(io::stdin().lock())?),
                    _ => {
                        let raw = read(
                            File::open(arg).with_context(|| format!("無法開啟 {flag} 檔案"))?,
                        )?;
                        if flag == "--samples" {
                            Value::String(raw)
                        } else {
                            parse(&raw)?
                        }
                    }
                };
                parts.insert(key.into(), value);
            }
            value if inline.is_none() && parts.is_empty() && !value.starts_with("--") => {
                inline = Some(value)
            }
            _ => bail!("{USAGE}"),
        }
    }
    let raw = if parts.is_empty() {
        match inline {
            None | Some("-") => read(io::stdin().lock())?,
            Some(v) => v.to_string(),
        }
    } else {
        ensure!(
            ["before", "after", "samples_jsonl"]
                .iter()
                .all(|k| parts.contains_key(*k)),
            "{USAGE}"
        );
        serde_json::to_string(&parts)?
    };
    let result = compare(&raw)?;
    let summary = &result["summary"];
    let reject = match mode {
        Some("regression") => summary["regressed"] != 0,
        Some("failure") => summary["total"] != summary["after_passed"],
        Some("change") => summary["regressed"] != 0 || summary["accepted"] != 0,
        _ => false,
    };
    println!("{result}");
    ensure!(!reject, "樣本結果未達指定的遷移條件");
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn first_problem_matches_single_checks_on_both_sides() -> Result<()> {
        let before = json!({"type":"array","items":{"required":["a/b~","qty"]}});
        let after = json!({"type":"array","items":{"properties":{"qty":{"minimum":1}}}});
        let values = [
            json!([{"qty":0},{}]),
            json!(null),
            json!([{"qty":5,"a/b~":1}]),
        ];
        let text = values
            .iter()
            .map(Value::to_string)
            .collect::<Vec<_>>()
            .join("\n\n");
        let req = json!({"before":before,"after":after,"samples_jsonl":text});
        let result = compare(&req.to_string())?;
        for (i, value) in values.iter().enumerate() {
            let item = &result["items"][i];
            assert_eq!(item["line"], 2 * i + 1);
            for key in ["before", "after"] {
                let single =
                    super::super::check(&json!({"schema":req[key],"value":value}).to_string())?;
                assert_eq!(item[key], single["issues"][0]);
            }
        }
        Ok(())
    }

    #[test]
    fn filtering_or_paging_does_not_bypass_the_shared_budget() {
        let rule = json!({"enum":(0..64).collect::<Vec<_>>()});
        let req = json!({"before":rule,"after":rule,"samples_jsonl":"-1\n".repeat(2500),
                         "filter":"passed","limit":1});
        assert!(
            compare(&req.to_string())
                .unwrap_err()
                .to_string()
                .contains("分批")
        );
    }
}
