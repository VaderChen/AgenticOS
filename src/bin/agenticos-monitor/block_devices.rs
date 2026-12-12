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
pub(super) const LAYOUT_USAGE: &str = "agenticos-monitor block-layout 裝置 [--json]";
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

fn sector_bytes(path: &Path, key: &str) -> Option<u64> {
    // 這兩個核心屬性以 512 位元組為單位，與裝置的邏輯磁區大小分開。
    attribute(path, key)?.parse::<u64>().ok()?.checked_mul(512)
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
        partition_start_bytes: partition.and_then(|_| sector_bytes(path, "start")),
        capacity_bytes: sector_bytes(path, "size"),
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

const PARTITION_LIMIT: usize = 512;

#[derive(PartialEq, Eq, Serialize)]
struct PartitionRange {
    name: String,
    major_minor: String,
    number: u32,
    start_bytes: u64,
    length_bytes: u64,
}

#[derive(Serialize)]
struct ByteRange {
    start_bytes: u64,
    length_bytes: u64,
}

#[derive(Serialize)]
struct Layout {
    disk: String,
    major_minor: String,
    capacity_bytes: u64,
    overlapping_partitions: bool,
    partitions: Vec<PartitionRange>,
    outside_partition_ranges: Vec<ByteRange>,
}

fn partition_ranges(sys: &Path, disk: &Path, capacity: u64) -> Result<Vec<PartitionRange>> {
    let mut partitions = Vec::new();
    for (index, entry) in fs::read_dir(disk)?.enumerate() {
        ensure!(index < SCAN_LIMIT, "磁碟裝置項目過多，無法核對完整配置");
        let entry = entry?;
        if !entry.file_type()?.is_dir() {
            continue;
        }
        let path = entry.path();
        let number = match fs::read_to_string(path.join("partition")) {
            Ok(number) => number.trim().parse::<u32>().context("分割區編號無效")?,
            Err(error) if error.kind() == io::ErrorKind::NotFound => continue,
            Err(error) => return Err(error.into()),
        };
        ensure!(
            number > 0 && partitions.len() < PARTITION_LIMIT,
            "分割區編號或數量超出限制"
        );
        let device = entry
            .file_name()
            .into_string()
            .map_err(|_| anyhow::anyhow!("分割區名稱無效"))?;
        ensure!(
            name(&device) && fs::canonicalize(sys.join("class/block").join(&device))? == path,
            "分割區裝置已變更"
        );
        let major_minor = attribute(&path, "dev")
            .filter(|value| device_number(value))
            .context("無法讀取分割區的主次編號")?;
        let start_bytes = sector_bytes(&path, "start").context("無法讀取分割區起點")?;
        let length_bytes = sector_bytes(&path, "size").context("無法讀取分割區容量")?;
        ensure!(
            length_bytes > 0 && start_bytes <= capacity && length_bytes <= capacity - start_bytes,
            "分割區範圍超出磁碟容量"
        );
        partitions.push(PartitionRange {
            name: device,
            major_minor,
            number,
            start_bytes,
            length_bytes,
        });
    }
    partitions.sort_by_key(|row| (row.start_bytes, row.number));
    Ok(partitions)
}

fn block_layout(sys: &Path, selector: &str) -> Result<Layout> {
    let reference = if device_number(selector) {
        sys.join("dev/block").join(selector)
    } else {
        ensure!(name(selector), "裝置名稱無效");
        sys.join("class/block").join(selector)
    };
    let selected = fs::canonicalize(&reference).context("找不到磁碟裝置")?;
    ensure!(selected.starts_with(sys.join("devices")), "裝置路徑無效");
    let disk = if selected.join("partition").is_file() {
        selected.parent().context("找不到上層磁碟")?
    } else {
        selected.as_path()
    };
    let disk_name = disk
        .file_name()
        .and_then(|part| part.to_str())
        .filter(|part| name(part))
        .context("磁碟名稱無效")?;
    let major_minor = attribute(disk, "dev")
        .filter(|value| device_number(value))
        .context("無法讀取磁碟的主次編號")?;
    let sequence = attribute(disk, "diskseq");
    let capacity = sector_bytes(disk, "size").context("無法讀取磁碟容量")?;
    let partitions = partition_ranges(sys, disk, capacity)?;
    // 重讀配置與裝置識別，分割表或裝置在讀取途中變動時捨棄結果。
    ensure!(
        partitions == partition_ranges(sys, disk, capacity)?
            && fs::canonicalize(reference)? == selected
            && fs::canonicalize(sys.join("class/block").join(disk_name))? == disk
            && attribute(disk, "dev").as_deref() == Some(major_minor.as_str())
            && attribute(disk, "diskseq") == sequence
            && sector_bytes(disk, "size") == Some(capacity),
        "磁碟配置已變更，請重新查詢"
    );

    let mut outside_partition_ranges = Vec::new();
    let mut end = 0;
    let mut overlapping_partitions = false;
    for partition in &partitions {
        let start = partition.start_bytes;
        if start > end {
            outside_partition_ranges.push(ByteRange {
                start_bytes: end,
                length_bytes: start - end,
            });
        }
        overlapping_partitions |= start < end;
        end = end.max(start + partition.length_bytes);
    }
    if end < capacity {
        outside_partition_ranges.push(ByteRange {
            start_bytes: end,
            length_bytes: capacity - end,
        });
    }
    Ok(Layout {
        disk: disk_name.into(),
        major_minor,
        capacity_bytes: capacity,
        overlapping_partitions,
        partitions,
        outside_partition_ranges,
    })
}

pub(super) fn print_layout(args: &[String]) -> Result<()> {
    if args == ["--help"] {
        println!("{LAYOUT_USAGE}");
        return Ok(());
    }
    let (selector, output) = match args {
        [device] => (device, ""),
        [device, output] if matches!(output.as_str(), "--json" | "--ui-events") => {
            (device, output.as_str())
        }
        _ => bail!("{LAYOUT_USAGE}"),
    };
    let layout = block_layout(Path::new("/sys"), selector)?;
    let mut out = io::stdout().lock();
    match output {
        "--json" => {
            serde_json::to_writer(&mut out, &layout)?;
            writeln!(out)?;
        }
        "--ui-events" => {
            writeln!(
                out,
                "BEGIN\tblock-layout\nM\tlayout\t{}\t{}\t{}\t{}",
                layout.disk,
                layout.capacity_bytes,
                layout.major_minor,
                u8::from(layout.overlapping_partitions)
            )?;
            for part in layout.partitions {
                writeln!(
                    out,
                    "M\tpartition_range\t{}\t{}\t{}\t{}",
                    part.name, part.start_bytes, part.length_bytes, part.major_minor
                )?;
            }
            writeln!(out, "END")?;
        }
        _ => {
            writeln!(
                out,
                "{} ({}) · {} B",
                layout.disk, layout.major_minor, layout.capacity_bytes
            )?;
            writeln!(out, "分割區\t主:次編號\t起點（B）\t長度（B）")?;
            for part in layout.partitions {
                writeln!(
                    out,
                    "{}\t{}\t{}\t{}",
                    part.name, part.major_minor, part.start_bytes, part.length_bytes
                )?;
            }
            if layout.overlapping_partitions {
                writeln!(out, "部分分割區的範圍重疊。")?;
            }
            if !layout.outside_partition_ranges.is_empty() {
                writeln!(
                    out,
                    "分割區外範圍（可能包含保留磁區）\t起點（B）\t長度（B）"
                )?;
                for range in layout.outside_partition_ranges {
                    writeln!(out, "\t{}\t{}", range.start_bytes, range.length_bytes)?;
                }
            }
        }
    }
    out.flush()?;
    Ok(())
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
    fn block_layout_maps_offsets_and_merges_overlaps_before_finding_gaps() -> Result<()> {
        let root = tempfile::tempdir()?;
        let sys = root.path().join("sys");
        let disk = sys.join("devices/pci/block/vda");
        let class = sys.join("class/block");
        fs::create_dir_all(&class)?;
        fs::create_dir_all(sys.join("dev/block"))?;
        fs::create_dir_all(disk.join("queue"))?;
        symlink(&disk, class.join("vda"))?;
        fs::write(disk.join("dev"), "252:0")?;
        fs::write(disk.join("diskseq"), "3")?;
        fs::write(disk.join("size"), "32768")?;
        fs::write(disk.join("queue/logical_block_size"), "4096")?;
        for (name, number, start, size) in [
            ("vda2", 2, 2048, 4096),
            ("vda5", 5, 4096, 512),
            ("vda1", 1, 16384, 8192),
        ] {
            let partition = disk.join(name);
            let devno = format!("252:{number}");
            fs::create_dir(&partition)?;
            symlink(&partition, class.join(name))?;
            symlink(&partition, sys.join("dev/block").join(&devno))?;
            fs::write(partition.join("partition"), number.to_string())?;
            fs::write(partition.join("dev"), devno)?;
            fs::write(partition.join("start"), start.to_string())?;
            fs::write(partition.join("size"), size.to_string())?;
        }
        let layout = block_layout(&sys, "252:5")?;
        assert_eq!(layout.disk, "vda");
        assert_eq!(layout.capacity_bytes, 16_777_216);
        assert!(layout.overlapping_partitions);
        assert_eq!(
            layout
                .partitions
                .iter()
                .map(|part| part.name.as_str())
                .collect::<Vec<_>>(),
            ["vda2", "vda5", "vda1"]
        );
        assert_eq!(
            layout
                .outside_partition_ranges
                .iter()
                .map(|gap| (gap.start_bytes, gap.length_bytes))
                .collect::<Vec<_>>(),
            [
                (0, 1_048_576),
                (3_145_728, 5_242_880),
                (12_582_912, 4_194_304)
            ]
        );
        fs::write(disk.join("vda1/size"), "999999")?;
        assert!(block_layout(&sys, "vda").is_err());
        assert!(block_layout(&sys, "../vda").is_err());
        Ok(())
    }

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
