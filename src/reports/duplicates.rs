//! 單一檔案系統內的唯讀副本掃描。只有同樣大小的非空一般檔案才會讀取內容。
use crate::file_range::Bounds;
use rustix::fs::{self, Dir, FileType, Mode, OFlags, Stat};
use serde::Serialize;
use sha2::{Digest, Sha256};
use std::{
    collections::{BTreeMap, HashSet},
    ffi::{CStr, CString, OsStr},
    fs::File,
    io::{self, ErrorKind, Read},
    os::{
        fd::{AsFd, BorrowedFd, OwnedFd},
        unix::ffi::OsStrExt,
    },
    path::{Component, Path, PathBuf},
    time::{Duration, Instant},
};
#[cfg(target_os = "linux")]
use {
    crate::{monitor::process_location::hex_path, mount_scope::MountScope},
    rustix::fs::ResolveFlags,
    std::os::fd::AsRawFd,
};

#[cfg(not(target_os = "linux"))]
fn hex_path(path: &Path) -> String {
    use std::fmt::Write;
    let mut result = String::with_capacity(path.as_os_str().len() * 2);
    for byte in path.as_os_str().as_bytes() {
        write!(result, "{byte:02x}").unwrap();
    }
    result
}

const DIRECTORY: OFlags = OFlags::RDONLY
    .union(OFlags::DIRECTORY)
    .union(OFlags::CLOEXEC);
const MAX_ENTRIES: u64 = 100_000;
const MAX_CANDIDATES: usize = 32_768;
const MAX_PATH_BYTES: usize = 8 * 1024 * 1024;
const MAX_HASH_BYTES: u64 = 64 * 1024 * 1024 * 1024;
const MAX_DEPTH: usize = 64;
const MAX_MEMBERS: usize = 4;

#[derive(Clone, Copy, PartialEq, Eq)]
struct Revision {
    device: fs::Dev,
    inode: u64,
    bytes: u64,
    modified: (i64, i64),
    changed: (i64, i64),
}

impl Revision {
    fn from_stat(stat: &Stat) -> Option<Self> {
        (FileType::from_raw_mode(stat.st_mode) == FileType::RegularFile && stat.st_size > 0)
            .then_some(Self {
                device: stat.st_dev,
                inode: stat.st_ino,
                bytes: stat.st_size as u64,
                modified: (stat.st_mtime as i64, stat.st_mtime_nsec as i64),
                changed: (stat.st_ctime as i64, stat.st_ctime_nsec as i64),
            })
    }
}

struct Candidate {
    relative: PathBuf,
    revision: Revision,
}

#[derive(Serialize)]
pub struct Member {
    pub path: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub path_hex: Option<String>,
    #[serde(skip)]
    pub relative: PathBuf,
}

impl From<PathBuf> for Member {
    fn from(relative: PathBuf) -> Self {
        Self {
            path: relative.to_string_lossy().into_owned(),
            path_hex: relative.to_str().is_none().then(|| hex_path(&relative)),
            relative,
        }
    }
}

#[derive(Serialize)]
pub struct Group {
    pub file_bytes: u64,
    pub copies: u64,
    pub duplicate_logical_bytes: u64,
    pub files: Vec<Member>,
}

#[derive(Default, Serialize)]
pub struct Report {
    pub entries_scanned: u64,
    pub bytes_hashed: u64,
    pub read_errors: u64,
    pub skipped_mounts: u64,
    pub skipped_hard_links: u64,
    #[serde(default, skip_serializing_if = "is_zero")]
    pub skipped_offline: u64,
    #[serde(default, skip_serializing_if = "is_zero")]
    pub excluded_size: u64,
    pub limited: bool,
    pub groups_found: u64,
    pub duplicate_logical_bytes: u64,
    pub groups: Vec<Group>,
}

fn is_zero(value: &u64) -> bool {
    *value == 0
}

struct Scan<'a> {
    report: Report,
    cutoff: Instant,
    next_update: Instant,
    progress: &'a mut dyn FnMut(&Report) -> io::Result<()>,
}

impl Scan<'_> {
    fn update(&mut self) -> io::Result<bool> {
        let now = Instant::now();
        if now >= self.cutoff {
            self.report.limited = true;
            return Ok(false);
        }
        if now >= self.next_update {
            (self.progress)(&self.report)?;
            self.next_update = now + Duration::from_millis(150);
        }
        Ok(true)
    }
}

