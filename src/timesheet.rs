//! 以班次所在地的鐘面時間計算，不依執行裝置的時區換算。
use anyhow::{Context, Result, ensure};
use chrono::{Datelike, Days, NaiveDate};
use serde::Deserialize;
use serde_json::{Value, json};
use std::collections::BTreeMap;
use std::io::{self, Read};

pub(crate) const ID: &str = "office.timesheet";

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Shift {
    date: String,
    start: String,
    end: String,
    #[serde(default)]
    break_minutes: u32,
}

#[derive(Deserialize, serde::Serialize, Clone, Copy)]
#[serde(rename_all = "lowercase")]
enum Period {
    Day,
    Week,
    Month,
    Cycle,
    Gaps,
    Streaks,
}

#[derive(Clone, Copy)]
struct Grouping {
    period: Period,
    split_at_midnight: bool,
    week_start: Option<u32>,
    cycle: Option<(NaiveDate, u32)>,
}

impl Grouping {
    fn new(report: &Report) -> Result<Self> {
        ensure!(!report.split_at_midnight || !matches!(report.group_by, Period::Gaps),
            "班間休息依原始班次計算，無法按午夜拆分");
        ensure!(
            !matches!(report.group_by, Period::Streaks) || report.target_minutes.is_none(),
            "連續出勤不適用每期目標分鐘"
        );
        if let Some(day) = report.week_start {
            ensure!(
                matches!(report.group_by, Period::Week) && (1..=7).contains(&day),
                "week_start 只適用於週報，週一至週日為 1 至 7"
            );
        }
        let cycle = match (
            report.group_by,
            report.cycle_start.as_deref(),
            report.cycle_days,
        ) {
            (Period::Cycle, Some(raw), Some(days @ 1..=31)) => {
                let date = raw.parse::<NaiveDate>().context("週期起日無效")?;
                ensure!(
                    date.year() > 0 && raw.len() == 10 && date.to_string() == raw,
                    "週期起日請用 YYYY-MM-DD"
                );
                Some((date, days))
            }
            (Period::Cycle, _, _) => {
                anyhow::bail!("自訂週期須提供 cycle_start 和 1 至 31 的 cycle_days")
            }
            (_, None, None) => None,
            _ => anyhow::bail!("只有自訂週期可指定 cycle_start、cycle_days"),
        };
        Ok(Self {
            period: report.group_by,
            split_at_midnight: report.split_at_midnight,
            week_start: report.week_start,
            cycle,
        })
    }

    fn days(self) -> u32 {
        match self.period {
            Period::Day | Period::Streaks => 1,
            Period::Week | Period::Gaps => 7,
            Period::Month => 31,
            Period::Cycle => self.cycle.unwrap().1,
        }
    }

