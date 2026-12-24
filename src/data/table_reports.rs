//! 試算表可直接貼入的逐列整數報表。計算中間值與總和均檢查溢位。
use anyhow::{Context, Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::io::{self, Read};

pub(crate) const DISK: &str = "utilities.disk-allocation";
pub(crate) const PRINT: &str = "office.print-plan";
pub(crate) const PRINT_HELP: &str = r#"列印用紙估算，不會送印。request 為 JSON 字串，例如 {"rows":"5\t3\n12\t2","per_side":2,"duplex":true}。rows 每行為文件頁數、份數及選填的頁碼範圍，如 20 3 1-4,7,10-12，用 Tab 或空格分隔，最多 128 行。重疊頁只計一次。parity 為 all（預設）、odd 或 even，依原始頁碼篩選。per_side 每面頁數可選 1（預設）、2、4、6、9、16。duplex 預設 false。每份獨立進位，回傳總頁數、印面數、紙張數、相較單面每面一頁的節省張數和 500 張包數。"#;
pub(crate) const STOCK: &str = "office.restock";
pub(crate) const DISK_HELP: &str = r#"按檔案大小與份數估算磁碟配置量。request 是 JSON 字串，例如 {"rows":"1\t3\n4097\t2","block":4096}。每行依序為位元組、份數，以 Tab 分隔，最多 128 行。block 預設 4096，須為 512 至 1048576 的二次方。可選 compare_block 使用相同範圍，comparison 回傳配置量、尾端空間與相對原配置的 delta_bytes，負值表示節省。逐檔向上取整，不含中繼資料、稀疏檔或壓縮效果。"#;
pub(crate) const STOCK_HELP: &str = r#"整箱補貨試算。request 是 JSON 字串，例如 {"rows":"5\t2\t20\t6\n10\t0\t8\t4"}。每行依序為現有、在途、目標、每箱件數，以 Tab 分隔，最多 128 行。按缺口向上取整箱，回傳總箱數、採購件數與逐列結果。"#;
const LIMIT: usize = 16384;
const MAX: u64 = 9_007_199_254_740_991;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    rows: String,
    #[serde(default = "default_block")]
    block: u64,
    compare_block: Option<u64>,
}
fn default_block() -> u64 {
    4096
}

fn number(s: &str) -> Option<u64> {
    let s = s.trim();
    if !s.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    s.parse().ok().filter(|&n| n <= MAX)
}

fn report<const N: usize>(
    rows: &str,
    headers: [&str; N],
    mut compute: impl FnMut(&str) -> Option<[u64; N]>,
) -> Result<Value> {
    let mut sums = [0u64; N];
    let mut items = Vec::new();
    for (i, line) in rows.lines().enumerate() {
        if line.trim().is_empty() {
            continue;
        }
        ensure!(items.len() < 128, "最多 128 筆");
        let values =
            compute(line).with_context(|| format!("第 {} 行欄數、數值或範圍錯誤", i + 1))?;
        for (sum, n) in sums.iter_mut().zip(values) {
            *sum = sum
                .checked_add(n)
                .filter(|&n| n <= MAX)
                .context("合計超出安全整數範圍")?;
        }
        items.push(values.to_vec());
    }
    ensure!(!items.is_empty(), "請輸入資料");
    let mut result = json!({"columns":headers.as_slice(),"items":items});
    for (name, n) in headers.into_iter().zip(sums) {
        result[name] = json!(n)
    }
    Ok(result)
}
pub(crate) fn disk(input: &str) -> Result<Value> {
    ensure!(input.len() <= LIMIT, "輸入超過 16 KiB");
    let Request {
        rows,
        block,
        compare_block,
    } = serde_json::from_str(input)?;
    ensure!(
        std::iter::once(block)
            .chain(compare_block)
            .all(|n| n.is_power_of_two() && (512..=1048576).contains(&n)),
        "配置單位須為 512 到 1048576 的二次方"
    );
    let mut alternative = 0u64;
    let mut result = report(
        &rows,
        ["files", "logical_bytes", "allocated_bytes", "slack_bytes"],
        |line| {
            let (size, count) = line.split_once('\t')?;
            let size = number(size)?;
            let count = number(count).filter(|&n| n > 0)?;
            let logical = size.checked_mul(count)?;
            let allocate = |unit| size.div_ceil(unit).checked_mul(unit)?.checked_mul(count);
            let allocated = allocate(block)?;
            if let Some(unit) = compare_block {
                alternative = alternative
                    .checked_add(allocate(unit)?)
                    .filter(|&n| n <= MAX)?;
            }
            Some([count, logical, allocated, allocated - logical])
        },
    )?;
    result["block"] = json!(block);
    if let Some(unit) = compare_block {
        result["comparison"] = json!({
            "block": unit, "allocated_bytes": alternative,
            "slack_bytes": alternative - result["logical_bytes"].as_u64().unwrap(),
            "delta_bytes": alternative as i64 - result["allocated_bytes"].as_i64().unwrap()
        });
    }
    Ok(result)
}
// 來源均已限制為安全整數，最低箱數只在有缺口時生效。
pub(crate) fn replenish(available: u64, target: u64, pack: u64, minimum: u64) -> [u64; 4] {
    let gap = target.saturating_sub(available);
    let boxes = if gap == 0 { 0 } else { gap.div_ceil(pack).max(minimum) };
    let units = boxes * pack;
    [gap, boxes, units, available + units]
}

