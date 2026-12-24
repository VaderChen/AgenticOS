//! 以公曆日期計算工作日，週一是 1，週日是 7。不套用裝置時區或地區假日。
use anyhow::{Context, Result, bail, ensure};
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
    quarter_page: Option<u32>,
    year_page: Option<u32>,
    week_page: Option<u32>,
    nth_workday: Option<i32>,
    leave_budget: Option<u8>,
    leave_include: Option<Vec<String>>,
    leave_exclude: Option<Vec<String>>,
    #[serde(default)]
    by_weekday: bool,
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
    // 週以外的明細共用月索引，直接定位到指定頁，不掃過先前年度。
    let mut reports = [
        (req.week_page, 0, 7, "week", "weekly", "total_weeks"),
        (req.month_page, 1, 31, "month", "monthly", "total_months"),
        (req.quarter_page, 3, 92, "quarter", "quarterly", "total_quarters"),
        (req.year_page, 12, 366, "year", "yearly", "total_years"),
    ].into_iter().filter(|entry| entry.0.is_some());
    let report = reports.next();
    ensure!(reports.next().is_none(), "每週、每月、每季、每年明細只能擇一");
    if let Some(n) = req.nth_workday {
        let limit = report.context("指定第幾個工作日須搭配明細")?.2;
        ensure!((1..=limit).contains(&n.unsigned_abs()), "工作日序號的絕對值須為 1 至 {limit}");
    }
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
    // 推算模式一律排除起始日，向前推算時仍按日期由早到晚排列。
    let (lo, hi) = match req.offset {
        Some(n) if n < 0 => (end, start.pred_opt().unwrap()),
        Some(_) if days > 0 => (start.succ_opt().unwrap(), end),
        _ => (start, end),
    };
    if req.by_weekday {
        // 星期與輪班在七個班表週期後必然重合，最多檢查 217 天。
        let span = 7 * period;
        let mut calendar = [0_i64; 7];
        let mut scheduled = [0_i64; 7];
        let weekday = |d: NaiveDate| d.weekday().num_days_from_monday() as usize;
        for i in 0..days.min(span) {
            let d = lo + chrono::Days::new(i as u64);
            let repeats = 1 + (days - 1 - i) / span;
            calendar[weekday(d)] += repeats;
            if regular(d) {
                scheduled[weekday(d)] += repeats;
            }
        }
        let mut actual = scheduled;
        if days > 0 {
            for &d in off.range(lo..=hi).chain(on.range(lo..=hi)) {
                actual[weekday(d)] += i64::from(working(d)) - i64::from(regular(d));
            }
        }
        result["by_weekday"] = Value::Array((0..7).map(|i| json!({
            "weekday": i + 1, "scheduled_days": scheduled[i], "working_days": actual[i],
            "days_off": calendar[i] - actual[i], "calendar_days": calendar[i]
        })).collect());
    }
    ensure!(req.leave_include.is_none() || req.leave_budget.is_some(), "指定連休日期時須提供 leave_budget");
    ensure!(req.leave_exclude.is_none() || req.leave_budget.is_some(), "排除連休日期時須提供 leave_budget");
    if let Some(budget) = req.leave_budget {
        let excluded = dates(req.leave_exclude.unwrap_or_default())?;
        ensure!(budget <= 31, "可請假天數須為 0 至 31");
        let required = match req.leave_include.as_deref() {
            None => None,
            Some([one]) => {
                let d = date(one)?;
                Some((d, d))
            }
            Some([a, b]) => Some((date(a)?, date(b)?)),
            _ => bail!("leave_include 請提供一天或起訖兩天"),
        };
        if let Some((a, b)) = required {
            ensure!(days > 0 && lo <= a && a <= b && b <= hi, "指定連休日期須依先後順序且落在統計區間內");
        }
        // 以工作日佇列維護可連休的最早起點。每個完整週期至少一天上班，
        // 沒有例外的長區段只需檢查兩端，中間的候選日期可整週期往前平移。
        let mut leave = std::collections::VecDeque::new();
        let mut left = lo;
        let mut best = (0_i64, 0_usize, lo);
        let edge = period * (i64::from(budget) + 2);
        let mut cursor = lo;
        let stop = lo + chrono::Days::new(days as u64);
        // 固定日期不可平移。將它視為分界，避免長區間略過必須涵蓋的日期。
        let mut boundaries: BTreeSet<_> = off.union(&on).copied()
            .filter(|&d| d >= lo && d < stop).collect();
        if let Some((a, b)) = required {
            boundaries.extend([a, b]);
        }
        boundaries.extend(excluded.range(lo..stop).copied());
        for boundary in boundaries.into_iter().chain(std::iter::once(stop)) {
            let mut d = cursor;
            let skip = (boundary - cursor).num_days() > 2 * edge;
            while d <= boundary && d < stop {
                if skip && (d - cursor).num_days() == edge {
                    d = boundary - chrono::Days::new(edge as u64);
                    leave.clear();
                    left = d;
                }
                // 排除日切斷連休，即使當天原本休息也不可跨過。
                if d == boundary && excluded.contains(&d) {
                    leave.clear();
                    left = d.succ_opt().unwrap();
                    break;
                }
                if working(d) {
                    leave.push_back(d);
                    if leave.len() > usize::from(budget) {
                        left = leave.pop_front().unwrap().succ_opt().unwrap();
                    }
                }
                let length = (d - left).num_days() + 1;
                if required.is_none_or(|(a, b)| left <= a && d >= b)
                    && (length > best.0 || (length == best.0 && leave.len() < best.1))
                {
                    best = (length, leave.len(), left);
                }
                d = d.succ_opt().unwrap();
            }
            cursor = d.max(left);
        }
        result["leave_plan"] = if best.0 == 0 {
            Value::Null
        } else {
            let finish = best.2 + chrono::Days::new((best.0 - 1) as u64);
            let dates: Vec<_> = best.2.iter_days().take(best.0 as usize)
                .filter(|&d| working(d)).map(|d| d.to_string()).collect();
            json!({"start":best.2.to_string(),"end":finish.to_string(),"days":best.0,
                "leave_days":best.1,"leave_dates":dates})
        };
    }
    // 同長保留最早一段。例外日之間只掃兩個完整週期，之後班別與尾段長度會重複。
    let mut best = [(0_i64, lo); 2];
    let mut run = 0;
    let mut last = false;
    let mut record = |d: NaiveDate, work: bool, length: i64| {
        run = if work == last { run + length } else { length };
        last = work;
        let slot = &mut best[usize::from(work)];
        if run > slot.0 {
            *slot = (run, d);
        }
    };
    if days > 0 {
        let mut cursor = lo;
        let stop = hi + chrono::Days::new(1);
        for boundary in off.union(&on).copied().filter(|d| *d >= lo && *d <= hi)
            .chain(std::iter::once(stop))
        {
            let length = (boundary - cursor).num_days();
            if length > 0 && period == shifts {
                record(boundary.pred_opt().unwrap(), true, length);
            } else {
                let scan = length.min(2 * period);
                for d in cursor.iter_days().take(scan as usize) {
                    record(d, regular(d), 1);
                }
                let tail = (length - scan) % period;
                for d in (boundary - chrono::Days::new(tail as u64)).iter_days().take(tail as usize) {
                    record(d, regular(d), 1);
                }
            }
            if boundary != stop {
                record(boundary, on.contains(&boundary), 1);
                cursor = boundary.succ_opt().unwrap();
            }
        }
    }
    for (field, (length, finish)) in ["longest_rest", "longest_work"].into_iter().zip(best) {
        result[field] = if length == 0 {
            Value::Null
        } else {
            let begin = finish - chrono::Days::new((length - 1) as u64);
            json!({"start":begin.to_string(),"end":finish.to_string(),"days":length})
        };
    }
    if let Some((Some(page), stride, _, column, section, total_key)) = report {
        let weekly = stride == 0;
        // 公曆 0001-01-01 是週一，按週索引可直接定位任意頁。
        let index = |d: NaiveDate| {
            if weekly {
                (d.num_days_from_ce() as u32 - 1) / 7
            } else {
                (d.year() as u32 * 12 + d.month0()) / stride
            }
        };
        let periods = if days == 0 { 0 } else { index(hi) - index(lo) + 1 };
        let pages = periods.div_ceil(12).max(1);
        ensure!((1..=pages).contains(&page), "明細頁碼須為 1 至 {pages}");
        let first = (page - 1) * 12;
        let mut rows = Vec::new();
        for i in first..periods.min(first + 12) {
            let key = index(lo) + i;
            let (begin, next, label) = if weekly {
                let monday = NaiveDate::from_num_days_from_ce_opt((key * 7 + 1) as i32).unwrap();
                (monday, monday + chrono::Days::new(7), monday.format("%G-W%V").to_string())
            } else {
                let month_index = key * stride;
                let begin = NaiveDate::from_ymd_opt((month_index / 12) as i32, month_index % 12 + 1, 1).unwrap();
                let label = match stride {
                    12 => begin.format("%Y").to_string(),
                    3 => format!("{:04}-Q{}",begin.year(),begin.month0()/3+1),
                    _ => begin.format("%Y-%m").to_string(),
                };
                (begin, begin + chrono::Months::new(stride), label)
            };
            let from = begin.max(lo);
            let to = next.pred_opt().unwrap().min(hi);
            let working_days = count_range(from, to);
            let calendar_days = (to - from).num_days() + 1;
            let mut row = json!({"start":from.to_string(), "end":to.to_string(),
                "working_days":working_days, "days_off":calendar_days-working_days,
                "calendar_days":calendar_days});
            row[column] = json!(label);
            if let Some(n) = req.nth_workday {
                // 每頁只檢查當頁涵蓋的日期，不將缺少的工作日延伸至下一期。
                let target = if n > 0 { i64::from(n) } else { working_days + i64::from(n) + 1 };
                let selected = if (1..=working_days).contains(&target) {
                    from.iter_days().take(calendar_days as usize).filter(|&d| working(d))
                        .nth((target - 1) as usize).map(|d| d.to_string())
                } else {
                    None
                };
                row["workday_date"] = json!(selected);
            }
            rows.push(row);
        }
        let mut detail = json!({"page":page,"pages":pages,"rows":rows});
        detail[total_key] = json!(periods);
        result[section] = detail;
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
連休規劃可加 "leave_budget":2，選填 "leave_include":["2026-12-12","2026-12-13"] 指定必須連休的區間，單日只填一個日期。可用 "leave_exclude":["2026-12-11"] 排除不能連休的日期，不影響原班表。
做二休二可加 "cycle":{"anchor":"2026-12-01","pattern":"1100"}，基準日為週期首日，1 上班、0 休息，共 2 至 31 天，與 weekend 互斥。
按月明細可加 "month_page":1，或改用 "week_page":1 按週一至週日統計，也可用 "quarter_page":1 或 "year_page":1，四者擇一，每頁最多 12 筆，依日期遞增。
明細可加 "nth_workday":-1 找各期最後一個工作日，正數從頭數，負數從尾數，僅計查詢範圍。每週限 1 至 7，每月限 1 至 31，每季限 1 至 92，每年限 1 至 366，日期不足時 workday_date 為 null。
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
