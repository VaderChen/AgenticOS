//! 在本機民用日期與分鐘座標內合併忙碌區間，不傳回個別行程內容。
mod zones;
use super::{Event, valid_calendar_date, valid_clock};
use anyhow::{Result, ensure};
use chrono::{Datelike, Days, NaiveDate};
use serde::{Deserialize, Serialize};
use serde_json::Value;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Break {
    weekdays: Option<Vec<u8>>,
    start: String,
    end: String,
}

impl Break {
    fn clipped(&self, start: u16, end: u16) -> Result<Option<(u16, u16)>> {
        let a = minute(&self.start)?;
        let b = minute(&self.end)?;
        ensure!(a < b, "排除時段的結束時間須晚於開始時間");
        let (left, right) = (a.max(start), b.min(end));
        Ok((left < right).then_some((left, right)))
    }
}

#[derive(Deserialize)]
#[serde(untagged, deny_unknown_fields)]
enum Exception {
    Day { date: String },
    Period { date: String, start: String, end: String },
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Search {
    #[serde(default)]
    breaks: Vec<Break>,
    #[serde(default)]
    exceptions: Vec<Exception>,
    from: String,
    to: Option<String>,
    start: Option<String>,
    end: Option<String>,
    minutes: Option<u16>,
    point_minutes: Option<u16>,
    #[serde(default)]
    buffer_minutes: u16,
    buffer_before_minutes: Option<u16>,
    buffer_after_minutes: Option<u16>,
    align_minutes: Option<u16>,
    #[serde(default)]
    weekdays_only: bool,
    weekdays: Option<Vec<u8>>,
    #[serde(default)]
    ignore_all_day: bool,
    #[serde(default)]
    common_only: bool,
    #[serde(default)]
    fixed_slots: bool,
    #[serde(default)]
    all_starts: bool,
    meeting: Option<zones::Meeting>,
}

#[derive(Serialize)]
pub(super) struct Slot {
    date: String,
    time: String,
    end: String,
    minutes: u16,
    suggested_end: String,
}

// 每段連續空檔只保存一次。即使查詢整月的一分鐘時段，也只為當頁建立字串。
struct Window {
    date: String,
    first: u16,
    count: u16,
    length: u16,
}

pub(super) struct Slots {
    windows: Vec<Window>,
    stride: u16,
    duration: u16,
}

impl Slots {
    pub(super) fn len(&self) -> usize {
        self.windows.iter().map(|w| usize::from(w.count)).sum()
    }

    pub(super) fn page(&self, mut offset: usize, limit: usize) -> Vec<Slot> {
        let mut page = Vec::with_capacity(limit);
        for window in &self.windows {
            if offset >= usize::from(window.count) {
                offset -= usize::from(window.count);
                continue;
            }
            for index in offset as u16..window.count {
                let start = window.first + index * self.stride;
                page.push(Slot {
                    date: window.date.clone(),
                    time: clock(start),
                    end: clock(start + window.length),
                    minutes: window.length,
                    suggested_end: clock(start + self.duration),
                });
                if page.len() == limit {
                    return page;
                }
            }
            offset = 0;
        }
        page
    }

