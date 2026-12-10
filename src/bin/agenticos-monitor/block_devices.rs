//! 以核心區塊裝置及當前掛載命名空間建立唯讀清單。
use super::{clean, system_io};
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{
    collections::HashMap,
    fs::{self, File},
    io::{self, Read, Write},
    path::{Path, PathBuf},
};

pub(super) const USAGE: &str = "用法  agenticos-monitor block-devices [all|裝置 [CURSOR]] [--json]";
const SCAN_LIMIT: usize = 4096;
const UI_LIMIT: usize = 128;
const PAGE: usize = 4;
const MOUNT_LIMIT: usize = 4;
const BACKING_LIMIT: usize = 8;
const MOUNT_TABLE_LIMIT: u64 = 2 * 1024 * 1024;

#[derive(Default, Serialize)]
struct Mounts {
    count: usize,
    paths: Vec<Mount>,
}

#[derive(Serialize)]
struct Mount {
    path: String,
    path_truncated: bool,
    filesystem: String,
}

#[derive(Serialize)]
struct Device {
    name: String,
    major_minor: String,
    kind: &'static str,
    parent_disk: Option<String>,
    partition_number: Option<u32>,
    partition_start_bytes: Option<u64>,
    capacity_bytes: Option<u64>,
    model: Option<String>,
    read_only: Option<bool>,
    removable: Option<bool>,
    logical_sector_bytes: Option<u32>,
    physical_sector_bytes: Option<u32>,
    backing_devices: Vec<String>,
    backing_truncated: bool,
    direct_mounts: Option<Mounts>,
}

#[derive(Default, Serialize)]
struct Report {
    devices: Vec<Device>,
    next_cursor: Option<usize>,
    limited: bool,
    skipped: usize,
}

fn name(value: &str) -> bool {
    !value.is_empty()
        && value.len() <= 64
        && value
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b"._-!+".contains(&b))
        && !matches!(value, "." | "..")
}

fn device_number(value: &str) -> bool {
    value
        .split_once(':')
        .is_some_and(|(major, minor)| major.parse::<u32>().is_ok() && minor.parse::<u32>().is_ok())
}

fn attribute(path: &Path, key: &str) -> Option<String> {
    let text = fs::read_to_string(path.join(key)).ok()?;
    let text = text.trim();
    (!text.is_empty()).then(|| text.to_owned())
}

fn flag(path: &Path, key: &str) -> Option<bool> {
    match attribute(path, key)?.as_str() {
        "1" => Some(true),
        "0" => Some(false),
        _ => None,
    }
}

fn read_mounts(path: &Path) -> Option<HashMap<String, Mounts>> {
    let mut bytes = Vec::new();
    File::open(path)
        .ok()?
        .take(MOUNT_TABLE_LIMIT + 1)
        .read_to_end(&mut bytes)
        .ok()?;
    if bytes.len() as u64 > MOUNT_TABLE_LIMIT {
        return None;
    }
    let mut mounts: HashMap<String, Mounts> = HashMap::new();
    for entry in system_io::mount_entries(&bytes) {
        let Ok(device) = std::str::from_utf8(entry.device) else {
            continue;
        };
        if !device_number(device) {
            continue;
        }
        let group = mounts.entry(device.to_owned()).or_default();
        group.count += 1;
        if group.paths.len() < MOUNT_LIMIT {
            let raw = system_io::unescape(entry.path);
            let path = String::from_utf8_lossy(&raw);
            let end = path.floor_char_boundary(512);
            group.paths.push(Mount {
                path: path[..end].into(),
                path_truncated: end != path.len(),
                filesystem: String::from_utf8_lossy(entry.kind).into_owned(),
            });
        }
    }
    Some(mounts)
}

