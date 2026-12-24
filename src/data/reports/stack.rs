//! 依欄名垂直合併。先核對所有來源，再依檔案與列的原始順序產生輸出。
use crate::data::table_tools::{MAX_BYTES, parse_rows, write_delimited_row};
use anyhow::{Context, Result, bail, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
    borrow::Cow,
    collections::{HashMap, HashSet},
    fs::File,
    io::{self, Read, Write},
    path::Path,
};

pub(crate) const ID: &str = "office.table-stack";
pub(crate) const HELP: &str = r#"依欄名追加 2 至 16 份表格。request 為 JSON 字串，例如 {"tables":[{"name":"甲","text":"id,qty\n01,2"},{"name":"乙","format":"tsv","text":"qty\tid\n3\t02"}],"source_column":"來源","to":"csv"}。每表 format 可用 csv（預設）、tsv、json（二維字串）、records、jsonl。mode 為 union（預設，缺欄補空）、common（只留共用欄）、strict（欄名集合須相同）。dedup 為 true 時保留首筆相同輸出資料，忽略來源欄。offset 從 0 開始，limit 1 至 100。page_size 依回覆容量調整。items 為本頁字串陣列，依 next_offset 續查。選填 to 為 csv 或 tsv 時，text 為本頁含標題的文字，protect 為 true 時在可能的公式前加單引號。省略 to 時僅回傳結構化資料。只處理文字，請求上限 64 KiB。"#;
const USAGE: &str = "agenticos --table-stack [JSON|-]\nagenticos --table-stack --files [--mode union|common|strict] [--source-column 欄名] [--dedup] [--to csv|tsv] [--protect] 檔案1 檔案2 …";
const MAX_SOURCES: usize = 16;
const MAX_COLS: usize = 64;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Input {
    name: String,
    format: Option<String>,
    text: String,
}

#[derive(Default, Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    tables: Vec<Input>,
    mode: Option<String>,
    source_column: Option<String>,
    #[serde(default)]
    dedup: bool,
    to: Option<String>,
    #[serde(default)]
    protect: bool,
    #[serde(default)]
    offset: usize,
    limit: Option<usize>,
}

struct Table {
    name: String,
    fields: HashMap<String, usize>,
    rows: Vec<Vec<String>>,
}

fn label(s: &str) -> bool {
    !s.trim().is_empty() && s.len() <= 128 && !s.chars().any(char::is_control)
}

fn parse(inputs: Vec<Input>) -> Result<(Vec<Table>, Vec<String>)> {
    ensure!(
        (2..=MAX_SOURCES).contains(&inputs.len()),
        "請提供 2 至 {MAX_SOURCES} 份表格"
    );
    let mut names = HashSet::new();
    let mut columns = Vec::new();
    let mut tables = Vec::new();
    for (i, input) in inputs.into_iter().enumerate() {
        let name = input.name;
        ensure!(
            label(&name) && names.insert(name.clone()),
            "第 {} 份表格名稱無效或重複",
            i + 1
        );
        ensure!(!input.text.contains('\0'), "「{name}」含有 NUL 字元");
        let mut rows = parse_rows(&input.text, input.format.as_deref().unwrap_or("csv"))
            .with_context(|| format!("請核對「{name}」的表格格式"))?
            .into_iter();
        let header = rows.next().context("需要標題列")?;
        let mut fields = HashMap::new();
        for (index, field) in header.into_iter().enumerate() {
            ensure!(
                label(&field) && !fields.contains_key(&field),
                "「{name}」第 {} 欄名稱無效或重複",
                index + 1
            );
            if !columns.contains(&field) {
                ensure!(columns.len() < MAX_COLS, "合計超過 {MAX_COLS} 種欄名");
                columns.push(field.clone());
            }
            fields.insert(field, index);
        }
        let rows: Vec<_> = rows.collect();
        ensure!(
            rows.iter().flatten().all(|v| !v.contains('\0')),
            "「{name}」含有 NUL 字元"
        );
        tables.push(Table { name, fields, rows });
    }
    Ok((tables, columns))
}

// 比對與去重使用原文。試算表保護只套用到匯出的文字，涵蓋欄名與來源名稱。
fn encode(line: &mut String, cells: &[&str], sep: char, protect: bool) {
    let values: Vec<Cow<'_, str>> = cells
        .iter()
        .map(|&text| {
            if protect
                && text
                    .trim_start()
                    .starts_with(['=', '+', '-', '@', '＝', '＋', '－', '＠'])
            {
                Cow::Owned(format!("'{text}"))
            } else {
                Cow::Borrowed(text)
            }
        })
        .collect();
    write_delimited_row(line, sep, values.iter().map(|value| value.as_ref()));
}

