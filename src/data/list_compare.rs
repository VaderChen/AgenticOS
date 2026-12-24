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
    LeftMore,
    RightMore,
    Equal,
    BothDifferent,
    Unmatched,
    Paired,
    Retained,
    Discarded,
}

#[derive(Deserialize)]
#[serde(rename_all = "snake_case")]
enum Keep {
    First,
    Last,
}

#[derive(Deserialize)]
#[serde(rename_all = "snake_case")]
enum Side {
    Left,
    Right,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    left: String,
    right: String,
    left_column: Option<usize>,
    right_column: Option<usize>,
    left_columns: Option<Vec<usize>>,
    right_columns: Option<Vec<usize>>,
    #[serde(default)]
    left_header: bool,
    #[serde(default)]
    right_header: bool,
    trim: Option<bool>,
    #[serde(default)]
    ignore_case: bool,
    #[serde(default)]
    filter: Filter,
    unmatched_side: Option<Side>,
    source_side: Option<Side>,
    keep: Option<Keep>,
    #[serde(default)]
    include_text: bool,
    #[serde(default)]
    largest_gap_first: bool,
    #[serde(default)]
    offset: usize,
    limit: Option<usize>,
}

#[derive(Default, Serialize)]
struct Item<'a> {
    value: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    parts: Option<Vec<&'a str>>,
    counts: [usize; 2],
    lines: [Vec<usize>; 2],
}

impl Item<'_> {
    fn matches(&self, filter: Filter) -> bool {
        let [a, b] = self.counts;
        match filter {
            Filter::All => true,
            Filter::Different | Filter::Unmatched => a != b,
            Filter::LeftOnly => b == 0,
            Filter::RightOnly => a == 0,
            Filter::Both | Filter::Paired => a > 0 && b > 0,
            Filter::LeftMore => a > b,
            Filter::RightMore => b > a,
            Filter::Equal => a == b,
            Filter::BothDifferent => a > 0 && b > 0 && a != b,
            Filter::Retained | Filter::Discarded => unreachable!("去重清單依原始列號分頁"),
            Filter::Duplicates => a > 1 || b > 1,
        }
    }
}

fn columns(single: Option<usize>, multiple: Option<Vec<usize>>) -> Result<Vec<usize>> {
    ensure!(
        single.is_none() || multiple.is_none(),
        "同一側不可同時指定單欄與多欄"
    );
    let cols = multiple.unwrap_or_else(|| vec![single.unwrap_or(1)]);
    ensure!((1..=8).contains(&cols.len()), "請指定 1 至 8 個欄位");
    for (i, col) in cols.iter().enumerate() {
        ensure!((1..=16384).contains(col), "欄號須為 1 至 16384");
        ensure!(!cols[..i].contains(col), "欄號不可重複");
    }
    Ok(cols)
}

fn source_lines(text: &str) -> impl Iterator<Item = &str> {
    text.strip_prefix('\u{feff}')
        .unwrap_or(text)
        .split_terminator('\n')
        .map(|line| line.strip_suffix('\r').unwrap_or(line))
}

fn row_page(
    rows: impl Iterator<Item = Value>,
    offset: usize,
    limit: usize,
    matched: usize,
    unmatched: [usize; 2],
    totals: [usize; 2],
    skipped: [usize; 2],
) -> Result<Value> {
    let mut page = Vec::new();
    let mut bytes = 0;
    for row in rows.skip(offset).take(limit) {
        bytes += serde_json::to_vec(&row)?.len() + 1;
        if bytes > 12 * 1024 {
            let line = row.get("line").unwrap_or(&row["left_line"]);
            ensure!(!page.is_empty(), "第 {line} 列過長，無法在單頁回傳完整內容");
            break;
        }
        page.push(row);
    }
    let end = offset + page.len();
    Ok(json!({
        "unmatched":unmatched,"totals":totals,"skipped":skipped,"matched":matched,
        "rows":page,"next_offset":(end<matched).then_some(end)
    }))
}

