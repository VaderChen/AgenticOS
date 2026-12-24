//! 依欄名與複合識別值比對兩份快照。只序列化本頁的異動。
use anyhow::{Context, Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
    collections::{HashMap, HashSet},
    io::{self, Read},
};

pub(crate) const ID: &str = "office.table-compare";
pub(crate) const HELP: &str = r#"比對有標題的 CSV 或 TSV 表格。request 是 JSON 字串，例如 {"before":"ID,qty\n01,2","after":"qty,ID\n3,01","keys":["ID"]}。format 預設 csv，可選 tsv。預設兩表欄名須相同，順序不限。選填 compare_columns 如 ["qty"]，只比對並輸出識別欄和所選欄，其他欄名可不同。指定欄需兩表都有，不可重複、空陣列或包含識別欄。keys 為一個或多個欄名，組合須唯一且各值不可空白。預設依原文比較，保留前導零。選填 tolerances 如 {"金額":"0.01","重量":"0"}，僅限參與比對的非識別欄。兩值為十進位數且絕對差不超過指定值即視為相同。整數最多 20 位、小數最多 12 位，無空格、千分位或指數，其他內容按原文比較。傳回 columns、summary 及 changes，含 key、kind、fields 與依原表欄序排列的 before、after。filter 可選 all（預設，只列異動）、added、removed、changed。changed_counts 依 columns 順序列出各欄修改筆數，不含新增與刪除，識別欄為 0。可用 changed_column 指定一個參與比對的非識別欄，只列出該欄有修改的資料，保留該筆的其他異動。僅搭配 all 或 changed。篩選與分頁都不影響全表統計。offset 從 0 起，limit 預設 50，最大 100，續頁用 next_offset。"#;
const LIMIT: usize = 65536;
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    before: String,
    after: String,
    keys: Vec<String>,
    compare_columns: Option<Vec<String>>,
    #[serde(default)]
    tolerances: std::collections::BTreeMap<String, String>,
    format: Option<String>,
    filter: Option<String>,
    changed_column: Option<String>,
    offset: Option<usize>,
    limit: Option<usize>,
}
// 最多 32 位有效數字，兩端異號時的差也在 i128 範圍內。
fn magnitude(raw: &str) -> Option<i128> {
    if raw.trim() != raw {
        return None;
    }
    crate::calc::fixed_decimal::decimal_with_digits(raw, 12, 20).ok().map(|n| n as i128)
}

fn amount(raw: &str) -> Option<i128> {
    if let Some(digits) = raw.strip_prefix('-') {
        magnitude(digits).map(|n| -n)
    } else {
        magnitude(raw.strip_prefix('+').unwrap_or(raw))
    }
}

fn equivalent(x: &str, y: &str, tolerance: Option<i128>) -> bool {
    x == y || tolerance.is_some_and(|limit| {
        matches!((amount(x), amount(y)), (Some(a), Some(b)) if (a - b).abs() <= limit)
    })
}

