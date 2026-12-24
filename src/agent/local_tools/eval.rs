//! 離線重播 Agent 的結構化輸出。案例與結果以 ID 配對，條件沿用 MCP 預檢。
use super::expect::{self, Expect};
use crate::data::json_tools::schema::{self, MatchBudget};
use anyhow::{Context, Result, bail, ensure};
use serde_json::{Map, Value, json};
use std::{
    collections::{BTreeMap, HashSet},
    fs::File,
    io::{self, Read},
};

pub(crate) const ID: &str = "development.output-eval";
pub(crate) const HELP: &str = r#"批次核對 Agent 或模型輸出，不執行推論。request 為 JSON 字串，例如 {"suite":{"expect":[{"pointer":"/n","gte":1}],"cases":[{"id":"A"},{"id":"B","expect":[{"pointer":"/n","equals":2}]}]},"outputs":{"A":{"n":0},"B":{"n":2}},"baseline":{"A":{"n":1},"B":{"n":0}}}。suite.expect 共用條件與個別案例 expect 都要通過，格式沿用 MCP 預檢。1 至 256 個唯一 ID，outputs 少給算失敗。baseline 選填，須完整。summary 統計全套，comparison 列出 regressions、fixes。filter 可為 all、failed、regressed、persistent（兩次皆失敗）或 fixed。reason_counts 為該篩選內的首個失敗原因統計（fixed 使用基準，其餘使用本次），可用 reason 指定原因代碼，例如 missing_output。offset 從 0 起，limit 1 至 32。只回傳案例 ID、結果與首個失敗條件，不含輸出值或預期值。整份上限 64 KiB。"#;
const MAX: usize = 65536;
type Object = Map<String, Value>;

fn fields<'a>(v: &'a Value, allowed: &[&str]) -> Result<&'a Object> {
    let map = v
        .as_object()
        .context("請核對請求、suite 或個別案例的物件格式")?;
    ensure!(
        map.keys().all(|k| allowed.contains(&k.as_str())),
        "請求、suite 或案例含未知欄位"
    );
    Ok(map)
}
fn checks(spec: &Object) -> Result<Vec<Expect<'_>>> {
    match spec.get("expect") {
        None => Ok(vec![]),
        Some(v) => expect::parse(v).map_err(|e| anyhow::anyhow!("expect 無效 {e}")),
    }
}

struct Case<'a> {
    id: &'a str,
    checks: Vec<Expect<'a>>,
}
impl Case<'_> {
    // 共用與個別條件分別編號。僅回傳首個問題，不複製路徑、內容或整份差異。
    fn issue(
        &self,
        outputs: &Object,
        shared: &[Expect<'_>],
        budget: &mut MatchBudget,
    ) -> Result<Option<Value>> {
        let Some(value) = outputs.get(self.id) else {
            return Ok(Some(json!({"reason":"missing_output"})));
        };
        for (scope, rules) in [("suite", shared), ("case", &self.checks)] {
            for (index, rule) in rules.iter().enumerate() {
                if let Some(mut failure) = rule.check(index, value, Some(budget)) {
                    ensure!(
                        failure["reason"] != "schema_limit",
                        "整批規格檢查超出工作量上限，請分批處理"
                    );
                    failure["scope"] = json!(scope);
                    return Ok(Some(failure));
                }
            }
        }
        Ok(None)
    }
}

