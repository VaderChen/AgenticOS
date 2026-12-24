//! 查詢目前 procfs 可見、使用指定檔案物件或掛載點的程序。
use super::proc_entries::start_ticks;
use crate::files::mount_scope;
use anyhow::{Context, Result, ensure};
use rustix::fs::{
    AtFlags, Dir, Mode, OFlags, Stat, StatxFlags, fstat, major, minor, open, openat, stat, statat,
    statx,
};
use rustix::io::Errno;
use serde::Serialize;
use std::{
    cell::OnceCell,
    fs::{self, File},
    io::{BufRead, BufReader, ErrorKind, Read},
    os::fd::AsFd,
    path::Path,
    time::{Duration, Instant},
};

const MAX_ROWS: usize = 64;
const MAX_PROCESSES: usize = 8192;
const MAX_DESCRIPTORS: usize = 65_536;
const MAP_BYTES: u64 = 512 * 1024;
const DIRECTORY: OFlags = OFlags::DIRECTORY.union(OFlags::CLOEXEC);
const PATH_FLAGS: OFlags = OFlags::PATH.union(OFlags::CLOEXEC);

#[derive(Serialize)]
pub struct User {
    pub pid: u32,
    pub start_ticks: u64,
    pub name: String,
    pub descriptors: usize,
    pub working_directory: bool,
    pub executable: bool,
    pub mapped: bool,
    #[serde(skip_serializing_if = "std::ops::Not::not")]
    pub root_directory: bool,
}

#[derive(Default, Serialize)]
pub struct Report {
    #[serde(skip_serializing_if = "Option::is_none")]
    pub mount_id: Option<u64>,
    pub entries: Vec<User>,
    pub inaccessible: usize,
    pub limited: bool,
}

fn same_file(left: &Stat, right: &Stat) -> bool {
    left.st_dev == right.st_dev && left.st_ino == right.st_ino
}

fn mapping_identity(line: &[u8]) -> Option<(&str, u32, u32, u64)> {
    // maps 的前五欄均為 ASCII，後面的路徑可能含非 UTF-8 位元組。
    let mut fields = line
        .split(u8::is_ascii_whitespace)
        .filter(|field| !field.is_empty());
    let range = std::str::from_utf8(fields.next()?).ok()?;
    let (device_major, device_minor) = std::str::from_utf8(fields.nth(2)?).ok()?.split_once(':')?;
    let (first, last) = range.split_once('-')?;
    if [first, last]
        .iter()
        .any(|part| part.is_empty() || !part.bytes().all(|b| b.is_ascii_hexdigit()))
    {
        return None;
    }
    Some((
        range,
        u32::from_str_radix(device_major, 16).ok()?,
        u32::from_str_radix(device_minor, 16).ok()?,
        std::str::from_utf8(fields.next()?).ok()?.parse().ok()?,
    ))
}

fn statx_mount(
    dir: impl AsFd,
    path: impl rustix::path::Arg,
    flags: AtFlags,
) -> rustix::io::Result<u64> {
    let info = statx(
        dir,
        path,
        flags | AtFlags::STATX_DONT_SYNC,
        StatxFlags::MNT_ID,
    )?;
    if info.stx_mask & StatxFlags::MNT_ID.bits() == 0 {
        return Err(Errno::NOTSUP);
    }
    Ok(info.stx_mnt_id)
}

fn descriptor_mount(fd: impl AsFd) -> rustix::io::Result<u64> {
    mount_scope::mount_id(&fd.as_fd()).map_err(|error| {
        if error.kind() == ErrorKind::Unsupported {
            Errno::NOTSUP
        } else {
            Errno::from_io_error(&error).unwrap_or(Errno::IO)
        }
    })
}

#[derive(Clone, Copy)]
enum MountLookup {
    Statx,
    Descriptor,
}

impl MountLookup {
    fn for_target(fd: impl AsFd) -> rustix::io::Result<(Self, u64)> {
        match Self::Statx.opened(&fd) {
            Ok(id) => Ok((Self::Statx, id)),
            // 舊核心及禁用 statx 的環境仍可從已固定的描述元取得掛載 ID。
            Err(Errno::NOSYS | Errno::INVAL | Errno::NOTSUP | Errno::PERM) => {
                Self::Descriptor.opened(fd).map(|id| (Self::Descriptor, id))
            }
            Err(error) => Err(error),
        }
    }

    fn opened(self, fd: impl AsFd) -> rustix::io::Result<u64> {
        match self {
            Self::Statx => statx_mount(fd, c"", AtFlags::EMPTY_PATH),
            Self::Descriptor => descriptor_mount(fd),
        }
    }

