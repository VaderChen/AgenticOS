//! 小型文字的正規表示式測試。桌面、CLI 及 MCP 共用 Rust 引擎與字元座標。
use anyhow::{Context, Result, bail, ensure};
use crate::data::transform::{InvalidSetting, setting};
use regex::RegexBuilder;
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
    fmt::Write,
    io::{self, Read},
    sync::atomic::{AtomicBool, Ordering},
    time::{Duration, Instant},
};

pub(crate) const ID: &str = "development.regex";
const PAGE: usize = 40;

#[derive(Deserialize, Default)]
#[serde(deny_unknown_fields)]
struct Request {
    pattern: String,
    text: String,
    #[serde(default)]
    flags: String,
    replacement: Option<String>,
    #[serde(default, deserialize_with = "only_string")]
    format: Option<String>,
    #[serde(default, deserialize_with = "only_string")]
    only: Option<String>,
    #[serde(default)]
    records: bool,
    #[serde(default, deserialize_with = "only_string")]
    frequency: Option<String>,
    #[serde(default, deserialize_with = "only_string")]
    values: Option<String>,
    #[serde(default, deserialize_with = "only_string")]
    unique: Option<String>,
    #[serde(default)]
    csv: bool,
    #[serde(default)]
    split: bool,
    lines: Option<LineMode>,
    #[serde(default)]
    context: usize,
    before_context: Option<usize>,
    after_context: Option<usize>,
    #[serde(default)]
    line_numbers: bool,
    #[serde(default)]
    offset: usize,
}

#[derive(Clone, Copy, Deserialize)]
#[serde(rename_all = "lowercase")]
pub(crate) enum LineMode {
    Keep,
    Exclude,
}

const MAX_CONTEXT: usize = 20;

// 比對時去除行尾，輸出從原文切片，保留混合換行以及檔尾狀態。
// 僅記錄最近幾行的起點。若前後文重疊，就從上次複製的尾端繼續。
fn filter_lines(
    req: &Request,
    mode: LineMode,
    re: &regex::Regex,
    indices: &[u32],
    check: impl Fn() -> Result<()>,
) -> Result<Value> {
    let mut starts = [0; MAX_CONTEXT + 1];
    let mut preview = String::new();
    let mut matches = Vec::new();
    let (mut cursor, mut copied, mut through) = (0, 0, 0);
    let (mut line, mut count) = (0, 0);
    while cursor < req.text.len() {
        check()?;
        let start = cursor;
        let rest = &req.text[start..];
        let end = start + rest.find(['\r', '\n']).unwrap_or(rest.len());
        cursor = end
            + match req.text.as_bytes().get(end..) {
                Some([b'\r', b'\n', ..]) => 2,
                Some([_, ..]) => 1,
                _ => 0,
            };
        starts[line % starts.len()] = start;
        let text = &req.text[start..end];
        let selected = re.is_match(text) == matches!(mode, LineMode::Keep);
        if selected {
            through = line + req.after_context.unwrap_or(req.context) + 1;
            if !indices.is_empty() && count >= req.offset && matches.len() < PAGE {
                matches.push(
                    json!({"line":line+1,"text":text,"spans":[[indices[start],indices[end]]]}),
                );
            }
            count += 1;
        }
        if line < through {
            // copied 是第一個尚未輸出的行索引。只從環形緩衝區補上缺少的前文。
            let first = if selected {
                line.saturating_sub(req.before_context.unwrap_or(req.context)).max(copied)
            } else {
                line
            };
            if req.line_numbers {
                for i in first..=line {
                    let last = i == line;
                    let stop = if last { cursor } else { starts[(i + 1) % starts.len()] };
                    let separator = if selected && last { ':' } else { '-' };
                    write!(preview, "{}{separator}{}", i + 1, &req.text[starts[i % starts.len()]..stop])?;
                    ensure!(preview.len() <= 65536, "含行號的篩選結果超過 64 KiB");
                }
            } else {
                preview.push_str(&req.text[starts[first % starts.len()]..cursor]);
            }
            copied = line + 1;
        }
        line += 1;
    }
    ensure!(req.offset <= count, "起始筆數超出選取行數");
    let next = req.offset + matches.len();
    Ok(
        json!({"count":count,"offset":req.offset,"next_offset":(next<count).then_some(next),
        "groups":[null],"matches":matches,"preview":preview}),
    )
}

// 省略可全部取代，但明確傳入 null 或空字串時不可誤作全選。
pub(crate) fn only_string<'de, D: serde::Deserializer<'de>>(d: D) -> Result<Option<String>, D::Error> {
    String::deserialize(d).map(Some)
}

