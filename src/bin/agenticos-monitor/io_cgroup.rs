//! 讀取 Linux 控制群組的區塊 I/O 計數、節流上限與等待壓力。
use super::cgroup_scope::Group;
use agenticos::monitor::cgroups::ProcessMembership;
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    collections::BTreeMap,
    fs::{self, File},
    io::{self, BufRead, BufReader, Read},
    path::Path,
};

const PAGE_DEVICES: usize = 24;
const LIMIT_FILES: [(&str, &str); 4] = [
    ("rbps", "blkio.throttle.read_bps_device"),
    ("wbps", "blkio.throttle.write_bps_device"),
    ("riops", "blkio.throttle.read_iops_device"),
    ("wiops", "blkio.throttle.write_iops_device"),
];

type DeviceId = (u32, u32);
type Devices = BTreeMap<DeviceId, Device>;

#[derive(Debug, Default, Serialize)]
struct Device {
    major_minor: String,
    name: Option<String>,
    #[serde(skip_serializing_if = "BTreeMap::is_empty")]
    counters: BTreeMap<&'static str, u64>,
    #[serde(skip_serializing_if = "BTreeMap::is_empty")]
    local_limits: BTreeMap<&'static str, u64>,
    #[serde(skip_serializing_if = "BTreeMap::is_empty")]
    visible_v2_limits: BTreeMap<&'static str, Limit>,
}

#[derive(Debug, Serialize)]
struct Limit {
    value: u64,
    parent_levels: usize,
}

#[derive(Debug, Serialize)]
struct Pressure {
    avg10_percent: f64,
    avg60_percent: f64,
    avg300_percent: f64,
    total_usec: u64,
}

#[derive(Debug, Default, Serialize)]
struct Report {
    status: &'static str,
    pid: u32,
    start_ticks: Option<u64>,
    version: Option<u8>,
    group: Option<String>,
    files: Vec<&'static str>,
    unreadable_files: Vec<&'static str>,
    reached_visible_mount_root: Option<bool>,
    pressure: Option<BTreeMap<&'static str, Pressure>>,
    devices: Vec<Device>,
    next_cursor: Option<String>,
}

fn device_id(text: &str) -> Result<DeviceId> {
    let (major, minor) = text.split_once(':').context("缺少區塊裝置主次編號")?;
    Ok((
        major.parse().context("無效的區塊裝置主編號")?,
        minor.parse().context("無效的區塊裝置次編號")?,
    ))
}

fn device_number((major, minor): DeviceId) -> String {
    format!("{major}:{minor}")
}

fn control(path: &Path, name: &str) -> io::Result<Option<String>> {
    const MAX_BYTES: u64 = 2 * 1024 * 1024;
    let fd = match File::open(path.join(name)) {
        Ok(fd) => fd,
        Err(e) if e.kind() == io::ErrorKind::NotFound => return Ok(None),
        Err(e) => return Err(e),
    };
    let mut text = String::new();
    fd.take(MAX_BYTES + 1).read_to_string(&mut text)?;
    if text.len() as u64 > MAX_BYTES {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "cgroup 資料超過讀取上限",
        ));
    }
    Ok(Some(text))
}

impl Report {
    fn local(&mut self, path: &Path, file: &'static str) -> Result<Option<String>> {
        match control(path, file) {
            Ok(Some(raw)) => {
                self.files.push(file);
                Ok(Some(raw))
            }
            Ok(None) => Ok(None),
            Err(e)
                if matches!(
                    e.kind(),
                    io::ErrorKind::PermissionDenied | io::ErrorKind::Unsupported
                ) =>
            {
                self.unreadable_files.push(file);
                Ok(None)
            }
            Err(e) => Err(e).with_context(|| format!("無法讀取 {file}")),
        }
    }
}

fn v2_fields(raw: &str, mut field: impl FnMut(DeviceId, &str, &str) -> Result<()>) -> Result<()> {
    for line in raw.lines().filter(|line| !line.trim().is_empty()) {
        let mut words = line.split_ascii_whitespace();
        let id = device_id(words.next().unwrap())?;
        for word in words {
            let (key, value) = word.split_once('=').context("cgroup I/O 欄位缺少數值")?;
            field(id, key, value)?;
        }
    }
    Ok(())
}

