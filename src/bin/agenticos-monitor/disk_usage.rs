use anyhow::{Context, Result, ensure};
use base64::{Engine as _, engine::general_purpose::STANDARD};
use rustix::{
    fd::AsFd,
    fs::{self, AtFlags, Dir, FileType, Mode, OFlags, StatxFlags},
    io::Errno,
};
use serde::Serialize;
use std::{
    collections::HashSet,
    ffi::{CStr, OsString},
    io::{self, Write},
    os::fd::BorrowedFd,
    path::{Path, PathBuf},
};

const USAGE: &str = "用法：agenticos-monitor disk-usage 絕對路徑 [1–16] [--json]";
const MAX_RANKED: usize = 16;
const DIRECTORY: OFlags = OFlags::RDONLY
    .union(OFlags::CLOEXEC)
    .union(OFlags::DIRECTORY)
    .union(OFlags::NOFOLLOW);

#[derive(Clone, Copy)]
struct Usage {
    device: fs::Dev,
    inode: u64,
    mount: Option<u64>,
    kind: FileType,
    bytes: u64,
    links: u64,
}

impl Usage {
    fn read(fd: BorrowedFd<'_>, name: &CStr, mount_ids: bool) -> Result<Self, Errno> {
        let flags = AtFlags::SYMLINK_NOFOLLOW | AtFlags::NO_AUTOMOUNT | AtFlags::EMPTY_PATH;
        if mount_ids {
            let fields = StatxFlags::TYPE
                | StatxFlags::NLINK
                | StatxFlags::INO
                | StatxFlags::BLOCKS
                | StatxFlags::MNT_ID;
            let stat = fs::statx(fd, name, flags, fields)?;
            if stat.stx_mask & fields.bits() != fields.bits() {
                return Err(Errno::OPNOTSUPP);
            }
            return Ok(Self {
                device: fs::makedev(stat.stx_dev_major, stat.stx_dev_minor),
                inode: stat.stx_ino,
                mount: Some(stat.stx_mnt_id),
                kind: FileType::from_raw_mode(stat.stx_mode.into()),
                bytes: stat.stx_blocks.saturating_mul(512),
                links: stat.stx_nlink.into(),
            });
        }
        let stat = if name.is_empty() {
            fs::fstat(fd)?
        } else {
            fs::statat(fd, name, flags - AtFlags::EMPTY_PATH)?
        };
        Ok(Self {
            device: stat.st_dev,
            inode: stat.st_ino,
            mount: None,
            kind: FileType::from_raw_mode(stat.st_mode),
            bytes: (stat.st_blocks.max(0) as u64).saturating_mul(512),
            links: stat.st_nlink.into(),
        })
    }
}

struct Frame {
    inode: u64,
    entries: Dir,
}

struct Scan {
    root: Usage,
    hardlinks: HashSet<u64>,
    read_errors: u64,
    skipped_mounts: u64,
    skipped_cycles: u64,
    duplicate_links: u64,
}

impl Scan {
    fn entry(&mut self, parent: &Dir, name: &CStr) -> Option<Usage> {
        let info = parent
            .fd()
            .and_then(|fd| Usage::read(fd, name, self.root.mount.is_some()));
        match info {
            Ok(info) if info.device == self.root.device && info.mount == self.root.mount => {
                Some(info)
            }
            Ok(_) => {
                self.skipped_mounts += 1;
                None
            }
            Err(_) => {
                self.read_errors += 1;
                None
            }
        }
    }

    fn count(&mut self, info: Usage) -> u64 {
        if info.kind != FileType::Directory && info.links > 1 && !self.hardlinks.insert(info.inode)
        {
            self.duplicate_links += 1;
            return 0;
        }
        info.bytes
    }