const MAX_MATCHES: usize = 2048;

fn selection(raw: &str) -> Result<Vec<bool>> {
    ensure!(raw.len() <= 4096, "取代筆次上限 4096 位元組");
    let number = |s: &str| -> Result<usize> {
        let s = s.trim();
        ensure!(s.bytes().all(|b| b.is_ascii_digit()), "請輸入筆次，例如 2,4-6");
        let n: usize = s.parse().context("請輸入筆次，例如 2,4-6")?;
        ensure!((1..=MAX_MATCHES).contains(&n), "取代筆次須介於 1 至 2048");
        Ok(n)
    };
    let mut selected = Vec::new();
    for part in raw.split(',') {
        let (a, b) = part.split_once('-').unwrap_or((part, part));
        let (first, last) = (number(a)?, number(b)?);
        ensure!(first <= last, "取代筆次範圍不可倒置");
        if last > selected.len() {
            selected.resize(last, false);
        }
        selected[first - 1..last].fill(true);
    }
    Ok(selected)
}

struct Compiled {
    re: regex::Regex,
    group: Option<usize>,
    selected: Option<Vec<bool>>,
    literal: bool,
}

fn compile(req: &Request) -> Result<Compiled> {
    ensure!(
        (1..=1024).contains(&req.pattern.len()),
        InvalidSetting("pattern", "模式須為 1 至 1024 位元組".into())
    );
    ensure!(
        req.flags.bytes().all(|b| b"imsl".contains(&b)),
        InvalidSetting("flags", "旗標僅接受 i、m、s、l".into())
    );
    ensure!(
        req.replacement.iter().chain(&req.format).all(|s| s.len() <= 512),
        InvalidSetting(if req.format.is_some() { "template" } else { "replacement" }, "範本上限 512 位元組".into())
    );
    ensure!(
        u8::from(req.records)
            + u8::from(req.frequency.is_some())
            + u8::from(req.values.is_some())
            + u8::from(req.unique.is_some())
            + u8::from(req.csv)
            + u8::from(req.split)
            + u8::from(req.lines.is_some())
            + u8::from(req.replacement.is_some())
            + u8::from(req.format.is_some())
            <= 1,
        "統計、篩行、擷取、切分與取代只能選一種"
    );
    ensure!(!req.line_numbers || req.lines.is_some(), "僅篩行可加上原文行號");
    ensure!(
        req.context <= MAX_CONTEXT
            && req.before_context.into_iter().chain(req.after_context).all(|n| n <= MAX_CONTEXT)
            && (matches!(req.lines, Some(LineMode::Keep))
                || (req.context == 0 && req.before_context.is_none() && req.after_context.is_none())),
        "僅保留符合行可指定前後文，最多 20 行"
    );
    ensure!(req.only.is_none() || req.replacement.is_some(), "指定筆次需要取代範本");
    ensure!(req.format.as_deref() != Some(""), InvalidSetting("template", "請輸入擷取範本".into()));
    let selected = setting("only", req.only.as_deref().map(selection).transpose())?;
    let literal = req.flags.contains('l');
    let escaped;
    let pattern = if literal {
        escaped = regex::escape(&req.pattern);
        escaped.as_str()
    } else {
        req.pattern.as_str()
    };
    let re = RegexBuilder::new(pattern)
        .case_insensitive(req.flags.contains('i'))
        .multi_line(req.flags.contains('m'))
        .dot_matches_new_line(req.flags.contains('s'))
        .size_limit(1024 * 1024)
        .dfa_size_limit(1024 * 1024)
        .build()?;
    ensure!(re.captures_len() <= 33, InvalidSetting("pattern", "捕獲群組上限 32 個".into()));
    let group = req.frequency.as_ref().or(req.values.as_ref()).or(req.unique.as_ref()).map(|key| {
        let key = key.as_str();
        let index = if !key.is_empty() && key.bytes().all(|b| b.is_ascii_digit()) {
            key.parse::<usize>().ok().filter(|&i| i < re.captures_len())
        } else {
            re.capture_names().position(|name| name == Some(key))
        };
        setting("group", index.context("捕獲群組無效，請輸入 0、群組編號或名稱"))
    }).transpose()?;
    Ok(Compiled { re, group, selected, literal })
}

