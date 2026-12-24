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
    time::{Duration, Instant},
};

const USAGE: &str = "用法  agenticos-monitor disk-usage 絕對路徑 [1–16] [--files] [--empty-dirs] [--empty-files] [--types] [--ages] [--sizes] [--json] [--progress]";
const MAX_RANKED: usize = 16;
const UI_AGE_RANKED: usize = 8;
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
    logical: u64,
    links: u64,
    modified: Option<i64>,
}

impl Usage {
    fn read(fd: BorrowedFd<'_>, name: &CStr, mount_ids: bool, ages: bool) -> Result<Self, Errno> {
        let flags = AtFlags::SYMLINK_NOFOLLOW | AtFlags::NO_AUTOMOUNT | AtFlags::EMPTY_PATH;
        if mount_ids {
            let fields = StatxFlags::TYPE
                | StatxFlags::NLINK
                | StatxFlags::INO
                | StatxFlags::SIZE
                | StatxFlags::BLOCKS
                | StatxFlags::MNT_ID;
            let requested = if ages { fields | StatxFlags::MTIME } else { fields };
            let stat = fs::statx(fd, name, flags, requested)?;
            if stat.stx_mask & fields.bits() != fields.bits() {
                return Err(Errno::OPNOTSUPP);
            }
            return Ok(Self {
                device: fs::makedev(stat.stx_dev_major, stat.stx_dev_minor),
                inode: stat.stx_ino,
                mount: Some(stat.stx_mnt_id),
                kind: FileType::from_raw_mode(stat.stx_mode.into()),
                bytes: stat.stx_blocks.saturating_mul(512),
                logical: stat.stx_size,
                links: stat.stx_nlink.into(),
                modified: (ages && stat.stx_mask & StatxFlags::MTIME.bits() != 0).then_some(stat.stx_mtime.tv_sec),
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
            logical: stat.st_size.max(0) as u64,
            links: stat.st_nlink.into(),
            modified: ages.then_some(stat.st_mtime as i64),
        })
    }
}

struct Frame {
    inode: u64,
    entries: Dir,
    path_len: usize,
    empty_bytes: Option<u64>,
}

struct Scan {
    root: Usage,
    hardlinks: HashSet<u64>,
    read_errors: u64,
    skipped_mounts: u64,
    skipped_cycles: u64,
    duplicate_links: u64,
    categories: Option<Categories>,
    ages: bool,
}

impl Scan {
    fn entry(&mut self, parent: &Dir, name: &CStr) -> Option<Usage> {
        let info = parent
            .fd()
            .and_then(|fd| Usage::read(fd, name, self.root.mount.is_some(), self.ages));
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

    fn count(&mut self, info: Usage) -> Option<u64> {
        if info.kind != FileType::Directory && info.links > 1 && !self.hardlinks.insert(info.inode)
        {
            self.duplicate_links += 1;
            return None;
        }
        if info.kind != FileType::RegularFile && let Some(categories) = &mut self.categories {
            categories.add(Category::Metadata, info.bytes);
        }
        Some(info.bytes)
    }

    fn descend(
        &mut self,
        stack: &[Frame],
        parent: &Dir,
        name: &CStr,
        info: Usage,
    ) -> (u64, Option<Frame>, bool) {
        if info.kind != FileType::Directory {
            let bytes = self.count(info);
            return (bytes.unwrap_or(0), None, bytes.is_some() && info.kind == FileType::RegularFile);
        }
        if info.inode == self.root.inode || stack.iter().any(|frame| frame.inode == info.inode) {
            self.skipped_cycles += 1;
            return (0, None, false);
        }
        if let Some(categories) = &mut self.categories {
            categories.add(Category::Metadata, info.bytes);
        }
        let child = (|| {
            let fd = fs::openat(parent.fd()?, name, DIRECTORY, Mode::empty())?;
            // 目錄可能在查詢後被替換，走訪前再核對已開啟的目錄。
            let current = Usage::read(fd.as_fd(), c"", self.root.mount.is_some(), false)?;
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
                path_len: 0,
                empty_bytes: Some(info.bytes),
            }),
            Err(_) => {
                self.read_errors += 1;
                None
            }
        };
        (info.bytes, frame, false)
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
    regular_logical_bytes: u64,
    regular_allocated_bytes: u64,
    allocated_bytes: u64,
    entries: u64,
    read_errors: u64,
    skipped_mounts: u64,
    skipped_cycles: u64,
    duplicate_links: u64,
    mount_ids: bool,
    largest: Vec<Row>,
    #[serde(skip_serializing_if = "Option::is_none")]
    empty_directories: Option<EmptyRanking>,
    #[serde(skip_serializing_if = "Option::is_none")]
    empty_files: Option<EmptyRanking>,
    #[serde(flatten)]
    files: Option<FileRanking>,
    #[serde(skip_serializing_if = "Option::is_none")]
    categories: Option<Vec<CategoryRow>>,
    #[serde(skip_serializing_if = "Option::is_none")]
    ages: Option<AgeSummary>,
    #[serde(skip_serializing_if = "Option::is_none")]
    sizes: Option<SizeSummary>,
}

#[derive(Serialize)]
struct EmptyRanking {
    count: u64,
    largest: Vec<Row>,
}

#[derive(Serialize)]
struct FileRanking {
    files_count: u64,
    largest_files: Vec<Row>,
}

use agenticos::files::file_category::Category;

#[derive(Default)]
struct CategoryTotal { allocated_bytes: u64, items: u64, files_count: u64, largest: Vec<Ranked> }

#[derive(Default)]
struct Categories([CategoryTotal; Category::ALL.len()]);

#[derive(Serialize)]
struct CategoryRow {
    kind: &'static str,
    allocated_bytes: u64,
    items: u64,
    #[serde(flatten)]
    files: Option<FileRanking>,
}

impl Categories {
    fn add(&mut self, category: Category, bytes: u64) {
        let total = &mut self.0[category as usize];
        total.allocated_bytes = total.allocated_bytes.saturating_add(bytes);
        total.items = total.items.saturating_add(1);
    }