    fn contains(&self, dates: Option<&[String]>, candidate: &Candidate) -> Result<bool> {
        let start = minute(&candidate.time)?;
        if minute(&candidate.end)? != start + self.duration {
            return Ok(false);
        }
        Ok(self.windows.iter().any(|w| {
            dates.map_or_else(|| w.date == candidate.date, |all| all.contains(&candidate.date))
                && start >= w.first
                && (start - w.first) % self.stride == 0
                && (start - w.first) / self.stride < w.count
        }))
    }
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

fn weekday_mask(weekdays: Option<Vec<u8>>, weekdays_only: bool) -> Result<[bool; 7]> {
    let mut selected = [true; 7];
    if let Some(days) = weekdays {
        ensure!(!weekdays_only, "自訂星期不可同時啟用 weekdays_only");
        ensure!((1..=7).contains(&days.len()), "請指定 1 至 7 個星期值");
        selected.fill(false);
        for day in days {
            ensure!((1..=7).contains(&day), "星期值須為 1（週一）至 7（週日）");
            let enabled = &mut selected[usize::from(day - 1)];
            ensure!(!*enabled, "星期值不可重複");
            *enabled = true;
        }
    } else if weekdays_only {
        selected[5..].fill(false);
    }
    Ok(selected)
}

pub(super) fn search(events: &[Event], request: Value) -> Result<(Slots, Option<Vec<String>>, Option<String>)> {
    let q: Search = serde_json::from_value(request)?;
    let meeting = q.meeting.map(zones::Meeting::resolve).transpose()?;
    let first = date(&q.from)?;
    let last = date(q.to.as_deref().unwrap_or(&q.from))?;
    let days = (last - first).num_days() + 1;
    ensure!((1..=31).contains(&days), "查詢範圍限 1 至 31 天");
    let selected = weekday_mask(q.weekdays, q.weekdays_only)?;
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
    ensure!(!q.all_starts || q.fixed_slots, "列出每個可用起點須先啟用 fixed_slots");
    let step = q.align_minutes.unwrap_or(1);
    ensure!(matches!(step, 1 | 5 | 10 | 15 | 20 | 30 | 60), "開始時間對齊間隔無效");
    let before = q.buffer_before_minutes.unwrap_or(q.buffer_minutes);
    let after = q.buffer_after_minutes.unwrap_or(q.buffer_minutes);
    ensure!(q.buffer_minutes <= 1440 && before <= 1440 && after <= 1440,
        "行程前後緩衝各須在 0 至 1440 分鐘內");
    // 每日保留時段依查詢範圍裁切，與忙碌行程一起合併，不額外套用會議緩衝。
    ensure!(q.breaks.len() <= 8, "排除時段最多 8 段");
    let mut busy = vec![Vec::new(); days as usize];
    let first_weekday = first.weekday().num_days_from_monday() as usize;
    for period in q.breaks {
        let range = period.clipped(start, end)?;
        let weekdays = weekday_mask(period.weekdays, false)?;
        if let Some(range) = range {
            for (i, intervals) in busy.iter_mut().enumerate() {
                if weekdays[(first_weekday + i) % 7] {
                    intervals.push(range);
                }
            }
        }
    }
    // 全天排除的日期不參與共同空檔交集。仍保留該日行程延伸到相鄰日期的占用。
    ensure!(q.exceptions.len() <= 31, "指定日期的排除條件最多 31 筆");
    let mut skipped = [false; 31];
    for exception in q.exceptions {
        let (day, period) = match exception {
            Exception::Day { date } => (date, None),
            Exception::Period { date, start, end } => (date, Some(Break { start, end, weekdays: None })),
        };
        let index = (date(&day)? - first).num_days();
        ensure!((0..days).contains(&index), "排除日期須在查詢範圍內");
        let index = index as usize;
        if let Some(period) = period {
            if let Some(range) = period.clipped(start, end)? {
                busy[index].push(range);
            }
        } else {
            skipped[index] = true;
        }
    }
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
        let begin = day * 1440 + a - i64::from(before);
        let finish = day * 1440 + b + i64::from(after);
        for index in begin.div_euclid(1440).max(0)..=(finish - 1).div_euclid(1440).min(days - 1) {
            let left = (begin - index * 1440).max(i64::from(start));
            let right = (finish - index * 1440).min(i64::from(end));
            if left < right {
                busy[index as usize].push((left as u16, right as u16));
            }
        }
    }
    // 先按實際日期切分，再篩選星期，才能保留未選日期跨午夜的占用。
    let mut dates = Vec::new();
    let mut schedules = Vec::new();
    for (day, mut intervals) in busy.into_iter().enumerate() {
        let date = first + Days::new(day as u64);
        if !skipped[day] && selected[date.weekday().num_days_from_monday() as usize] {
            if let Some(schedule) = &meeting {
                schedule.exclude(date, start, end, &mut intervals)?;
            }
            dates.push(date.to_string());
            schedules.push(intervals);
        }
    }
    // 所有日期都空閒的分鐘，正是各日忙碌時段聯集以外的分鐘。
    // 只做一次排序和對齊，每段共同空檔僅輸出一次。
    if q.common_only && schedules.len() > 1 {
        schedules = vec![schedules.into_iter().flatten().collect()];
    }
    // 各起點都是獨立的邀約選項。預設分段時仍須跳過前一段占用的時間。
    let stride = if q.all_starts { step } else { duration.div_ceil(step) * step };
    let mut slots = Slots { windows: Vec::new(), stride, duration };
    for (date, mut intervals) in dates.iter().zip(schedules) {
        intervals.sort_unstable();
        let mut cursor = start;
        for (a, b) in intervals.iter().copied().chain([(end, end)]) {
            let aligned = cursor.div_ceil(step) * step;
            if a >= aligned + duration {
                let available = a - aligned;
                slots.windows.push(Window {
                    date: date.clone(),
                    first: aligned,
                    count: if q.fixed_slots { 1 + (available - duration) / stride } else { 1 },
                    length: if q.fixed_slots { duration } else { available },
                });
            }
            cursor = cursor.max(b);
        }
    }
    Ok((slots, q.common_only.then_some(dates), meeting.map(|m| m.name().to_owned())))
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Candidate {
    date: String,
    time: String,
    end: String,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Proposal {
    locale: String,
    times: Vec<Candidate>,
}

// 重新核對完整查詢結果，避免只靠頁次或索引選到另一個時段。
pub(super) fn proposal(slots: &Slots, dates: Option<&[String]>, zone: Option<&str>, input: Value) -> Result<Value> {
    let Proposal { locale, mut times } = serde_json::from_value(input)?;
    ensure!((1..=12).contains(&times.len()), "請選擇 1 至 12 個候選時段");
    let (subject, intro) = match locale.as_str() {
        "zh-TW" => ("確認會議時間", "以下是我方便開會的時段（我的當地時間）。請回覆您方便的時段，謝謝！"),
        "en" => ("Meeting availability", "Which of these times would work for you? All times are in my local time."),
        "ja" => ("打ち合わせの日程調整", "以下の候補から、ご都合のよい日時をお知らせください。時刻は私の現地時間です。"),
        "ko" => ("회의 일정 조율", "아래 후보 중 가능한 시간을 알려 주세요. 모두 제 현지 시간 기준입니다."),
        _ => anyhow::bail!("請選擇 zh-TW、en、ja 或 ko"),
    };
    times.sort_by(|a,b| (&a.date,&a.time).cmp(&(&b.date,&b.time)));
    let mut body = format!("{intro}\n");
    if let Some(zone) = zone {
        body.push_str(&format!("\n[{zone}]\n"));
    }
    for (i, candidate) in times.iter().enumerate() {
        ensure!(i == 0 || times[i-1].date != candidate.date || times[i-1].time != candidate.time,
            "候選時段不可重複");
        ensure!(slots.contains(dates, candidate)?, "候選時段必須符合查詢結果的日期、開始與建議結束時間");
        body.push_str(&format!("\n• {}  {}–{}", candidate.date, candidate.time, candidate.end));
    }
    let draft = crate::workspace::mailto::Draft { subject:subject.into(), body, ..Default::default() };
    let uri = crate::workspace::mailto::link(&serde_json::to_string(&draft)?)?;
    Ok(serde_json::json!({"draft":draft,"uri":uri}))
}