fn evaluate(
    req: Request,
    stop: Option<&AtomicBool>,
    until: Option<Instant>,
    details: bool,
    prepared: Option<Compiled>,
) -> Result<Value> {
    let deadline = Instant::now() + Duration::from_secs(3);
    let deadline = until.map_or(deadline, |end| end.min(deadline));
    let check = || -> Result<()> {
        ensure!(
            !stop.is_some_and(|flag| flag.load(Ordering::Acquire)),
            "已取消"
        );
        ensure!(Instant::now() < deadline, "比對逾時，請縮小範圍");
        Ok(())
    };
    check()?;
    ensure!(req.text.len() <= 32768, "文字上限 32 KiB");
    let Compiled { re, group, selected, literal } = match prepared {
        Some(compiled) => compiled,
        None => compile(&req)?,
    };
    check()?;
    // 借用原文，未參與的群組與空字串分開計數。保留首次出現的順序以處理同票。
    let mut values = Vec::new();
    let mut counts = std::collections::HashMap::new();
    // 每個位置只轉換一次，包含巢狀群組和零寬度比對。
    let mut indices = Vec::new();
    if details {
        indices.resize(req.text.len() + 1, 0u32);
        for (i, (byte, c)) in req.text.char_indices().enumerate() {
            indices[byte + c.len_utf8()] = i as u32 + 1;
        }
    }
    if let Some(mode) = req.lines {
        return filter_lines(&req, mode, &re, &indices, check);
    }
    // 具名捕獲直接成為欄名，未命名的使用 $序號。沒有群組時保留整筆。
    let columns = re
        .capture_names()
        .take(if req.records || req.csv { re.captures_len() } else { 0 })
        .enumerate()
        .skip(usize::from(re.captures_len() > 1))
        .map(|(i, name)| {
            (
                i,
                name.map(str::to_owned).unwrap_or_else(|| format!("${i}")),
            )
        })
        .collect::<Vec<_>>();
    let mut records = Vec::new();
    let mut bytes = 2usize;
    let mut encoded = Vec::new();
    let mut matches = Vec::new();
    let mut count = 0;
    let mut tail = 0;
    let mut parts = Vec::new();
    let mut preview = String::new();
    if req.csv {
        crate::data::table_tools::write_delimited_row(&mut preview, ',', columns.iter().map(|(_, key)| key.as_str()));
    }
    for cap in re.captures_iter(&req.text) {
        check()?;
        ensure!(count < MAX_MATCHES, "比對超過 2048 筆，請縮小範圍");
        let m = cap.get(0).unwrap();
        if let Some(index) = group {
            let value = cap.get(index).map(|v| v.as_str());
            if req.values.is_some() {
                values.push(value);
            } else {
                let entry = counts.entry(value).or_insert((0usize, count));
                if req.unique.is_some() && entry.0 == 0 {
                    values.push(value);
                }
                entry.0 += 1;
            }
        }
        if req.split {
            parts.push(Value::from(&req.text[tail..m.start()]));
            tail = m.end();
        }
        let chosen = selected.as_ref().is_none_or(|set| set.get(count) == Some(&true));
        if details && count >= req.offset && matches.len() < PAGE {
            let spans = cap
                .iter()
                .map(|g| g.map(|g| [indices[g.start()], indices[g.end()]]))
                .collect::<Vec<_>>();
            let mut item = json!({"text":m.as_str(),"spans":spans});
            if selected.is_some() {
                item["selected"] = json!(chosen);
            }
            matches.push(item);
        }
        if req.csv {
            preview.push('\n');
            let fields = columns.iter().map(|(i, _)| cap.get(*i).map_or("", |m| m.as_str()));
            crate::data::table_tools::write_delimited_row(&mut preview, ',', fields);
            ensure!(preview.len() <= 65536, "CSV 擷取結果超過 64 KiB");
        }
        if req.records {
            bytes += 2 + usize::from(count != 0);
            let mut row = serde_json::Map::new();
            for (index, key) in &columns {
                let field = cap.get(*index).map(|v| v.as_str());
                // 重用暫存區，將跳脫後的位元組與 JSON 標點算入上限。
                encoded.clear();
                serde_json::to_writer(&mut encoded, &field)?;
                bytes += key.len() + 3 + encoded.len() + usize::from(!row.is_empty());
                ensure!(bytes <= 65536, "擷取結果超過 64 KiB");
                row.insert(key.clone(), Value::from(field));
            }
            records.push(Value::Object(row));
        }
        if let Some(template) = &req.format {
            // 即使前一筆展開成空字串，也保留兩筆之間的分隔。
            if count != 0 {
                preview.push('\n');
            }
            cap.expand(template, &mut preview);
            ensure!(preview.len() <= 65536, "範本擷取結果超過 64 KiB");
        }
        if let Some(template) = req.replacement.as_ref().filter(|_| chosen) {
            preview.push_str(&req.text[tail..m.start()]);
            if literal {
                preview.push_str(template);
            } else {
                cap.expand(template, &mut preview);
            }
            ensure!(preview.len() <= 65536, "取代結果超過 64 KiB");
            tail = m.end();
        }
        count += 1;
    }
    check()?;
    ensure!(req.offset <= count, "起始筆數超出比對範圍");
    if req.replacement.is_some() {
        preview.push_str(&req.text[tail..]);
        ensure!(preview.len() <= 65536, "取代結果超過 64 KiB");
    }
    let end = req.offset + matches.len();
    let mut result = json!({"count":count,"offset":req.offset,"next_offset":(end<count).then_some(end),
        "groups":re.capture_names().collect::<Vec<_>>(),"matches":matches,
        "preview":(req.csv || req.format.is_some() || req.replacement.is_some()).then_some(preview)});
    if let Some(set) = selected {
        ensure!(set.len() <= count, "指定的取代筆次超出比對範圍");
        result["selected_count"] = json!(set.iter().filter(|&&v| v).count());
    }
    if req.values.is_some() || req.unique.is_some() {
        ensure!(serde_json::to_vec(&values)?.len() <= 65536, "群組清單超過 64 KiB");
        result["values"] = json!(values);
    }
    if req.frequency.is_some() {
        let mut rows: Vec<_> = counts.into_iter().collect();
        rows.sort_unstable_by_key(|&(_, (n, first))| (std::cmp::Reverse(n), first));
        let rows: Vec<_> = rows.into_iter()
            .map(|(value, (n, _))| json!({"value":value,"count":n}))
            .collect();
        ensure!(serde_json::to_vec(&rows)?.len() <= 65536, "統計結果超過 64 KiB");
        result["frequencies"] = Value::Array(rows);
    }
    if req.records {
        result["records"] = Value::Array(records);
    }
    if req.split {
        parts.push(Value::from(&req.text[tail..]));
        ensure!(
            serde_json::to_vec(&parts)?.len() <= 65536,
            "切分結果超過 64 KiB"
        );
        result["parts"] = Value::Array(parts);
    }
    Ok(result)
}

