//! 依各成員的當地班表找出連續交集。計算以實際經過的秒數為準。
use super::{MAX_CLOCKS, resolve};
use anyhow::{Context, Result, ensure};
use jiff::{Timestamp, tz::TimeZone};
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
    collections::HashSet,
    io::{self, Read},
    ops::Range,
};

pub(crate) const ID: &str = "office.meeting-windows";
pub(crate) const HELP: &str = r#"跨時區排程。request 為 JSON 字串，例如 {"at":"2026-03-09T00:00:00Z","minutes":30,"days":7,"people":[{"name":"小安","zone":"台北","weekdays":"12345","hours":"09:00-12:00,13:00-18:00"},{"name":"Sam","zone":"Europe/London"}]}。at 須含 UTC 偏移。minutes 1 至 1440，days 1 至 14。1 至 12 人，weekdays 用 1 到 7 表示週一到週日，預設 12345。hours 預設 09:00-18:00，最多四段，跨夜算開始日。依 UTC 排序，每個連續交集取最早一場，保留最晚開始時間和各人當地時間。limit 1 至 12，next_offset 可作 offset 續查。slots 可交給 meeting_poll。"#;
const DAY: i64 = 86400;
const LIMIT: usize = 65536;
const DEFAULT_WEEK: &str = "12345";
const DEFAULT_HOURS: &str = "09:00-18:00";

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    at: String,
    minutes: u16,
    days: Option<u8>,
    people: Vec<Person>,
    limit: Option<usize>,
    #[serde(default)]
    offset: usize,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Person {
    name: String,
    zone: String,
    weekdays: Option<String>,
    hours: Option<String>,
}

fn clock(text: &str, end: bool) -> Result<i64> {
    let (h, m) = text.split_once(':').context("時間須為 HH:MM")?;
    ensure!(
        h.len() == 2 && m.len() == 2 && h.bytes().chain(m.bytes()).all(|b| b.is_ascii_digit()),
        "時間須為 HH:MM"
    );
    let (h, m) = (h.parse::<i64>()?, m.parse::<i64>()?);
    ensure!(
        h < 24 && m < 60 || end && h == 24 && m == 0,
        "時分超出範圍，24:00 僅可作結束時間"
    );
    Ok(h * 3600 + m * 60)
}

struct Schedule {
    weekdays: u8,
    shifts: Vec<Range<i64>>,
}

impl Schedule {
    fn new(days: &str, hours: &str) -> Result<Self> {
        ensure!(
            !days.is_empty() && days.len() <= 7,
            "工作日請用 1 到 7 表示週一至週日"
        );
        let mut weekdays = 0;
        for d in days.bytes() {
            ensure!((b'1'..=b'7').contains(&d), "工作日須為 1 到 7");
            let mask = 1 << (d - b'1');
            ensure!(weekdays & mask == 0, "工作日重複");
            weekdays |= mask;
        }
        let mut shifts = Vec::new();
        for span in hours.split(',') {
            ensure!(shifts.len() < 4, "每人最多四個工作時段");
            let (a, b) = span
                .trim()
                .split_once('-')
                .context("工作時段須為 HH:MM-HH:MM")?;
            let (a, b) = (clock(a.trim(), false)?, clock(b.trim(), true)?);
            ensure!(a != b, "起訖不可相同，全天請填 00:00-24:00");
            shifts.push(a..if b < a { b + DAY } else { b });
        }
        Ok(Self { weekdays, shifts })
    }

    fn intervals(&self, zone: &TimeZone, span: &Range<i64>) -> Result<Vec<Range<i64>>> {
        let mut windows = Vec::new();
        let mut from = span.start;
        let at = Timestamp::from_second(from)?;
        // 先按 UTC 偏移切段，再把當地班表投影回各段。回撥的兩次可用時間都會保留。
        for to in zone
            .following(at)
            .map(|t| t.timestamp().as_second())
            .take_while(|&t| t < span.end)
            .chain(std::iter::once(span.end))
        {
            let offset = i64::from(zone.to_offset(Timestamp::from_second(from)?).seconds());
            // 前一天的跨夜班可能延伸到查詢起點。1970-01-01 是週四。
            for day in (from + offset).div_euclid(DAY) - 1..=(to - 1 + offset).div_euclid(DAY) {
                if self.weekdays & (1 << (day + 3).rem_euclid(7)) == 0 {
                    continue;
                }
                let base = day * DAY - offset;
                for shift in &self.shifts {
                    let start = from.max(base + shift.start);
                    let end = to.min(base + shift.end);
                    if start < end {
                        windows.push(start..end)
                    }
                }
            }
            from = to;
        }
        windows.sort_unstable_by_key(|r| r.start);
        let mut merged: Vec<Range<i64>> = Vec::with_capacity(windows.len());
        for range in windows {
            if let Some(last) = merged.last_mut().filter(|x| range.start <= x.end) {
                last.end = last.end.max(range.end);
            } else {
                merged.push(range)
            }
        }
        Ok(merged)
    }
}

