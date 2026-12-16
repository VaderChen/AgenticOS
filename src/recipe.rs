//! 份量以有理數處理，避免多次換算產生小數誤差。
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
}

fn number(s: &str, max: usize) -> Option<u64> {
    if s.is_empty() || s.len() > max || !s.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    s.parse().ok()
}

fn parse(s: &str) -> Option<(u64, u64)> {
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
    (n > 0 && d > 0).then_some((n, d))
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
        let scaled = if amount.is_empty() {
            None
        } else {
            let (n, d) = parse(amount).with_context(|| format!("第 {} 項用量無效", i + 1))?;
            Some(fraction(n * to, d * from))
        };
        result.push(json!({"name":name,"amount":amount,"unit":unit,"scaled":scaled}));
    }
    Ok(json!({"from":from,"to":to,"factor":fraction(to,from),"items":result}))
}

pub fn cli(args: &[String]) -> Result<()> {
    if matches!(args,[flag] if flag=="-h" || flag=="--help") {
        println!(
            r#"agenticos --recipe-scale [JSON|-]
範例 {{"from":2,"to":3,"items":[{{"name":"麵粉","amount":"1 1/2","unit":"杯"}}]}}
用量可填整數、小數或分數字串。適量請省略 amount。"#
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