    fn record(&mut self, name: &[u8], info: Usage, path: Option<&[u8]>, limit: Option<usize>) {
        let kind = if info.links > 1 { Category::HardLinks } else { Category::for_name(name) };
        self.add(kind, info.bytes);
        if let (Some(path), Some(limit)) = (path, limit) {
            let row = &mut self.0[kind as usize];
            row.files_count += 1;
            rank_item(&mut row.largest, limit, path, info.bytes, FileType::RegularFile);
        }
    }

    fn rows(self, detailed: bool) -> Vec<CategoryRow> {
        let mut rows: Vec<_> = Category::ALL.into_iter().zip(self.0).filter_map(|((_, kind), row)| {
            (row.items != 0).then(|| CategoryRow {
                kind, allocated_bytes: row.allocated_bytes, items: row.items,
                files: detailed.then(|| FileRanking {
                    files_count: row.files_count, largest_files: ranking_rows(row.largest),
                }),
            })
        }).collect();
        rows.sort_by(|left, right| right.allocated_bytes.cmp(&left.allocated_bytes));
        rows
    }
}

type Ranked = (u64, Vec<u8>, FileType);

const AGE_KEYS: [&str; 6] = ["week", "month", "year", "older", "future", "unknown"];

fn age_bucket(now: i64, modified: Option<i64>) -> usize {
    const DAY: i64 = 24 * 60 * 60;
    match modified.map(|modified| now.saturating_sub(modified)) {
        Some(..=-1) => 4,
        Some(age) if age <= 7 * DAY => 0,
        Some(age) if age <= 30 * DAY => 1,
        Some(age) if age <= 365 * DAY => 2,
        Some(_) => 3,
        None => 5,
    }
}

#[derive(Default)]
struct FileBucket {
    bytes: u64,
    items: u64,
    files_count: u64,
    largest: Vec<Ranked>,
}

const SIZE_KEYS: [&str; 6] = ["zero", "under_1m", "1m_10m", "10m_100m", "100m_1g", "at_least_1g"];

fn size_bucket(bytes: u64) -> usize {
    const MIB: u64 = 1 << 20;
    [1, MIB, 10 * MIB, 100 * MIB, 1024 * MIB].partition_point(|&bound| bytes >= bound)
}

impl FileBucket {
    fn record(&mut self, bytes: u64, path: Option<&[u8]>, limit: usize) {
        self.bytes = self.bytes.saturating_add(bytes);
        self.items += 1;
        if let Some(path) = path {
            self.files_count += 1;
            rank_item(&mut self.largest, limit, path, bytes, FileType::RegularFile);
        }
    }