fn intersect(a: &[Range<i64>], b: &[Range<i64>]) -> Vec<Range<i64>> {
    let (mut i, mut j) = (0, 0);
    let mut common = Vec::new();
    while i < a.len() && j < b.len() {
        let start = a[i].start.max(b[j].start);
        let end = a[i].end.min(b[j].end);
        if start < end {
            common.push(start..end)
        }
        if a[i].end <= b[j].end { i += 1 } else { j += 1 }
    }
    common
}

fn common<'a>(
    at: Timestamp,
    days: u8,
    minutes: u16,
    people: impl Iterator<Item = (&'a TimeZone, &'a Schedule)>,
) -> Result<Vec<Range<i64>>> {
    // 正負時間戳皆向上取到完整分鐘，搜尋範圍為固定長度，跨夏令時間也一樣。
    let start = (at.as_nanosecond() + 59_999_999_999).div_euclid(60_000_000_000) as i64 * 60;
    let span = start..start + i64::from(days) * DAY;
    Timestamp::from_second(span.end)?;
    let mut ranges = vec![span.clone()];
    for (zone, schedule) in people {
        ranges = intersect(&ranges, &schedule.intervals(zone, &span)?);
        if ranges.is_empty() {
            break;
        }
    }
    ranges.retain_mut(|r| {
        r.start = (r.start + 59).div_euclid(60) * 60;
        r.end = r.end.div_euclid(60) * 60;
        r.end - r.start >= i64::from(minutes) * 60
    });
    Ok(ranges)
}

pub(super) fn first_business_time(
    at: Timestamp,
    minutes: u16,
    zones: &[TimeZone],
) -> Result<Option<Timestamp>> {
    let work = Schedule::new(DEFAULT_WEEK, DEFAULT_HOURS)?;
    common(at, 7, minutes, zones.iter().map(|z| (z, &work)))?
        .first()
        .map(|r| Timestamp::from_second(r.start))
        .transpose()
        .map_err(Into::into)
}

pub(crate) fn calculate(input: &str) -> Result<Value> {
    ensure!(input.len() <= LIMIT, "請求超過 64 KiB");
    let q: Request = serde_json::from_str(input)?;
    let at =
        q.at.parse::<Timestamp>()
            .context("起點須包含 UTC 時差或 Z")?;
    let days = q.days.unwrap_or(7);
    let limit = q.limit.unwrap_or(6);
    ensure!((1..=14).contains(&days), "查詢天數須為 1 到 14");
    ensure!(
        (1..=1440).contains(&q.minutes),
        "會議長度須為 1 到 1440 分鐘"
    );
    ensure!((1..=12).contains(&limit), "每頁須為 1 到 12 筆");
    ensure!(
        (1..=MAX_CLOCKS).contains(&q.people.len()),
        "請提供 1 到 12 人"
    );
    let mut names = HashSet::new();
    let mut people = Vec::new();
    let mut shifts = Vec::new();
    for (index, p) in q.people.iter().enumerate() {
        let n = index + 1;
        let name = p.name.trim();
        ensure!(
            !name.is_empty()
                && p.name.len() <= 80
                && !p.name.contains(char::is_control)
                && names.insert(name),
            "第 {n} 人的名稱空白、重複、過長或含控制字元"
        );
        ensure!(
            p.zone.len() <= 128 && !p.zone.contains(char::is_control),
            "第 {n} 人的城市無效"
        );
        let zone =
            resolve(&p.zone).with_context(|| format!("第 {n} 人請填完整城市名稱或 IANA 時區"))?;
        let work = Schedule::new(
            p.weekdays.as_deref().unwrap_or(DEFAULT_WEEK),
            p.hours.as_deref().unwrap_or(DEFAULT_HOURS),
        )
        .map_err(|e| anyhow::anyhow!("第 {n} 人的班表有誤，{e}"))?;
        people.push(json!({"name":name,"zone":zone.iana_name().unwrap_or("Etc/UTC")}));
        shifts.push((zone, work));
    }
    let windows = common(at, days, q.minutes, shifts.iter().map(|(z, w)| (z, w)))?;
    ensure!(q.offset <= windows.len(), "起始索引超出查詢結果");
    let mut items = Vec::new();
    let mut slots = Vec::new();
    let duration = i64::from(q.minutes) * 60;
    for window in windows.iter().skip(q.offset).take(limit) {
        let start = Timestamp::from_second(window.start)?;
        let end = Timestamp::from_second(window.start + duration)?;
        let latest = Timestamp::from_second(window.end - duration)?;
        let until = Timestamp::from_second(window.end)?;
        let local = shifts
            .iter()
            .map(|(zone, _)| {
                let format = |t: Timestamp| {
                    t.to_zoned(zone.clone())
                        .strftime("%Y-%m-%dT%H:%M%:z")
                        .to_string()
                };
                json!({"start":format(start),"end":format(end)})
            })
            .collect::<Vec<_>>();
        slots.push(format!("{start} / {end}"));
        items.push(json!({"start":start.to_string(),"end":end.to_string(),"latest_start":latest.to_string(),
            "until":until.to_string(),"available_minutes":(window.end-window.start)/60,"local":local}));
    }
    let next = q.offset + items.len();
    Ok(
        json!({"minutes":q.minutes,"days":days,"people":people,"participants":people.len(),
        "total":windows.len(),"offset":q.offset,"next_offset":(next<windows.len()).then_some(next),"slots":slots,"items":items}),
    )
}

