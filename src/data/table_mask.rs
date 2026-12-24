//! 將表格依具名規則投影後交給下一步。原文、被排除欄名及代號對照表均不寫入處理報告。
use crate::data::table_tools::{self, write_delimited_row};
use anyhow::{Context, Result, bail, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
    borrow::Cow,
    collections::{HashMap, HashSet},
    io::{self, Read},
};

pub(crate) const ID: &str = "office.table-mask";
pub(crate) const HELP: &str = r#"本機欄位遮蔽。request 為 JSON 字串，例如 {"format":"csv","data":"人員,金額,備註\n安,10,內部","columns":[{"name":"人員","action":"alias"},{"name":"金額","action":"keep"}]}。format 可為 csv、tsv、records（物件陣列）、jsonl、json（二維字串陣列）。設 inspect:true 並省略 columns 可只取欄名。執行時按 columns 規則順序輸出，keep 保留，mask 遮蔽，alias 同欄同值用同一代號，drop 或未列出的欄位移除。to 選 csv（預設）或 tsv。text 可交給 table_query。請先在本機處理原文再分享，代號仍可關聯紀錄。"#;
const USAGE: &str = "agenticos --table-mask [JSON|-]\nagenticos --table-mask --inspect 格式 < 原始表格 > 規則.json\nagenticos --table-mask --policy 規則.json < 原始表格 > 結果.csv";
const LIMIT: usize = 65536;
const MAX_COLUMNS: usize = 128;

