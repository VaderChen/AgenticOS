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

const USAGE: &str = "用法  agenticos-monitor disk-usage 絕對路徑 [1–16] [--files] [--types] [--ages] [--json] [--progress]";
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
            links: stat.st_nlink.into(),
            modified: ages.then_some(stat.st_mtime as i64),
        })
    }
}

struct Frame {
    inode: u64,
    entries: Dir,
    path_len: usize,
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
    allocated_bytes: u64,
    entries: u64,
    read_errors: u64,
    skipped_mounts: u64,
    skipped_cycles: u64,
    duplicate_links: u64,
    mount_ids: bool,
    largest: Vec<Row>,
    #[serde(flatten)]
    files: Option<FileRanking>,
    #[serde(skip_serializing_if = "Option::is_none")]
    categories: Option<Vec<CategoryRow>>,
    #[serde(skip_serializing_if = "Option::is_none")]
    ages: Option<AgeSummary>,
}

#[derive(Serialize)]
struct FileRanking {
    files_count: u64,
    largest_files: Vec<Row>,
}

#[derive(Clone, Copy)]
#[repr(usize)]
enum Category {
    Images, Audio, Video, Documents, Archives, Packages, DiskImages, Models, Code, HardLinks, Other, Metadata,
}

impl Category {
    const ALL: [(Self, &'static str); 12] = [
        (Self::Images, "images"), (Self::Audio, "audio"), (Self::Video, "video"),
        (Self::Documents, "documents"), (Self::Archives, "archives"), (Self::Packages, "packages"),
        (Self::DiskImages, "disk-images"), (Self::Models, "models"), (Self::Code, "code"),
        (Self::HardLinks, "hard-links"), (Self::Other, "other"), (Self::Metadata, "metadata"),
    ];

    fn for_name(name: &[u8]) -> Self {
        let Some(dot) = name.iter().rposition(|byte| *byte == b'.').filter(|dot| *dot > 0) else {
            return Self::Other;
        };
        let ext = &name[dot + 1..];
        let mut lower = [0; 16];
        let Some(lower) = lower.get_mut(..ext.len()) else {
            return Self::Other;
        };
        lower.copy_from_slice(ext);
        lower.make_ascii_lowercase();
        match &*lower {
            b"png" | b"jpg" | b"jpeg" | b"gif" | b"webp" | b"svg" | b"bmp" | b"tif" | b"tiff"
            | b"heic" | b"heif" | b"avif" | b"ico" | b"dng" => Self::Images,
            b"mp3" | b"wav" | b"flac" | b"aac" | b"m4a" | b"ogg" | b"opus" | b"aiff" | b"alac" => Self::Audio,
            b"mp4" | b"m4v" | b"mkv" | b"webm" | b"mov" | b"avi" | b"mpg" | b"mpeg" | b"wmv"
            | b"flv" | b"m2ts" | b"ogv" => Self::Video,
            b"txt" | b"md" | b"pdf" | b"rtf" | b"doc" | b"docx" | b"xls" | b"xlsx" | b"ppt"
            | b"pptx" | b"odt" | b"ods" | b"odp" | b"pages" | b"numbers" | b"key" | b"epub"
            | b"csv" | b"log" => Self::Documents,
            b"zip" | b"tar" | b"gz" | b"bz2" | b"xz" | b"zst" | b"7z" | b"rar" | b"tgz"
            | b"tbz2" | b"txz" => Self::Archives,
            b"apk" | b"aosapp" | b"deb" | b"rpm" | b"appimage" | b"flatpak" | b"msi" | b"pkg" => Self::Packages,
            b"iso" | b"img" | b"dmg" | b"qcow" | b"qcow2" | b"vdi" | b"vmdk" | b"vhd" | b"vhdx"
            | b"ext4" | b"squashfs" | b"raw" => Self::DiskImages,
            b"gguf" | b"safetensors" | b"onnx" | b"tflite" | b"mlmodel" => Self::Models,
            b"c" | b"h" | b"cc" | b"cpp" | b"hpp" | b"rs" | b"zig" | b"go" | b"sh" | b"ps1"
            | b"js" | b"jsx" | b"ts" | b"tsx" | b"py" | b"rb" | b"php" | b"swift" | b"java"
            | b"kt" | b"cs" | b"html" | b"css" | b"sql" | b"json" | b"yaml" | b"yml" | b"toml"
            | b"xml" => Self::Code,
            _ => Self::Other,
        }
    }
}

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
struct AgeBucket {
    bytes: u64,
    items: u64,
    files_count: u64,
    largest: Vec<Ranked>,
}

struct FileAges {
    now: i64,
    rank_limit: usize,
    include_files: bool,
    buckets: [AgeBucket; AGE_KEYS.len()],
}

impl FileAges {
    fn add(&mut self, info: Usage, path: Option<&[u8]>) {
        let bucket = &mut self.buckets[age_bucket(self.now, info.modified)];
        bucket.bytes = bucket.bytes.saturating_add(info.bytes);
        bucket.items += 1;
        if let Some(path) = path {
            bucket.files_count += 1;
            rank_item(&mut bucket.largest, self.rank_limit, path, info.bytes, FileType::RegularFile);
        }
    }

