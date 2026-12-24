//! 單一檔案系統內的唯讀副本掃描。只有同樣大小的非空一般檔案才會讀取內容。
#[cfg(not(target_os = "linux"))]
use super::scan::DIRECTORY;
#[cfg(target_vendor = "apple")]
use super::scan::offline;
use super::scan::{Entry, MAX_DEPTH, MAX_ENTRIES, MountScope, inspect, open_root};
use crate::files::file_range::Bounds;
#[cfg(target_os = "linux")]
use rustix::fs::Mode;
use rustix::fs::{self, Dir, FileType, OFlags, Stat};
use serde::Serialize;
use sha2::{Digest, Sha256};
use std::{
    collections::HashSet,
    ffi::{CString, OsStr},
    fs::File,
    io::{self, ErrorKind, Read},
    os::{
        fd::{AsFd, BorrowedFd, OwnedFd},
        unix::{ffi::OsStrExt, fs::FileExt},
    },
    path::{Component, Path, PathBuf},
    time::{Duration, Instant},
};
#[cfg(target_os = "linux")]
use {rustix::fs::ResolveFlags, std::os::fd::AsRawFd};
use super::scan::hex_path;

const MAX_CANDIDATES: usize = 32_768;
const MAX_PATH_BYTES: usize = 8 * 1024 * 1024;
const MAX_HASH_BYTES: u64 = 64 * 1024 * 1024 * 1024;
const MAX_MEMBERS: usize = 4;
const SAMPLE_MIN: u64 = 4 * 1024 * 1024;
const WINDOW: u64 = 16 * 1024;
const SAMPLE_BYTES: u64 = 3 * WINDOW;
const PROBE_COUNT: usize = 4;

/// CLI 和活動監視器共用的分頁參數。未指定時維持原有輸出。
#[derive(Default)]
pub struct Page {
    offset: Option<usize>,
    limit: Option<usize>,
    summary: bool,
    private: bool,
}

impl Page {
    pub fn option(&mut self, flag: &str, value: Option<&str>) -> anyhow::Result<()> {
        use anyhow::{Context, ensure};
        if flag == "--private" {
            ensure!(!self.private, "不可重複指定獨占空間");
            self.private = true;
            return Ok(());
        }
        if flag == "--summary" {
            ensure!(
                !self.summary && self.offset.is_none() && self.limit.is_none(),
                "摘要不可重複或混用分頁"
            );
            self.summary = true;
            return Ok(());
        }
        ensure!(!self.summary, "摘要不可混用分頁");
        let raw = value.context("缺少分頁數值")?;
        ensure!(raw.bytes().all(|b| b.is_ascii_digit()), "請輸入非負整數");
        let number = raw.parse::<usize>().context("無效的分頁數值")?;
        match flag {
            "--offset" if self.offset.is_none() && number <= MAX_CANDIDATES / 2 => {
                self.offset = Some(number)
            }
            "--limit" if self.limit.is_none() && number > 0 => self.limit = Some(number),
            _ => anyhow::bail!("分頁參數重複或超出範圍"),
        }
        Ok(())
    }

    pub fn validate(&self, max: usize) -> anyhow::Result<()> {
        anyhow::ensure!(self.limit.is_none_or(|n| n <= max), "每頁最多 {max} 組");
        Ok(())
    }
}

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

// 保持原有的完整路徑總長上限。每個有候選檔案的目錄只保留一次，檔名保留原始位元組。
const _: () = assert!(
    MAX_CANDIDATES <= u16::MAX as usize
        && MAX_PATH_BYTES <= u32::MAX as usize
        && libc::PATH_MAX as usize <= u16::MAX as usize
);

#[derive(Default)]
struct Names {
    parents: Vec<Box<Path>>,
    bytes: Vec<u8>,
}

#[derive(Clone, Copy)]
struct Name {
    start: u32,
    len: u16,
    parent: u16,
}

impl Names {
    fn push(&mut self, path: &Path, directory: &mut Option<u16>) -> Name {
        let parent = *directory.get_or_insert_with(|| {
            self.parents.push(path.parent().unwrap().into());
            (self.parents.len() - 1) as u16
        });
        let bytes = path.file_name().unwrap().as_bytes();
        let name = Name {
            start: self.bytes.len() as u32,
            len: bytes.len() as u16,
            parent,
        };
        self.bytes.extend_from_slice(bytes);
        name
    }

