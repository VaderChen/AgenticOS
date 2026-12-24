//! 依工作表、列、欄順序尋找已計算的儲存格。每個符合的儲存格只列一次。
use super::{COLUMN_LIMIT, Edit, SheetOp, Workbook, coordinate};
use anyhow::{Context, Result, ensure};
use ironcalc::base::{
    expressions::utils::number_to_column,
    types::{Cell, SheetState},
};
use regex::{Regex, RegexBuilder};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use sha2::{Digest, Sha256};

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub(super) struct Search {
    query: String,
    #[serde(default)]
    case_sensitive: bool,
    #[serde(default)]
    whole_cell: bool,
    #[serde(default)]
    include_formulas: bool,
    only_sheet: Option<u32>,
    replace_all: Option<String>,
    replace_one: Option<Target>,
    limit: Option<usize>,
    cursor: Option<Cursor>,
}

impl Search {
    pub(super) fn replacing(&self) -> bool {
        self.replace_all.is_some() || self.replace_one.is_some()
    }
}

#[derive(Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
struct Target {
    sheet: u32,
    row: i32,
    column: i32,
    text: String,
}

#[derive(Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
struct Cursor {
    sheet: u32,
    row: i32,
    column: i32,
    stamp: String,
}

fn snippet(text: &str, pattern: &Regex) -> Option<(String, usize, usize)> {
    let hit = pattern.find(text)?;
    let start = text[..hit.start()]
        .char_indices()
        .rev()
        .nth(31)
        .map_or(0, |(i, _)| i);
    let end = text[hit.end()..]
        .char_indices()
        .nth(48)
        .map_or(text.len(), |(i, _)| hit.end() + i);
    let mut excerpt = String::new();
    if start > 0 {
        excerpt.push('…');
    }
    excerpt.push_str(&text[start..end]);
    if end < text.len() {
        excerpt.push('…');
    }
    let match_start = usize::from(start > 0) + text[start..hit.start()].encode_utf16().count();
    let match_end = match_start + hit.as_str().encode_utf16().count();
    Some((excerpt, match_start, match_end))
}

// 替換的是輸入內容。顯示值僅供搜尋，防止把計算結果寫成常數。
fn input_text(input: &str, formula: bool) -> &str {
    if formula {
        input
    } else {
        input.strip_prefix('\'').unwrap_or(input)
    }
}

fn replace_input(
    pattern: &Regex,
    input: &str,
    formula: bool,
    value: &str,
    once: bool,
) -> Result<Option<(String, usize)>> {
    let text = input_text(input, formula);
    let mut result = String::new();
    let mut count = 0;
    let mut previous = 0;
    for hit in pattern.find_iter(text) {
        if hit.as_str() == value {
            if once {
                break;
            }
            continue;
        }
        result.push_str(&text[previous..hit.start()]);
        result.push_str(value);
        ensure!(result.len() <= super::CELL_LIMIT, "取代後的儲存格內容過長");
        previous = hit.end();
        count += 1;
        if once {
            break;
        }
    }
    if count == 0 {
        return Ok(None);
    }
    result.push_str(&text[previous..]);
    if formula {
        ensure!(
            result.is_empty() || (result.starts_with('=') && result.len() > 1),
            "取代後的公式須以等號開頭"
        );
    } else if input.starts_with('\'') && !result.is_empty() {
        result.insert(0, '\'');
    } else {
        super::paste::external_value(&mut result)?;
    }
    ensure!(
        result.len() <= super::CELL_LIMIT && input.len() <= super::CELL_LIMIT,
        "取代後的儲存格內容過長"
    );
    Ok(Some((result, count)))
}