fn v2_counters(raw: &str, devices: &mut Devices) -> Result<()> {
    let keys = ["rbytes", "wbytes", "rios", "wios", "dbytes", "dios"];
    v2_fields(raw, |id, key, value| {
        if let Some(&key) = keys.iter().find(|&&known| known == key) {
            devices
                .entry(id)
                .or_default()
                .counters
                .insert(key, value.parse()?);
        }
        Ok(())
    })
}

fn v2_limits(raw: &str, devices: &mut Devices, parent_levels: usize) -> Result<()> {
    v2_fields(raw, |id, key, value| {
        if let Some(&(key, _)) = LIMIT_FILES.iter().find(|&&(known, _)| known == key)
            && value != "max"
        {
            let value = value.parse()?;
            let device = devices.entry(id).or_default();
            if parent_levels == 0 {
                device.local_limits.insert(key, value);
            }
            if device
                .visible_v2_limits
                .get(key)
                .is_none_or(|old| value < old.value)
            {
                device.visible_v2_limits.insert(
                    key,
                    Limit {
                        value,
                        parent_levels,
                    },
                );
            }
        }
        Ok(())
    })
}

fn v1_counters(raw: &str, devices: &mut Devices, fields: [&'static str; 3]) -> Result<()> {
    for line in raw.lines().filter(|line| !line.trim().is_empty()) {
        let mut words = line.split_ascii_whitespace();
        let dev = words.next().unwrap();
        // 核心同時以操作方向和同步模式統計，且另有小計及總計。
        let key = match words.next() {
            Some("Read") => fields[0],
            Some("Write") => fields[1],
            Some("Discard") => fields[2],
            _ => continue,
        };
        let value = words.next().context("blkio 缺少計數")?.parse()?;
        devices
            .entry(device_id(dev)?)
            .or_default()
            .counters
            .insert(key, value);
    }
    Ok(())
}

fn read_v1(path: &Path, report: &mut Report, devices: &mut Devices) -> Result<()> {
    for (files, fields) in [
        (
            [
                "blkio.throttle.io_service_bytes",
                "blkio.io_service_bytes",
                "blkio.bfq.io_service_bytes",
            ],
            ["rbytes", "wbytes", "dbytes"],
        ),
        (
            [
                "blkio.throttle.io_serviced",
                "blkio.io_serviced",
                "blkio.bfq.io_serviced",
            ],
            ["rios", "wios", "dios"],
        ),
    ] {
        for file in files {
            if let Some(raw) = report.local(path, file)? {
                v1_counters(&raw, devices, fields).with_context(|| format!("{file} 格式無效"))?;
                break;
            }
        }
    }
    for (key, file) in LIMIT_FILES {
        if let Some(raw) = report.local(path, file)? {
            for line in raw.lines().filter(|line| !line.trim().is_empty()) {
                let mut words = line.split_ascii_whitespace();
                let id = device_id(words.next().unwrap())?;
                let value: u64 = words.next().context("blkio 缺少節流上限")?.parse()?;
                // 在 v1 將規則設成 0 會清除該項上限。
                if value > 0 {
                    devices
                        .entry(id)
                        .or_default()
                        .local_limits
                        .insert(key, value);
                }
            }
        }
    }
    Ok(())
}

fn read_pressure(raw: &str) -> Result<BTreeMap<&'static str, Pressure>> {
    let mut pressure = BTreeMap::new();
    for line in raw.lines() {
        let mut words = line.split_ascii_whitespace();
        let scope = match words.next() {
            Some("some") => "some",
            Some("full") => "full",
            _ => continue,
        };
        let fields: BTreeMap<_, _> = words.filter_map(|word| word.split_once('=')).collect();
        let percent = |key| -> Result<f64> {
            let value: f64 = fields.get(key).context("io.pressure 缺少平均值")?.parse()?;
            ensure!(
                value.is_finite() && (0.0..=100.0).contains(&value),
                "io.pressure 百分比無效"
            );
            Ok(value)
        };
        pressure.insert(
            scope,
            Pressure {
                avg10_percent: percent("avg10")?,
                avg60_percent: percent("avg60")?,
                avg300_percent: percent("avg300")?,
                total_usec: fields
                    .get("total")
                    .context("io.pressure 缺少累計值")?
                    .parse()?,
            },
        );
    }
    Ok(pressure)
}