    fn ranking(self, include: bool) -> Option<FileRanking> {
        include.then(|| FileRanking {
            files_count: self.files_count, largest_files: ranking_rows(self.largest),
        })
    }
}

#[derive(Serialize)]
struct SizeSummary {
    allocated_bytes: u64,
    buckets: Vec<SizeRow>,
}

#[derive(Serialize)]
struct SizeRow {
    range: &'static str,
    allocated_bytes: u64,
    items: u64,
    #[serde(flatten)]
    files: Option<FileRanking>,
}

impl SizeSummary {
    fn collect(groups: [FileBucket; SIZE_KEYS.len()], include: bool) -> Self {
        let allocated_bytes = groups.iter().fold(0_u64, |n, g| n.saturating_add(g.bytes));
        let buckets = SIZE_KEYS.into_iter().zip(groups).filter(|(_, g)| g.items != 0)
            .map(|(range, g)| SizeRow {
                range, allocated_bytes: g.bytes, items: g.items, files: g.ranking(include),
            }).collect();
        Self { allocated_bytes, buckets }
    }
}

struct FileAges {
    now: i64,
    rank_limit: usize,
    include_files: bool,
    buckets: [FileBucket; AGE_KEYS.len()],
}

impl FileAges {
    fn add(&mut self, info: Usage, path: Option<&[u8]>) {
        let bucket = &mut self.buckets[age_bucket(self.now, info.modified)];
        bucket.record(info.bytes, path, self.rank_limit);
    }

    fn summary(self) -> AgeSummary {
        let allocated_bytes = self.buckets.iter().map(|bucket| bucket.bytes).fold(0_u64, u64::saturating_add);
        let buckets = AGE_KEYS.into_iter().zip(self.buckets).filter_map(|(period, bucket)| {
            (bucket.items != 0).then(|| AgeRow {
                period, allocated_bytes: bucket.bytes, items: bucket.items,
                files: bucket.ranking(self.include_files),
            })
        }).collect();
        AgeSummary { reference_unix_seconds: self.now, allocated_bytes, buckets }
    }
}

#[derive(Serialize)]
struct AgeSummary {
    reference_unix_seconds: i64,
    allocated_bytes: u64,
    buckets: Vec<AgeRow>,
}

#[derive(Serialize)]
struct AgeRow {
    period: &'static str,
    allocated_bytes: u64,
    items: u64,
    #[serde(flatten)]
    files: Option<FileRanking>,
}

fn rank_item(ranking: &mut Vec<Ranked>, limit: usize, name: &[u8], bytes: u64, kind: FileType) {
    let rank = ranking.partition_point(|(n, s, _)| *n > bytes || (*n == bytes && s.as_slice() < name));
    if rank < limit {
        if ranking.len() == limit { ranking.pop(); }
        ranking.insert(rank, (bytes, name.to_vec(), kind));
    }
}

fn ranking_rows(ranking: Vec<Ranked>) -> Vec<Row> {
    ranking.into_iter().map(|(allocated_bytes, raw_name, kind)| {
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
    }).collect()
}

type ProgressCallback<'a> = &'a mut dyn FnMut(u64, u64) -> io::Result<()>;

struct ScanProgress<'a> {
    callback: Option<ProgressCallback<'a>>,
    checked: u64,
    allocated: u64,
    next_update: Instant,
}

impl ScanProgress<'_> {
    fn add(&mut self, bytes: u64) -> io::Result<()> {
        if self.callback.is_none() {
            return Ok(());
        }
        self.checked += 1;
        self.allocated = self.allocated.saturating_add(bytes);
        // 批次檢查單調時鐘，避免每筆中繼資料都觸發時鐘與畫面更新。
        if self.checked % 64 == 0 && Instant::now() >= self.next_update {
            self.report()?;
        }
        Ok(())
    }

