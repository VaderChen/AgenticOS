//! 比較不同容量與組合的折後單價，以及買足指定數量的整組成本。
use anyhow::{Context, Result, bail, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::io::{self, Read};

pub(crate) const ID: &str = "utilities.unit-price";
const LIMIT: usize = 16384;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    items: Vec<Item>,
    #[serde(default)]
    target: String,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Item {
    name: String,
    price: String,
    quantity: String,
    unit: String,
    #[serde(default = "one")]
    packs: u32,
    #[serde(default = "zero")]
    discount: String,
}

fn one() -> u32 {
    1
}
fn zero() -> String {
    "0".into()
}

use crate::fixed_decimal::{decimal, fixed};

fn amount(value: u128) -> String {
    fixed(value, 3)
        .trim_end_matches('0')
        .trim_end_matches('.')
        .into()
}

fn unit(name: &str) -> Result<(&'static str, u128, u128)> {
    Ok(match name.trim().to_ascii_lowercase().as_str() {
        "g" => ("g", 1, 100),
        "kg" => ("g", 1000, 100),
        "ml" => ("ml", 1, 100),
        "l" => ("ml", 1000, 100),
        "cm" => ("m", 1, 1),
        "m" => ("m", 1, 1),
        "pcs" => ("pcs", 1000, 1),
        _ => bail!("單位支援 g、kg、ml、L、cm、m、pcs"),
    })
}

fn read_request(input: &str) -> Result<Request> {
    ensure!(input.len() <= LIMIT, "比價資料最多 16 KiB");
    if input.trim_start().starts_with('{') {
        return Ok(serde_json::from_str(input)?);
    }
    let mut items = Vec::new();
    for (i, line) in input.lines().enumerate() {
        let fields: Vec<_> = line.split('\t').map(str::trim).collect();
        ensure!(
            (4..=6).contains(&fields.len()),
            "第 {} 列需 4 至 6 欄",
            i + 1
        );
        let packs = fields
            .get(4)
            .copied()
            .filter(|s| !s.is_empty())
            .unwrap_or("1");
        ensure!(
            packs.bytes().all(|b| b.is_ascii_digit()),
            "組內件數須為正整數"
        );
        items.push(Item {
            name: fields[0].into(),
            price: fields[1].into(),
            quantity: fields[2].into(),
            unit: fields[3].into(),
            packs: packs.parse()?,
            discount: fields
                .get(5)
                .copied()
                .filter(|s| !s.is_empty())
                .unwrap_or("0")
                .into(),
        });
    }
    Ok(Request {
        items,
        target: String::new(),
    })
}

pub(crate) fn calculate(input: &str) -> Result<Value> {
    let Request { items, target } = read_request(input)?;
    ensure!((2..=20).contains(&items.len()), "請提供 2 至 20 組商品");
    let (base, _, per) = unit(&items[0].unit)?;
    let target = if target.is_empty() {
        None
    } else {
        let n = decimal(&target, 3).context("需求量")?;
        ensure!(
            n > 0 && (base != "pcs" || n % 1000 == 0),
            "需求量須為正數，件數須為整數"
        );
        Some(n)
    };
    let mut rows = Vec::new();
    for (i, item) in items.iter().enumerate() {
        let n = i + 1;
        let name = item.name.trim();
        ensure!(
            !name.is_empty() && name.chars().count() <= 48 && !name.chars().any(char::is_control),
            "第 {n} 組名稱須為 1 至 48 字"
        );
        let (kind, multiplier, _) = unit(&item.unit)?;
        ensure!(kind == base, "第 {n} 組單位類別不同");
        let price = decimal(&item.price, 2).with_context(|| format!("第 {n} 組售價"))?;
        let discount = decimal(&item.discount, 2).with_context(|| format!("第 {n} 組折扣"))?;
        ensure!(
            discount <= 10000 && (1..=9999).contains(&item.packs),
            "第 {n} 組折扣或件數超出範圍"
        );
        // 每個基準單位保留千分之一，公分使用十分之一公分。
        let places = match item.unit.trim().to_ascii_lowercase().as_str() {
            "cm" => 1,
            "pcs" => 0,
            _ => 3,
        };
        let quantity =
            decimal(&item.quantity, places).with_context(|| format!("第 {n} 組單件容量"))?;
        let total = quantity * multiplier * item.packs as u128;
        ensure!(total > 0, "第 {n} 組容量須大於零");
        let cost = (price * (10000 - discount) + 5000) / 10000;
        let order = target.map(|t| t.div_ceil(total) * cost);
        rows.push((cost, total, order, n, name));
    }
    rows.sort_by(|a, b| (a.0 * b.1).cmp(&(b.0 * a.1)));
    let min_order = rows.iter().filter_map(|r| r.2).min();
    let results:Vec<_>=rows.iter().map(|&(cost,total,order,n,name)|{
        let mut item=json!({"index":n,"name":name,"quantity":amount(total),"price":fixed(cost,2),
            "unit_price":fixed((cost*per*100_000+total/2)/total,4),
            "best_unit":cost*rows[0].1==rows[0].0*total});
        if let (Some(t),Some(order))=(target,order) {
            let bundles=t.div_ceil(total);
            item["order"]=json!({"bundles":bundles,"cost":fixed(order,2),
                "extra":amount(bundles*total-t),"best":Some(order)==min_order});
        }
        item
    }).collect();
    Ok(json!({"unit":base,"per":per,"target":target.map(amount),"items":results}))
}

pub fn cli(args: &[String]) -> Result<()> {
    if matches!(args,[flag] if flag=="--help" || flag=="-h") {
        println!(
            "agenticos --unit-price [JSON|TSV|-]\n標準輸入可貼上試算表，不含標題。各欄依序為名稱、整組售價、單件容量、單位、組內件數、折扣百分比。後兩欄可省略。\nJSON 的 items 每筆包含 name、price、quantity、unit，可加整數 packs 和 discount。target 以 g、ml、m 或 pcs 指定需求量。除 packs 外皆使用字串。"
        );
        return Ok(());
    }
    ensure!(args.len() <= 1, "請提供一份 JSON 或 TSV");
    let mut input = String::new();
    match args.first().map(String::as_str) {
        None | Some("-") => {
            io::stdin()
                .take((LIMIT + 1) as u64)
                .read_to_string(&mut input)?;
        }
        Some(s) => input.push_str(s),
    }
    println!("{}", calculate(&input)?);
    Ok(())
}
