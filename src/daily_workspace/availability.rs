//! 在本機民用日期與分鐘座標內合併忙碌區間，不傳回個別行程內容。
use super::{Event, valid_calendar_date, valid_clock};
use anyhow::{Result, ensure};
use chrono::{Datelike, Days, NaiveDate};
use serde::{Deserialize, Serialize};
use serde_json::Value;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Search {
    from: String,
    to: Option<String>,
    start: Option<String>,
    end: Option<String>,
    minutes: Option<u16>,
    point_minutes: Option<u16>,
    #[serde(default)]
    buffer_minutes: u16,
    align_minutes: Option<u16>,
    #[serde(default)]
    weekdays_only: bool,
    #[serde(default)]
    ignore_all_day: bool,
}

#[derive(Serialize)]
pub(super) struct Slot {
    date: String,
    time: String,
    end: String,
    minutes: u16,
    suggested_end: String,
}

fn minute(s: &str) -> Result<u16> {
    ensure!(valid_clock(s), "時間必須是 HH:MM");
    Ok(s[..2].parse::<u16>()? * 60 + s[3..].parse::<u16>()?)
}

fn clock(value: u16) -> String {
    format!("{:02}:{:02}", value / 60, value % 60)
}

fn date(value: &str) -> Result<NaiveDate> {
    ensure!(valid_calendar_date(value), "日曆日期無效");
    Ok(NaiveDate::parse_from_str(value, "%Y-%m-%d")?)
}

pub(super) fn search(events: &[Event], request: Value) -> Result<Vec<Slot>> {
    let q: Search = serde_json::from_value(request)?;
    let first = date(&q.from)?;
    let last = date(q.to.as_deref().unwrap_or(&q.from))?;
    let days = (last - first).num_days() + 1;
    ensure!((1..=31).contains(&days), "查詢範圍限 1 至 31 天");
    let start = minute(q.start.as_deref().unwrap_or("09:00"))?;
    let end = minute(q.end.as_deref().unwrap_or("18:00"))?;
    let duration = q.minutes.unwrap_or(30);
    let point = q.point_minutes.unwrap_or(30);
    ensure!(
        start < end && duration > 0 && duration <= end - start,
        "時段或所需分鐘數無效"
    );
    ensure!(
        (1..=1440).contains(&point),
        "未指定結束的行程須占用 1 至 1440 分鐘"
    );
    let step = q.align_minutes.unwrap_or(1);
    ensure!(matches!(step, 1 | 5 | 10 | 15 | 20 | 30 | 60), "開始時間對齊間隔無效");
    ensure!(q.buffer_minutes <= 1440, "緩衝須在 0 至 1440 分鐘內");
    let buffer = i64::from(q.buffer_minutes);
    let mut busy = vec![Vec::new(); days as usize];
    for event in events {
        let day = (date(&event.date)? - first).num_days();
        if event.time.is_empty() {
            if !q.ignore_all_day && (0..days).contains(&day) {
                busy[day as usize].push((start, end));
            }
            continue;
        }
        // 先擴展行程，再按民用日期切分。查詢範圍外的行程也可能占用首尾兩天。
        let a = i64::from(minute(&event.time)?);
        let b = if event.end.is_empty() {
            a + i64::from(point)
        } else {
            i64::from(minute(&event.end)?)
        };
        ensure!(a < b, "行程結束時間無效");
        let begin = day * 1440 + a - buffer;
        let finish = day * 1440 + b + buffer;
        for index in begin.div_euclid(1440).max(0)..=(finish - 1).div_euclid(1440).min(days - 1) {
            let left = (begin - index * 1440).max(i64::from(start));
            let right = (finish - index * 1440).min(i64::from(end));
            if left < right {
                busy[index as usize].push((left as u16, right as u16));
            }
        }
    }
    let mut slots = Vec::new();
    for (day, intervals) in busy.iter_mut().enumerate() {
        let date = first + Days::new(day as u64);
        if q.weekdays_only && date.weekday().number_from_monday() > 5 {
            continue;
        }
        intervals.sort_unstable();
        let date = date.to_string();
        let mut cursor = start;
        for (a, b) in intervals.iter().copied().chain([(end, end)]) {
            let aligned = cursor.div_ceil(step) * step;
            if a >= aligned + duration {
                slots.push(Slot {
                    date: date.clone(),
                    time: clock(aligned),
                    end: clock(a),
                    minutes: a - aligned,
                    suggested_end: clock(aligned + duration),
                });
            }
            cursor = cursor.max(b);
        }
    }
    Ok(slots)
}