    fn report(&mut self) -> io::Result<()> {
        if let Some(callback) = &mut self.callback {
            callback(self.checked, self.allocated)?;
            self.next_update = Instant::now() + Duration::from_millis(125);
        }
        Ok(())
    }
}

struct ScanOptions {
    empty_files: bool,
    empty_dirs: bool,
    limit: usize,
    expected: Option<(fs::Dev, u64)>,
    file_paths: Option<usize>,
    types: bool,
    type_limit: Option<usize>,
    age_limit: Option<usize>,
    size_limit: Option<usize>,
}

fn children(path: &Path, options: ScanOptions, callback: Option<ProgressCallback<'_>>) -> Result<Report> {
    let ScanOptions { empty_files, empty_dirs, limit, expected, file_paths, types, type_limit, age_limit, size_limit } = options;
    let path: PathBuf = path.components().collect();
    let root = fs::open(&path, DIRECTORY, Mode::empty()).context("無法開啟指定目錄")?;
    let info =
        Usage::read(root.as_fd(), c"", true, false).or_else(|_| Usage::read(root.as_fd(), c"", false, false))?;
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
        categories: types.then(Categories::default),
        ages: age_limit.is_some(),
    };
    if let Some(categories) = &mut scan.categories {
        categories.add(Category::Metadata, info.bytes);
    }
    let mut total = info.bytes;
    let mut progress = ScanProgress {
        callback, checked: 0, allocated: info.bytes, next_update: Instant::now(),
    };
    progress.report()?;
    let mut entries = 0;
    let mut largest = Vec::with_capacity(limit);
    let mut files = Vec::new();
    let mut files_count = 0;
    let mut relative = Vec::new();
    let mut empty_count = 0;
    let mut empty_rows = Vec::new();
    let mut zero_rows = Vec::new();
    let mut zero_count = 0;
    let mut ages = age_limit.map(|rank_limit| FileAges {
        now: chrono::Utc::now().timestamp(), rank_limit, include_files: file_paths.is_some(),
        buckets: Default::default(),
    });
    let mut sizes: [FileBucket; SIZE_KEYS.len()] = Default::default();
    let mut regular_logical_bytes = 0u64;
    let mut regular_allocated_bytes = 0u64;
    let mut rank_file = |name: &[u8], basename: &[u8], info: Usage, categories: &mut Option<Categories>| {
        // 在排除重複硬連結後計入，不受排行上限及路徑長度影響。
        regular_logical_bytes = regular_logical_bytes.saturating_add(info.logical);
        regular_allocated_bytes = regular_allocated_bytes.saturating_add(info.bytes);
        // 稀疏檔可能未配置任何區塊，只有邏輯長度為零才是空檔。
        if empty_files && info.logical == 0 && file_paths.is_none_or(|max| name.len() <= max) {
            zero_count += 1;
            if name.len() < libc::PATH_MAX as usize {
                rank_item(&mut zero_rows, limit, name, info.bytes, FileType::RegularFile);
            }
        }
        let rank_path = file_paths.filter(|&max| name.len() <= max).map(|_| name);
        if let Some(path) = rank_path {
            files_count += 1;
            rank_item(&mut files, limit, path, info.bytes, FileType::RegularFile);
        }
        if let Some(types) = categories {
            types.record(basename, info, rank_path, type_limit);
        }
        if let Some(limit) = size_limit {
            sizes[size_bucket(info.bytes)].record(info.bytes, rank_path, limit);
        }
        if let Some(ages) = &mut ages {
            ages.add(info, rank_path);
        }
    };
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
        let (mut bytes, frame, regular) = scan.descend(&stack, &root, name, child);
        progress.add(bytes)?;
        if regular { rank_file(name.to_bytes(), name.to_bytes(), child, &mut scan.categories); }
        if let Some(mut frame) = frame {
            if empty_files || empty_dirs || file_paths.is_some() {
                relative.clear();
                relative.extend_from_slice(name.to_bytes());
                frame.path_len = relative.len();
            }
            stack.push(frame);
        }
        while let Some(frame) = stack.last_mut() {
            let parent_len = frame.path_len;
            let Some(entry) = frame.entries.read() else {
                // 完整讀到結尾才列入。讀取失敗的目錄會從下方的錯誤分支退出。
                if empty_dirs && let Some(allocated) = frame.empty_bytes
                    && file_paths.is_none_or(|max| parent_len <= max) {
                    empty_count += 1;
                    if parent_len < libc::PATH_MAX as usize {
                        rank_item(&mut empty_rows, limit, &relative[..parent_len], allocated, FileType::Directory);
                    }
                }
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
            // 即使項目隱藏、無法取得資訊或跨掛載點，父目錄也已確認非空。
            frame.empty_bytes = None;
            let Some(info) = scan.entry(&frame.entries, item) else {
                continue;
            };
            let parent = &stack.last().expect("目錄堆疊仍有目前的目錄").entries;
            let (more, frame, regular) = scan.descend(&stack, parent, item, info);
            progress.add(more)?;
            if (empty_dirs && frame.is_some()) || ((file_paths.is_some() || empty_files) && (frame.is_some() || regular)) {
                relative.truncate(parent_len);
                relative.push(b'/');
                relative.extend_from_slice(item.to_bytes());
            }
            if regular { rank_file(&relative, item.to_bytes(), info, &mut scan.categories); }
            if let Some(mut frame) = frame {
                frame.path_len = relative.len();
                stack.push(frame);
            }
            bytes = bytes.saturating_add(more);
        }
        entries += 1;
        total = total.saturating_add(bytes);
        rank_item(&mut largest, limit, name.to_bytes(), bytes, child.kind);
    }
    progress.report()?;
    Ok(Report {
        regular_logical_bytes,
        regular_allocated_bytes,
        allocated_bytes: total,
        entries,
        read_errors: scan.read_errors,
        skipped_mounts: scan.skipped_mounts,
        skipped_cycles: scan.skipped_cycles,
        duplicate_links: scan.duplicate_links,
        mount_ids: info.mount.is_some(),
        largest: ranking_rows(largest),
        empty_files: empty_files.then(|| EmptyRanking {
            count: zero_count, largest: ranking_rows(zero_rows),
        }),
        empty_directories: empty_dirs.then(|| EmptyRanking {
            count: empty_count, largest: ranking_rows(empty_rows),
        }),
        files: file_paths.map(|_| FileRanking { files_count, largest_files: ranking_rows(files) }),
        categories: scan.categories.map(|totals| totals.rows(type_limit.is_some())),
        ages: ages.map(FileAges::summary),
        sizes: size_limit.map(|_| SizeSummary::collect(sizes, file_paths.is_some())),
    })
}