#[cfg(target_os = "linux")]
fn excluded_filesystem(root: BorrowedFd<'_>) -> io::Result<bool> {
    Ok(matches!(
        fs::fstatfs(root)?.f_type as libc::c_long,
        libc::PROC_SUPER_MAGIC
            | libc::SYSFS_MAGIC
            | libc::DEVPTS_SUPER_MAGIC
            | libc::CGROUP_SUPER_MAGIC
            | libc::CGROUP2_SUPER_MAGIC
            | libc::DEBUGFS_MAGIC
            | libc::TRACEFS_MAGIC
            | libc::SECURITYFS_MAGIC
    ))
}

enum Entry {
    Directory(OwnedFd),
    File(Revision),
    Other,
    Mount,
    #[cfg(target_vendor = "apple")]
    Offline,
}

#[cfg(target_os = "linux")]
fn inspect(scope: MountScope, parent: BorrowedFd<'_>, name: &CStr) -> io::Result<Entry> {
    let Some(pinned) = scope.entry(parent, name)? else {
        return Ok(Entry::Mount);
    };
    let stat = fs::fstat(&pinned)?;
    if FileType::from_raw_mode(stat.st_mode) == FileType::Directory {
        return Ok(Entry::Directory(fs::openat(
            &pinned,
            c".",
            DIRECTORY,
            Mode::empty(),
        )?));
    }
    Ok(Revision::from_stat(&stat).map_or(Entry::Other, Entry::File))
}

#[cfg(not(target_os = "linux"))]
#[derive(Clone, Copy)]
struct MountScope(fs::Dev);

#[cfg(not(target_os = "linux"))]
impl MountScope {
    fn stat(self, parent: BorrowedFd<'_>, name: &CStr) -> io::Result<Stat> {
        let stat = fs::statat(parent, name, fs::AtFlags::SYMLINK_NOFOLLOW)?;
        if stat.st_dev != self.0 {
            return Err(ErrorKind::CrossesDevices.into());
        }
        Ok(stat)
    }

    // Darwin 沒有 O_PATH。逐層拒絕連結，開啟後再核對裝置和 inode。
    fn open(
        self,
        parent: BorrowedFd<'_>,
        name: &CStr,
        stat: &Stat,
        flags: OFlags,
    ) -> io::Result<OwnedFd> {
        let fd = fs::openat(parent, name, flags | OFlags::NOFOLLOW, Mode::empty())?;
        let actual = fs::fstat(&fd)?;
        if (actual.st_dev, actual.st_ino) != (self.0, stat.st_ino) {
            return Err(ErrorKind::StaleNetworkFileHandle.into());
        }
        Ok(fd)
    }
}

#[cfg(target_vendor = "apple")]
fn offline(stat: &Stat) -> bool {
    // Darwin sys/stat.h 的 SF_DATALESS。避免為了找副本下載僅在雲端的項目。
    stat.st_flags & 0x4000_0000 != 0
}

#[cfg(not(target_os = "linux"))]
fn inspect(scope: MountScope, parent: BorrowedFd<'_>, name: &CStr) -> io::Result<Entry> {
    let stat = match scope.stat(parent, name) {
        Err(err) if err.kind() == ErrorKind::CrossesDevices => return Ok(Entry::Mount),
        other => other?,
    };
    #[cfg(target_vendor = "apple")]
    if offline(&stat) {
        return Ok(Entry::Offline);
    }
    if FileType::from_raw_mode(stat.st_mode) == FileType::Directory {
        return scope
            .open(parent, name, &stat, DIRECTORY)
            .map(Entry::Directory);
    }
    Ok(Revision::from_stat(&stat).map_or(Entry::Other, Entry::File))
}

