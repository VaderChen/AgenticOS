//! 同一單號可有多筆入帳和退款。分別檢查金額明細、淨額和單邊缺漏。
use super::{MAX_INPUT, delimited_rows, money, page, signed_cents};
use anyhow::{Context, Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::{cmp::Reverse, collections::BTreeMap, fs::File, io::Read};

pub(crate) const RECONCILE: &str = "office.reconcile";
pub(crate) const RECONCILE_HELP: &str = r#"雙表對帳。request 為 JSON 字串，例如 {"ledger":"A,60\nA,40\nB,-20","statement":"A,100\nB,-10"}。兩表皆不含標題，每列單號、正負金額，限同一幣別與相同正負方向。format 為 csv 或 tsv。差額為帳本減對帳單。重複單號會比較每筆金額，總額相等但明細不同為 netted，仍需核對。filter 可選 all、review、mismatch、ledger_only、statement_only、netted、matched。summary 包含全表。另可指定 reference 單號查明細，依金額和原順序配對，回傳 detail 與逐筆 amount、ledger_row、statement_row，列號從 1 起，未配對側為 null。明細 filter 只接受 all、review（未配對）或 matched。limit 1 到 50，next_offset 可作下一頁 offset。"#;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    reference: Option<String>,
    ledger: String,
    statement: String,
    format: Option<String>,
    filter: Option<String>,
    #[serde(default)]
    offset: usize,
    limit: Option<usize>,
}

const STATES: [&str; 5] = [
    "ledger_only",
    "statement_only",
    "mismatch",
    "netted",
    "matched",
];

struct Item {
    state: &'static str,
    amounts: [i64; 2],
    counts: [usize; 2],
    difference: i64,
}

// 僅在查詢單號時保留來源列。從後向前建立索引，讓相同金額依原始順序逐筆配對。
fn detail(
    req: &Request,
    reference: &str,
    filter: &str,
    [ledger, statement]: [Vec<(usize, i64)>; 2],
) -> Result<Value> {
    ensure!(!ledger.is_empty() || !statement.is_empty(), "查無指定單號");
    let limit = req.limit.unwrap_or(20);
    ensure!((1..=50).contains(&limit), "請核對 offset 和 limit");
    // 同額的下一筆用一份共用陣列串接，避免每個不同金額各自配置容器。
    let mut pending = BTreeMap::<i64, usize>::new();
    let mut next = vec![0; statement.len()];
    let mut used = vec![false; statement.len()];
    for (index, &(_, amount)) in statement.iter().enumerate().rev() {
        next[index] = pending.insert(amount, index).unwrap_or(statement.len());
    }
    let mut matched = 0;
    let mut groups = 0;
    let mut items = Vec::with_capacity(limit);
    let mut emit = |amount: i64, left: Option<usize>, right: Option<usize>| {
        let paired = left.is_some() && right.is_some();
        if filter == "all" || (filter == "matched") == paired {
            if groups >= req.offset && items.len() < limit {
                items.push(json!({"ledger_row":left,"statement_row":right,"amount":money(amount)}));
            }
            groups += 1;
        }
    };
    for &(line, amount) in &ledger {
        let other = pending.get_mut(&amount).and_then(|head| {
            let index = *head;
            let &(source, _) = statement.get(index)?;
            *head = next[index];
            used[index] = true;
            matched += 1;
            Some(source)
        });
        emit(amount, Some(line), other);
    }
    for (&(line, amount), taken) in statement.iter().zip(used) {
        if !taken {
            emit(amount, None, Some(line));
        }
    }
    ensure!(req.offset <= groups, "請核對 offset 和 limit");
    let end = req.offset + items.len();
    let mut out = json!({"groups":groups,"offset":req.offset,"next_offset":(end<groups).then_some(end),"items":items});
    let sum = |entries: &[(usize, i64)]| entries.iter().map(|&(_, amount)| amount).sum::<i64>();
    let a = sum(&ledger);
    let b = sum(&statement);
    out["reference"] = json!(reference);
    out["filter"] = json!(filter);
    out["detail"] = json!({"matched_pairs":matched,"ledger_unmatched":ledger.len()-matched,
        "statement_unmatched":statement.len()-matched,"ledger_total":money(a),
        "statement_total":money(b),"difference":money(a-b)});
    Ok(out)
}