pub(crate) fn evaluate(raw: &str) -> Result<Value> {
    let input = schema::parse(raw)?;
    let root = fields(
        &input,
        &[
            "suite", "outputs", "baseline", "filter", "reason", "offset", "limit",
        ],
    )?;
    let suite = fields(&input["suite"], &["expect", "cases"])?;
    let shared = checks(suite).context("共用條件無效")?;
    let entries = suite
        .get("cases")
        .and_then(Value::as_array)
        .filter(|a| (1..=256).contains(&a.len()))
        .context("suite.cases 須有 1 至 256 筆")?;
    let total = entries.len();
    let mut cases = Vec::with_capacity(total);
    let mut ids = HashSet::with_capacity(total);
    for (i, entry) in entries.iter().enumerate() {
        let obj = fields(entry, &["id", "expect"])?;
        let id = entry["id"]
            .as_str()
            .filter(|s| {
                !s.is_empty() && s.len() <= 96 && s.trim() == *s && !s.chars().any(char::is_control)
            })
            .with_context(|| {
                format!(
                    "第 {} 筆 ID 須為 1 至 96 位元組的字串，不含控制字元或首尾空白",
                    i + 1
                )
            })?;
        ensure!(ids.insert(id), "第 {} 筆 ID 重複", i + 1);
        let rules = checks(obj).with_context(|| format!("第 {} 筆條件無效", i + 1))?;
        ensure!(
            !rules.is_empty() || !shared.is_empty(),
            "第 {} 筆缺少檢查條件",
            i + 1
        );
        cases.push(Case { id, checks: rules });
    }
    let outputs = |name: &str| -> Result<&Object> {
        let map = input[name]
            .as_object()
            .with_context(|| format!("{name} 須為以 ID 為鍵的物件"))?;
        ensure!(
            map.keys().all(|k| ids.contains(k.as_str())),
            "{name} 含不在測試集內的 ID"
        );
        Ok(map)
    };
    let current = outputs("outputs")?;
    let baseline = root
        .get("baseline")
        .map(|_| outputs("baseline"))
        .transpose()?;
    ensure!(
        baseline.is_none_or(|m| m.len() == total),
        "baseline 須涵蓋全部案例"
    );
    let number = |name: &str, default: usize| -> Result<usize> {
        match root.get(name) {
            None => Ok(default),
            Some(n) => n
                .as_u64()
                .and_then(|i| usize::try_from(i).ok())
                .with_context(|| format!("{name} 須為非負整數")),
        }
    };
    let offset = number("offset", 0)?;
    let limit = number("limit", 16)?;
    ensure!((1..=32).contains(&limit), "limit 須介於 1 至 32");
    let filter = match root.get("filter") {
        None => "all",
        Some(Value::String(s))
            if matches!(
                s.as_str(),
                "all" | "failed" | "regressed" | "fixed" | "persistent"
            ) =>
        {
            s
        }
        _ => bail!("filter 請使用 all、failed、regressed、persistent 或 fixed"),
    };
    ensure!(
        baseline.is_some() || matches!(filter, "all" | "failed"),
        "退步、持續未通過或修復篩選須提供 baseline"
    );

    let reason = root
        .get("reason")
        .map(|v| {
            let code = v.as_str().context("reason 須為失敗原因代碼")?;
            ensure!(
                matches!(
                    code,
                    "missing_output"
                        | "missing"
                        | "unexpected"
                        | "type_mismatch"
                        | "schema_mismatch"
                        | "value_mismatch"
                        | "not_contained"
                        | "not_searchable"
                        | "not_number"
                        | "lower_bound_failed"
                        | "upper_bound_failed"
                        | "no_length"
                        | "length_mismatch"
                        | "not_array"
                        | "empty_array"
                        | "too_many_items"
                ),
                "未知的失敗原因代碼"
            );
            Ok::<_, anyhow::Error>(code)
        })
        .transpose()?;
    let mut reason_counts = BTreeMap::<String, usize>::new();
    let mut budget = MatchBudget::default();
    let (mut passed, mut regressions, mut fixes, mut matched) = (0usize, 0usize, 0usize, 0usize);
    let mut items = Vec::with_capacity(limit);
    for case in cases {
        let issue = case.issue(current, &shared, &mut budget)?;
        let before = baseline
            .map(|m| case.issue(m, &shared, &mut budget))
            .transpose()?;
        let ok = issue.is_none();
        passed += usize::from(ok);
        let status = match (ok, &before) {
            (true, Some(Some(_))) => {
                fixes += 1;
                "fixed"
            }
            (false, Some(None)) => {
                regressions += 1;
                "regressed"
            }
            (true, _) => "passed",
            (false, _) => "failed",
        };
        let selected = match filter {
            "all" => true,
            "failed" => !ok,
            "persistent" => status == "failed",
            _ => filter == status,
        };
        if selected {
            // 先統計所選狀態的全部案例，切換原因或翻頁不改變統計。
            let failure = if filter == "fixed" {
                before.as_ref().and_then(Option::as_ref)
            } else {
                issue.as_ref()
            };
            let code = failure.and_then(|v| v["reason"].as_str());
            if let Some(code) = code {
                if let Some(n) = reason_counts.get_mut(code) {
                    *n += 1;
                } else {
                    reason_counts.insert(code.to_owned(), 1);
                }
            }
            if reason.is_some() && code != reason {
                continue;
            }
            if matched >= offset && items.len() < limit {
                items.push(json!({"id":case.id,"status":status,"issue":issue,"baseline_issue":before.flatten()}));
            }
            matched += 1;
        }
    }
    ensure!(offset <= matched, "offset 超出篩選結果");
    let end = offset + items.len();
    let rate = |count: usize| (count * 10000 + total / 2) / total;
    let comparison = baseline.map(|_| {
        let old = passed + regressions - fixes;
        json!({"baseline_passed":old,"regressions":regressions,"fixes":fixes,
            "baseline_rate_bps":rate(old),"delta_bps":rate(passed) as i32-rate(old) as i32})
    });
    Ok(json!({"valid":passed==total,
        "summary":{"total":total,"passed":passed,"failed":total-passed,"missing_outputs":total-current.len(),"pass_rate_bps":rate(passed)},
        "comparison":comparison,"filter":filter,"reason":reason,"reason_counts":reason_counts,"matched":matched,"offset":offset,
        "next_offset":(end<matched).then_some(end),"items":items}))
}

