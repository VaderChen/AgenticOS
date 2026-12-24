//! 檔案搜尋與容量報表共用的含端點範圍和精確位元組換算。
use chrono::{DateTime, Datelike, Days, Local, Months, NaiveDate};
use std::io::{self, ErrorKind};

pub struct Bounds<T> {
    pub low: Option<T>,
    pub high: Option<T>,
}

impl<T: Copy + Ord> Bounds<T> {
    pub fn parse(token: &str, parse_value: impl Fn(&str) -> io::Result<T>) -> io::Result<Self> {
        let (low, high) = if let Some((low, high)) = token.split_once("..") {
            (
                (!low.is_empty()).then(|| parse_value(low)).transpose()?,
                (!high.is_empty()).then(|| parse_value(high)).transpose()?,
            )
        } else {
            let exact = parse_value(token)?;
            (Some(exact), Some(exact))
        };
        if (low.is_none() && high.is_none()) || low.zip(high).is_some_and(|(from, to)| from > to) {
            return Err(ErrorKind::InvalidInput.into());
        }
        Ok(Self { low, high })
    }

    pub fn contains(&self, value: T) -> bool {
        self.low.is_none_or(|low| value >= low) && self.high.is_none_or(|high| value <= high)
    }
}

// 將比較式轉成含端點的位元組範圍，精度與範圍語法相同。
pub fn size_bounds(value: &str) -> io::Result<Bounds<u64>> {
    let folded = value.to_ascii_lowercase();
    let value = folded.as_str();
    for operator in [">=", "<=", ">", "<", "="] {
        if let Some(raw) = value.strip_prefix(operator) {
            let bytes = parse_size(raw)?;
            let (low, high) = match operator {
                ">=" => (Some(bytes), None),
                "<=" => (None, Some(bytes)),
                ">" => (
                    Some(bytes.checked_add(1).ok_or(ErrorKind::InvalidInput)?),
                    None,
                ),
                "<" => (
                    None,
                    Some(bytes.checked_sub(1).ok_or(ErrorKind::InvalidInput)?),
                ),
                _ => (Some(bytes), Some(bytes)),
            };
            return Ok(Bounds { low, high });
        }
    }
    Bounds::parse(value, parse_size)
}

fn parse_size(token: &str) -> io::Result<u64> {
    let boundary = token
        .find(|c: char| !c.is_ascii_digit() && c != '.')
        .unwrap_or(token.len());
    let (number, unit) = token.split_at(boundary);
    let multiplier: u128 = match unit {
        "" | "b" => 1,
        "kb" => 1_000,
        "mb" => 1_000_000,
        "gb" => 1_000_000_000,
        "tb" => 1_000_000_000_000,
        "kib" => 1 << 10,
        "mib" => 1 << 20,
        "gib" => 1 << 30,
        "tib" => 1 << 40,
        _ => return Err(ErrorKind::InvalidInput.into()),
    };
    let (whole, fraction) = match number.split_once('.') {
        Some((whole, fraction))
            if !fraction.is_empty() && fraction.bytes().all(|b| b.is_ascii_digit()) =>
        {
            (whole, fraction)
        }
        Some(_) => return Err(ErrorKind::InvalidInput.into()),
        None => (number, ""),
    };
    let whole: u64 = whole.parse().map_err(|_| ErrorKind::InvalidInput)?;
    // 從最右位乘起，任何小數位有餘數都表示結果並非整數位元組。
    let fractional_bytes = fraction.bytes().rev().try_fold(0, |carry, digit| {
        let scaled = u128::from(digit - b'0') * multiplier + carry;
        (scaled % 10 == 0)
            .then_some(scaled / 10)
            .ok_or(ErrorKind::InvalidInput)
    })?;
    (u128::from(whole) * multiplier + fractional_bytes)
        .try_into()
        .map_err(|_| ErrorKind::InvalidInput.into())
}

pub fn parse_day(token: &str) -> io::Result<NaiveDate> {
    if token.len() != 10
        || !token.bytes().enumerate().all(|(i, b)| {
            if matches!(i, 4 | 7) {
                b == b'-'
            } else {
                b.is_ascii_digit()
            }
        })
    {
        return Err(ErrorKind::InvalidInput.into());
    }
    NaiveDate::parse_from_str(token, "%Y-%m-%d").map_err(|_| ErrorKind::InvalidInput.into())
}