fn candidates(
    root: BorrowedFd<'_>,
    scope: MountScope,
    max_path: usize,
    size: Option<&Bounds<u64>>,
    scan: &mut Scan<'_>,
) -> io::Result<Vec<Candidate>> {
    let mut stack = vec![(Dir::read_from(root)?, 0)];
    let mut relative = PathBuf::new();
    let mut relative_depth = 0;
    let mut found = Vec::new();
    let mut paths_bytes = 0usize;
    let mut seen = HashSet::new();
    while let Some((entries, depth)) = stack.last_mut() {
        if !scan.update()? || scan.report.entries_scanned >= MAX_ENTRIES {
            scan.report.limited = true;
            break;
        }
        while relative_depth > *depth {
            relative.pop();
            relative_depth -= 1;
        }
        let Some(result) = entries.read() else {
            stack.pop();
            continue;
        };
        let item = match result {
            Ok(item) => item,
            Err(_) => {
                scan.report.read_errors += 1;
                stack.pop();
                continue;
            }
        };
        let name = item.file_name();
        if matches!(name.to_bytes(), b"." | b"..") {
            continue;
        }
        scan.report.entries_scanned += 1;
        if !matches!(
            item.file_type(),
            FileType::Directory | FileType::RegularFile | FileType::Unknown
        ) {
            continue;
        }
        let entry = match inspect(scope, entries.fd()?, name) {
            Ok(Entry::Other) => continue,
            Ok(Entry::Mount) => {
                scan.report.skipped_mounts += 1;
                continue;
            }
            #[cfg(target_vendor = "apple")]
            Ok(Entry::Offline) => {
                scan.report.skipped_offline += 1;
                continue;
            }
            Ok(entry) => entry,
            Err(_) => {
                scan.report.read_errors += 1;
                continue;
            }
        };
        relative.push(OsStr::from_bytes(name.to_bytes()));
        relative_depth += 1;
        let length = relative.as_os_str().len();
        if length > max_path {
            scan.report.limited = true;
            continue;
        }
        if let Entry::Directory(child) = entry {
            let depth = *depth + 1;
            if depth > MAX_DEPTH {
                scan.report.limited = true;
            } else {
                match Dir::new(child) {
                    Ok(child) => stack.push((child, depth)),
                    Err(_) => scan.report.read_errors += 1,
                }
            }
        } else if let Entry::File(revision) = entry {
            if size.is_some_and(|range| !range.contains(revision.bytes)) {
                scan.report.excluded_size += 1;
                continue;
            }
            if !seen.insert((revision.device, revision.inode)) {
                scan.report.skipped_hard_links += 1;
                continue;
            }
            if found.len() >= MAX_CANDIDATES || paths_bytes + length > MAX_PATH_BYTES {
                scan.report.limited = true;
                break;
            }
            paths_bytes += length;
            found.push(Candidate {
                relative: relative.clone(),
                revision,
            });
        }
    }
    Ok(found)
}

#[cfg(target_os = "linux")]
fn open_relative(root: BorrowedFd<'_>, scope: MountScope, path: &Path) -> io::Result<OwnedFd> {
    if matches!(scope, MountScope::Kernel) {
        return Ok(fs::openat2(
            root,
            path,
            MountScope::ENTRY,
            Mode::empty(),
            ResolveFlags::BENEATH | ResolveFlags::NO_SYMLINKS | ResolveFlags::NO_XDEV,
        )?);
    }
    // 舊核心逐一釘住所經過的目錄，重新開啟時同樣拒絕跨掛載點與符號連結。
    let mut pinned: Option<OwnedFd> = None;
    for part in path.components() {
        let Component::Normal(name) = part else {
            return Err(ErrorKind::InvalidInput.into());
        };
        let name = CString::new(name.as_bytes())?;
        let parent = pinned.as_ref().map_or(root, AsFd::as_fd);
        pinned = scope.entry(parent, name.as_c_str())?;
        if pinned.is_none() {
            return Err(ErrorKind::CrossesDevices.into());
        }
    }
    pinned.ok_or(ErrorKind::InvalidInput.into())
}

#[cfg(not(target_os = "linux"))]
fn open_relative(root: BorrowedFd<'_>, scope: MountScope, path: &Path) -> io::Result<OwnedFd> {
    let mut pinned: Option<OwnedFd> = None;
    let mut parts = path.components().peekable();
    while let Some(part) = parts.next() {
        let Component::Normal(name) = part else {
            return Err(ErrorKind::InvalidInput.into());
        };
        let name = CString::new(name.as_bytes())?;
        let parent = pinned.as_ref().map_or(root, AsFd::as_fd);
        let stat = scope.stat(parent, &name)?;
        #[cfg(target_vendor = "apple")]
        if offline(&stat) {
            return Err(ErrorKind::NotFound.into());
        }
        if parts.peek().is_none() {
            if Revision::from_stat(&stat).is_none() {
                return Err(ErrorKind::InvalidInput.into());
            }
            return scope.open(
                parent,
                &name,
                &stat,
                OFlags::RDONLY | OFlags::NONBLOCK | OFlags::NOCTTY | OFlags::CLOEXEC,
            );
        }
        pinned = Some(scope.open(parent, &name, &stat, DIRECTORY)?);
    }
    Err(ErrorKind::InvalidInput.into())
}

