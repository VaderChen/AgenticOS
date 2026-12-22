//! 測試報告的共用命令列。只有檔案參數能開啟路徑，工具請求一律傳入文字。
use anyhow::{Context, Result, bail, ensure};
use serde::de::DeserializeOwned;
use serde_json::{Value, json};
use std::{
    fs::File,
    io::{self, Read},
};

const INPUT: usize = 65536;
const FILE: usize = 8 * 1024 * 1024;

pub(super) fn request<T: DeserializeOwned>(raw: &str) -> Result<T> {
    ensure!(
        raw.len() <= INPUT,
        "請求上限為 64 KiB，較大的報告請用檔案模式"
    );
    // 反序列化錯誤可能含有輸入原文，僅提供位置供使用者核對。
    serde_json::from_str(raw).map_err(|e| {
        anyhow::anyhow!(
            "請核對測試報告參數（第 {} 行，第 {} 欄）",
            e.line(),
            e.column()
        )
    })
}

fn read(path: &str, max: usize) -> Result<String> {
    let mut text = String::new();
    let reader: Box<dyn Read> = if path == "-" {
        Box::new(io::stdin().lock())
    } else {
        Box::new(File::open(path).with_context(|| format!("無法開啟 {path}"))?)
    };
    reader.take((max + 1) as u64).read_to_string(&mut text)?;
    ensure!(text.len() <= max, "輸入超過 {} KiB", max / 1024);
    Ok(text)
}

#[derive(Clone, Copy)]
pub(super) enum Kind {
    Number,
    Text,
    Flag,
    Report,
    Series,
}

pub(super) fn run<T: DeserializeOwned>(
    args: &[String],
    usage: &'static str,
    help: &str,
    extra: &[(&str, Kind)],
    // 退出條件、摘要欄位、是否需要基準。篩選與分頁不能改變退出狀態。
    conditions: &[(&str, &str, bool)],
    report: fn(T) -> Result<Value>,
) -> Result<()> {
    use Kind::*;
    let mut args = args.iter().map(String::as_str);
    let (mut inline, mut mode) = (None, None);
    let mut parts = serde_json::Map::new();
    let mut stdin = false;
    let mut series = Vec::new();
    let mut total_bytes = 0;
    let multiple = extra.iter().any(|(_, kind)| matches!(kind, Series));
    while let Some(arg) = args.next() {
        match arg {
            "--help" | "-h" => {
                println!("{usage}\n{help}");
                return Ok(());
            }
            "--fail-on" if mode.is_none() => {
                let name = args.next().context(usage)?;
                mode = Some(conditions.iter().find(|c| c.0 == name).context(usage)?);
            }
            arg if arg.starts_with("--") && inline.is_none() => {
                let key = arg[2..].replace('-', "_");
                ensure!(!parts.contains_key(&key), "{usage}");
                let kind = match arg {
                    "--current" | "--baseline" => Report,
                    "--offset" | "--limit" => Number,
                    "--filter" | "--query" => Text,
                    _ => extra.iter().find(|c| c.0 == arg).context(usage)?.1,
                };
                let value = match kind {
                    Flag => json!(true),
                    Report | Series => {
                        let path = args.next().context(usage)?;
                        ensure!(!stdin || path != "-", "標準輸入只能指定一次");
                        stdin |= path == "-";
                        if matches!(kind, Series) {
                            ensure!(series.len() < 16, "最多 16 輪測試");
                            let xml = read(path, FILE.min(2 * FILE - total_bytes))?;
                            total_bytes += xml.len();
                            series.push(Value::String(xml));
                            continue;
                        }
                        ensure!(!multiple, "{usage}");
                        Value::String(read(path, FILE)?)
                    }
                    Text => json!(args.next().context(usage)?),
                    Number => json!(args.next().context(usage)?.parse::<u64>().context(usage)?),
                };
                parts.insert(key, value);
            }
            arg if (arg == "-" || !arg.starts_with('-'))
                && series.is_empty() && parts.is_empty()
                && inline.is_none() =>
            {
                inline = Some(arg)
            }
            _ => bail!("{usage}"),
        }
    }
    if !series.is_empty() {
        parts.insert("runs".into(), Value::Array(series));
    }
    let input = if parts.is_empty() {
        match inline.unwrap_or("-") {
            "-" => request(&read("-", INPUT)?)?,
            raw => request(raw)?,
        }
    } else {
        ensure!(parts.contains_key(if multiple { "runs" } else { "current" }), "{usage}");
        serde_json::from_value(Value::Object(parts))?
    };
    let output = report(input)?;
    if let Some(&(_, _, true)) = mode {
        ensure!(
            !output["summary"]["baseline_total"].is_null(),
            "此條件需要基準報告"
        );
    }
    println!("{output}");
    if let Some(&(_, key, _)) = mode {
        let result = &output["summary"][key];
        if result.as_bool() == Some(true) || result.as_u64().is_some_and(|n| n > 0) {
            bail!("測試報告觸發退出條件 {key}");
        }
    }
    Ok(())
}