fn compare(q: Request) -> Result<Value> {
    let limit = q.limit.unwrap_or(50);
    ensure!((1..=100).contains(&limit), "每頁筆數須為 1 至 100");
    let left = columns(q.left_column, q.left_columns)?;
    let right = columns(q.right_column, q.right_columns)?;
    ensure!(left.len() == right.len(), "兩側比對欄數須相同");
    let show_unmatched = matches!(q.filter, Filter::Unmatched);
    let show_pairs = matches!(q.filter, Filter::Paired);
    let clean = matches!(q.filter, Filter::Retained | Filter::Discarded);
    let selected_side = match q.source_side {
        Some(Side::Left) => Some(0),
        Some(Side::Right) => Some(1),
        None => None,
    };
    ensure!(
        clean == selected_side.is_some() && (clean || q.keep.is_none()),
        "retained 或 discarded 需指定 source_side，其他模式不可設定 source_side 或 keep"
    );
    ensure!(
        !clean || (!q.largest_gap_first && q.unmatched_side.is_none()),
        "去重時不可指定 unmatched_side 或差距排序"
    );
    ensure!(
        !q.include_text || show_pairs || clean,
        "include_text 僅適用於 paired、retained 或 discarded"
    );
    ensure!(
        !show_pairs || (!q.largest_gap_first && q.unmatched_side.is_none()),
        "paired 不可指定 unmatched_side 或差距排序"
    );
    let mut items = Vec::new();
    let mut index = HashMap::<String, usize>::new();
    let mut totals = [0usize; 2];
    let mut skipped = [0usize; 2];
    for (side, (text, column, header)) in [
        (&q.left, left, q.left_header),
        (&q.right, right, q.right_header),
    ]
    .into_iter()
    .enumerate()
    {
        let mut parts = Vec::with_capacity(column.len());
        ensure!(text.len() <= MAX_BYTES, "每份清單最多 1 MiB");
        for (i, line) in source_lines(text).enumerate() {
            ensure!(i < MAX_ROWS, "每份清單最多 50000 列");
            if i == 0 && header {
                continue;
            }
            if line.trim().is_empty() {
                skipped[side] += 1;
                continue;
            }
            parts.clear();
            for &col in &column {
                let raw = line.split('\t').nth(col - 1).with_context(|| {
                    format!("清單 {} 第 {} 列缺少第 {} 欄", ["A", "B"][side], i + 1, col)
                })?;
                ensure!(
                    !raw.chars().any(char::is_control),
                    "第 {} 列含控制字元",
                    i + 1
                );
                parts.push(if q.trim.unwrap_or(true) {
                    raw.trim()
                } else {
                    raw
                });
            }
            if parts.iter().any(|v| v.trim().is_empty()) {
                skipped[side] += 1;
                continue;
            }
            // TSV 欄值本身不含 Tab，保留欄界可避免不同組合誤合併。
            let value = parts.join("\t");
            ensure!(
                value.len() <= MAX_ITEM,
                "第 {} 列比對值超過 1024 位元組",
                i + 1
            );
            let key = if q.ignore_case {
                parts
                    .iter()
                    .map(|v| v.to_lowercase())
                    .collect::<Vec<_>>()
                    .join("\t")
            } else {
                value.to_owned()
            };
            let position = *index.entry(key).or_insert_with(|| {
                items.push(Item {
                    value,
                    parts: (parts.len() > 1).then(|| parts.clone()),
                    ..Item::default()
                });
                items.len() - 1
            });
            let item = &mut items[position];
            totals[side] += 1;
            item.counts[side] += 1;
            if selected_side.map_or_else(
                || show_unmatched || show_pairs || item.lines[side].len() < LINE_SAMPLE,
                |chosen| side == chosen,
            ) {
                item.lines[side].push(i + 1)
            }
        }
    }
    drop(index);
    // 總差額按鍵值分別配對，兩側不同品項的差額不可互相抵銷。
    let mut unmatched = [0usize; 2];
    for item in &items {
        let [a, b] = item.counts;
        unmatched[0] += a.saturating_sub(b);
        unmatched[1] += b.saturating_sub(a);
    }
    if let Some(side) = selected_side {
        let source = [&q.left, &q.right][side];
        let retained = matches!(q.filter, Filter::Retained);
        let last = matches!(q.keep, Some(Keep::Last));
        // 原始列號不超過五萬。零表示標題、空白或未選中，無須複製整列文字或另行排序。
        let mut kept = vec![0u16; source_lines(source).count()];
        let mut matched = 0;
        for item in &items {
            let lines = &item.lines[side];
            let Some(&chosen) = (if last { lines.last() } else { lines.first() }) else {
                continue;
            };
            for &line in lines {
                if (line == chosen) == retained {
                    kept[line - 1] = chosen as u16;
                    matched += 1;
                }
            }
        }
        drop(items);
        let rows = source_lines(source)
            .zip(kept)
            .enumerate()
            .filter(|(_, (_, kept))| *kept != 0)
            .map(|(i, (text, kept))| {
                let mut row = json!({"line":i+1,"kept_line":kept});
                if q.include_text {
                    row["text"] = json!(text);
                }
                row
            });
        return row_page(rows, q.offset, limit, matched, unmatched, totals, skipped);
    }
    if show_pairs {
        // 以 A 的列號索引 B，避免排序或把重複鍵展開成笛卡兒積。
        let mut right_by_left = vec![0; source_lines(&q.left).count()];
        for item in &items {
            for (&a, &b) in item.lines[0].iter().zip(&item.lines[1]) {
                right_by_left[a - 1] = b;
            }
        }
        drop(items);
        let matched = totals[0] - unmatched[0];
        let right = q
            .include_text
            .then(|| source_lines(&q.right).collect::<Vec<_>>());
        let pairs = source_lines(&q.left)
            .zip(right_by_left)
            .enumerate()
            .filter(|(_, (_, b))| *b != 0)
            .map(|(i, (text, b))| {
                let mut row = json!({"left_line":i+1,"right_line":b});
                if let Some(right) = &right {
                    row["left_text"] = json!(text);
                    row["right_text"] = json!(right[b - 1]);
                }
                row
            });
        return row_page(pairs, q.offset, limit, matched, unmatched, totals, skipped);
    }
    // 僅在明確指定來源時回傳完整欄位。依原列號輸出，不受分組順序影響。
    if let Some(side) = q.unmatched_side {
        ensure!(
            show_unmatched && !q.largest_gap_first,
            "unmatched_side 須搭配 unmatched 且不可依差距排序"
        );
        let (side, source) = match side {
            Side::Left => (0, &q.left),
            Side::Right => (1, &q.right),
        };
        let mut selected = vec![false; MAX_ROWS];
        for item in &items {
            let paired = item.counts[0].min(item.counts[1]);
            for &line in &item.lines[side][paired..] {
                selected[line - 1] = true;
            }
        }
        let rows = source_lines(source)
            .enumerate()
            .filter(|(i, _)| selected[*i])
            .map(|(i, text)| json!({"line":i+1,"text":text}));
        return row_page(
            rows,
            q.offset,
            limit,
            unmatched[side],
            unmatched,
            totals,
            skipped,
        );
    }
    if q.largest_gap_first {
        items.sort_by_key(|item| std::cmp::Reverse(item.counts[0].abs_diff(item.counts[1])));
    }
    let matched = items.iter().filter(|x| x.matches(q.filter)).count();
    // 將長字串的回覆限制在客體通道的單幀大小以內，續頁不丟失任何項目。
    let mut page = Vec::new();
    let mut bytes = 0;
    for item in items
        .iter_mut()
        .filter(|x| x.matches(q.filter))
        .skip(q.offset)
        .take(limit)
    {
        // 先依各自的出現順序配對，最後才截取樣本，避免遺漏第九列後的差異。
        let extra = show_unmatched.then(|| {
            let paired = item.counts[0].min(item.counts[1]);
            item.lines.each_ref().map(|lines| {
                lines[paired..]
                    .iter()
                    .take(LINE_SAMPLE)
                    .copied()
                    .collect::<Vec<_>>()
            })
        });
        for lines in &mut item.lines {
            lines.truncate(LINE_SAMPLE);
        }
        let mut row = serde_json::to_value(&*item)?;
        if let Some(lines) = extra {
            row["unmatched_lines"] = json!(lines);
        }
        bytes += serde_json::to_vec(&row)?.len() + 1;
        if bytes > 12 * 1024 {
            break;
        }
        page.push(row);
    }
    let count = |f| items.iter().filter(|x| x.matches(f)).count();
    let end = q.offset + page.len();
    Ok(json!({
        "unmatched":unmatched, "totals":totals, "skipped":skipped, "unique":items.len(),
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
                "agenticos --compare-lists [JSON|-]\nagenticos --compare-lists --files A.tsv B.tsv [選項 JSON]\n每行一項，Tab 分欄。left、right 為清單文字，left_column、right_column 從 1 起算。多欄改用 left_columns、right_columns 陣列，依序配對 1 至 8 欄，例如 [1,2] 和 [2,1]。可設 left_header、right_header、trim、ignore_case。filter 可選 all、different、left_only、right_only、both、duplicates、left_more、right_more、equal（數量相同）、both_different（共有但數量不同）、unmatched（數量不同，另回傳 unmatched_lines，依出現順序配對後兩側各前八個剩餘列號）。paired（已配對列）依同一鍵值出現順序一對一對齊，按 A 原始順序分頁，rows 包含 left_line、right_line。僅在需要兩側完整原文時設 include_text=true 加入 left_text、right_text。paired 不可依差距排序。去重時 filter 選 retained（保留列）或 discarded（排除列），source_side 必填 left 或 right，keep 可選 first（預設）或 last。只在該側依比對欄去重，未使用的清單可填空字串。rows 依原順序回傳 line 與保留列號 kept_line，include_text=true 才附原文 text。不可搭配差距排序或 unmatched_side。指定 filter 為 unmatched 並加 unmatched_side 為 left 或 right，可依原始順序分頁取得該側未配對整列 rows（line、text，含未比對欄位、不含標題），不可同時依差距排序。largest_gap_first 為 true 時依筆數差距由大到小排列。unmatched 為左右未配對總筆數。以 offset、limit 翻頁。"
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