fn stack(request: Request, mut file: Option<&mut dyn Write>) -> Result<Value> {
    let mode = request.mode.as_deref().unwrap_or("union");
    ensure!(
        matches!(mode, "union" | "common" | "strict"),
        "請選擇 union、common 或 strict"
    );
    let limit = request.limit.unwrap_or(20);
    ensure!((1..=100).contains(&limit), "每頁請指定 1 至 100 筆");
    let sep = match request.to.as_deref() {
        None if !request.protect => None,
        Some("csv") => Some(','),
        Some("tsv") => Some('\t'),
        _ => bail!("請指定輸出格式 csv 或 tsv"),
    };
    let (tables, all) = parse(request.tables)?;
    let mut columns = Vec::new();
    let mut excluded = Vec::new();
    if let Some(name) = request.source_column.as_ref() {
        ensure!(
            label(name) && !all.contains(name),
            "來源欄名無效或與輸入欄位重複"
        );
        columns.push(name.as_str());
    }
    let prefix = columns.len();
    for field in &all {
        if let Some(missing) = tables.iter().find(|t| !t.fields.contains_key(field)) {
            ensure!(mode != "strict", "「{}」缺少「{}」欄", missing.name, field);
            if mode == "common" {
                excluded.push(field);
                continue;
            }
        }
        columns.push(field.as_str());
    }
    ensure!(columns.len() > prefix, "各表沒有共用欄位");
    let mut sources = Vec::new();
    let mut items = Vec::new();
    let mut text = String::new();
    let mut line = String::new();
    if let Some(sep) = sep {
        encode(&mut text, &columns, sep, request.protect);
        if let Some(out) = file.as_deref_mut() {
            writeln!(out, "{text}")?;
        }
    }
    // 去重集合只保留有效欄位的引用，不複製字串，也不以分隔符拼接鍵。
    let mut seen: HashSet<Vec<(usize, &str)>> = HashSet::new();
    let (mut total, mut kept, mut duplicates, mut filled) = (0usize, 0usize, 0usize, 0usize);
    let mut budget = 0;
    let mut full = false;
    for table in &tables {
        let positions: Vec<_> = columns[prefix..]
            .iter()
            .map(|name| table.fields.get(*name).copied())
            .collect();
        let missing: Vec<_> = positions
            .iter()
            .enumerate()
            .filter_map(|(i, p)| p.is_none().then_some(i + prefix))
            .collect();
        let before = kept;
        let prior = duplicates;
        let mut row = Vec::with_capacity(columns.len());
        total += table.rows.len();
        for data in &table.rows {
            row.clear();
            if prefix != 0 {
                row.push(table.name.as_str());
            }
            row.extend(
                positions
                    .iter()
                    .map(|p| p.map(|i| data[i].as_str()).unwrap_or("")),
            );
            if request.dedup || file.is_none() {
                // 只保留非空欄的索引與文字，避免稀疏資料因聯集補空而放大記憶體用量。
                let key = row[prefix..]
                    .iter()
                    .copied()
                    .enumerate()
                    .filter(|(_, v)| !v.is_empty())
                    .collect();
                if !seen.insert(key) {
                    duplicates += 1;
                    if request.dedup {
                        continue;
                    }
                }
            }
            kept += 1;
            if file.is_none() && (kept <= request.offset || full || items.len() >= limit) {
                continue;
            }
            line.clear();
            if let Some(sep) = sep {
                encode(&mut line, &row, sep, request.protect);
            }
            if let Some(out) = file.as_deref_mut() {
                writeln!(out, "{line}")?;
                continue;
            }
            let size = serde_json::to_vec(&row)?.len() + serde_json::to_vec(&line)?.len() + 4;
            if budget + size > 32 * 1024 {
                ensure!(!items.is_empty(), "單列過長，請用 --files 匯出");
                full = true;
                continue;
            }
            budget += size;
            if sep.is_some() {
                text.push('\n');
                text.push_str(&line);
            }
            items.push(json!(row));
        }
        filled += (kept - before) * missing.len();
        let excluded_missing: Vec<_> = excluded
            .iter()
            .enumerate()
            .filter_map(|(i, name)| (!table.fields.contains_key(*name)).then_some(i))
            .collect();
        sources.push(json!({
            "name":table.name,"rows":table.rows.len(),"kept":kept-before,
            "duplicates":duplicates-prior,"missing":missing,"fields":table.fields.len(),
            "excluded_missing":excluded_missing
        }));
    }
    if file.is_some() {
        return Ok(Value::Null);
    }
    ensure!(request.offset <= kept, "offset 超過輸出筆數");
    let end = request.offset + items.len();
    let mut reply = json!({"mode":mode,"summary":{"total":total,"kept":kept,"duplicates":duplicates,
        "filled":filled,"sources":tables.len(),"columns":columns.len()},"sources":sources,
        "columns":columns,"excluded":excluded,"items":items,"offset":request.offset,
        "page_size":if full { items.len() } else { limit },
        "next_offset":(end<kept).then_some(end)});
    if sep.is_some() {
        reply["text"] = Value::String(text);
    }
    ensure!(
        crate::tool_result::bounded_json_size(&reply, 60 * 1024).is_some(),
        "欄名與資料過長，請降低 limit 或用 --files 匯出"
    );
    Ok(reply)
}