    fn at(self, dir: impl AsFd, path: impl rustix::path::Arg) -> rustix::io::Result<u64> {
        match self {
            Self::Statx => statx_mount(dir, path, AtFlags::empty()),
            // O_PATH 固定目標並核對掛載點，不需讀取目標檔案內容。
            Self::Descriptor => descriptor_mount(openat(dir, path, PATH_FLAGS, Mode::empty())?),
        }
    }
}

fn observed(result: rustix::io::Result<bool>, inaccessible: &mut bool) -> bool {
    match result {
        Ok(found) => found,
        Err(Errno::NOENT | Errno::SRCH) => false,
        Err(_) => {
            *inaccessible = true;
            false
        }
    }
}

struct Scan {
    report: Report,
    target: Stat,
    volume: Option<(MountLookup, u64)>,
    deadline: Instant,
    descriptors: usize,
}

impl Scan {
    fn matches_at(&self, dir: impl AsFd, path: impl rustix::path::Arg) -> rustix::io::Result<bool> {
        match self.volume {
            Some((lookup, mount)) => lookup.at(dir, path).map(|id| id == mount),
            None => statat(dir, path, AtFlags::empty()).map(|item| same_file(&self.target, &item)),
        }
    }

    fn time_left(&mut self) -> bool {
        let time_left = Instant::now() < self.deadline;
        self.report.limited |= !time_left;
        time_left
    }

    fn examine(&mut self, pid: u32, process: &File) -> Result<()> {
        let start = match start_ticks(process, c"stat") {
            Ok(start) => start,
            Err(error) => {
                if !matches!(
                    error.downcast_ref::<Errno>(),
                    Some(&Errno::NOENT | &Errno::SRCH)
                ) {
                    self.report.inaccessible += 1;
                }
                return Ok(());
            }
        };
        let mut inaccessible = false;
        let working_directory = observed(self.matches_at(process, c"cwd"), &mut inaccessible);
        let executable = observed(self.matches_at(process, c"exe"), &mut inaccessible);
        let root_directory =
            self.volume.is_some() && observed(self.matches_at(process, c"root"), &mut inaccessible);
        let mut descriptors = 0;
        match openat(process, c"fd", DIRECTORY, Mode::empty()).and_then(Dir::new) {
            Ok(mut directory) => {
                while let Some(entry) = directory.read() {
                    let Ok(entry) = entry else {
                        inaccessible = true;
                        break;
                    };
                    if !entry.file_name().to_bytes().iter().all(u8::is_ascii_digit) {
                        continue;
                    }
                    if self.descriptors == MAX_DESCRIPTORS || Instant::now() >= self.deadline {
                        self.report.limited = true;
                        break;
                    }
                    self.descriptors += 1;
                    descriptors += usize::from(observed(
                        self.matches_at(directory.fd()?, entry.file_name()),
                        &mut inaccessible,
                    ));
                }
            }
            Err(Errno::NOENT | Errno::SRCH) => (),
            Err(_) => inaccessible = true,
        }
        let mapped = if (self.volume.is_some()
            || rustix::fs::FileType::from_raw_mode(self.target.st_mode).is_file())
            && !self.report.limited
        {
            self.mapped(process, &mut inaccessible)
        } else {
            false
        };
        self.report.inaccessible += usize::from(inaccessible);
        if !(working_directory || executable || descriptors > 0 || mapped || root_directory) {
            return Ok(());
        }
        let mut name = Vec::with_capacity(64);
        if let Ok(file) = openat(process, c"comm", OFlags::CLOEXEC, Mode::empty()) {
            let _ = File::from(file).take(64).read_to_end(&mut name);
        }
        if start_ticks(process, c"stat").ok() != Some(start) {
            return Ok(());
        }
        let name = String::from_utf8_lossy(name.strip_suffix(b"\n").unwrap_or(&name))
            .replace(char::is_control, "�");
        self.report.entries.push(User {
            pid,
            start_ticks: start,
            name,
            descriptors,
            working_directory,
            executable,
            mapped,
            root_directory,
        });
        Ok(())
    }

