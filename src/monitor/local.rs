use super::Metric;
use anyhow::{Context, Result};
use std::{
    collections::BTreeMap,
    fs,
    io::{BufRead, BufReader, Read},
    os::unix::fs::DirEntryExt,
    path::{Path, PathBuf},
    time::{Duration, Instant},
};

fn read(path: impl AsRef<Path>) -> Option<String> {
    fs::read_to_string(path).ok().map(|s| s.trim().into())
}
pub fn system_pressure() -> Result<String> {
    pressure_at(Path::new("/proc/pressure"))
}
fn pressure_at(root: &Path) -> Result<String> {
    use std::fmt::Write;
    let mut report = String::new();
    for resource in ["cpu", "memory", "io"] {
        let data = match fs::read_to_string(root.join(resource)) {
            Ok(data) => data,
            Err(e)
                if e.kind() == std::io::ErrorKind::NotFound
                    || e.raw_os_error() == Some(libc::EOPNOTSUPP) =>
            {
                continue;
            }
            Err(e) => return Err(e).with_context(|| format!("無法讀取 {resource} 資源壓力")),
        };
        for line in data.lines().filter(|s| !s.is_empty()) {
            writeln!(report, "{resource} {line}")?;
        }
    }
    anyhow::ensure!(!report.is_empty(), "目前核心未提供資源壓力資訊（PSI）");
    Ok(report)
}
fn scalar(path: impl AsRef<Path>) -> Option<f64> {
    fn parse(text: &str) -> Option<f64> {
        text.split_whitespace()
            .next()?
            .trim_end_matches('%')
            .parse()
            .ok()
    }
    let mut file = fs::File::open(path).ok()?;
    let mut bytes = [0; 128];
    let n = loop {
        match file.read(&mut bytes) {
            Err(e) if e.kind() == std::io::ErrorKind::Interrupted => continue,
            res => break res.ok()?,
        }
    };
    if bytes[..n].contains(&b'\n') {
        return parse(std::str::from_utf8(&bytes[..n]).ok()?);
    }
    // 遇到短讀或較長的屬性時，從目前位置繼續取得完整數值。
    let mut all = Vec::from(&bytes[..n]);
    file.read_to_end(&mut all).ok()?;
    parse(std::str::from_utf8(&all).ok()?)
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
    let mut total: u64 = 0;
    let mut idle = None;
    for (i, field) in fields.take(8).enumerate() {
        let value: u64 = field.parse().ok()?;
        total = total.checked_add(value)?;
        match i {
            3 => idle = Some(value),
            4 => idle = Some(idle?.checked_add(value)?),
            _ => {}
        }
    }
    Some((total, idle?))
}
fn memory(raw: &str) -> Option<(u64, u64)> {
    let (mut total, mut available) = (0u64, None);
    let (mut reclaimable, mut shared) = (0u64, 0u64);
    for line in raw.lines() {
        let Some((key, value)) = line.split_once(':') else {
            continue;
        };
        let number = || value.split_whitespace().next()?.parse::<u64>().ok();
        match key {
            "MemTotal" => total = number()?,
            "MemAvailable" => available = number(),
            "MemFree" | "Buffers" | "Cached" | "SReclaimable" => {
                reclaimable = reclaimable.saturating_add(number().unwrap_or(0));
            }
            "Shmem" => shared = number().unwrap_or(0),
            _ => {}
        }
        if total > 0
            && let Some(available) = available
        {
            return Some((total, total.saturating_sub(available)));
        }
    }
    if total == 0 {
        return None;
    }
    let available = reclaimable.saturating_sub(shared);
    Some((total, total.saturating_sub(available)))
}
#[derive(Default)]
pub struct Sampler {
    last: Option<(u64, u64)>,
    zones: ThermalZones,
}