    fn descend(
        &mut self,
        stack: &[Frame],
        parent: &Dir,
        name: &CStr,
        info: Usage,
    ) -> (u64, Option<Frame>) {
        if info.kind != FileType::Directory {
            return (self.count(info), None);
        }
        if info.inode == self.root.inode || stack.iter().any(|frame| frame.inode == info.inode) {
            self.skipped_cycles += 1;
            return (0, None);
        }
        let child = (|| {
            let fd = fs::openat(parent.fd()?, name, DIRECTORY, Mode::empty())?;
            // 目錄可能在查詢後被替換，走訪前再核對已開啟的目錄。
            let current = Usage::read(fd.as_fd(), c"", self.root.mount.is_some())?;
            if (current.device, current.mount, current.inode)
                != (info.device, info.mount, info.inode)
            {
                return Err(Errno::STALE);
            }
            Dir::new(fd)
        })();
        let frame = match child {
            Ok(entries) => Some(Frame {
                inode: info.inode,
                entries,
            }),
            Err(_) => {
                self.read_errors += 1;
                None
            }
        };
        (info.bytes, frame)
    }
}

#[derive(Serialize)]
struct Row {
    name: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    name_base64: Option<String>,
    kind: &'static str,
    allocated_bytes: u64,
    #[serde(skip)]
    raw_name: Vec<u8>,
}

#[derive(Serialize)]
struct Report {
    allocated_bytes: u64,
    entries: u64,
    read_errors: u64,
    skipped_mounts: u64,
    skipped_cycles: u64,
    duplicate_links: u64,
    mount_ids: bool,
    largest: Vec<Row>,
}

fn children(path: &Path, limit: usize, expected: Option<(fs::Dev, u64)>) -> Result<Report> {
    let path: PathBuf = path.components().collect();
    let root = fs::open(&path, DIRECTORY, Mode::empty()).context("無法開啟指定目錄")?;
    let info =
        Usage::read(root.as_fd(), c"", true).or_else(|_| Usage::read(root.as_fd(), c"", false))?;
    if expected.is_some_and(|identity| identity != (info.device, info.inode)) {
        return Err(Errno::STALE.into());
    }
    let mut root = Dir::new(root)?;
    let mut scan = Scan {
        root: info,
        hardlinks: HashSet::new(),
        read_errors: 0,
        skipped_mounts: 0,
        skipped_cycles: 0,
        duplicate_links: 0,
    };
    let mut total = info.bytes;
    let mut entries = 0;
    let mut largest = Vec::<(u64, Vec<u8>, FileType)>::with_capacity(limit);
    let mut stack = Vec::new();
    while let Some(entry) = root.read() {
        // Dir 在讀取錯誤後停止迭代，保留先前已取得的結果。
        let Ok(entry) = entry else {
            scan.read_errors += 1;
            break;
        };
        let name = entry.file_name();
        if matches!(name.to_bytes(), b"." | b"..") {
            continue;
        }
        let Some(child) = scan.entry(&root, name) else {
            continue;
        };
        let (mut bytes, frame) = scan.descend(&stack, &root, name, child);
        stack.extend(frame);
        while let Some(frame) = stack.last_mut() {
            let Some(entry) = frame.entries.read() else {
                stack.pop();
                continue;
            };
            let Ok(entry) = entry else {
                scan.read_errors += 1;
                stack.pop();
                continue;
            };
            let item = entry.file_name();
            if matches!(item.to_bytes(), b"." | b"..") {
                continue;
            }
            let Some(info) = scan.entry(&frame.entries, item) else {
                continue;
            };
            let parent = &stack.last().expect("目錄堆疊仍有目前的目錄").entries;
            let (more, frame) = scan.descend(&stack, parent, item, info);
            stack.extend(frame);
            bytes = bytes.saturating_add(more);
        }
        entries += 1;
        total = total.saturating_add(bytes);
        let name = name.to_bytes();
        let rank =
            largest.partition_point(|(n, s, _)| *n > bytes || (*n == bytes && s.as_slice() < name));
        if rank < limit {
            if largest.len() == limit {
                largest.pop();
            }
            largest.insert(rank, (bytes, name.to_vec(), child.kind));
        }
    }
    Ok(Report {
        allocated_bytes: total,
        entries,
        read_errors: scan.read_errors,
        skipped_mounts: scan.skipped_mounts,
        skipped_cycles: scan.skipped_cycles,
        duplicate_links: scan.duplicate_links,
        mount_ids: info.mount.is_some(),
        largest: largest
            .into_iter()
            .map(|(allocated_bytes, raw_name, kind)| {
                let text = String::from_utf8_lossy(&raw_name);
                let name_base64 =
                    matches!(text, std::borrow::Cow::Owned(_)).then(|| STANDARD.encode(&raw_name));
                Row {
                    name: text.into_owned(),
                    name_base64,
                    allocated_bytes,
                    raw_name,
                    kind: match kind {
                        FileType::Directory => "directory",
                        FileType::RegularFile => "file",
                        FileType::Symlink => "symlink",
                        _ => "other",
                    },
                }
            })
            .collect(),
    })
}

