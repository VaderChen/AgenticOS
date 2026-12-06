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

#[cfg(any(target_os = "linux", test))]
#[derive(serde::Serialize)]
pub struct RadioBlock {
    pub id: u32,
    pub name: Option<String>,
    #[serde(rename = "type")]
    pub kind: Option<String>,
    pub soft_blocked: Option<bool>,
    pub hard_blocked: Option<bool>,
}

#[cfg(target_os = "linux")]
pub fn radio_blocks() -> Result<Vec<RadioBlock>> {
    radio_blocks_at(Path::new("/sys/class/rfkill"))
}

#[cfg(any(target_os = "linux", test))]
fn radio_blocks_at(root: &Path) -> Result<Vec<RadioBlock>> {
    let entries = fs::read_dir(root).context("無法讀取 Linux 無線電封鎖狀態")?;
    let mut radios = Vec::new();
    for entry in entries {
        let entry = entry?;
        let id = entry
            .file_name()
            .to_str()
            .and_then(|s| s.strip_prefix("rfkill"))
            .and_then(|s| s.parse::<u32>().ok());
        let Some(id) = id else { continue };
        let device = entry.path();
        let name = read(device.join("name"));
        let kind = read(device.join("type"));
        if name.is_none() && kind.is_none() && !device.exists() {
            continue; // USB 裝置可能在掃描期間移除。
        }
        let flag = |name| match read(device.join(name)).as_deref() {
            Some("0") => Some(false),
            Some("1") => Some(true),
            _ => None,
        };
        let (mut soft_blocked, mut hard_blocked) = (flag("soft"), flag("hard"));
        if soft_blocked.is_none() || hard_blocked.is_none() {
            // 舊 state 無法表示硬體與軟體同時封鎖，所以 state=2 的 soft 保持未知。
            match read(device.join("state")).as_deref() {
                Some("0") => {
                    soft_blocked = soft_blocked.or(Some(true));
                    hard_blocked = hard_blocked.or(Some(false));
                }
                Some("1") => {
                    soft_blocked = soft_blocked.or(Some(false));
                    hard_blocked = hard_blocked.or(Some(false));
                }
                Some("2") => hard_blocked = hard_blocked.or(Some(true)),
                _ => {}
            }
        }
        radios.push(RadioBlock {
            id,
            name,
            kind,
            soft_blocked,
            hard_blocked,
        });
    }
    radios.sort_unstable_by_key(|radio| radio.id);
    Ok(radios)
}

#[cfg(test)]
#[test]
fn radio_blocks_keep_both_flags_and_preserve_unknown_legacy_soft_state() -> Result<()> {
    let root = tempfile::tempdir()?;
    for (id, fields) in [
        (
            10,
            [("type", "bluetooth"), ("state", "2"), ("name", "hci0")],
        ),
        (2, [("type", "wlan"), ("hard", "1"), ("soft", "1")]),
        (3, [("type", "wlan"), ("hard", "0"), ("soft", "bad")]),
    ] {
        let device = root.path().join(format!("rfkill{id}"));
        fs::create_dir(&device)?;
        for (key, value) in fields {
            fs::write(device.join(key), format!("{value}\n"))?;
        }
    }
    fs::write(root.path().join("unrelated"), "")?;
    let radios = radio_blocks_at(root.path())?;
    assert_eq!(
        radios.iter().map(|radio| radio.id).collect::<Vec<_>>(),
        [2, 3, 10]
    );
    assert_eq!(radios[0].soft_blocked, Some(true));
    assert_eq!(radios[0].hard_blocked, Some(true));
    assert_eq!(radios[1].soft_blocked, None);
    assert_eq!(radios[1].hard_blocked, Some(false));
    assert_eq!(radios[2].soft_blocked, None);
    assert_eq!(radios[2].hard_blocked, Some(true));
    Ok(())
}