#[derive(Default)]
struct ThermalZones {
    by_path: BTreeMap<PathBuf, Zone>,
    refresh_at: Option<Instant>,
}
#[derive(Default)]
struct Zone {
    inode: u64,
    name: Option<String>,
    present: bool,
}
impl ThermalZones {
    fn visit(&mut self, root: &Path, now: Instant, legacy: bool, rows: &mut super::MetricRows<'_>) {
        let refresh = self.refresh_at.is_none_or(|at| now >= at);
        if refresh {
            self.refresh_at = Some(now + Duration::from_secs(30));
        }
        let Ok(entries) = fs::read_dir(root) else {
            self.by_path.clear();
            return;
        };
        for entry in entries.flatten() {
            if !entry
                .file_name()
                .as_encoded_bytes()
                .starts_with(b"thermal_zone")
            {
                continue;
            }
            let zone = self.by_path.entry(entry.path()).or_default();
            if refresh || zone.inode != entry.ino() {
                zone.name = None;
                zone.inode = entry.ino();
            }
            zone.present = true;
        }
        self.by_path
            .retain(|_, zone| std::mem::take(&mut zone.present));
        for (path, zone) in &mut self.by_path {
            if zone.name.is_none() {
                zone.name = read(path.join("type"));
            }
            if let Some(name) = &zone.name
                && let Some(v) = scalar(path.join("temp"))
                && (-40000.0..=160000.0).contains(&v)
            {
                rows.push(thermal_metric(name, v, legacy));
            }
        }
    }
}
impl Sampler {
    pub fn sample(&mut self) -> Result<Vec<Metric>> {
        self.visit(&mut |_, _| {})
    }
    pub fn visit(&mut self, on_row: &mut dyn FnMut(usize, &Metric)) -> Result<Vec<Metric>> {
        let mut rows = super::MetricRows::new(on_row);
        if let Some(metric) = self.cpu_sample()? {
            rows.push(metric);
        }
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
        self.visit_sensors(&mut rows);
        Ok(rows.values)
    }
    pub fn sensors(&mut self) -> Vec<Metric> {
        let mut ignore = |_: usize, _: &Metric| {};
        let mut rows = super::MetricRows::new(&mut ignore);
        self.visit_sensors(&mut rows);
        rows.values
    }
    fn visit_sensors(&mut self, rows: &mut super::MetricRows<'_>) {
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
                rows,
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
            push_gpu(rows, i, &name, scalar(dev.join("gpu_busy_percent")), mhz);
        }
        let legacy = LEGACY_THERMAL.get_or_init(|| {
            read("/proc/sys/kernel/osrelease")
                .and_then(|s| s.split('.').next()?.parse::<u32>().ok())
                .is_some_and(|major| major < 4)
        });
        self.zones.visit(
            Path::new("/sys/class/thermal"),
            Instant::now(),
            *legacy,
            rows,
        );
    }
    fn cpu_sample(&mut self) -> Result<Option<Metric>> {
        let file = fs::File::open("/proc/stat").context("無法開啟 CPU 計數器")?;
        let mut input = String::new();
        BufReader::with_capacity(512, file)
            .read_line(&mut input)
            .context("無法讀取 CPU 計數器")?;
        let current = cpu(&input).context("CPU 計數器無效")?;
        let Some((total, idle)) = self.last.replace(current) else {
            return Ok(None);
        };
        let dt = current.0.saturating_sub(total);
        Ok((dt > 0).then(|| {
            Metric::number(
                "cpu",
                "CPU",
                100.0 * dt.saturating_sub(current.1.saturating_sub(idle)) as f64 / dt as f64,
                "%",
            )
        }))
    }
    pub fn initial_visit(&mut self, on_row: &mut dyn FnMut(usize, &Metric)) -> Result<Vec<Metric>> {
        let start = std::time::Instant::now();
        let mut rows = self.visit(on_row)?;
        std::thread::sleep(Duration::from_millis(200).saturating_sub(start.elapsed()));
        if let Some(metric) = self.cpu_sample()? {
            on_row(rows.len(), &metric);
            rows.push(metric);
        }
        Ok(rows)
    }
    pub fn initial(&mut self) -> Result<Vec<Metric>> {
        // 先取得 CPU 差值的起點，其他感測器只需在輸出結果時讀一次。
        self.cpu_sample()?;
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
fn push_gpu(
    rows: &mut super::MetricRows<'_>,
    i: usize,
    name: &str,
    percent: Option<f64>,
    mhz: Option<f64>,
) {
    let key = if !rows.values.iter().any(|r| r.key == "gpu") {
        "gpu".into()
    } else {
        format!("gpu_{i}_{}", rows.values.len())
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
    fn live_thermal_topology_and_units() -> Result<()> {
        let root = tempfile::tempdir()?;
        let path = root.path().join("thermal_zone0");
        fs::create_dir(&path)?;
        fs::write(path.join("type"), "CPU\n")?;
        fs::write(path.join("temp"), "40000\n")?;
        let mut zones = ThermalZones::default();
        let mut sample = |t, legacy| {
            let mut ignore = |_: usize, _: &Metric| {};
            let mut rows = super::super::MetricRows::new(&mut ignore);
            zones.visit(root.path(), t, legacy, &mut rows);
            rows.values
                .into_iter()
                .map(|m| (m.label, m.value, m.unit))
                .collect::<Vec<_>>()
        };
        let t = Instant::now();
        assert_eq!(
            sample(t, false),
            [("CPU".into(), "40.0".into(), "°C".into())]
        );
        fs::write(path.join("temp"), "42100")?;
        assert_eq!(sample(t, false)[0].1, "42.1");
        fs::rename(&path, root.path().join("detached"))?;
        assert!(sample(t, false).is_empty());
        fs::create_dir(&path)?;
        fs::write(path.join("temp"), "-5\n")?;
        assert!(sample(t, true).is_empty());
        fs::write(path.join("type"), "battery\n")?;
        assert_eq!(
            sample(t, true),
            [("battery".into(), "-5".into(), "raw".into())]
        );
        fs::rename(&path, root.path().join("old-battery"))?;
        fs::rename(root.path().join("detached"), &path)?;
        assert_eq!(sample(t, false)[0].0, "CPU");
        fs::write(path.join("type"), "package")?;
        assert_eq!(sample(t + Duration::from_secs(31), false)[0].0, "package");
        Ok(())
    }
    #[test]
    fn pressure_preserves_available_kernel_counters() -> Result<()> {
        let root = tempfile::tempdir()?;
        assert!(pressure_at(root.path()).is_err());
        let some = "some avg10=0.01 avg60=0.02 avg300=0.03 total=4294967297";
        let full = "full avg10=0.00 avg60=0.00 avg300=0.00 total=0";
        fs::write(root.path().join("cpu"), format!("{some}\n"))?;
        fs::write(root.path().join("io"), format!("{some}\n{full}\n"))?;
        assert_eq!(
            pressure_at(root.path())?,
            format!("cpu {some}\nio {some}\nio {full}\n")
        );
        Ok(())
    }
    #[test]
    fn linux_counters() {
        assert_eq!(thermal_metric("on-board", 322.0, true).unit, "raw");
        assert_eq!(thermal_metric("on-board", 27500.0, true).value, "27.5");
        assert_eq!(thermal_metric("on-board", 300.0, false).value, "0.3");
        assert_eq!(cpu("cpu  17 2 10 80 4 3 2 1 7 1"), Some((119, 84)));
        assert_eq!(cpu("cpu 1 2 3 4\ncpu0 200 2 3 4"), Some((10, 4)));
        assert_eq!(cpu("cpu 1 2 3"), None);
        assert_eq!(cpu("cpu 18446744073709551615 1 0 0"), None);
        assert_eq!(
            memory("MemAvailable: 0 kB\nMemFree: 50 kB\nMemTotal: 100 kB"),
            Some((100, 100))
        );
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