fn snapshot(
    membership: &[u8],
    mounts: impl BufRead,
    pid: u32,
    after: Option<DeviceId>,
) -> Result<Report> {
    let mut report = Report {
        status: "no_controller",
        pid,
        ..Report::default()
    };
    let Some(group) = Group::current(membership, b"blkio") else {
        return Ok(report);
    };
    report.version = Some(group.version);
    report.group = Some(group.member.to_string_lossy().into_owned());
    report.status = "group_not_visible";
    let Some(location) = group.widest(mounts, pid)? else {
        return Ok(report);
    };
    let path = location.path();
    let mut devices = BTreeMap::new();
    if group.version == 2 {
        if let Some(raw) = report.local(&path, "io.stat")? {
            v2_counters(&raw, &mut devices).context("io.stat 格式無效")?;
        }
        if let Some(raw) = report.local(&path, "io.max")? {
            v2_limits(&raw, &mut devices, 0).context("io.max 格式無效")?;
        }
        if let Some(raw) = report.local(&path, "io.pressure")? {
            report.pressure = Some(read_pressure(&raw)?);
        }
        let reached = location.walk_ancestors(|parent, levels| {
            match control(parent, "io.max") {
                Ok(Some(raw)) => {
                    v2_limits(&raw, &mut devices, levels).context("上層 io.max 格式無效")?
                }
                Ok(None) => (),
                Err(e) if e.kind() == io::ErrorKind::PermissionDenied => return Ok(false),
                Err(e) => return Err(e).context("無法讀取上層 io.max"),
            }
            Ok(true)
        })?;
        report.reached_visible_mount_root = Some(reached);
    } else {
        read_v1(&path, &mut report, &mut devices)?;
    }
    report.status = if !report.files.is_empty() || !devices.is_empty() {
        "available"
    } else if !report.unreadable_files.is_empty() {
        "permission_or_support_limited"
    } else {
        "no_io_files"
    };

    let mut page = devices
        .into_iter()
        .filter(|(id, _)| after.is_none_or(|after| *id > after));
    for (id, mut row) in page.by_ref().take(PAGE_DEVICES) {
        row.major_minor = device_number(id);
        row.name = fs::read_link(Path::new("/sys/dev/block").join(&row.major_minor))
            .ok()
            .and_then(|target| {
                target
                    .file_name()
                    .map(|name| name.to_string_lossy().into_owned())
            });
        report.devices.push(row);
    }
    if page.next().is_some() {
        report.next_cursor = report.devices.last().map(|row| row.major_minor.clone());
    }
    Ok(report)
}

fn read(pid: &str, after: Option<DeviceId>) -> Result<Report> {
    let process = if pid == "self" {
        let id = std::process::id();
        match ProcessMembership::open(&id.to_string()) {
            Ok(process) => process,
            Err(e) if e.downcast_ref::<rustix::io::Errno>() == Some(&rustix::io::Errno::NOENT) => {
                return Ok(Report {
                    status: "proc_cgroup_unavailable",
                    pid: id,
                    ..Report::default()
                });
            }
            Err(e) => return Err(e),
        }
    } else {
        ProcessMembership::open(pid)?
    };
    let mut report = snapshot(
        &process.raw,
        BufReader::new(File::open("/proc/self/mountinfo")?),
        process.pid,
        after,
    )?;
    process.verify()?;
    report.start_ticks = Some(process.start_ticks);
    Ok(report)
}