    fn start(self, date: NaiveDate) -> Result<NaiveDate> {
        let days = match self.period {
            Period::Day | Period::Streaks => 0,
            Period::Gaps => anyhow::bail!("班間休息不按日期分組"),
            Period::Week => {
                (date.weekday().number_from_monday() + 7 - self.week_start.unwrap_or(1)) % 7
            }
            Period::Month => date.day0(),
            Period::Cycle => {
                let (anchor, length) = self.cycle.unwrap();
                // 基準日前的班次也向前取整，不能使用帶符號餘數。
                (date - anchor).num_days().rem_euclid(i64::from(length)) as u32
            }
        };
        date.checked_sub_days(Days::new(days.into()))
            .filter(|d| d.year() > 0)
            .context("期間起日早於 0001-01-01")
    }
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Report {
    group_by: Period,
    #[serde(default)]
    split_at_midnight: bool,
    week_start: Option<u32>,
    cycle_start: Option<String>,
    cycle_days: Option<u32>,
    target_minutes: Option<u32>,
    shifts: ShiftInput,
}

#[derive(Deserialize)]
#[serde(untagged)]
enum ShiftInput {
    Rows(Vec<Shift>),
    Table(String),
}

// 接受一般試算表與本工具的六欄明細。合計和工時由原始欄位重算。
fn table(text: &str) -> Result<Vec<Shift>> {
    let mut shifts = Vec::new();
    let mut lines = text
        .trim_start_matches('\u{feff}')
        .lines()
        .enumerate()
        .filter(|(_, s)| !s.trim().is_empty())
        .peekable();
    let mut first = true;
    while let Some((index, line)) = lines.next() {
        let row = index + 1;
        let cells: Vec<_> = line.split('\t').map(str::trim).collect();
        if first && matches!(cells[0], "日期" | "Date" | "date" | "日付" | "날짜") {
            first = false;
            continue;
        }
        first = false;
        let (date, start, end, pause) = match cells.as_slice() {
            [date, start, end] => (*date, *start, *end, ""),
            [date, start, end, pause] => (*date, *start, *end, *pause),
            [
                "實際工時" | "Worked" | "実働時間" | "근무 시간",
                "",
                "",
                "",
                _,
                _,
            ] if lines.peek().is_none() => break,
            [date, start, finish, end, pause, _] => {
                let day = date
                    .parse::<NaiveDate>()
                    .with_context(|| format!("第 {row} 列日期無效"))?;
                let expected = if end < start {
                    day.succ_opt().context("日期超出範圍")?
                } else {
                    day
                };
                ensure!(expected.to_string() == *finish, "第 {row} 列結束日期不符");
                (*date, *start, *end, *pause)
            }
            _ => anyhow::bail!("第 {row} 列欄位數不符"),
        };
        ensure!(
            pause.bytes().all(|b| b.is_ascii_digit()),
            "第 {row} 列休息分鐘無效"
        );
        let break_minutes = if pause.is_empty() {
            0
        } else {
            pause
                .parse()
                .with_context(|| format!("第 {row} 列休息分鐘無效"))?
        };
        shifts.push(Shift {
            date: date.into(),
            start: start.into(),
            end: end.into(),
            break_minutes,
        });
        ensure!(shifts.len() <= 62, "最多 62 筆班次");
    }
    Ok(shifts)
}

#[derive(Default)]
struct Totals {
    count: u32,
    gross: u32,
    rest: u32,
}

fn clock(text: &str) -> Result<u32> {
    let bytes = text.as_bytes();
    ensure!(
        bytes.len() == 5
            && bytes[2] == b':'
            && bytes[..2].iter().chain(&bytes[3..]).all(u8::is_ascii_digit),
        "時間請用 HH:MM"
    );
    let h = text[..2].parse::<u32>()?;
    let m = text[3..].parse::<u32>()?;
    ensure!(h < 24 && m < 60, "時間超出範圍");
    Ok(h * 60 + m)
}

fn duration(minutes: u32) -> String {
    format!("{}:{:02}", minutes / 60, minutes % 60)
}

pub(crate) fn calculate(request: &str) -> Result<Value> {
    ensure!(request.len() <= 16384, "工時資料過長");
    let (shifts, group_by, target) = if request.trim_start().starts_with('{') {
        let report: Report = serde_json::from_str(request)?;
        let grouping = Grouping::new(&report)?;
        let shifts = match report.shifts {
            ShiftInput::Rows(rows) => rows,
            ShiftInput::Table(text) => table(&text)?,
        };
        if let Some(minutes) = report.target_minutes {
            let days = grouping.days();
            ensure!(
                (1..=days * 1440).contains(&minutes),
                "目標分鐘須為 1 至 {} 的整數",
                days * 1440
            );
        }
        (shifts, Some(grouping), report.target_minutes)
    } else if !request.trim_start().starts_with('[') {
        (table(request)?, None, None)
    } else {
        (serde_json::from_str::<Vec<Shift>>(request)?, None, None)
    };
    let mut groups = BTreeMap::<NaiveDate, Totals>::new();
    ensure!((1..=62).contains(&shifts.len()), "請輸入 1 至 62 筆班次");
    let mut rows = Vec::new();
    let (mut gross, mut breaks) = (0, 0);
    for (i, shift) in shifts.into_iter().enumerate() {
        let row = i + 1;
        let date = shift
            .date
            .parse::<NaiveDate>()
            .with_context(|| format!("第 {row} 列日期無效"))?;
        ensure!(
            shift.date.len() == 10
                && date.to_string() == shift.date
                && !shift.date.starts_with("0000"),
            "第 {row} 列日期請用 YYYY-MM-DD"
        );
        let start = clock(&shift.start).with_context(|| format!("第 {row} 列開始時間無效"))?;
        let end = clock(&shift.end).with_context(|| format!("第 {row} 列結束時間無效"))?;
        let elapsed = (1440 + end - start) % 1440;
        ensure!(
            shift.break_minutes < elapsed,
            "第 {row} 列起訖時間相同或休息時間過長"
        );
        let end_date = if end < start {
            date.succ_opt().context("日期超出範圍")?
        } else {
            date
        };
        ensure!(
            end_date.to_string().len() == 10,
            "第 {row} 列結束日期超出範圍"
        );
        let work = elapsed - shift.break_minutes;
        if let Some(period) = group_by.filter(|p| !matches!(p.period, Period::Gaps)) {
            let first = period.start(date)?;
            let last = if period.split_at_midnight && end < start && end > 0 {
                period.start(end_date)?
            } else {
                first
            };
            let mut add = |key, gross, rest| {
                let total = groups.entry(key).or_default();
                // 跨午夜的兩段必屬同一段連續出勤，班數只計在起始日。
                total.count += u32::from(key == first || !matches!(period.period, Period::Streaks));
                total.gross += gross;
                total.rest += rest;
            };
            if first == last {
                add(first, elapsed, shift.break_minutes);
            } else {
                // 只對前段四捨五入，後段取餘額，避免兩邊合計多扣一分鐘。
                let before = 1440 - start;
                let rest = (before * shift.break_minutes + elapsed / 2) / elapsed;
                add(first, before, rest);
                add(last, end, shift.break_minutes - rest);
            }
        }
        gross += elapsed;
        breaks += shift.break_minutes;
        rows.push(((date,start),(end_date,end),row,json!({
            "date":shift.date,"start":shift.start,"end_date":end_date.to_string(),"end":shift.end,
            "break_minutes":shift.break_minutes,"work_minutes":work,"duration":duration(work)
        })));
    }
    rows.sort_by_key(|r| r.0);
    let intervals = group_by.is_some_and(|p| matches!(p.period, Period::Gaps));
    let mut gaps = Vec::new();
    let mut shortest = None;
    let mut below = 0;
    for pair in rows.windows(2) {
        ensure!(
            pair[0].1 <= pair[1].0,
            "第 {} 與 {} 列班次重疊",
            pair[0].2,
            pair[1].2
        );
        if intervals {
            let (_, (finish, end), previous, _) = &pair[0];
            let ((date, start), _, next, _) = &pair[1];
            // 使用實際結束日，保留超過 24 小時的間隔。跨越完整日期範圍時須用 i64。
            let minutes = (*date - *finish).num_days() * 1440 + i64::from(*start) - i64::from(*end);
            shortest = Some(shortest.map_or(minutes, |n: i64| n.min(minutes)));
            let mut gap = json!({"previous_row":previous, "next_row":next,
                "end_date":finish.to_string(), "end":pair[0].3["end"],
                "start_date":date.to_string(), "start":pair[1].3["start"], "gap_minutes":minutes});
            if let Some(minimum) = target {
                let shortfall = (i64::from(minimum) - minutes).max(0);
                gap["shortfall_minutes"] = json!(shortfall);
                below += usize::from(shortfall > 0);
            }
            gaps.push(gap);
        }
    }
    let net = gross - breaks;
    let mut result = json!({"shifts":rows.into_iter().map(|r|r.3).collect::<Vec<_>>(),
        "gross_minutes":gross,"break_minutes":breaks,"work_minutes":net,"duration":duration(net)});
    if let Some(period) = group_by {
        result["group_by"] = json!(period.period);
        if intervals {
            result["gaps"] = Value::Array(gaps);
            result["shortest_gap_minutes"] = json!(shortest);
            if let Some(minimum) = target {
                result["target_minutes"] = json!(minimum);
                result["below_target_count"] = json!(below);
            }
            return Ok(result);
        }
        if period.split_at_midnight {
            result["split_at_midnight"] = json!(true);
        }
        if matches!(period.period, Period::Streaks) {
            add_streaks(&mut result, groups);
            return Ok(result);
        }
        if let Some(day) = period.week_start {
            result["week_start"] = json!(day);
        }
        if let Some((anchor, days)) = period.cycle {
            result["cycle_start"] = json!(anchor.to_string());
            result["cycle_days"] = json!(days);
        }
        if let Some(minutes) = target {
            result["target_minutes"] = json!(minutes);
            add_target(&mut result, net, minutes * groups.len() as u32);
        }
        result["groups"]=Value::Array(groups.into_iter().map(|(date,total)| {
            let work=total.gross-total.rest;
            let mut group = json!({"period_start":date.to_string(),"shift_count":total.count,"gross_minutes":total.gross,
                   "break_minutes":total.rest,"work_minutes":work,"duration":duration(work)});
            if let Some(minutes) = target {
                add_target(&mut group, work, minutes);
            }
            group
        }).collect());
    }
    Ok(result)
}

// 合計只包含有班次的期間，正負差額能跨期間抵銷。
// 只走訪有排班的日期，無須展開可能相隔多年的空白日。
fn add_streaks(result: &mut Value, days: BTreeMap<NaiveDate, Totals>) {
    let mut runs = Vec::new();
    let mut longest = 0;
    result["attendance_days"] = json!(days.len());
    let mut iter = days.into_iter().peekable();
    let mut previous: Option<NaiveDate> = None;
    while let Some((start, mut totals)) = iter.next() {
        let mut end = start;
        while let Some((date, next)) = iter.next_if(|(date, _)| end.succ_opt() == Some(*date)) {
            end = date;
            totals.count += next.count;
            totals.gross += next.gross;
            totals.rest += next.rest;
        }
        let count = (end - start).num_days() + 1;
        longest = longest.max(count);
        let work = totals.gross - totals.rest;
        runs.push(json!({
            "start_date":start.to_string(), "end_date":end.to_string(), "days":count,
            "days_off_before":previous.map(|last| (start - last).num_days() - 1),
            "shift_count":totals.count, "break_minutes":totals.rest,
            "work_minutes":work, "duration":duration(work)
        }));
        previous = Some(end);
    }
    result["longest_streak_days"] = json!(longest);
    result["streaks"] = Value::Array(runs);
}

fn add_target(row: &mut Value, work: u32, target: u32) {
    row["planned_minutes"] = json!(target);
    row["balance_minutes"] = json!(i64::from(work) - i64::from(target));
}

pub fn cli(args: &[String]) -> Result<()> {
    if matches!(args,[arg] if arg=="--help" || arg=="-h") {
        println!(
            r#"agenticos --timesheet [JSON|TSV|-]  省略時讀取標準輸入
範例 [{{"date":"2026-12-15","start":"22:00","end":"06:00","break_minutes":30}}]
TSV 欄位依序為日期、開始、結束與選填的休息分鐘。可貼入本工具複製的班次明細。
報表可傳入 {{"group_by":"week","shifts":[{{"date":"2026-12-15","start":"09:00","end":"12:00"}}]}}
group_by 支援 day、week、month、cycle。預設按班次開始日歸類。split_at_midnight 設為 true 可跨期拆分，休息分鐘按時長比例估算。週報的 week_start 為 1 至 7（週一至週日），預設 1。
自訂週期使用 "group_by":"cycle"，另填 cycle_start（YYYY-MM-DD）及 cycle_days（1 至 31），起日前後均可計算。
可加 target_minutes 指定每期目標分鐘。planned_minutes 是目標合計，balance_minutes 為淨工時減目標。
連續出勤使用 "group_by":"streaks"，可依班次開始日或按午夜拆分，回傳各段出勤和最長連續天數。
班間休息使用 "group_by":"gaps"，可加 target_minutes（1 至 10080）設定最低間隔，gaps 依時間排序。
結束早於開始視為隔日。按鐘面時間計算，不換算時區或日光節約時間。"#
        );
        return Ok(());
    }
    ensure!(args.len() <= 1, "請提供一份班次表或報表");
    let mut input = String::new();
    match args.first().map(String::as_str) {
        None | Some("-") => {
            io::stdin().take(16385).read_to_string(&mut input)?;
        }
        Some(text) => input.push_str(text),
    }
    println!("{}", calculate(&input)?);
    Ok(())
}
