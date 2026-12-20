//! 逐欄檢查原始儲存格。只輸出欄名、統計與資料列號，不帶出儲存格的值。
use super::{MAX_INPUT, date};
use crate::table_tools;
use anyhow::{Result, ensure};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::collections::{HashMap, HashSet};

pub(crate) const PROFILE: &str = "office.table-profile";
pub(crate) const PROFILE_HELP: &str = r#"檢查表格缺值、重複與欄位格式。request 為 JSON 字串，例如 {"data":"編號,日期\n001,2026-12-01","rules":[{"column":1,"required":true,"unique":true},{"column":2,"kind":"date"}]}。format 可用 csv（預設）、tsv、json（二維字串陣列）、records（物件陣列）或 jsonl。header 預設 true，物件格式固定有欄名。每欄至多一條規則，欄號和資料列號從 1 起算，資料列號不含標題。kind 可用 integer、decimal、date（YYYY-MM-DD）、boolean（true 或 false）。只含空白視為缺值，非空值依原文計算重複，從第二次起算。valid 未指定規則為 null。summary 涵蓋全表，view 預設 columns，items 每欄最多列前 5 筆問題列號。view 為 issues 時依欄號、列號列出所有違規格，含 row、column、name、required_missing、duplicate_of（首次出現列號）、expected_kind（格式錯誤時提供）。issue_count 為全表違規格數。limit 為 1 到 50 筆，next_offset 為下一頁 offset。請求上限 64 KiB。"#;

#[derive(Deserialize, Serialize)]
#[serde(rename_all = "lowercase")]
enum Kind {
    Integer,
    Decimal,
    Date,
    Boolean,
}

