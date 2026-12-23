//! 使用既有的內嵌 IANA 資料，客體的時區名稱不會變成主機檔案路徑。
use super::*;
use jiff::{
    Timestamp,
    tz::{Offset, TimeZone},
};
pub(super) const TYPE: &str = "Ljava/util/TimeZone;";

fn custom(id: &str) -> Option<i32> {
    let rest = id.strip_prefix("GMT")?;
    let sign = match rest.as_bytes().first()? {
        b'+' => 1,
        b'-' => -1,
        _ => return None,
    };
    let digits = &rest[1..];
    let (h, m) = if let Some((h, m)) = digits.split_once(':') {
        (h, m)
    } else if digits.is_ascii() && (3..=4).contains(&digits.len()) {
        digits.split_at(digits.len() - 2)
    } else {
        (digits, "00")
    };
    if !(1..=2).contains(&h.len())
        || m.len() != 2
        || !h.bytes().chain(m.bytes()).all(|c| c.is_ascii_digit())
    {
        return None;
    }
    let hours: i32 = h.parse().ok()?;
    let minutes: i32 = m.parse().ok()?;
    (hours < 24 && minutes < 60).then_some(sign * (hours * 3600 + minutes * 60))
}
fn gmt(s: i32) -> String {
    let n = s.unsigned_abs() / 60;
    format!(
        "GMT{}{:02}:{:02}",
        if s < 0 { '-' } else { '+' },
        n / 60,
        n % 60
    )
}
fn zone_id(name: &str) -> String {
    if let Some((canonical, _)) = jiff_tzdb::get(name)
        && canonical == name
    {
        return canonical.to_owned();
    }
    custom(name).map(gmt).unwrap_or_else(|| "GMT".to_owned())
}
pub(super) fn default_id() -> String {
    let tz = std::env::var("TZ").ok();
    for name in [
        std::env::var("AGENTICOS_CLOCK_ZONE").ok(),
        tz.clone(),
        std::env::var("AGENTICOS_DEVICE_ZONE").ok(),
    ]
    .into_iter()
    .flatten()
    {
        let id = name.trim_start_matches(':');
        if jiff_tzdb::get(id).is_some() || custom(id).is_some() {
            return zone_id(id);
        }
    }
    if tz.is_none()
        && let Ok(path) = std::fs::read_link("/etc/localtime")
        && let Some((_, name)) = path.to_str().and_then(|s| s.rsplit_once("/zoneinfo/"))
        && jiff_tzdb::get(name).is_some()
    {
        return zone_id(name);
    }
    gmt(chrono::Local::now().offset().local_minus_utc())
}
pub(super) fn resolve(id: &str) -> Result<TimeZone> {
    if let Some(sec) = custom(id) {
        return Ok(TimeZone::fixed(Offset::from_seconds(sec)?));
    }
    let (name, data) = jiff_tzdb::get(id).context("無效的時區")?;
    Ok(TimeZone::tzif(name, data)?)
}
pub(super) fn seasonal(tz: &TimeZone) -> (i32, i32) {
    let now = Timestamp::now();
    let here = tz.to_offset_info(now);
    let current = here.offset().seconds();
    let dst = here.dst().is_dst();
    for next in tz.following(now).take(8) {
        if next.timestamp().as_second() - now.as_second() > 370 * 86400 {
            break;
        }
        if next.dst().is_dst() != dst {
            let other = next.offset().seconds();
            return if dst {
                (other, current - other)
            } else {
                (current, other - current)
            };
        }
    }
    (current, 0)
}
impl App {
    pub(super) fn time_zone(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        match (m.name.as_str(), m.sig.as_str(), args) {
            ("getDefault", "()Ljava/util/TimeZone;", []) => self.named(TYPE, &default_id()),
            ("getTimeZone", "(Ljava/lang/String;)Ljava/util/TimeZone;", [id]) => {
                if *id == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少時區名稱");
                }
                self.named(TYPE, &zone_id(&self.obj(*id)?.text))
            }
            ("getAvailableIDs", "()[Ljava/lang/String;", []) => {
                let mut names: Vec<_> = jiff_tzdb::available().collect();
                names.sort_unstable();
                let array = self.array("[Ljava/lang/String;", names.len())?;
                for (i, n) in names.into_iter().enumerate() {
                    let s = self.intern(n, None)?;
                    self.obj_mut(array)?.items[i] = s;
                }
                Ok(array)
            }
            ("getID", "()Ljava/lang/String;", [id]) => self.string(&self.obj(*id)?.text.clone()),
            ("clone", "()Ljava/lang/Object;", [id]) => {
                self.named(TYPE, &self.obj(*id)?.text.clone())
            }
            ("getOffset", "(J)I", [id, _, _]) => {
                let instant = Timestamp::from_millisecond(api::pair(args, 1)? as i64)?;
                let zone = resolve(&self.obj(*id)?.text)?;
                Ok((zone.to_offset_info(instant).offset().seconds() * 1000) as u32)
            }
            ("inDaylightTime", "(Ljava/util/Date;)Z", [id, date]) => {
                let instant = Timestamp::from_millisecond(self.obj(*date)?.scalar as i64)?;
                Ok(resolve(&self.obj(*id)?.text)?
                    .to_offset_info(instant)
                    .dst()
                    .is_dst() as u32)
            }
            ("hasSameRules", "(Ljava/util/TimeZone;)Z", [id, other]) => {
                if *other == 0 {
                    return Ok(0);
                }
                let a = &self.obj(*id)?.text;
                let b = &self.obj(*other)?.text;
                if a == b {
                    return Ok(1);
                }
                let left = seasonal(&resolve(a)?);
                let right = seasonal(&resolve(b)?);
                // 無夏令時間時比較標準時差。有夏令時間則還須核對轉換規則。
                Ok((left == right
                    && (left.1 == 0
                        || jiff_tzdb::get(a)
                            .zip(jiff_tzdb::get(b))
                            .is_some_and(|((_, x), (_, y))| x == y)))
                .into())
            }
            ("getRawOffset" | "getDSTSavings" | "useDaylightTime", "()I" | "()Z", [id]) => {
                let (raw, dst) = seasonal(&resolve(&self.obj(*id)?.text)?);
                Ok(match m.name.as_str() {
                    "getRawOffset" => (raw * 1000) as u32,
                    "getDSTSavings" => (dst * 1000) as u32,
                    _ => u32::from(dst != 0),
                })
            }
            (
                "getDisplayName",
                "(ZILjava/util/Locale;)Ljava/lang/String;",
                [id, daylight, style, _],
            ) => {
                if *style > 1 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "無效的時區顯示格式");
                }
                let (raw, dst) = seasonal(&resolve(&self.obj(*id)?.text)?);
                self.string(&gmt(raw + if *daylight != 0 { dst } else { 0 }))
            }
            _ => bail!("尚未支援此時區操作 {}{}", m.name, m.sig),
        }
    }
}
#[test]
fn offsets() -> Result<()> {
    assert_eq!(zone_id("GMT-330"), "GMT-03:30");
    assert_eq!(zone_id("GMT+24:00"), "GMT");
    assert_eq!(zone_id("missing/time"), "GMT");
    let tz = resolve("America/New_York")?;
    for (t, seconds) in [(1704067200, -18000), (1719792000, -14400)] {
        assert_eq!(
            tz.to_offset_info(Timestamp::from_second(t)?)
                .offset()
                .seconds(),
            seconds
        );
    }
    Ok(())
}
