//! 世界時鐘的快速查詢沿用各地工作日 09:00 至 18:00。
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
    let slot = if let Some(start) = windows::first_business_time(at, minutes, &zones)? {
        let end = Timestamp::from_second(start.as_second() + i64::from(minutes) * 60)?;
        let cities = zones
            .into_iter()
            .map(|z| LocalSlot {
                start: reading(z.clone(), start, locale),
                end: reading(z, end, locale),
            })
            .collect();
        Some(Slot { start, end, cities })
    } else {
        None
    };
    Ok(Meeting { minutes, slot })
}

fn utc<S: serde::Serializer>(stamp: &Timestamp, serializer: S) -> Result<S::Ok, S::Error> {
    serializer.collect_str(stamp)
}
