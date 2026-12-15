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
struct Request {
    start: String,
    end: Option<String>,
    offset: Option<i32>,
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
    let weekend: BTreeSet<_> = req
        .weekend
        .unwrap_or_else(|| vec![6, 7])
        .into_iter()
        .collect();
    ensure!(
        weekend.len() < 7 && weekend.iter().all(|n| (1..=7).contains(n)),
        "例休日須為 1 至 7，至少保留一個工作日"
    );
    let dates = |items: Vec<String>| {
        items
            .iter()
            .map(|s| date(s))
            .collect::<Result<BTreeSet<_>>>()
    };
    let off = dates(req.holidays)?;
    let on = dates(req.workdays)?;
    ensure!(off.is_disjoint(&on), "同一天不可同時放假與補班");
    let regular = |d: NaiveDate| !weekend.contains(&(d.weekday().number_from_monday() as u8));
    let working = |d: NaiveDate| on.contains(&d) || (regular(d) && !off.contains(&d));
    let (end, days, total) = match (req.end, req.offset) {
        (Some(s), None) => {
            let end = date(&s)?;
            ensure!(end >= start, "結束日早於起始日");
            let days = (end - start).num_days() + 1;
            // 整週直接計數，只需查剩餘天數與有變動的日期。
            let mut count = days / 7 * (7 - weekend.len() as i64);
            for d in start.iter_days().take((days % 7) as usize) {
                count += i64::from(regular(d));
            }
            count -= off.range(start..=end).filter(|&&d| regular(d)).count() as i64;
            count += on.range(start..=end).filter(|&&d| !regular(d)).count() as i64;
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
    Ok(
        json!({"start":req.start,"end":end.to_string(),"offset":req.offset,"calendar_days":days,"working_days":total,"days_off":days-total,"end_is_workday":working(end)}),
    )
}

pub fn cli(args: &[String]) -> Result<()> {
    if args == ["--help"] {
        println!(
            "{}",
            r#"agenticos --workdays [JSON|-]
統計含起訖日的工作天數  {"start":"2026-12-01","end":"2026-12-31","holidays":["2026-12-25"]}
推算工作日，不計起始日  {"start":"2026-12-01","offset":-5,"weekend":[6,7],"workdays":["2026-11-28"]}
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
