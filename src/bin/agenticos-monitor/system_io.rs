use super::clean;
use anyhow::{Context, Result, bail, ensure};
use std::{
    collections::HashMap,
    ffi::{CStr, OsStr},
    fs,
    io::{self, BufRead, Read, Write},
    net::{Ipv4Addr, Ipv6Addr},
    os::fd::{AsRawFd, OwnedFd},
    os::unix::ffi::OsStrExt,
    path::Path,
    time::{Duration, Instant},
};

pub(super) fn size(bytes: u64) -> String {
    let mut n = bytes as f64;
    let mut unit = "B";
    for suffix in ["KiB", "MiB", "GiB", "TiB", "PiB"] {
        if n < 1024. {
            break;
        }
        n /= 1024.;
        unit = suffix;
    }
    if unit == "B" {
        format!("{bytes} B")
    } else {
        format!("{n:.1} {unit}")
    }
}

fn raw_rates(
    previous: Option<&(u64, u64)>,
    now: Option<&(u64, u64)>,
    elapsed: f64,
) -> (Option<u64>, Option<u64>) {
    let rate = |first: u64, last: u64| {
        last.checked_sub(first)
            .filter(|_| elapsed > 0.)
            .map(|v| (v as f64 / elapsed).round() as u64)
    };
    match (previous, now) {
        (Some(a), Some(b)) => (rate(a.0, b.0), rate(a.1, b.1)),
        _ => (None, None),
    }
}
fn shown_rate(rate: Option<u64>) -> String {
    rate.map_or_else(|| "—".into(), |v| format!("{}/s", size(v)))
}
fn rates(previous: Option<&(u64, u64)>, now: Option<&(u64, u64)>, elapsed: f64) -> (String, String) {
    let (rx, tx) = raw_rates(previous, now, elapsed);
    (shown_rate(rx), shown_rate(tx))
}
fn field(out: &mut impl Write, key: &str, value: &str) -> io::Result<()> {
    writeln!(out, "M\t{key}\t\t{}\t", clean(value))
}
fn group(
    out: &mut impl Write,
    id: &str,
    label: &str,
    summary: &str,
    mount: bool,
    details: &[String],
) -> io::Result<()> {
    let action = if mount {
        "\tmount_path"
    } else if details.is_empty() {
        ""
    } else {
        "\t"
    };
    write!(
        out,
        "M\titem\t{}\t{}\t{}{action}",
        clean(label),
        clean(summary),
        clean(id)
    )?;
    for value in details {
        write!(out, "\t{}", clean(value))?;
    }
    writeln!(out)?;
    out.flush()
}

// mountinfo 以八進位表示路徑中的空白、反斜線與控制字元。
pub(super) fn unescape(raw: &[u8]) -> Vec<u8> {
    let mut result = Vec::with_capacity(raw.len());
    let mut i = 0;
    while i < raw.len() {
        if raw[i] == b'\\'
            && i + 3 < raw.len()
            && (b'0'..=b'3').contains(&raw[i + 1])
            && raw[i + 2..i + 4].iter().all(|v| (b'0'..=b'7').contains(v))
        {
            result.push((raw[i + 1] - b'0') * 64 + (raw[i + 2] - b'0') * 8 + (raw[i + 3] - b'0'));
            i += 4;
        } else {
            result.push(raw[i]);
            i += 1;
        }
    }
    result
}
#[cfg(target_os = "linux")]
pub(super) fn fd_mount_id(fd: &impl AsRawFd) -> Result<Option<u64>> {
    use anyhow::Context;
    let info = fs::read_to_string(format!("/proc/self/fdinfo/{}", fd.as_raw_fd()))
        .context("無法讀取核心 fdinfo")?;
    info.lines()
        .find_map(|line| line.strip_prefix("mnt_id:"))
        .map(|value| value.trim().parse())
        .transpose()
        .context("核心 fdinfo 掛載 ID 無效")
}

#[cfg(target_os = "linux")]
fn mount_path(mounts: &[u8], id: u64) -> Option<Vec<u8>> {
    let id = id.to_string();
    mounts.split(|&b| b == b'\n').find_map(|line| {
        let mut fields = line.split(|&b| b == b' ');
        if fields.next()? != id.as_bytes() {
            return None;
        }
        let path = unescape(fields.nth(3)?);
        (path.starts_with(b"/") && !path.contains(&0)).then_some(path)
    })
}

#[cfg(target_os = "linux")]
fn resolve_mount_path(mounts: &[u8], id: u64, expected: Option<&Path>) -> Result<Vec<u8>> {
    use rustix::{
        fs::{self, Mode, OFlags},
        io::Errno,
    };
    let path = mount_path(mounts, id).ok_or(Errno::STALE)?;
    if expected.is_some_and(|p| p.as_os_str().as_bytes() != path) {
        return Err(Errno::STALE.into());
    }
    let fd = fs::open(
        OsStr::from_bytes(&path),
        OFlags::PATH | OFlags::CLOEXEC | OFlags::DIRECTORY | OFlags::NOFOLLOW,
        Mode::empty(),
    )?;
    // 同一個掛載點可能已被其他掛載覆蓋。核對目前實際可以開啟的目錄。
    if fd_mount_id(&fd)? != Some(id) {
        return Err(Errno::STALE.into());
    }
    Ok(path)
}

#[cfg(target_os = "linux")]
pub(super) fn print_mount_path(id: u64, ui: bool, expected: Option<&Path>) -> Result<()> {
    use rustix::io::Errno;
    let path = resolve_mount_path(
        &proc_table(Path::new("/proc/self/mountinfo"))?,
        id,
        expected,
    );
    if !ui {
        println!(
            "{}",
            OsStr::from_bytes(&path?).to_string_lossy().escape_debug()
        );
        return Ok(());
    }
    let mut out = io::stdout().lock();
    match path {
        Ok(path) => {
            write!(out, "V\t")?;
            write_hex(&mut out, &path)?;
            writeln!(out)?;
        }
        Err(error) => {
            let code = match error.downcast_ref::<Errno>().copied() {
                Some(Errno::STALE | Errno::NOENT | Errno::NOTDIR | Errno::LOOP) => "mount_gone",
                Some(Errno::ACCESS | Errno::PERM) => "permission",
                _ => "io",
            };
            writeln!(out, "E\t{code}")?;
        }
    }
    Ok(())
}

#[cfg(target_os = "linux")]
fn removable_mount(path: &Path) -> bool {
    ["/media", "/mnt", "/run/media"]
        .iter()
        .any(|base| path.starts_with(base))
        && !["/media/agenticos-packages", "/mnt/vendor"]
            .iter()
            .any(|base| path.starts_with(base))
}

#[cfg(target_os = "linux")]
fn unmount_volume(id: u64, path: &Path) -> Result<()> {
    use rustix::{
        fs::{self, Mode, OFlags},
        io::Errno,
    };
    use std::path::Component;

    if !removable_mount(path) {
        return Err(Errno::NOTSUP.into());
    }
    let table = proc_table(Path::new("/proc/self/mountinfo"))?;
    if mount_path(&table, id).as_deref() != Some(path.as_os_str().as_bytes()) {
        return Err(Errno::STALE.into());
    }
    let folder = OFlags::PATH | OFlags::DIRECTORY | OFlags::CLOEXEC | OFlags::NOFOLLOW;
    let mut parent = fs::open("/", folder, Mode::empty())?;
    let basename = path.file_name().ok_or(Errno::STALE)?;
    for component in path.parent().ok_or(Errno::STALE)?.components() {
        match component {
            Component::RootDir => {}
            Component::Normal(part) => parent = fs::openat(&parent, part, folder, Mode::empty())?,
            _ => return Err(Errno::STALE.into()),
        }
    }
    let target = fs::openat(&parent, basename, folder, Mode::empty())?;
    if fd_mount_id(&target)? != Some(id) {
        return Err(Errno::STALE.into());
    }
    let mut destination = format!("/proc/self/fd/{}/", parent.as_raw_fd()).into_bytes();
    destination.extend_from_slice(basename.as_bytes());
    let destination = std::ffi::CString::new(destination)?;
    // 固定父目錄並禁止追蹤末段連結。卸載前釋放目標描述元，以免將掛載誤判為忙碌。
    drop(target);
    if unsafe { libc::umount2(destination.as_ptr(), libc::UMOUNT_NOFOLLOW) } != 0 {
        return Err(Errno::from_io_error(&io::Error::last_os_error())
            .unwrap_or(Errno::IO)
            .into());
    }
    Ok(())
}

