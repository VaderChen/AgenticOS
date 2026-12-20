//! 檔案搜尋與容量報表共用的含端點範圍和精確位元組換算。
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