#[cfg(any(target_os = "linux", test))]
#[derive(serde::Serialize)]
pub struct FileHandles {
    pub allocated: u64,
    pub unused: u64,
    pub in_use: u64,
    pub maximum: u64,
}
#[cfg(target_os = "linux")]
pub fn system_file_handles() -> Result<FileHandles> {
    file_handles_at(Path::new("/proc/sys/fs/file-nr"))
}
#[cfg(any(target_os = "linux", test))]
fn file_handles_at(path: &Path) -> Result<FileHandles> {
    let data = fs::read_to_string(path).with_context(|| format!("無法讀取 {}", path.display()))?;
    let mut fields = data.split_ascii_whitespace();
    let mut count = || {
        fields
            .next()
            .context("file-nr 缺少核心檔案表欄位")?
            .parse::<u64>()
            .context("file-nr 計數無效")
    };
    let allocated = count()?;
    let unused = count()?;
    let maximum = count()?;
    let in_use = allocated
        .checked_sub(unused)
        .context("file-nr 未用數超過已配置數")?;
    Ok(FileHandles {
        allocated,
        unused,
        in_use,
        maximum,
    })
}
pub fn system_pressure() -> Result<String> {
    pressure_at(Path::new("/proc"))
}
fn pressure_at(root: &Path) -> Result<String> {
    use std::fmt::Write;
    let mut report = String::new();
    for resource in ["cpu", "memory", "io"] {
        let Ok(data) = fs::read_to_string(root.join("pressure").join(resource)) else {
            continue;
        };
        for line in data.lines().filter(|s| !s.is_empty()) {
            writeln!(report, "{resource} {line}")?;
        }
    }
    let has_psi = !report.is_empty();
    if let Some(data) = read(root.join("loadavg")) {
        let mut fields = data.split_ascii_whitespace();
        if let (Some(one), Some(five), Some(fifteen)) =
            (fields.next(), fields.next(), fields.next())
            && [one, five, fifteen]
                .iter()
                .all(|s| s.parse::<f64>().is_ok_and(|v| v.is_finite() && v >= 0.0))
        {
            writeln!(report, "loadavg 1m={one} 5m={five} 15m={fifteen}")?;
        }
        if let Some((running, total)) = fields.next().and_then(|f| f.split_once('/'))
            && let (Ok(running), Ok(total)) = (running.parse::<u64>(), total.parse::<u64>())
        {
            writeln!(report, "loadavg_tasks runnable={running} total={total}")?;
        }
    }
    if let Ok(file) = fs::File::open(root.join("stat")) {
        let mut input = BufReader::new(file);
        let mut line = Vec::with_capacity(96);
        let (mut running, mut blocked) = (None, None);
        // 大型主機的 intr 行可包含數千個 IRQ，略過長行時不配置整行的記憶體。
        loop {
            line.clear();
            match (&mut input).take(96).read_until(b'\n', &mut line) {
                Ok(0) | Err(_) => break,
                Ok(96) if line.last() != Some(&b'\n') => {
                    if input.skip_until(b'\n').is_err() {
                        break;
                    }
                    continue;
                }
                _ => {}
            }
            let Ok(text) = std::str::from_utf8(&line) else {
                continue;
            };
            let mut fields = text.split_ascii_whitespace();
            let value = match fields.next() {
                Some("procs_running") => &mut running,
                Some("procs_blocked") => &mut blocked,
                _ => continue,
            };
            *value = fields.next().and_then(|n| n.parse::<u64>().ok());
            if running.is_some() && blocked.is_some() {
                break;
            }
        }
        for (key, count) in [("procs_running", running), ("procs_blocked", blocked)] {
            if let Some(count) = count {
                writeln!(report, "{key} {count}")?;
            }
        }
    }
    anyhow::ensure!(!report.is_empty(), "目前無法讀取 PSI 或核心排程負載資料");
    if !has_psi {
        report.push_str("PSI unavailable\n");
    }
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
    let n = read_prefix(&mut file, &mut bytes)?;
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
fn read_prefix(input: &mut impl Read, dst: &mut [u8]) -> Option<usize> {
    loop {
        match input.read(dst) {
            Err(e) if e.kind() == std::io::ErrorKind::Interrupted => continue,
            res => return res.ok(),
        }
    }
}
pub(super) fn memory_fields(raw: &str, complete: bool) -> Option<(u64, u64)> {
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
    if total == 0 || !complete {
        return None;
    }
    let available = reclaimable.saturating_sub(shared);
    Some((total, total.saturating_sub(available)))
}
#[derive(Default)]
pub struct Sampler {
    last: Option<(u64, u64)>,
    zones: ThermalZones,
    full_meminfo: Option<Vec<u8>>,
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
    fn memory(&mut self, mut input: impl Read) -> Option<(u64, u64)> {
        let full = if let Some(full) = &mut self.full_meminfo {
            full.clear();
            full
        } else {
            let mut buf = [0; 128];
            let n = read_prefix(&mut input, &mut buf)?;
            let prefix = &buf[..n];
            // 只解析完整列，避免把跨越邊界的數字當成可用容量。
            if let Some(end) = prefix.iter().rposition(|&b| b == b'\n')
                && let Some(value) = memory_fields(std::str::from_utf8(&prefix[..end]).ok()?, false)
            {
                return Some(value);
            }
            // 舊核心或欄位較晚出現時，保留完整讀取的緩衝區供後續取樣。
            let full = self.full_meminfo.insert(Vec::with_capacity(4096));
            full.extend_from_slice(prefix);
            full
        };
        input.read_to_end(full).ok()?;
        memory_fields(std::str::from_utf8(full).ok()?, true)
    }
    pub fn sample(&mut self) -> Result<Vec<Metric>> {
        self.visit(&mut |_, _| {})
    }
    pub fn visit(&mut self, on_row: &mut dyn FnMut(usize, &Metric)) -> Result<Vec<Metric>> {
        let mut rows = super::MetricRows::new(on_row);
        if let Some(metric) = self.cpu_sample()? {
            rows.push(metric);
        }
        if let Some((total, used)) = fs::File::open("/proc/meminfo")
            .ok()
            .and_then(|f| self.memory(f))
        {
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
            #[cfg(target_os = "linux")]
            let usage = super::gpu_devices::kgsl_utilization(&path);
            #[cfg(not(target_os = "linux"))]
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
        self.zones.visit(
            Path::new("/sys/class/thermal"),
            Instant::now(),
            legacy_thermal_units(),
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
pub fn legacy_thermal_units() -> bool {
    static LEGACY: std::sync::OnceLock<bool> = std::sync::OnceLock::new();
    *LEGACY.get_or_init(|| {
        read("/proc/sys/kernel/osrelease")
            .and_then(|s| s.split('.').next()?.parse::<u32>().ok())
            .is_some_and(|major| major < 4)
    })
}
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
    fn file_handle_counts_follow_the_kernel_fields() -> Result<()> {
        use std::os::unix::fs::PermissionsExt;
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("file-nr");
        assert!(file_handles_at(&path).is_err());
        for (raw, expected) in [
            (
                "1234\t0\t9223372036854775807\n",
                (1234, 0, 1234, i64::MAX as u64),
            ),
            ("8 3 6\n", (8, 3, 5, 6)),
        ] {
            fs::write(&path, raw)?;
            let h = file_handles_at(&path)?;
            assert_eq!((h.allocated, h.unused, h.in_use, h.maximum), expected);
        }
        for raw in [
            "",
            "12 0",
            "bad 0 10",
            "0 -1 10",
            "9 10 99",
            "1 0 18446744073709551616",
        ] {
            fs::write(&path, raw)?;
            assert!(file_handles_at(&path).is_err());
        }
        fs::write(&path, "123 0 4000")?;
        fs::set_permissions(&path, fs::Permissions::from_mode(0o000))?;
        if unsafe { libc::geteuid() } != 0 {
            let error = file_handles_at(&path).err().context("應回報讀取權限不足")?;
            assert_eq!(
                error.downcast_ref::<std::io::Error>().unwrap().kind(),
                std::io::ErrorKind::PermissionDenied
            );
        }
        Ok(())
    }
    #[test]
    fn memory_reads_until_available_or_eof() {
        let mut sampler = Sampler::default();
        let data = format!(
            "MemFree: 30 kB\nMemAvailable: 550 kB\nMemTotal: 1000 kB\n{}",
            "Extra: 0 kB\n".repeat(90)
        );
        let mut input = std::io::Cursor::new(data.as_bytes());
        assert_eq!(sampler.memory(&mut input), Some((1000, 450)));
        assert!(input.position() < data.len() as u64);

        let mut split = String::from("MemTotal: 20000 kB\nUnused: ");
        let key = "\nMemAvailable: ";
        split.extend(std::iter::repeat_n('0', 127 - split.len() - key.len()));
        split.push_str(key);
        split.push_str("12345 kB\n");
        assert_eq!(sampler.memory(split.as_bytes()), Some((20000, 7655)));

        let legacy = b"MemTotal: 512 kB\nMemFree: 32 kB\nBuffers: 8 kB\nCached: 48 kB\nSReclaimable: 16 kB\nShmem: 4 kB";
        assert_eq!(sampler.memory(legacy.as_slice()), Some((512, 412)));
        assert_eq!(
            Sampler::default().memory((&legacy[..7]).chain(&legacy[7..])),
            Some((512, 412))
        );
    }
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
        let psi = root.path().join("pressure");
        fs::create_dir(&psi)?;
        fs::write(psi.join("cpu"), format!("{some}\n"))?;
        fs::write(psi.join("io"), format!("{some}\n{full}\n"))?;
        assert_eq!(
            pressure_at(root.path())?,
            format!("cpu {some}\nio {some}\nio {full}\n")
        );
        Ok(())
    }
    #[test]
    fn pressure_uses_readable_scheduler_data_without_psi() -> Result<()> {
        let temp = tempfile::tempdir()?;
        let root = temp.path();
        fs::write(root.join("loadavg"), "0.00 1.25 2.72 3/249 65535\n")?;
        fs::write(
            root.join("stat"),
            format!(
                "intr {}\nprocs_blocked 0\nprocs_running 4\n",
                "1 ".repeat(100_000)
            ),
        )?;
        let scheduler = "loadavg 1m=0.00 5m=1.25 15m=2.72\nloadavg_tasks runnable=3 total=249\nprocs_running 4\nprocs_blocked 0\n";
        assert_eq!(pressure_at(root)?, format!("{scheduler}PSI unavailable\n"));
        fs::create_dir(root.join("pressure"))?;
        fs::write(
            root.join("pressure/cpu"),
            "some avg10=0.00 avg60=0.00 avg300=0.00 total=100\n",
        )?;
        assert_eq!(
            pressure_at(root)?,
            format!("cpu some avg10=0.00 avg60=0.00 avg300=0.00 total=100\n{scheduler}")
        );
        if unsafe { libc::geteuid() } != 0 {
            use std::os::unix::fs::PermissionsExt;
            fs::set_permissions(root.join("pressure/cpu"), fs::Permissions::from_mode(0))?;
            assert_eq!(pressure_at(root)?, format!("{scheduler}PSI unavailable\n"));
        }
        fs::remove_dir_all(root.join("pressure"))?;
        fs::write(root.join("stat"), "procs_blocked 3\nprocs_running bad\n")?;
        fs::write(root.join("loadavg"), "NaN 0 0 malformed\n")?;
        assert_eq!(pressure_at(root)?, "procs_blocked 3\nPSI unavailable\n");
        fs::remove_file(root.join("stat"))?;
        assert!(pressure_at(root).is_err());
        Ok(())
    }
    #[test]
    fn linux_counters() {
        let mut sampler = Sampler::default();
        assert_eq!(thermal_metric("on-board", 322.0, true).unit, "raw");
        assert_eq!(thermal_metric("on-board", 27500.0, true).value, "27.5");
        assert_eq!(thermal_metric("on-board", 300.0, false).value, "0.3");
        assert_eq!(cpu("cpu  17 2 10 80 4 3 2 1 7 1"), Some((119, 84)));
        assert_eq!(cpu("cpu 1 2 3 4\ncpu0 200 2 3 4"), Some((10, 4)));
        assert_eq!(cpu("cpu 1 2 3"), None);
        assert_eq!(cpu("cpu 18446744073709551615 1 0 0"), None);
        assert_eq!(
            sampler.memory("MemAvailable: 0 kB\nMemFree: 50 kB\nMemTotal: 100 kB".as_bytes()),
            Some((100, 100))
        );
        assert_eq!(
            sampler.memory("MemTotal: 1000 kB\nMemFree: 12 kB\nMemAvailable: 300 kB".as_bytes()),
            Some((1000, 700))
        );
        assert_eq!(
            sampler.memory(
                "MemTotal: 1000 kB\nMemFree: 40 kB\nBuffers: 10 kB\nCached: 80 kB\nShmem: 10 kB"
                    .as_bytes()
            ),
            Some((1000, 880))
        );
    }
}
