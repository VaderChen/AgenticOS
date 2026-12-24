//! 將表格欄位套入純文字。整表驗證一次，只展開請求的頁面。
use anyhow::{Context, Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
    collections::HashMap,
    io::{self, Read},
};

pub(crate) const ID: &str = "office.mail-merge";
pub(crate) const HELP: &str = r#"批次套版，僅產生純文字草稿，不寄送。request 為 JSON 字串，例如 {"template":"{{姓名}} 您好，編號 {{編號}}","data":"姓名,編號\n小美,001"}。format 預設 csv，可選 tsv。首列是欄名，{{欄名}} 只替換一次。引用到空白值會拒絕整批，除非指定 allow_empty 為 true。offset 從 0 起，limit 預設 50，上限 100。回傳 total、fields、blank_rows（含空白值的筆數）、items（row 從第 2 列起、text 為草稿），續頁使用 next_offset。"#;
const LIMIT: usize = 65536;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    template: String,
    data: String,
    format: Option<String>,
    #[serde(default)]
    allow_empty: bool,
    #[serde(default)]
    offset: usize,
    limit: Option<usize>,
}

enum Part<'a> {
    Literal(&'a str),
    Column(usize),
}

fn compile<'a>(mut rest: &'a str, columns: &HashMap<&str, usize>) -> Result<Vec<Part<'a>>> {
    let mut parts = Vec::new();
    let mut count = 0;
    loop {
        let (text, token) = rest
            .split_once("{{")
            .map_or((rest, None), |(s, r)| (s, Some(r)));
        ensure!(!text.contains("}}"), "多餘的結尾括號");
        if !text.is_empty() {
            parts.push(Part::Literal(text));
        }
        let Some(token) = token else { break };
        let (name, tail) = token.split_once("}}").context("欄位缺少結尾括號")?;
        let name = name.trim();
        let index = columns
            .get(name)
            .with_context(|| format!("找不到欄位「{name}」"))?;
        count += 1;
        ensure!(count <= 64, "範本最多引用 64 次欄位");
        parts.push(Part::Column(*index));
        rest = tail;
    }
    ensure!(count > 0, "範本至少要包含一個欄位");
    Ok(parts)
}