fn backing_devices(path: &Path) -> (Vec<String>, bool) {
    let mut devices = Vec::new();
    if let Ok(entries) = fs::read_dir(path.join("slaves")) {
        for entry in entries.flatten() {
            if let Some(value) = entry.file_name().to_str().filter(|value| name(value)) {
                devices.push(value.to_owned());
                if devices.len() > BACKING_LIMIT {
                    break;
                }
            }
        }
    }
    devices.sort_unstable();
    let truncated = devices.len() > BACKING_LIMIT;
    devices.truncate(BACKING_LIMIT);
    (devices, truncated)
}

fn read_device(
    sys: &Path,
    path: &Path,
    name: String,
    number: String,
    mounts: Option<&mut HashMap<String, Mounts>>,
) -> Option<Device> {
    let partition = attribute(path, "partition").and_then(|value| value.parse().ok());
    let disk = if partition.is_some() {
        path.parent()?
    } else {
        path
    };
    let sector = |key| attribute(disk, key).and_then(|value| value.parse().ok());
    // sysfs 的長度及分割區起點使用 512 位元組單位，與實際邏輯磁區大小無關。
    let bytes = |key| attribute(path, key)?.parse::<u64>().ok()?.checked_mul(512);
    let (backing_devices, backing_truncated) = backing_devices(path);
    let kind = if partition.is_some() {
        "partition"
    } else if !backing_devices.is_empty() {
        "mapped"
    } else if path.starts_with(sys.join("devices/virtual")) {
        "virtual"
    } else {
        "disk"
    };
    let seq = attribute(disk, "diskseq");
    let device = Device {
        name: name.clone(),
        major_minor: number.clone(),
        kind,
        parent_disk: partition.and_then(|_| disk.file_name()?.to_str().map(str::to_owned)),
        partition_number: partition,
        partition_start_bytes: partition.and_then(|_| bytes("start")),
        capacity_bytes: bytes("size"),
        model: attribute(disk, "device/model").or_else(|| attribute(disk, "device/name")),
        read_only: flag(path, "ro"),
        removable: flag(disk, "removable"),
        logical_sector_bytes: sector("queue/logical_block_size"),
        physical_sector_bytes: sector("queue/physical_block_size"),
        backing_devices,
        backing_truncated,
        direct_mounts: mounts.map(|mounts| mounts.remove(&number).unwrap_or_default()),
    };
    let entry = sys.join("class/block").join(&name);
    (fs::canonicalize(entry).ok().as_deref() == Some(path)
        && attribute(path, "dev").as_deref() == Some(number.as_str())
        && attribute(disk, "diskseq") == seq)
        .then_some(device)
}

fn scan(
    sys: &Path,
    mountinfo: &Path,
    filter: &str,
    cursor: usize,
    limit: usize,
    mut emit: impl FnMut(Device) -> Result<()>,
) -> Result<Report> {
    let mut report = Report::default();
    let mut devices = Vec::<(PathBuf, String)>::new();
    for (index, item) in fs::read_dir(sys.join("class/block"))
        .context("無法讀取區塊裝置")?
        .enumerate()
    {
        if index == SCAN_LIMIT {
            report.limited = true;
            break;
        }
        let Ok(item) = item else {
            report.skipped += 1;
            continue;
        };
        let Ok(kernel_name) = item.file_name().into_string() else {
            report.skipped += 1;
            continue;
        };
        if !name(&kernel_name) {
            report.skipped += 1;
            continue;
        }
        if filter != "all" && !filter.contains(':') && filter != kernel_name {
            continue;
        }
        let Ok(path) = fs::canonicalize(item.path()) else {
            report.skipped += 1;
            continue;
        };
        if !path.starts_with(sys.join("devices")) {
            report.skipped += 1;
            continue;
        }
        devices.push((path, kernel_name));
    }
    // 排序實際的 sysfs 路徑，分割區會隨所屬磁碟排列。
    devices.sort_unstable();
    let mut mounts = read_mounts(mountinfo);
    let mut emitted = 0;
    for (index, (path, kernel_name)) in devices.into_iter().enumerate().skip(cursor) {
        let Some(number) = attribute(&path, "dev").filter(|value| device_number(value)) else {
            report.skipped += 1;
            continue;
        };
        if filter.contains(':') && filter != number {
            continue;
        }
        if emitted == limit {
            report.next_cursor = Some(index);
            break;
        }
        let Some(device) = read_device(sys, &path, kernel_name, number, mounts.as_mut()) else {
            report.skipped += 1;
            continue;
        };
        emit(device)?;
        emitted += 1;
    }
    Ok(report)
}

