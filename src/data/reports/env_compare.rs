//! 只解讀傳入的單行設定。回覆及錯誤均不包含設定值，也不讀取程序環境。
use super::MAX_INPUT;
use anyhow::{Result, anyhow, bail, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
    borrow::Cow,
    collections::BTreeMap,
    fs::File,
    io::{self, Read},
};

pub(crate) const ID: &str = "development.env-compare";
pub(crate) const HELP: &str = r#"比對兩份 .env 文字。request 是 JSON 字串，例如 {"base":"PORT=80\nMODE=dev","target":"PORT=81","filter":"review"}。請先移除敏感資料。不讀路徑或系統環境，不展開變數，不傳回值。單行 KEY=value，支援 export、引號與註解，重複名稱取最後一行。每側最多 512 筆，總請求最多 64 KiB。filter 可選 all（預設）、review（有差異、重複或目標空值）、missing、extra、changed、same、duplicates、empty。行號從 1 起。summary 涵蓋全部名稱。limit 為 1 到 50，預設 20，依通道容量調整 page_size，將 next_offset 作為 offset 續查。"#;

#[derive(Default, Deserialize)]
#[serde(default, deny_unknown_fields)]
struct Request {
    base: String,
    target: String,
    filter: Option<String>,
    limit: Option<usize>,
    offset: usize,
}

#[derive(Default)]
struct Setting<'a> {
    value: Cow<'a, str>,
    lines: Vec<usize>,
}

fn value(text: &str) -> Option<Cow<'_, str>> {
    let text = text.trim();
    let quote = match text.chars().next() {
        Some(c @ ('\'' | '"')) => c,
        Some('#') => return Some(Cow::Borrowed("")),
        _ => {
            let end = text
                .match_indices('#')
                .find(|(i, _)| text[..*i].ends_with(char::is_whitespace))
                .map_or(text.len(), |(i, _)| i);
            return Some(Cow::Borrowed(text[..end].trim_end()));
        }
    };
    let mut result = String::new();
    let mut chars = text[1..].chars();
    while let Some(c) = chars.next() {
        if c == quote {
            let rest = chars.as_str().trim_start();
            return (rest.is_empty() || rest.starts_with('#')).then_some(Cow::Owned(result));
        }
        if quote == '"' && c == '\\' {
            let escaped = match chars.next()? {
                'n' => '\n',
                'r' => '\r',
                't' => '\t',
                escaped @ ('"' | '\\') => escaped,
                other => {
                    result.push('\\');
                    other
                }
            };
            result.push(escaped);
        } else {
            result.push(c);
        }
    }
    None
}

fn parse<'a>(text: &'a str, side: &str) -> Result<BTreeMap<&'a str, Setting<'a>>> {
    let mut settings = BTreeMap::<_, Setting>::new();
    let mut count = 0;
    for (index, raw) in text
        .strip_prefix('\u{feff}')
        .unwrap_or(text)
        .lines()
        .enumerate()
    {
        let line = index + 1;
        ensure!(
            !raw.contains(['\0', '\r']),
            "{side}第 {line} 行含不支援的控制字元"
        );
        let mut row = raw.trim_start();
        if row.is_empty() || row.starts_with('#') {
            continue;
        }
        count += 1;
        ensure!(count <= 512, "{side}最多 512 筆設定");
        if let Some(tail) = row
            .strip_prefix("export")
            .filter(|s| s.starts_with(char::is_whitespace) && !s.trim_start().starts_with('='))
        {
            row = tail.trim_start();
        }
        let Some((name, raw_value)) = row.split_once('=') else {
            bail!("{side}第 {line} 行缺少等號");
        };
        let name = name.trim_end();
        ensure!(
            (1..=64).contains(&name.len())
                && !name.as_bytes()[0].is_ascii_digit()
                && name.bytes().all(|c| c.is_ascii_alphanumeric() || c == b'_'),
            "{side}第 {line} 行變數名稱無效"
        );
        let setting = settings.entry(name).or_default();
        setting.value =
            value(raw_value).ok_or_else(|| anyhow!("{side}第 {line} 行引號或尾端格式錯誤"))?;
        setting.lines.push(line);
    }
    Ok(settings)
}

