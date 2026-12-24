//! 單位名稱區分大小寫。每組以同一基準表示比例，溫度另處理零點。
use super::{Error, Number, finite};

pub(crate) const GROUPS: &[&[(&str, f64)]] = &[
    &[
        ("mm", 0.001),
        ("cm", 0.01),
        ("m", 1.),
        ("km", 1000.),
        ("in", 0.0254),
        ("ft", 0.3048),
        ("yd", 0.9144),
        ("mi", 1609.344),
        ("pt", 0.0254 / 72.),
        ("pc", 0.0254 / 6.),
        ("csspx", 0.0254 / 96.),
    ],
    &[
        ("mg", 0.000001),
        ("g", 0.001),
        ("kg", 1.),
        ("oz", 0.028349523125),
        ("lb", 0.45359237),
    ],
    &[
        ("mL", 0.001),
        ("L", 1.),
        ("m3", 1000.),
        ("galUS", 3.785411784),
        ("tsp5", 0.005),
        ("tbsp15", 0.015),
        ("cup180", 0.18),
        ("cup200", 0.2),
        ("cup240", 0.24),
        ("cup250", 0.25),
        ("cupUS", 3.785411784 / 16.),
        ("flozUS", 3.785411784 / 128.),
    ],
    &[
        ("ms", 0.001),
        ("s", 1.),
        ("min", 60.),
        ("h", 3600.),
        ("d", 86400.),
    ],
    &[
        ("bit", 0.125),
        ("B", 1.),
        ("KB", 1e3),
        ("MB", 1e6),
        ("GB", 1e9),
        ("TB", 1e12),
        ("KiB", 1024.),
        ("MiB", 1048576.),
        ("GiB", 1073741824.),
        ("TiB", 1099511627776.),
    ],
    &[
        ("m2", 1.),
        ("km2", 1e6),
        ("ha", 1e4),
        ("ft2", 0.09290304),
        ("acre", 4046.8564224),
    ],
    &[("mps", 1.), ("kmh", 1. / 3.6), ("mph", 0.44704)],
    &[
        ("bps", 1.0),
        ("kbps", 1000.0),
        ("Mbps", 1000000.0),
        ("Gbps", 1000000000.0),
        ("Tbps", 1000000000000.0),
        ("B/s", 8.0),
        ("KB/s", 8000.0),
        ("MB/s", 8000000.0),
        ("GB/s", 8000000000.0),
        ("KiB/s", 8192.0),
        ("MiB/s", 8388608.0),
        ("GiB/s", 8589934592.0),
    ],
    &[
        ("Hz", 1.0),
        ("kHz", 1000.0),
        ("MHz", 1000000.0),
        ("GHz", 1000000000.0),
        ("THz", 1000000000000.0),
    ],
    &[
        ("mW", 0.001),
        ("W", 1.0),
        ("kW", 1000.0),
        ("MW", 1000000.0),
        ("GW", 1000000000.0),
    ],
    &[
        ("J", 1.0),
        ("kJ", 1000.0),
        ("MJ", 1000000.0),
        ("Wh", 3600.0),
        ("kWh", 3600000.0),
        ("MWh", 3600000000.0),
    ],
    &[
        ("Pa", 1.0),
        ("hPa", 100.0),
        ("kPa", 1000.0),
        ("MPa", 1000000.0),
        ("mbar", 100.0),
        ("bar", 100000.0),
        ("atm", 101325.0),
    ],
    &[
        ("deg", 1.),
        ("rad", 180. / std::f64::consts::PI),
        ("turn", 360.),
        ("grad", 0.9),
        ("arcmin", 1. / 60.),
        ("arcsec", 1. / 3600.),
    ],
];

// 同組以每公升或每度電可行駛的公里數為基準。第三欄標記單位是否為用量除以距離。
pub(crate) const ECONOMY: &[&[(&str, f64, bool)]] = &[
    &[
        ("km/L", 1., false),
        ("L/100km", 100., true),
        ("mpgUS", 1.609344 / 3.785411784, false),
        ("mpgUK", 1.609344 / 4.54609, false),
    ],
    &[
        ("km/kWh", 1., false),
        ("kWh/100km", 100., true),
        ("Wh/km", 1000., true),
        ("mi/kWh", 1.609344, false),
    ],
];

pub(super) fn convert(value: f64, from: &str, to: &str) -> Number {
    for group in ECONOMY {
        let lookup = |name: &str| group.iter().find(|item| item.0 == name);
        if let Some(&(_, a, inverse)) = lookup(from) {
            let &(_, b, target_inverse) = lookup(to).ok_or(Error::Unit)?;
            if value < 0. {
                return Err(Error::Domain);
            }
            let ratio = if target_inverse { b / a } else { a / b };
            return if inverse == target_inverse {
                finite(value * ratio)
            } else if value == 0. {
                Err(Error::DivisionByZero)
            } else {
                finite(ratio / value)
            };
        }
    }
    for group in GROUPS {
        let scale = |name: &str| group.iter().find(|item| item.0 == name).map(|item| item.1);
        if let Some(a) = scale(from) {
            let b = scale(to).ok_or(Error::Unit)?;
            return finite(value * (a / b));
        }
    }
    let celsius = match from {
        "C" => value,
        "F" => (value - 32.) / 1.8,
        "K" => value - 273.15,
        _ => return Err(Error::Unit),
    };
    if from == to {
        return Ok(value);
    }
    finite(match to {
        "C" => celsius,
        "F" => celsius * 1.8 + 32.,
        "K" => celsius + 273.15,
        _ => return Err(Error::Unit),
    })
}

/// 沿用單一換算的定義，個別無法表示的結果不影響同組其他單位。
pub(crate) fn convert_all(input: &str, from: &str) -> Result<serde_json::Value, Error> {
    let value = finite(input.trim().parse().map_err(|_| Error::Syntax)?)?;
    let from = from.trim();
    convert(value, from, from)?;
    let targets: Vec<_> = if let Some(group) = GROUPS.iter().find(|g| g.iter().any(|u| u.0 == from)) {
        group.iter().map(|u| u.0).collect()
    } else if let Some(group) = ECONOMY.iter().find(|g| g.iter().any(|u| u.0 == from)) {
        group.iter().map(|u| u.0).collect()
    } else {
        vec!["C", "F", "K"]
    };
    let results: Vec<_> = targets.into_iter().map(|unit| {
        serde_json::json!({"unit":unit, "value":convert(value, from, unit).ok()})
    }).collect();
    Ok(serde_json::json!({"from":from, "value":value, "results":results}))
}
