//! 讀取單一程序的 GPU 描述元、DRM 客戶端統計與 NVIDIA 運算記憶體。
mod nvidia;
use super::proc_entries::{parse_pid, start_ticks};
use anyhow::{Context, Result};
use rustix::fs::{self, AtFlags, Dir, FileType, Mode, OFlags, openat, statat};
use serde::Serialize;
use std::{
    collections::{BTreeMap, btree_map::Entry},
    fs::File,
    io::{ErrorKind, Read, Write},
    path::Path,
    time::{Duration, Instant},
};

const PAGE_SIZE: usize = 3;
const MAX_FIELDS: usize = 16;
const FDINFO_LIMIT: u64 = 16 * 1024;
const MAX_DESCRIPTORS: usize = 8192;
const MAX_CLIENTS: usize = 256;
const DRM_MAJOR: u32 = 226;

#[derive(Default, Serialize)]
struct Region {
    total_bytes: Option<u64>,
    resident_bytes: Option<u64>,
    shared_bytes: Option<u64>,
    active_bytes: Option<u64>,
    purgeable_bytes: Option<u64>,
}

impl Region {
    fn amounts(&self) -> [Option<u64>; 5] {
        [
            self.resident_bytes,
            self.total_bytes,
            self.shared_bytes,
            self.active_bytes,
            self.purgeable_bytes,
        ]
    }
}

#[derive(Default, Serialize)]
struct Engine {
    capacity: Option<u64>,
    busy_ns: Option<u64>,
    busy_cycles: Option<u64>,
    total_cycles: Option<u64>,
    max_hz: Option<u64>,
    busy_delta_ns: Option<u64>,
    utilization_percent: Option<f64>,
}

impl Engine {
    fn compare(&mut self, old: &Self, elapsed: Duration) {
        let capacity = self.capacity.unwrap_or(1);
        if capacity != old.capacity.unwrap_or(1) {
            return;
        }
        self.busy_delta_ns = self
            .busy_ns
            .zip(old.busy_ns)
            .and_then(|(a, b)| a.checked_sub(b));
        let cycles = self
            .busy_cycles
            .zip(old.busy_cycles)
            .and_then(|(a, b)| a.checked_sub(b));
        let gpu_clock_fraction = (|| {
            let busy = cycles?;
            let total = self.total_cycles?.checked_sub(old.total_cycles?)?;
            (total != 0).then(|| busy as f64 / total as f64)
        })();
        self.utilization_percent = gpu_clock_fraction
            .or_else(|| {
                let frequency = self.max_hz.filter(|hz| Some(*hz) == old.max_hz)?;
                let busy = cycles?;
                (!elapsed.is_zero())
                    .then(|| busy as f64 / (frequency as f64 * elapsed.as_secs_f64()))
            })
            .or_else(|| {
                let ns = self.busy_delta_ns?;
                (!elapsed.is_zero()).then(|| ns as f64 / elapsed.as_nanos() as f64)
            })
            .map(|fraction| fraction / capacity as f64)
            .filter(|fraction| (0.0..=1.0).contains(fraction))
            .map(|fraction| fraction * 100.0);
    }

    fn has_counters(&self) -> bool {
        self.busy_ns.is_some() || self.busy_cycles.is_some() || self.total_cycles.is_some()
    }

    fn can_sample(&self) -> bool {
        self.busy_ns.is_some()
            || (self.busy_cycles.is_some()
                && (self.total_cycles.is_some() || self.max_hz.is_some()))
    }
}

#[derive(Default)]
struct FdInfo {
    driver: Option<String>,
    pci: Option<String>,
    client_id: Option<u64>,
    memory: BTreeMap<String, Region>,
    engines: BTreeMap<String, Engine>,
    fields_limited: bool,
}

fn label(raw: &str) -> Option<&str> {
    (!raw.is_empty() && raw.len() <= 48 && raw.bytes().all(|b| b.is_ascii_graphic())).then_some(raw)
}

fn quantity(value: &str, scale: impl FnOnce(&str) -> Option<u64>) -> Option<u64> {
    let mut fields = value.split_ascii_whitespace();
    let n = fields.next()?.parse::<u64>().ok()?;
    let unit = fields.next().unwrap_or("");
    if fields.next().is_some() {
        return None;
    }
    n.checked_mul(scale(unit)?)
}