fn hash_candidate(
    root: BorrowedFd<'_>,
    scope: MountScope,
    candidate: &Candidate,
    scan: &mut Scan<'_>,
    buffer: &mut [u8],
) -> io::Result<Option<[u8; 32]>> {
    let pinned = open_relative(root, scope, &candidate.relative)?;
    let before = candidate.revision;
    if Revision::from_stat(&fs::fstat(&pinned)?) != Some(before) {
        return Err(ErrorKind::StaleNetworkFileHandle.into());
    }
    #[cfg(not(target_os = "linux"))]
    let fd = pinned;
    #[cfg(target_os = "linux")]
    let fd = fs::open(
        format!("/proc/self/fd/{}", pinned.as_raw_fd()),
        OFlags::RDONLY | OFlags::NONBLOCK | OFlags::NOCTTY | OFlags::CLOEXEC,
        Mode::empty(),
    )?;
    let mut file = File::from(fd);
    let mut hash = Sha256::new();
    let mut remaining = before.bytes;
    while remaining > 0 {
        if !scan.update()? {
            return Ok(None);
        }
        let wanted = remaining.min(buffer.len() as u64) as usize;
        let count = match file.read(&mut buffer[..wanted]) {
            Ok(0) => return Err(ErrorKind::UnexpectedEof.into()),
            Ok(count) => count,
            Err(error) if error.kind() == ErrorKind::Interrupted => continue,
            Err(error) => return Err(error),
        };
        hash.update(&buffer[..count]);
        scan.report.bytes_hashed += count as u64;
        remaining -= count as u64;
    }
    let current = open_relative(root, scope, &candidate.relative)?;
    if Revision::from_stat(&fs::fstat(&file)?) != Some(before)
        || Revision::from_stat(&fs::fstat(&current)?) != Some(before)
    {
        return Err(ErrorKind::StaleNetworkFileHandle.into());
    }
    Ok(Some(hash.finalize().into()))
}