fn write_ui(report: &Report, out: &mut impl Write, storage: bool) -> io::Result<()> {
    write!(
        out,
        "U\t{}\t{}\t{}\t{}\t{}",
        report.allocated_bytes,
        report.entries,
        report.read_errors,
        report.skipped_mounts,
        report.skipped_cycles
    )?;
    // 僅在新版桌面要求時擴充摘要，舊協定維持五欄。
    if storage {
        write!(out, "\t{}\t{}\t{}", report.regular_logical_bytes,
               report.regular_allocated_bytes, report.duplicate_links)?;
    }
    writeln!(out)?;
    writeln!(out, "R")?;
    write_ui_rows(&report.largest, out)?;
    if let Some(empty) = &report.empty_files {
        writeln!(out, "Z\t{}", empty.count)?;
        write_ui_rows(&empty.largest, out)?;
    }
    if let Some(empty) = &report.empty_directories {
        writeln!(out, "E\t{}", empty.count)?;
        write_ui_rows(&empty.largest, out)?;
    }
    if let Some(files) = &report.files {
        writeln!(out, "F\t{}", files.files_count)?;
        write_ui_rows(&files.largest_files, out)?;
    }
    if let Some(categories) = &report.categories {
        if categories.first().is_some_and(|row| row.files.is_some()) {
            writeln!(out, "T\t{}", report.allocated_bytes)?;
        } else {
            writeln!(out, "C")?;
        }
        for row in categories {
            if let Some(files) = &row.files {
                writeln!(out, "B\t{}\t{}\t{}\t{}", row.kind, row.allocated_bytes, row.items, files.files_count)?;
                write_ui_rows(&files.largest_files, out)?;
            } else {
                writeln!(out, "{}\t{}\t{}", row.kind, row.allocated_bytes, row.items)?;
            }
        }
    }
    if let Some(ages) = &report.ages {
        writeln!(out, "A\t{}", ages.allocated_bytes)?;
        for row in &ages.buckets {
            let Some(files) = &row.files else { continue; };
            writeln!(out, "B\t{}\t{}\t{}\t{}", row.period, row.allocated_bytes, row.items, files.files_count)?;
            write_ui_rows(&files.largest_files, out)?;
        }
    }
    if let Some(sizes) = &report.sizes {
        writeln!(out, "S\t{}", sizes.allocated_bytes)?;
        for row in &sizes.buckets {
            let Some(files) = &row.files else { continue; };
            writeln!(out, "B\t{}\t{}\t{}\t{}", row.range, row.allocated_bytes, row.items, files.files_count)?;
            write_ui_rows(&files.largest_files, out)?;
        }
    }
    Ok(())
}