fn field<'a, T: Default>(
    map: &'a mut BTreeMap<String, T>,
    name: &str,
    limited: &mut bool,
) -> Option<&'a mut T> {
    let name = label(name)?;
    if map.len() >= MAX_FIELDS && !map.contains_key(name) {
        *limited = true;
        return None;
    }
    Some(map.entry(name.into()).or_default())
}

impl FdInfo {
    fn parse(text: &str) -> Self {
        let mut output = Self::default();
        for (key, value) in text.lines().filter_map(|line| line.split_once(':')) {
            let value = value.trim();
            match key {
                "drm-driver" => output.driver = label(value).map(str::to_owned),
                "drm-pdev" => output.pci = label(value).map(str::to_owned),
                "drm-client-id" => output.client_id = value.parse().ok(),
                _ => {
                    if let Some(name) = key.strip_prefix("drm-engine-capacity-") {
                        if let Some(engine) =
                            field(&mut output.engines, name, &mut output.fields_limited)
                        {
                            engine.capacity = value.parse().ok().filter(|&capacity| capacity > 0);
                        }
                    } else if let Some(name) = key.strip_prefix("drm-engine-") {
                        if let Some(engine) =
                            field(&mut output.engines, name, &mut output.fields_limited)
                        {
                            engine.busy_ns = quantity(value, |unit| (unit == "ns").then_some(1));
                        }
                    } else if let Some(name) = key.strip_prefix("drm-total-cycles-") {
                        if let Some(engine) =
                            field(&mut output.engines, name, &mut output.fields_limited)
                        {
                            engine.total_cycles = value.parse().ok();
                        }
                    } else if let Some(name) = key.strip_prefix("drm-cycles-") {
                        if let Some(engine) =
                            field(&mut output.engines, name, &mut output.fields_limited)
                        {
                            engine.busy_cycles = value.parse().ok();
                        }
                    } else if let Some(name) = key.strip_prefix("drm-maxfreq-") {
                        if let Some(engine) =
                            field(&mut output.engines, name, &mut output.fields_limited)
                        {
                            engine.max_hz = quantity(value, |unit| match unit {
                                "" | "Hz" => Some(1),
                                "KHz" => Some(1000),
                                "MHz" => Some(1_000_000),
                                _ => None,
                            })
                            .filter(|&hz| hz != 0);
                        }
                    } else if let Some(key) = key.strip_prefix("drm-") {
                        let Some((kind, region)) = key.split_once('-') else {
                            continue;
                        };
                        let Some(bytes) = quantity(value, |unit| match unit {
                            "" => Some(1),
                            "KiB" => Some(1024),
                            "MiB" => Some(1024 * 1024),
                            _ => None,
                        }) else {
                            continue;
                        };
                        if !matches!(
                            kind,
                            "total" | "resident" | "memory" | "shared" | "active" | "purgeable"
                        ) {
                            continue;
                        }
                        let Some(region) =
                            field(&mut output.memory, region, &mut output.fields_limited)
                        else {
                            continue;
                        };
                        match kind {
                            "total" => region.total_bytes = Some(bytes),
                            "resident" => region.resident_bytes = Some(bytes),
                            "memory" => {
                                region.resident_bytes.get_or_insert(bytes);
                            }
                            "shared" => region.shared_bytes = Some(bytes),
                            "active" => region.active_bytes = Some(bytes),
                            "purgeable" => region.purgeable_bytes = Some(bytes),
                            _ => (),
                        }
                    }
                }
            }
        }
        output.engines.retain(|_, engine| engine.has_counters());
        output
    }
}

#[derive(Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "lowercase")]
enum Interface {
    Drm,
    Kgsl,
    Nvidia,
}

impl Interface {
    fn label(self) -> &'static str {
        match self {
            Self::Drm => "DRM",
            Self::Kgsl => "KGSL",
            Self::Nvidia => "NVIDIA",
        }
    }
}

struct Device {
    interface: Interface,
    driver: Option<String>,
    pci: Option<String>,
}