pub(crate) enum Transform {
    Frequency(String),
    Values(String, bool),
    Records,
    Csv,
    Split,
    Format(String),
    Replace(String, Option<String>),
    Lines(LineMode, usize, Option<usize>, Option<usize>, bool),
}

pub(crate) struct Prepared {
    request: Request,
    compiled: Compiled,
    key: &'static str,
}

pub(crate) fn prepare(
    pattern: String,
    flags: String,
    mode: Transform,
) -> Result<Prepared> {
    let mut request = Request {
        pattern,
        flags,
        ..Default::default()
    };
    let key = match mode {
        Transform::Values(group, unique) => {
            if unique {
                request.unique = Some(group);
            } else {
                request.values = Some(group);
            }
            "values"
        }
        Transform::Frequency(group) => {
            request.frequency = Some(group);
            "frequencies"
        }
        Transform::Records => {
            request.records = true;
            "records"
        }
        Transform::Csv => {
            request.csv = true;
            "preview"
        }
        Transform::Split => {
            request.split = true;
            "parts"
        }
        Transform::Lines(mode, context, before, after, line_numbers) => {
            request.lines = Some(mode);
            request.line_numbers = line_numbers;
            request.context = context;
            request.before_context = before;
            request.after_context = after;
            "preview"
        }
        Transform::Format(template) => {
            request.format = Some(template);
            "preview"
        }
        Transform::Replace(template, only) => {
            request.only = only;
            request.replacement = Some(template);
            "preview"
        }
    };
    // 解析器錯誤可能帶有原始模式，工具預檢只回報錯誤類別。
    let compiled = compile(&request).map_err(|err| {
        if err.is::<regex::Error>() {
            anyhow::Error::new(InvalidSetting("pattern", "正規表示式語法錯誤或編譯超過上限".into()))
        } else {
            err
        }
    })?;
    Ok(Prepared { request, compiled, key })
}

impl Prepared {
    pub(crate) fn apply(mut self, text: &str, stop: Option<&AtomicBool>) -> Result<String> {
        ensure!(text.len() <= 32768, "文字上限 32 KiB");
        self.request.text.push_str(text);
        match evaluate(self.request, stop, None, false, Some(self.compiled))?[self.key].take() {
            Value::String(text) => Ok(text),
            array => Ok(serde_json::to_string(&array)?),
        }
    }
}