#[cfg(target_os = "linux")]
pub(super) fn print_volume_unmount(id: u64, path: &Path, ui: bool) -> Result<()> {
    use rustix::io::Errno;
    let code = match unmount_volume(id, path) {
        Ok(()) => {
            println!("{}", if ui { "D" } else { "已卸載磁碟區" });
            return Ok(());
        }
        Err(error) => match error.downcast_ref::<Errno>().copied() {
            Some(Errno::BUSY) => "mount_busy",
            Some(Errno::STALE | Errno::NOENT | Errno::NOTDIR | Errno::LOOP | Errno::INVAL) => {
                "mount_gone"
            }
            Some(Errno::ACCESS | Errno::PERM) => "permission",
            Some(Errno::NOTSUP) => "mount_protected",
            _ => "io",
        },
    };
    if ui {
        println!("E\t{code}");
        return Ok(());
    }
    let notice = match code {
        "mount_busy" => "磁碟區使用中",
        "mount_gone" => "掛載已移除或變更",
        "permission" => "卸載需要管理權限",
        "mount_protected" => "系統掛載位置受保護",
        _ => "無法卸載磁碟區",
    };
    anyhow::bail!("{notice}")
}

#[cfg(target_os = "linux")]
pub(super) fn write_hex(out: &mut impl Write, path: &[u8]) -> io::Result<()> {
    for byte in path {
        write!(out, "{byte:02x}")?;
    }
    Ok(())
}
fn filesystem_stats(path: &OsStr) -> io::Result<rustix::fs::StatVfs> {
    Ok(rustix::fs::statvfs(path)?)
}

#[derive(Debug, PartialEq, serde::Serialize)]
struct CapacityCounts {
    total: Option<u64>,
    used: Option<u64>,
    free: Option<u64>,
    available: Option<u64>,
    restricted: Option<u64>,
}

impl CapacityCounts {
    fn from_units(total: u64, free: u64, available: u64, unit: u64) -> Option<Self> {
        if total == 0 || total == u64::MAX || unit == 0 {
            return None;
        }
        // 未提供的欄位可能是全一位元；負的可用量也不能視為極大的正數。
        let free = (free <= total).then_some(free);
        let available = (available <= free.unwrap_or(total)).then_some(available);
        Some(Self {
            total: total.checked_mul(unit),
            used: free.and_then(|n| (total - n).checked_mul(unit)),
            free: free.and_then(|n| n.checked_mul(unit)),
            available: available.and_then(|n| n.checked_mul(unit)),
            restricted: free.zip(available).and_then(|(f, a)| (f - a).checked_mul(unit)),
        })
    }
}

#[derive(Default)]
struct FilesystemCapacity {
    bytes: Option<CapacityCounts>,
    inodes: Option<CapacityCounts>,
}

impl FilesystemCapacity {
    fn from_stats(s: &rustix::fs::StatVfs) -> Self {
        Self {
            bytes: CapacityCounts::from_units(s.f_blocks, s.f_bfree, s.f_bavail, s.f_frsize),
            inodes: CapacityCounts::from_units(s.f_files, s.f_ffree, s.f_favail, 1),
        }
    }
}

#[cfg(target_os = "linux")]
pub(super) fn print_filesystem_capacity(path: &Path, json: bool) -> Result<()> {
    let s = filesystem_stats(path.as_os_str())?;
    let FilesystemCapacity { bytes, inodes } = FilesystemCapacity::from_stats(&s);
    let read_only = s.f_flag.contains(rustix::fs::StatVfsMountFlags::RDONLY);
    if json {
        println!(
            "{}",
            serde_json::json!({ "bytes": bytes, "inodes": inodes, "read_only": read_only })
        );
    } else {
        println!("掛載模式\t{}", if read_only { "唯讀" } else { "讀寫" });
        println!("單位\t總量\t已用\t全部剩餘\t一般使用者可用\t一般使用者不可用");
        for (label, counts) in [("B", bytes), ("inode", inodes)] {
            if let Some(n) = counts {
                let show = |v: Option<u64>| v.map_or_else(|| "—".into(), |v| v.to_string());
                println!(
                    "{label}\t{}\t{}\t{}\t{}\t{}",
                    show(n.total),
                    show(n.used),
                    show(n.free),
                    show(n.available),
                    show(n.restricted)
                );
            } else {
                println!("{label}\t未提供計量");
            }
        }
    }
    Ok(())
}
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct BlockTiming {
    read_ms: u64,
    write_ms: u64,
    busy_ms: u64,
    weighted_ms: u64,
    in_flight: u64,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(super) struct BlockCounters {
    reads: u64,
    writes: u64,
    sectors: (u64, u64),
    timing: Option<BlockTiming>,
}

#[derive(serde::Serialize)]
pub(super) struct BlockActivity {
    pub(super) read_iops: f64,
    pub(super) write_iops: f64,
    pub(super) read_bytes_per_sec: f64,
    pub(super) write_bytes_per_sec: f64,
    pub(super) avg_read_bytes: Option<f64>,
    pub(super) avg_write_bytes: Option<f64>,
    pub(super) read_await_ms: Option<f64>,
    pub(super) write_await_ms: Option<f64>,
    pub(super) avg_queue_depth: Option<f64>,
    pub(super) busy_percent: Option<f64>,
    pub(super) in_flight: Option<u64>,
    pub(super) timing_available: bool,
}

impl BlockCounters {
    pub(super) fn parse<'a>(fields: impl Iterator<Item = &'a str>) -> Result<Self> {
        let mut values = [0u64; 11];
        let mut count = 0;
        for (slot, value) in values.iter_mut().zip(fields) {
            *slot = value.parse().context("裝置 I/O 計數不是有效的整數")?;
            count += 1;
        }
        match count {
            // 舊核心的分割區統計只有讀寫次數及扇區。
            4 => Ok(Self {
                reads: values[0],
                writes: values[2],
                sectors: (values[1], values[3]),
                timing: None,
            }),
            11 => Ok(Self {
                reads: values[0],
                writes: values[4],
                sectors: (values[2], values[6]),
                timing: Some(BlockTiming {
                    read_ms: values[3],
                    write_ms: values[7],
                    in_flight: values[8],
                    busy_ms: values[9],
                    weighted_ms: values[10],
                }),
            }),
            _ => bail!("裝置統計欄位不完整"),
        }
    }

    fn bytes(self) -> Option<(u64, u64)> {
        Some((
            self.sectors.0.checked_mul(512)?,
            self.sectors.1.checked_mul(512)?,
        ))
    }

    pub(super) fn activity(self, after: Self, elapsed: Duration) -> Result<BlockActivity> {
        ensure!(!elapsed.is_zero(), "取樣時間必須大於零");
        let seconds = elapsed.as_secs_f64();
        let millis = seconds * 1000.;
        let delta = |a: u64, b: u64| b.checked_sub(a).context("裝置 I/O 計數已重設，請重新取樣");
        let reads = delta(self.reads, after.reads)?;
        let writes = delta(self.writes, after.writes)?;
        let read_bytes = delta(self.sectors.0, after.sectors.0)? as f64 * 512.;
        let write_bytes = delta(self.sectors.1, after.sectors.1)? as f64 * 512.;
        let mut activity = BlockActivity {
            read_iops: reads as f64 / seconds,
            write_iops: writes as f64 / seconds,
            read_bytes_per_sec: read_bytes / seconds,
            write_bytes_per_sec: write_bytes / seconds,
            avg_read_bytes: (reads > 0).then(|| read_bytes / reads as f64),
            avg_write_bytes: (writes > 0).then(|| write_bytes / writes as f64),
            read_await_ms: None,
            write_await_ms: None,
            avg_queue_depth: None,
            busy_percent: None,
            in_flight: None,
            timing_available: after.timing.is_some(),
        };
        match (self.timing, after.timing) {
            (Some(a), Some(b)) => {
                let read_ms = delta(a.read_ms, b.read_ms)?;
                let write_ms = delta(a.write_ms, b.write_ms)?;
                activity.read_await_ms = (reads > 0).then(|| read_ms as f64 / reads as f64);
                activity.write_await_ms = (writes > 0).then(|| write_ms as f64 / writes as f64);
                activity.avg_queue_depth =
                    Some(delta(a.weighted_ms, b.weighted_ms)? as f64 / millis);
                activity.busy_percent = Some(delta(a.busy_ms, b.busy_ms)? as f64 / millis * 100.);
                activity.in_flight = Some(b.in_flight);
            }
            (None, None) => {}
            _ => bail!("取樣期間裝置統計格式已變更，請重新查詢"),
        }
        Ok(activity)
    }
}