impl Device {
    fn detect(sysfs: &Path, major: u32, minor: u32) -> Option<Self> {
        let node = sysfs.join(format!("dev/char/{major}:{minor}"));
        let interface = if major == DRM_MAJOR {
            Interface::Drm
        } else if std::fs::read_link(node.join("subsystem"))
            .ok()?
            .file_name()?
            == "kgsl"
        {
            Interface::Kgsl
        } else {
            return None;
        };
        let driver = std::fs::read_link(node.join("device/driver"))
            .ok()
            .and_then(|link| label(link.file_name()?.to_str()?).map(str::to_owned));
        let pci = std::fs::read_link(node.join("device"))
            .ok()
            .and_then(|link| {
                let name = link.file_name()?.to_str()?;
                let (domain, bus, slot) = {
                    let (domain, rest) = name.split_once(':')?;
                    let (bus, slot) = rest.split_once(':')?;
                    (domain, bus, slot)
                };
                let (device, function) = slot.split_once('.')?;
                ((4..=8).contains(&domain.len())
                    && bus.len() == 2
                    && device.len() == 2
                    && function.len() == 1
                    && [domain, bus, device, function]
                        .iter()
                        .all(|part| part.bytes().all(|b| b.is_ascii_hexdigit())))
                .then(|| name.to_owned())
            });
        Some(Self {
            interface,
            driver,
            pci,
        })
    }
}

#[derive(PartialEq, Eq, PartialOrd, Ord)]
enum Key {
    Client(String, Option<String>, u64),
    Descriptor(u32),
    Device(u32, u32),
}

#[derive(Serialize)]
pub struct Client {
    interface: Interface,
    driver: Option<String>,
    pci_device: Option<String>,
    client_id: Option<u64>,
    fd: u32,
    fd_count: usize,
    device_major: u32,
    device_minor: u32,
    status: &'static str,
    memory: BTreeMap<String, Region>,
    engines: BTreeMap<String, Engine>,
    #[serde(skip_serializing_if = "Option::is_none")]
    nvidia_compute_memory_bytes: Option<u64>,
    fields_limited: bool,
    #[serde(skip)]
    at: Instant,
}

#[derive(Default, Serialize)]
pub struct Coverage {
    scanned_fds: usize,
    vanished_fds: usize,
    unreadable_fds: usize,
    scan_limited: bool,
    clients_limited: bool,
}

#[derive(Serialize)]
pub struct Report {
    pub pid: u32,
    pub start_ticks: u64,
    pub elapsed_seconds: Option<f64>,
    pub coverage: Coverage,
    pub clients: Vec<Client>,
    pub next_cursor: Option<String>,
}

struct Snapshot {
    clients: BTreeMap<Key, Client>,
    coverage: Coverage,
    at: Instant,
}

