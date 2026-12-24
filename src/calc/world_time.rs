mod meeting;
pub mod windows;
pub use meeting::meeting;
use anyhow::{Context, Result, ensure};
use jiff::{
    Timestamp,
    tz::{AmbiguousOffset, TimeZone, db},
};
use serde::Serialize;
pub const MAX_CLOCKS: usize = 12;
// 與精簡桌面的 libc 共用內建 IANA 資料，即使沒有安裝 tzdata 也能套用夏令時間。
pub fn zone_rule(name: &str) -> Option<(&'static str, &'static str)> {
    let (id, bytes) = jiff_tzdb::get(name)?;
    let footer = bytes.strip_suffix(b"\n")?.rsplit(|&b| b == b'\n').next()?;
    let rule = std::str::from_utf8(footer).ok()?;
    if rule.is_empty() { return None; }
    // 只把相同的 TZif 資料視為別名，避免把相同 UTC 偏移的城市混在一起。
    let city = cities().map(|(city, _)| city).find(|city| {
        jiff_tzdb::get(city).is_some_and(|(_, other)| std::ptr::eq(other, bytes))
    });
    Some((city.unwrap_or(id), rule))
}
const MAX_SEARCH: usize = 24;
pub(crate) fn cities() -> impl Iterator<Item = (&'static str, [&'static str; 4])> {
    include_str!("../../assets/world-clock.tsv")
        .lines()
        .map(|line| {
            let mut columns = line.split('\t');
            (
                columns.next().unwrap(),
                std::array::from_fn(|_| columns.next().unwrap()),
            )
        })
}

#[derive(Serialize)]
pub struct Place {
    pub zone: String,
    pub name: String,
}

impl Place {
    fn new(id: &str, locale: usize) -> Self {
        let name = cities()
            .find(|(zone, _)| zone.eq_ignore_ascii_case(id))
            .map_or_else(
                || id.rsplit('/').next().unwrap_or(id).replace('_', " "),
                |(_, names)| names.get(locale).unwrap_or(&names[0]).to_owned().into(),
            );
        Self {
            zone: id.into(),
            name,
        }
    }
}

pub fn valid_zone(id: &str) -> bool {
    !id.is_empty()
        && id.len() <= 64
        && id.split('/').all(|part| {
            !part.is_empty()
                && part
                    .bytes()
                    .all(|b| b.is_ascii_alphanumeric() || b"_+-".contains(&b))
        })
}

pub fn resolve(query: &str) -> Result<TimeZone> {
    let text = query.trim().replace('臺', "台");
    let id = cities()
        .find(|(_, names)| names.iter().any(|name| name.eq_ignore_ascii_case(&text)))
        .map_or(text.as_str(), |(id, _)| id);
    ensure!(valid_zone(id), "請輸入 IANA 時區或完整城市名稱");
    db().get(id).context("找不到指定時區")
}

pub fn search(query: &str, locale: usize) -> Result<Vec<Place>> {
    ensure!(
        query.len() <= 128 && !query.chars().any(char::is_control),
        "搜尋文字無效"
    );
    let query = query
        .trim()
        .replace('_', " ")
        .replace('臺', "台")
        .to_lowercase();
    let matches = |name: &str| name.replace('_', " ").to_lowercase().contains(&query);
    let mut results: Vec<_> = cities()
        .filter(|(id, names)| matches(id) || names.iter().any(|name| matches(name)))
        .take(MAX_SEARCH)
        .map(|(id, _)| Place::new(id, locale))
        .collect();
    if !query.is_empty() && results.len() < MAX_SEARCH {
        for name in db().available() {
            let id = name.as_str();
            if id.contains('/')
                && valid_zone(id)
                && matches(id)
                && !results.iter().any(|place| place.zone == id)
            {
                results.push(Place::new(id, locale));
                if results.len() == MAX_SEARCH {
                    break;
                }
            }
        }
    }
    Ok(results)
}

#[derive(Serialize)]
pub struct Reading {
    #[serde(flatten)]
    pub place: Place,
    pub date: String,
    pub time: String,
    pub offset: String,
}

