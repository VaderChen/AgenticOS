//! 依查詢端的掛載命名空間定位 cgroup 控制器。
use anyhow::{Context, Result, ensure};
use rustix::fs::{Mode, OFlags, open, openat};
use std::{
    ffi::OsStr,
    fs,
    io::{self, BufRead, BufReader},
    os::fd::{AsRawFd, OwnedFd},
    os::unix::ffi::OsStrExt,
    path::{Component, Path, PathBuf},
};

const PROC_CGROUP: &str = "/proc/self/cgroup";

/// 同時供 CPU 頻寬報告與每批工作調度使用，max 代表此層不設限。
pub fn parse_cpu_max(text: &str) -> Result<(Option<u64>, u64)> {
    let mut words = text.split_whitespace();
    let (raw, period) = words.next().zip(words.next()).context("cpu.max 格式無效")?;
    ensure!(words.next().is_none(), "cpu.max 格式無效");
    let quota = (raw != "max").then(|| raw.parse::<u64>()).transpose()?;
    let period = period.parse::<u64>()?;
    ensure!(period > 0 && quota != Some(0), "cgroup CPU 額度或週期無效");
    Ok((quota, period))
}

/// v1 的 CFS 額度與週期分檔保存，-1 代表此層不設限。
pub fn parse_cpu_v1(raw: &str, period: &str) -> Result<(Option<u64>, u64)> {
    let raw = raw.trim();
    let quota = (raw != "-1").then(|| raw.parse::<u64>()).transpose()?;
    let period = period.trim().parse::<u64>()?;
    ensure!(period > 0 && quota != Some(0), "cgroup CPU 額度或週期無效");
    Ok((quota, period))
}

/// v1 以最大的頁面對齊值代表無上限。
pub fn memory_v1_unlimited() -> Option<u64> {
    let page = u64::try_from(unsafe { libc::sysconf(libc::_SC_PAGESIZE) }).ok()?;
    Some((i64::MAX as u64).checked_div(page)? * page)
}

pub fn read_membership() -> Result<Option<Vec<u8>>> {
    match fs::read(PROC_CGROUP) {
        Ok(raw) => Ok(Some(raw)),
        Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(None),
        Err(e) => Err(e).context("無法讀取 /proc/self/cgroup"),
    }
}

pub fn verify_membership(raw: &[u8]) -> Result<()> {
    ensure!(
        raw == fs::read(PROC_CGROUP)?,
        "讀取期間控制群組已變更，請重試"
    );
    Ok(())
}

pub struct Group<'a> {
    pub version: u8,
    pub member: &'a Path,
    controller: &'static [u8],
}

impl<'a> Group<'a> {
    pub fn unified(membership: &'a [u8]) -> Option<Self> {
        Self::current(membership, b"")
    }

    pub fn current(membership: &'a [u8], controller: &'static [u8]) -> Option<Self> {
        let mut unified = None;
        for line in membership.split(|b| *b == b'\n') {
            let mut parts = line.splitn(3, |b| *b == b':');
            let (Some(id), Some(controllers), Some(raw)) =
                (parts.next(), parts.next(), parts.next())
            else {
                continue;
            };
            let member = Path::new(OsStr::from_bytes(raw));
            if !member.is_absolute() {
                continue;
            }
            if !controller.is_empty() && controllers.split(|b| *b == b',').any(|c| c == controller)
            {
                return Some(Self {
                    version: 1,
                    member,
                    controller,
                });
            }
            if id == b"0" && controllers.is_empty() {
                unified = Some(Self {
                    version: 2,
                    member,
                    controller,
                });
            }
        }
        unified
    }