fn write_ui_rows(rows: &[Row], out: &mut impl Write) -> io::Result<()> {
    for row in rows {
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
    let mut option = args.next();
    if option.as_deref().is_some_and(|arg| arg == "--ui-summary" || arg == "--ui-progress" ||
        arg == "--ui-rankings" || arg == "--ui-categories" || arg == "--ui-ages" || arg == "--ui-groups" || arg == "--ui-empty" || arg == "--ui-sizes" || arg == "--ui-zero" || arg == "--ui-storage") {
        let identity = args.next().context(USAGE)?;
        let (device, inode) = identity
            .to_str()
            .and_then(|id| id.split_once(':'))
            .context(USAGE)?;
        ensure!(path.is_absolute() && args.next().is_none(), USAGE);
        let mut out = io::stdout().lock();
        let mut report_progress = |checked, allocated| {
            writeln!(out, "P\t{checked}\t{allocated}")?;
            out.flush()
        };
        let mode = option.as_deref().and_then(std::ffi::OsStr::to_str);
        let storage = mode == Some("--ui-storage");
        let empty_files = storage || mode == Some("--ui-zero");
        let sizes = empty_files || mode == Some("--ui-sizes");
        let empty_dirs = sizes || mode == Some("--ui-empty");
        let mode = if empty_dirs { Some("--ui-groups") } else { mode };
        let callback = (mode != Some("--ui-summary"))
            .then_some(&mut report_progress as ProgressCallback<'_>);
        let prefix: PathBuf = path.components().collect();
        let prefix_len = prefix.as_os_str().len() + usize::from(prefix != Path::new("/"));
        let file_paths = matches!(mode, Some("--ui-rankings" | "--ui-categories" | "--ui-ages" | "--ui-groups")).then(||
            (libc::PATH_MAX as usize - 1).saturating_sub(prefix_len));
        let options = ScanOptions {
            empty_files, empty_dirs, limit: MAX_RANKED, expected: Some((device.parse()?, inode.parse()?)), file_paths,
            types: matches!(mode, Some("--ui-categories" | "--ui-ages" | "--ui-groups")),
            type_limit: (mode == Some("--ui-groups")).then_some(UI_AGE_RANKED),
            size_limit: sizes.then_some(UI_AGE_RANKED),
            age_limit: matches!(mode, Some("--ui-ages" | "--ui-groups")).then_some(UI_AGE_RANKED),
        };
        match children(&path, options, callback) {
            Ok(report) => write_ui(&report, &mut out, storage)?,
            Err(error) => {
                let code = match error.downcast_ref::<Errno>().copied() {
                    Some(Errno::STALE | Errno::NOTDIR | Errno::LOOP) => "changed",
                    Some(Errno::NOENT) => "missing",
                    Some(Errno::ACCESS | Errno::PERM) => "permission",
                    _ => "io",
                };
                writeln!(out, "E\t{code}")?;
            }
        }
        return Ok(());
    }
    let limit = match option.as_deref() {
        Some(count) if !count.as_encoded_bytes().starts_with(b"--") => {
            let limit = count
                .to_str()
                .context(USAGE)?
                .parse::<usize>()
                .context(USAGE)?;
            option = args.next();
            limit
        }
        _ => 10,
    };
    let mut empty_files = false;
    let mut empty_dirs = false;
    let mut sizes = false;
    let (mut json, mut show_progress, mut files, mut types, mut ages) = (false, false, false, false, false);
    for flag in option.into_iter().chain(args) {
        match flag.to_str() {
            Some("--json") if !json => json = true,
            Some("--progress") if !show_progress => show_progress = true,
            Some("--empty-files") if !empty_files => empty_files = true,
            Some("--empty-dirs") if !empty_dirs => empty_dirs = true,
            Some("--files") if !files => files = true,
            Some("--types") if !types => types = true,
            Some("--sizes") if !sizes => sizes = true,
            Some("--ages") if !ages => ages = true,
            _ => anyhow::bail!(USAGE),
        }
    }
    ensure!(path.is_absolute() && (1..=MAX_RANKED).contains(&limit), USAGE);
    use super::system_io::size;
    let mut report_progress = |checked, allocated| {
        writeln!(io::stderr().lock(), "已掃描 {checked} 項 · 已配置 {}", size(allocated))
    };
    let callback = show_progress.then_some(&mut report_progress as ProgressCallback<'_>);
    let options = ScanOptions {
        empty_files, empty_dirs, limit, expected: None, file_paths: files.then_some(usize::MAX), types, type_limit: (files && types).then_some(limit), age_limit: ages.then_some(limit), size_limit: sizes.then_some(limit),
    };
    let report = children(&path, options, callback)?;
    if json {
        println!("{}", serde_json::to_string(&report)?);
    } else {
        println!(
            "已配置 {}，直屬項目 {}，讀取錯誤 {}，略過掛載點 {}，略過循環 {}，重複硬連結 {}",
            size(report.allocated_bytes),
            report.entries,
            report.read_errors,
            report.skipped_mounts,
            report.skipped_cycles,
            report.duplicate_links
        );
        println!("一般檔案邏輯大小 {}，一般檔案已配置 {}",
                 size(report.regular_logical_bytes), size(report.regular_allocated_bytes));
        if let Some(categories) = report.categories {
            println!("ALLOCATED\tITEMS\tCATEGORY");
            for row in categories {
                println!("{}\t{}\t{}", size(row.allocated_bytes), row.items, row.kind);
                if let Some(files) = row.files {
                    for file in files.largest_files { print_row(file, "  "); }
                }
            }
        }
        if let Some(ages) = report.ages {
            println!("ALLOCATED\tITEMS\tPERIOD");
            for row in ages.buckets {
                println!("{}\t{}\t{}", size(row.allocated_bytes), row.items, row.period);
                if let Some(files) = row.files {
                    for file in files.largest_files {
                        print_row(file, "  ");
                    }
                }
            }
        }
        if let Some(sizes) = report.sizes {
            println!("ALLOCATED\tITEMS\tSIZE_RANGE");
            for row in sizes.buckets {
                println!("{}\t{}\t{}", size(row.allocated_bytes), row.items, row.range);
                if let Some(files) = row.files {
                    for file in files.largest_files {
                        print_row(file, "  ");
                    }
                }
            }
        }
        if let Some(empty) = report.empty_directories {
            println!("空資料夾 {} 個，列出 {} 個", empty.count, empty.largest.len());
            for row in empty.largest { print_row(row, ""); }
        }
        if let Some(empty) = report.empty_files {
            println!("空檔案 {} 個，列出 {} 個", empty.count, empty.largest.len());
            for row in empty.largest { print_row(row, ""); }
        }
        if files || (!types && !ages && !sizes && !empty_dirs && !empty_files) {
            println!("ALLOCATED\tTYPE\tNAME");
            for row in report.files.map_or(report.largest, |files| files.largest_files) {
                print_row(row, "");
            }
        }
    }
    Ok(())
}

fn print_row(row: Row, indent: &str) {
    print!("{indent}{}\t{}\t{}", super::system_io::size(row.allocated_bytes), row.kind, row.name.escape_debug());
    if let Some(encoded) = row.name_base64 {
        print!(" [base64: {encoded}]");
    }
    println!();
}