impl Kind {
    fn accepts(&self, value: &str) -> bool {
        match self {
            Self::Integer => {
                let digits = value.strip_prefix(['+', '-']).unwrap_or(value);
                !digits.is_empty() && digits.bytes().all(|c| c.is_ascii_digit())
            }
            Self::Decimal => table_tools::decimal(value).is_some(),
            Self::Date => date(value).is_ok(),
            Self::Boolean => {
                value.eq_ignore_ascii_case("true") || value.eq_ignore_ascii_case("false")
            }
        }
    }
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Rule {
    column: usize,
    #[serde(default)]
    required: bool,
    #[serde(default)]
    unique: bool,
    kind: Option<Kind>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Input {
    data: String,
    view: Option<String>,
    format: Option<String>,
    header: Option<bool>,
    #[serde(default)]
    rules: Vec<Rule>,
    #[serde(default)]
    offset: usize,
    limit: Option<usize>,
}

pub(crate) fn table_profile(raw: &str) -> Result<Value> {
    ensure!(raw.len() <= MAX_INPUT, "請求上限 64 KiB");
    let req: Input = serde_json::from_str(raw).map_err(|e| {
        anyhow::anyhow!(
            "請核對表格請求與規則，第 {} 行第 {} 字元",
            e.line(),
            e.column()
        )
    })?;
    let format = req.format.as_deref().unwrap_or("csv");
    let header = req.header.unwrap_or(true);
    ensure!(
        table_tools::FORMATS.contains(&format),
        "請選 csv、tsv、json、records 或 jsonl"
    );
    ensure!(
        header || !matches!(format, "records" | "jsonl"),
        "物件格式固定有欄名"
    );
    // JSON 解碼器的來源錯誤可能夾帶儲存格原文，只回傳最外層的位置或格式說明。
    let table =
        table_tools::parse_rows(&req.data, format).map_err(|err| anyhow::anyhow!("{}", err))?;
    let columns = table[0].len();
    let rows = &table[usize::from(header)..];
    ensure!(
        !rows.is_empty(),
        "請提供至少一筆資料，無標題時請設 header 為 false"
    );
    let issues = match req.view.as_deref().unwrap_or("columns") {
        "issues" => true,
        "columns" => false,
        _ => anyhow::bail!("view 須為 columns 或 issues"),
    };
    let limit = req.limit.unwrap_or(12);
    let max_items = if issues {
        columns * rows.len()
    } else {
        columns
    };
    ensure!(
        req.offset <= max_items && (1..=50).contains(&limit),
        "請核對 offset 和 limit"
    );
    let end = req.offset + limit;
    let mut rules = HashMap::new();
    for rule in req.rules {
        ensure!(
            (1..=columns).contains(&rule.column),
            "欄號須為 1 到 {columns}"
        );
        ensure!(
            rule.required || rule.unique || rule.kind.is_some(),
            "第 {} 欄沒有檢查條件",
            rule.column
        );
        ensure!(
            rules.insert(rule.column, rule).is_none(),
            "同欄的條件請合併成一條規則"
        );
    }

    // 全表計數不受分頁影響。每次只借用一欄做去重，跨欄的問題列只計一次。
    let mut seen = HashSet::new();
    let mut origins = HashMap::new();
    let mut issue_count = 0;
    let mut failed = vec![false; rows.len()];
    let (mut blanks, mut duplicates) = (0, 0);
    let mut items = Vec::with_capacity(limit);
    for col in 0..columns {
        let column = col + 1;
        let name = if header { table[0][col].as_str() } else { "" };
        ensure!(
            name.len() <= 128 && !name.contains(char::is_control),
            "第 {column} 欄的欄名上限 128 位元組，不能含控制字元"
        );
        let rule = rules.get(&column);
        let (mut blank, mut duplicate, mut wrong_type, mut invalid) = (0, 0, 0, 0);
        let mut first_rows = Vec::new();
        // 僅問題明細的唯一欄需要追蹤來源，不為其他欄保留列號。
        let trace = issues && rule.is_some_and(|r| r.unique);
        if trace {
            origins.clear();
        } else {
            seen.clear();
        }
        for (i, row) in rows.iter().enumerate() {
            let value = row[col].as_str();
            let trimmed = table_tools::trim_cell(value);
            let empty = trimmed.is_empty();
            let mut duplicate_of = None;
            let repeated = if empty {
                false
            } else if trace {
                let first = *origins.entry(value).or_insert(i + 1);
                duplicate_of = (first != i + 1).then_some(first);
                duplicate_of.is_some()
            } else {
                !seen.insert(value)
            };
            blank += usize::from(empty);
            duplicate += usize::from(repeated);
            if let Some(r) = rule {
                let bad = !empty && r.kind.as_ref().is_some_and(|k| !k.accepts(trimmed));
                wrong_type += usize::from(bad);
                if bad || (empty && r.required) || (repeated && r.unique) {
                    failed[i] = true;
                    invalid += 1;
                    if issues {
                        if (req.offset..end).contains(&issue_count) {
                            items.push(json!({"column":column,"name":name,"row":i+1,
                                "required_missing":empty && r.required,"duplicate_of":duplicate_of,
                                "expected_kind":if bad {r.kind.as_ref()} else {None}}));
                        }
                        issue_count += 1;
                    } else if first_rows.len() < 5 && (req.offset..end).contains(&col) {
                        first_rows.push(i + 1);
                    }
                }
            }
        }
        blanks += blank;
        duplicates += duplicate;
        if !issues && (req.offset..end).contains(&col) {
            items.push(json!({"column":column,"name":name,"distinct":seen.len(),"blank":blank,"duplicate":duplicate,
                "invalid":invalid,"wrong_type":wrong_type,"first_rows":first_rows}));
        }
    }
    let invalid_rows = failed.iter().filter(|&&v| v).count();
    let total = if issues { issue_count } else { columns };
    ensure!(req.offset <= total, "offset 超出本次報表範圍");
    let mut result = json!({"summary":{"rows":rows.len(),"columns":columns,"blank":blanks,"duplicate":duplicates,"invalid_rows":invalid_rows},
        "valid":(!rules.is_empty()).then_some(invalid_rows==0),"items":items,"offset":req.offset,"next_offset":(end<total).then_some(end)});
    if issues {
        result["view"] = json!("issues");
        result["issue_count"] = json!(issue_count);
    }
    Ok(result)
}
