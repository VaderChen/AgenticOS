//! Linux 熱區的調度建議。只讀取裝置門檻，不變更核心的散熱策略。
use super::super::pressure::small_file;
use std::{
    collections::HashSet,
    fs,
    path::Path,
    time::{Duration, Instant},
};

#[derive(Clone, Copy, serde::Serialize)]
pub(super) struct Reading {
    zone: u32,
    trip: u32,
    kind: &'static str,
    temperature_mc: i32,
    threshold_mc: i32,
    hysteresis_mc: i32,
    active: bool,
}

impl Reading {
    pub(super) fn state(self) -> &'static str {
        match (self.active, self.kind) {
            (false, _) => "nominal",
            (true, "passive") => "serious",
            _ => "critical",
        }
    }

    // 先選最嚴重的狀態，再選距門檻最近或超出最多的熱區。相同時依編號決定。
    fn priority(self) -> (bool, bool, i64, u32, u32) {
        (
            self.active,
            self.state() == "critical",
            i64::from(self.temperature_mc) - i64::from(self.threshold_mc),
            u32::MAX - self.zone,
            u32::MAX - self.trip,
        )
    }
}

#[derive(Default)]
struct Cache {
    last: Option<Instant>,
    reading: Option<Reading>,
    active: HashSet<(u32, u32, &'static str, i32)>,
}

fn index(name: &str, prefix: &str) -> Option<u32> {
    let id = name.strip_prefix(prefix)?;
    id.bytes()
        .all(|b| b.is_ascii_digit())
        .then(|| id.parse().ok())?
}

impl Cache {
    fn sample(&mut self, root: &Path, legacy: bool, now: Instant) -> Option<Reading> {
        if self
            .last
            .is_some_and(|t| now.saturating_duration_since(t) < Duration::from_secs(1))
        {
            return self.reading;
        }
        let previous = std::mem::take(&mut self.active);
        self.last = Some(now);
        self.reading = None;
        for zone in fs::read_dir(root).ok()?.flatten() {
            let Some(id) = index(&zone.file_name().to_string_lossy(), "thermal_zone") else {
                continue;
            };
            let path = zone.path();
            match small_file(&path.join("mode")) {
                Some(mode) if mode.trim() != "enabled" => continue,
                None if !matches!(path.join("mode").try_exists(), Ok(false)) => continue,
                _ => {}
            }
            let number = |file: &str| small_file(&path.join(file))?.trim().parse::<i32>().ok();
            let Some(temp) = number("temp") else { continue };
            if temp < -273_150 || (legacy && temp.unsigned_abs() < 1000) {
                continue;
            }
            let Ok(entries) = fs::read_dir(&path) else {
                continue;
            };
            for entry in entries.flatten() {
                let Some(trip) = entry
                    .file_name()
                    .to_string_lossy()
                    .strip_suffix("_type")
                    .and_then(|name| index(name, "trip_point_"))
                else {
                    continue;
                };
                let Some(raw) = small_file(&entry.path()) else {
                    continue;
                };
                let kind = match raw.trim() {
                    "passive" => "passive",
                    "hot" => "hot",
                    "critical" => "critical",
                    _ => continue,
                };
                let Some(limit) = number(&format!("trip_point_{trip}_temp")) else {
                    continue;
                };
                if limit <= 0 || (legacy && limit < 1000) {
                    continue;
                }
                let hysteresis = number(&format!("trip_point_{trip}_hyst"))
                    .filter(|v| (0..limit).contains(v))
                    .unwrap_or(0);
                let key = (id, trip, kind, limit);
                let active =
                    temp >= limit || (previous.contains(&key) && temp >= limit - hysteresis);
                if active {
                    self.active.insert(key);
                }
                let next = Reading {
                    zone: id,
                    trip,
                    kind,
                    temperature_mc: temp,
                    threshold_mc: limit,
                    hysteresis_mc: hysteresis,
                    active,
                };
                if self
                    .reading
                    .is_none_or(|old| next.priority() > old.priority())
                {
                    self.reading = Some(next);
                }
            }
        }
        self.reading
    }
}

#[cfg(target_os = "linux")]
pub(super) fn current() -> Option<Reading> {
    use std::sync::{LazyLock, Mutex};
    static CACHE: LazyLock<Mutex<Cache>> = LazyLock::new(Mutex::default);
    CACHE.lock().ok()?.sample(
        Path::new("/sys/class/thermal"),
        super::super::local::legacy_thermal_units(),
        Instant::now(),
    )
}

#[cfg(test)]
mod tests {
    use super::super::{FullWait, GroupSample, Load, Platform, decide, sample_with_affinity};
    use super::*;

