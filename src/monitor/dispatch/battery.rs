//! 只在系統電池放電時提供調度依據。未知電量不能當作 0%。
use super::super::pressure::small_file;
use std::{
    fs,
    path::Path,
    time::{Duration, Instant},
};

fn sample(root: &Path) -> Option<u8> {
    let mut discharging = false;
    let mut count = 0;
    let mut last = 0;
    let mut energy = 0u128;
    let mut full = 0u128;
    let mut weighted = true;
    for (i, entry) in fs::read_dir(root).ok()?.enumerate() {
        // 裝置數異常時不使用不完整的供電狀態。
        if i >= 64 {
            return None;
        }
        let path = entry.ok()?.path();
        let read = |name: &str| small_file(&path.join(name)).map(|v| v.trim().to_owned());
        if read("scope").as_deref() == Some("Device") {
            continue;
        }
        if read("type")? != "Battery" {
            if read("online").as_deref() == Some("1") {
                return None;
            }
            continue;
        }
        if read("present").as_deref() == Some("0") {
            continue;
        }
        match read("status")?.as_str() {
            "Discharging" => discharging = true,
            "Full" | "Not charging" => (),
            _ => return None,
        }
        let amount = |name| read(name)?.parse::<u64>().ok().map(u128::from);
        let pair = amount("energy_now")
            .zip(amount("energy_full"))
            .filter(|&(now, max)| max > 0 && now <= max);
        if let Some((now, max)) = pair {
            energy += now;
            full += max;
        } else {
            weighted = false;
        }
        last = read("capacity")
            .and_then(|s| s.parse::<u8>().ok())
            .filter(|&n| n <= 100)
            .or_else(|| pair.map(|(n, d)| (100 * n / d) as u8))?;
        count += 1;
    }
    if !discharging {
        return None;
    }
    // 多電池以實際能量加權，不混用不同電壓下的電荷量或直接平均百分比。
    if count == 1 {
        Some(last)
    } else if weighted {
        Some((100 * energy / full) as u8)
    } else {
        None
    }
}

#[cfg(target_os = "linux")]
pub(super) fn current() -> Option<u8> {
    use std::sync::Mutex;
    static CACHE: Mutex<Option<(Instant, Option<u8>)>> = Mutex::new(None);
    let mut cache = CACHE.lock().ok()?;
    if let Some((when, value)) = *cache
        && when.elapsed() < Duration::from_secs(2)
    {
        return value;
    }
    let value = sample(Path::new("/sys/class/power_supply"));
    *cache = Some((Instant::now(), value));
    value
}