fn table(text: &str, sep: char, label: &str) -> Result<Vec<Vec<String>>> {
    let rows = crate::data::table_tools::delimited(text.strip_prefix('\u{feff}').unwrap_or(text), sep)
        .with_context(|| format!("{label}格式錯誤"))?;
    let header = rows.first().context("兩表都需要標題列")?;
    ensure!(
        header.len() <= 64 && rows.len() <= 4097,
        "{label}上限為 64 欄、4096 筆資料"
    );
    let mut seen = HashSet::new();
    for h in header {
        ensure!(
            !h.trim().is_empty() && seen.insert(h),
            "{label}欄名空白或重複"
        );
    }
    for (i, r) in rows.iter().enumerate() {
        ensure!(r.len() == header.len(), "{label}第 {} 列欄數不符", i + 1);
    }
    Ok(rows)
}
fn index<'a>(
    rows: &'a [Vec<String>],
    keys: &[usize],
    label: &str,
) -> Result<HashMap<Vec<&'a str>, usize>> {
    let mut map = HashMap::with_capacity(rows.len());
    for (i, r) in rows.iter().enumerate().skip(1) {
        let key: Vec<_> = keys.iter().map(|&j| r[j].as_str()).collect();
        ensure!(
            key.iter().all(|x| !x.trim().is_empty()),
            "{label}第 {} 列識別值空白",
            i + 1
        );
        if let Some(first) = map.insert(key, i) {
            anyhow::bail!("{label}第 {}、{} 列識別值重複", first + 1, i + 1);
        }
    }
    Ok(map)
}
pub fn calculate(text: &str) -> Result<Value> {
    ensure!(text.len() <= LIMIT, "輸入超過 64 KiB");
    let req: Request =
        serde_json::from_str(text).map_err(|_| anyhow::anyhow!("請核對 JSON 欄位及型別"))?;
    let sep = match req.format.as_deref().unwrap_or("csv") {
        "csv" => ',',
        "tsv" => '\t',
        _ => anyhow::bail!("只接受 csv 或 tsv"),
    };
    let filter = req.filter.as_deref().unwrap_or("all");
    let offset = req.offset.unwrap_or(0);
    let limit = req.limit.unwrap_or(50);
    ensure!(
        matches!(filter, "all" | "changed" | "added" | "removed") && (1..=100).contains(&limit),
        "篩選或分頁設定錯誤"
    );
    let mut a = table(&req.before, sep, "原表")?;
    let mut b = table(&req.after, sep, "新表")?;
    let positions = |names: &[String], header: &[String]| {
        names
            .iter()
            .map(|name| {
                header
                    .iter()
                    .position(|x| x == name)
                    .context("欄名或識別欄不相符")
            })
            .collect::<Result<Vec<_>>>()
    };
    if let Some(selected) = &req.compare_columns {
        ensure!(
            !selected.is_empty()
                && selected.len() <= a[0].len()
                && selected.iter().collect::<HashSet<_>>().len() == selected.len()
                && selected.iter().all(|h| !req.keys.contains(h)),
            "比對欄不可空白、重複或包含識別欄"
        );
        // 先驗證兩表的完整結構，再依原表順序保留所需欄位。沿用既有鍵值與分頁邏輯。
        let mut keep = vec![false; a[0].len()];
        for i in positions(selected, &a[0])?
            .into_iter()
            .chain(positions(&req.keys, &a[0])?)
        {
            keep[i] = true;
        }
        for row in &mut a {
            let mut flags = keep.iter();
            row.retain(|_| *flags.next().unwrap());
        }
    } else {
        ensure!(a[0].len() == b[0].len(), "兩份表格欄名不同");
    }
    let cols = &a[0];
    let order = positions(cols, &b[0])?;
    if cols != &b[0] {
        for row in &mut b {
            *row = order.iter().map(|&i| std::mem::take(&mut row[i])).collect();
        }
    }
    let keys = positions(&req.keys, cols)?;
    ensure!(
        !keys.is_empty() && keys.iter().collect::<HashSet<_>>().len() == keys.len(),
        "識別欄不可省略或重複"
    );
    let focus = if let Some(name) = req.changed_column.as_ref() {
        ensure!(
            matches!(filter, "all" | "changed"),
            "指定修改欄時不可篩選新增或刪除"
        );
        let i = cols
            .iter()
            .position(|h| h == name)
            .context("指定的修改欄未參與比對")?;
        ensure!(!keys.contains(&i), "修改欄不可為識別欄");
        Some(i)
    } else {
        None
    };
    // 欄名僅在建立比對規則時查一次，文字欄不解析數字。
    let mut thresholds = [None; 64];
    for (name, raw) in &req.tolerances {
        let i = cols.iter().position(|h| h == name).context("容差欄未參與比對")?;
        ensure!(!keys.contains(&i), "識別欄不可設定容差");
        thresholds[i] = Some(magnitude(raw).context("容差請使用非負十進位數字串，整數最多 20 位、小數最多 12 位")?);
    }
    let mut changed_counts = vec![0usize; cols.len()];
    let left = index(&a, &keys, "原表")?;
    let right = index(&b, &keys, "新表")?;
    let mut counts = [0usize; 4];
    let mut matched = 0;
    let mut changes = Vec::new();
    let mut space = (LIMIT - 1024).saturating_sub(serde_json::to_vec(&(cols, &req.keys))?.len());
    if !req.tolerances.is_empty() {
        space = space.saturating_sub(serde_json::to_vec(&req.tolerances)?.len() + 16);
    }
    let mut full = false;
    // 依原表順序列出變更與刪除，最後依新表順序追加新增。
    let mut key = Vec::with_capacity(keys.len());
    for (old, rows, other) in [(true, &a, &right), (false, &b, &left)] {
        for row in &rows[1..] {
            key.clear();
            key.extend(keys.iter().map(|&j| row[j].as_str()));
            let mut mask = 0u64;
            let (kind, number, before, after) = match (old, other.get(&key)) {
                (false, Some(_)) => continue,
                (false, None) => ("added", 0, None, Some(row)),
                (true, None) => ("removed", 1, Some(row), None),
                (true, Some(&j)) => {
                    // 每表最多 64 欄。計數和篩選共用本列的位元，僅本頁建立欄名清單。
                    for (i, (x, y)) in row.iter().zip(&b[j]).enumerate() {
                        if !equivalent(x, y, thresholds[i]) {
                            mask |= 1u64 << i;
                            changed_counts[i] += 1;
                        }
                    }
                    if mask == 0 {
                        counts[3] += 1;
                        continue;
                    }
                    ("changed", 2, Some(row), Some(&b[j]))
                }
            };
            counts[number] += 1;
            if (filter != "all" && kind != filter) || focus.is_some_and(|i| mask & (1u64 << i) == 0)
            {
                continue;
            }
            matched += 1;
            if matched <= offset || full || changes.len() == limit {
                continue;
            }
            let mut fields = Vec::with_capacity(mask.count_ones() as usize);
            while mask != 0 {
                fields.push(&cols[mask.trailing_zeros() as usize]);
                mask &= mask - 1;
            }
            let item = json!({"key":key,"kind":kind,"fields":fields,"before":before,"after":after});
            if let Some(n) = crate::tool_result::bounded_json_size(&item, space.saturating_sub(1)) {
                space -= n + 1;
                changes.push(item);
            } else {
                ensure!(!changes.is_empty(), "單筆異動過大，請先縮減欄位");
                full = true;
            }
        }
    }
    let end = offset.saturating_add(changes.len());
    let [added, removed, changed, unchanged] = counts;
    let mut result = json!({
        "columns":cols, "keys":req.keys, "changed_counts":changed_counts,
        "summary":{"added":added,"removed":removed,"changed":changed,"unchanged":unchanged},
        "matched":matched, "next_offset":(end<matched).then_some(end)
    });
    if !req.tolerances.is_empty() {
        result["tolerances"] = json!(req.tolerances);
    }
    result["changes"] = Value::Array(changes);
    ensure!(
        crate::tool_result::bounded_json_size(&result, LIMIT).is_some(),
        "回覆過大，請縮短欄名"
    );
    Ok(result)
}
pub fn cli(args: &[String]) -> Result<()> {
    ensure!(args.len() <= 1, "請提供一份 JSON");
    let mut input = String::new();
    match args.first().map(String::as_str) {
        Some("-h" | "--help") => {
            println!("agenticos --table-compare [JSON|-]\n{HELP}");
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