pub fn reading(zone: TimeZone, now: Timestamp, locale: usize) -> Reading {
    let place = Place::new(zone.iana_name().unwrap_or("Etc/UTC"), locale);
    let local = now.to_zoned(zone);
    Reading {
        place,
        date: local.strftime("%Y-%m-%d").to_string(),
        time: local.strftime("%H:%M").to_string(),
        offset: local.strftime("%:z").to_string(),
    }
}

#[derive(Serialize)]
pub struct Conversion {
    pub local: String,
    pub source: Place,
    pub status: &'static str,
    pub matches: Vec<InstantReadings>,
}

#[derive(Serialize)]
pub struct InstantReadings {
    pub utc: String,
    pub source_offset: String,
    pub destinations: Vec<Reading>,
}

pub fn convert<'a>(
    local: &str,
    from: &str,
    targets: impl Iterator<Item = &'a str>,
) -> Result<Conversion> {
    ensure!(local.len() == 16, "請輸入 YYYY-MM-DDTHH:MM");
    let dt = jiff::civil::DateTime::strptime("%Y-%m-%dT%H:%M", local)?;
    ensure!(
        dt.strftime("%Y-%m-%dT%H:%M").to_string() == local,
        "請輸入 YYYY-MM-DDTHH:MM"
    );
    let lookup = |text: &str| {
        ensure!(
            text.len() <= 128 && !text.chars().any(char::is_control),
            "城市名稱無效"
        );
        resolve(text)
    };
    let zone = lookup(from)?;
    let mut zones = Vec::<TimeZone>::new();
    for target in targets {
        ensure!(zones.len() < MAX_CLOCKS, "最多換算 12 個城市");
        let dest = lookup(target)?;
        ensure!(
            !zones.iter().any(|z| z.iana_name() == dest.iana_name()),
            "目標時區重複"
        );
        zones.push(dest);
    }
    ensure!(!zones.is_empty(), "請指定目標城市");
    let candidate = zone.to_ambiguous_timestamp(dt);
    let (status, times) = match candidate.offset() {
        AmbiguousOffset::Gap { .. } => ("nonexistent", vec![]),
        AmbiguousOffset::Fold { .. } => {
            ("ambiguous", vec![candidate.earlier()?, candidate.later()?])
        }
        AmbiguousOffset::Unambiguous { .. } => ("unique", vec![candidate.unambiguous()?]),
    };
    let matches = times
        .into_iter()
        .map(|now| InstantReadings {
            utc: now.to_string(),
            source_offset: now.to_zoned(zone.clone()).strftime("%:z").to_string(),
            destinations: zones.iter().map(|z| reading(z.clone(), now, 0)).collect(),
        })
        .collect();
    Ok(Conversion {
        local: local.into(),
        source: Place::new(zone.iana_name().context("找不到指定時區")?, 0),
        status,
        matches,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn transitions_and_calendar_boundaries() -> Result<()> {
        let ny = |local| convert(local, "紐約", ["臺北"].into_iter());
        let fold = ny("2026-11-01T01:30")?;
        assert_eq!(fold.status, "ambiguous");
        assert_eq!(
            fold.matches
                .iter()
                .map(|m| m.destinations[0].time.as_str())
                .collect::<Vec<_>>(),
            ["13:30", "14:30"]
        );
        let gap = ny("2026-03-08T02:30")?;
        assert_eq!(gap.status, "nonexistent");
        assert!(gap.matches.is_empty());
        let result = convert(
            "2026-01-01T00:10",
            "Asia/Kathmandu",
            ["UTC", "東京"].into_iter(),
        )?;
        assert_eq!(result.status, "unique");
        let rows = &result.matches[0].destinations;
        assert_eq!(rows[0].date, "2025-12-31");
        assert_eq!(rows[0].time, "18:25");
        assert_eq!(rows[1].time, "03:25");
        Ok(())
    }

    #[test]
    fn invalid_inputs() {
        let check = |local, targets: &str| convert(local, "UTC", targets.split(','));
        for input in ["2026-02-29T12:30", "2026-01-01T24:00", "2026-01-01T12:00Z"] {
            assert!(check(input, "台北").is_err());
        }
        for targets in ["", "台北,Asia/Taipei", "UTC,", "unknown"] {
            assert!(check("2026-01-01T12:00", targets).is_err());
        }
        assert!(convert("2026-01-01T12:00", "UTC", cities().take(13).map(|c| c.0)).is_err());
    }
}