pub(super) fn matches(
    workbook: &Workbook,
    search: &Search,
    edits: &[Edit],
    sheet_ops: &[SheetOp],
) -> Result<Value> {
    ensure!(
        (1..=256).contains(&search.query.chars().count())
            && !search.query.contains(['\0', '\r', '\n']),
        "搜尋文字須為一至 256 個字元，且不可包含換行或 NUL"
    );
    let limit = search.limit.unwrap_or(32);
    ensure!((1..=100).contains(&limit), "每批搜尋結果須為一至 100 筆");
    // 相同文字與座標在外部修改或尚未儲存的草稿中可能對應另一個搜尋結果。
    let target = search.replace_one.as_ref();
    let replacement = search
        .replace_all
        .as_deref()
        .or_else(|| target.map(|t| t.text.as_str()));
    let worksheets = &workbook.model.workbook.worksheets;
    let visible = |sheet: u32| {
        worksheets
            .get(sheet as usize)
            .is_some_and(|s| s.state == SheetState::Visible)
    };
    ensure!(search.only_sheet.is_none_or(visible), "請指定可見工作表");
    if let Some(t) = target {
        ensure!(
            search.replace_all.is_none()
                && coordinate(t.row, t.column)
                && visible(t.sheet)
                && search.only_sheet.is_none_or(|sheet| sheet == t.sheet),
            "單筆取代位置無效"
        );
    }
    if let Some(text) = replacement {
        ensure!(
            search.cursor.is_none()
                && search.limit.is_none()
                && !text.contains('\0')
                && text.len() <= super::CELL_LIMIT,
            "取代條件無效，請勿指定分頁"
        );
    }
    let mut planned = Vec::new();
    let mut originals = Vec::new();
    let mut count = 0;
    let mut bytes = 0;
    let conditions = (
        &search.query,
        search.case_sensitive,
        search.whole_cell,
        search.include_formulas,
        search.only_sheet,
    );
    let signature = if sheet_ops.is_empty() {
        serde_json::to_vec(&(&workbook.revision, conditions, edits))?
    } else {
        serde_json::to_vec(&(&workbook.revision, conditions, edits, sheet_ops))?
    };
    let stamp = format!("{:x}", Sha256::digest(signature));
    if let Some(cursor) = &search.cursor {
        ensure!(
            cursor.stamp == stamp
                && coordinate(cursor.row, cursor.column)
                && worksheets
                    .get(cursor.sheet as usize)
                    .is_some_and(|s| s.state == SheetState::Visible),
            "搜尋條件或活頁簿已變更，請重新搜尋"
        );
    }
    let mut expression = regex::escape(&search.query);
    if search.whole_cell {
        expression = format!(r"\A{expression}\z");
    }
    let pattern = RegexBuilder::new(&expression)
        .case_insensitive(!search.case_sensitive)
        .build()?;
    let mut found = Vec::new();
    let mut last = None;
    for (sheet_index, worksheet) in worksheets
        .iter()
        .enumerate()
        .skip(search.cursor.as_ref().map_or(0, |c| c.sheet as usize))
    {
        if worksheet.state != SheetState::Visible {
            continue;
        }
        let sheet = sheet_index as u32;
        if search.only_sheet.is_some_and(|i| sheet != i) || target.is_some_and(|t| t.sheet != sheet)
        {
            continue;
        }
        let cursor = search.cursor.as_ref().filter(|c| c.sheet == sheet);
        let rows = worksheet.sheet_data.rows();
        let first = cursor.map_or(0, |c| rows.partition_point(|row| *row < c.row));
        for &row in &rows[first..] {
            if target.is_some_and(|t| t.row != row) {
                continue;
            }
            let from = cursor.filter(|c| c.row == row).map_or(1, |c| c.column + 1);
            for (column, cell) in worksheet
                .sheet_data
                .cells_in_row_between(row, from, COLUMN_LIMIT)
            {
                if matches!(cell.as_ref(), Cell::EmptyCell { .. }) {
                    continue;
                }
                if target.is_some_and(|t| t.column != column) {
                    continue;
                }
                if let Some(value) = replacement {
                    let (input, formula) =
                        super::paste::transfer_input(workbook, sheet, row, column)?;
                    if formula && !search.include_formulas {
                        continue;
                    }
                    if let Some((after, n)) =
                        replace_input(&pattern, &input, formula, value, target.is_some())?
                    {
                        let edit = Edit {
                            sheet,
                            row,
                            column,
                            input: after,
                            rich_runs: None,
                        };
                        bytes += serde_json::to_vec(&edit)?.len()
                            + serde_json::to_vec(&input)?.len()
                            + 2;
                        ensure!(
                            planned.len() < 2048 && bytes <= super::REQUEST_LIMIT - 1024,
                            "取代超出編輯容量，請縮小搜尋範圍"
                        );
                        count += n;
                        planned.push(edit);
                        originals.push(input);
                    }
                    continue;
                }
                let display = workbook
                    .model
                    .get_formatted_cell_value(sheet, row, column)
                    .map_err(anyhow::Error::msg)?;
                let (snippet, snippet_start, snippet_end) = match snippet(&display, &pattern) {
                    Some(s) => s,
                    None => {
                        let input = workbook
                            .model
                            .get_localized_cell_content(sheet, row, column)
                            .map_err(anyhow::Error::msg)?;
                        let Some(s) = snippet(&input, &pattern) else {
                            continue;
                        };
                        s
                    }
                };
                if found.len() == limit {
                    return Ok(
                        json!({"revision":workbook.revision,"matches":found,"next_cursor":last}),
                    );
                }
                let (input, formula) = super::paste::transfer_input(workbook, sheet, row, column)?;
                let replaceable = (!formula || search.include_formulas)
                    && pattern.is_match(input_text(&input, formula));
                let col_name = number_to_column(column).context("無效的儲存格欄號")?;
                let name: String = worksheet.name.chars().take(128).collect();
                let label = format!("{name}!{col_name}{row}");
                found.push(json!({"replaceable":replaceable,"sheet":sheet,"row":row,"column":column,"label":label,"snippet":snippet,"snippet_start":snippet_start,"snippet_end":snippet_end}));
                last = Some(Cursor {
                    sheet,
                    row,
                    column,
                    stamp: stamp.clone(),
                });
            }
        }
    }
    if replacement.is_some() {
        if let Some(source) = &workbook.source {
            super::ooxml::validate_replacements(source, &planned)?;
        }
        return Ok(
            json!({"revision":workbook.revision,"count":count,"edits":planned,"originals":originals}),
        );
    }
    Ok(json!({"revision":workbook.revision,"matches":found,"next_cursor":null}))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::documents::spreadsheet::{Request, apply, local_workbook};
    use std::path::Path;

    #[test]
    fn replaces_inputs_and_preserves_types() -> Result<()> {
        let mut book = local_workbook(Path::new("-"), false)?;
        let request: Request = serde_json::from_value(json!({"edits":[
            {"sheet":0,"row":1,"column":1,"input":"'Ab ab"},
            {"sheet":0,"row":2,"column":1,"input":"=6*7"},
            {"sheet":0,"row":3,"column":1,"input":"42"},
            {"sheet":0,"row":4,"column":1,"input":"'0042"}
        ]}))?;
        apply(&mut book, &request)?;
        let plan = |options| -> Result<Value> {
            let search = serde_json::from_value(options)?;
            matches(&book, &search, &request.edits, &[])
        };
        assert_eq!(
            plan(json!({"query":"ab","replace_one":{"sheet":0,"row":1,"column":1,"text":"Ab"}}))?["count"],
            0
        );
        let batch = plan(json!({"query":"42","replace_all":"18"}))?;
        assert_eq!(batch["count"], 2);
        assert_eq!(batch["edits"][0]["input"], "18");
        assert_eq!(batch["edits"][1]["input"], "'0018");
        assert_eq!(
            plan(
                json!({"query":"42","whole_cell":true,"include_formulas":true,"replace_all":"18"})
            )?["count"],
            1
        );
        assert_eq!(plan(json!({"query":"6","replace_all":"8"}))?["count"], 0);
        assert_eq!(
            plan(json!({"query":"6","replace_all":"8","include_formulas":true}))?["edits"][0]["input"],
            "=8*7"
        );
        assert_eq!(
            plan(json!({"query":"ab","replace_all":"$1"}))?["edits"][0]["input"],
            "'$1 $1"
        );
        assert_eq!(
            plan(json!({"query":"ab","replace_one":{"sheet":0,"row":1,"column":1,"text":"=1"}}))?["edits"]
                [0]["input"],
            "'=1 ab"
        );
        assert_eq!(
            plan(json!({"query":"42","replace_all":"=2+2"}))?["edits"][0]["input"],
            "'=2+2"
        );
        assert!(plan(json!({"query":"=","replace_all":"","include_formulas":true})).is_err());
        assert!(plan(json!({"query":"ab","limit":1,"replace_all":"a"})).is_err());
        Ok(())
    }

    #[test]
    fn searches_sparse_workbooks_with_drafts_and_bounded_continuation() -> Result<()> {
        let mut workbook = local_workbook(Path::new("-"), false)?;
        workbook
            .model
            .add_sheet("隱藏")
            .map_err(anyhow::Error::msg)?;
        workbook
            .model
            .add_sheet("後頁")
            .map_err(anyhow::Error::msg)?;
        workbook
            .model
            .set_sheet_state(1, SheetState::Hidden)
            .map_err(anyhow::Error::msg)?;
        let long = format!("{}應付🙂 AbC🖊{}", "字".repeat(120), "末".repeat(120));
        let request: Request = serde_json::from_value(json!({"edits":[
            {"sheet":0,"row":1,"column":1,"input":long},
            {"sheet":0,"row":2,"column":1,"input":"=6*7"},
            {"sheet":1,"row":1,"column":1,"input":"abc🖊 不可見"},
            {"sheet":2,"row":1048576,"column":16384,"input":"ABc🖊"}
        ]}))?;
        apply(&mut workbook, &request)?;
        let query = |q, limit, cursor| -> Result<Value> {
            let search = serde_json::from_value(json!({"query":q,"limit":limit,"cursor":cursor}))?;
            matches(&workbook, &search, &request.edits, &request.sheet_ops)
        };
        let first = query("abc🖊", 1, Value::Null)?;
        assert_eq!(first["matches"].as_array().unwrap().len(), 1);
        assert_eq!(first["matches"][0]["row"], 1);
        let preview = first["matches"][0]["snippet"].as_str().unwrap();
        assert!(preview.contains("AbC🖊") && preview.starts_with('…') && preview.ends_with('…'));
        let hit = &first["matches"][0];
        let utf16: Vec<_> = preview.encode_utf16().collect();
        let highlighted = &utf16[hit["snippet_start"].as_u64().unwrap() as usize
            ..hit["snippet_end"].as_u64().unwrap() as usize];
        assert_eq!(String::from_utf16(highlighted)?, "AbC🖊");
        let cursor = first["next_cursor"].clone();
        let filtered = |options| -> Result<Value> {
            let search = serde_json::from_value(options)?;
            matches(&workbook, &search, &request.edits, &request.sheet_ops)
        };
        for flag in ["case_sensitive", "whole_cell"] {
            assert!(filtered(json!({"query":"abc🖊",(flag):true,"cursor":cursor})).is_err());
        }
        let exact = filtered(json!({"query":"abc🖊","whole_cell":true}))?;
        assert_eq!(exact["matches"].as_array().unwrap().len(), 1);
        assert_eq!(exact["matches"][0]["sheet"], 2);
        assert_eq!(
            filtered(json!({"query":"abc🖊","case_sensitive":true}))?["matches"],
            json!([])
        );
        assert_eq!(
            filtered(json!({"query":"=6*7","whole_cell":true}))?["matches"][0]["row"],
            2
        );
        assert_eq!(
            filtered(json!({"query":"6*7","whole_cell":true}))?["matches"],
            json!([])
        );
        let next = query("abc🖊", 1, cursor.clone())?;
        assert_eq!(next["matches"].as_array().unwrap().len(), 1);
        assert_eq!(next["matches"][0]["sheet"], 2);
        assert_eq!(next["matches"][0]["label"], "後頁!XFD1048576");
        assert!(next["next_cursor"].is_null());
        assert!(query("不同", 1, cursor.clone()).is_err());
        assert_eq!(query("42", 1, Value::Null)?["matches"][0]["snippet"], "42");
        assert_eq!(query("6*7", 1, Value::Null)?["matches"][0]["row"], 2);
        assert!(
            query("bc.", 100, Value::Null)?["matches"]
                .as_array()
                .unwrap()
                .is_empty()
        );
        assert!(query("a\n", 1, Value::Null).is_err());
        assert!(query("a", 0, Value::Null).is_err());
        let resumed: Search = serde_json::from_value(json!({"query":"abc🖊","cursor":cursor}))?;
        assert!(matches(&workbook, &resumed, &[], &[]).is_err());
        let changed: Vec<SheetOp> =
            serde_json::from_value(json!([{"op":"rename","sheet":0,"name":"新表名"}]))?;
        assert!(matches(&workbook, &resumed, &request.edits, &changed).is_err());
        workbook.revision = Some("新版本".to_owned());
        assert!(matches(&workbook, &resumed, &request.edits, &request.sheet_ops).is_err());
        Ok(())
    }
}