pub(super) fn proc_table(path: &Path) -> io::Result<Vec<u8>> {
    // procfs 不提供表格長度，先留 4 KiB 以免從幾十個位元組逐次擴充。
    let mut bytes = Vec::with_capacity(4096);
    fs::File::open(path)?.read_to_end(&mut bytes)?;
    Ok(bytes)
}

#[derive(Default)]
struct DiskCounters {
    direct_limit: usize,
    retry_after: Option<Instant>,
    previous: BlockSamples,
}

type BlockSamples = HashMap<String, BlockCounters>;

impl DiskCounters {
    fn sample(
        &mut self,
        devices: &HashMap<(&str, &str), &str>,
        sys_block: &Path,
        diskstats: &Path,
    ) -> BlockSamples {
        let mut counts = BlockSamples::with_capacity(devices.len());
        if devices.is_empty() {
            return counts;
        }
        if devices.len() <= self.direct_limit
            && self.retry_after.is_none_or(|t| Instant::now() >= t)
        {
            let mut line = String::new();
            for &dev in devices.values() {
                line.clear();
                if fs::File::open(sys_block.join(dev).join("stat"))
                    .and_then(|file| io::BufReader::with_capacity(512, file).read_line(&mut line))
                    .is_ok()
                    && let Ok(counters) = BlockCounters::parse(line.split_ascii_whitespace())
                {
                    counts.insert(dev.to_owned(), counters);
                }
            }
            if counts.len() == devices.len() {
                return counts;
            }
            // 部分容器只提供 diskstats。當輪即回退，之後再嘗試 sysfs。
            self.retry_after = Some(Instant::now() + Duration::from_secs(30));
        }
        if let Ok(table) = proc_table(diskstats) {
            let mut rows = 0;
            for line in String::from_utf8_lossy(&table).lines() {
                rows += 1;
                let mut fields = line.split_ascii_whitespace();
                if let (Some(major), Some(minor), Some(_name)) =
                    (fields.next(), fields.next(), fields.next())
                    && let Some(&dev) = devices.get(&(major, minor))
                    && let Ok(counters) = BlockCounters::parse(fields)
                {
                    counts.insert(dev.to_owned(), counters);
                }
            }
            // 只在掛載裝置占整表的小部分時逐檔讀取，並限制每次開檔數。
            self.direct_limit = (rows / 4).min(8);
        }
        counts
    }
}
fn mount_field_separator(byte: &u8) -> bool { *byte == b' ' }

pub(super) struct MountEntry<'a> {
    pub(super) id: &'a [u8],
    #[cfg(target_os = "linux")]
    parent: &'a [u8],
    pub(super) device: &'a [u8],
    #[cfg(target_os = "linux")]
    pub(super) root: &'a [u8],
    pub(super) path: &'a [u8],
    options: &'a [u8],
    tags: std::slice::Split<'a, u8, fn(&u8) -> bool>,
    pub(super) kind: &'a [u8],
    pub(super) source: &'a [u8],
    super_options: &'a [u8],
}

#[derive(Default)]
pub(super) struct MountPropagation {
    pub(super) peer_group: Option<u64>,
    pub(super) master_group: Option<u64>,
    pub(super) propagate_from: Option<u64>,
    unbindable: bool,
}

impl MountPropagation {
    pub(super) fn mode(&self) -> &'static str {
        match (self.unbindable, self.peer_group.is_some(), self.master_group.is_some()) {
            (true, _, _) => "unbindable",
            (_, true, true) => "shared+slave",
            (_, true, false) => "shared",
            (_, false, true) => "slave",
            _ => "private",
        }
    }
}

impl<'a> MountEntry<'a> {
    pub(super) fn parse(line: &'a [u8]) -> Option<Self> {
        let mut fields = line.split(mount_field_separator as fn(&u8) -> bool);
        let id = fields.next()?;
        let _parent = fields.next()?;
        let device = fields.next()?;
        let _root = fields.next()?;
        let path = fields.next()?;
        let options = fields.next()?;
        let tags = fields.clone();
        if !fields.any(|field| field == b"-") {
            return None;
        }
        Some(MountEntry {
            id,
            #[cfg(target_os = "linux")]
            parent: _parent,
            device,
            #[cfg(target_os = "linux")]
            root: _root,
            path,
            options,
            tags,
            kind: fields.next()?,
            source: fields.next()?,
            super_options: fields.next()?,
        })
    }

    pub(super) fn read_only_modes(&self) -> (Option<bool>, Option<bool>) {
        let mode = |options: &[u8]| {
            options.split(|&b| b == b',').find_map(|item| match item {
                b"ro" => Some(true),
                b"rw" => Some(false),
                _ => None,
            })
        };
        (mode(self.options), mode(self.super_options))
    }

    pub(super) fn propagation(&self) -> Result<MountPropagation> {
        let mut tags = MountPropagation::default();
        for field in self.tags.clone().take_while(|field| *field != b"-") {
            if field == b"unbindable" {
                tags.unbindable = true;
            }
            let Some(separator) = field.iter().position(|&b| b == b':') else { continue };
            let target = match &field[..separator] {
                b"shared" => &mut tags.peer_group,
                b"master" => &mut tags.master_group,
                b"propagate_from" => &mut tags.propagate_from,
                _ => continue,
            };
            *target = Some(std::str::from_utf8(&field[separator + 1..])?.parse()
                .context("mountinfo 傳播群組 ID 無效")?);
        }
        Ok(tags)
    }
}

pub(super) fn mount_entries(table: &[u8]) -> impl Iterator<Item = MountEntry<'_>> {
    table.split(|&b| b == b'\n').filter_map(MountEntry::parse)
}

fn write_disk_access(out: &mut impl Write, entry: &MountEntry<'_>) -> io::Result<()> {
    let (mount, filesystem) = entry.read_only_modes();
    let effective = match (mount, filesystem) {
        (Some(true), _) | (_, Some(true)) => Some(true),
        (Some(false), Some(false)) => Some(false),
        _ => None,
    };
    let mode = |value| match value {
        Some(true) => "ro",
        Some(false) => "rw",
        None => "unknown",
    };
    let propagation = entry.propagation().map_or("unknown", |tags| tags.mode());
    writeln!(out, "M\taccess\t\t{}\t\tmount_policy\t{}\t{}\t{propagation}",
        mode(effective), mode(mount), mode(filesystem))
}

#[cfg(target_os = "linux")]
fn volume_entries(table: &[u8]) -> Vec<(MountEntry<'_>, Vec<u8>, bool)> {
    let entries = mount_entries(table).collect::<Vec<_>>();
    let paths: HashMap<_, _> = entries.iter().map(|entry| (entry.id, entry.path)).collect();
    let covered = entries
        .iter()
        .filter_map(|entry| (paths.get(entry.parent) == Some(&entry.path)).then_some(entry.parent))
        .collect::<std::collections::HashSet<_>>();
    let mut volumes = entries
        .into_iter()
        .filter_map(|entry| {
            if covered.contains(entry.id) || !entry.path.starts_with(b"/") || entry.path == b"/" {
                return None;
            }
            let path = unescape(entry.path);
            let target = Path::new(OsStr::from_bytes(&path));
            if path.contains(&0)
                || [
                    "/boot",
                    "/dev",
                    "/etc",
                    "/proc",
                    "/sys",
                    "/usr",
                    "/opt/agenticos",
                    "/run/agenticos",
                ]
                .iter()
                .any(|prefix| target.starts_with(prefix))
            {
                return None;
            }
            let network = matches!(
                entry.kind,
                b"nfs"
                    | b"nfs4"
                    | b"cifs"
                    | b"smb3"
                    | b"ceph"
                    | b"afs"
                    | b"fuse.sshfs"
                    | b"fuse.glusterfs"
                    | b"fuse.rclone"
                    | b"fuse.davfs"
            );
            let media = ["/media", "/mnt", "/run/media"]
                .iter()
                .any(|prefix| target.starts_with(prefix));
            let storage = !entry.device.starts_with(b"0:")
                || entry.source.starts_with(b"/dev/")
                || matches!(entry.kind, b"zfs" | b"virtiofs" | b"9p" | b"vboxsf");
            (entry.kind != b"autofs" && (network || storage || media))
                .then_some((entry, path, network))
        })
        .collect::<Vec<_>>();
    volumes.sort_unstable_by(|left, right| left.1.cmp(&right.1));
    volumes
}