pub(crate) fn calculate(raw: &str) -> Result<Value> {
    ensure!(
        raw.len() <= super::MAX_INPUT,
        "請求上限 64 KiB，較大的資料請用 --files"
    );
    stack(serde_json::from_str(raw)?, None)
}

fn read(mut input: impl Read, max: usize) -> Result<String> {
    let mut text = String::new();
    input
        .by_ref()
        .take((max + 1) as u64)
        .read_to_string(&mut text)?;
    ensure!(text.len() <= max, "輸入超過 {} KiB", max / 1024);
    Ok(text)
}

pub(super) fn cli(args: &[String]) -> Result<()> {
    match args {
        [a] if a == "--help" || a == "-h" => println!("{USAGE}\n{HELP}"),
        [flag, rest @ ..] if flag == "--files" => {
            let mut req = Request::default();
            let mut args = rest.iter();
            let mut paths = Vec::new();
            while let Some(arg) = args.next() {
                match arg.as_str() {
                    "--mode" if req.mode.is_none() => {
                        req.mode = Some(args.next().context(USAGE)?.clone())
                    }
                    "--to" if req.to.is_none() => {
                        req.to = Some(args.next().context(USAGE)?.clone())
                    }
                    "--source-column" if req.source_column.is_none() => {
                        req.source_column = Some(args.next().context(USAGE)?.clone())
                    }
                    "--dedup" => req.dedup = true,
                    "--protect" => req.protect = true,
                    "--" => {
                        paths.extend(args);
                        break;
                    }
                    s if s.starts_with('-') => bail!("{USAGE}"),
                    _ => paths.push(arg),
                }
            }
            ensure!((2..=MAX_SOURCES).contains(&paths.len()), "{USAGE}");
            req.to.get_or_insert_with(|| "csv".into());
            for path in paths {
                let path = Path::new(path);
                let name = path
                    .file_name()
                    .and_then(|s| s.to_str())
                    .context("檔名無效")?
                    .to_owned();
                let text = read(
                    File::open(path).with_context(|| format!("無法開啟「{name}」"))?,
                    MAX_BYTES,
                )
                .with_context(|| format!("無法讀取「{name}」"))?;
                let ext = path
                    .extension()
                    .and_then(|s| s.to_str())
                    .unwrap_or("")
                    .to_ascii_lowercase();
                let format = match ext.as_str() {
                    "tsv" | "csv" => ext,
                    "jsonl" | "ndjson" => "jsonl".into(),
                    "json"
                        if text
                            .trim_start_matches('\u{feff}')
                            .trim_start()
                            .strip_prefix('[')
                            .is_some_and(|s| s.trim_start().starts_with('{')) =>
                    {
                        "records".into()
                    }
                    "json" => "json".into(),
                    _ => bail!("請提供 CSV、TSV、JSON 或 JSONL 檔案"),
                };
                req.tables.push(Input {
                    name,
                    format: Some(format),
                    text,
                });
            }
            let mut out = io::BufWriter::new(io::stdout().lock());
            stack(req, Some(&mut out))?;
            out.flush()?;
        }
        [] => println!(
            "{}",
            calculate(&read(io::stdin().lock(), super::MAX_INPUT)?)?
        ),
        [s] if s == "-" => println!(
            "{}",
            calculate(&read(io::stdin().lock(), super::MAX_INPUT)?)?
        ),
        [s] => println!("{}", calculate(s)?),
        _ => bail!("{USAGE}"),
    }
    Ok(())
}
