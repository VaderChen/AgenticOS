//! 在實際時間軸上逐分鐘比對，避免以今天的 UTC 偏移推算下一週。
use super::*;

#[derive(Serialize)]
pub struct Meeting {
    pub minutes: u16,
    pub slot: Option<Slot>,
}

#[derive(Serialize)]
pub struct Slot {
    #[serde(serialize_with = "utc")]
    pub start: Timestamp,
    #[serde(serialize_with = "utc")]
    pub end: Timestamp,
    pub cities: Vec<LocalSlot>,
}

#[derive(Serialize)]
pub struct LocalSlot {
    pub start: Reading,
    pub end: Reading,
}

pub fn meeting<'a>(
    at: &str,
    minutes: &str,
    cities: impl Iterator<Item = &'a str>,
    locale: usize,
) -> Result<Meeting> {
    let at: Timestamp = at.parse().context("請輸入含時區偏移的時間")?;
    let minutes: u16 = minutes.parse().context("請指定會議分鐘數")?;
    ensure!((1..=540).contains(&minutes), "會議長度須為 1 到 540 分鐘");
    let mut zones = Vec::<TimeZone>::new();
    for city in cities {
        ensure!(zones.len() < MAX_CLOCKS, "最多比較 12 個城市");
        ensure!(
            city.len() <= 128 && !city.chars().any(char::is_control),
            "城市名稱無效"
        );
        let zone = resolve(city.trim())?;
        ensure!(!zones.contains(&zone), "時區重複");
        zones.push(zone);
    }
    ensure!(!zones.is_empty(), "請指定城市");
    let first = at.as_second().div_euclid(60)
        + i64::from(at.as_second().rem_euclid(60) != 0 || at.subsec_nanosecond() != 0);
    let mut run = 0;
    for minute in first..first + 7 * 1440 {
        let stamp = Timestamp::from_second(minute * 60)?;
        if !zones.iter().all(|zone| {
            let local = zone.to_datetime(stamp);
            local.weekday().to_monday_one_offset() <= 5 && (9..18).contains(&local.hour())
        }) {
            run = 0;
            continue;
        }
        run += 1;
        if run == minutes {
            let start = Timestamp::from_second((minute + 1 - i64::from(minutes)) * 60)?;
            let end = Timestamp::from_second((minute + 1) * 60)?;
            let cities = zones
                .into_iter()
                .map(|z| LocalSlot {
                    start: reading(z.clone(), start, locale),
                    end: reading(z, end, locale),
                })
                .collect();
            return Ok(Meeting {
                minutes,
                slot: Some(Slot { start, end, cities }),
            });
        }
    }
    Ok(Meeting {
        minutes,
        slot: None,
    })
}

fn utc<S: serde::Serializer>(stamp: &Timestamp, serializer: S) -> Result<S::Ok, S::Error> {
    serializer.collect_str(stamp)
}