    fn zone(root: &Path, id: u32, kind: &str, temp: i32) -> std::io::Result<std::path::PathBuf> {
        let dir = root.join(format!("thermal_zone{id}"));
        fs::create_dir(&dir)?;
        fs::write(dir.join("temp"), temp.to_string())?;
        fs::write(dir.join("trip_point_2_type"), kind)?;
        fs::write(dir.join("trip_point_2_temp"), "80000\n")?;
        fs::write(dir.join("trip_point_2_hyst"), "3000")?;
        Ok(dir)
    }

    #[test]
    fn hot_zone_overrides_passive_then_recovers_without_losing_other_zones() -> std::io::Result<()>
    {
        let dir = tempfile::tempdir()?;
        let root = dir.path();
        let cpu = zone(root, 0, "passive", 80_000)?;
        let gpu = zone(root, 4, "hot", 61_000)?;
        let t = Instant::now();
        let mut cache = Cache::default();
        let mut sample = |sec| {
            cache
                .sample(root, false, t + Duration::from_secs(sec))
                .unwrap()
        };
        let budget = |r: Reading| {
            let raw = sample_with_affinity(
                [None; 3],
                FullWait::default(),
                None,
                GroupSample::default(),
                None,
                Platform {
                    thermal: Some(r),
                    ..Default::default()
                },
            );
            decide(8, 4, raw.load)
        };
        let warm = budget(sample(0));
        assert_eq!(
            (warm.reason, warm.workers, warm.inference.threads),
            ("thermal", 2, Some(4))
        );
        fs::write(gpu.join("temp"), "81000")?;
        assert_eq!(sample(0).zone, 0);
        let critical = budget(sample(1));
        assert_eq!(
            (
                critical.reason,
                critical.workers,
                critical.inference.threads
            ),
            ("thermal", 1, Some(2))
        );
        let json = serde_json::to_value(&critical).unwrap();
        assert_eq!(json["load"]["linux_thermal_trip"]["zone"], 4);
        assert_eq!(json["load"]["host_thermal_state"], "critical");
        fs::write(cpu.join("temp"), "78000")?;
        fs::write(gpu.join("temp"), "77000")?;
        assert_eq!(sample(2).state(), "critical");
        fs::write(gpu.join("temp"), "76999")?;
        assert_eq!(sample(3).state(), "serious");
        fs::write(cpu.join("temp"), "76999")?;
        let cool = budget(sample(4));
        assert_eq!((cool.workers, cool.inference.threads), (4, None));
        assert_eq!(cool.thermal_state(), Some("nominal"));
        let constrained = decide(
            8,
            4,
            Load {
                available_pct: Some(4.),
                ..warm.load
            },
        );
        assert_eq!(constrained.workers, 1);
        Ok(())
    }

    #[test]
    fn malformed_disabled_missing_and_fan_only_zones_do_not_throttle() -> std::io::Result<()> {
        let dir = tempfile::tempdir()?;
        let root = dir.path();
        zone(root, 0, "active", 95_000)?;
        zone(root, 1, "passive", -274_000)?;
        let bad = zone(root, 2, "critical", 98_000)?;
        fs::write(bad.join("trip_point_2_temp"), "0")?;
        let off = zone(root, 3, "critical", 98_000)?;
        fs::write(off.join("mode"), "disabled")?;
        let raw = zone(root, 4, "passive", 90)?;
        fs::write(raw.join("trip_point_2_temp"), "80")?;
        let mut cache = Cache::default();
        let now = Instant::now();
        assert!(cache.sample(root, true, now).is_none());
        fs::write(off.join("mode"), "enabled")?;
        assert_eq!(
            cache
                .sample(root, true, now + Duration::from_secs(1))
                .unwrap()
                .state(),
            "critical"
        );
        fs::remove_file(off.join("temp"))?;
        assert!(
            cache
                .sample(root, true, now + Duration::from_secs(2))
                .is_none()
        );
        Ok(())
    }
}