    fn directory(&self, line: &[u8]) -> Option<(u64, PathBuf, usize)> {
        let sep = line.windows(3).position(|s| s == b" - ")?;
        let mut fs = line[sep + 3..].split(|b| *b == b' ');
        let kind = fs.next()?;
        let options = fs.nth(1)?;
        let matches = if self.version == 2 {
            kind == b"cgroup2"
        } else {
            kind == b"cgroup" && options.split(|b| *b == b',').any(|c| c == self.controller)
        };
        if !matches {
            return None;
        }
        let mut fields = line[..sep].split(|b| *b == b' ');
        let id = std::str::from_utf8(fields.next()?).ok()?.parse().ok()?;
        let root = super::mount_info::unescape(fields.nth(2)?);
        let mount = super::mount_info::unescape(fields.next()?);
        let root = Path::new(OsStr::from_bytes(&root));
        let mount = Path::new(OsStr::from_bytes(&mount));
        // 不從命名空間之外的上層掛載猜測群組的相對位置。
        if !root.is_absolute()
            || !mount.is_absolute()
            || self
                .member
                .components()
                .chain(root.components())
                .any(|c| c == Component::ParentDir)
        {
            return None;
        }
        let relative = self.member.strip_prefix(root).ok()?;
        Some((id, mount.join(relative), relative.components().count()))
    }

    pub fn scan(
        &self,
        mounts: impl BufRead,
        inspect: impl FnMut(Location) -> Result<bool>,
    ) -> Result<()> {
        self.scan_for_pid(mounts, std::process::id(), inspect)
    }

    pub fn widest(&self, mounts: impl BufRead, pid: u32) -> Result<Option<Location>> {
        let mut best: Option<Location> = None;
        self.scan_for_pid(mounts, pid, |location| {
            // 同一群組可出現在多個綁定掛載，選擇看得到最多上層的掛載。
            if best.as_ref().is_none_or(|old| old.depth < location.depth) {
                best = Some(location);
            }
            Ok(false)
        })?;
        Ok(best)
    }

    fn scan_for_pid(
        &self,
        mut mounts: impl BufRead,
        pid: u32,
        mut inspect: impl FnMut(Location) -> Result<bool>,
    ) -> Result<()> {
        let mut line = Vec::new();
        loop {
            line.clear();
            if mounts.read_until(b'\n', &mut line)? == 0 {
                break;
            }
            let Some((id, path, depth)) = self.directory(line.strip_suffix(b"\n").unwrap_or(&line))
            else {
                continue;
            };
            let fd = match open(
                &path,
                OFlags::DIRECTORY | OFlags::PATH | OFlags::CLOEXEC,
                Mode::empty(),
            ) {
                Ok(fd) => fd,
                Err(rustix::io::Errno::NOENT | rustix::io::Errno::NOTDIR) => continue,
                Err(e) => return Err(e).context("無法讀取控制群組目錄"),
            };
            // 持有描述元，避開其他掛載蓋住原目錄及路徑重新指向的情況。
            if let Some(actual) = super::mount_info::fd_mount_id(&fd)? {
                if actual != id {
                    continue;
                }
            } else {
                // Linux 3.15 之前 fdinfo 沒有掛載 ID，核對指定程序是否在該群組。
                let procs = fs::File::open(fd_path(&fd).join("cgroup.procs"))?;
                let pid = pid.to_string();
                let mut found = false;
                for line in BufReader::new(procs).lines() {
                    if line? == pid {
                        found = true;
                        break;
                    }
                }
                if !found {
                    continue;
                }
            }
            if inspect(Location { fd, depth, id })? {
                break;
            }
        }
        Ok(())
    }
}

pub struct Location {
    fd: OwnedFd,
    depth: usize,
    id: u64,
}

fn fd_path(fd: &OwnedFd) -> PathBuf {
    PathBuf::from(format!("/proc/self/fd/{}", fd.as_raw_fd()))
}

impl Location {
    pub fn path(&self) -> PathBuf {
        fd_path(&self.fd)
    }

    pub fn walk_ancestors(
        self,
        mut inspect: impl FnMut(&Path, usize) -> Result<bool>,
    ) -> Result<bool> {
        let mut fd = self.fd;
        for levels in 1..=self.depth {
            fd = match openat(
                &fd,
                "..",
                OFlags::PATH | OFlags::DIRECTORY | OFlags::CLOEXEC,
                Mode::empty(),
            ) {
                Ok(parent) => parent,
                Err(rustix::io::Errno::ACCESS | rustix::io::Errno::NOENT) => return Ok(false),
                Err(e) => return Err(e).context("無法讀取上層控制群組"),
            };
            if super::mount_info::fd_mount_id(&fd)? != Some(self.id)
                || !inspect(&fd_path(&fd), levels)?
            {
                return Ok(false);
            }
        }
        Ok(true)
    }
}
