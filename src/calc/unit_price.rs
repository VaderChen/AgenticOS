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
    #[serde(default)]
    budget: String,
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
    #[serde(default = "zero")]
    rebate: String,
    #[serde(default)]
    last_discount: String,
}

fn one() -> u32 {
    1
}
fn zero() -> String {
    "0".into()
}

use crate::calc::fixed_decimal::{decimal, fixed};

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
            (4..=8).contains(&fields.len()),
            "第 {} 列需 4 至 8 欄",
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
            last_discount: fields.get(7).copied().unwrap_or("").into(),
            rebate: fields
                .get(6)
                .copied()
                .filter(|s| !s.is_empty())
                .unwrap_or("0")
                .into(),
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
        budget: String::new(),
    })
}

type Offer<'a> = (u128, u128, Option<u128>, usize, &'a str);

fn selections(items: &[Offer<'_>], counts: Vec<usize>) -> Vec<Value> {
    items.iter().zip(counts).filter(|(_, n)| *n > 0)
        .map(|(item, n)| json!({"index":item.3,"name":item.4,"bundles":n,"subtotal":fixed(item.0*n as u128,2)}))
        .collect()
}

// 將可負擔的折後價換算成最大公因數的倍數，餘額仍按原始分數計算。
fn within_budget(items: &[Offer<'_>], budget: u128) -> Value {
    use std::cmp::Reverse;
    let mut step = 0;
    for &(mut cost, ..) in items {
        if cost == 0 {
            return json!({"status":"unbounded"});
        }
        if cost > budget {
            continue;
        }
        while cost != 0 {
            (step, cost) = (cost, step % cost);
        }
    }
    let Some(levels) = budget.checked_div(step) else {
        return json!({"status":"insufficient","remaining":fixed(budget,2)});
    };
    if levels > 20000 {
        return json!({"status":"limit"});
    }
    let offers: Vec<_> = items
        .iter()
        .enumerate()
        .filter(|(_, x)| x.0 <= budget)
        .map(|(i, x)| (i, (x.0 / step) as usize))
        .collect();
    let mut plans = Vec::with_capacity(levels as usize + 1);
    for level in 0..=levels as usize {
        let best = offers
            .iter()
            .filter_map(|&(i, units)| {
                let (Reverse(quantity), cost, count, _): (Reverse<u128>, u128, usize, usize) =
                    plans[level.checked_sub(units)?];
                Some((
                    Reverse(quantity + items[i].1),
                    cost + items[i].0,
                    count + 1,
                    i,
                ))
            })
            .min()
            .unwrap_or((Reverse(0), 0, 0, 0));
        plans.push(best);
    }
    let mut level = levels as usize;
    let (Reverse(quantity), cost, count, _) = plans[level];
    let mut counts = vec![0; items.len()];
    while plans[level].2 > 0 {
        let i = plans[level].3;
        counts[i] += 1;
        level -= (items[i].0 / step) as usize;
    }
    json!({"status":"optimal","quantity":amount(quantity),"cost":fixed(cost,2),"remaining":fixed(budget-cost,2),
           "bundles":count,"items":selections(items,counts)})
}

// 從小到大求買足各需求量的最佳方案。扣掉整組後，剩餘需求仍落在同一格距。
fn basket(items: &[Offer<'_>], target: u128, exact: bool) -> (Value, Option<u128>) {
    let mut step = 0;
    for &(_, mut size, ..) in items {
        if size > target || (!exact && size == target) {
            continue;
        }
        while size != 0 {
            (step, size) = (size, step % size);
        }
    }
    if exact && (step == 0 || target % step != 0) {
        return (json!({"status":"impossible"}), None);
    }
    let step = step.max(1);
    let levels = if items.iter().all(|r| r.1 >= target) {
        1
    } else {
        target.div_ceil(step)
    };
    if levels > 20_000 {
        return (json!({"status":"limit"}), None);
    }
    // 依總價、總量、組數、穩定排序後的商品位置決定同價時的選擇。
    let sizes: Vec<_> = items.iter().map(|item| item.1.div_ceil(step)).collect();
    let mut plans = Vec::with_capacity(levels as usize + 1);
    plans.push(Some((0u128, 0u128, 0usize, 0usize)));
    for level in 1..=levels {
        let best = items
            .iter()
            .enumerate()
            .filter_map(|(i, &(cost, size, ..))| {
                let units = sizes[i];
                if exact && units > level {
                    return None;
                }
                let prior = level.saturating_sub(units) as usize;
                let (price, total, count, _) = plans[prior]?;
                Some((price + cost, total + size, count + 1, i))
            })
            .min();
        plans.push(best);
    }
    let Some((cost, total, bundles, _)) = plans[levels as usize] else {
        return (json!({"status":"impossible"}), None);
    };
    let mut counts = vec![0usize; items.len()];
    let mut remaining = levels;
    while remaining > 0 {
        let i = plans[remaining as usize].unwrap().3;
        counts[i] += 1;
        remaining = remaining.saturating_sub(sizes[i]);
    }
    let picks = selections(items, counts);
    let mut plan = json!({"status":"optimal","items":picks,"bundles":bundles,"cost":fixed(cost,2),
        "quantity":amount(total),"extra":amount(total-target)});
    if !exact {
        let single = items.iter().filter_map(|r| r.2).min().unwrap();
        plan["savings"] = json!(fixed(single - cost, 2));
    }
    (plan, Some(cost))
}

pub(crate) fn calculate(input: &str) -> Result<Value> {
    let Request {
        items,
        target,
        budget,
    } = read_request(input)?;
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
        // 末件優惠按單件原價計算。先捨入末件，再套用整組優惠。
        let bundle = if item.last_discount.trim().is_empty() {
            price
        } else {
            let last = decimal(&item.last_discount, 2).with_context(|| format!("第 {n} 組末件折扣"))?;
            ensure!(item.packs >= 2 && last <= 10000, "第 {n} 組末件折扣須在 0 至 100 之間，且至少兩件");
            price * (item.packs - 1) as u128 + (price * (10000 - last) + 5000) / 10000
        };
        let discounted = (bundle * (10000 - discount) + 5000) / 10000;
        let rebate = decimal(&item.rebate, 2).with_context(|| format!("第 {n} 組固定折抵"))?;
        let cost = discounted
            .checked_sub(rebate)
            .with_context(|| format!("第 {n} 組固定折抵超過折後價"))?;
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
    let mut result = json!({"unit":base,"per":per,"target":target.map(amount),"items":results});
    let cap = (!budget.is_empty())
        .then(|| decimal(&budget, 2).context("預算"))
        .transpose()?;
    if let Some(cap) = cap {
        result["budget"] = json!(fixed(cap, 2));
        result["budget_basket"] = within_budget(&rows, cap);
    }
    if let Some(goal) = target {
        let (plan, minimum) = basket(&rows, goal, false);
        let (mut exact, cost) = if plan["extra"] == "0" {
            let mut same = plan.clone();
            same.as_object_mut().unwrap().remove("savings");
            (same, minimum)
        } else {
            basket(&rows, goal, true)
        };
        if let (Some(price), Some(best)) = (cost, minimum) {
            exact["premium"] = json!(fixed(price - best, 2));
        }
        if let (Some(minimum), Some(cap)) = (minimum, cap) {
            result["target_shortfall"] = json!(fixed(minimum.saturating_sub(cap), 2));
        }
        result["basket"] = plan;
        result["exact_basket"] = exact;
    }
    Ok(result)
}

pub fn cli(args: &[String]) -> Result<()> {
    if matches!(args,[flag] if flag=="--help" || flag=="-h") {
        println!(
            "agenticos --unit-price [JSON|TSV|-]\n標準輸入可貼上試算表，不含標題。各欄依序為名稱、整組售價、單件容量、單位、組內件數、折扣百分比、每組固定折抵、末件折扣百分比。後四欄可省略。填末件折扣時，第二欄改填單件原價。\nJSON 的 items 每筆包含 name、price、quantity、unit，可加整數 packs、字串 discount 和 rebate。選填 last_discount 時 price 為單件原價，packs 至少 2，末件先折價並四捨五入到分。第二件半價填 packs=2、last_discount=\"50\"。每組先按百分比折扣四捨五入到分，再減去固定折抵 rebate，不可超過折後價。target 以 g、ml、m 或 pcs 指定需求量。可另填 budget 指定預算，budget_basket 列出最多可買數量及餘額。除 packs 外皆使用字串。填入需求量會計算混搭方案 basket，exact_basket 顯示剛好買足的最低價組合，premium 為不多買的價差。無法剛好買足時狀態為 impossible。各方案超過 20000 格時狀態為 limit。"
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