fn ui_device(out: &mut impl Write, d: &Device) -> io::Result<()> {
    let capacity = d.capacity_bytes.map(system_io::size).unwrap_or_default();
    writeln!(
        out,
        "M\titem\t{}\t{capacity}\t{}\t{}\t{}",
        d.name,
        d.major_minor,
        d.kind,
        d.parent_disk.as_deref().unwrap_or("")
    )?;
    let mut row = |key, value: &str| writeln!(out, "M\t{key}\t\t{}\t", clean(value));
    row("block_kind", d.kind)?;
    row("block_number", &d.major_minor)?;
    row("size", &capacity)?;
    if let Some(parent) = &d.parent_disk {
        row("block_parent", parent)?;
    }
    if let Some(model) = &d.model {
        row("block_model", model)?;
    }
    if let Some(n) = d.partition_number {
        row("block_partition_number", &n.to_string())?;
    }
    if let Some(start) = d.partition_start_bytes {
        row("block_start", &format!("{start} B"))?;
    }
    if !d.backing_devices.is_empty() {
        let tail = if d.backing_truncated { " …" } else { "" };
        row(
            "block_backing",
            &format!("{}{tail}", d.backing_devices.join(", ")),
        )?;
    }
    row(
        "access",
        match d.read_only {
            Some(true) => "ro",
            Some(false) => "rw",
            None => "",
        },
    )?;
    row(
        "block_removable",
        match d.removable {
            Some(true) => "1",
            Some(false) => "0",
            None => "",
        },
    )?;
    if let Some(sector) = d.logical_sector_bytes {
        row("block_logical", &format!("{sector} B"))?;
    }
    if let Some(sector) = d.physical_sector_bytes {
        row("block_physical", &format!("{sector} B"))?;
    }
    if let Some(mounts) = &d.direct_mounts {
        row("block_mount_count", &mounts.count.to_string())?;
        for mount in &mounts.paths {
            let tail = if mount.path_truncated { "…" } else { "" };
            row(
                "block_mount",
                &format!("{}{tail} · {}", mount.path, mount.filesystem),
            )?;
        }
    } else {
        row("block_mount_count", "")?;
    }
    out.flush()
}