#[cfg(target_os = "linux")]
pub(super) fn block_in_use(table: &[u8], device: &str, disk: &str) -> bool {
    if device.is_empty() || disk.is_empty() {
        return true;
    }
    let sys = Path::new("/sys/dev/block");
    let physical = fs::canonicalize(sys.join(disk)).ok();
    mount_entries(table).any(|entry| {
        if entry.device == device.as_bytes() || entry.device == disk.as_bytes() {
            return true;
        }
        let path = Path::new(OsStr::from_bytes(entry.path));
        let protected = path == Path::new("/")
            || ["/boot", "/media/agenticos-packages", "/mnt/vendor"]
                .iter()
                .any(|base| path.starts_with(base));
        protected
            && physical.as_ref().is_some_and(|physical| {
                fs::canonicalize(sys.join(OsStr::from_bytes(entry.device)))
                    .is_ok_and(|node| node.starts_with(physical))
            })
    })
}

#[cfg(target_os = "linux")]
pub(super) fn print_volumes(ui: bool, json: bool, external: bool) -> Result<()> {
    // 桌面讀取上限為 64 KiB，末列可用來提示尚有其他位置。
    const UI_BYTES: usize = 60 * 1024;
    const UI_ROWS: usize = 128;
    let table = proc_table(Path::new("/proc/self/mountinfo"))?;
    let mut out = io::stdout().lock();
    let mut rows = Vec::new();
    let mut bytes = 2;
    let mut displayed = 0;
    if ui {
        writeln!(out, "V")?;
    } else if !json {
        writeln!(out, "ID\tKIND\tFILESYSTEM\tACCESS\tPATH")?;
    }
    for (entry, path, network) in volume_entries(&table) {
        let Ok(id) = String::from_utf8_lossy(entry.id).parse::<u64>() else {
            continue;
        };
        if ui {
            let name = Path::new(OsStr::from_bytes(&path))
                .file_name()
                .unwrap_or(OsStr::from_bytes(&path));
            let text = name.to_string_lossy();
            let label = clean(&text);
            let mut line = Vec::new();
            write!(line, "{id}\t{}\t", if network { 'n' } else { 'd' })?;
            write_hex(&mut line, &path)?;
            writeln!(line, "\t{label}")?;
            if displayed == UI_ROWS || bytes + line.len() > UI_BYTES {
                writeln!(out, "+")?;
                return Ok(());
            }
            bytes += line.len();
            displayed += 1;
            out.write_all(&line)?;
        } else {
            let path = String::from_utf8_lossy(&path);
            let kind = if network { "network" } else { "storage" };
            let filesystem = String::from_utf8_lossy(entry.kind);
            let access = if entry
                .options
                .split(|&b| b == b',')
                .any(|flag| flag == b"ro")
            {
                "ro"
            } else {
                "rw"
            };
            if json {
                rows.push(serde_json::json!({"id": id, "path": path, "kind": kind,
                    "filesystem": filesystem, "access": access}));
            } else {
                writeln!(
                    out,
                    "{id}\t{kind}\t{filesystem}\t{access}\t{}",
                    path.escape_debug()
                )?;
            }
        }
    }
    if external && unsafe { libc::geteuid() } == 0 {
        for volume in super::external_volumes::scan(&table).unwrap_or_default() {
            let mut line = Vec::new();
            write!(line, "0\te\t")?;
            write_hex(&mut line, volume.path.as_bytes())?;
            writeln!(line, "\t{}\t{}", volume.token, volume.label)?;
            if displayed == UI_ROWS || bytes + line.len() > UI_BYTES {
                writeln!(out, "+")?;
                break;
            }
            bytes += line.len();
            displayed += 1;
            out.write_all(&line)?;
        }
    }
    if json {
        serde_json::to_writer(&mut out, &rows)?;
        writeln!(out)?;
    }
    Ok(())
}

fn disk_activity_values(
    before: Option<BlockCounters>,
    after: BlockCounters,
    elapsed: Duration,
) -> [String; 8] {
    let activity = before.and_then(|first| first.activity(after, elapsed).ok());
    let decimal = |value: Option<f64>, unit: &str| {
        value.map_or_else(|| "—".into(), |v| format!("{v:.2}{unit}"))
    };
    let measured = activity.as_ref();
    [
        decimal(measured.and_then(|a| a.busy_percent), "%"),
        decimal(measured.and_then(|a| a.read_await_ms), " ms"),
        decimal(measured.and_then(|a| a.write_await_ms), " ms"),
        decimal(measured.and_then(|a| a.avg_queue_depth), ""),
        after
            .timing
            .map_or_else(|| "—".into(), |t| t.in_flight.to_string()),
        decimal(measured.map(|a| a.read_iops + a.write_iops), ""),
        decimal(measured.and_then(|a| a.avg_read_bytes).map(|n| n / 1024.), " KiB"),
        decimal(measured.and_then(|a| a.avg_write_bytes).map(|n| n / 1024.), " KiB"),
    ]
}

fn write_disk_capacity(out: &mut impl Write, data: &FilesystemCapacity) -> io::Result<()> {
    let bytes = data.bytes.as_ref();
    let free = bytes.and_then(|n| n.free);
    let available = bytes.and_then(|n| n.available);
    let restricted = bytes.and_then(|n| n.restricted);
    let inodes = data.inodes.as_ref();
    let space = |n: Option<u64>| n.map_or_else(|| "—".into(), size);
    let count = |n: Option<u64>| n.map_or_else(|| "—".into(), |value| value.to_string());

    // 沿用總容量列，避免每次取樣為每個掛載點配置更多紀錄。
    writeln!(
        out,
        "M\tsize\t\t{}\t\tcapacity\t{}\t{}\t{}\t{}\t{}",
        space(bytes.and_then(|n| n.total)),
        space(free),
        space(restricted),
        count(inodes.and_then(|n| n.total)),
        count(inodes.and_then(|n| n.used)),
        count(inodes.and_then(|n| n.available)),
    )?;
    field(out, "used", &space(bytes.and_then(|n| n.used)))?;
    field(out, "avail", &space(available))
}

fn disks(
    out: &mut impl Write,
    elapsed: Duration,
    mut counters: Option<&mut DiskCounters>,
) -> Result<()> {
    let mounts = proc_table(Path::new("/proc/self/mountinfo"))?;
    let mut entries = Vec::new();
    for entry in mount_entries(&mounts) {
        let device = String::from_utf8_lossy(entry.device);
        let kind = String::from_utf8_lossy(entry.kind);
        if entry.path != b"/"
            && device.starts_with("0:")
            && !entry.source.starts_with(b"/dev/")
            && !matches!(
                &*kind,
                "overlay" | "nfs" | "nfs4" | "cifs" | "smb3" | "zfs" | "9p" | "virtiofs" | "applefs"
            )
            && !kind.starts_with("fuse.")
        {
            continue;
        }
        entries.push((unescape(entry.path), device, kind, entry));
    }
    entries.sort_by(|a, b| a.0.cmp(&b.0));
    let next = counters
        .as_deref_mut()
        .map_or_else(BlockSamples::new, |counters| {
            let devices = entries
                .iter()
                .filter_map(|(_, dev, ..)| {
                    let id = dev.split_once(':')?;
                    (id.0 != "0").then_some((id, dev.as_ref()))
                })
                .collect();
            counters.sample(
                &devices,
                Path::new("/sys/dev/block"),
                Path::new("/proc/diskstats"),
            )
        });
    for (mount, dev, kind, entry) in entries {
        let data = filesystem_stats(OsStr::from_bytes(&mount))
            .as_ref()
            .map(FilesystemCapacity::from_stats)
            .unwrap_or_default();
        let label = String::from_utf8_lossy(&mount);
        let summary = data
            .bytes
            .as_ref()
            .and_then(|n| n.used.zip(n.total))
            .map_or_else(
                || "—".into(),
                |(used, total)| format!("{} / {}", size(used), size(total)),
            );
        let opens_in_files = cfg!(target_os = "linux")
            && fs::symlink_metadata(Path::new(OsStr::from_bytes(&mount)))
                .is_ok_and(|metadata| metadata.is_dir());
        let before = counters
            .as_ref()
            .and_then(|c| c.previous.get(&*dev))
            .copied();
        let after = next.get(&*dev).copied();
        let activity = after.map(|sample| disk_activity_values(before, sample, elapsed));
        group(
            out,
            &String::from_utf8_lossy(entry.id),
            &label,
            &summary,
            opens_in_files,
            activity.as_ref().map_or(&[], |values| &values[..6]),
        )?;
        field(out, "mount", &label)?;
        field(out, "device", &String::from_utf8_lossy(&unescape(entry.source)))?;
        field(out, "fs", &kind)?;
        write_disk_access(out, &entry)?;
        write_disk_capacity(out, &data)?;
        if let Some((total, used, available)) = data.bytes.as_ref()
            .and_then(|capacity| Some((capacity.total?, capacity.used?, capacity.available?)))
        {
            writeln!(out, "M\tspace_bytes\t\t{total}\t\tbytes\t{used}\t{available}")?;
        }
        field(out, "mount_options", &String::from_utf8_lossy(entry.options))?;
        let (read, write) = rates(
            before.and_then(BlockCounters::bytes).as_ref(),
            after.and_then(BlockCounters::bytes).as_ref(),
            elapsed.as_secs_f64(),
        );
        // 沿用讀寫速率列的額外欄位，舊版桌面仍可讀取原本的速率。
        for (index, key, rate) in [(6, "read", &read), (7, "write", &write)] {
            if let Some(values) = &activity {
                writeln!(out, "M\t{key}\t\t{}\t\trequest_size\t{}", clean(rate), values[index])?;
            } else {
                field(out, key, rate)?;
            }
        }
    }
    if let Some(counters) = counters {
        counters.previous = next;
    }
    Ok(())
}
#[derive(Default)]
struct InterfaceAddresses {
    index: Option<i32>,
    hardware: Option<String>,
    ips: Vec<(String, Option<Ipv4Addr>)>,
}