impl Snapshot {
    fn read(proc: &File, sysfs: &Path) -> Result<Self> {
        let mut directory = Dir::new(
            openat(
                proc,
                c"fd",
                OFlags::RDONLY | OFlags::DIRECTORY | OFlags::CLOEXEC,
                Mode::empty(),
            )
            .context("無法列舉程序的檔案描述元")?,
        )?;
        let mut coverage = Coverage::default();
        let mut clients: BTreeMap<Key, Client> = BTreeMap::new();
        let mut devices = BTreeMap::new();
        let mut nvidia_devices = None;
        let mut text = String::new();
        let mut frame = String::new();
        while let Some(entry) = directory.read() {
            let entry = entry?;
            let Some(fd) = entry
                .file_name()
                .to_str()
                .ok()
                .and_then(|s| s.parse::<u32>().ok())
            else {
                continue;
            };
            if coverage.scanned_fds == MAX_DESCRIPTORS {
                coverage.scan_limited = true;
                break;
            }
            coverage.scanned_fds += 1;
            let dir = directory.fd()?;
            let descriptor = entry.file_name();
            let stat = match statat(dir, descriptor, AtFlags::empty()) {
                Ok(stat) => stat,
                Err(e) if e == rustix::io::Errno::NOENT || e == rustix::io::Errno::SRCH => {
                    coverage.vanished_fds += 1;
                    continue;
                }
                Err(_) => {
                    coverage.unreadable_fds += 1;
                    continue;
                }
            };
            if FileType::from_raw_mode(stat.st_mode) != FileType::CharacterDevice {
                continue;
            }
            let (major, minor) = (fs::major(stat.st_rdev), fs::minor(stat.st_rdev));
            let Some(device) = devices
                .entry((major, minor))
                .or_insert_with(|| {
                    if major != nvidia::MAJOR {
                        return Device::detect(sysfs, major, minor);
                    }
                    // 254、255 是 modeset 與 control，無法指向單一顯示卡。
                    if minor >= 254 {
                        return None;
                    }
                    let pci = nvidia_devices.get_or_insert_with(|| {
                        nvidia::device_minors(Path::new("/proc/driver/nvidia/gpus"))
                    }).get(&minor)?.clone();
                    Some(Device {
                        interface: Interface::Nvidia,
                        driver: Some("nvidia".into()),
                        pci: Some(pci),
                    })
                })
                .as_ref()
            else {
                continue;
            };

            let mut info = FdInfo::default();
            if device.interface == Interface::Drm {
                use std::fmt::Write;
                frame.clear();
                write!(&mut frame, "fdinfo/{fd}")?;
                text.clear();
                match openat(
                    proc,
                    frame.as_str(),
                    OFlags::RDONLY | OFlags::CLOEXEC,
                    Mode::empty(),
                )
                .map(File::from)
                .map_err(std::io::Error::from)
                .and_then(|file| file.take(FDINFO_LIMIT + 1).read_to_string(&mut text))
                {
                    Ok(n) if n as u64 <= FDINFO_LIMIT => info = FdInfo::parse(&text),
                    Err(e) if e.kind() == ErrorKind::NotFound => {
                        coverage.vanished_fds += 1;
                        continue;
                    }
                    _ => coverage.unreadable_fds += 1,
                }
                // 描述元有可能在目錄列舉與 fdinfo 讀取之間被關閉或替換。
                if !statat(dir, descriptor, AtFlags::empty()).is_ok_and(|s| {
                    FileType::from_raw_mode(s.st_mode) == FileType::CharacterDevice
                        && s.st_rdev == stat.st_rdev
                }) {
                    coverage.vanished_fds += 1;
                    continue;
                }
            }
            let driver = info.driver.or_else(|| device.driver.clone());
            let pci_device = info.pci.or_else(|| device.pci.clone());
            let has_metrics = !info.memory.is_empty() || !info.engines.is_empty();
            let key = match (info.client_id, &driver) {
                (Some(id), Some(driver)) => Key::Client(driver.clone(), pci_device.clone(), id),
                _ if has_metrics => Key::Descriptor(fd),
                _ => Key::Device(major, minor),
            };
            if clients.len() == MAX_CLIENTS && !clients.contains_key(&key) {
                coverage.clients_limited = true;
                continue;
            }
            match clients.entry(key) {
                Entry::Occupied(mut entry) => entry.get_mut().fd_count += 1,
                Entry::Vacant(entry) => {
                    entry.insert(Client {
                        interface: device.interface,
                        driver,
                        pci_device,
                        client_id: info.client_id,
                        fd,
                        fd_count: 1,
                        device_major: major,
                        device_minor: minor,
                        status: if has_metrics {
                            "metrics"
                        } else {
                            "device_only"
                        },
                        memory: info.memory,
                        engines: info.engines,
                        nvidia_compute_memory_bytes: None,
                        fields_limited: info.fields_limited,
                        at: Instant::now(),
                    });
                }
            }
        }
        Ok(Self {
            clients,
            coverage,
            at: Instant::now(),
        })
    }

    fn read_nvidia_memory(&mut self, mut read: impl FnMut(&str) -> Option<u64>) {
        for client in self.clients.values_mut().filter(|client| client.interface == Interface::Nvidia) {
            client.nvidia_compute_memory_bytes = client.pci_device.as_deref().and_then(&mut read);
            client.status = if client.nvidia_compute_memory_bytes.is_some() { "metrics" } else { "device_only" };
        }
    }

    fn compare(&mut self, before: &Self) {
        for (key, client) in &mut self.clients {
            if !matches!(key, Key::Client(..)) {
                continue;
            }
            if let Some(old) = before.clients.get(key) {
                let elapsed = client.at.duration_since(old.at);
                for (name, engine) in &mut client.engines {
                    if let Some(previous) = old.engines.get(name) {
                        engine.compare(previous, elapsed);
                    }
                }
            }
        }
    }
}