pub(crate) fn tool(raw: &str, stop: Option<&AtomicBool>, until: Option<Instant>) -> Result<Value> {
    ensure!(raw.len() <= 256 * 1024, "參數過長");
    evaluate(serde_json::from_str(raw)?, stop, until, true, None)
}

fn input() -> Result<String> {
    let mut raw = String::new();
    io::stdin().take(256 * 1024 + 1).read_to_string(&mut raw)?;
    ensure!(raw.len() <= 256 * 1024, "輸入過長");
    Ok(raw)
}

pub fn cli(args: &[String]) -> Result<()> {
    if args == ["--help"] || args == ["-h"] {
        println!(
            "agenticos --regex 模式 [--flags imsl] [--replace 取代範本 [--only 2,4-6] | --format 擷取範本 | --values 群組 | --unique 群組 | --frequency 群組 | --records | --csv | --split | --lines keep|exclude] [--context 行數] [--line-numbers] [--before-context 行數] [--after-context 行數] [--offset 起始筆數]\n從標準輸入讀取 UTF-8 文字，輸出 JSON。省略全部參數時從標準輸入讀取 JSON 要求。\ni 忽略大小寫，m 多行，s 讓點號比對換行，l 以純文字搜尋和取代（--format 仍展開範本）。--values 依序擷取群組至 values，--unique 僅保留首次出現的值。--frequency 用 0 統計完整比對或指定群組編號、名稱，依次數遞減回傳 frequencies。--records 將所有比對的捕獲群組輸出為 records 物件陣列。--csv 將群組依模式順序輸出為含欄名的 CSV，結果在 preview。--split 依比對切分為 parts 字串陣列，保留空欄。--lines keep 保留符合行，可加 --context 設定前後行數，--before-context 與 --after-context 分別覆寫前文、後文，各限 0 至 20。--lines exclude 排除符合行。兩者皆可加 --line-numbers，選取行以原行號和冒號開頭，前後文使用連字號。逐行比對，preview 保留原換行。--only 依全文比對順序指定筆次，從 1 起算。--format 僅輸出各筆符合的範本展開結果，以換行分隔。範本可用 $1、${{name}}、$$。"
        );
        return Ok(());
    }
    let value = if let Some((pattern, options)) = args.split_first() {
        let mut req = Request {
            pattern: pattern.clone(),
            ..Default::default()
        };
        let mut options = options.iter();
        while let Some(key) = options.next() {
            if key == "--line-numbers" {
                ensure!(!req.line_numbers, "不可重複指定 --line-numbers");
                req.line_numbers = true;
                continue;
            }
            if key == "--split" {
                req.split = true;
                continue;
            }
            if key == "--csv" {
                req.csv = true;
                continue;
            }
            if key == "--records" {
                req.records = true;
                continue;
            }
            let value = options.next().context("缺少選項值")?;
            match key.as_str() {
                "--values" if req.values.is_none() => req.values = Some(value.clone()),
                "--unique" if req.unique.is_none() => req.unique = Some(value.clone()),
                "--frequency" if req.frequency.is_none() => req.frequency = Some(value.clone()),
                "--lines" => {
                    ensure!(req.lines.is_none(), "不可重複指定 --lines");
                    req.lines = Some(match value.as_str() {
                        "keep" => LineMode::Keep,
                        "exclude" => LineMode::Exclude,
                        _ => bail!("--lines 請選 keep 或 exclude"),
                    });
                }
                "--before-context" => req.before_context = Some(value.parse().context("前文行數無效")?),
                "--after-context" => req.after_context = Some(value.parse().context("後文行數無效")?),
                "--context" => req.context = value.parse().context("前後文行數無效")?,
                "--flags" => req.flags = value.clone(),
                "--only" if req.only.is_none() => req.only = Some(value.clone()),
                "--format" if req.format.is_none() => req.format = Some(value.clone()),
                "--replace" => req.replacement = Some(value.clone()),
                "--offset" => req.offset = value.parse().context("起始筆數無效")?,
                _ => bail!("未知選項"),
            }
        }
        req.text = input()?;
        evaluate(req, None, None, true, None)?
    } else {
        tool(&input()?, None, None)?
    };
    println!("{value}");
    Ok(())
}

pub fn ui() -> Result<()> {
    let result = input()
        .and_then(|raw| tool(&raw, None, None))
        .unwrap_or_else(|e| json!({"error":e.to_string()}));
    println!("{result}");
    Ok(())
}