    fn parts(&self, name: Name) -> (&Path, &OsStr) {
        let offset = name.start as usize;
        (
            &self.parents[name.parent as usize],
            OsStr::from_bytes(&self.bytes[offset..offset + name.len as usize]),
        )
    }

    fn compare(&self, a: Name, b: Name) -> std::cmp::Ordering {
        let (dir_a, file_a) = self.parts(a);
        let (dir_b, file_b) = self.parts(b);
        if a.parent == b.parent {
            return file_a.cmp(file_b);
        }
        dir_a
            .iter()
            .chain([file_a])
            .cmp(dir_b.iter().chain([file_b]))
    }

    fn write(&self, name: Name, path: &mut PathBuf) {
        let (parent, file) = self.parts(name);
        path.clear();
        path.push(parent);
        path.push(file);
    }
}

struct Candidate {
    name: Name,
    revision: Revision,
}

#[derive(Clone, Copy, Default, Serialize)]
pub struct FileSpace {
    pub allocated_bytes: u64,
    pub private_bytes: Option<u64>,
    pub links: u64,
}

impl FileSpace {
    fn independent(&self) -> u64 {
        if self.links == 1 {
            self.private_bytes.unwrap_or(0)
        } else {
            0
        }
    }
}

#[derive(Clone, Default, Serialize, Debug, PartialEq, Eq)]
pub struct Space {
    pub allocated_bytes: u64,
    pub private_bytes: u64,
    pub shared_bytes: u64,
    pub unclassified_bytes: u64,
    pub unclassified_files: u64,
    pub linked_files: u64,
    pub linked_private_bytes: u64,
    pub extra_private_bytes: u64,
}

impl Space {
    fn group(files: impl Iterator<Item = FileSpace>) -> io::Result<Self> {
        let mut result = Self::default();
        let mut keep = None;
        for file in files {
            result.allocated_bytes = result
                .allocated_bytes
                .checked_add(file.allocated_bytes)
                .ok_or(ErrorKind::InvalidData)?;
            let linked = file.links != 1;
            result.linked_files += u64::from(linked);
            if let Some(n) = file.private_bytes {
                result.private_bytes += n;
                result.shared_bytes += file.allocated_bytes - n;
                if linked {
                    result.linked_private_bytes += n;
                }
            } else {
                result.unclassified_files += 1;
                result.unclassified_bytes += file.allocated_bytes;
            }
            keep = Some(keep.unwrap_or(u64::MAX).min(file.independent()));
        }
        // 每組保留一份。多重硬連結和未判定的檔案不計入可個別移除的獨占量。
        result.extra_private_bytes =
            result.private_bytes - result.linked_private_bytes - keep.unwrap_or(0);
        Ok(result)
    }

    fn add(&mut self, other: &Self) -> io::Result<()> {
        self.allocated_bytes = self
            .allocated_bytes
            .checked_add(other.allocated_bytes)
            .ok_or(ErrorKind::InvalidData)?;
        self.private_bytes += other.private_bytes;
        self.shared_bytes += other.shared_bytes;
        self.unclassified_bytes += other.unclassified_bytes;
        self.unclassified_files += other.unclassified_files;
        self.linked_files += other.linked_files;
        self.linked_private_bytes += other.linked_private_bytes;
        self.extra_private_bytes += other.extra_private_bytes;
        Ok(())
    }
}

// 排名時只保留索引，翻到最後一頁也只為實際輸出的路徑配置字串。
struct Rank {
    score: u64,
    start: u16,
    copies: u16,
}

impl Rank {
    fn range(&self) -> std::ops::Range<usize> {
        let start = self.start as usize;
        start..start + self.copies as usize
    }
}

#[derive(Serialize)]
pub struct Member {
    pub path: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub space: Option<FileSpace>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub path_hex: Option<String>,
    #[serde(skip)]
    pub relative: PathBuf,
}