const USAGE: &str = "agenticos --output-eval [JSON|-] [--fail-on regression|failure]\nagenticos --output-eval --suite 測試集.json --outputs 本次.json [--baseline 基準.json] [--filter 狀態] [--reason 原因代碼] [--offset 起點] [--limit 筆數] [--fail-on regression|failure]";

fn read(source: impl Read) -> Result<String> {
    let mut raw = String::new();
    source.take((MAX + 1) as u64).read_to_string(&mut raw)?;
    ensure!(raw.len() <= MAX, "請求上限為 64 KiB");
    Ok(raw)
}
pub(crate) fn cli(args: &[String]) -> Result<()> {
    let mut args = args.iter().map(String::as_str);
    let (mut mode, mut inline) = (None, None);
    let mut parts = BTreeMap::new();
    while let Some(flag) = args.next() {
        match flag {
            "-h" | "--help" => {
                println!("{USAGE}\n{HELP}");
                return Ok(());
            }
            "--fail-on" if mode.is_none() => {
                mode = args.next();
                ensure!(matches!(mode, Some("regression" | "failure")), "{USAGE}");
            }
            "--filter" | "--reason" | "--offset" | "--limit" => {
                let key = &flag[2..];
                ensure!(inline.is_none() && !parts.contains_key(key), "{USAGE}");
                let value = args.next().context(USAGE)?;
                let raw = if matches!(key, "offset" | "limit") {
                    value
                        .parse::<usize>()
                        .context("分頁值須為非負整數")?
                        .to_string()
                } else {
                    serde_json::to_string(value)?
                };
                parts.insert(key, raw);
            }
            "--suite" | "--outputs" | "--baseline" => {
                let key = &flag[2..];
                ensure!(inline.is_none() && !parts.contains_key(key), "{USAGE}");
                let path = args.next().context(USAGE)?;
                let raw = read(File::open(path).with_context(|| format!("無法開啟 {key} 檔案"))?)?;
                // 先獨立檢查各檔，避免一個檔案的尾端插入其他請求欄位。
                serde_json::from_str::<&serde_json::value::RawValue>(&raw)
                    .map_err(|_| anyhow::anyhow!("{key} 檔案格式無效"))?;
                parts.insert(key, raw);
            }
            s if inline.is_none() && parts.is_empty() && !s.starts_with("--") => inline = Some(s),
            _ => bail!("{USAGE}"),
        }
    }
    let raw = if parts.is_empty() {
        match inline {
            None | Some("-") => read(io::stdin().lock())?,
            Some(s) => s.to_owned(),
        }
    } else {
        ensure!(
            parts.contains_key("suite") && parts.contains_key("outputs"),
            "{USAGE}"
        );
        let fields = parts
            .iter()
            .map(|(k, v)| format!(r#""{k}":{v}"#))
            .collect::<Vec<_>>();
        format!("{{{}}}", fields.join(","))
    };
    let result = evaluate(&raw)?;
    let reject = match mode {
        Some("failure") => result["valid"] != true,
        Some("regression") => {
            result["comparison"]["regressions"]
                .as_u64()
                .context("判定退步須提供 baseline")?
                != 0
        }
        _ => false,
    };
    println!("{result}");
    ensure!(!reject, "回歸測試未達指定條件");
    Ok(())
}