fn write_ui(report: &Report, out: &mut impl Write) -> io::Result<()> {
    writeln!(
        out,
        "U\t{}\t{}\t{}\t{}\t{}",
        report.allocated_bytes,
        report.entries,
        report.read_errors,
        report.skipped_mounts,
        report.skipped_cycles
    )?;
    // 保留摘要首行，舊桌面可繼續只讀取總計。
    writeln!(out, "R")?;
    for row in &report.largest {
        let kind = match row.kind {
            "directory" => 'd',
            "file" => 'f',
            "symlink" => 'l',
            _ => 'o',
        };
        write!(out, "{kind}\t{}\t", row.allocated_bytes)?;
        for byte in &row.raw_name {
            write!(out, "{byte:02x}")?;
        }
        let label: String = row
            .name
            .chars()
            .map(|c| if c.is_control() { '�' } else { c })
            .collect();
        writeln!(out, "\t{label}")?;
    }
    Ok(())
}

pub(super) fn run(mut args: impl Iterator<Item = OsString>) -> Result<()> {
    let path = PathBuf::from(args.next().context(USAGE)?);
    let option = args.next();
    if option.as_deref().is_some_and(|arg| arg == "--ui-summary") {
        let identity = args.next().context(USAGE)?;
        let (device, inode) = identity
            .to_str()
            .and_then(|id| id.split_once(':'))
            .context(USAGE)?;
        ensure!(path.is_absolute() && args.next().is_none(), USAGE);
        match children(&path, MAX_RANKED, Some((device.parse()?, inode.parse()?))) {
            Ok(report) => write_ui(&report, &mut io::stdout().lock())?,
            Err(error) => {
                let code = match error.downcast_ref::<Errno>().copied() {
                    Some(Errno::STALE | Errno::NOTDIR | Errno::LOOP) => "changed",
                    Some(Errno::NOENT) => "missing",
                    Some(Errno::ACCESS | Errno::PERM) => "permission",
                    _ => "io",
                };
                println!("E\t{code}");
            }
        }
        return Ok(());
    }
    let (limit, json) = match option.as_deref() {
        None => (10, false),
        Some(flag) if flag == "--json" => (10, true),
        Some(count) => {
            let limit = count
                .to_str()
                .context(USAGE)?
                .parse::<usize>()
                .context(USAGE)?;
            let json = match args.next().as_deref() {
                None => false,
                Some(flag) if flag == "--json" => true,
                _ => anyhow::bail!(USAGE),
            };
            (limit, json)
        }
    };
    ensure!(
        path.is_absolute() && (1..=MAX_RANKED).contains(&limit) && args.next().is_none(),
        USAGE
    );
    let report = children(&path, limit, None)?;
    if json {
        println!("{}", serde_json::to_string(&report)?);
    } else {
        use super::system_io::size;
        println!(
            "已配置 {}，直屬項目 {}，讀取錯誤 {}，略過掛載點 {}，略過循環 {}，重複硬連結 {}",
            size(report.allocated_bytes),
            report.entries,
            report.read_errors,
            report.skipped_mounts,
            report.skipped_cycles,
            report.duplicate_links
        );
        println!("ALLOCATED\tTYPE\tNAME");
        for row in report.largest {
            print!(
                "{}\t{}\t{}",
                size(row.allocated_bytes),
                row.kind,
                row.name.escape_debug()
            );
            if let Some(encoded) = row.name_base64 {
                print!(" [base64: {encoded}]");
            }
            println!();
        }
    }
    Ok(())
}
