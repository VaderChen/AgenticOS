use super::Metric;
use anyhow::{Context, Result};
use std::collections::BTreeMap;
use std::{fs, path::Path, time::Duration};

fn read(path: impl AsRef<Path>) -> Option<String> {
    fs::read_to_string(path).ok().map(|s| s.trim().into())
}
fn scalar(path: impl AsRef<Path>) -> Option<f64> {
    read(path)?
        .split_whitespace()
        .next()?
        .trim_end_matches('%')
        .parse()
        .ok()
}
fn entries(path: impl AsRef<Path>) -> Vec<std::path::PathBuf> {
    let mut out: Vec<_> = fs::read_dir(path)
        .into_iter()
        .flatten()
        .filter_map(|e| e.ok().map(|e| e.path()))
        .collect();
    out.sort();
    out
}
fn cpu(raw: &str) -> Option<(u64, u64)> {
    let mut fields = raw.lines().next()?.split_whitespace();
    if fields.next()? != "cpu" {
        return None;
    }
    let values: Vec<u64> = fields
        .take(8)
        .map(str::parse)
        .collect::<Result<_, _>>()
        .ok()?;
    Some((
        values.iter().sum(),
        values.get(3)? + values.get(4).copied().unwrap_or(0),
    ))
}
fn memory(raw: &str) -> Option<(u64, u64)> {
    let fields: BTreeMap<_, u64> = raw
        .lines()
        .filter_map(|s| {
            let (k, v) = s.split_once(':')?;
            Some((k, v.split_whitespace().next()?.parse().ok()?))
        })
        .collect();
    let total = *fields.get("MemTotal")?;
    if total == 0 {
        return None;
    }
    let available = fields.get("MemAvailable").copied().unwrap_or_else(|| {
        ["MemFree", "Buffers", "Cached", "SReclaimable"]
            .iter()
            .filter_map(|k| fields.get(k))
            .sum::<u64>()
            .saturating_sub(*fields.get("Shmem").unwrap_or(&0))
    });
    Some((total, total.saturating_sub(available)))
}
#[derive(Default)]
pub struct Sampler {
    last: Option<(u64, u64)>,
}
impl Sampler {
    pub fn sample(&mut self) -> Result<Vec<Metric>> {
        let raw = fs::read_to_string("/proc/stat").context("無法讀取 CPU 計數器")?;
        let current = cpu(&raw).context("CPU 計數器無效")?;
        let mut rows = vec![];
        if let Some((total, idle)) = self.last {
            let dt = current.0.saturating_sub(total);
            if dt > 0 {
                rows.push(Metric::number(
                    "cpu",
                    "CPU",
                    100.0 * dt.saturating_sub(current.1.saturating_sub(idle)) as f64 / dt as f64,
                    "%",
                ));
            }
        }
        self.last = Some(current);
        if let Some((total, used)) = read("/proc/meminfo").and_then(|s| memory(&s)) {
            rows.push(Metric::number(
                "memory",
                "RAM",
                100.0 * used as f64 / total as f64,
                "%",
            ));
            rows.push(Metric::number(
                "memory_used",
                "RAM used",
                used as f64 / 1024.0,
                "MiB",
            ));
            rows.push(Metric::number(
                "memory_total",
                "RAM total",
                total as f64 / 1024.0,
                "MiB",
            ));
        }
        if let Some(khz) = scalar("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq") {
            rows.push(Metric::number("cpu_freq", "CPU 0", khz / 1000.0, "MHz"));
        }
        for (i, path) in entries("/sys/class/kgsl")
            .into_iter()
            .filter(|p| p.join("gpubusy").exists() || p.join("gpuclk").exists())
            .enumerate()
        {
            let name = read(path.join("gpu_model")).unwrap_or_else(|| "GPU".into());
            let usage = scalar(path.join("gpu_busy_percentage")).or_else(|| {
                let s = read(path.join("gpubusy"))?;
                let mut numbers = s.split_whitespace().filter_map(|n| n.parse::<f64>().ok());
                let busy = numbers.next()?;
                let total = numbers.next()?;
                (total > 0.0).then_some(100.0 * busy / total)
            });
            push_gpu(
                &mut rows,
                i,
                &name,
                usage,
                scalar(path.join("gpuclk")).map(|hz| hz / 1e6),
            );
        }
        for (i, path) in entries("/sys/class/drm")
            .into_iter()
            .filter(|p| {
                p.file_name()
                    .and_then(|n| n.to_str())
                    .and_then(|n| n.strip_prefix("card"))
                    .is_some_and(|n| !n.is_empty() && n.bytes().all(|v| v.is_ascii_digit()))
            })
            .enumerate()
        {
            let dev = path.join("device");
            let name = fs::read_link(dev.join("driver"))
                .ok()
                .and_then(|p| p.file_name().map(|n| n.to_string_lossy().into_owned()))
                .unwrap_or_else(|| "DRM GPU".into());
            let mhz = scalar(path.join("gt_cur_freq_mhz"))
                .or_else(|| scalar(path.join("gt/gt0/rps_cur_freq_mhz")));
            push_gpu(
                &mut rows,
                i,
                &name,
                scalar(dev.join("gpu_busy_percent")),
                mhz,
            );
        }
        for dir in entries("/sys/class/thermal").into_iter().filter(|p| {
            p.file_name()
                .is_some_and(|n| n.to_string_lossy().starts_with("thermal_zone"))
        }) {
            if let (Some(name), Some(v)) = (read(dir.join("type")), scalar(dir.join("temp")))
                && (-40000.0..=160000.0).contains(&v)
            {
                // 舊版板級驅動可能混用度、十分之一度與毫度，且未標示單位。
                let legacy = std::sync::OnceLock::get_or_init(&LEGACY_THERMAL, || {
                    read("/proc/sys/kernel/osrelease")
                        .and_then(|s| s.split('.').next()?.parse::<u32>().ok())
                        .is_some_and(|major| major < 4)
                });
                rows.push(thermal_metric(&name, v, *legacy));
            }
        }
        Ok(rows)
    }
    pub fn initial(&mut self) -> Result<Vec<Metric>> {
        self.sample()?;
        std::thread::sleep(Duration::from_millis(200));
        self.sample()
    }
}
static LEGACY_THERMAL: std::sync::OnceLock<bool> = std::sync::OnceLock::new();
fn thermal_metric(name: &str, value: f64, legacy: bool) -> Metric {
    if legacy && value.abs() < 1000.0 {
        Metric::text("thermal_raw", name, &format!("{value:.0}"), "raw")
    } else {
        Metric::number("temperature", name, value / 1000.0, "°C")
    }
}
fn push_gpu(rows: &mut Vec<Metric>, i: usize, name: &str, percent: Option<f64>, mhz: Option<f64>) {
    let key = if !rows.iter().any(|r| r.key == "gpu") {
        "gpu".into()
    } else {
        format!("gpu_{i}_{}", rows.len())
    };
    if let Some(v) = percent.filter(|n| (0.0..=100.0).contains(n)) {
        rows.push(Metric::number(&key, name, v, "%"));
    }
    if let Some(v) = mhz.filter(|n| *n > 0.0) {
        rows.push(Metric::number("gpu_freq", name, v, "MHz"));
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn linux_counters() {
        assert_eq!(thermal_metric("on-board", 322.0, true).unit, "raw");
        assert_eq!(thermal_metric("on-board", 27500.0, true).value, "27.5");
        assert_eq!(thermal_metric("on-board", 300.0, false).value, "0.3");
        assert_eq!(cpu("cpu  17 2 10 80 4 3 2 1 7 1"), Some((119, 84)));
        assert_eq!(
            memory("MemTotal: 1000 kB\nMemFree: 12 kB\nMemAvailable: 300 kB"),
            Some((1000, 700))
        );
        assert_eq!(
            memory(
                "MemTotal: 1000 kB\nMemFree: 40 kB\nBuffers: 10 kB\nCached: 80 kB\nShmem: 10 kB"
            ),
            Some((1000, 880))
        );
    }
}
