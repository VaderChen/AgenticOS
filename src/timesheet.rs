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
}

impl Period {
    fn start(self, date: NaiveDate) -> Result<NaiveDate> {
        let days = match self {
            Self::Day => 0,
            Self::Week => date.weekday().num_days_from_monday(),
            Self::Month => date.day0(),
        };
        date.checked_sub_days(Days::new(days.into()))
            .context("期間超出範圍")
    }
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Report {
    group_by: Period,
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
    let (shifts, group_by) = if request.trim_start().starts_with('{') {
        let report: Report = serde_json::from_str(request)?;
        let shifts = match report.shifts {
            ShiftInput::Rows(rows) => rows,
            ShiftInput::Table(text) => table(&text)?,
        };
        (shifts, Some(report.group_by))
    } else if !request.trim_start().starts_with('[') {
        (table(request)?, None)
    } else {
        (serde_json::from_str::<Vec<Shift>>(request)?, None)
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
        // 休息時間沒有起訖，所以夜班整筆歸入開始日。
        if let Some(period) = group_by {
            let total = groups.entry(period.start(date)?).or_default();
            total.count += 1;
            total.gross += elapsed;
            total.rest += shift.break_minutes;
        }
        gross += elapsed;
        breaks += shift.break_minutes;
        rows.push(((date,start),(end_date,end),row,json!({
            "date":shift.date,"start":shift.start,"end_date":end_date.to_string(),"end":shift.end,
            "break_minutes":shift.break_minutes,"work_minutes":work,"duration":duration(work)
        })));
    }
    rows.sort_by_key(|r| r.0);
    for pair in rows.windows(2) {
        ensure!(
            pair[0].1 <= pair[1].0,
            "第 {} 與 {} 列班次重疊",
            pair[0].2,
            pair[1].2
        );
    }
    let net = gross - breaks;
    let mut result = json!({"shifts":rows.into_iter().map(|r|r.3).collect::<Vec<_>>(),
        "gross_minutes":gross,"break_minutes":breaks,"work_minutes":net,"duration":duration(net)});
    if let Some(period) = group_by {
        result["group_by"] = json!(period);
        result["groups"]=Value::Array(groups.into_iter().map(|(date,total)| {
            let work=total.gross-total.rest;
            json!({"period_start":date.to_string(),"shift_count":total.count,"gross_minutes":total.gross,
                   "break_minutes":total.rest,"work_minutes":work,"duration":duration(work)})
        }).collect());
    }
    Ok(result)
}

pub fn cli(args: &[String]) -> Result<()> {
    if matches!(args,[arg] if arg=="--help" || arg=="-h") {
        println!(
            r#"agenticos --timesheet [JSON|TSV|-]  省略時讀取標準輸入
範例 [{{"date":"2026-12-15","start":"22:00","end":"06:00","break_minutes":30}}]
TSV 欄位依序為日期、開始、結束與選填的休息分鐘。可貼入本工具複製的班次明細。
報表可傳入 {{"group_by":"week","shifts":[{{"date":"2026-12-15","start":"09:00","end":"12:00"}}]}}
group_by 支援 day、week、month。按班次開始日歸類，週一為每週首日。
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