pub fn cli(args: &[String]) -> Result<()> {
    ensure!(args.len() <= 1, "請提供一份 JSON");
    let mut input = String::new();
    match args.first().map(String::as_str) {
        Some("--help" | "-h") => {
            return Ok(println!("agenticos --meeting-windows [JSON|-]\n{HELP}"));
        }
        None | Some("-") => {
            io::stdin()
                .take(LIMIT as u64 + 1)
                .read_to_string(&mut input)?;
        }
        Some(text) => input.push_str(text),
    }
    println!("{}", calculate(&input)?);
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn single(at: &str, minutes: u16, zone: &str, weekdays: &str, hours: &str) -> Result<Value> {
        calculate(
            &json!({"at":at,"days":1,"minutes":minutes,"people":[
                {"name":"甲","zone":zone,"weekdays":weekdays,"hours":hours}
            ]})
            .to_string(),
        )
    }

    #[test]
    fn shifts_across_midnight_and_breaks() -> Result<()> {
        let r = single(
            "2026-05-02T00:00:00.01Z",
            30,
            "UTC",
            "5",
            "22:00-01:00,00:00-14:00",
        )?;
        assert_eq!(r["total"], 1);
        assert_eq!(r["items"][0]["start"], "2026-05-02T00:01:00Z");
        assert_eq!(r["items"][0]["latest_start"], "2026-05-02T00:30:00Z");
        let r = single(
            "2026-05-01T00:00:00Z",
            45,
            "UTC",
            "5",
            "14:00-15:00,12:10-14:20,09:00-12:00,15:00-16:00",
        )?;
        assert_eq!(r["total"], 2);
        assert_eq!(r["items"][1]["available_minutes"], 230);
        assert_eq!(
            single("1969-12-31T23:59:59.5Z", 1440, "UTC", "4", "00:00-24:00")?["items"][0]["start"],
            "1970-01-01T00:00:00Z"
        );
        Ok(())
    }

    #[test]
    fn daylight_gap_fold_and_half_hour_change() -> Result<()> {
        let ny = "America/New_York";
        let gap = single("2026-03-08T00:00:00Z", 60, ny, "7", "01:30-03:30")?;
        assert_eq!(gap["items"][0]["available_minutes"], 60);
        assert_eq!(gap["items"][0]["local"][0]["end"], "2026-03-08T03:30-04:00");
        assert_eq!(
            single("2026-03-08T00:00:00Z", 1, ny, "7", "02:00-03:00")?["total"],
            0
        );
        let fold = single("2026-11-01T00:00:00Z", 30, ny, "7", "01:15-01:45")?;
        assert_eq!(fold["total"], 2);
        assert_eq!(fold["items"][0]["start"], "2026-11-01T05:15:00Z");
        assert_eq!(fold["items"][1]["start"], "2026-11-01T06:15:00Z");
        let half = single(
            "2026-04-04T10:00:00Z",
            90,
            "Australia/Lord_Howe",
            "7",
            "01:00-02:00",
        )?;
        assert_eq!(half["items"][0]["available_minutes"], 90);
        Ok(())
    }

    #[test]
    fn invalid_schedules() {
        for bad in [
            "",
            "12:00-12:00",
            "00:00-23:60",
            "24:00-01:00",
            "08:00-24:01",
            "9:00-14:00",
            "09:00-+2:00",
            "12:00-13:00,",
        ] {
            assert!(Schedule::new("1", bad).is_err(), "{bad}");
        }
        for days in ["", "11", "0", "8", "MON", "12345670"] {
            assert!(Schedule::new(days, DEFAULT_HOURS).is_err());
        }
        assert!(single("2026-04-03T15:00", 15, "台北", "1", DEFAULT_HOURS).is_err());
    }
}