pub(crate) fn calculate(input: &str) -> Result<Value> {
    ensure!(input.len() <= LIMIT, "請求上限為 64 KiB");
    let req: Request = serde_json::from_str(input)?;
    let limit = req.limit.unwrap_or(50);
    ensure!((1..=100).contains(&limit), "limit 範圍為 1 到 100");
    ensure!(req.template.len() <= 4096, "範本上限為 4 KiB");
    ensure!(
        !req.template.contains('\0') && !req.data.contains('\0'),
        "不支援 NUL 字元"
    );
    let separator = match req.format.as_deref().unwrap_or("csv") {
        "tsv" => '\t',
        "csv" => ',',
        _ => anyhow::bail!("format 請選 csv 或 tsv"),
    };
    let rows = crate::data::table_tools::delimited(
        req.data.strip_prefix('\u{feff}').unwrap_or(&req.data),
        separator,
    )?;
    ensure!(rows.len() >= 2, "請提供標題列和至少一筆資料");
    let total = rows.len() - 1;
    let header = &rows[0];
    ensure!(
        header.len() <= 64 && total <= 4096,
        "上限為 64 欄、4096 筆資料"
    );
    ensure!(req.offset <= total, "offset 超出資料範圍");
    let mut columns = HashMap::new();
    for (i, col) in header.iter().enumerate() {
        let key = col.trim();
        ensure!(
            !key.is_empty()
                && key.len() <= 128
                && !key.contains(['{', '}'])
                && !key.chars().any(char::is_control),
            "第 {} 欄的欄名無效",
            i + 1
        );
        ensure!(columns.insert(key, i).is_none(), "重複欄名「{key}」");
    }
    let parts = compile(&req.template, &columns)?;
    let mut uses = vec![0; header.len()];
    let mut fields = Vec::new();
    let mut fixed = 0;
    for p in &parts {
        match *p {
            Part::Literal(s) => fixed += s.len(),
            Part::Column(i) => {
                if uses[i] == 0 {
                    fields.push(i);
                }
                uses[i] += 1;
            }
        }
    }
    let mut blank_rows = 0;
    for (index, row) in rows[1..].iter().enumerate() {
        let number = index + 2;
        ensure!(row.len() == header.len(), "第 {number} 列欄數與標題不符");
        let mut len = fixed;
        let mut blank = false;
        for &i in &fields {
            len += row[i].len() * uses[i];
            if row[i].trim().is_empty() {
                ensure!(
                    req.allow_empty,
                    "第 {number} 列「{}」是空白",
                    header[i].trim()
                );
                blank = true;
            }
        }
        blank_rows += usize::from(blank);
        ensure!(len <= 16384, "第 {number} 列草稿超過 16 KiB");
    }
    let names: Vec<_> = fields.iter().map(|&i| header[i].trim()).collect();
    // 以最大的頁碼預留中繼資料空間，包含 JSON 跳脫與分隔符。
    let mut result = json!({"total":total,"fields":names,"blank_rows":blank_rows,"offset":req.offset,"next_offset":4096,"items":[]});
    let mut remaining = LIMIT - serde_json::to_vec(&result)?.len();
    let mut items = Vec::new();
    for (index, row) in rows[1..].iter().enumerate().skip(req.offset).take(limit) {
        let mut text = String::new();
        for p in &parts {
            text.push_str(match *p {
                Part::Literal(s) => s,
                Part::Column(i) => &row[i],
            });
        }
        let item = json!({"row":index+2,"text":text});
        let bytes = serde_json::to_vec(&item)?.len() + usize::from(!items.is_empty());
        if bytes > remaining {
            ensure!(
                !items.is_empty(),
                "第 {} 列轉成 JSON 後超過回覆上限",
                index + 2
            );
            break;
        }
        remaining -= bytes;
        items.push(item);
    }
    let next = req.offset + items.len();
    result["next_offset"] = json!((next < total).then_some(next));
    result["items"] = Value::Array(items);
    Ok(result)
}
pub fn cli(args: &[String]) -> Result<()> {
    ensure!(args.len() <= 1, "請提供一份 JSON");
    let mut input = String::new();
    match args.first().map(String::as_str) {
        Some("-h" | "--help") => {
            println!("agenticos --mail-merge [JSON|-]\n{HELP}");
            return Ok(());
        }
        Some("-") | None => {
            io::stdin()
                .take(LIMIT as u64 + 1)
                .read_to_string(&mut input)?;
        }
        Some(s) => input.push_str(s),
    }
    println!("{}", calculate(&input)?);
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn mail_merge_literal_and_order() -> Result<()> {
        let request = json!({"template":"{{ B }} {{A}} {{B}}","data":"\u{feff} A ,B,X\r\n001,\"{{A}},\n好\",\r\n"});
        let result = calculate(&request.to_string())?;
        assert_eq!(result["fields"], json!(["B", "A"]));
        assert_eq!(
            result["items"][0],
            json!({"row":2,"text":"{{A}},\n好 001 {{A}},\n好"})
        );
        Ok(())
    }
    #[test]
    fn mail_merge_full_check_and_limits() -> Result<()> {
        let mut r = json!({"template":"{{A}}","data":"A\nx\n ","limit":1});
        assert!(
            calculate(&r.to_string())
                .unwrap_err()
                .to_string()
                .contains("第 3 列")
        );
        r["allow_empty"] = json!(true);
        assert_eq!(calculate(&r.to_string())?["blank_rows"], 1);
        for s in ["{{}}", "{{A", "{{B}}", "}} {{A}}", "{{{{A}}}}", "constant"] {
            r["template"] = json!(s);
            assert!(calculate(&r.to_string()).is_err());
        }
        r["data"] = json!(format!("A\n{}", "a".repeat(257)));
        r["template"] = json!("{{A}}".repeat(64));
        assert!(calculate(&r.to_string()).is_err());
        r["template"] = json!("{{A}}".repeat(65));
        r["data"] = json!("A\nX");
        assert!(calculate(&r.to_string()).is_err());
        Ok(())
    }
}
