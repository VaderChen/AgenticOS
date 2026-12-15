//! 以公曆日期計算工作日，週一是 1，週日是 7。不套用裝置時區或地區假日。
use anyhow::{Result, bail, ensure};
use chrono::{Datelike, NaiveDate};
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
    collections::BTreeSet,
    io::{self, Read},
};

pub(crate) const ID: &str = "office.workdays";

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Cycle {
    anchor: String,
    pattern: String,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    cycle: Option<Cycle>,
    start: String,
    end: Option<String>,
    offset: Option<i32>,
    month_page: Option<u32>,
    weekend: Option<Vec<u8>>,
    #[serde(default)]
    holidays: Vec<String>,
    #[serde(default)]
    workdays: Vec<String>,
}

fn date(s: &str) -> Result<NaiveDate> {
    let d = s.parse::<NaiveDate>()?;
    ensure!(
        d.year() > 0 && d.year() <= 9999 && d.to_string() == s,
        "請用 YYYY-MM-DD 日期"
    );
    Ok(d)
}

pub(crate) fn calculate(input: &str) -> Result<Value> {
    ensure!(input.len() <= 16384, "資料超過 16 KiB");
    let req: Request = serde_json::from_str(input)?;
    let start = date(&req.start)?;
    // 每週與輪班共用週期計算，固定錨點讓跨月或反向查詢不會重新起算。
    let (anchor, pattern) = if let Some(cycle) = req.cycle {
        ensure!(req.weekend.is_none(), "輪班週期與每週休息日不能同時指定");
        let pattern = cycle.pattern;
        ensure!(
            (2..=31).contains(&pattern.len())
                && pattern.bytes().all(|b| matches!(b, b'0' | b'1'))
                && pattern.contains('1'),
            "輪班週期須為 2 至 31 個 0 或 1，至少一天上班"
        );
        (date(&cycle.anchor)?, pattern.into_bytes())
    } else {
        let weekend = req.weekend.unwrap_or_else(|| vec![6, 7]);
        ensure!(weekend.iter().all(|n| (1..=7).contains(n)), "例休日須為 1 至 7");
        let pattern: Vec<_> = (1..=7)
            .map(|day| if weekend.contains(&day) { b'0' } else { b'1' })
            .collect();
        ensure!(pattern.contains(&b'1'), "至少保留一個工作日");
        // 1970-01-05 是週一。
        (NaiveDate::from_ymd_opt(1970, 1, 5).unwrap(), pattern)
    };
    let period = pattern.len() as i64;
    let shifts = pattern.iter().filter(|&&day| day == b'1').count() as i64;
    let dates = |items: Vec<String>| {
        items
            .iter()
            .map(|s| date(s))
            .collect::<Result<BTreeSet<_>>>()
    };
    let off = dates(req.holidays)?;
    let on = dates(req.workdays)?;
    ensure!(off.is_disjoint(&on), "同一天不可同時放假與補班");
    let regular = |d: NaiveDate| pattern[(d - anchor).num_days().rem_euclid(period) as usize] == b'1';
    let working = |d: NaiveDate| on.contains(&d) || (regular(d) && !off.contains(&d));
    let count_range = |start: NaiveDate, end: NaiveDate| {
        let days = (end - start).num_days() + 1;
        // 完整週期直接計數，只需查剩餘天數與有變動的日期。
        let mut count = days / period * shifts;
        for d in start.iter_days().take((days % period) as usize) {
            count += i64::from(regular(d));
        }
        count -= off.range(start..=end).filter(|&&d| regular(d)).count() as i64;
        count += on.range(start..=end).filter(|&&d| !regular(d)).count() as i64;
        count
    };
    let (end, days, total) = match (req.end, req.offset) {
        (Some(s), None) => {
            let end = date(&s)?;
            ensure!(end >= start, "結束日早於起始日");
            let days = (end - start).num_days() + 1;
            let count = count_range(start, end);
            (end, days, count)
        }
        (None, Some(n)) => {
            ensure!((-10000..=10000).contains(&n), "工作日增減範圍為正負 10000");
            let mut end = start;
            let mut remaining = n.abs();
            while remaining > 0 {
                let next = if n > 0 {
                    end.succ_opt()
                } else {
                    end.pred_opt()
                };
                let Some(d) = next.filter(|d| (1..=9999).contains(&d.year())) else {
                    bail!("結果超出日期範圍")
                };
                end = d;
                remaining -= i32::from(working(end));
            }
            (end, (end - start).num_days().abs(), i64::from(n.abs()))
        }
        _ => bail!("請提供 end 或 offset 其中一項"),
    };
    let mut result = json!({"start":req.start,"end":end.to_string(),"offset":req.offset,"calendar_days":days,"working_days":total,"days_off":days-total,"end_is_workday":working(end)});
    if let Some(page) = req.month_page {
        // 推算模式一律排除起始日，向前推算時仍按月份由早到晚排列。
        let (lo, hi) = match req.offset {
            Some(n) if n < 0 => (end, start.pred_opt().unwrap()),
            Some(_) if days > 0 => (start.succ_opt().unwrap(), end),
            _ => (start, end),
        };
        let index = |d: NaiveDate| d.year() as u32 * 12 + d.month0();
        let months = if days == 0 {
            0
        } else {
            index(hi) - index(lo) + 1
        };
        let pages = months.div_ceil(12).max(1);
        ensure!((1..=pages).contains(&page), "月份頁碼須為 1 至 {pages}");
        let first = (page - 1) * 12;
        let mut rows = Vec::new();
        for i in first..months.min(first + 12) {
            let key = index(lo) + i;
            let month = NaiveDate::from_ymd_opt((key / 12) as i32, key % 12 + 1, 1).unwrap();
            let from = month.max(lo);
            let to = (month + chrono::Months::new(1)).pred_opt().unwrap().min(hi);
            let working_days = count_range(from, to);
            let calendar_days = (to - from).num_days() + 1;
            rows.push(json!({"month":month.format("%Y-%m").to_string(),
                "start":from.to_string(), "end":to.to_string(), "working_days":working_days,
                "days_off":calendar_days-working_days, "calendar_days":calendar_days}));
        }
        result["monthly"] = json!({"page":page,"pages":pages,"total_months":months,"rows":rows});
    }
    Ok(result)
}

pub fn cli(args: &[String]) -> Result<()> {
    if args == ["--help"] {
        println!(
            "{}",
            r#"agenticos --workdays [JSON|-]
統計含起訖日的工作天數  {"start":"2026-12-01","end":"2026-12-31","holidays":["2026-12-25"]}
推算工作日，不計起始日  {"start":"2026-12-01","offset":-5,"weekend":[6,7],"workdays":["2026-11-28"]}
做二休二可加 "cycle":{"anchor":"2026-12-01","pattern":"1100"}，基準日為週期首日，1 上班、0 休息，共 2 至 31 天，與 weekend 互斥。
按月明細可加 "month_page":1，每頁最多 12 個月，依日期遞增。
週一至週日為 1 至 7，預設週六、日休息。offset 為正負 10000 以內的整數，0 保留原日期。省略輸入時讀取標準輸入。"#
        );
        return Ok(());
    }
    ensure!(args.len() <= 1, "請提供一份工作日 JSON");
    let mut input = String::new();
    match args.first().map(String::as_str) {
        None | Some("-") => {
            io::stdin().take(16385).read_to_string(&mut input)?;
        }
        Some(s) => input.push_str(s),
    }
    println!("{}", calculate(&input)?);
    Ok(())
}