pub fn report(
    path: &Path,
    expected: Option<(fs::Dev, u64)>,
    size: Option<&Bounds<u64>>,
    limit: usize,
    duration: Duration,
    progress: &mut dyn FnMut(&Report) -> io::Result<()>,
) -> io::Result<Report> {
    let path: PathBuf = path.components().collect();
    let root = fs::open(&path, DIRECTORY | OFlags::NOFOLLOW, Mode::empty())?;
    let identity = fs::fstat(&root)?;
    if expected.is_some_and(|id| id != (identity.st_dev, identity.st_ino)) {
        return Err(ErrorKind::StaleNetworkFileHandle.into());
    }
    #[cfg(target_os = "linux")]
    if excluded_filesystem(root.as_fd())? {
        return Err(ErrorKind::InvalidInput.into());
    }
    #[cfg(target_vendor = "apple")]
    if offline(&identity) {
        return Err(io::Error::new(ErrorKind::InvalidInput, "請先下載此資料夾"));
    }
    #[cfg(not(target_os = "linux"))]
    let scope = MountScope(identity.st_dev);
    #[cfg(target_os = "linux")]
    let scope = MountScope::starting_at(root.as_fd())?;
    let now = Instant::now();
    let mut scan = Scan {
        report: Report::default(),
        cutoff: now + duration,
        next_update: now,
        progress,
    };
    let max_path = (libc::PATH_MAX as usize - 1)
        .saturating_sub(path.as_os_str().len() + usize::from(path != Path::new("/")));
    let mut found = candidates(root.as_fd(), scope, max_path, size, &mut scan)?;
    found.sort_unstable_by(|a, b| {
        b.revision
            .bytes
            .cmp(&a.revision.bytes)
            .then_with(|| a.relative.cmp(&b.relative))
    });
    let mut buffer = None;
    for peers in found
        .chunk_by(|a, b| a.revision.bytes == b.revision.bytes)
        .filter(|peers| peers.len() > 1)
    {
        if !scan.update()? {
            break;
        }
        let bytes = peers[0].revision.bytes;
        let block = buffer.get_or_insert_with(|| vec![0; 128 * 1024]);
        let mut matches: BTreeMap<[u8; 32], (u64, Vec<&Path>)> = BTreeMap::new();
        for candidate in peers {
            if bytes > MAX_HASH_BYTES - scan.report.bytes_hashed {
                scan.report.limited = true;
                break;
            }
            match hash_candidate(root.as_fd(), scope, candidate, &mut scan, block) {
                Ok(Some(hash)) => {
                    let (copies, paths) = matches.entry(hash).or_default();
                    *copies += 1;
                    if paths.len() < MAX_MEMBERS {
                        paths.push(&candidate.relative);
                    }
                }
                Ok(None) => break,
                Err(_) => scan.report.read_errors += 1,
            }
        }
        for (copies, files) in matches.into_values().filter(|(copies, _)| *copies > 1) {
            let duplicate_logical_bytes = bytes * (copies - 1);
            scan.report.groups_found += 1;
            scan.report.duplicate_logical_bytes += duplicate_logical_bytes;
            let groups = &mut scan.report.groups;
            let pos = groups.partition_point(|row| {
                row.duplicate_logical_bytes > duplicate_logical_bytes
                    || row.duplicate_logical_bytes == duplicate_logical_bytes
                        && row.files[0].relative.as_path() < files[0]
            });
            if pos < limit {
                if groups.len() == limit {
                    groups.pop();
                }
                groups.insert(
                    pos,
                    Group {
                        file_bytes: bytes,
                        copies,
                        duplicate_logical_bytes,
                        files: files
                            .into_iter()
                            .map(|path| path.to_owned().into())
                            .collect(),
                    },
                );
            }
        }
    }
    let current = fs::statat(fs::CWD, &path, fs::AtFlags::SYMLINK_NOFOLLOW).map_err(|error| {
        if matches!(error, rustix::io::Errno::NOENT | rustix::io::Errno::NOTDIR) {
            io::Error::from(ErrorKind::StaleNetworkFileHandle)
        } else {
            error.into()
        }
    })?;
    if (current.st_dev, current.st_ino) != (identity.st_dev, identity.st_ino) {
        return Err(ErrorKind::StaleNetworkFileHandle.into());
    }
    (scan.progress)(&scan.report)?;
    Ok(scan.report)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::file_range::size_bounds;
    use std::{fs, os::unix::fs::symlink};

    #[test]
    fn scope_and_size_are_checked_before_reading_contents() -> io::Result<()> {
        let tmp = tempfile::tempdir()?;
        let root = tmp.path().join("掃描");
        fs::create_dir_all(root.join("子目錄"))?;
        fs::write(tmp.path().join("外部"), b"test")?;
        fs::write(root.join("甲"), b"test")?;
        fs::write(root.join("子目錄/乙"), b"test")?;
        fs::write(root.join("丙"), b"diff")?;
        fs::write(root.join("唯一大小"), b"12345")?;
        for name in ["a", "b"] {
            fs::write(root.join(name), b"abc")?;
            fs::write(root.join(format!("空檔{name}")), [])?;
        }
        fs::hard_link(root.join("甲"), root.join("硬連結"))?;
        symlink(tmp.path(), root.join("循環"))?;
        symlink(tmp.path().join("外部"), root.join("連結"))?;
        let range = size_bounds("4B..5B")?;
        let info = report(
            &root,
            None,
            Some(&range),
            16,
            Duration::from_secs(3),
            &mut |_| Ok(()),
        )?;
        assert_eq!((info.bytes_hashed, info.excluded_size), (12, 2));
        assert_eq!((info.skipped_hard_links, info.read_errors), (1, 0));
        assert_eq!(
            (
                info.groups_found,
                info.groups[0].copies,
                info.duplicate_logical_bytes
            ),
            (1, 2, 4)
        );
        assert!(!info.limited);
        assert!(
            report(
                &root.join("循環"),
                None,
                None,
                16,
                Duration::from_secs(3),
                &mut |_| Ok(())
            )
            .is_err()
        );
        Ok(())
    }

    #[test]
    fn duplicate_totals_are_independent_of_display_caps() -> io::Result<()> {
        let root = tempfile::tempdir()?;
        for i in 0..6 {
            fs::write(root.path().join(format!("複本{i}")), b"xxx")?;
        }
        for i in 0..2 {
            fs::write(root.path().join(format!("其他{i}")), b"123456")?;
        }
        let info = report(
            root.path(),
            None,
            None,
            1,
            Duration::from_secs(3),
            &mut |_| Ok(()),
        )?;
        assert_eq!((info.groups_found, info.duplicate_logical_bytes), (2, 21));
        assert_eq!(
            (
                info.groups.len(),
                info.groups[0].copies,
                info.groups[0].files.len()
            ),
            (1, 6, 4)
        );
        assert_eq!(info.groups[0].files[0].path, "複本0");
        assert!(!info.limited);
        let partial = report(root.path(), None, None, 16, Duration::ZERO, &mut |_| Ok(()))?;
        assert!(partial.limited && partial.groups.is_empty());
        Ok(())
    }

    #[test]
    fn rejects_replaced_root() -> io::Result<()> {
        let tmp = tempfile::tempdir()?;
        let root = tmp.path().join("原位置");
        fs::create_dir(&root)?;
        let mut moved = false;
        let info = report(&root, None, None, 16, Duration::from_secs(3), &mut |_| {
            if !moved {
                fs::rename(&root, tmp.path().join("已移走"))?;
                fs::create_dir(&root)?;
                moved = true;
            }
            Ok(())
        });
        assert_eq!(
            info.err().unwrap().kind(),
            ErrorKind::StaleNetworkFileHandle
        );
        Ok(())
    }
}
