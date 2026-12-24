//! 沿用單位換算的比例，從兩項已知資料推算其餘一項。
use super::{Error, Number, finite, units::convert};
use serde_json::{Value, json};

fn positive(raw: &str) -> Number {
    let value = finite(raw.trim().parse().map_err(|_| Error::Syntax)?)?;
    if value <= 0.0 {
        Err(Error::Domain)
    } else {
        Ok(value)
    }
}

pub(crate) fn estimate(
    a: &str,
    a_unit: &str,
    b: &str,
    b_unit: &str,
    percent: &str,
) -> Result<Value, Error> {
    let percent = positive(percent)?;
    if percent > 100.0 {
        return Err(Error::Domain);
    }
    let efficiency = percent / 100.0;
    let mut known = [None; 3];
    for (raw, unit) in [(a, a_unit), (b, b_unit)] {
        let value = positive(raw)?;
        let mut matched = false;
        for (slot, base) in known.iter_mut().zip(["bit", "bps", "s"]) {
            match convert(value, unit.trim(), base) {
                Err(Error::Unit) => continue,
                Err(e) => return Err(e),
                Ok(n) if n > 0.0 && slot.is_none() => {
                    *slot = Some(n);
                    matched = true;
                    break;
                }
                _ => return Err(Error::Domain),
            }
        }
        if !matched {
            return Err(Error::Unit);
        }
    }
    let (bits, rate, seconds, solved) = match known {
        [Some(bits), Some(rate), None] => (bits, rate, bits / (rate * efficiency), "duration"),
        [Some(bits), None, Some(s)] => (bits, bits / s / efficiency, s, "rate"),
        [None, Some(rate), Some(s)] => (rate * efficiency * s, rate, s, "size"),
        _ => return Err(Error::Unit),
    };
    let bytes = bits / 8.0;
    let effective = rate * efficiency;
    if [bits, bytes, rate, seconds, effective]
        .iter()
        .any(|v| !v.is_finite() || *v <= 0.0)
    {
        return Err(Error::Range);
    }
    Ok(json!({
        "solved": solved, "bytes": bytes, "seconds": seconds,
        "rate_bps": rate, "effective_bps": effective, "efficiency_percent": percent,
    }))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn solves_all_pairs() -> Result<(), Error> {
        for (a, b, solved) in [
            (("1", "GiB"), ("16", "MiB/s"), "duration"),
            (("128", "s"), ("1", "GiB"), "rate"),
            (("16", "MiB/s"), ("128", "s"), "size"),
        ] {
            let result = estimate(a.0, a.1, b.0, b.1, "50")?;
            assert_eq!(result["solved"], solved);
            assert_eq!(result["bytes"], 1073741824.0);
            assert_eq!(result["seconds"], 128.0);
            assert_eq!(result["effective_bps"], 67108864.0);
            assert_eq!(result["rate_bps"], 134217728.0);
            assert_eq!(estimate(b.0, b.1, a.0, a.1, "50")?, result);
        }
        assert_eq!(estimate("1", "GB", "100", "Mbps", "80")?["seconds"], 100.0);
        Ok(())
    }

    #[test]
    fn rejects_ambiguous_and_invalid_values() {
        for unit in ["GB", "bit", "MBps", "kg", "K", ""] {
            assert!(estimate("1", "MB", "2", unit, "100").is_err());
        }
        for n in ["0", "-1", "NaN", "inf", "1e-400", ""] {
            assert!(estimate(n, "GiB", "2", "h", "80").is_err());
            assert!(estimate("1", "GB", "2", "h", n).is_err());
        }
        assert!(estimate("1", "GB", "2", "h", "101").is_err());
        assert!(estimate("1e308", "TB", "1", "s", "100").is_err());
    }
}