pub(super) fn print(args: &[String]) -> Result<()> {
    let json = args.last().is_some_and(|arg| arg == "--json");
    let args = &args[..args.len() - usize::from(json)];
    ensure!(
        args.len() <= 2,
        "用法：agenticos-monitor io-cgroup [PID 或 self] [裝置分頁游標] [--json]"
    );
    let pid = args.first().map_or("self", String::as_str);
    let after = args
        .get(1)
        .filter(|arg| *arg != "0")
        .map(|arg| device_id(arg))
        .transpose()?;
    let report = read(pid, after)?;
    if json {
        println!("{}", serde_json::to_string(&report)?);
        return Ok(());
    }
    if let (Some(version), Some(group)) = (report.version, &report.group) {
        println!(
            "PID {} 的 I/O 控制群組 v{version}\t{}",
            report.pid,
            super::clean(group)
        );
    }
    match report.status {
        "proc_cgroup_unavailable" => println!("核心未提供程序的 cgroup 資料"),
        "group_not_visible" => println!("目前的掛載命名空間看不到這個群組"),
        "available" if report.devices.is_empty() => println!("這一頁沒有核心回報的區塊裝置"),
        "available" => (),
        _ => println!("目前無法讀取這個群組的 I/O 控制器資料"),
    }
    for device in &report.devices {
        let name = device.name.as_deref().map(super::clean).unwrap_or_default();
        println!("{}\t{name}", device.major_minor);
        for (key, value) in &device.counters {
            println!("  {key}\t{value}");
        }
        for (key, value) in &device.local_limits {
            println!("  本群組 {key}\t{value}");
        }
        for (key, limit) in &device.visible_v2_limits {
            println!(
                "  可見最緊 {key}\t{}（距本群組 {} 層）",
                limit.value, limit.parent_levels
            );
        }
    }
    if let Some(pressure) = report.pressure {
        for (scope, row) in pressure {
            let label = if scope == "some" {
                "部分工作等待"
            } else {
                "全部非閒置工作同時等待"
            };
            println!(
                "{label}\t10/60/300 秒 {:.2}%/{:.2}%/{:.2}%（累計 {} µs）",
                row.avg10_percent, row.avg60_percent, row.avg300_percent, row.total_usec
            );
        }
    }
    if report.reached_visible_mount_root == Some(false) {
        println!("部分可見上層無法查閱");
    }
    for name in report.unreadable_files {
        println!("無法讀取\t{name}");
    }
    if let Some(cursor) = report.next_cursor {
        println!("下一頁游標\t{cursor}");
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn mount(path: &Path, root: &str, kind: &str, options: &str) -> Result<String> {
        let id = super::super::system_io::fd_mount_id(&File::open(path)?)?
            .context("測試主機未提供掛載 ID")?;
        Ok(format!(
            "{id} 1 0:1 {root} {} rw - {kind} cgroup {options}\n",
            path.display()
        ))
    }

    #[test]
    fn v2_combines_visible_limits_per_device_and_direction() -> Result<()> {
        let root = tempfile::tempdir()?;
        let parent = root.path().join("app");
        let leaf = parent.join("worker");
        fs::create_dir_all(&leaf)?;
        fs::write(
            leaf.join("io.stat"),
            "8:0 wios=0 rbytes=20 wbytes=0 rios=2 dios=1 dbytes=4096 cost.usage=12\n8:16\n",
        )?;
        fs::write(
            leaf.join("io.max"),
            "8:0 wiops=50 riops=max rbps=max wbps=90000\n",
        )?;
        fs::write(
            parent.join("io.max"),
            "8:0 rbps=10000 wbps=120000 riops=70 wiops=45\n8:32 wbps=100000\n",
        )?;
        fs::write(
            root.path().join("io.max"),
            "8:0 rbps=20000 wiops=45 wbps=60000 riops=max\n",
        )?;
        fs::write(
            leaf.join("io.pressure"),
            "some avg10=0.77 avg60=0.25 avg300=0.01 total=12345\nfull avg10=0.00 avg60=0.00 avg300=0.00 total=678\n",
        )?;
        let mounts = format!(
            "{}{}",
            mount(&leaf, "/app/worker", "cgroup2", "rw")?,
            mount(root.path(), "/", "cgroup2", "rw")?
        );
        let report = snapshot(b"0::/app/worker\n", mounts.as_bytes(), 400, None)?;
        assert_eq!(
            (report.pid, report.version, report.status),
            (400, Some(2), "available")
        );
        assert_eq!(report.reached_visible_mount_root, Some(true));
        assert_eq!(report.devices.len(), 2);
        let first = &report.devices[0];
        assert_eq!(first.major_minor, "8:0");
        assert_eq!(first.counters["wios"], 0);
        assert_eq!(first.counters["dbytes"], 4096);
        assert_eq!(first.local_limits.len(), 2);
        assert_eq!(first.local_limits["wbps"], 90000);
        assert_eq!(first.visible_v2_limits["rbps"].value, 10000);
        assert_eq!(first.visible_v2_limits["wiops"].parent_levels, 1);
        assert_eq!(first.visible_v2_limits["wbps"].parent_levels, 2);
        assert_eq!(first.visible_v2_limits["riops"].value, 70);
        assert_eq!(report.devices[1].major_minor, "8:32");
        assert!(report.devices[1].counters.is_empty());
        let pressure = report.pressure.unwrap();
        assert_eq!(pressure["some"].avg10_percent, 0.77);
        assert_eq!(pressure["full"].total_usec, 678);
        Ok(())
    }

    #[test]
    fn legacy_blkio_wins_in_a_hybrid_mount_and_does_not_double_count() -> Result<()> {
        let root = tempfile::tempdir()?;
        let leaf = root.path().join("leaf");
        fs::create_dir(&leaf)?;
        fs::write(
            leaf.join("blkio.throttle.io_service_bytes"),
            "8:1 Read 11\n8:1 Write 2\n8:1 Sync 12\n8:1 Async 1\n8:1 Total 13\nTotal 13\n",
        )?;
        fs::write(
            leaf.join("blkio.bfq.io_serviced"),
            "8:1 Read 2\n8:1 Write 1\n8:1 Total 3\nTotal 3\n",
        )?;
        fs::write(
            leaf.join("blkio.throttle.read_bps_device"),
            "8:1 4096\n8:2 0\n",
        )?;
        fs::write(
            root.path().join("blkio.throttle.read_bps_device"),
            "8:1 1\n",
        )?;
        let mounts = format!(
            "{}{}",
            mount(root.path(), "/", "cgroup2", "rw")?,
            mount(root.path(), "/team\\040A", "cgroup", "rw,blkio")?
        );
        let report = snapshot(
            b"0::/\n7:blkio:/team A/leaf\n",
            mounts.as_bytes(),
            400,
            None,
        )?;
        assert_eq!(report.version, Some(1));
        assert!(report.reached_visible_mount_root.is_none());
        assert!(report.pressure.is_none());
        assert_eq!(report.devices.len(), 1);
        let device = &report.devices[0];
        assert_eq!(device.counters.len(), 4);
        assert_eq!(device.counters["rbytes"], 11);
        assert_eq!(device.counters["wios"], 1);
        assert_eq!(device.local_limits["rbps"], 4096);
        assert!(device.visible_v2_limits.is_empty());
        Ok(())
    }

    #[test]
    fn pagination_uses_numeric_device_order_and_reports_unavailable_files() -> Result<()> {
        let root = tempfile::tempdir()?;
        let mounts = mount(root.path(), "/", "cgroup2", "rw")?;
        let empty = snapshot(b"0::/\n", mounts.as_bytes(), 400, None)?;
        assert_eq!(empty.status, "no_io_files");
        fs::write(
            root.path().join("io.stat"),
            (0..27)
                .rev()
                .map(|n| format!("8:{n} rios=7\n"))
                .collect::<String>(),
        )?;
        let page = snapshot(b"0::/\n", mounts.as_bytes(), 400, None)?;
        assert_eq!(page.devices.len(), PAGE_DEVICES);
        let cursor = page.next_cursor.as_deref().context("缺少下一頁游標")?;
        assert_eq!(cursor, "8:23");
        let page = snapshot(b"0::/\n", mounts.as_bytes(), 400, Some(device_id(cursor)?))?;
        assert_eq!(page.devices.len(), 3);
        assert_eq!(page.devices[0].major_minor, "8:24");
        assert!(page.next_cursor.is_none());
        assert!(read_pressure("some avg10=NaN avg60=0 avg300=0 total=1").is_err());
        Ok(())
    }
}