pub(crate) fn stock(input: &str) -> Result<Value> {
    #[derive(Deserialize)]
    #[serde(deny_unknown_fields)]
    struct Stock {
        rows: String,
    }
    ensure!(input.len() <= LIMIT, "輸入超過 16 KiB");
    let Stock { rows } = serde_json::from_str(input)?;
    report(
        &rows,
        ["shortfall", "boxes", "order_units", "projected_units"],
        |line| {
            let mut fields = line.split('\t');
            let current = number(fields.next()?)?;
            let inbound = number(fields.next()?)?;
            let target = number(fields.next()?)?;
            let pack = number(fields.next()?).filter(|&n| n > 0)?;
            if fields.next().is_some() {
                return None;
            }
            Some(replenish(current + inbound, target, pack, 0))
        },
    )
}
#[derive(Clone, Copy, Default, Deserialize)]
#[serde(rename_all = "lowercase")]
enum Parity {
    #[default]
    All,
    Odd,
    Even,
}

impl Parity {
    fn through(self, n: u64) -> u64 {
        match self {
            Self::All => n,
            Self::Odd => n.div_ceil(2),
            Self::Even => n / 2,
        }
    }

    // 只掃描區間，不依文件頁數配置記憶體。奇偶以原始頁碼為準。
    fn selected(self, pages: u64, range: &str) -> Option<u64> {
        if range.trim().is_empty() {
            return Some(self.through(pages));
        }
        let mut spans = Vec::new();
        for item in range.split(',') {
            let (start, end) = item.split_once('-').unwrap_or((item, item));
            let (start, end) = (number(start)?, number(end)?);
            if start == 0 || start > end || end > pages {
                return None;
            }
            spans.push((start, end));
        }
        spans.sort_unstable();
        let mut last = 0;
        let mut count = 0;
        for (start, end) in spans {
            if end > last {
                count += self.through(end) - self.through(last.max(start - 1));
                last = end;
            }
        }
        Some(count)
    }
}

pub(crate) fn print_plan(input: &str) -> Result<Value> {
    #[derive(Deserialize)]
    #[serde(deny_unknown_fields)]
    struct Plan {
        rows: String,
        #[serde(default = "one")]
        per_side: u64,
        #[serde(default)]
        duplex: bool,
        #[serde(default)]
        parity: Parity,
    }
    fn one() -> u64 {
        1
    }
    ensure!(input.len() <= LIMIT, "輸入超過 16 KiB");
    let Plan {
        rows,
        per_side,
        duplex,
        parity,
    } = serde_json::from_str(input)?;
    ensure!(
        matches!(per_side, 1 | 2 | 4 | 6 | 9 | 16),
        "每面可印 1、2、4、6、9 或 16 頁"
    );
    let mut result = report(
        &rows,
        ["pages", "printed_sides", "sheets", "saved_sheets"],
        |line| {
            let (pages, copies, range) = if line.contains('\t') {
                let mut fields = line.splitn(3, '\t');
                let (pages, copies, range) =
                    (fields.next()?, fields.next()?, fields.next().unwrap_or(""));
                if range.contains('\t') {
                    return None;
                }
                (pages, copies, range)
            } else {
                let (pages, rest) = line.trim().split_once(' ')?;
                let rest = rest.trim_start();
                let (copies, range) = rest.split_once(' ').unwrap_or((rest, ""));
                (pages, copies, range)
            };
            let pages = number(pages).filter(|&n| n > 0)?;
            let copies = number(copies).filter(|&n| n > 0)?;
            let pages = parity.selected(pages, range)?;
            let total = pages.checked_mul(copies).filter(|&n| n <= MAX)?;
            let sides = pages.div_ceil(per_side);
            // 每份的最後一面即使有空位，下一份也必須從新紙張開始。
            let sheets = sides.div_ceil(if duplex { 2 } else { 1 }) * copies;
            Some([total, sides * copies, sheets, total - sheets])
        },
    )?;
    result["per_side"] = json!(per_side);
    result["duplex"] = json!(duplex);
    result["packs_500"] = json!(
        result["sheets"]
            .as_u64()
            .context("缺少用紙總數")?
            .div_ceil(500)
    );
    Ok(result)
}

pub fn cli(name: &str, args: &[String]) -> Result<()> {
    let (help, compute): (&str, fn(&str) -> Result<Value>) = match name {
        "--print-plan" => (PRINT_HELP, print_plan),
        "--restock" => (STOCK_HELP, stock),
        "--disk-allocation" => (DISK_HELP, disk),
        _ => anyhow::bail!("未知報表"),
    };
    ensure!(args.len() <= 1, "請提供一份 JSON");
    let mut input = String::new();
    match args.first().map(String::as_str) {
        Some("-h" | "--help") => {
            println!("agenticos {name} [JSON|-]\n{help}");
            return Ok(());
        }
        Some("-") | None => {
            io::stdin()
                .take(LIMIT as u64 + 1)
                .read_to_string(&mut input)?;
        }
        Some(s) => input.push_str(s),
    }
    println!("{}", compute(&input)?);
    Ok(())
}