    fn mapped(&mut self, process: &File, inaccessible: &mut bool) -> bool {
        let file = match openat(process, c"maps", OFlags::CLOEXEC, Mode::empty()) {
            Ok(file) => file,
            Err(error) => return observed(Err(error), inaccessible),
        };
        let mut reader = BufReader::new(File::from(file).take(MAP_BYTES + 1));
        let map_files = OnceCell::new();
        let mut line = Vec::with_capacity(256);
        let mut bytes = 0;
        loop {
            if !self.time_left() {
                return false;
            }
            line.clear();
            let count = match reader.read_until(b'\n', &mut line) {
                Ok(0) => return false,
                Ok(count) => count as u64,
                Err(_) => {
                    *inaccessible = true;
                    return false;
                }
            };
            bytes += count;
            if bytes > MAP_BYTES {
                // 這個程序的映射沒有完全讀取，仍繼續檢查其他程序。
                *inaccessible = true;
                return false;
            }
            let Some((range, device_major, device_minor, inode)) = mapping_identity(&line) else {
                continue;
            };
            if let Some((lookup, mount)) = self.volume {
                if inode == 0 {
                    continue;
                }
                let Ok(directory) = map_files.get_or_init(|| {
                    openat(process, c"map_files", PATH_FLAGS | DIRECTORY, Mode::empty())
                }) else {
                    // 有檔案映射，但核心或權限未提供 map_files，無法確定掛載身分。
                    *inaccessible = true;
                    return false;
                };
                // bind mount 可能有相同的裝置與 inode，精確比對映射的掛載 ID。
                if observed(
                    lookup.at(directory, range).map(|id| id == mount),
                    inaccessible,
                ) {
                    return true;
                }
            } else if inode == self.target.st_ino
                && device_major == major(self.target.st_dev)
                && device_minor == minor(self.target.st_dev)
            {
                return true;
            }
        }
    }
}

pub fn read(path: &Path, expected: Option<(u64, u64)>) -> Result<Report> {
    let target = open(path, PATH_FLAGS, Mode::empty()).context("無法取得指定檔案或資料夾的資訊")?;
    let stat_target = fstat(&target)?;
    let kind = rustix::fs::FileType::from_raw_mode(stat_target.st_mode);
    ensure!(kind.is_file() || kind.is_dir(), "請指定一般檔案或資料夾");
    if expected.is_some_and(|value| value != (stat_target.st_dev, stat_target.st_ino)) {
        return Err(Errno::STALE).context("指定路徑已換成另一個檔案或資料夾");
    }
    let report = scan(stat_target, None, |_| Ok(()))?;
    if !stat(path).is_ok_and(|latest| same_file(&stat_target, &latest)) {
        return Err(Errno::STALE).context("掃描期間指定路徑已變更");
    }
    Ok(report)
}

pub fn read_volume(
    path: &Path,
    expected: Option<u64>,
    on_user: impl FnMut(&User) -> Result<()>,
) -> Result<Report> {
    ensure!(path.is_absolute(), "請指定磁碟區內資料夾的絕對路徑");
    let flags = PATH_FLAGS | DIRECTORY;
    let target = open(path, flags, Mode::empty()).context("無法開啟指定的掛載點")?;
    let (lookup, mount) = MountLookup::for_target(&target).context("無法取得掛載識別碼")?;
    if expected.is_some_and(|id| id != mount) {
        return Err(Errno::STALE).context("指定路徑的掛載點已變更");
    }
    let stat_target = fstat(&target)?;
    let report = scan(stat_target, Some((lookup, mount)), on_user)?;
    let stable = open(path, flags, Mode::empty()).is_ok_and(|current| {
        lookup.opened(&current) == Ok(mount)
            && fstat(&current).is_ok_and(|item| same_file(&stat_target, &item))
    });
    if !stable {
        return Err(Errno::STALE).context("掃描期間指定掛載點已變更");
    }
    Ok(report)
}

fn scan(
    stat_target: Stat,
    volume: Option<(MountLookup, u64)>,
    mut on_user: impl FnMut(&User) -> Result<()>,
) -> Result<Report> {
    let mut scan = Scan {
        report: Report {
            mount_id: volume.map(|(_, mount)| mount),
            ..Report::default()
        },
        target: stat_target,
        volume,
        deadline: Instant::now() + Duration::from_secs(2),
        descriptors: 0,
    };
    let mut processes = 0;
    for entry in fs::read_dir("/proc").context("無法列出目前可見的程序")? {
        let Ok(entry) = entry else {
            scan.report.inaccessible += 1;
            continue;
        };
        let Some(pid) = entry
            .file_name()
            .to_str()
            .and_then(|name| name.parse::<u32>().ok())
        else {
            continue;
        };
        if pid == std::process::id() {
            continue;
        }
        if !scan.time_left() {
            break;
        }
        if processes == MAX_PROCESSES || scan.report.entries.len() == MAX_ROWS {
            scan.report.limited = true;
            break;
        }
        processes += 1;
        let process = match open(
            entry.path(),
            OFlags::PATH | DIRECTORY | OFlags::NOFOLLOW,
            Mode::empty(),
        ) {
            Ok(process) => File::from(process),
            Err(Errno::NOENT | Errno::SRCH) => continue,
            Err(_) => {
                scan.report.inaccessible += 1;
                continue;
            }
        };
        let count = scan.report.entries.len();
        scan.examine(pid, &process)?;
        if scan.report.entries.len() > count {
            on_user(&scan.report.entries[count])?;
        }
        if scan.report.limited {
            break;
        }
    }
    scan.report.entries.sort_unstable_by_key(|item| item.pid);
    Ok(scan.report)
}