fn addresses() -> Option<HashMap<String, InterfaceAddresses>> {
    let mut result = HashMap::<String, InterfaceAddresses>::new();
    let mut head = std::ptr::null_mut();
    if unsafe { libc::getifaddrs(&mut head) } != 0 {
        return None;
    }
    let mut ptr = head;
    while !ptr.is_null() {
        let a = unsafe { &*ptr };
        ptr = a.ifa_next;
        if a.ifa_addr.is_null() || a.ifa_name.is_null() {
            continue;
        }
        let family = unsafe { (*a.ifa_addr).sa_family } as i32;
        let name = unsafe { CStr::from_ptr(a.ifa_name) }.to_string_lossy();
        let entry = result.entry(name.into_owned()).or_default();
        let ip = match family {
            #[cfg(target_os = "linux")]
            libc::AF_PACKET => {
                use std::fmt::Write as _;
                let link = unsafe { &*a.ifa_addr.cast::<libc::sockaddr_ll>() };
                entry.index = (link.sll_ifindex > 0).then_some(link.sll_ifindex);
                // 長於 sockaddr_ll 固定欄位的位址由 sysfs 完整提供。
                if let Some((first, rest)) = link
                    .sll_addr
                    .get(..usize::from(link.sll_halen))
                    .and_then(|bytes| bytes.split_first())
                {
                    let mut address = format!("{first:02x}");
                    for byte in rest {
                        write!(address, ":{byte:02x}").unwrap();
                    }
                    entry.hardware = Some(address);
                }
                continue;
            }
            libc::AF_INET => Ipv4Addr::from(
                unsafe { (*(a.ifa_addr as *const libc::sockaddr_in)).sin_addr.s_addr }
                    .to_ne_bytes(),
            )
            .to_string(),
            libc::AF_INET6 => Ipv6Addr::from(unsafe {
                (*(a.ifa_addr as *const libc::sockaddr_in6))
                    .sin6_addr
                    .s6_addr
            })
            .to_string(),
            _ => continue,
        };
        let mask = (!a.ifa_netmask.is_null() && family == libc::AF_INET
            && unsafe { (*a.ifa_netmask).sa_family } as i32 == libc::AF_INET)
            .then(|| Ipv4Addr::from(unsafe {
                (*a.ifa_netmask.cast::<libc::sockaddr_in>()).sin_addr.s_addr.to_ne_bytes()
            }));
        entry.ips.push((ip, mask));
    }
    unsafe { libc::freeifaddrs(head) };
    Some(result)
}
#[derive(serde::Serialize, Debug, PartialEq)]
struct NetCounters<'a> {
    interface: &'a str,
    rx_bytes: u64,
    rx_packets: u64,
    rx_errors: u64,
    rx_dropped: u64,
    tx_bytes: u64,
    tx_packets: u64,
    tx_errors: u64,
    tx_dropped: u64,
}

fn net_counters(input: &str) -> Vec<NetCounters<'_>> {
    input
        .lines()
        .filter_map(|line| {
            let (name, values) = line.trim().rsplit_once(':')?;
            let mut fields = values.split_ascii_whitespace();
            let mut number = || fields.next()?.parse::<u64>().ok();
            let (rx_bytes, rx_packets, rx_errors, rx_dropped) =
                (number()?, number()?, number()?, number()?);
            let tx_bytes = fields.nth(4)?.parse().ok()?;
            let row = NetCounters {
                interface: name,
                rx_bytes,
                rx_packets,
                rx_errors,
                rx_dropped,
                tx_bytes,
                tx_packets: fields.next()?.parse().ok()?,
                tx_errors: fields.next()?.parse().ok()?,
                tx_dropped: fields.next()?.parse().ok()?,
            };
            fields.nth(3)?;
            Some(row)
        })
        .collect()
}

type Counts = HashMap<String, TrafficSample>;

struct TrafficSample {
    index: Option<u32>,
    mac: Option<String>,
    bytes: (u64, u64),
    packets: (u64, u64),
}

#[derive(serde::Serialize, Default, Debug, PartialEq)]
struct TrafficRates {
    rx_bytes_per_second: Option<u64>,
    tx_bytes_per_second: Option<u64>,
    rx_packets_per_second: Option<u64>,
    tx_packets_per_second: Option<u64>,
}

impl TrafficSample {
    fn new(row: &NetCounters<'_>, link: &Link) -> Self {
        Self {
            index: link.index,
            mac: link.mac.clone(),
            bytes: (row.rx_bytes, row.tx_bytes),
            packets: (row.rx_packets, row.tx_packets),
        }
    }

    fn rates(&self, previous: Option<&Self>, elapsed: f64) -> TrafficRates {
        // 同名的替換介面不可沿用舊計數。各方向獨立判斷計數是否倒退。
        let Some(old) = previous.filter(|old| {
            self.index.is_some() && self.index == old.index && self.mac == old.mac
        }) else {
            return TrafficRates::default();
        };
        let (rx_bytes_per_second, tx_bytes_per_second) =
            raw_rates(Some(&old.bytes), Some(&self.bytes), elapsed);
        let (rx_packets_per_second, tx_packets_per_second) =
            raw_rates(Some(&old.packets), Some(&self.packets), elapsed);
        TrafficRates {
            rx_bytes_per_second,
            tx_bytes_per_second,
            rx_packets_per_second,
            tx_packets_per_second,
        }
    }
}

pub(super) fn print_net_rates(json: bool) -> Result<()> {
    let mut network = Network::default();
    let mut prev = Counts::new();
    let table = proc_table(Path::new("/proc/net/dev"))?;
    let start = Instant::now();
    for row in network.read_links(&table, true)? {
        prev.insert(row.interface.to_owned(), TrafficSample::new(&row, &network.links[row.interface]));
    }
    std::thread::sleep(Duration::from_secs(1).saturating_sub(start.elapsed()));
    let table = proc_table(Path::new("/proc/net/dev"))?;
    let elapsed = start.elapsed().as_secs_f64();
    let mut interfaces = Vec::new();
    for row in network.read_links(&table, true)? {
        let sample = TrafficSample::new(&row, &network.links[row.interface]);
        let rates = sample.rates(prev.get(row.interface), elapsed);
        interfaces.push((row.interface, rates));
    }
    if json {
        #[derive(serde::Serialize)]
        struct Reading<'a> {
            interface: &'a str,
            #[serde(flatten)]
            rates: TrafficRates,
        }
        let readings: Vec<_> = interfaces.into_iter()
            .map(|(interface, rates)| Reading { interface, rates }).collect();
        println!("{}", serde_json::json!({"elapsed_seconds":elapsed,"interfaces":readings}));
    } else {
        println!("IFACE\tRX_BYTES/s\tTX_BYTES/s\tRX_PACKETS/s\tTX_PACKETS/s");
        let number = |v: Option<u64>| v.map_or_else(|| "—".to_owned(), |n| n.to_string());
        for (name, r) in interfaces {
            println!("{}\t{}\t{}\t{}\t{}", clean(name), number(r.rx_bytes_per_second),
                number(r.tx_bytes_per_second), number(r.rx_packets_per_second),
                number(r.tx_packets_per_second));
        }
    }
    Ok(())
}