pub(super) fn print(args: &[String]) -> Result<()> {
    let mode = args.last().map(String::as_str);
    let json = mode == Some("--json");
    let ui = mode == Some("--ui-events");
    let mut filter = "all";
    let mut cursor = 0;
    match &args[..args.len() - usize::from(ui || json)] {
        [] => {}
        [help] if help == "--help" => {
            println!("{USAGE}");
            return Ok(());
        }
        [device] => filter = device,
        [device, offset] => {
            filter = device;
            cursor = offset.parse().context("分頁位置無效")?;
        }
        _ => bail!("{USAGE}"),
    }
    ensure!(name(filter) || device_number(filter), "{USAGE}");
    ensure!(cursor <= SCAN_LIMIT, "分頁位置無效");
    let mut out = io::stdout().lock();
    if ui {
        writeln!(out, "BEGIN\tblock-devices")?;
        out.flush()?;
    } else if !json {
        writeln!(out, "名稱\t主:次編號\t類型\t容量\t上層磁碟\t直接掛載數")?;
    }
    let mut devices = Vec::new();
    let mut report = scan(
        Path::new("/sys"),
        Path::new("/proc/self/mountinfo"),
        filter,
        cursor,
        if ui { UI_LIMIT } else { PAGE },
        |d| {
            if ui {
                ui_device(&mut out, &d)?;
            } else if json {
                devices.push(d);
            } else {
                let capacity = d
                    .capacity_bytes
                    .map(system_io::size)
                    .unwrap_or_else(|| "—".into());
                writeln!(
                    out,
                    "{}\t{}\t{}\t{capacity}\t{}\t{}",
                    d.name,
                    d.major_minor,
                    d.kind,
                    d.parent_disk.as_deref().unwrap_or("—"),
                    d.direct_mounts
                        .map(|m| m.count.to_string())
                        .unwrap_or_else(|| "—".into())
                )?;
            }
            Ok(())
        },
    )?;
    if ui {
        if report.next_cursor.is_some() || report.limited || report.skipped > 0 {
            writeln!(out, "LIMIT")?;
        }
        writeln!(out, "END")?;
    } else if json {
        report.devices = devices;
        serde_json::to_writer(&mut out, &report)?;
        writeln!(out)?;
    } else {
        if let Some(next) = report.next_cursor {
            writeln!(out, "下一頁從 {next} 開始。")?;
        }
        if report.limited || report.skipped > 0 {
            writeln!(out, "部分裝置無法列出。")?;
        }
    }
    out.flush()?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::symlink;

    #[test]
    fn block_device_inventory_keeps_partition_links_and_direct_mounts() -> Result<()> {
        let root = tempfile::tempdir()?;
        let sys = root.path().join("sys");
        let class = sys.join("class/block");
        let disk = sys.join("devices/pci/virtio/block/vda");
        let partition = disk.join("vda1");
        let mapped = sys.join("devices/virtual/block/dm-0");
        for path in [
            &class,
            &partition,
            &mapped.join("slaves"),
            &disk.join("queue"),
        ] {
            fs::create_dir_all(path)?;
        }
        for (name, path, dev) in [
            ("vda", &disk, "252:0"),
            ("vda1", &partition, "252:1"),
            ("dm-0", &mapped, "253:0"),
        ] {
            symlink(path, class.join(name))?;
            fs::write(path.join("dev"), dev)?;
        }
        fs::write(partition.join("partition"), "1")?;
        fs::write(partition.join("start"), "2048")?;
        fs::write(partition.join("size"), "4096")?;
        fs::write(disk.join("queue/logical_block_size"), "4096")?;
        symlink(&partition, mapped.join("slaves/vda1"))?;
        let mounts = root.path().join("mountinfo");
        fs::write(
            &mounts,
            "24 22 252:1 / /mnt/資料\\040庫 rw - ext4 /dev/vda1 rw\n",
        )?;

        let mut devices = Vec::new();
        let report = scan(&sys, &mounts, "all", 0, 2, |device| {
            devices.push(device);
            Ok(())
        })?;
        assert_eq!(report.next_cursor, Some(2));
        assert!(!report.limited && report.skipped == 0);
        assert_eq!(
            (devices[0].name.as_str(), devices[1].name.as_str()),
            ("vda", "vda1")
        );
        let partition = &devices[1];
        assert_eq!(partition.parent_disk.as_deref(), Some("vda"));
        assert_eq!(partition.partition_start_bytes, Some(1_048_576));
        assert_eq!(partition.capacity_bytes, Some(2_097_152));
        assert_eq!(partition.logical_sector_bytes, Some(4096));
        let mount = &partition.direct_mounts.as_ref().unwrap().paths[0];
        assert_eq!(mount.path, "/mnt/資料 庫");
        assert_eq!(mount.filesystem, "ext4");
        let mut wire = Vec::new();
        ui_device(&mut wire, partition)?;
        assert!(String::from_utf8(wire)?.contains("M\tblock_mount\t\t/mnt/資料 庫 · ext4\t"));
        let report = scan(&sys, &mounts, "253:0", 0, 2, |device| {
            assert_eq!(device.kind, "mapped");
            assert_eq!(device.backing_devices, ["vda1"]);
            assert_eq!(device.direct_mounts.unwrap().count, 0);
            Ok(())
        })?;
        assert!(report.next_cursor.is_none());
        Ok(())
    }
}
