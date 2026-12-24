//! 家電用電估算。功率和時間各保留兩位，先合計再捨入。
use crate::calc::fixed_decimal::{decimal, fixed};
use anyhow::{Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::io::{self, Read};

pub(crate) const ID: &str = "utilities.energy-cost";
pub(crate) const HELP: &str = r#"家電用電估算。request 為 JSON 字串，例如 {"days":30,"rate":"3.25","items":[{"name":"螢幕","watts":"40","hours":"8","standby":"0.5","quantity":2}]}。days 為 1 至 366 天，rate 為每度單價字串，最多四位小數。items 可列 1 至 24 種家電，使用功率 watts、每天使用小時 hours、剩餘時間的待機功率 standby 均為非負十進位字串，最多兩位小數。每項可加 active_days 整數指定使用天數（0 至 days，預設每天），hours 和 peak_hours 是每個使用日的時數，未使用日全天按待機功率計。standby 預設 0，quantity 預設 1，最多 999 台。回傳各項和合計的使用、待機、總度數及單一費率估計費用。要比較分時電價，在最外層加入 time_of_use 物件 {"peak_hours":"8","peak_rate":"5","off_peak_rate":"2"} 指定每日尖峰總時數與尖峰、離峰單價，每項家電也須提供 peak_hours 表示每日尖峰使用時數。savings 為單一費率減分時費用。"#;
const LIMIT: usize = 16384;
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    days: u16,
    rate: String,
    items: Vec<Item>,
    time_of_use: Option<Tariff>,
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Tariff {
    peak_hours: String,
    peak_rate: String,
    off_peak_rate: String,
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Item {
    name: String,
    watts: String,
    hours: String,
    active_days: Option<u16>,
    peak_hours: Option<String>,
    standby: Option<String>,
    quantity: Option<u16>,
}

pub(crate) fn calculate(text: &str) -> Result<Value> {
    ensure!(text.len() <= LIMIT, "資料超過 16 KiB");
    let req: Request = serde_json::from_str(text)?;
    ensure!(
        (1..=366).contains(&req.days) && (1..=24).contains(&req.items.len()),
        "請提供 1 至 366 天與 1 至 24 項家電"
    );
    let rate = decimal(&req.rate, 4)?;
    // 原始單位為千萬分之一度，費用取到百分位。
    let kwh = |n: u128| fixed((n + 5000) / 10000, 3);
    let cents = |n: u128| (n + 500_000_000) / 1_000_000_000;
    let cost = |n| fixed(cents(n), 2);
    let tariff = if let Some(t) = req.time_of_use {
        let duration = decimal(&t.peak_hours, 2)?;
        ensure!(duration <= 2400, "每日尖峰時數不可超過 24");
        Some((
            duration,
            decimal(&t.peak_rate, 4)?,
            decimal(&t.off_peak_rate, 4)?,
        ))
    } else {
        None
    };
    let summary = |active: u128, idle: u128, peak: u128, peak_idle: u128| {
        let total = active + idle;
        let mut row = json!({"active_kwh":kwh(active),"standby_kwh":kwh(idle),"kwh":kwh(total),"cost":cost(total*rate),"standby_cost":cost(idle*rate)});
        if let Some((_, high, low)) = tariff {
            let rest = total - peak;
            let bill = peak * high + rest * low;
            let flat = total * rate;
            let diff = cents(flat.abs_diff(bill));
            let sign = if bill > flat && diff > 0 { "-" } else { "" };
            row["time_of_use"] = json!({
                "peak_kwh":kwh(peak),"off_peak_kwh":kwh(rest),
                "peak_cost":cost(peak*high),"off_peak_cost":cost(rest*low),
                "standby_cost":cost(peak_idle*high+(idle-peak_idle)*low),
                "cost":cost(bill),"savings":format!("{sign}{}",fixed(diff,2))
            });
        }
        row
    };
    let (mut active, mut idle, mut peak, mut peak_idle) = (0, 0, 0, 0);
    let mut items = Vec::new();
    for (i, item) in req.items.iter().enumerate() {
        let name = item.name.trim();
        let count = item.quantity.unwrap_or(1);
        let hours = decimal(&item.hours, 2)?;
        ensure!(
            !name.is_empty()
                && name.chars().count() <= 48
                && !name.chars().any(char::is_control)
                && (1..=999).contains(&count)
                && hours <= 2400,
            "第 {} 項請檢查名稱、台數及每日使用時間",
            i + 1
        );
        let days = item.active_days.unwrap_or(req.days);
        ensure!(days <= req.days, "第 {} 項使用天數超過估算天數", i + 1);
        let period = u128::from(req.days);
        let usage = u128::from(days);
        let watts = decimal(&item.watts, 2)? * u128::from(count);
        let standby = decimal(item.standby.as_deref().unwrap_or("0"), 2)? * u128::from(count);
        let on = watts * hours * usage;
        let off = standby * (2400 * period - hours * usage);
        let (peak_on, peak_off) = match (tariff, item.peak_hours.as_deref()) {
            (Some((duration, _, _)), Some(input)) => {
                let h = decimal(input, 2)?;
                ensure!(
                    h <= duration && h <= hours && hours - h <= 2400 - duration,
                    "第 {} 項的使用時間超過尖峰或離峰時段",
                    i + 1
                );
                (watts * h * usage, standby * (duration * period - h * usage))
            }
            (None, None) => (0, 0),
            _ => anyhow::bail!("第 {} 項的尖峰使用時數必須和分時電價一起設定", i + 1),
        };
        active += on;
        idle += off;
        peak += peak_on + peak_off;
        peak_idle += peak_off;
        let mut row = summary(on, off, peak_on + peak_off, peak_off);
        row["name"] = json!(name);
        row["quantity"] = json!(count);
        if item.active_days.is_some() {
            row["active_days"] = json!(days);
        }
        items.push(row);
    }
    Ok(
        json!({"days":req.days,"rate":fixed(rate,4),"items":items,"total":summary(active,idle,peak,peak_idle)}),
    )
}
pub fn cli(args: &[String]) -> Result<()> {
    ensure!(args.len() <= 1, "請提供一份 JSON");
    let mut input = String::new();
    match args.first().map(String::as_str) {
        Some("-h" | "--help") => {
            println!("agenticos --energy-cost [JSON|-]\n{HELP}");
            return Ok(());
        }
        Some("-") | None => {
            io::stdin()
                .take(LIMIT as u64 + 1)
                .read_to_string(&mut input)?;
        }
        Some(text) => input.push_str(text),
    }
    println!("{}", calculate(&input)?);
    Ok(())
}