#[derive(Deserialize, PartialEq, Eq, Copy, Clone)]
#[serde(rename_all = "snake_case")]
enum Action {
    Keep,
    Mask,
    Alias,
    Drop,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Column {
    name: String,
    action: Action,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub(crate) struct Policy {
    format: String,
    #[serde(default = "csv")]
    to: String,
    #[serde(default)]
    columns: Vec<Column>,
}

fn csv() -> String {
    "csv".into()
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    data: String,
    #[serde(default)]
    inspect: bool,
    #[serde(default)]
    preview: bool,
    format: String,
    #[serde(default = "csv")]
    to: String,
    #[serde(default)]
    columns: Vec<Column>,
}

fn validate_name(s: &str) -> bool {
    !s.is_empty()
        && s.trim() == s
        && s.len() <= 128
        && !s
            .chars()
            .any(|c| c.is_control() || matches!(c,'\u{202a}'..='\u{202e}'|'\u{2066}'..='\u{2069}'))
}

fn parse(data: &str, format: &str) -> Result<table_tools::ReadTable> {
    ensure!(
        table_tools::FORMATS.contains(&format),
        "來源格式須為 csv、tsv、json、records 或 jsonl"
    );
    // 不讓 JSON 解碼器把無法解析的原值帶進錯誤訊息。
    let rows = table_tools::ReadTable::parse(data, format).map_err(|e| match format {
        "csv" | "tsv" => e,
        _ => anyhow::anyhow!("請確認 JSON 格式、重複欄名與表格大小"),
    })?;
    let mut seen = HashSet::new();
    ensure!(rows.width() <= MAX_COLUMNS, "表格最多 128 欄");
    for (i, name) in rows.row(0).enumerate() {
        ensure!(
            validate_name(name),
            "第 {} 欄須有 1 至 128 位元組的欄名，請移除首尾空白與控制字元",
            i + 1
        );
        ensure!(seen.insert(name), "第 {} 欄的欄名重複", i + 1);
    }
    ensure!(!rows.contains_nul(), "表格不可含空字元");
    Ok(rows)
}

fn inspect(data: &str, format: &str, to: &str) -> Result<Value> {
    ensure!(matches!(to, "csv" | "tsv"), "輸出格式須為 csv 或 tsv");
    let rows = parse(data, format)?;
    let columns = rows
        .row(0)
        .map(|name| json!({"name":name,"action":"mask"}))
        .collect::<Vec<_>>();
    Ok(json!({"format":format,"to":to,"columns":columns}))
}

// 以文字前綴處理試算表公式起始符。保留單純帶正負號的十進位數。
fn guard(text: &str) -> bool {
    let t =
        text.trim_start_matches(|c: char| c.is_whitespace() || c.is_control() || c == '\u{feff}');
    if t.starts_with(['+', '-']) && table_tools::decimal(t).is_some() {
        return false;
    }
    t.starts_with(['=', '+', '-', '@', '＝', '＋', '－', '＠'])
}

struct Output {
    text: String,
    fields: Vec<String>,
    sample: Vec<Vec<String>>,
    rows: usize,
    removed: usize,
    masked: usize,
    aliases: usize,
    guarded: usize,
}

impl Policy {
    pub(crate) fn validate(&self) -> Result<()> {
        ensure!(
            table_tools::FORMATS.contains(&self.format.as_str()),
            "來源格式須為 csv、tsv、json、records 或 jsonl"
        );
        ensure!(
            matches!(self.to.as_str(), "csv" | "tsv"),
            "輸出格式須為 csv 或 tsv"
        );
        ensure!(
            (1..=MAX_COLUMNS).contains(&self.columns.len()),
            "請指定 1 至 128 筆欄位規則"
        );
        let mut names = HashSet::new();
        for (i, rule) in self.columns.iter().enumerate() {
            ensure!(
                validate_name(&rule.name) && names.insert(&rule.name),
                "第 {} 筆規則欄名無效或重複",
                i + 1
            );
        }
        ensure!(
            self.columns.iter().any(|c| c.action != Action::Drop),
            "至少須輸出一欄"
        );
        Ok(())
    }

    fn run(&self, data: &str, preview: bool) -> Result<Output> {
        self.validate()?;
        let rows = parse(data, &self.format)?;
        let mut selected = Vec::new();
        for (i, rule) in self.columns.iter().enumerate() {
            let index = rows
                .row(0)
                .position(|n| n == rule.name)
                .with_context(|| format!("找不到第 {} 筆規則指定的欄位，請重新讀取欄名", i + 1))?;
            if rule.action != Action::Drop {
                selected.push((index, rule.action));
            }
        }
        let mut output = Output {
            text: String::new(),
            fields: Vec::new(),
            sample: Vec::new(),
            rows: rows.len() - 1,
            removed: rows.width() - selected.len(),
            masked: 0,
            aliases: 0,
            guarded: 0,
        };
        let sep = if self.to == "tsv" { '\t' } else { ',' };
        // 字典借用已解析的儲存格。僅保留一列輸出與選用的預覽，避免再建整張表。
        let mut maps = vec![HashMap::new(); selected.len()];
        // 若來源已有同格式的代號，輸出換一個前綴，避免把原代號當成處理結果。
        let mut used_tags = HashSet::new();
        for &(index, action) in &selected {
            if action == Action::Alias {
                for src in 1..rows.len() {
                    if let Some((tag, _)) = rows.value(src, index).split_once('-') {
                        used_tags.insert(tag);
                    }
                }
            }
        }
        let mut row_tags = Vec::with_capacity(selected.len());
        for (c, (_, action)) in selected.iter().enumerate() {
            let mut tag = format!("ID{}", c + 1);
            if *action == Action::Alias {
                let mut suffix = 0;
                while used_tags.contains(tag.as_str()) {
                    suffix += 1;
                    tag = format!("ID{}_{suffix}", c + 1);
                }
            }
            row_tags.push(tag);
        }
        drop(used_tags);
        let mut row = Vec::with_capacity(selected.len());
        for r in 0..rows.len() {
            row.clear();
            for (c, &(index, action)) in selected.iter().enumerate() {
                let value = rows.value(r, index);
                let cell = if r == 0 || action == Action::Keep || value.is_empty() {
                    if guard(value) {
                        output.guarded += 1;
                        Cow::Owned(format!("'{value}"))
                    } else {
                        Cow::Borrowed(value)
                    }
                } else if action == Action::Mask {
                    output.masked += 1;
                    Cow::Borrowed("•••")
                } else {
                    let map = &mut maps[c];
                    let next = map.len() + 1;
                    let id = map.entry(value).or_insert_with(|| {
                        output.aliases += 1;
                        next
                    });
                    Cow::Owned(format!("{}-{id:03}", row_tags[c]))
                };
                row.push(cell);
            }
            if r == 0 {
                ensure!(
                    row.iter().collect::<HashSet<_>>().len() == row.len(),
                    "加上文字前綴後的欄名重複"
                );
                output.fields = row.iter().map(ToString::to_string).collect()
            } else {
                output.text.push('\n');
                if preview && r <= 12 {
                    output
                        .sample
                        .push(row.iter().map(ToString::to_string).collect());
                }
            }
            write_delimited_row(&mut output.text, sep, row.iter().map(AsRef::as_ref));
            ensure!(
                output.text.len() <= table_tools::MAX_BYTES,
                "遮蔽結果超過 256 KiB，請減少資料列"
            );
        }
        Ok(output)
    }

    pub(crate) fn transform(&self, data: &str) -> Result<String> {
        Ok(self.run(data, false)?.text)
    }
}

pub(crate) fn calculate(raw: &str) -> Result<Value> {
    ensure!(
        raw.len() <= LIMIT,
        "請求超過 64 KiB，較大表格請用 --table-mask --policy"
    );
    let Request {
        data,
        inspect: discovery,
        preview,
        format,
        to,
        columns,
    } = serde_json::from_str(raw)
        .map_err(|_| anyhow::anyhow!("請確認資料格式、欄位名稱及動作，移除重複或多餘參數"))?;
    let policy = Policy {
        format,
        to,
        columns,
    };
    if discovery {
        ensure!(
            policy.columns.is_empty() && !preview,
            "讀取欄名時請勿指定規則或預覽"
        );
        return inspect(&data, &policy.format, &policy.to);
    }
    let out = policy.run(&data, preview)?;
    let mut reply = json!({"format":policy.to,"rows":out.rows,"fields":out.fields,"removed":out.removed,
        "masked":out.masked,"aliases":out.aliases,"guarded":out.guarded,"text":out.text});
    if preview {
        reply["sample"] = json!(out.sample)
    }
    Ok(reply)
}

fn read(input: impl Read, limit: usize) -> Result<String> {
    let mut raw = String::new();
    input.take(limit as u64 + 1).read_to_string(&mut raw)?;
    ensure!(raw.len() <= limit, "輸入超過 {limit} 位元組");
    Ok(raw)
}

pub fn cli(args: &[String]) -> Result<()> {
    match args {
        [s] if s == "--help" || s == "-h" => println!("{USAGE}\n{HELP}"),
        [flag, format] if flag == "--inspect" => {
            let data = read(io::stdin().lock(), table_tools::MAX_BYTES)?;
            println!(
                "{}",
                serde_json::to_string_pretty(&inspect(
                    &data,
                    format,
                    if format == "tsv" { "tsv" } else { "csv" }
                )?)?
            );
        }
        [flag, file] if flag == "--policy" => {
            let raw = read(std::fs::File::open(file)?, LIMIT)?;
            let policy: Policy =
                serde_json::from_str(&raw).map_err(|_| anyhow::anyhow!("請確認規則檔格式"))?;
            let data = read(io::stdin().lock(), table_tools::MAX_BYTES)?;
            println!("{}", policy.transform(&data)?);
        }
        [] | [_] => {
            let raw = match args.first().map(String::as_str) {
                None | Some("-") => read(io::stdin().lock(), LIMIT)?,
                Some(text) => text.to_owned(),
            };
            println!("{}", calculate(&raw)?);
        }
        _ => bail!("{USAGE}"),
    }
    Ok(())
}
