//! 按日誌上記載的時分分組。每天重複同一時段，可指定固定 UTC 偏移或地區時區，不推測日期或來源時區。
use super::{LEVELS, check_pointer};
use anyhow::{Result, ensure};
use regex::Regex;
use serde::Deserialize;
use serde_json::{Value, json};
use std::sync::LazyLock;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Options {
    pointer: Option<String>,
    unix_unit: Option<UnixUnit>,
    from: Option<String>,
    until: Option<String>,
    utc_offset: Option<String>,
    time_zone: Option<String>,
    assume_offset: Option<String>,
}

#[derive(Default)]
pub(super) struct Hours {
    pointer: Option<String>,
    unix_unit: Option<UnixUnit>,
    range: Option<(usize, usize)>,
    target: Option<i32>,
    region: Option<(String, jiff::tz::TimeZone)>,
    assumed: Option<i32>,
    bins: [[usize; LEVELS.len()]; 24],
    skipped: usize,
}

// 明確選定單位才解析數字，避免將行首序號、PID 或追蹤 ID 當作時間。
#[derive(Clone, Copy, Deserialize, serde::Serialize)]
#[serde(rename_all = "lowercase")]
enum UnixUnit {
    S,
    Ms,
    Us,
    Ns,
}

impl UnixUnit {
    fn scale(self) -> i128 {
        match self {
            Self::S => 1,
            Self::Ms => 1000,
            Self::Us => 1_000_000,
            Self::Ns => 1_000_000_000,
        }
    }

    // 字串先以整數換算，避免奈秒在整分交界因浮點捨入跨到下一分鐘。
    fn string_seconds(self, raw: &str) -> Option<i64> {
        let (whole, fraction) = match raw.split_once('.') {
            Some((n, digits))
                if matches!(self, Self::S)
                    && (1..=9).contains(&digits.len())
                    && digits.bytes().all(|b| b.is_ascii_digit()) =>
            {
                (n, digits.bytes().any(|b| b != b'0'))
            }
            Some(_) => return None,
            None => (raw, false),
        };
        let digits = whole.strip_prefix('-').unwrap_or(whole);
        if !(1..=21).contains(&digits.len()) || !digits.bytes().all(|b| b.is_ascii_digit()) {
            return None;
        }
        let seconds = whole.parse::<i128>().ok()?.div_euclid(self.scale());
        i64::try_from(seconds - i128::from(fraction && whole.starts_with('-'))).ok()
    }

    fn number_seconds(self, value: &Value) -> Option<i64> {
        let n = super::field_number(value)?;
        if matches!(self, Self::S) {
            return Some(n.floor() as i64);
        }
        (n.fract() == 0.0).then(|| (n as i64).div_euclid(self.scale() as i64))
    }
}

fn regional_minute(utc: i64, zone: &jiff::tz::TimeZone) -> Option<usize> {
    let local = jiff::Timestamp::from_second(utc)
        .ok()?
        .to_zoned(zone.clone());
    Some(local.hour() as usize * 60 + local.minute() as usize)
}

fn offset(text: &str) -> Option<i32> {
    if text.eq_ignore_ascii_case("Z") {
        return Some(0);
    }
    let b = text.as_bytes();
    let sign = match b.first()? {
        b'+' => 1,
        b'-' => -1,
        _ => return None,
    };
    let pair = |a: u8, b: u8| {
        (a.is_ascii_digit() && b.is_ascii_digit())
            .then(|| i32::from(a - b'0') * 10 + i32::from(b - b'0'))
    };
    let (h, m) = match b {
        [_, a, b, b':', c, d] | [_, a, b, c, d] => (pair(*a, *b)?, pair(*c, *d)?),
        _ => return None,
    };
    (h < 24 && m < 60).then_some(sign * (h * 60 + m))
}
fn zone_name(n: i32) -> String {
    format!(
        "{}{:02}:{:02}",
        if n < 0 { '-' } else { '+' },
        n.abs() / 60,
        n.abs() % 60
    )
}

// 只辨識行首時間。可有日期、秒、小數、時區或方括號，不掃描訊息內文。
fn minute(
    text: &str,
    target: Option<i32>,
    assumed: Option<i32>,
    region: Option<&jiff::tz::TimeZone>,
) -> Option<usize> {
    static STAMP: LazyLock<Regex> = LazyLock::new(|| {
        Regex::new(concat!(
            r"^(\[)?(?:([0-9]{4}-(?:0[1-9]|1[0-2])-(?:0[1-9]|[12][0-9]|3[01]))(?:[Tt]|[ \t]+)|",
            r"(?:Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec)[ \t]+(?:0?[1-9]|[12][0-9]|3[01])[ \t]+)?",
            r"([01][0-9]|2[0-3]):([0-5][0-9])(?::([0-5][0-9])(?:[.,][0-9]+)?)?",
            r"([Zz]|[+-](?:[01][0-9]|2[0-3]):?[0-5][0-9])?(\])?(?:[ \t]|$)"
        )).unwrap()
    });
    let m = STAMP.captures(text.trim_start())?;
    if m.get(1).is_some() != m.get(7).is_some() {
        return None;
    }
    let hour = m[3].parse::<u32>().ok()?;
    let min = m[4].parse::<u32>().ok()?;
    let wall = (hour * 60 + min) as i32;
    if target.is_none() && region.is_none() {
        return Some(wall as usize);
    }
    let source = match m.get(6) {
        Some(value) => offset(value.as_str())?,
        None => assumed?,
    };
    if let Some(zone) = region {
        // 來源必須有完整日期及明確偏移，避免以主機時區猜測重複或不存在的時間。
        let date = m.get(2)?.as_str();
        let year = date[..4].parse::<i32>().ok()?;
        if year == 0 {
            return None;
        }
        let day = chrono::NaiveDate::from_ymd_opt(
            year,
            date[5..7].parse().ok()?,
            date[8..].parse().ok()?,
        )?;
        let second = m.get(5).map_or(Some(0), |v| v.as_str().parse().ok())?;
        let utc =
            day.and_hms_opt(hour, min, second)?.and_utc().timestamp() - i64::from(source) * 60;
        return regional_minute(utc, zone);
    }
    Some((wall + target? - source).rem_euclid(1440) as usize)
}

