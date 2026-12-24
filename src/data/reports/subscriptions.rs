//! 以原始扣款日為基準，依指定年度產生單一幣別的訂閱明細。
use super::{MAX_INPUT, date, page};
use crate::calc::fixed_decimal::{decimal, fixed};
use anyhow::{Context, Result, ensure};
use chrono::{Datelike, Days, Months, NaiveDate};
use serde::Deserialize;
use serde_json::{Value, json};

pub(crate) const ID: &str = "utilities.subscriptions";
pub(crate) const HELP: &str = r#"訂閱行事曆。request 為 JSON 字串，例如 {"year":2028,"items":[{"name":"雲端","amount":"99.90","start":"2028-01-31","cycle":"monthly","through":"2028-03-31"}]}。year 為 1 至 9999，items 為 1 至 24 筆同幣別訂閱，amount 為正額十進位字串，最多九位整數、兩位小數。start 首次扣款日和選填的 through 截止日均為 YYYY-MM-DD，含當天。cycle 可用 weekly、monthly、quarterly、yearly。短月取月底，之後回到原始日期。可選 month 1 至 12 篩選明細和小計，年總額及十二個月統計不受影響。用 next_offset 作 offset 續查，limit 預設 20，最多 50。只試算，不會實際扣款或修改訂閱。"#;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    year: i32,
    month: Option<u32>,
    items: Vec<Subscription>,
    offset: Option<usize>,
    limit: Option<usize>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Subscription {
    name: String,
    amount: String,
    start: String,
    through: Option<String>,
    cycle: Cycle,
}

#[derive(Deserialize)]
#[serde(rename_all = "lowercase")]
enum Cycle {
    Weekly,
    Monthly,
    Quarterly,
    Yearly,
}

impl Subscription {
    fn charges(&self, year: i32, mut record: impl FnMut(NaiveDate)) -> Result<()> {
        let start = date(&self.start)?;
        let last = NaiveDate::from_ymd_opt(year, 12, 31).unwrap();
        let end = match self.through.as_deref() {
            Some(raw) => {
                let through = date(raw)?;
                ensure!(through >= start, "截止日不可早於首次扣款日");
                through.min(last)
            }
            None => last,
        };
        let first = NaiveDate::from_ymd_opt(year, 1, 1).unwrap().max(start);
        if first > end {
            return Ok(());
        }
        // 直接跳到查詢年，計算量不隨訂閱年齡增加。
        let interval = match self.cycle {
            Cycle::Weekly => {
                let skip = (first - start).num_days() as u64;
                let mut day = start + Days::new(skip.div_ceil(7) * 7);
                while day <= end {
                    record(day);
                    day += chrono::TimeDelta::weeks(1);
                }
                return Ok(());
            }
            Cycle::Monthly => 1,
            Cycle::Quarterly => 3,
            Cycle::Yearly => 12,
        };
        let months = (year - start.year()) as u32 * 12;
        let delta = (months + first.month0() - start.month0()).div_ceil(interval) * interval;
        // 每次都從 start 推算，避免二月縮短後永久改變原本的扣款日。
        for step in (delta..=months + 11 - start.month0()).step_by(interval as usize) {
            let day = start + Months::new(step);
            if day > end {
                break;
            }
            record(day);
        }
        Ok(())
    }
}

pub(crate) fn calculate(raw: &str) -> Result<Value> {
    ensure!(raw.len() <= MAX_INPUT, "資料超過 64 KiB");
    let req: Request =
        serde_json::from_str(raw).map_err(|_| anyhow::anyhow!("請核對訂閱欄位、週期與資料格式"))?;
    ensure!(
        (1..=9999).contains(&req.year) && req.month.is_none_or(|m| (1..=12).contains(&m)),
        "請檢查年度和月份"
    );
    ensure!((1..=24).contains(&req.items.len()), "請提供 1 至 24 筆訂閱");
    let mut months = [(0u32, 0u128); 12];
    let mut events = Vec::new();
    let mut amounts = Vec::with_capacity(req.items.len());
    let mut subtotal = 0;
    for (i, item) in req.items.iter().enumerate() {
        let name = item.name.trim();
        ensure!(
            !name.is_empty()
                && name.chars().count() <= 48
                && !item.name.chars().any(char::is_control),
            "第 {} 筆請輸入 1 至 48 字的名稱",
            i + 1
        );
        let amount =
            decimal(&item.amount, 2).with_context(|| format!("第 {} 筆金額格式錯誤", i + 1))?;
        ensure!(amount > 0, "第 {} 筆金額須大於零", i + 1);
        amounts.push(fixed(amount, 2));
        item.charges(req.year, |day| {
            let m = &mut months[day.month0() as usize];
            m.0 += 1;
            m.1 += amount;
            if req.month.is_none_or(|month| month == day.month()) {
                subtotal += amount;
                events.push((day, i));
            }
        })
        .map_err(|e| anyhow::anyhow!("第 {} 筆日期錯誤，{e}", i + 1))?;
    }
    events.sort_unstable();
    let mut report = page(
        events,
        req.offset.unwrap_or(0),
        req.limit.unwrap_or(20),
        |day, i| json!({"date":day.to_string(), "row":i+1, "name":req.items[i].name.trim(), "amount":amounts[i]}),
    )?;
    let total = months.iter().map(|m| m.1).sum();
    report["year"] = json!(req.year);
    report["month"] = json!(req.month);
    report["annual_total"] = json!(fixed(total, 2));
    report["subtotal"] = json!(fixed(subtotal, 2));
    report["months"] = Value::Array(months.into_iter().enumerate().map(|(i,(count,amount))|
        json!({"month":i+1, "count":count, "amount":fixed(amount,2)})).collect());
    Ok(report)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn anchor_recovers_after_short_months() {
        let r = calculate(r#"{"year":2028,"items":[{"name":"甲","amount":"0.10","cycle":"monthly","start":"2027-12-31","through":"2028-03-31"},{"name":"乙","amount":"0.2","cycle":"yearly","start":"2024-02-29"}]}"#).unwrap();
        assert_eq!(r["annual_total"], "0.50");
        assert_eq!(r["items"][1]["date"], "2028-02-29");
        assert_eq!(r["items"][2]["row"], 2);
        assert_eq!(r["items"][3]["date"], "2028-03-31");
    }
}
