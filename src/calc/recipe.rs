//! 份量以有理數處理，避免多次換算產生小數誤差。
use crate::calc::fixed_decimal::{decimal, fixed};
use anyhow::{Context, Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::io::{self, Read};

pub(crate) const ID: &str = "utilities.recipe";
const LIMIT: usize = 32768;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Recipe {
    from: u64,
    to: u64,
    items: Vec<Ingredient>,
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Ingredient {
    name: String,
    #[serde(default)]
    amount: String,
    #[serde(default)]
    unit: String,
    stock: Option<String>,
    pack_size: Option<String>,
    pack_price: Option<String>,
}

fn number(s: &str, max: usize) -> Option<u64> {
    if s.is_empty() || s.len() > max || !s.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    s.parse().ok()
}

pub(crate) fn parse(s: &str, allow_zero: bool) -> Option<(u64, u64)> {
    let (n, d) = if let Some((left, right)) = s.split_once('/') {
        let d = number(right, 3)?;
        let n = if let Some((whole, part)) = left.split_once(' ') {
            let part = number(part, 3)?;
            if part >= d {
                return None;
            }
            number(whole, 6)? * d + part
        } else {
            number(left, 6)?
        };
        (n, d)
    } else if let Some((whole, part)) = s.split_once('.') {
        let digits = number(part, 3)?;
        let d = 10u64.pow(part.len() as u32);
        (number(whole, 6)? * d + digits, d)
    } else {
        (number(s, 6)?, 1)
    };
    ((n > 0 || allow_zero) && d > 0).then_some((n, d))
}

fn fraction(mut n: u64, mut d: u64) -> String {
    let (mut a, mut b) = (n, d);
    while b != 0 {
        (a, b) = (b, a % b);
    }
    n /= a;
    d /= a;
    if d == 1 {
        n.to_string()
    } else if n < d {
        format!("{n}/{d}")
    } else {
        format!("{} {}/{}", n / d, n % d, d)
    }
}

pub(crate) fn calculate(input: &str) -> Result<Value> {
    ensure!(input.len() <= LIMIT, "食譜超過 32 KiB");
    let Recipe { from, to, items } = serde_json::from_str(input)?;
    ensure!(
        (1..=999).contains(&from) && (1..=999).contains(&to),
        "份數須為 1 至 999 的整數"
    );
    ensure!((1..=100).contains(&items.len()), "請輸入 1 至 100 項食材");
    let inventory = items
        .iter()
        .any(|item| item.stock.is_some() || item.pack_size.is_some());
    let priced = items.iter().any(|item| item.pack_price.is_some());
    let mut subtotal = 0u128;
    let mut unpriced = 0usize;
    let mut capacity: Option<u64> = None;
    let mut shopping = Vec::new();
    let mut result = Vec::with_capacity(items.len());
    for (i, item) in items.iter().enumerate() {
        let name = item.name.trim();
        let unit = item.unit.trim();
        let amount = item.amount.trim();
        ensure!(
            !name.is_empty()
                && name.chars().count() <= 80
                && unit.chars().count() <= 24
                && !name.chars().chain(unit.chars()).any(char::is_control),
            "第 {} 項食材名稱或單位無效",
            i + 1
        );
        let stock = item.stock.as_deref().unwrap_or_default().trim();
        let mut row = json!({"name":name,"amount":amount,"unit":unit,"scaled":null});
        let pack = item
            .pack_size
            .as_deref()
            .map(|size| {
                ensure!(!amount.is_empty(), "第 {} 項適量食材不可指定包裝", i + 1);
                parse(size.trim(), false).with_context(|| format!("第 {} 項每包用量無效", i + 1))
            })
            .transpose()?;
        ensure!(
            pack.is_some() || item.pack_price.is_none(),
            "第 {} 項填寫每包價格時須指定每包用量",
            i + 1
        );
        if amount.is_empty() {
            ensure!(stock.is_empty(), "第 {} 項適量食材不可指定庫存", i + 1);
        } else {
            let (n, d) =
                parse(amount, false).with_context(|| format!("第 {} 項用量無效", i + 1))?;
            row["scaled"] = json!(fraction(n * to, d * from));
            if inventory {
                let (a, b) = if stock.is_empty() {
                    (0, 1)
                } else {
                    parse(stock, true).with_context(|| format!("第 {} 項庫存無效", i + 1))?
                };
                // 同一分母下比較全份需求和庫存，最後才約分，避免浮點捨入影響採買。
                let available = a * d * from;
                let per_serving = n * b;
                let servings = available / per_serving;
                capacity = Some(capacity.map_or(servings, |cap| cap.min(servings)));
                let deficit = (per_serving * to).saturating_sub(available);
                row["stock"] = json!(fraction(a, b));
                row["buy"] = json!(fraction(deficit, d * from * b));
                let mut purchase = json!({"name":name,"unit":unit,"amount":row["buy"]});
                if let Some((p, q)) = pack {
                    // 缺額除以每包用量，只在最後一步進位。交叉相乘可能超過 2^53。
                    let count = (deficit * q).div_ceil(d * from * b * p);
                    row["pack_size"] = json!(fraction(p, q));
                    row["packs"] = json!(count);
                    purchase["pack_size"] = row["pack_size"].clone();
                    purchase["packs"] = json!(count);
                    if let Some(price) = &item.pack_price {
                        let cents = decimal(price, 2)
                            .with_context(|| format!("第 {} 項每包價格無效", i + 1))?;
                        let cost = cents * u128::from(count);
                        subtotal += cost;
                        row["pack_price"] = json!(fixed(cents, 2));
                        row["cost"] = json!(fixed(cost, 2));
                        purchase["pack_price"] = row["pack_price"].clone();
                        purchase["cost"] = row["cost"].clone();
                    }
                }
                if deficit > 0 {
                    if item.pack_price.is_none() {
                        unpriced += 1;
                    }
                    shopping.push(purchase);
                }
            }
        }
        result.push(row);
    }
    let mut response = json!({"from":from,"to":to,"factor":fraction(to,from),"items":result});
    if inventory {
        response["max_servings"] = json!(capacity);
        response["shopping"] = json!(shopping);
    }
    if priced {
        response["budget"] = json!({
            "subtotal": fixed(subtotal, 2),
            "unpriced": unpriced,
            "total": (unpriced == 0).then(|| fixed(subtotal, 2)),
        });
    }
    Ok(response)
}

pub fn cli(args: &[String]) -> Result<()> {
    if matches!(args,[flag] if flag=="-h" || flag=="--help") {
        println!(
            r#"agenticos --recipe-scale [JSON|-]
範例 {{"from":2,"to":3,"items":[{{"name":"麵粉","amount":"1 1/2","unit":"杯"}}]}}
用量可填整數、小數或分數字串。適量請省略 amount。
可選填 pack_price 每包價格字串，須搭配 pack_size。價格非負，整數最多 9 位、小數最多 2 位。budget.total 在有缺額尚未計價時為 null。
可填 pack_size 正數字串，以同單位計算需買的整包數 packs。
任一食材指定 stock 或 pack_size 字串時，按原單位計算可做份數和採買清單。未填庫存視為零，適量食材不計。"#
        );
        return Ok(());
    }
    ensure!(args.len() <= 1, "請提供一份食譜 JSON");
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