pub(super) fn print_net_counters(json: bool) -> Result<()> {
    let table = proc_table(Path::new("/proc/net/dev"))?;
    let rows = net_counters(std::str::from_utf8(&table)?);
    if json {
        println!("{}", serde_json::to_string(&rows)?);
    } else {
        println!(
            "IFACE\tRX_BYTES\tRX_PACKETS\tRX_ERRORS\tRX_DROPPED\tTX_BYTES\tTX_PACKETS\tTX_ERRORS\tTX_DROPPED"
        );
        for r in rows {
            println!(
                "{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}",
                r.interface,
                r.rx_bytes,
                r.rx_packets,
                r.rx_errors,
                r.rx_dropped,
                r.tx_bytes,
                r.tx_packets,
                r.tx_errors,
                r.tx_dropped
            );
        }
    }
    Ok(())
}

#[cfg(target_os = "linux")]
fn link_events() -> Option<OwnedFd> {
    use std::os::fd::FromRawFd;
    let raw = unsafe {
        libc::socket(
            libc::AF_NETLINK,
            libc::SOCK_RAW | libc::SOCK_CLOEXEC | libc::SOCK_NONBLOCK,
            libc::NETLINK_ROUTE,
        )
    };
    if raw < 0 {
        return None;
    }
    let fd = unsafe { OwnedFd::from_raw_fd(raw) };
    let mut addr: libc::sockaddr_nl = unsafe { std::mem::zeroed() };
    addr.nl_family = libc::AF_NETLINK as _;
    addr.nl_groups = (libc::RTMGRP_LINK | libc::RTMGRP_IPV4_IFADDR | libc::RTMGRP_IPV6_IFADDR) as _;
    let ret = unsafe {
        libc::bind(
            raw,
            (&raw const addr).cast(),
            std::mem::size_of_val(&addr) as _,
        )
    };
    (ret == 0).then_some(fd)
}

#[derive(Default)]
struct Network {
    events: Option<OwnedFd>,
    links: HashMap<String, Link>,
    refresh_at: Option<Instant>,
    dns: String,
}
struct Link {
    index: Option<u32>,
    physical: bool,
    id: String,
    state: String,
    mac: Option<String>,
    addresses: Vec<(String, Option<Ipv4Addr>)>,
    kind: &'static str,
    carrier: Option<bool>,
    speed: Option<u32>,
    duplex: Option<&'static str>,
    mtu: Option<u32>,
}
const IO_SAMPLE_INTERVAL: Duration = Duration::from_secs(2);
const MIN_LINK_SAMPLE_INTERVAL: Duration = Duration::from_millis(200);

impl Network {
    fn changed(&mut self) -> bool {
        let Some(fd) = &self.events else { return true };
        // 通知僅用來標記資料失效。丟失通知或連續事件都會重新取得完整快照。
        let mut byte = 0u8;
        let mut changed = false;
        for _ in 0..64 {
            let n = unsafe {
                libc::recv(
                    fd.as_raw_fd(),
                    (&raw mut byte).cast(),
                    1,
                    libc::MSG_DONTWAIT,
                )
            };
            if n >= 0 {
                changed = true;
                continue;
            }
            match io::Error::last_os_error().raw_os_error() {
                Some(libc::ENOBUFS) => changed = true,
                Some(libc::EINTR) => continue,
                Some(libc::EAGAIN) => return changed,
                _ => {
                    self.events = None;
                    return true;
                }
            }
        }
        true
    }

    fn wait(&self, sampled_at: Instant) {
        let deadline = Instant::now() + IO_SAMPLE_INTERVAL;
        if let Some(fd) = &self.events {
            let mut poller = libc::pollfd {
                fd: fd.as_raw_fd(),
                events: libc::POLLIN,
                revents: 0,
            };
            loop {
                let remaining = deadline.saturating_duration_since(Instant::now());
                let timeout = remaining.as_nanos().div_ceil(1_000_000) as libc::c_int;
                let ready = unsafe { libc::poll(&mut poller, 1, timeout) };
                if ready > 0 {
                    // 讓同一輪 DHCP、IPv6 與鏈路通知一起取樣，避免密集重繪。
                    std::thread::sleep(
                        MIN_LINK_SAMPLE_INTERVAL.saturating_sub(sampled_at.elapsed()),
                    );
                    return;
                }
                if ready == 0 {
                    return;
                }
                if remaining.is_zero()
                    || io::Error::last_os_error().kind() != io::ErrorKind::Interrupted
                {
                    break;
                }
            }
        }
        std::thread::sleep(deadline.saturating_duration_since(Instant::now()));
    }

    fn read_links<'a>(&mut self, table: &'a [u8], changed: bool) -> Result<Vec<NetCounters<'a>>> {
        let mut rows = net_counters(std::str::from_utf8(table)?);
        let now = Instant::now();
        if changed
            || self.refresh_at.is_none_or(|deadline| now >= deadline)
            || rows.len() != self.links.len()
            || rows.iter().any(|r| !self.links.contains_key(r.interface))
        {
            let interfaces = addresses();
            let mut complete = interfaces.is_some();
            let mut interfaces = interfaces.unwrap_or_default();
            self.links.clear();
            #[cfg(target_os = "linux")]
            {
                self.dns = agenticos::monitor::dns::read().map_or_else(|_| String::new(), |dns| {
                    dns.nameservers
                        .iter()
                        .take(2)
                        .map(|server| server.address.as_str())
                        .collect::<Vec<_>>()
                        .join(" · ")
                });
            }
            for r in &rows {
                let name = r.interface;
                let dir = Path::new("/sys/class/net").join(name);
                let attr = |key| {
                    fs::read_to_string(dir.join(key))
                        .ok()
                        .map(|v| v.trim().to_owned())
                };
                let interface = interfaces.remove(name).unwrap_or_default();
                let id = interface
                    .index
                    .map(|v| v.to_string())
                    .or_else(|| attr("ifindex"));
                let state = attr("operstate");
                let mac = interface.hardware.or_else(|| attr("address"));
                let wireless = dir.join("wireless").exists() || dir.join("phy80211").exists();
                complete &= id.is_some() && state.is_some() && mac.is_some();
                self.links.insert(
                    name.to_owned(),
                    Link {
                        physical: dir.join("device").exists() || wireless,
                        index: id.as_deref().and_then(|v| v.parse().ok()).filter(|&v| v > 0),
                        id: id.unwrap_or_else(|| name.to_owned()),
                        state: state.unwrap_or_else(|| "unknown".into()),
                        mac,
                        addresses: interface.ips,
                        kind: if name == "lo" { "loopback" } else if wireless { "wireless" }
                              else if attr("type").as_deref() == Some("1") { "ethernet" } else { "other" },
                        carrier: match attr("carrier").as_deref() {
                            Some("1") => Some(true), Some("0") => Some(false), _ => None,
                        },
                        speed: attr("speed").and_then(|v| v.parse::<u32>().ok()).filter(|&v| v>0 && v!=u32::MAX),
                        duplex: match attr("duplex").as_deref() {
                            Some("full") => Some("full"), Some("half") => Some("half"), _ => None,
                        },
                        mtu: attr("mtu").and_then(|v| v.parse::<u32>().ok()).filter(|&v| v>0),
                    },
                );
            }
            self.refresh_at = complete.then_some(now + Duration::from_secs(30));
        }
        rows.sort_unstable_by_key(|r| {
            (
                r.interface == "lo",
                !self.links[r.interface].physical,
                r.interface,
            )
        });
        Ok(rows)
    }

    fn read(&mut self, out: &mut impl Write, prev: &Counts, elapsed: f64) -> Result<Counts> {
        let changed = self.changed();
        let table = proc_table(Path::new("/proc/net/dev"))?;
        let rows = self.read_links(&table, changed)?;
        let mut next = Counts::with_capacity(rows.len());
        for row in rows {
            let link = &self.links[row.interface];
            let sample = TrafficSample::new(&row, link);
            let rates = sample.rates(prev.get(row.interface), elapsed);
            let (rx_rate, tx_rate) = (rates.rx_bytes_per_second, rates.tx_bytes_per_second);
            let (r, t) = (shown_rate(rx_rate), shown_rate(tx_rate));
            group(
                out,
                &link.id,
                row.interface,
                &format!("↓ {r}   ↑ {t}"),
                false,
                &[],
            )?;
            field(out, "link", &link.state)?;
            let number = |value: Option<u32>| value.map(|v| v.to_string()).unwrap_or_default();
            let carrier = link.carrier.map(|v| if v { "1" } else { "0" }).unwrap_or_default();
            writeln!(out, "M\tlink_info\t\t{}\t\t\t{carrier}\t{}\t{}\t{}", link.kind,
                number(link.speed), link.duplex.unwrap_or_default(), number(link.mtu))?;
            for (ip, mask) in &link.addresses {
                let kind = if ip.contains(':') { "ipv6" } else { "ipv4" };
                writeln!(out, "M\t{kind}\t\t{}\t{}", clean(ip), mask.map(|v| v.to_string()).unwrap_or_default())?;
            }
            if let Some(mac) = &link.mac {
                field(out, "mac", mac)?;
            }
            field(out, "rxrate", &r)?;
            field(out, "txrate", &t)?;
            field(out, "rx", &size(row.rx_bytes))?;
            field(out, "tx", &size(row.tx_bytes))?;
            field(out, "rxerr", &row.rx_errors.to_string())?;
            field(out, "txerr", &row.tx_errors.to_string())?;
            let rate = |value: Option<u64>| value.map(|v| v.to_string()).unwrap_or_default();
            writeln!(out, "M\tnet_sample\t\t{}\t{}\t\t{}\t{}\t{}\t{}", row.rx_bytes, row.tx_bytes,
                rate(rx_rate), rate(tx_rate), row.rx_dropped, row.tx_dropped)?;
            writeln!(out, "M\tnet_packets\t\t{}\t{}\t\t{}\t{}", row.rx_packets, row.tx_packets,
                rate(rates.rx_packets_per_second), rate(rates.tx_packets_per_second))?;
            if !self.dns.is_empty() {
                field(out, "net_dns", &self.dns)?;
            }
            next.insert(row.interface.to_owned(), sample);
        }
        Ok(next)
    }
}

