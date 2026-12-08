//! 查詢目前 procfs 可見、使用同一檔案物件的程序。
use super::proc_entries::start_ticks;
use anyhow::{Context, Result, ensure};
use rustix::fs::{
    AtFlags, Dir, Mode, OFlags, Stat, fstat, major, minor, open, openat, stat, statat,
};
use rustix::io::Errno;
use serde::Serialize;
use std::{
    fs::{self, File},
    io::{BufRead, BufReader, Read},
    path::Path,
    time::{Duration, Instant},
};

const MAX_ROWS: usize = 64;
const MAX_PROCESSES: usize = 8192;
const MAX_DESCRIPTORS: usize = 65_536;
const MAP_BYTES: u64 = 512 * 1024;
const DIRECTORY: OFlags = OFlags::DIRECTORY.union(OFlags::CLOEXEC);

#[derive(Serialize)]
pub struct User {
    pub pid: u32,
    pub start_ticks: u64,
    pub name: String,
    pub descriptors: usize,
    pub working_directory: bool,
    pub executable: bool,
    pub mapped: bool,
}

#[derive(Default, Serialize)]
pub struct Report {
    pub entries: Vec<User>,
    pub inaccessible: usize,
    pub limited: bool,
}

fn same_file(left: &Stat, right: &Stat) -> bool {
    left.st_dev == right.st_dev && left.st_ino == right.st_ino
}

fn matches_mapping(line: &[u8], target: &Stat) -> bool {
    let Some(fields) =
        std::str::from_utf8(line.split(|b| *b == b'/').next().unwrap_or_default()).ok()
    else {
        return false;
    };
    let mut fields = fields.split_ascii_whitespace().skip(3);
    let Some((device_major, device_minor)) = fields.next().and_then(|s| s.split_once(':')) else {
        return false;
    };
    u32::from_str_radix(device_major, 16).ok() == Some(major(target.st_dev))
        && u32::from_str_radix(device_minor, 16).ok() == Some(minor(target.st_dev))
        && fields.next().and_then(|s| s.parse().ok()) == Some(target.st_ino)
}

struct Scan {
    report: Report,
    target: Stat,
    deadline: Instant,
    descriptors: usize,
}

impl Scan {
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
        let mut matches = |result: rustix::io::Result<Stat>| match result {
            Ok(candidate) => same_file(&self.target, &candidate),
            Err(Errno::NOENT | Errno::SRCH) => false,
            Err(_) => {
                inaccessible = true;
                false
            }
        };
        let working_directory = matches(statat(process, c"cwd", AtFlags::empty()));
        let executable = matches(statat(process, c"exe", AtFlags::empty()));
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
                    descriptors += usize::from(matches(statat(
                        directory.fd()?,
                        entry.file_name(),
                        AtFlags::empty(),
                    )));
                }
            }
            Err(Errno::NOENT | Errno::SRCH) => (),
            Err(_) => inaccessible = true,
        }
        let mapped = if rustix::fs::FileType::from_raw_mode(self.target.st_mode).is_file()
            && !self.report.limited
        {
            match self.mapped(process) {
                Some(found) => found,
                None => {
                    inaccessible = true;
                    false
                }
            }
        } else {
            false
        };
        self.report.inaccessible += usize::from(inaccessible);
        if !(working_directory || executable || descriptors > 0 || mapped) {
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
        });
        Ok(())
    }

    fn mapped(&mut self, process: &File) -> Option<bool> {
        let file = match openat(process, c"maps", OFlags::CLOEXEC, Mode::empty()) {
            Ok(file) => file,
            Err(Errno::NOENT | Errno::SRCH) => return Some(false),
            Err(_) => return None,
        };
        let mut reader = BufReader::new(File::from(file).take(MAP_BYTES + 1));
        let mut line = Vec::with_capacity(256);
        let mut bytes = 0;
        loop {
            if !self.time_left() {
                return Some(false);
            }
            line.clear();
            let count = match reader.read_until(b'\n', &mut line) {
                Ok(0) => return Some(false),
                Ok(count) => count as u64,
                Err(_) => return None,
            };
            bytes += count;
            if bytes > MAP_BYTES {
                // 這個程序的映射沒有完全讀取，仍繼續檢查其他程序。
                return None;
            }
            if matches_mapping(&line, &self.target) {
                return Some(true);
            }
        }
    }
}

pub fn read(path: &Path, expected: Option<(u64, u64)>) -> Result<Report> {
    let target = open(path, OFlags::PATH | OFlags::CLOEXEC, Mode::empty())
        .context("無法取得指定檔案或資料夾的資訊")?;
    let stat_target = fstat(&target)?;
    let kind = rustix::fs::FileType::from_raw_mode(stat_target.st_mode);
    ensure!(kind.is_file() || kind.is_dir(), "請指定一般檔案或資料夾");
    if expected.is_some_and(|value| value != (stat_target.st_dev, stat_target.st_ino)) {
        return Err(Errno::STALE).context("指定路徑已換成另一個檔案或資料夾");
    }
    let mut scan = Scan {
        report: Report::default(),
        target: stat_target,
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
        scan.examine(pid, &process)?;
        if scan.report.limited {
            break;
        }
    }
    if !stat(path).is_ok_and(|latest| same_file(&stat_target, &latest)) {
        return Err(Errno::STALE).context("掃描期間指定路徑已變更");
    }
    scan.report.entries.sort_unstable_by_key(|item| item.pid);
    Ok(scan.report)
}
