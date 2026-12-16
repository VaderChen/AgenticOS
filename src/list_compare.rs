//! 依指定欄核對兩份逐行清單。保留首次出現的順序及原始列號。
use anyhow::{Context, Result, bail, ensure};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::{
    collections::HashMap,
    io::{self, Read},
};

pub(crate) const ID: &str = "office.list-compare";
const MAX_BYTES: usize = 1024 * 1024;
const MAX_ROWS: usize = 50_000;
const MAX_ITEM: usize = 1024;
const LINE_SAMPLE: usize = 8;

#[derive(Default, Deserialize, Clone, Copy)]
#[serde(rename_all = "snake_case")]
enum Filter {
    #[default]
    All,
    Different,
    LeftOnly,
    RightOnly,
    Both,
    Duplicates,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    left: String,
    right: String,
    left_column: Option<usize>,
    right_column: Option<usize>,
    #[serde(default)]
    left_header: bool,
    #[serde(default)]
    right_header: bool,
    trim: Option<bool>,
    #[serde(default)]
    ignore_case: bool,
    #[serde(default)]
    filter: Filter,
    #[serde(default)]
    offset: usize,
    limit: Option<usize>,
}

#[derive(Default, Serialize)]
struct Item<'a> {
    value: &'a str,
    counts: [usize; 2],
    lines: [Vec<usize>; 2],
}

impl Item<'_> {
    fn matches(&self, filter: Filter) -> bool {
        let [a, b] = self.counts;
        match filter {
            Filter::All => true,
            Filter::Different => a != b,
            Filter::LeftOnly => b == 0,
            Filter::RightOnly => a == 0,
            Filter::Both => a > 0 && b > 0,
            Filter::Duplicates => a > 1 || b > 1,
        }
    }
}

fn compare(q: Request) -> Result<Value> {
    let limit = q.limit.unwrap_or(50);
    ensure!((1..=100).contains(&limit), "每頁筆數須為 1 至 100");
    let mut items = Vec::new();
    let mut index = HashMap::<String, usize>::new();
    let mut totals = [0usize; 2];
    let mut skipped = [0usize; 2];
    for (side, (text, column, header)) in [
        (&q.left, q.left_column, q.left_header),
        (&q.right, q.right_column, q.right_header),
    ]
    .into_iter()
    .enumerate()
    {
        let col = column.unwrap_or(1);
        ensure!((1..=16384).contains(&col), "欄號須為 1 至 16384");
        ensure!(text.len() <= MAX_BYTES, "每份清單最多 1 MiB");
        let text = text.strip_prefix('\u{feff}').unwrap_or(text);
        for (i, line) in text.split_terminator('\n').enumerate() {
            ensure!(i < MAX_ROWS, "每份清單最多 50000 列");
            if i == 0 && header {
                continue;
            }
            let line = line.strip_suffix('\r').unwrap_or(line);
            if line.trim().is_empty() {
                skipped[side] += 1;
                continue;
            }
            let raw = line.split('\t').nth(col - 1).with_context(|| {
                format!("清單 {} 第 {} 列缺少第 {} 欄", ["A", "B"][side], i + 1, col)
            })?;
            ensure!(
                !raw.chars().any(char::is_control),
                "第 {} 列含控制字元",
                i + 1
            );
            if raw.trim().is_empty() {
                skipped[side] += 1;
                continue;
            }
            let value = if q.trim.unwrap_or(true) {
                raw.trim()
            } else {
                raw
            };
            ensure!(
                value.len() <= MAX_ITEM,
                "第 {} 列比對值超過 1024 位元組",
                i + 1
            );
            let key = if q.ignore_case {
                value.to_lowercase()
            } else {
                value.to_owned()
            };
            let position = *index.entry(key).or_insert_with(|| {
                items.push(Item {
                    value,
                    ..Item::default()
                });
                items.len() - 1
            });
            let item = &mut items[position];
            totals[side] += 1;
            item.counts[side] += 1;
            if item.lines[side].len() < LINE_SAMPLE {
                item.lines[side].push(i + 1)
            }
        }
    }
    let count = |f| items.iter().filter(|x| x.matches(f)).count();
    let matched = count(q.filter);
    // 將長字串的回覆限制在客體通道的單幀大小以內，續頁不丟失任何項目。
    let mut page = Vec::new();
    let mut bytes = 0;
    for item in items
        .iter()
        .filter(|x| x.matches(q.filter))
        .skip(q.offset)
        .take(limit)
    {
        bytes += serde_json::to_vec(item)?.len() + 1;
        if bytes > 12 * 1024 {
            break;
        }
        page.push(item);
    }
    let end = q.offset + page.len();
    Ok(json!({
        "totals":totals, "skipped":skipped, "unique":items.len(),
        "left_only":count(Filter::LeftOnly), "right_only":count(Filter::RightOnly),
        "both":count(Filter::Both), "different":count(Filter::Different),
        "duplicates":count(Filter::Duplicates), "matched":matched,
        "items":page, "next_offset":(end<matched).then_some(end)
    }))
}

pub(crate) fn calculate(input: &str) -> Result<Value> {
    compare(serde_json::from_str(input).context("請提供含 left、right 的清單核對 JSON")?)
}

fn read_text(input: impl Read, limit: usize) -> Result<String> {
    let mut text = String::new();
    input.take(limit as u64 + 1).read_to_string(&mut text)?;
    ensure!(text.len() <= limit, "輸入超過 {limit} 位元組");
    Ok(text)
}

pub fn cli(args: &[String]) -> Result<()> {
    let result = match args {
        [flag] if flag == "--help" || flag == "-h" => {
            println!(
                "agenticos --compare-lists [JSON|-]\nagenticos --compare-lists --files A.tsv B.tsv [選項 JSON]\n每行一項，Tab 分欄。left、right 為清單文字，left_column、right_column 從 1 起算。可設 left_header、right_header、trim、ignore_case。filter 可選 all、different、left_only、right_only、both、duplicates。以 offset、limit 翻頁。"
            );
            return Ok(());
        }
        [flag, a, b, options @ ..] if flag == "--files" && options.len() <= 1 => {
            let mut q: Value =
                serde_json::from_str(options.first().map(String::as_str).unwrap_or("{}"))?;
            let obj = q.as_object_mut().context("選項須為 JSON 物件")?;
            for (key, path) in [("left", a), ("right", b)] {
                ensure!(!obj.contains_key(key), "檔案模式不可另傳 {key}");
                obj.insert(
                    key.into(),
                    Value::String(read_text(std::fs::File::open(path)?, MAX_BYTES)?),
                );
            }
            compare(serde_json::from_value(q)?)?
        }
        [input] if input != "-" => calculate(input)?,
        [] | [_] => calculate(&read_text(io::stdin().lock(), MAX_BYTES * 5)?)?,
        _ => bail!("請使用 --compare-lists --help 查看用法"),
    };
    println!("{result}");
    Ok(())
}