fn bound(text: &str) -> Result<usize> {
    if text.len() == 5
        && text.as_bytes()[2] == b':'
        && let Some(n) = minute(text, None, None, None)
    {
        return Ok(n);
    }
    anyhow::bail!("請以 HH:MM 指定每日時段")
}

impl Hours {
    pub(super) fn prepare(input: Value) -> Result<Self> {
        ensure!(input.is_object(), "hours 須為物件");
        let options: Options = serde_json::from_value(input)
            .map_err(|_| anyhow::anyhow!("請核對每日時段的欄位與型別"))?;
        if let Some(pointer) = &options.pointer {
            check_pointer(pointer)?;
        }
        let parse =
            |s: &String| offset(s).ok_or_else(|| anyhow::anyhow!("UTC 偏移須為 Z 或 ±HH:MM"));
        let target = options.utc_offset.as_ref().map(parse).transpose()?;
        let region = if let Some(id) = options.time_zone {
            ensure!(target.is_none(), "time_zone 與 utc_offset 請擇一");
            ensure!(
                crate::calc::world_time::valid_zone(&id) && (id.contains('/') || id == "UTC"),
                "請提供 IANA 地區時區"
            );
            let zone = jiff::tz::db()
                .get(&id)
                .map_err(|_| anyhow::anyhow!("找不到指定的 IANA 時區"))?;
            Some((id, zone))
        } else {
            None
        };
        let assumed = options.assume_offset.as_ref().map(parse).transpose()?;
        ensure!(
            target.is_some() || region.is_some() || assumed.is_none(),
            "assume_offset 須搭配 utc_offset 或 time_zone"
        );
        let range = match (options.from, options.until) {
            (None, None) => None,
            (Some(start), Some(end)) => {
                let from = bound(&start)?;
                let until = if end == "24:00" { 1440 } else { bound(&end)? };
                ensure!(from != until, "每日時段的起訖時間不能相同");
                Some((from, until))
            }
            _ => anyhow::bail!("請同時指定每日時段的 from 與 until"),
        };
        Ok(Self {
            pointer: options.pointer,
            unix_unit: options.unix_unit,
            target,
            region,
            assumed,
            range,
            ..Self::default()
        })
    }

    fn unix_minute(&self, utc: i64) -> Option<usize> {
        // 與文字日期相同，來源年度限定為西元 0001 至 9999。
        if !(-62_135_596_800..253_402_300_800).contains(&utc) {
            return None;
        }
        if let Some((_, zone)) = &self.region {
            return regional_minute(utc, zone);
        }
        Some((utc.div_euclid(60) + i64::from(self.target.unwrap_or(0))).rem_euclid(1440) as usize)
    }

    pub(super) fn text_minute(&self, text: &str) -> Option<usize> {
        if let Some(unit) = self.unix_unit {
            let token = text.trim_start().split([' ', '\t']).next()?;
            let raw = token
                .strip_prefix('[')
                .and_then(|s| s.strip_suffix(']'))
                .unwrap_or(token);
            if let Some(seconds) = unit.string_seconds(raw) {
                return self.unix_minute(seconds);
            }
        }
        minute(
            text,
            self.target,
            self.assumed,
            self.region.as_ref().map(|(_, tz)| tz),
        )
    }

    pub(super) fn json_minute(&self, obj: &Value) -> Option<usize> {
        let value = match &self.pointer {
            Some(pointer) => obj.pointer(pointer)?,
            None => ["timestamp", "time", "@timestamp", "ts"]
                .into_iter()
                .filter_map(|k| obj.get(k))
                .find(|v| v.is_string() || self.unix_unit.is_some() && v.is_number())?,
        };
        if let Some(text) = value.as_str() {
            return self.text_minute(text);
        }
        self.unix_minute(self.unix_unit?.number_seconds(value)?)
    }

    // 先統計其餘條件命中的行，再套用時段。選到空時段仍可回到其他時段。
    pub(super) fn record(&mut self, time: Option<usize>, kind: usize) -> bool {
        let Some(time) = time else {
            self.skipped += 1;
            return self.range.is_none();
        };
        self.bins[time / 60][kind] += 1;
        match self.range {
            None => true,
            Some((lo, hi)) if lo < hi => (lo..hi).contains(&time),
            Some((lo, hi)) => time >= lo || time < hi,
        }
    }

    pub(super) fn report(self) -> Value {
        let bins: Vec<_> = self
            .bins
            .into_iter()
            .enumerate()
            .map(|(hour, counts)| {
                let mut bin = json!({"hour":hour,"count":counts.iter().sum::<usize>()});
                for (name, count) in LEVELS.into_iter().zip(counts) {
                    bin[name] = count.into();
                }
                bin
            })
            .collect();
        let mut result = json!({"bins":bins, "skipped":self.skipped});
        if let Some(unit) = self.unix_unit {
            result["unix_unit"] = json!(unit);
        }
        if let Some(n) = self.target {
            result["utc_offset"] = zone_name(n).into();
        }
        if let Some((id, _)) = self.region {
            result["time_zone"] = id.into();
        }
        if let Some(n) = self.assumed {
            result["assume_offset"] = zone_name(n).into();
        }
        result
    }
}