pub(super) fn run(disk: bool, watch: bool) -> Result<()> {
    let mut out = io::BufWriter::new(io::stdout().lock());
    let mut prev = Counts::new();
    let mut disk_counters = DiskCounters::default();
    let mut network = Network::default();
    #[cfg(target_os = "linux")]
    if watch && !disk {
        network.events = link_events();
    }
    let mut when = Instant::now();
    loop {
        writeln!(out, "BEGIN")?;
        out.flush()?;
        let now = Instant::now();
        let dt = now.duration_since(when);
        if disk {
            disks(&mut out, dt, watch.then_some(&mut disk_counters))?;
        } else {
            prev = network.read(&mut out, &prev, dt.as_secs_f64())?;
        }
        writeln!(out, "END")?;
        out.flush()?;
        if !watch {
            return Ok(());
        }
        when = now;
        if disk {
            std::thread::sleep(IO_SAMPLE_INTERVAL);
        } else {
            network.wait(now);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[cfg(target_os = "linux")]
    #[test]
    fn capacity_counts_preserve_reservations_and_missing_counters() {
        let counts =
            |total, free, available, unit| CapacityCounts::from_units(total, free, available, unit);
        assert_eq!(
            counts(50, 32, 12, 4),
            Some(CapacityCounts {
                total: Some(200),
                used: Some(72),
                free: Some(128),
                available: Some(48),
                restricted: Some(80),
            }),
        );
        assert_eq!(counts(100, 0, 0, 1).unwrap().available, Some(0));
        assert_eq!(counts(100, 10, 10, 1).unwrap().restricted, Some(0));
        assert_eq!(counts(100, 10, 11, 1).unwrap().restricted, None);
        assert_eq!(counts(100, u64::MAX, 10, 1).unwrap().restricted, None);
        assert_eq!(counts(100, 10, 0, u64::MAX).unwrap().restricted, None);
        assert_eq!(counts(0, 0, 0, 1), None);
        assert_eq!(counts(u64::MAX, u64::MAX, 0, 1), None);
        assert_eq!(counts(5, 2, 1, 0), None);
        let unknown = counts(100, u64::MAX, 20, 1).unwrap();
        assert_eq!(
            (unknown.used, unknown.free, unknown.available),
            (None, None, Some(20))
        );
        assert_eq!(counts(100, 50, u64::MAX - 3, 1).unwrap().available, None);
        let overflow = counts(u64::MAX - 1, 2, 1, 4096).unwrap();
        assert_eq!(
            (overflow.total, overflow.used, overflow.free),
            (None, None, Some(8192))
        );
    }

    #[test]
    fn disk_access_reports_both_mount_modes_and_propagation_in_one_record() -> Result<()> {
        for (options, tags, filesystem, expected) in [
            ("ro,nosuid", "shared:7", "rw,errors=remount-ro", "ro\t\tmount_policy\tro\trw\tshared"),
            ("rw", "master:9", "ro", "ro\t\tmount_policy\trw\tro\tslave"),
            ("rw", "shared:7 master:9 future:unknown", "rw", "rw\t\tmount_policy\trw\trw\tshared+slave"),
            ("rw", "unbindable", "rw", "rw\t\tmount_policy\trw\trw\tunbindable"),
            ("rw", "", "rw", "rw\t\tmount_policy\trw\trw\tprivate"),
            ("rw", "shared:invalid", "errors=remount-ro", "unknown\t\tmount_policy\trw\tunknown\tunknown"),
        ] {
            let line = format!("42 1 8:1 / /mnt {options} {tags} - ext4 /dev/x {filesystem}");
            let entry = MountEntry::parse(line.as_bytes()).context("缺少掛載資料")?;
            let mut out = Vec::new();
            write_disk_access(&mut out, &entry)?;
            assert_eq!(String::from_utf8(out)?, format!("M\taccess\t\t{expected}\n"));
        }
        Ok(())
    }

    #[test]
    fn disk_capacity_ui_preserves_inode_exhaustion_and_reserved_space() -> Result<()> {
        let mut out = Vec::new();
        let capacity = FilesystemCapacity {
            bytes: CapacityCounts::from_units(50, 32, 12, 4),
            inodes: CapacityCounts::from_units(12, 0, 0, 1),
        };
        write_disk_capacity(&mut out, &capacity)?;
        assert_eq!(
            String::from_utf8(out)?,
            "M\tsize\t\t200 B\t\tcapacity\t128 B\t80 B\t12\t12\t0\nM\tused\t\t72 B\t\nM\tavail\t\t48 B\t\n"
        );
        let mut out = Vec::new();
        write_disk_capacity(&mut out, &FilesystemCapacity::default())?;
        assert!(String::from_utf8(out)?.starts_with("M\tsize\t\t—\t\tcapacity\t—\t—\t—\t—\t—\n"));
        Ok(())
    }

    #[test]
    fn traffic_rates_require_matching_interfaces_and_valid_deltas() {
        let mut sample = TrafficSample {
            index: Some(3), mac: None, bytes: (101, 99), packets: (24, 20),
        };
        let old = TrafficSample {
            index: Some(3), mac: None, bytes: (1, 100), packets: (24, 12),
        };
        let r = sample.rates(Some(&old), 0.5);
        assert_eq!(r.rx_bytes_per_second, Some(200));
        assert_eq!(r.tx_bytes_per_second, None);
        assert_eq!(r.rx_packets_per_second, Some(0));
        assert_eq!(r.tx_packets_per_second, Some(16));
        assert_eq!(sample.rates(None, 1.), TrafficRates::default());
        assert_eq!(sample.rates(Some(&old), 0.), TrafficRates::default());
        sample.index = Some(4);
        assert_eq!(sample.rates(Some(&old), 1.), TrafficRates::default());
        sample.index = old.index;
        sample.mac = Some("02:00:00:00:00:01".into());
        assert_eq!(sample.rates(Some(&old), 1.), TrafficRates::default());
    }

    #[test]
    fn network_columns_preserve_counters_and_names() {
        let raw = "face |bytes packets errs drop\n\
            eth2:7: 4294967298 12 3 4 50 60 70 80 8589934593 21 6 8 15 16 17 18\n\
            short: 1 2 3 4 5 6 7 8 9 10 11 12\n";
        let rows = net_counters(raw);
        assert_eq!(
            rows,
            [NetCounters {
                interface: "eth2:7",
                rx_bytes: 4294967298,
                rx_packets: 12,
                rx_errors: 3,
                rx_dropped: 4,
                tx_bytes: 8589934593,
                tx_packets: 21,
                tx_errors: 6,
                tx_dropped: 8
            }]
        );
    }
    #[test]
    fn link_events_invalidate_and_drain() -> Result<()> {
        use std::os::unix::net::UnixDatagram;
        let (rx, tx) = UnixDatagram::pair()?;
        rx.set_nonblocking(true)?;
        let mut network = Network::default();
        assert!(network.changed());
        network.events = Some(rx.into());
        assert!(!network.changed());
        tx.send(b"one")?;
        tx.send(b"two")?;
        let sampled_at = Instant::now();
        network.wait(sampled_at);
        let elapsed = sampled_at.elapsed();
        assert!(elapsed >= MIN_LINK_SAMPLE_INTERVAL && elapsed < IO_SAMPLE_INTERVAL);
        assert!(network.changed());
        assert!(!network.changed());
        Ok(())
    }
    #[test]
    fn mount_paths_and_counter_discontinuities() {
        assert_eq!(unescape(br"/vol/a\040b\134c"), br"/vol/a b\c");
        assert_eq!(
            rates(Some(&(100, 50)), Some(&(90, 2098)), 2.),
            ("—".into(), "1.0 KiB/s".into())
        );
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn resolves_only_the_requested_mount() -> Result<()> {
        let escaped = br"37 21 0:77 / /data\040here\011name\134more rw - tmpfs tmpfs rw";
        assert_eq!(
            mount_path(escaped, 37).as_deref(),
            Some(b"/data here\tname\\more".as_slice())
        );
        assert!(mount_path(escaped, 9).is_none());
        assert!(mount_path(br"37 21 0:77 / /null\000byte rw - tmpfs tmpfs rw", 37).is_none());

        let root = fs::File::open("/")?;
        let id = fd_mount_id(&root)?.expect("Linux 根目錄須有掛載 ID");
        let table = proc_table(Path::new("/proc/self/mountinfo"))?;
        assert_eq!(resolve_mount_path(&table, id, Some(Path::new("/")))?, b"/");
        assert!(resolve_mount_path(&table, id, Some(Path::new("/media/old"))).is_err());
        let wrong = format!("{} 21 0:77 / / rw - tmpfs tmpfs rw\n", id + 1);
        let error = resolve_mount_path(wrong.as_bytes(), id + 1, None).unwrap_err();
        assert_eq!(
            error.downcast_ref::<rustix::io::Errno>(),
            Some(&rustix::io::Errno::STALE)
        );
        Ok(())
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn browsable_mounts_cover_disk_network_and_stacked_filesystems() {
        let table = br"1 0 8:1 / / rw - ext4 /dev/sda1 rw
2 1 0:5 / /proc rw - proc proc rw
3 1 8:2 / /boot/efi rw - vfat /dev/sda2 rw
4 1 8:3 / /media/Time\040Machine rw - exfat /dev/sdb3 rw
5 4 0:16 / /media/Time\040Machine rw - tmpfs visible rw
6 1 0:4 / /home/me/shares ro - cifs //nas/files ro
7 1 0:14 / /run/user/1000/doc rw - fuse.portal portal rw
8 1 0:16 / /mnt/lazy rw - autofs systemd rw
9 1 0:19 / /srv/ssh rw - fuse.sshfs host:/files rw
10 1 0:20 / /mnt/Host rw - vboxsf host rw
11 1 8:4 / /home rw - ext4 /dev/sdb4 rw
";
        let rows = volume_entries(table);
        let actual: Vec<_> = rows
            .iter()
            .map(|(entry, path, network)| (entry.id, path.as_slice(), *network))
            .collect();
        assert_eq!(
            actual,
            [
                (b"11".as_slice(), b"/home".as_slice(), false),
                (b"6", b"/home/me/shares", true),
                (b"5", b"/media/Time Machine", false),
                (b"10", b"/mnt/Host", false),
                (b"9", b"/srv/ssh", true),
            ]
        );
    }

    #[test]
    fn sparse_disk_samples_match_the_table_and_recover_from_missing_sysfs() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let sys = dir.path().join("sys");
        let table = dir.path().join("diskstats");
        let device = sys.join("8:3");
        fs::create_dir_all(&device)?;
        let fields = |sectors| format!("10 11 {sectors} 20 21 22 41 30 0 0 0\n");
        let mut all = String::new();
        for i in 0..12 {
            all.push_str(&format!("8 {i} disk{i} {}", fields(17)));
        }
        fs::write(&table, all)?;
        fs::write(device.join("stat"), fields(19))?;
        let mut sampler = DiskCounters::default();
        let wanted = HashMap::from([(("8", "3"), "8:3")]);
        let sample = |sampler: &mut DiskCounters| sampler.sample(&wanted, &sys, &table);
        let first = sample(&mut sampler);
        assert_eq!(first.len(), 1);
        assert_eq!(first["8:3"].bytes(), Some((17 * 512, 41 * 512)));
        assert_eq!(sample(&mut sampler)["8:3"].bytes().unwrap().0, 19 * 512);
        fs::remove_file(device.join("stat"))?;
        assert_eq!(sample(&mut sampler), first);
        fs::write(device.join("stat"), fields(23))?;
        assert_eq!(sample(&mut sampler), first);
        sampler.retry_after = Some(Instant::now());
        assert_eq!(sample(&mut sampler)["8:3"].bytes().unwrap().0, 23 * 512);

        let many = HashMap::from([
            (("8", "3"), "8:3"),
            (("8", "4"), "8:4"),
            (("8", "5"), "8:5"),
            (("8", "6"), "8:6"),
        ]);
        let bulk = sampler.sample(&many, &sys, &table);
        assert_eq!(bulk.len(), 4);
        assert_eq!(bulk["8:3"], first["8:3"]);
        assert!(
            BlockCounters::parse("1 2 18446744073709551615 4 5 6 7 8 9 10 11".split_whitespace())?
                .bytes()
                .is_none()
        );
        Ok(())
    }

    #[test]
    fn disk_ui_reports_interval_activity_and_gaps_in_one_mount_record() -> Result<()> {
        let parse = |raw: &str| BlockCounters::parse(raw.split_ascii_whitespace());
        let before = parse("100 2 300 10 250 6 700 70 5 1000 2000")?;
        let after = parse("104 4 320 30 252 8 740 94 1 2500 7000")?;
        let elapsed = Duration::from_secs(2);
        let values = disk_activity_values(Some(before), after, elapsed);
        assert_eq!(
            values,
            ["75.00%", "5.00 ms", "12.00 ms", "2.50", "1", "3.00", "2.50 KiB", "10.00 KiB"]
        );
        let mut packet = Vec::new();
        group(&mut packet, "44", "/mnt", "8 GiB / 16 GiB", true, &values[..6])?;
        assert_eq!(
            String::from_utf8(packet)?,
            "M\titem\t/mnt\t8 GiB / 16 GiB\t44\tmount_path\t75.00%\t5.00 ms\t12.00 ms\t2.50\t1\t3.00\n"
        );
        assert_eq!(
            disk_activity_values(None, after, elapsed),
            ["—", "—", "—", "—", "1", "—", "—", "—"]
        );
        assert_eq!(
            disk_activity_values(Some(after), after, elapsed),
            ["0.00%", "—", "—", "0.00", "1", "0.00", "—", "—"]
        );
        assert_eq!(
            disk_activity_values(Some(after), before, elapsed),
            ["—", "—", "—", "—", "5", "—", "—", "—"]
        );
        let before = parse("1 3 1 5")?;
        let after = parse("3 7 3 9")?;
        assert_eq!(
            disk_activity_values(Some(before), after, elapsed),
            ["—", "—", "—", "—", "—", "2.00", "1.00 KiB", "1.00 KiB"]
        );
        Ok(())
    }
}