fn open_process(pid: u32, expected: Option<u64>) -> Result<(File, u64)> {
    let directory = File::open(format!("/proc/{pid}"))
        .with_context(|| format!("無法開啟 PID {pid} 的程序目錄"))?;
    let start = start_ticks(&directory, c"stat")?;
    if expected.is_some_and(|ticks| ticks != start) {
        return Err(rustix::io::Errno::STALE).context("程序啟動時間已變更");
    }
    Ok((directory, start))
}

fn sample_process(directory: &File, pid: u32, start: u64, sample: bool) -> Result<(Snapshot, Option<f64>)> {
    let sysfs = Path::new("/sys");
    let mut current = Snapshot::read(directory, sysfs)?;
    let elapsed_seconds = if sample
        && current.clients.iter().any(|(key, client)| {
            matches!(key, Key::Client(..)) && client.engines.values().any(Engine::can_sample)
        }) {
        std::thread::sleep(Duration::from_secs(1));
        let mut after = Snapshot::read(directory, sysfs)?;
        after.compare(&current);
        let elapsed = after.at.duration_since(current.at).as_secs_f64();
        current = after;
        Some(elapsed)
    } else {
        None
    };
    if current.clients.values().any(|client| client.interface == Interface::Nvidia)
        && let Some(executable) = nvidia::executable()
    {
        let deadline = nvidia::reading_deadline();
        current.read_nvidia_memory(|address| {
            nvidia::compute_bytes(&executable, sysfs, address, pid, deadline)
        });
    }
    // 兩次讀取皆由同一個開啟的程序目錄進行，結束後勿將樣本視為該 PID 的目前程序。
    if start_ticks(directory, c"stat")? != start {
        return Err(rustix::io::Errno::STALE).context("程序啟動時間已變更");
    }
    Ok((current, elapsed_seconds))
}

pub fn read(pid: &str, cursor: &str, sample: bool) -> Result<Report> {
    let pid = parse_pid(pid)?;
    let (directory, start) = open_process(pid, None)?;
    let prefix = format!("gpu:{pid}:{start}:");
    let offset = if cursor.is_empty() || cursor == "0" {
        0
    } else {
        cursor
            .strip_prefix(&prefix)
            .and_then(|offset| offset.parse::<usize>().ok())
            .filter(|&offset| offset > 0 && offset <= MAX_DESCRIPTORS)
            .context("GPU 分頁位置無效或 PID 已變更，請從第一頁重新查詢")?
    };
    let (current, elapsed_seconds) = sample_process(&directory, pid, start, sample)?;
    let mut entries = current.clients.into_values().skip(offset);
    let clients = entries.by_ref().take(PAGE_SIZE).collect::<Vec<_>>();
    let next_cursor = entries
        .next()
        .map(|_| format!("{prefix}{}", offset + clients.len()));
    Ok(Report {
        pid,
        start_ticks: start,
        elapsed_seconds,
        coverage: current.coverage,
        clients,
        next_cursor,
    })
}

fn write_ui_snapshot(snapshot: &Snapshot, mut remaining: usize, out: &mut impl Write) -> Result<()> {
    let coverage = &snapshot.coverage;
    let mut limited = coverage.scan_limited || coverage.clients_limited;
    for client in snapshot.clients.values() {
        let rows = 1 + client.engines.len() + client.memory.len()
            + usize::from(client.nvidia_compute_memory_bytes.is_some());
        if rows > remaining {
            limited = true;
            break;
        }
        remaining -= rows;
        limited |= client.fields_limited;
        let interface = client.interface.label();
        let driver = client.driver.as_deref().unwrap_or_default();
        let device = client.pci_device.as_deref().map_or_else(
            || format!("{}:{}", client.device_major, client.device_minor),
            str::to_owned,
        );
        writeln!(
            out, "G\t{interface}\t{driver}\t{device}\t{}\t{}\t{}",
            client.fd, client.fd_count, u8::from(client.status == "metrics"),
        )?;
        if let Some(bytes) = client.nvidia_compute_memory_bytes {
            writeln!(out, "V\t{bytes}")?;
        }
        for (name, region) in &client.memory {
            write!(out, "M\t{name}")?;
            for bytes in region.amounts() {
                write!(out, "\t")?;
                if let Some(n) = bytes {
                    write!(out, "{n}")?;
                }
            }
            writeln!(out)?;
        }
        for (name, engine) in &client.engines {
            let rate = engine.utilization_percent.map_or_else(String::new, |pct| {
                ((pct * 10.0).round() as u16).to_string()
            });
            let busy = engine.busy_ns.map_or_else(String::new, |ns| ns.to_string());
            writeln!(out, "N\t{name}\t{rate}\t{busy}")?;
        }
        out.flush()?;
    }
    let state = if limited {
        "limit"
    } else if coverage.vanished_fds != 0 || coverage.unreadable_fds != 0 {
        "partial"
    } else {
        "ok"
    };
    writeln!(out, "END\t{state}")?;
    Ok(())
}

