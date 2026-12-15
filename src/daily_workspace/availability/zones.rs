//! 將各地工作時間轉為日曆當地的排除區間，不讀取參與者的日曆。
use super::minute;
use anyhow::{Result, ensure};
use chrono::{Datelike, NaiveDate};
use jiff::{Timestamp, civil::Date, tz::TimeZone};
use serde::Deserialize;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub(super) struct Meeting {
    calendar_zone: String,
    participants: Vec<Participant>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Participant {
    zone: String,
    start: String,
    end: String,
    #[serde(default)]
    weekends: bool,
}

pub(super) struct Schedule {
    source: TimeZone,
    hours: Vec<(TimeZone, u16, u16, bool)>,
}

fn zone(name: &str) -> Result<TimeZone> {
    ensure!(
        name.len() <= 128 && !name.chars().any(char::is_control),
        "時區名稱無效"
    );
    crate::world_time::resolve(name)
}

impl Meeting {
    pub(super) fn resolve(self) -> Result<Schedule> {
        ensure!(
            (1..=crate::world_time::MAX_CLOCKS).contains(&self.participants.len()),
            "請指定 1 至 12 個工作時段"
        );
        let source = zone(&self.calendar_zone)?;
        let mut hours = Vec::new();
        for p in self.participants {
            let (start, end) = (minute(&p.start)?, minute(&p.end)?);
            ensure!(start < end, "工作時段結束時間須晚於開始時間");
            hours.push((zone(&p.zone)?, start, end, p.weekends));
        }
        Ok(Schedule { source, hours })
    }
}

impl Schedule {
    pub(super) fn name(&self) -> &str {
        self.source.iana_name().unwrap_or("UTC")
    }

    fn available(&self, instant: Timestamp) -> bool {
        self.hours.iter().all(|(zone, start, end, weekends)| {
            let local = zone.to_datetime(instant);
            let at = local.hour() as u16 * 60 + local.minute() as u16;
            (*weekends || local.weekday().to_monday_zero_offset() < 5)
                && (*start..*end).contains(&at)
        })
    }

    pub(super) fn exclude(
        &self,
        date: NaiveDate,
        start: u16,
        end: u16,
        busy: &mut Vec<(u16, u16)>,
    ) -> Result<()> {
        let day = Date::new(
            date.year().try_into()?,
            date.month() as i8,
            date.day() as i8,
        )?;
        // 日曆只保存民用時間，無法區分重複的小時。起訖必須唯一，且每分鐘實際相隔 60 秒。
        let instant = |m: u16| {
            self.source
                .to_ambiguous_timestamp(day.at((m / 60) as i8, (m % 60) as i8, 0, 0))
                .unambiguous()
                .ok()
        };
        let mut previous = instant(start);
        let mut blocked = None;
        for m in start..end {
            let next = instant(m + 1);
            let allowed = matches!((previous,next), (Some(a),Some(b)) if b.as_second()-a.as_second()==60 && self.available(a));
            if !allowed {
                blocked.get_or_insert(m);
            } else if let Some(a) = blocked.take() {
                busy.push((a, m));
            }
            previous = next;
        }
        if let Some(a) = blocked {
            busy.push((a, end));
        }
        Ok(())
    }
}