// 同一個搜尋只取一次當地日期，以日曆日為單位，跨越夏令時間仍包含完整日期。
pub fn calendar_days(value: &str, today: NaiveDate) -> io::Result<Bounds<NaiveDate>> {
    // 比較一段期間時，早於取起日之前，晚於取迄日之後。
    for op in [">=", "<=", ">", "<", "="] {
        if let Some(raw) = value.strip_prefix(op) {
            if raw.contains("..") {
                return Err(ErrorKind::InvalidInput.into());
            }
            let period = calendar_period(raw, today)?;
            let start = period.low.ok_or(ErrorKind::InvalidInput)?;
            let end = period.high.ok_or(ErrorKind::InvalidInput)?;
            let (low, high) = match op {
                ">=" => (Some(start), None),
                "<=" => (None, Some(end)),
                ">" => (Some(end.succ_opt().ok_or(ErrorKind::InvalidInput)?), None),
                "<" => (None, Some(start.pred_opt().ok_or(ErrorKind::InvalidInput)?)),
                _ => return Ok(period),
            };
            return Ok(Bounds { low, high });
        }
    }
    calendar_period(value, today)
}

pub fn calendar_period(value: &str, today: NaiveDate) -> io::Result<Bounds<NaiveDate>> {
    // 以週期的第一天為基準，避免月底扣月截短及跨年誤差。
    let period = match value {
        "thisweek" | "lastweek" => {
            let monday = Days::new(u64::from(today.weekday().num_days_from_monday()));
            let first = today
                .checked_sub_days(monday)
                .ok_or(ErrorKind::InvalidInput)?;
            Some((first, first.checked_sub_days(Days::new(7))))
        }
        "thismonth" | "lastmonth" | "thisquarter" | "lastquarter" | "thisyear" | "lastyear" => {
            let months = if value.ends_with("year") {
                12
            } else if value.ends_with("quarter") {
                3
            } else {
                1
            };
            let start_month = today.month0() / months * months + 1;
            let first = NaiveDate::from_ymd_opt(today.year(), start_month, 1)
                .ok_or(ErrorKind::InvalidInput)?;
            Some((first, first.checked_sub_months(Months::new(months))))
        }
        _ => None,
    };
    if let Some((first, previous)) = period {
        let (low, high) = if value.starts_with("last") {
            (previous, first.pred_opt())
        } else {
            (Some(first), Some(today))
        };
        return Ok(Bounds {
            low: Some(low.ok_or(ErrorKind::InvalidInput)?),
            high: Some(high.ok_or(ErrorKind::InvalidInput)?),
        });
    }
    if let Some(days) = value.strip_prefix("last").and_then(|v| v.strip_suffix('d')) {
        let n = days.parse::<u32>().map_err(|_| ErrorKind::InvalidInput)?;
        if !(1..=36500).contains(&n) || !days.bytes().all(|b| b.is_ascii_digit()) {
            return Err(ErrorKind::InvalidInput.into());
        }
        let first = today
            .checked_sub_days(chrono::Days::new(u64::from(n - 1)))
            .ok_or(ErrorKind::InvalidInput)?;
        return Ok(Bounds {
            low: Some(first),
            high: Some(today),
        });
    }
    Bounds::parse(value, |token| match token {
        "today" => Ok(today),
        "yesterday" => today
            .pred_opt()
            .ok_or_else(|| ErrorKind::InvalidInput.into()),
        _ => parse_day(token),
    })
}

impl Bounds<NaiveDate> {
    pub fn contains_local_timestamp(&self, seconds: i64) -> bool {
        DateTime::from_timestamp(seconds, 0)
            .is_some_and(|time| self.contains(time.with_timezone(&Local).date_naive()))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn exact_byte_ranges() -> io::Result<()> {
        let range = size_bounds("1.5KiB..2KB")?;
        assert!(!range.contains(1535) && range.contains(1536));
        assert!(range.contains(2000) && !range.contains(2001));
        assert!(size_bounds(">0")?.contains(u64::MAX));
        assert!(size_bounds("<1")?.contains(0));
        assert!(size_bounds("0.0000000000009094947017729282379150390625TiB")?.contains(1));
        assert!(size_bounds("=9007199254740993")?.contains(9007199254740993));
        for bad in [
            "",
            "..",
            "2..1",
            "1..2..3",
            "1.1B",
            "0.1KiB",
            "1Z",
            "<0",
            ">18446744073709551615",
            "18446744073709551616",
        ] {
            assert!(size_bounds(bad).is_err(), "{bad}");
        }
        Ok(())
    }
}
