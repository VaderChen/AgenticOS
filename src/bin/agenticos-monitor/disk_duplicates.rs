//! 在單一掛載點內依大小和內容搜尋一般檔案的副本。
use agenticos::{monitor::process_location::hex_path, mount_scope::MountScope};
use anyhow::{Context, Result, ensure};
use rustix::fs::{self, Dir, FileType, Mode, OFlags, ResolveFlags, Stat};
use serde::Serialize;
use sha2::{Digest, Sha256};
use std::{
    collections::{BTreeMap, HashSet},
    ffi::{CString, OsStr, OsString},
    fs::File,
    io::{self, ErrorKind, Read, Write},
    os::{
        fd::{AsFd, AsRawFd, BorrowedFd, OwnedFd},
        unix::ffi::OsStrExt,
    },
    path::{Component, Path, PathBuf},
    time::{Duration, Instant},
};

const USAGE: &str = "用法  agenticos-monitor disk-duplicates 絕對目錄 [--json] [--progress]";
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
struct Member {
    path: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    path_hex: Option<String>,
    #[serde(skip)]
    relative: PathBuf,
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
struct Group {
    file_bytes: u64,
    copies: u64,
    duplicate_logical_bytes: u64,
    files: Vec<Member>,
}

#[derive(Default, Serialize)]
struct Report {
    entries_scanned: u64,
    bytes_hashed: u64,
    read_errors: u64,
    skipped_mounts: u64,
    skipped_hard_links: u64,
    limited: bool,
    groups_found: u64,
    duplicate_logical_bytes: u64,
    groups: Vec<Group>,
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

fn candidates(
    root: BorrowedFd<'_>,
    scope: MountScope,
    max_path: usize,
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
        let pinned = match scope.entry(entries.fd()?, name) {
            Ok(Some(pinned)) => pinned,
            Ok(None) => {
                scan.report.skipped_mounts += 1;
                continue;
            }
            Err(_) => {
                scan.report.read_errors += 1;
                continue;
            }
        };
        let stat = match fs::fstat(&pinned) {
            Ok(stat) => stat,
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
        if FileType::from_raw_mode(stat.st_mode) == FileType::Directory {
            let depth = *depth + 1;
            if depth > MAX_DEPTH {
                scan.report.limited = true;
            } else {
                match fs::openat(&pinned, c".", DIRECTORY, Mode::empty()).and_then(Dir::new) {
                    Ok(child) => stack.push((child, depth)),
                    Err(_) => scan.report.read_errors += 1,
                }
            }
        } else if let Some(revision) = Revision::from_stat(&stat) {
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

fn report(
    path: &Path,
    expected: Option<(fs::Dev, u64)>,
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
    if excluded_filesystem(root.as_fd())? {
        return Err(ErrorKind::InvalidInput.into());
    }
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
    let mut found = candidates(root.as_fd(), scope, max_path, &mut scan)?;
    found.sort_unstable_by(|a, b| {
        b.revision
            .bytes
            .cmp(&a.revision.bytes)
            .then_with(|| a.relative.cmp(&b.relative))
    });
    let mut buffer = vec![0; 128 * 1024];
    for peers in found
        .chunk_by(|a, b| a.revision.bytes == b.revision.bytes)
        .filter(|peers| peers.len() > 1)
    {
        if !scan.update()? {
            break;
        }
        let bytes = peers[0].revision.bytes;
        let mut matches: BTreeMap<[u8; 32], (u64, Vec<&Path>)> = BTreeMap::new();
        for candidate in peers {
            if bytes > MAX_HASH_BYTES - scan.report.bytes_hashed {
                scan.report.limited = true;
                break;
            }
            match hash_candidate(root.as_fd(), scope, candidate, &mut scan, &mut buffer) {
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

fn ui(report: &Report, out: &mut impl Write) -> io::Result<()> {
    writeln!(
        out,
        "D\t{}\t{}\t{}\t{}\t{}\t{}",
        report.groups_found,
        report.duplicate_logical_bytes,
        report.read_errors,
        report.skipped_mounts,
        u8::from(report.limited),
        report.groups.len()
    )?;
    for (index, group) in report.groups.iter().enumerate() {
        for member in &group.files {
            let label: String = member
                .path
                .chars()
                .map(|ch| if ch.is_control() { '�' } else { ch })
                .collect();
            writeln!(
                out,
                "F\t{}\t{}\t{}\t{}\t{}",
                index + 1,
                group.copies,
                group.file_bytes,
                hex_path(&member.relative),
                label
            )?;
        }
    }
    Ok(())
}

pub(super) fn run(mut args: impl Iterator<Item = OsString>) -> Result<()> {
    let path = PathBuf::from(args.next().context(USAGE)?);
    ensure!(path.is_absolute(), USAGE);
    let mode = args.next();
    if mode.as_deref() == Some(OsStr::new("--ui-report")) {
        let identity = args.next().context(USAGE)?;
        let (device, inode) = identity
            .to_str()
            .and_then(|id| id.split_once(':'))
            .context(USAGE)?;
        ensure!(args.next().is_none(), USAGE);
        let mut out = io::stdout().lock();
        let result = report(
            &path,
            Some((device.parse()?, inode.parse()?)),
            4,
            Duration::from_secs(100),
            &mut |report| {
                writeln!(
                    out,
                    "P\t{}\t{}",
                    report.entries_scanned, report.bytes_hashed
                )?;
                out.flush()
            },
        );
        match result {
            Ok(result) => ui(&result, &mut out)?,
            Err(error) => {
                let code = match error.kind() {
                    ErrorKind::StaleNetworkFileHandle => "changed",
                    ErrorKind::PermissionDenied => "permission",
                    ErrorKind::NotFound => "missing",
                    ErrorKind::InvalidInput => "invalid",
                    _ => "io",
                };
                writeln!(out, "E\t{code}")?;
            }
        }
        return Ok(());
    }
    let (mut json, mut progress, mut agent) = (false, false, false);
    for flag in mode.into_iter().chain(args) {
        match flag.to_str() {
            Some("--json") if !json => json = true,
            Some("--progress") if !progress => progress = true,
            Some("--agent") if !agent => agent = true,
            _ => anyhow::bail!(USAGE),
        }
    }
    let (limit, seconds) = if agent { (3, 12) } else { (16, 100) };
    let result = report(
        &path,
        None,
        limit,
        Duration::from_secs(seconds),
        &mut |result| {
            if progress {
                writeln!(
                    io::stderr().lock(),
                    "已掃描 {} 項 · 已讀取 {} B",
                    result.entries_scanned,
                    result.bytes_hashed
                )?;
            }
            Ok(())
        },
    )?;
    if json {
        println!("{}", serde_json::to_string(&result)?);
    } else {
        println!(
            "找到 {} 組 · 重複內容的邏輯大小 {} B · 讀取錯誤 {} · 略過掛載點 {}",
            result.groups_found,
            result.duplicate_logical_bytes,
            result.read_errors,
            result.skipped_mounts
        );
        if result.limited {
            println!("掃描達到上限，結果只涵蓋已檢查部分");
        }
        for (index, group) in result.groups.iter().enumerate() {
            println!(
                "#{} · {} 份 · 每份 {} B",
                index + 1,
                group.copies,
                group.file_bytes
            );
            for file in &group.files {
                println!("  {}", file.path.escape_debug());
                if let Some(hex) = &file.path_hex {
                    println!("    hex: {hex}");
                }
            }
        }
    }
    Ok(())
}