    fn summary(self) -> AgeSummary {
        let allocated_bytes = self.buckets.iter().map(|bucket| bucket.bytes).fold(0_u64, u64::saturating_add);
        let buckets = AGE_KEYS.into_iter().zip(self.buckets).filter_map(|(period, bucket)| {
            (bucket.items != 0).then(|| AgeRow {
                period, allocated_bytes: bucket.bytes, items: bucket.items,
                files: self.include_files.then(|| FileRanking {
                    files_count: bucket.files_count, largest_files: ranking_rows(bucket.largest),
                }),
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
    limit: usize,
    expected: Option<(fs::Dev, u64)>,
    file_paths: Option<usize>,
    types: bool,
    type_limit: Option<usize>,
    age_limit: Option<usize>,
}

fn children(path: &Path, options: ScanOptions, callback: Option<ProgressCallback<'_>>) -> Result<Report> {
    let ScanOptions { limit, expected, file_paths, types, type_limit, age_limit } = options;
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
    let mut ages = age_limit.map(|rank_limit| FileAges {
        now: chrono::Utc::now().timestamp(), rank_limit, include_files: file_paths.is_some(),
        buckets: Default::default(),
    });
    let mut rank_file = |name: &[u8], basename: &[u8], info: Usage, categories: &mut Option<Categories>| {
        let rank_path = file_paths.filter(|&max| name.len() <= max).map(|_| name);
        if let Some(path) = rank_path {
            files_count += 1;
            rank_item(&mut files, limit, path, info.bytes, FileType::RegularFile);
        }
        if let Some(types) = categories {
            types.record(basename, info, rank_path, type_limit);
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
            if file_paths.is_some() {
                relative.clear();
                relative.extend_from_slice(name.to_bytes());
                frame.path_len = relative.len();
            }
            stack.push(frame);
        }
        while let Some(frame) = stack.last_mut() {
            let parent_len = frame.path_len;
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
            let (more, frame, regular) = scan.descend(&stack, parent, item, info);
            progress.add(more)?;
            if file_paths.is_some() && (frame.is_some() || regular) {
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
        allocated_bytes: total,
        entries,
        read_errors: scan.read_errors,
        skipped_mounts: scan.skipped_mounts,
        skipped_cycles: scan.skipped_cycles,
        duplicate_links: scan.duplicate_links,
        mount_ids: info.mount.is_some(),
        largest: ranking_rows(largest),
        files: file_paths.map(|_| FileRanking { files_count, largest_files: ranking_rows(files) }),
        categories: scan.categories.map(|totals| totals.rows(type_limit.is_some())),
        ages: ages.map(FileAges::summary),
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
    write_ui_rows(&report.largest, out)?;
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
        arg == "--ui-rankings" || arg == "--ui-categories" || arg == "--ui-ages" || arg == "--ui-groups") {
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
        let callback = (mode != Some("--ui-summary"))
            .then_some(&mut report_progress as ProgressCallback<'_>);
        let prefix: PathBuf = path.components().collect();
        let prefix_len = prefix.as_os_str().len() + usize::from(prefix != Path::new("/"));
        let file_paths = matches!(mode, Some("--ui-rankings" | "--ui-categories" | "--ui-ages" | "--ui-groups")).then(||
            (libc::PATH_MAX as usize - 1).saturating_sub(prefix_len));
        let options = ScanOptions {
            limit: MAX_RANKED, expected: Some((device.parse()?, inode.parse()?)), file_paths,
            types: matches!(mode, Some("--ui-categories" | "--ui-ages" | "--ui-groups")),
            type_limit: (mode == Some("--ui-groups")).then_some(UI_AGE_RANKED),
            age_limit: matches!(mode, Some("--ui-ages" | "--ui-groups")).then_some(UI_AGE_RANKED),
        };
        match children(&path, options, callback) {
            Ok(report) => write_ui(&report, &mut out)?,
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
    let (mut json, mut show_progress, mut files, mut types, mut ages) = (false, false, false, false, false);
    for flag in option.into_iter().chain(args) {
        match flag.to_str() {
            Some("--json") if !json => json = true,
            Some("--progress") if !show_progress => show_progress = true,
            Some("--files") if !files => files = true,
            Some("--types") if !types => types = true,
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
        limit, expected: None, file_paths: files.then_some(usize::MAX), types, type_limit: (files && types).then_some(limit), age_limit: ages.then_some(limit),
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
        if files || (!types && !ages) {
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
