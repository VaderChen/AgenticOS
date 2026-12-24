//! 同一份庫存僅扣一次，依各餐份數換算後才統一進位。
use super::lists::{valid_name, valid_text};
use crate::calc::fixed_decimal::{decimal, fixed};
use anyhow::{Context, Result, ensure};
use num_bigint_dig::BigUint;
use num_integer::Integer;
use num_traits::{ToPrimitive, Zero};
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
    collections::BTreeMap,
    io::{self, Read},
};

pub(crate) const ID: &str = "utilities.meal-plan";
pub(crate) const HELP: &str = r#"多餐備料。request 是 JSON 字串，例 {"items":[{"meal":"午餐","from":2,"to":3,"name":"米","amount":"200","unit":"g","stock":"100","pack_size":"500","pack_price":"48"},{"meal":"晚餐","name":"米","amount":"1/4","unit":"kg"}]}。1 至 100 列，整份最多 32 KiB。每列 meal、name 必填，from、to 是原始與目標份數，預設 1，範圍 1 至 999，同一餐須一致。用量為正數字串，支援分數，省略表示適量。公制重量及容量換成 g 和 mL，其他單位須相同。同食材的庫存、每包量和每包價格集中一列填寫。shopping 是可交給 shopping_add 的品項，須依清單限制分批，無法無損轉入時為 null。只試算，不改清單。"#;
const LIMIT: usize = 32768;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    items: Vec<Row>,
}
fn one() -> u64 {
    1
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Row {
    meal: String,
    #[serde(default = "one")]
    from: u64,
    #[serde(default = "one")]
    to: u64,
    name: String,
    #[serde(default)]
    amount: String,
    #[serde(default)]
    unit: String,
    #[serde(default)]
    stock: String,
    #[serde(default)]
    pack_size: String,
    #[serde(default)]
    pack_price: String,
}

// 各餐分母可能互質。每次相加先求公分母再約分，不把浮點近似值帶到整包進位。
#[derive(Clone)]
struct Amount(BigUint, BigUint);
impl Default for Amount {
    fn default() -> Self {
        Self(BigUint::zero(), 1u32.into())
    }
}
impl Amount {
    fn parse(input: &str, zero: bool, scale: u64, from: u64, to: u64) -> Option<Self> {
        let (n, d) = crate::calc::recipe::parse(input.trim(), zero)?;
        Some(Self((n * scale * to).into(), (d * from).into()))
    }
    fn add(&mut self, other: &Self) {
        let denom = self.1.lcm(&other.1);
        let n = &self.0 * (&denom / &self.1) + &other.0 * (&denom / &other.1);
        let gcd = n.gcd(&denom);
        *self = Self(n / &gcd, denom / gcd);
    }
    fn less(&self, other: &Self) -> Self {
        let a = &self.0 * &other.1;
        let b = &other.0 * &self.1;
        if a <= b {
            Self::default()
        } else {
            Self(a - b, &self.1 * &other.1)
        }
    }
    fn text(&self) -> String {
        let (whole, r) = self.0.div_rem(&self.1);
        if r.is_zero() {
            return whole.to_string();
        }
        let g = r.gcd(&self.1);
        let f = format!("{}/{}", r / &g, &self.1 / g);
        if whole.is_zero() {
            f
        } else {
            format!("{whole} {f}")
        }
    }
}

fn unit(s: &str) -> (&str, u64) {
    match s.trim() {
        "kg" | "公斤" | "千克" => ("g", 1000),
        "g" | "公克" | "克" => ("g", 1),
        "L" | "l" | "公升" | "升" => ("mL", 1000),
        "mL" | "ml" | "毫升" | "毫公升" => ("mL", 1),
        u => (u, 1),
    }
}

#[derive(Default)]
struct Pantry {
    stock: Amount,
    pack: Option<Amount>,
    price: Option<u128>,
}
#[derive(Default)]
struct Group {
    meals: Vec<String>,
    need: Amount,
    taste: bool,
    pantry: Option<Pantry>,
}

fn include(
    row: Row,
    groups: &mut BTreeMap<(String, String), usize>,
    items: &mut Vec<Group>,
    meals: &mut BTreeMap<String, (u64, u64)>,
) -> Result<()> {
    let meal = row.meal.trim();
    let name = row.name.trim();
    let (unit, scale) = unit(&row.unit);
    ensure!(
        valid_name(meal) && valid_name(name) && valid_text(unit, 24),
        "餐名、食材或單位無效"
    );
    ensure!(
        (1..=999).contains(&row.from) && (1..=999).contains(&row.to),
        "份數須為 1 至 999"
    );
    let servings = (row.from, row.to);
    ensure!(
        *meals.entry(meal.to_owned()).or_insert(servings) == servings,
        "同一餐的原始與目標份數須一致"
    );
    let index = *groups.entry((name.into(), unit.into())).or_insert_with(|| {
        items.push(Group::default());
        items.len() - 1
    });
    let g = &mut items[index];
    if !g.meals.iter().any(|m| m == meal) {
        g.meals.push(meal.into())
    }
    let has_supply = [&row.stock, &row.pack_size, &row.pack_price]
        .iter()
        .any(|s| !s.trim().is_empty());
    if row.amount.trim().is_empty() {
        ensure!(!has_supply, "適量食材不能指定庫存或包裝");
        g.taste = true;
        return Ok(());
    }
    g.need
        .add(&Amount::parse(&row.amount, false, scale, row.from, row.to).context("用量無效")?);
    if has_supply {
        ensure!(g.pantry.is_none(), "同食材的庫存與包裝請集中在同一列");
        let mut supply = Pantry::default();
        if !row.stock.trim().is_empty() {
            supply.stock = Amount::parse(&row.stock, true, scale, 1, 1).context("現有量無效")?;
        }
        if !row.pack_size.trim().is_empty() {
            supply.pack =
                Some(Amount::parse(&row.pack_size, false, scale, 1, 1).context("每包用量無效")?);
        }
        if !row.pack_price.trim().is_empty() {
            ensure!(supply.pack.is_some(), "每包價格須搭配每包用量");
            supply.price = Some(decimal(&row.pack_price, 2).context("每包價格無效")?);
        }
        g.pantry = Some(supply);
    }
    Ok(())
}

pub(crate) fn calculate(input: &str) -> Result<Value> {
    ensure!(input.len() <= LIMIT, "多餐備料超過 32 KiB");
    let data: Request = serde_json::from_str(input).context("請檢查多餐備料的欄位與型別")?;
    ensure!(
        (1..=100).contains(&data.items.len()),
        "請提供 1 至 100 列食材"
    );
    let (mut index, mut groups, mut meals) = (BTreeMap::new(), Vec::new(), BTreeMap::new());
    for (i, r) in data.items.into_iter().enumerate() {
        include(r, &mut index, &mut groups, &mut meals)
            .with_context(|| format!("第 {} 列", i + 1))?;
    }
    let mut result = vec![Value::Null; groups.len()];
    let mut subtotal = 0u128;
    let (mut unpriced, mut taste, mut buy_count) = (0, 0, 0);
    let mut shopping = Some(Vec::new());
    let mut ordered: Vec<_> = index.into_iter().collect();
    ordered.sort_unstable_by_key(|(_, i)| *i);
    for ((name, unit), i) in ordered {
        let Group {
            meals,
            need,
            taste: season,
            pantry,
        } = std::mem::take(&mut groups[i]);
        taste += usize::from(season);
        let Pantry { stock, pack, price } = pantry.unwrap_or_default();
        let measured = !need.0.is_zero();
        let buy = need.less(&stock);
        let missing = !buy.0.is_zero();
        let mut supply = stock.clone();
        let mut packs = None;
        if let Some(p) = &pack {
            let count = (&buy.0 * &p.1)
                .div_ceil(&(&buy.1 * &p.0))
                .to_u64()
                .context("包數超出範圍")?;
            supply.add(&Amount(&p.0 * count, p.1.clone()));
            packs = Some(count);
        } else {
            supply.add(&buy);
        }
        let cost = if missing {
            price.zip(packs).map(|(v, n)| v * u128::from(n))
        } else {
            Some(0)
        };
        let price_text = price.map(|p| fixed(p, 2));
        let deficit = buy.text();
        if missing {
            buy_count += 1;
            subtotal += cost.unwrap_or(0);
            unpriced += usize::from(cost.is_none());
            let spec = |s: &str| format!("{s} {unit}").trim_end().to_owned();
            let (count, desc, note) = if let Some(p) = &pack {
                (
                    packs.unwrap_or(0),
                    spec(&p.text()),
                    format!("需採買 {}", spec(&deficit)),
                )
            } else if let Ok(n @ 1..=999) = deficit.parse::<u64>() {
                (n, unit.clone(), String::new())
            } else {
                (1, spec(&deficit), String::new())
            };
            // 每列都能無損轉成採買清單時才交付整份清單，避免局部遺漏。
            if count > 999 || !valid_text(&desc, 96) || !valid_text(&note, 240) {
                shopping = None;
            } else if let Some(list) = &mut shopping {
                list.push(json!({"name":name,"quantity":count,"unit":desc,"price":price_text.as_deref().unwrap_or(""),"note":note}));
            }
        }
        result[i] = json!({"name":name,"unit":unit,"meals":meals,"to_taste":season,
            "required":measured.then(||need.text()),"stock":measured.then(||stock.text()),
            "buy":measured.then_some(deficit),"pack_size":pack.map(|p|p.text()),"packs":packs,
            "pack_price":price_text,"cost":cost.map(|v|fixed(v,2)),
            "left":measured.then(||supply.less(&need).text())});
    }
    Ok(
        json!({"meal_count":meals.len(),"ingredient_count":result.len(),"buy_count":buy_count,"taste_count":taste,
        "subtotal":fixed(subtotal,2),"unpriced":unpriced,"total":(unpriced==0).then(||fixed(subtotal,2)),
        "items":result,"shopping":shopping}),
    )
}

pub fn cli(args: &[String]) -> Result<()> {
    ensure!(args.len() <= 1, "請提供一份多餐備料 JSON");
    let mut buf = String::new();
    let text = match args.first().map(String::as_str) {
        Some("-h" | "--help") => {
            println!("agenticos --meal-plan [JSON|-]\n{HELP}");
            return Ok(());
        }
        None | Some("-") => {
            io::stdin()
                .take(LIMIT as u64 + 1)
                .read_to_string(&mut buf)?;
            &buf
        }
        Some(s) => s,
    };
    println!("{}", calculate(text)?);
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    fn run(rows: Value) -> Value {
        calculate(&json!({"items": rows}).to_string()).unwrap()
    }

    #[test]
    fn shared_pantry_before_rounding() {
        let result = run(json!([
            {"meal":"午餐","from":2,"to":3,"name":"米","amount":"200","unit":"公克","stock":"100","pack_size":"500","pack_price":"48"},
            {"meal":"晚餐","name":"米","amount":"1/4","unit":"kg"},
            {"meal":"晚餐","name":"水","amount":"1","unit":"公升","stock":"1"},
            {"meal":"晚餐","name":"鹽"}
        ]));
        let rice = &result["items"][0];
        assert_eq!(rice["required"], "550");
        assert_eq!(rice["buy"], "450");
        assert_eq!(rice["left"], "50");
        assert_eq!(result["total"], "48.00");
        assert_eq!(result["taste_count"], 1);
        assert!(result["items"][2]["buy"].is_null());
        assert_eq!(
            result["shopping"],
            json!([{"name":"米","quantity":1,"unit":"500 g","price":"48.00","note":"需採買 450 g"}])
        );
    }
    #[test]
    fn exact_shares_free_and_unknown() {
        let r = run(json!([
            {"meal":"A","name":"奶","amount":"1/3","unit":"L","pack_size":"1","pack_price":"0"},
            {"meal":"B","name":"奶","amount":"666 2/3","unit":"毫升"},
            {"meal":"B","name":"奶","amount":"1/4","unit":"杯"},
            {"meal":"B","name":"奶","unit":"杯"}
        ]));
        assert_eq!(r["items"][0]["packs"], 1);
        assert_eq!(r["items"][0]["left"], "0");
        assert_eq!(r["items"][1]["to_taste"], true);
        assert_eq!(r["shopping"][1]["unit"], "1/4 杯");
        assert_eq!(r["subtotal"], "0.00");
        assert_eq!(r["unpriced"], 1);
        assert!(r["total"].is_null());
        let huge = run(
            json!([{"meal":"測試","name":"米","to":999,"unit":"kg","amount":"999999.999","pack_size":"0.001","pack_price":"999999999.99"}]),
        );
        assert_eq!(huge["items"][0]["packs"], 998999999001_u64);
        assert!(huge["shopping"].is_null());
    }
    #[test]
    fn unrelated_denominators_and_repeated_supply() {
        let mut rows = Vec::new();
        for d in [
            997, 991, 983, 977, 971, 967, 953, 947, 941, 937, 929, 919, 911, 907, 887, 883,
        ] {
            rows.push(json!({"name":"米","meal":"A","amount":format!("1/{d}")}));
        }
        for d in [
            997, 991, 983, 977, 971, 967, 953, 947, 941, 937, 929, 919, 911, 907, 887, 883,
        ] {
            rows.push(json!({"name":"米","meal":"B","amount":format!("{}/{d}",d-1)}));
        }
        assert_eq!(run(json!(rows))["items"][0]["required"], "16");
        let original = json!({"meal":"湯","name":"水","amount":"1","unit":"公升","stock":"1/2"});
        for bad in [
            json!({"meal":"湯","name":"水","amount":"1","unit":"ml","pack_size":"500"}),
            json!({"meal":"湯","name":"蛋","to":2}),
            json!({"meal":"粥","name":"水","stock":"1"}),
            json!({"meal":"粥","name":"水","amount":"1","pack_price":"0"}),
            json!({"meal":"粥","name":"水","amount":"1/0"}),
            json!({"meal":"粥","name":"水","amount":"1","from":0}),
        ] {
            let input = json!({"items":[original,bad]}).to_string();
            assert!(calculate(&input).is_err());
        }
    }
}
