//! 用預留量、在途量及最低訂購箱數規劃採購，同一幣別以分為單位計算。
use super::{MAX_INPUT, page};
use crate::calc::fixed_decimal::{decimal, fixed};
use anyhow::{Context, Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::collections::{BTreeMap, HashSet};

pub(crate) const ID: &str = "office.purchase-plan";
pub(crate) const HELP: &str = r#"採購清單，依供應商彙總整箱補貨和金額。只試算，不下單。request 是 JSON 字串，例如 {"rows":"文具行\tA4\t5\t2\t3\t20\t6\t4\t1.25"}。每行依序為供應商、品號、現有、在途、預留、目標、每箱件數、最低箱數、每件單價，以 Tab 分欄，不含標題。最多 128 筆，供應商及品號組合不可重複。件數和箱數為 0 到 1000000 的整數，每箱至少一件，同一幣別單價最多九位整數和兩位小數。有缺口才套用最低箱數。可用 supplier 選供應商、orders_only 設 true 只列需採購項目。suppliers 一律保留各家總額，subtotal 是所選金額。以 next_offset 當 offset 續查，limit 預設 20，最多 50。"#;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    rows: String,
    supplier: Option<String>,
    #[serde(default)]
    orders_only: bool,
    #[serde(default)]
    offset: usize,
    limit: Option<usize>,
}

#[derive(Default)]
struct Total {
    orders: usize,
    boxes: u64,
    units: u64,
    cents: u128,
}

impl Total {
    fn include(&mut self, boxes: u64, units: u64, cents: u128) {
        self.orders += usize::from(boxes > 0);
        self.boxes += boxes;
        self.units += units;
        self.cents += cents;
    }
}

fn label(value: &str) -> Result<&str> {
    let name = value.trim();
    ensure!(
        !name.is_empty() && name.chars().count() <= 48 && !name.chars().any(char::is_control),
        "供應商及品號需各填 1 至 48 個字"
    );
    Ok(name)
}

fn count(value: &str) -> Result<u64> {
    let value = value.trim();
    ensure!(
        !value.is_empty() && value.bytes().all(|c| c.is_ascii_digit()),
        "數量須為非負整數"
    );
    value
        .parse::<u64>()
        .ok()
        .filter(|&n| n <= 1_000_000)
        .context("數量上限為 1000000")
}

pub(crate) fn calculate(raw: &str) -> Result<Value> {
    ensure!(raw.len() <= MAX_INPUT, "輸入超過 64 KiB");
    let req: Request =
        serde_json::from_str(raw).map_err(|_| anyhow::anyhow!("採購清單參數無效"))?;
    let selected = req.supplier.as_deref().map(label).transpose()?;
    let mut seen = HashSet::new();
    let mut suppliers = BTreeMap::<&str, Total>::new();
    let mut total = Total::default();
    let mut items = Vec::new();
    for (i, line) in req.rows.lines().enumerate() {
        if line.trim().is_empty() {
            continue;
        }
        let row = i + 1;
        ensure!(seen.len() < 128, "最多 128 筆");
        let mut fields = line.split('\t').map(str::trim);
        let mut field = || {
            fields
                .next()
                .with_context(|| format!("第 {row} 行需有九欄"))
        };
        let supplier = label(field()?).with_context(|| format!("第 {row} 行供應商無效"))?;
        let sku = label(field()?).with_context(|| format!("第 {row} 行品號無效"))?;
        ensure!(seen.insert((supplier, sku)), "第 {row} 行供應商與品號重複");
        let mut quantity =
            |key: &str| count(field()?).with_context(|| format!("第 {row} 行{key}無效"));
        let current = quantity("現有量")?;
        let incoming = quantity("在途量")?;
        let reserved = quantity("預留量")?;
        let target = quantity("目標量")?;
        let pack = quantity("每箱件數")?;
        ensure!(pack > 0, "第 {row} 行每箱件數須大於零");
        let minimum = quantity("最低箱數")?;
        let price = decimal(field()?, 2).with_context(|| format!("第 {row} 行單價無效"))?;
        ensure!(fields.next().is_none(), "第 {row} 行需有九欄");

        // 最多 128 筆，每筆最多 10¹² 件，總件數可用安全整數，金額用 u128 定點數。
        let available = current + incoming;
        let [gap, boxes, units, projected] =
            crate::data::table_reports::replenish(available, target + reserved, pack, minimum);
        let cost = price * u128::from(units);
        suppliers
            .entry(supplier)
            .or_default()
            .include(boxes, units, cost);
        if selected.is_some_and(|s| supplier != s) || (req.orders_only && boxes == 0) {
            continue;
        }
        total.include(boxes, units, cost);
        items.push((
            row,
            (
                supplier,
                sku,
                gap,
                boxes,
                units,
                projected - reserved,
                price,
                cost,
            ),
        ));
    }
    ensure!(!seen.is_empty(), "請輸入採購資料");
    ensure!(
        selected.is_none_or(|s| suppliers.contains_key(s)),
        "找不到指定的供應商"
    );
    let mut result = page(
        items,
        req.offset,
        req.limit.unwrap_or(20),
        |row, (supplier, sku, gap, boxes, units, projected, price, cost)| {
            json!({
                "row":row, "supplier":supplier, "sku":sku, "shortfall":gap,
                "boxes":boxes, "order_units":units, "projected_units":projected,
                "unit_price":fixed(price,2), "amount":fixed(cost,2)
            })
        },
    )?;
    result["suppliers"] = Value::Array(suppliers.into_iter().map(|(supplier, t)| json!({
        "supplier":supplier, "orders":t.orders, "boxes":t.boxes, "order_units":t.units, "amount":fixed(t.cents,2)
    })).collect());
    result["orders"] = json!(total.orders);
    result["boxes"] = json!(total.boxes);
    result["order_units"] = json!(total.units);
    result["subtotal"] = json!(fixed(total.cents, 2));
    Ok(result)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reservations_can_exceed_supply_and_minimum_needs_a_shortfall() -> Result<()> {
        let result =
            calculate(r#"{"rows":"甲\tX\t1\t2\t9\t2\t3\t4\t0.10\n甲\tY\t2\t2\t1\t3\t1\t4\t9"}"#)?;
        assert_eq!(result["items"][0]["shortfall"], 8);
        assert_eq!(result["items"][0]["projected_units"], 6);
        assert_eq!(result["items"][1]["boxes"], 0);
        assert_eq!(result["subtotal"], "1.20");
        Ok(())
    }

    #[test]
    fn totals_do_not_round_large_orders_or_depend_on_page() -> Result<()> {
        let result = calculate(
            r#"{"rows":"甲\tX\t0\t0\t0\t1\t1000000\t1000000\t999999999.99\n乙\tY\t0\t0\t1\t0\t1\t1\t0.01","limit":1}"#,
        )?;
        assert_eq!(result["subtotal"], "999999999990000000000.01");
        assert_eq!(result["next_offset"], 1);
        assert_eq!(result["orders"], 2);
        Ok(())
    }
}