fn report(req: Request) -> Result<Value> {
    ensure!(
        req.base.len() + req.target.len() <= MAX_INPUT,
        "設定文字合計超過 64 KiB"
    );
    let filter = req.filter.as_deref().unwrap_or("all");
    ensure!(
        matches!(
            filter,
            "all" | "review" | "missing" | "extra" | "changed" | "same" | "duplicates" | "empty"
        ),
        "請核對篩選狀態"
    );
    let limit = req.limit.unwrap_or(20);
    ensure!((1..=50).contains(&limit), "每頁須為 1 到 50 筆");
    let base = parse(&req.base, "基準")?;
    let target = parse(&req.target, "目標")?;
    let names = base
        .keys()
        .chain(target.keys())
        .copied()
        .collect::<std::collections::BTreeSet<_>>();
    ensure!(!names.is_empty(), "請提供至少一筆設定");
    // 每行最多五位數加分隔符號，保留所有重複定義的行號。每頁連同通道標頭小於 16 KiB。
    let lines: usize = base
        .values()
        .chain(target.values())
        .map(|e| e.lines.len())
        .sum();
    let page_size = limit.min((15 * 1024 - lines * 6) / 192);
    let mut counts = BTreeMap::from([
        ("missing", 0),
        ("extra", 0),
        ("changed", 0),
        ("same", 0),
        ("duplicates", 0),
        ("empty", 0),
        ("review", 0),
        ("total", names.len()),
    ]);
    let mut items = Vec::new();
    let mut matched = 0;
    for key in names {
        let a = base.get(key);
        let b = target.get(key);
        let status = match (a, b) {
            (None, _) => "extra",
            (_, None) => "missing",
            (Some(x), Some(y)) if x.value == y.value => "same",
            _ => "changed",
        };
        let duplicates = a.into_iter().chain(b).any(|x| x.lines.len() > 1);
        let empty = b.is_some_and(|x| x.value.is_empty());
        let review = status != "same" || duplicates || empty;
        *counts.entry(status).or_default() += 1;
        for (flag, on) in [
            ("duplicates", duplicates),
            ("empty", empty),
            ("review", review),
        ] {
            *counts.entry(flag).or_default() += usize::from(on);
        }
        if filter == "all"
            || filter == status
            || (filter == "review" && review)
            || (filter == "duplicates" && duplicates)
            || (filter == "empty" && empty)
        {
            if matched >= req.offset && items.len() < page_size {
                let numbers = |setting: Option<&Setting>| {
                    setting.map(|s| s.lines.clone()).unwrap_or_default()
                };
                items.push(json!({"name":key,"status":status,"base_lines":numbers(a),"target_lines":numbers(b),
                    "target_empty":empty,"duplicate":duplicates}));
            }
            matched += 1;
        }
    }
    ensure!(req.offset <= matched, "起始索引超過符合筆數");
    let next = req.offset + items.len();
    Ok(
        json!({"summary":counts,"filter":filter,"matched":matched,"offset":req.offset,
              "page_size":page_size,"next_offset":(next<matched).then_some(next),"items":items}),
    )
}

pub(crate) fn calculate(input: &str) -> Result<Value> {
    ensure!(input.len() <= MAX_INPUT, "請求超過 64 KiB");
    report(serde_json::from_str(input).map_err(|_| anyhow!("環境設定比對請求格式錯誤"))?)
}

fn read(source: impl Read) -> Result<String> {
    let mut text = String::new();
    source
        .take(MAX_INPUT as u64 + 1)
        .read_to_string(&mut text)?;
    ensure!(text.len() <= MAX_INPUT, "輸入超過 64 KiB");
    Ok(text)
}

pub(super) fn cli(args: &[String]) -> Result<()> {
    let (args, check) = match args {
        [args @ .., flag, kind] if flag == "--fail-on" => {
            ensure!(
                matches!(kind.as_str(), "missing" | "review" | "duplicates" | "empty"),
                "請選 missing、review、duplicates 或 empty"
            );
            (args, Some(kind.as_str()))
        }
        _ => (args, None),
    };
    let result = match args {
        [flag] if matches!(flag.as_str(), "-h" | "--help") => {
            println!(
                "agenticos --env-compare [JSON|-] [--fail-on missing|review|duplicates|empty]\nagenticos --env-compare --files 基準檔 目標檔 [篩選 [起始索引]] [--fail-on 條件]\n{HELP}"
            );
            return Ok(());
        }
        [flag, base, target, options @ ..] if flag == "--files" && options.len() <= 2 => {
            let file = |filename: &str| -> Result<String> {
                ensure!(std::fs::metadata(filename)?.is_file(), "請指定一般檔案");
                read(File::open(filename)?)
            };
            report(Request {
                base: file(base)?,
                target: file(target)?,
                filter: options.first().cloned(),
                offset: options.get(1).map(|s| s.parse()).transpose()?.unwrap_or(0),
                limit: None,
            })?
        }
        [] => calculate(&read(io::stdin())?)?,
        [arg] if arg == "-" => calculate(&read(io::stdin())?)?,
        [arg] => calculate(arg)?,
        _ => bail!("請提供 JSON、標準輸入或 --files 基準檔 目標檔"),
    };
    println!("{result}");
    if let Some(kind) = check {
        ensure!(result["summary"][kind] == 0, "環境設定未通過檢查");
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn definitions_are_literal_and_last_wins() -> Result<()> {
        let result = calculate(
            &json!({
                "base":"# 註解\nexport A=local\nB=1\nA='a #b'\nC=$HOME",
                "target":"A=\"a #b\" # 描述\nB=\nC='$HOME'\nD=example",
                "filter":"review"
            })
            .to_string(),
        )?;
        assert_eq!(
            result["summary"],
            json!({"total":4,"same":2,"extra":1,"missing":0,
            "changed":1,"empty":1,"duplicates":1,"review":3})
        );
        assert_eq!(result["items"][0]["base_lines"], json!([2, 4]));
        assert_eq!(result["items"][0]["status"], "same");
        assert!(!result.to_string().contains("example"));
        Ok(())
    }

    #[test]
    fn errors_do_not_print_assignments() {
        for text in [
            "MARKER",
            "MARKER=\"incomplete",
            "A='x' MARKER",
            "A=\0MARKER",
        ] {
            let error = calculate(&json!({"base":text}).to_string()).unwrap_err();
            assert!(!format!("{error:#}").contains("MARKER"));
        }
    }
}