pub fn write_ui(pid: &str, start: u64, limit: usize, out: &mut impl Write) -> Result<()> {
    let pid = parse_pid(pid)?;
    let (directory, start) = open_process(pid, Some(start))?;
    let (snapshot, _) = sample_process(&directory, pid, start, true)?;
    write_ui_snapshot(&snapshot, limit, out)
}

pub fn print_table(report: &Report) {
    println!("PID {}，啟動計數 {}", report.pid, report.start_ticks);
    if let Some(seconds) = report.elapsed_seconds {
        println!("取樣間隔 {seconds:.2} 秒");
    }
    if report.clients.is_empty() {
        println!("掃描結果沒有可辨識的 GPU 描述元。");
    }
    for row in &report.clients {
        let interface = row.interface.label();
        let id = row
            .client_id
            .map_or_else(|| "—".into(), |id| id.to_string());
        println!(
            "{interface} {} 裝置 {}:{}，PCI {}，客戶端 {id}，描述元 {}",
            row.driver.as_deref().unwrap_or("驅動未回報"),
            row.device_major,
            row.device_minor,
            row.pci_device.as_deref().unwrap_or("—"),
            row.fd_count,
        );
        if row.status == "device_only" {
            println!("  驅動未提供可讀的客戶端統計");
        }
        if let Some(bytes) = row.nvidia_compute_memory_bytes {
            println!("  NVIDIA 運算記憶體 {bytes} B");
        }
        for (name, region) in &row.memory {
            let bytes = |value: Option<u64>| value.map_or_else(|| "—".into(), |n| format!("{n} B"));
            println!(
                "  {name} 配置 {}，常駐 {}，共享 {}，使用中 {}，可清除 {}",
                bytes(region.total_bytes),
                bytes(region.resident_bytes),
                bytes(region.shared_bytes),
                bytes(region.active_bytes),
                bytes(region.purgeable_bytes)
            );
        }
        for (name, engine) in &row.engines {
            let busy = engine
                .busy_ns
                .map_or_else(|| "—".into(), |n| format!("{n} ns"));
            let utilization = engine
                .utilization_percent
                .map_or_else(|| "—".into(), |n| format!("{n:.2}%"));
            let cycles = engine
                .busy_cycles
                .map_or_else(|| "—".into(), |n| n.to_string());
            println!("  {name} 累計忙碌 {busy}，忙碌週期 {cycles}，取樣使用率 {utilization}");
        }
        if row.fields_limited {
            println!("  已達單一客戶端的欄位上限");
        }
    }
    println!(
        "已檢查 {} 個描述元，已消失 {}，無法讀取 {}{}{}",
        report.coverage.scanned_fds,
        report.coverage.vanished_fds,
        report.coverage.unreadable_fds,
        if report.coverage.scan_limited {
            "，已達掃描上限"
        } else {
            ""
        },
        if report.coverage.clients_limited {
            "，已達 GPU 客戶端上限"
        } else {
            ""
        }
    );
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::symlink;

    #[test]
    fn counts_legacy_amd_memory_once_and_preserves_units() {
        let parsed = FdInfo::parse(concat!(
            "drm-driver:\tamdgpu\n",
            "drm-pdev:\t0000:74:00.0\n",
            "drm-client-id:\t17\n",
            "drm-memory-gtt:\t3 KiB\n",
            "drm-resident-gtt:\t2 MiB\n",
            "drm-memory-gtt:\t128 KiB\n",
            "drm-total-gtt:\t4 MiB\n",
            "drm-shared-gtt:\t0\n",
            "drm-resident-vram:\t12 KiB\n",
            "drm-active-vram:\t18446744073709551615 MiB\n",
            "drm-unsupported-memory:\t4 KiB\n",
            "drm-engine-unknown:\t5 ticks\n",
            "drm-cycles-compute:\t33\n",
            "drm-maxfreq-compute:\t1500 MHz\n",
        ));
        assert_eq!(parsed.driver.as_deref(), Some("amdgpu"));
        assert_eq!(parsed.pci.as_deref(), Some("0000:74:00.0"));
        assert_eq!(parsed.client_id, Some(17));
        assert_eq!(parsed.memory.len(), 2);
        assert_eq!(parsed.memory["gtt"].total_bytes, Some(4 * 1024 * 1024));
        assert_eq!(parsed.memory["gtt"].resident_bytes, Some(2 * 1024 * 1024));
        assert_eq!(parsed.memory["gtt"].shared_bytes, Some(0));
        assert_eq!(parsed.memory["vram"].active_bytes, None);
        assert_eq!(parsed.engines.len(), 1);
        assert_eq!(parsed.engines["compute"].max_hz, Some(1_500_000_000));
    }

    #[test]
    fn samples_capacity_frequency_and_counter_resets() {
        let before = FdInfo::parse(concat!(
            "drm-engine-capacity-gfx:\t2\n",
            "drm-engine-gfx:\t100000000 ns\n",
            "drm-engine-decode:\t200 ns\n",
            "drm-cycles-rcs:\t100\n",
            "drm-total-cycles-rcs:\t10000\n",
            "drm-cycles-compute:\t10\n",
            "drm-maxfreq-compute:\t4 KHz\n",
        ));
        let mut after = FdInfo::parse(concat!(
            "drm-engine-capacity-gfx:\t2\n",
            "drm-engine-gfx:\t1100000000 ns\n",
            "drm-engine-decode:\t20 ns\n",
            "drm-cycles-rcs:\t700\n",
            "drm-total-cycles-rcs:\t12000\n",
            "drm-cycles-compute:\t1010\n",
            "drm-maxfreq-compute:\t4 KHz\n",
        ));
        for (name, engine) in &mut after.engines {
            engine.compare(&before.engines[name], Duration::from_secs(1));
        }
        assert_eq!(after.engines["gfx"].busy_delta_ns, Some(1_000_000_000));
        assert_eq!(after.engines["gfx"].utilization_percent, Some(50.0));
        assert_eq!(after.engines["decode"].busy_delta_ns, None);
        assert_eq!(after.engines["decode"].utilization_percent, None);
        assert_eq!(after.engines["rcs"].utilization_percent, Some(30.0));
        assert_eq!(after.engines["compute"].utilization_percent, Some(25.0));
    }

    #[test]
    fn legacy_gpu_nodes_show_device_without_fabricating_statistics() -> Result<()> {
        let fixture = tempfile::tempdir()?;
        let proc = fixture.path().join("process");
        let sys = fixture.path().join("sys");
        let kernel = sys.join("dev/char/1:3");
        std::fs::create_dir_all(proc.join("fd"))?;
        std::fs::create_dir_all(&kernel)?;
        std::fs::create_dir_all(kernel.join("device"))?;
        // 使用現有字元裝置核對 sysfs 辨識與重複描述元，無須建立裝置或使用 root。
        symlink("/dev/null", proc.join("fd/7"))?;
        symlink("/dev/null", proc.join("fd/8"))?;
        symlink("/dev/zero", proc.join("fd/9"))?;
        symlink("../../class/kgsl", kernel.join("subsystem"))?;
        symlink(
            "/sys/bus/platform/drivers/kgsl-3d",
            kernel.join("device/driver"),
        )?;
        let snapshot = Snapshot::read(&File::open(proc)?, &sys)?;
        assert_eq!(snapshot.coverage.scanned_fds, 3);
        assert_eq!(snapshot.clients.len(), 1);
        let row = &snapshot.clients[&Key::Device(1, 3)];
        assert!(row.interface == Interface::Kgsl);
        assert_eq!(row.driver.as_deref(), Some("kgsl-3d"));
        assert_eq!(row.status, "device_only");
        assert_eq!(row.fd_count, 2);
        assert_eq!(row.client_id, None);
        assert!(row.memory.is_empty() && row.engines.is_empty());
        Ok(())
    }

    #[test]
    fn gpu_ui_stream_preserves_zero_missing_counters_and_complete_client_groups() -> Result<()> {
        let now = Instant::now();
        let mut drm = FdInfo::parse(concat!(
            "drm-resident-vram: 12 KiB\n",
            "drm-shared-vram: 0\n",
            "drm-engine-gfx: 250000000 ns\n",
            "drm-engine-decode: 0 ns\n",
        ));
        drm.engines.get_mut("gfx").unwrap().utilization_percent = Some(25.0);
        let amd = Client {
            interface: Interface::Drm, driver: Some("amdgpu".into()),
            pci_device: Some("0000:74:00.0".into()), client_id: Some(17),
            fd: 10, fd_count: 2, device_major: 226, device_minor: 128, status: "metrics",
            memory: drm.memory, engines: drm.engines, nvidia_compute_memory_bytes: None,
            fields_limited: false, at: now,
        };
        let kgsl = Client {
            interface: Interface::Kgsl, driver: None, pci_device: None, client_id: None,
            fd: 20, fd_count: 1, device_major: 240, device_minor: 0, status: "device_only",
            memory: BTreeMap::new(), engines: BTreeMap::new(), nvidia_compute_memory_bytes: None,
            fields_limited: false, at: now,
        };
        let snapshot = Snapshot {
            clients: BTreeMap::from([(Key::Descriptor(10), amd), (Key::Device(240, 0), kgsl)]),
            at: now,
            coverage: Coverage { unreadable_fds: 1, ..Coverage::default() },
        };
        let mut output = Vec::new();
        write_ui_snapshot(&snapshot, 5, &mut output)?;
        let report = String::from_utf8(output)?;
        let drm = concat!(
            "G\tDRM\tamdgpu\t0000:74:00.0\t10\t2\t1\n",
            "M\tvram\t12288\t\t0\t\t\n",
            "N\tdecode\t\t0\n",
            "N\tgfx\t250\t250000000\n",
        );
        assert_eq!(report, format!("{drm}G\tKGSL\t\t240:0\t20\t1\t0\nEND\tpartial\n"));

        let mut limited = Vec::new();
        write_ui_snapshot(&snapshot, 4, &mut limited)?;
        assert_eq!(String::from_utf8(limited)?, format!("{drm}END\tlimit\n"));
        Ok(())
    }

    #[test]
    fn nvidia_memory_keeps_a_single_aggregate_for_a_gpu_and_pid() -> Result<()> {
        let now = Instant::now();
        let client = Client {
            interface: Interface::Nvidia,
            driver: Some("nvidia".into()),
            pci_device: Some("0000:01:00.0".into()),
            client_id: None,
            fd: 14,
            fd_count: 2,
            device_major: 195,
            device_minor: 0,
            status: "device_only",
            memory: BTreeMap::new(),
            engines: BTreeMap::new(),
            nvidia_compute_memory_bytes: None,
            fields_limited: false,
            at: now,
        };
        let mut snapshot = Snapshot {
            clients: BTreeMap::from([(Key::Device(195, 0), client)]),
            coverage: Coverage::default(),
            at: now,
        };
        let mut queries = 0;
        snapshot.read_nvidia_memory(|address| {
            assert_eq!(address, "0000:01:00.0");
            queries += 1;
            Some(0)
        });
        assert_eq!(queries, 1);
        let mut output = Vec::new();
        write_ui_snapshot(&snapshot, 2, &mut output)?;
        assert_eq!(output, b"G\tNVIDIA\tnvidia\t0000:01:00.0\t14\t2\t1\nV\t0\nEND\tok\n");
        let mut limited = Vec::new();
        write_ui_snapshot(&snapshot, 1, &mut limited)?;
        assert_eq!(limited, b"END\tlimit\n");
        Ok(())
    }

    #[test]
    fn gpu_ui_stops_before_sampling_if_the_pid_stamp_changed() -> Result<()> {
        let pid = std::process::id();
        let (_, start) = open_process(pid, None)?;
        let mut out = Vec::new();
        let error = write_ui(&pid.to_string(), start ^ 1, 256, &mut out).unwrap_err();
        assert_eq!(error.downcast_ref::<rustix::io::Errno>(), Some(&rustix::io::Errno::STALE));
        assert!(out.is_empty());
        Ok(())
    }
}
