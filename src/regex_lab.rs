//! 小型文字的正規表示式測試。桌面、CLI 及 MCP 共用 Rust 引擎與字元座標。
use anyhow::{Context, Result, bail, ensure};
use regex::RegexBuilder;
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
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
    #[serde(default)]
    records: bool,
    #[serde(default)]
    offset: usize,
}

fn evaluate(req: Request, stop: Option<&AtomicBool>, until: Option<Instant>) -> Result<Value> {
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
    ensure!(
        req.text.len() <= 32768 && (1..=1024).contains(&req.pattern.len()),
        "文字上限 32 KiB，模式須為 1 至 1024 位元組"
    );
    ensure!(
        req.flags.bytes().all(|b| b"ims".contains(&b)),
        "旗標僅接受 i、m、s"
    );
    ensure!(
        req.replacement.as_ref().is_none_or(|s| s.len() <= 512),
        "取代範本上限 512 位元組"
    );
    ensure!(
        !req.records || req.replacement.is_none(),
        "擷取和取代不能同時使用"
    );
    let re = RegexBuilder::new(&req.pattern)
        .case_insensitive(req.flags.contains('i'))
        .multi_line(req.flags.contains('m'))
        .dot_matches_new_line(req.flags.contains('s'))
        .size_limit(1024 * 1024)
        .dfa_size_limit(1024 * 1024)
        .build()?;
    ensure!(re.captures_len() <= 33, "捕獲群組上限 32 個");
    // 每個位置只轉換一次，包含巢狀群組和零寬度比對。
    let mut indices = vec![0u32; req.text.len() + 1];
    for (i, (byte, c)) in req.text.char_indices().enumerate() {
        indices[byte + c.len_utf8()] = i as u32 + 1;
    }
    // 具名捕獲直接成為欄名，未命名的使用 $序號。沒有群組時保留整筆。
    let columns = re
        .capture_names()
        .take(if req.records { re.captures_len() } else { 0 })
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
    let mut preview = String::new();
    for cap in re.captures_iter(&req.text) {
        check()?;
        ensure!(count < 2048, "比對超過 2048 筆，請縮小範圍");
        let m = cap.get(0).unwrap();
        if count >= req.offset && matches.len() < PAGE {
            let spans = cap
                .iter()
                .map(|g| g.map(|g| [indices[g.start()], indices[g.end()]]))
                .collect::<Vec<_>>();
            matches.push(json!({"text":m.as_str(),"spans":spans}));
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
        if let Some(template) = &req.replacement {
            preview.push_str(&req.text[tail..m.start()]);
            cap.expand(template, &mut preview);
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
        "preview":req.replacement.map(|_|preview)});
    if req.records {
        result["records"] = Value::Array(records);
    }
    Ok(result)
}

pub(crate) fn extract(
    text: &str,
    pattern: String,
    flags: String,
    stop: Option<&AtomicBool>,
) -> Result<String> {
    let request = Request {
        text: text.to_owned(),
        pattern,
        flags,
        records: true,
        ..Default::default()
    };
    Ok(serde_json::to_string(
        &evaluate(request, stop, None)?["records"],
    )?)
}

pub(crate) fn tool(raw: &str, stop: Option<&AtomicBool>, until: Option<Instant>) -> Result<Value> {
    ensure!(raw.len() <= 256 * 1024, "參數過長");
    evaluate(serde_json::from_str(raw)?, stop, until)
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
            "agenticos --regex 模式 [--flags ims] [--replace 取代範本 | --records] [--offset 起始筆數]\n從標準輸入讀取 UTF-8 文字，輸出 JSON。省略全部參數時從標準輸入讀取 JSON 要求。\ni 忽略大小寫，m 多行，s 讓點號比對換行。--records 將所有比對的捕獲群組輸出為 records 物件陣列。取代可用 $1、${{name}}、$$。"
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
            if key == "--records" {
                req.records = true;
                continue;
            }
            let value = options.next().context("缺少選項值")?;
            match key.as_str() {
                "--flags" => req.flags = value.clone(),
                "--replace" => req.replacement = Some(value.clone()),
                "--offset" => req.offset = value.parse().context("起始筆數無效")?,
                _ => bail!("未知選項"),
            }
        }
        req.text = input()?;
        evaluate(req, None, None)?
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