impl From<PathBuf> for Member {
    fn from(relative: PathBuf) -> Self {
        Self {
            space: None,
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
    #[serde(skip_serializing_if = "Option::is_none")]
    pub space: Option<Space>,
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
    #[serde(skip_serializing_if = "Option::is_none")]
    pub space: Option<Space>,
    #[serde(skip_serializing_if = "is_zero")]
    pub sampled_out: u64,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub offset: Option<usize>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub next_offset: Option<usize>,
    #[serde(skip_serializing_if = "std::ops::Not::not")]
    pub summary_only: bool,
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

fn candidates(
    root: BorrowedFd<'_>,
    scope: MountScope,
    names: &mut Names,
    max_path: usize,
    size: Option<&Bounds<u64>>,
    scan: &mut Scan<'_>,
) -> io::Result<Vec<Candidate>> {
    let mut stack = vec![(Dir::read_from(root)?, 0, None)];
    let mut relative = PathBuf::new();
    let mut relative_depth = 0;
    let mut found = Vec::new();
    let mut paths_bytes = 0usize;
    let mut seen = HashSet::new();
    while let Some((entries, depth, directory)) = stack.last_mut() {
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
            Ok(Entry::File(stat)) if stat.st_size <= 0 => continue,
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
                    Ok(child) => stack.push((child, depth, None)),
                    Err(_) => scan.report.read_errors += 1,
                }
            }
        } else if let Entry::File(stat) = entry {
            let Some(revision) = Revision::from_stat(&stat) else {
                continue;
            };
            if size.is_some_and(|range| !range.contains(revision.bytes)) {
                scan.report.excluded_size += 1;
                continue;
            }
            if stat.st_nlink > 1 && !seen.insert((revision.device, revision.inode)) {
                scan.report.skipped_hard_links += 1;
                continue;
            }
            if found.len() >= MAX_CANDIDATES || paths_bytes + length > MAX_PATH_BYTES {
                scan.report.limited = true;
                break;
            }
            paths_bytes += length;
            found.push(Candidate {
                name: names.push(&relative, directory),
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
    relative: &Path,
    before: Revision,
    space: Option<&mut FileSpace>,
    scan: &mut Scan<'_>,
    buffer: &mut [u8],
    sample: bool,
) -> io::Result<Option<[u8; 32]>> {
    let pinned = open_relative(root, scope, relative)?;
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
    // 取樣只能排除不同內容。可能相同的檔案仍須另行開啟、檢查版本、讀完整檔。
    let ranges = if sample {
        [
            (0, WINDOW),
            ((before.bytes - WINDOW) / 2, WINDOW),
            (before.bytes - WINDOW, WINDOW),
        ]
    } else {
        [(0, before.bytes), (0, 0), (0, 0)]
    };
    for (mut offset, mut remaining) in ranges {
        while remaining > 0 {
            if !scan.update()? {
                return Ok(None);
            }
            let wanted = remaining.min(buffer.len() as u64) as usize;
            let slice = &mut buffer[..wanted];
            let read = if sample {
                file.read_at(slice, offset)
            } else {
                file.read(slice)
            };
            let count = match read {
                Ok(0) => return Err(ErrorKind::UnexpectedEof.into()),
                Ok(count) => count,
                Err(error) if error.kind() == ErrorKind::Interrupted => continue,
                Err(error) => return Err(error),
            };
            hash.update(&buffer[..count]);
            scan.report.bytes_hashed += count as u64;
            remaining -= count as u64;
            offset += count as u64;
        }
    }
    let current = open_relative(root, scope, relative)?;
    let stat = fs::fstat(&file)?;
    if let Some(space) = space {
        let allocated = u64::try_from(stat.st_blocks)
            .ok()
            .and_then(|n| n.checked_mul(512))
            .ok_or(ErrorKind::InvalidData)?;
        let private = super::footprint::descriptor_private(file.as_fd(), &stat, allocated);
        *space = FileSpace {
            allocated_bytes: allocated,
            private_bytes: private,
            links: stat.st_nlink as u64,
        };
    }
    if Revision::from_stat(&stat) != Some(before)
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
    report_page(
        path,
        expected,
        size,
        &Page::default(),
        limit,
        duration,
        progress,
    )
}

pub fn report_page(
    path: &Path,
    expected: Option<(fs::Dev, u64)>,
    size: Option<&Bounds<u64>>,
    page: &Page,
    max: usize,
    duration: Duration,
    progress: &mut dyn FnMut(&Report) -> io::Result<()>,
) -> io::Result<Report> {
    page.validate(max)
        .map_err(|e| io::Error::new(ErrorKind::InvalidInput, e))?;
    let limit = if page.summary {
        0
    } else {
        page.limit.unwrap_or(max)
    };
    let offset = page.offset.unwrap_or(0);
    let (root, scope, identity) = open_root(path, expected)?;
    let path = &identity.path;
    let now = Instant::now();
    let mut scan = Scan {
        report: Report::default(),
        cutoff: now + duration,
        next_update: now,
        progress,
    };
    let max_path = (libc::PATH_MAX as usize - 1)
        .saturating_sub(path.as_os_str().len() + usize::from(path != Path::new("/")));
    let mut names = Names::default();
    let mut found = candidates(root.as_fd(), scope, &mut names, max_path, size, &mut scan)?;
    let mut spaces = Vec::new();
    if page.private {
        scan.report.space = Some(Space::default());
        spaces.resize(found.len(), FileSpace::default());
    }
    found.sort_unstable_by(|a, b| {
        b.revision
            .bytes
            .cmp(&a.revision.bytes)
            .then_with(|| names.compare(a.name, b.name))
    });
    let peers = found.chunk_by(|a, b| a.revision.bytes == b.revision.bytes);
    // 只有取樣加上所有完整讀取仍在原始預算內才取樣，避免犧牲可完成的比對。
    let mut spare =
        peers
            .clone()
            .filter(|batch| batch.len() > 1)
            .fold(MAX_HASH_BYTES, |left, batch| {
                left.saturating_sub(batch[0].revision.bytes.saturating_mul(batch.len() as u64))
            });
    let mut buffer = None;
    let mut digests = Vec::new();
    let mut verify = Vec::new();
    let mut members = Vec::new();
    let mut ranks = Vec::new();
    let mut relative = PathBuf::new();
    let mut base = 0;
    for batch in peers {
        let start = base;
        base += batch.len();
        if batch.len() < 2 {
            continue;
        }
        if !scan.update()? {
            break;
        }
        let bytes = batch[0].revision.bytes;
        let block = buffer.get_or_insert_with(|| vec![0; 128 * 1024]);
        digests.clear();
        digests.reserve(batch.len());
        verify.clear();
        if bytes >= SAMPLE_MIN && spare >= SAMPLE_BYTES * batch.len() as u64 {
            // 先分散檢查幾份。若取樣都相同，直接轉入完整比對，避免逐份重讀相同區段。
            let stride = (batch.len() / PROBE_COUNT).max(1);
            let order = (0..stride).flat_map(|start| (start..batch.len()).step_by(stride));
            let before = scan.report.bytes_hashed;
            verify.resize(batch.len(), false);
            for (position, i) in order.enumerate() {
                names.write(batch[i].name, &mut relative);
                match hash_candidate(
                    root.as_fd(),
                    scope,
                    &relative,
                    batch[i].revision,
                    None,
                    &mut scan,
                    block,
                    true,
                ) {
                    Ok(Some(hash)) => digests.push((hash, i as u16)),
                    Ok(None) => break,
                    Err(_) => scan.report.read_errors += 1,
                }
                if position + 1 == PROBE_COUNT
                    && batch.len() > PROBE_COUNT
                    && digests.len() == PROBE_COUNT
                    && digests.iter().all(|d| d.0 == digests[0].0)
                {
                    digests.clear();
                    verify.clear();
                    break;
                }
            }
            spare -= scan.report.bytes_hashed - before;
            if !digests.is_empty() {
                digests.sort_unstable();
                for rows in digests.chunk_by(|a, b| a.0 == b.0) {
                    if rows.len() == 1 {
                        scan.report.sampled_out += 1;
                        spare += bytes;
                    } else {
                        for &(_, i) in rows {
                            verify[i as usize] = true;
                        }
                    }
                }
            }
            digests.clear();
        }
        // 重用同一個陣列，避免為每個不同的雜湊值配置路徑清單。
        for (i, candidate) in batch.iter().enumerate() {
            if !verify.is_empty() && !verify[i] {
                continue;
            }
            if bytes > MAX_HASH_BYTES - scan.report.bytes_hashed {
                scan.report.limited = true;
                break;
            }
            names.write(candidate.name, &mut relative);
            match hash_candidate(
                root.as_fd(),
                scope,
                &relative,
                candidate.revision,
                spaces.get_mut(start + i),
                &mut scan,
                block,
                false,
            ) {
                Ok(Some(hash)) => digests.push((hash, i as u16)),
                Ok(None) => break,
                Err(_) => scan.report.read_errors += 1,
            }
        }
        digests.sort_unstable();
        for rows in digests
            .chunk_by(|a, b| a.0 == b.0)
            .filter(|rows| rows.len() > 1)
        {
            let copies = rows.len() as u64;
            let extra = bytes * (copies - 1);
            scan.report.groups_found += 1;
            scan.report.duplicate_logical_bytes += extra;
            let indices = rows.iter().map(|&(_, i)| (start + i as usize) as u16);
            let score = if let Some(total) = &mut scan.report.space {
                let usage = Space::group(indices.clone().map(|n| spaces[n as usize]))?;
                total.add(&usage)?;
                usage.extra_private_bytes
            } else {
                extra
            };
            if limit > 0 {
                ranks.push(Rank {
                    score,
                    start: members.len() as u16,
                    copies: copies as u16,
                });
                members.extend(indices);
            }
        }
    }
    let report = &mut scan.report;
    report.summary_only = page.summary;
    if page.offset.is_some() || page.limit.is_some() {
        report.offset = Some(offset);
        if offset + limit < report.groups_found as usize {
            report.next_offset = Some(offset + limit);
        }
    }
    let first = |row: &Rank| &found[members[row.start as usize] as usize];
    let logical = |row: &Rank| first(row).revision.bytes * u64::from(row.copies - 1);
    super::rank_page_by(&mut ranks, offset, limit, |a, b| {
        b.score
            .cmp(&a.score)
            .then_with(|| logical(b).cmp(&logical(a)))
            .then_with(|| names.compare(first(a).name, first(b).name))
    });
    for row in ranks.iter().skip(offset).take(limit) {
        let indices = &mut members[row.range()];
        let file_bytes = found[indices[0] as usize].revision.bytes;
        if page.private {
            // 每組最多顯示四個路徑。先列出獨占量較大的單一連結檔案，同分沿用路徑順序。
            super::rank_page_by(indices, 0, MAX_MEMBERS, |&a, &b| {
                spaces[b as usize]
                    .independent()
                    .cmp(&spaces[a as usize].independent())
                    .then(a.cmp(&b))
            });
        }
        let mut files = Vec::with_capacity(indices.len().min(MAX_MEMBERS));
        for &index in indices.iter().take(MAX_MEMBERS) {
            let mut relative = PathBuf::new();
            names.write(found[index as usize].name, &mut relative);
            let mut file = Member::from(relative);
            file.space = spaces.get(index as usize).copied();
            files.push(file);
        }
        let space = if page.private {
            Some(Space::group(indices.iter().map(|&n| spaces[n as usize]))?)
        } else {
            None
        };
        report.groups.push(Group {
            file_bytes,
            copies: row.copies.into(),
            duplicate_logical_bytes: file_bytes * u64::from(row.copies - 1),
            files,
            space,
        });
    }

    identity.verify()?;
    (scan.progress)(&scan.report)?;
    Ok(scan.report)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::files::file_range::size_bounds;
    use std::{fs, os::unix::fs::symlink};

    #[test]
    fn extra_private_space_keeps_one_copy_and_excludes_unavailable_blocks() -> io::Result<()> {
        let file = |private_bytes, links| FileSpace {
            allocated_bytes: 8192,
            private_bytes,
            links,
        };
        let private = file(Some(8192), 1);
        let shared = file(Some(0), 1);
        let partial = file(Some(4096), 1);
        let unknown = file(None, 1);
        let linked = file(Some(8192), 2);
        let group = |a: [FileSpace; 3]| Space::group(a.into_iter());
        let mut total = group([private, private, partial])?;
        assert_eq!(total.extra_private_bytes, 16384);
        assert_eq!(
            group([shared, private, partial])?.extra_private_bytes,
            12288
        );
        assert_eq!(group([shared, shared, shared])?.extra_private_bytes, 0);
        let other = group([unknown, linked, partial])?;
        assert_eq!(other.extra_private_bytes, 4096);
        total.add(&other)?;
        assert_eq!(total.extra_private_bytes, 20480);
        assert_eq!((total.linked_files, total.linked_private_bytes), (1, 8192));
        assert_eq!(
            (total.unclassified_files, total.unclassified_bytes),
            (1, 8192)
        );
        assert_eq!(
            total.private_bytes + total.shared_bytes + total.unclassified_bytes,
            total.allocated_bytes
        );
        Ok(())
    }

    #[test]
    fn pooled_names_preserve_path_order_and_raw_bytes() {
        let mut names = Names::default();
        let paths: [&[u8]; 8] = [
            b"a-z", b"a/f", b"a/g/z", b"a/g.x", b"a/\xff", b"b", b"b/1", b"\xff/3",
        ];
        let mut original: Vec<_> = paths
            .iter()
            .map(|p| Path::new(OsStr::from_bytes(p)))
            .collect();
        let mut refs: Vec<_> = original.iter().map(|p| names.push(p, &mut None)).collect();
        original.sort_unstable();
        refs.sort_unstable_by(|a, b| names.compare(*a, *b));
        let mut temp = PathBuf::new();
        for (name, path) in refs.into_iter().zip(original) {
            names.write(name, &mut temp);
            assert_eq!(temp, path);
        }
    }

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
    fn samples_exclude_only_differences_and_charge_actual_reads() -> io::Result<()> {
        let root = tempfile::tempdir()?;
        // 前兩份相同，第三份只在取樣區以外不同，其他三份各只改動一個取樣區。
        let positions = [
            None,
            None,
            Some(WINDOW + 1),
            Some(0),
            Some(SAMPLE_MIN / 2),
            Some(SAMPLE_MIN - 1),
        ];
        for (i, pos) in positions.into_iter().enumerate() {
            let file = File::create(root.path().join(i.to_string()))?;
            file.set_len(SAMPLE_MIN)?;
            if let Some(pos) = pos {
                file.write_all_at(b"x", pos)?;
            }
        }
        let info = report(
            root.path(),
            None,
            None,
            16,
            Duration::from_secs(10),
            &mut |_| Ok(()),
        )?;
        assert_eq!(
            (info.sampled_out, info.bytes_hashed),
            (3, 6 * SAMPLE_BYTES + 3 * SAMPLE_MIN)
        );
        assert_eq!((info.groups_found, info.groups[0].copies), (1, 2));
        assert_eq!(info.groups[0].files[1].path, "1");
        assert!(!info.limited);
        Ok(())
    }

    #[test]
    fn matching_probes_fall_back_to_full_comparison() -> io::Result<()> {
        let root = tempfile::tempdir()?;
        for i in 0..8 {
            let file = File::create(root.path().join(i.to_string()))?;
            file.set_len(SAMPLE_MIN)?;
            if i == 7 {
                file.write_all_at(b"x", 0)?;
            }
        }
        let info = report(
            root.path(),
            None,
            None,
            16,
            Duration::from_secs(10),
            &mut |_| Ok(()),
        )?;
        assert_eq!(
            info.bytes_hashed,
            PROBE_COUNT as u64 * SAMPLE_BYTES + 8 * SAMPLE_MIN
        );
        assert_eq!((info.groups_found, info.groups[0].copies), (1, 7));
        assert_eq!(info.sampled_out, 0);
        Ok(())
    }

    #[test]
    fn page_ranking_and_anonymous_totals() -> anyhow::Result<()> {
        let root = tempfile::tempdir()?;
        for (prefix, n, count) in [("a", 2, 3), ("b", 4, 2), ("c", 3, 2), ("d", 3, 4)] {
            for i in 0..count {
                fs::write(root.path().join(format!("{prefix}-{i}")), prefix.repeat(n))?;
            }
        }
        let run = |page: &Page| {
            report_page(
                root.path(),
                None,
                None,
                page,
                3,
                Duration::from_secs(5),
                &mut |_| Ok(()),
            )
        };
        let mut query = Page::default();
        query.option("--limit", Some("2"))?;
        let first = run(&query)?;
        assert_eq!((first.offset, first.next_offset), (Some(0), Some(2)));
        assert_eq!(first.groups[0].files[0].path, "d-0");
        assert_eq!(first.groups[1].files[0].path, "a-0");
        query.option("--offset", Some("2"))?;
        let second = run(&query)?;
        assert_eq!((second.offset, second.next_offset), (Some(2), None));
        assert_eq!(second.groups[0].files[0].path, "b-0");
        assert_eq!(second.groups[1].files[0].path, "c-0");
        assert!(query.option("--summary", None).is_err());
        assert!(query.validate(1).is_err());
        let mut brief = Page::default();
        brief.option("--summary", None)?;
        let totals = run(&brief)?;
        assert_eq!(
            (totals.groups_found, totals.duplicate_logical_bytes),
            (4, 20)
        );
        assert!(totals.summary_only && totals.groups.is_empty() && totals.offset.is_none());
        assert!(!serde_json::to_string(&totals)?.contains("path"));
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
