//! 以百分之一為最小單位，達標門檻向上取整，判斷達標不使用顯示值。
use anyhow::{Context, Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::io::{self, Read};

pub(crate) const ID: &str = "office.weighted-average";
const LIMIT: usize = 16384;
const MAX: u64 = 10000;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    items: Vec<Item>,
    #[serde(default)]
    target: String,
    #[serde(default)]
    scenarios: Vec<String>,
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Item {
    name: String,
    weight: String,
    #[serde(default)]
    score: String,
}

fn number(text: &str, max: u64) -> Result<u64> {
    let text = text.trim();
    let (whole, decimals) = text.split_once('.').unwrap_or((text, ""));
    ensure!(
        !whole.is_empty()
            && whole.bytes().all(|b| b.is_ascii_digit())
            && decimals.len() <= 2
            && decimals.bytes().all(|b| b.is_ascii_digit())
            && !text.ends_with('.'),
        "請輸入非負數，最多兩位小數"
    );
    let whole = whole.parse::<u64>()?;
    ensure!(whole <= max / 100, "超過上限");
    let part = match decimals.len() {
        0 => 0,
        1 => decimals.parse::<u64>()? * 10,
        _ => decimals.parse()?,
    };
    let n = whole * 100 + part;
    ensure!(n <= max, "超過上限");
    Ok(n)
}
fn fixed(n: u64) -> String {
    format!("{}.{:02}", n / 100, n % 100)
}
fn ratio(sum: u64, total: u64) -> String {
    fixed((sum + total / 2) / total)
}

fn parse(input: &str) -> Result<Request> {
    ensure!(input.len() <= LIMIT, "輸入上限為 16 KiB");
    if input.trim_start().starts_with('{') {
        return Ok(serde_json::from_str(input)?);
    }
    let mut items = Vec::new();
    let mut columns = None;
    const HEADERS: [&str; 4] = [
        "項目名稱\t權重\t分數\t貢獻分數",
        "Name\tWeight\tScore\tPoints",
        "名前\t重み\t得点\t寄与点",
        "이름\t가중치\t점수\t기여 점수",
    ];
    for (i, row) in input.lines().enumerate() {
        if row.trim().is_empty() {
            continue;
        }
        let row = row.trim_start_matches('\u{feff}');
        if items.is_empty()
            && columns.is_none()
            && HEADERS
                .iter()
                .any(|header| row == *header || row == header.rsplit_once('\t').unwrap().0)
        {
            columns = Some(row.split('\t').count());
            continue;
        }
        let fields: Vec<_> = row.split('\t').collect();
        ensure!(
            (2..=3).contains(&fields.len()) || (columns == Some(4) && fields.len() == 4),
            "第 {} 列請依序填名稱、權重、分數",
            i + 1
        );
        items.push(Item {
            name: fields[0].into(),
            weight: fields[1].into(),
            score: fields.get(2).copied().unwrap_or("").into(),
        });
    }
    Ok(Request {
        items,
        target: String::new(),
        scenarios: Vec::new(),
    })
}

pub(crate) fn calculate(input: &str) -> Result<Value> {
    let Request {
        items,
        target,
        scenarios,
    } = parse(input)?;
    ensure!((1..=100).contains(&items.len()), "請提供 1 至 100 項");
    let target = (!target.trim().is_empty())
        .then(|| number(&target, MAX))
        .transpose()
        .context("目標分數")?;
    let (mut total, mut done, mut sum) = (0, 0, 0);
    let mut rows = Vec::new();
    for (i, item) in items.into_iter().enumerate() {
        let name = item.name.trim();
        ensure!(
            !name.is_empty() && !name.chars().any(char::is_control),
            "第 {} 項名稱無效",
            i + 1
        );
        let weight =
            number(&item.weight, 1000000).with_context(|| format!("第 {} 項權重", i + 1))?;
        ensure!(weight > 0, "第 {} 項權重須大於零", i + 1);
        total += weight;
        let score = (!item.score.trim().is_empty())
            .then(|| number(&item.score, MAX))
            .transpose()
            .with_context(|| format!("第 {} 項分數", i + 1))?;
        if let Some(value) = score {
            done += weight;
            sum += value * weight;
        }
        rows.push((name.to_owned(), weight, score));
    }
    let remaining = total - done;
    let upper = sum + remaining * MAX;
    let mut needed = None;
    let status = target.map(|target| {
        let goal = target * total;
        if goal <= sum {
            "secured"
        } else if goal > upper {
            "unreachable"
        } else {
            needed = Some(fixed((goal - sum).div_ceil(remaining)));
            "pending"
        }
    });
    let rows: Vec<_> = rows
        .into_iter()
        .map(|(name, w, s)| {
            json!({
                "name":name,"weight":fixed(w),"score":s.map(fixed),
                "share_percent":ratio(w*MAX,total),"contribution":s.map(|v|ratio(w*v,total))
            })
        })
        .collect();
    let mut output = json!({"items":rows,"weight":fixed(total),"completed_percent":ratio(done*MAX,total),
        "average":(done>0).then(||ratio(sum,done)), "minimum":ratio(sum,total),"maximum":ratio(upper,total),
        "target":target.map(fixed),"status":status,"required_average":needed});
    if !scenarios.is_empty() {
        ensure!(scenarios.len() <= 10, "最多試算 10 組分數");
        ensure!(remaining > 0, "已全部評分，沒有待評項目");
        let mut projections = Vec::new();
        for (index, value) in scenarios.iter().enumerate() {
            let assumed =
                number(value, MAX).with_context(|| format!("第 {} 組待評平均", index + 1))?;
            let projected = sum + remaining * assumed;
            projections.push(json!({
                "pending_average": fixed(assumed),
                "final_average": ratio(projected, total),
                "meets_target": target.map(|goal| projected >= goal * total)
            }));
        }
        output["scenarios"] = Value::Array(projections);
    }
    Ok(output)
}

pub fn cli(args: &[String]) -> Result<()> {
    if matches!(args,[arg] if arg=="--help" || arg=="-h") {
        println!(
            "agenticos --weighted-average [JSON|TSV|-]\n每列依序為名稱、權重、分數。分數留空代表待評。可貼入工具複製的表格。JSON 可加 target 和 scenarios（最多 10 組待評平均），數值使用字串。"
        );
        return Ok(());
    }
    ensure!(args.len() <= 1, "請提供一份 JSON 或 TSV");
    let mut text = String::new();
    let input = match args.first().map(String::as_str) {
        None | Some("-") => {
            io::stdin()
                .take(LIMIT as u64 + 1)
                .read_to_string(&mut text)?;
            &text
        }
        Some(value) => value,
    };
    println!("{}", calculate(input)?);
    Ok(())
}