pub(crate) fn reconcile(raw: &str) -> Result<Value> {
    ensure!(raw.len() <= MAX_INPUT, "請求上限 64 KiB");
    let req: Request =
        serde_json::from_str(raw).context("請提供 ledger、statement 與有效的對帳選項")?;
    let filter = req.filter.as_deref().unwrap_or("all");
    ensure!(
        matches!(filter, "all" | "review") || STATES.contains(&filter),
        "未知的對帳狀態"
    );
    let reference = req.reference.as_deref().map(str::trim);
    if let Some(id) = reference {
        ensure!(
            !id.is_empty() && id.len() <= 128 && !id.chars().any(char::is_control),
            "請提供有效的單號"
        );
        ensure!(
            matches!(filter, "all" | "review" | "matched"),
            "明細篩選僅接受 all、review 或 matched"
        );
    }
    let mut lines = [Vec::new(), Vec::new()];
    let mut by_id = BTreeMap::<String, [Vec<i64>; 2]>::new();
    let mut sums = [0i64; 2];
    let mut rows = [0usize; 2];
    for (side, (label, text)) in [("帳本", &req.ledger), ("對帳單", &req.statement)]
        .into_iter()
        .enumerate()
    {
        if text.is_empty() {
            continue;
        }
        let records = delimited_rows(text, req.format.as_deref())
            .with_context(|| format!("{label} 格式無效"))?;
        rows[side] = records.len();
        for (i, row) in records.into_iter().enumerate() {
            let n = i + 1;
            ensure!(row.len() == 2, "{label}第 {n} 列須為單號、金額");
            let id = row[0].trim();
            ensure!(
                !id.is_empty() && id.len() <= 128 && !id.chars().any(char::is_control),
                "{label}第 {n} 列單號須為 1 到 128 位元組的單行文字"
            );
            let amount = signed_cents(&row[1])
                .with_context(|| format!("{label}第 {n} 列金額無效，限九位整數、兩位小數"))?;
            if let Some(target) = reference {
                if id == target {
                    lines[side].push((n, amount));
                }
                continue;
            }
            sums[side] += amount;
            by_id.entry(id.to_owned()).or_default()[side].push(amount);
        }
    }
    if let Some(id) = reference {
        return detail(&req, id, filter, lines);
    }
    ensure!(!by_id.is_empty(), "帳本或對帳單至少一邊要有資料");
    let count = by_id.len();
    let mut counts = BTreeMap::from(STATES.map(|state| (state, 0usize)));
    let mut absolute = 0i64;
    let mut items = Vec::with_capacity(count);
    for (id, [mut left, mut right]) in by_id {
        // 各表至多 4096 筆，每筆小於 10^11 分，含差額絕對值總和均在 i64 範圍內。
        let amounts: [i64; 2] = [left.iter().sum(), right.iter().sum()];
        let difference = amounts[0] - amounts[1];
        let state = if right.is_empty() {
            "ledger_only"
        } else if left.is_empty() {
            "statement_only"
        } else if difference != 0 {
            "mismatch"
        } else if left.len() != right.len() {
            "netted"
        } else {
            left.sort_unstable();
            right.sort_unstable();
            if left == right { "matched" } else { "netted" }
        };
        *counts.get_mut(state).unwrap() += 1;
        absolute += difference.abs();
        if filter == "all" || filter == state || (filter == "review" && state != "matched") {
            items.push((
                id,
                Item {
                    state,
                    amounts,
                    difference,
                    counts: [left.len(), right.len()],
                },
            ));
        }
    }
    items.sort_unstable_by(|(a, x), (b, y)| {
        let key = |item: &Item| (item.state == "matched", Reverse(item.difference.abs()));
        key(x).cmp(&key(y)).then_with(|| a.cmp(b))
    });
    let mut out = page(items, req.offset, req.limit.unwrap_or(20), |id, item| {
        json!({
            "reference":id,"status":item.state,"difference":money(item.difference),
            "ledger_count":item.counts[0],"statement_count":item.counts[1],
            "ledger":(item.counts[0]!=0).then(||money(item.amounts[0])),
            "statement":(item.counts[1]!=0).then(||money(item.amounts[1])),
        })
    })?;
    out["summary"] = json!({"references":count,"review":count-counts["matched"],"counts":counts,
        "ledger_rows":rows[0],"statement_rows":rows[1],"ledger_total":money(sums[0]),
        "statement_total":money(sums[1]),"difference":money(sums[0]-sums[1]),"absolute_difference":money(absolute)});
    out["filter"] = json!(filter);
    Ok(out)
}

// 僅獨立 CLI 可由檔案匯入。其餘入口永遠只接受資料本身。
pub(super) fn files(args: &[String]) -> Result<Value> {
    let (args, reference) = match args {
        [args @ .., flag, id] if flag == "--reference" => (args, Some(id)),
        _ => (args, None),
    };
    ensure!(
        (3..=6).contains(&args.len()),
        "請提供帳本與對帳單的檔名，選填格式、篩選與起點"
    );
    let read = |path: &str| -> Result<String> {
        let mut text = String::new();
        ensure!(std::fs::metadata(path)?.is_file(), "請指定一般檔案");
        File::open(path)?
            .take((MAX_INPUT + 1) as u64)
            .read_to_string(&mut text)?;
        ensure!(text.len() <= MAX_INPUT, "檔案超過 64 KiB");
        Ok(text)
    };
    let offset = args
        .get(5)
        .map(|s| s.parse::<usize>())
        .transpose()?
        .unwrap_or(0);
    reconcile(
        &json!({"ledger":read(&args[1])?,"statement":read(&args[2])?,
        "format":args.get(3),"filter":args.get(4),"offset":offset,"reference":reference})
        .to_string(),
    )
}
