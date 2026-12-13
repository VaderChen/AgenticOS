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
];

pub(super) fn convert(value: f64, from: &str, to: &str) -> Number {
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
