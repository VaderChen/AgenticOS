//! 桌面檔案管理員和終端機共用的 Linux 檔案操作。
#[path = "files/app_package.rs"]
mod app_package;
#[path = "files/association.rs"]
mod association;
#[path = "files/text_editor.rs"]
mod text_editor;
#[path = "files/archive.rs"]
mod archive;
#[path = "files/checksums.rs"]
mod checksums;
#[path = "files/desktop_folder.rs"]
mod desktop_folder;
#[path = "files/favorites.rs"]
mod favorites;
#[path = "files/image_preview.rs"]
pub(crate) mod image_preview;
#[path = "files/image_export.rs"]
mod image_export;
#[path = "files/font_preview.rs"]
mod font_preview;
#[path = "files/info.rs"]
mod info;
#[path = "files/picker.rs"]
mod picker;
#[path = "files/recents.rs"]
pub(super) mod recents;
#[path = "files/rename_batch.rs"]
mod rename_batch;
#[path = "files/rename_undo.rs"]
mod rename_undo;
#[path = "files/saved_searches.rs"]
mod saved_searches;
#[path = "files/search.rs"]
mod search;

pub(super) fn validate_selection_filter(query: &OsStr) -> io::Result<()> {
    search::Criteria::for_selection(query).map(drop)
}
#[path = "files/tags.rs"]
mod tags;
#[path = "files/table_preview.rs"]
mod table_preview;
#[path = "files/transfer.rs"]
mod transfer;
#[path = "files/transfer_progress.rs"]
mod transfer_progress;
#[path = "files/trash.rs"]
mod trash;
use agenticos::files::file_bytes;
#[cfg(target_os = "linux")]
use agenticos::documents::pdf_preview;
use rustix::fs::{CWD, RenameFlags, renameat_with};
use std::{
    cmp::Ordering,
    collections::HashSet,
    ffi::{OsStr, OsString},
    fs::{self, OpenOptions},
    io::{self, BufRead, BufReader, ErrorKind, Read, Seek, Write},
    os::unix::{
        ffi::OsStrExt,
        fs::{MetadataExt, OpenOptionsExt},
    },
    path::{Component, Path, PathBuf},
};

// 建立時間只採用檔案系統回報的出生時間。以已開啟的項目查詢，避免路徑變更或跟隨連結。
fn creation_time(file: impl std::os::fd::AsFd) -> io::Result<Option<(i64, u32)>> {
    use rustix::fs::{AtFlags, StatxFlags, statx};
    let stat = statx(file, c"", AtFlags::EMPTY_PATH, StatxFlags::BTIME)?;
    Ok((stat.stx_mask & StatxFlags::BTIME.bits() != 0)
        .then_some((stat.stx_btime.tv_sec, stat.stx_btime.tv_nsec)))
}

const PAGE: usize = 24;
const SELECTION_LIMIT: usize = 1024;
const PREVIEW: usize = 8192;
const USAGE: &str = "請執行 agenticos --files --help 查看檔案與垃圾桶指令";
const HELP: &str = "一般 Linux 檔案操作\n  ls 目錄                         列出內容\n  find 目錄 -iname '*關鍵字*'       搜尋檔名\n  head -c 8192 檔案                預覽檔案開頭\n  cmp -- 檔案一 檔案二              逐位元組比較\n  vi 檔案                          編輯文字\n  mkdir 目錄                       新增資料夾\n  cp -Rn 來源 目的目錄              複製並保留同名項目\n  mv -n 來源 目的路徑               移動或更名並保留同名項目\n  ln -s 來源 連結名稱               指定名稱建立符號連結\n\nAgenticOS 套件資訊\n  agenticos --files app-info 套件  顯示套件版次、分類與 SHA-256\n\nAgenticOS 檔案比較\n  agenticos --files compare-json 檔案一 檔案二  輸出結構化比較結果\n\nAgenticOS 文字內容搜尋\n  agenticos --files search-content 目錄 文字  列出 UTF-8 檔案和第一個命中行\n\nAgenticOS 檔案建立、副本與連結\n  agenticos --files create-file 路徑  新增空白檔案並保留同名項目\n  agenticos --files duplicate 路徑    在同一資料夾建立副本並輸出路徑\n  agenticos --files symlink 路徑      在同一資料夾自動命名並建立符號連結\n\nAgenticOS 批次更名\n  agenticos --files rename-preview 目錄 規則 檔名…\n  agenticos --files rename-apply 目錄 預覽識別碼 規則 檔名…\n  規則為 prefix 文字、suffix 文字、strip_prefix 文字、strip_suffix 文字、extension 副檔名、number 共同名稱 起始編號 before|after 或 replace 尋找文字 替換文字。\n\nAgenticOS 垃圾桶\n  agenticos --files trash 路徑\n  agenticos --files trash-list [起始項目]\n  agenticos --files restore 項目識別碼 [項目識別碼…]\n  agenticos --files restore-to 目的資料夾 項目識別碼…\n  agenticos --files trash-list-json [起始項目]\n  agenticos --files trash-search 關鍵字 [起始項目] [--json]\n  agenticos --files trash-search 'deleted:last7d kind:file 報表' --json\n  deleted: 依移入日期篩選，沿用 modified: 日期語法，unknown 找時間不明的項目。kind: 可填 file、folder、link、other。條件在前，text: 後的內容一律當作文字。\n  agenticos --files trash-empty --yes   永久移除垃圾桶內容\n\nAgenticOS 常用資料夾\n  agenticos --files favorites\n  agenticos --files favorite-add 目錄\n  agenticos --files favorite-remove 路徑";

struct Entry {
    name: OsString,
    kind: char,
    size: u64,
    modified: Option<(i64, i64)>,
}

#[derive(Clone, Copy, Default, PartialEq, Eq, PartialOrd, Ord)]
enum SortKey {
    #[default]
    Name,
    Kind,
    Size,
    Allocated,
    Modified,
    Natural,
}

#[derive(Clone, Copy, Default, PartialEq, Eq, PartialOrd, Ord)]
struct Sort {
    key: SortKey,
    descending: bool,
}

#[derive(Clone, Copy, Default)]
struct Listing {
    sort: Option<Sort>,
    hide_dotfiles: bool,
    badges: bool,
    desktop: bool,
}

impl Listing {
    fn order(self) -> Sort {
        let order = self.sort.unwrap_or_default();
        if self.desktop {
            order.for_desktop()
        } else {
            order
        }
    }
}

fn show_name(name: &OsStr, hide_dotfiles: bool) -> bool {
    !hide_dotfiles || !name.as_bytes().starts_with(b".")
}

fn split_number(bytes: &[u8]) -> (&[u8], &[u8]) {
    let end = bytes
        .iter()
        .position(|byte| !byte.is_ascii_digit())
        .unwrap_or(bytes.len());
    let significant = bytes[..end]
        .iter()
        .position(|byte| *byte != b'0')
        .unwrap_or(end);
    (&bytes[significant..end], &bytes[end..])
}

fn natural_name_order(a: &OsStr, b: &OsStr) -> Ordering {
    let mut left = a.as_bytes();
    let mut right = b.as_bytes();
    while let (Some((&x, tail_x)), Some((&y, tail_y))) =
        (left.split_first(), right.split_first())
    {
        if x.is_ascii_digit() && y.is_ascii_digit() {
            let (nx, rest_x) = split_number(left);
            let (ny, rest_y) = split_number(right);
            // 同位數可直接比對。超長的編號也不需要轉成整數。
            let order = nx.len().cmp(&ny.len()).then_with(|| nx.cmp(ny));
            if order != Ordering::Equal {
                return order;
            }
            left = rest_x;
            right = rest_y;
        } else {
            if x != y {
                return x.cmp(&y);
            }
            left = tail_x;
            right = tail_y;
        }
    }
    // 同一數值可有不同的前導零。以原始檔名固定相同鍵的順序。
    left.len().cmp(&right.len()).then_with(|| a.cmp(b))
}

impl Sort {
    fn parse_search(value: &OsStr) -> Option<Self> {
        Self::parse_field(value, true)
    }

    fn parse(value: &OsStr) -> Option<Self> {
        Self::parse_field(value, false)
    }

    fn parse_field(value: &OsStr, search: bool) -> Option<Self> {
        let (field, direction) = value.to_str()?.split_once(':')?;
        let key = match field {
            "name" => SortKey::Name,
            "kind" if !search => SortKey::Kind,
            "allocated" if search => SortKey::Allocated,
            "size" => SortKey::Size,
            "modified" => SortKey::Modified,
            "natural" => SortKey::Natural,
            _ => return None,
        };
        let descending = match direction {
            "asc" => false,
            "desc" => true,
            _ => return None,
        };
        Some(Self { key, descending })
    }

    fn for_desktop(mut self) -> Self {
        if self.key == SortKey::Name {
            self.key = SortKey::Natural;
        }
        self
    }

    fn compare_field<T: Ord>(self, a: Option<T>, b: Option<T>) -> Ordering {
        match (a, b) {
            (Some(a), Some(b)) if self.descending => b.cmp(&a),
            (Some(a), Some(b)) => a.cmp(&b),
            (Some(_), None) => Ordering::Less,
            (None, Some(_)) => Ordering::Greater,
            (None, None) => Ordering::Equal,
        }
    }

    fn compare_names(self, a: Option<&OsStr>, b: Option<&OsStr>) -> Ordering {
        match (a, b) {
            (Some(a), Some(b)) if self.key == SortKey::Natural && self.descending => {
                natural_name_order(b, a)
            }
            (Some(a), Some(b)) if self.key == SortKey::Natural => natural_name_order(a, b),
            _ => self.compare_field(a, b),
        }
    }

    fn compare(self, a: &Entry, b: &Entry) -> Ordering {
        (a.kind != 'd').cmp(&(b.kind != 'd')).then_with(|| {
            match self.key {
                SortKey::Name | SortKey::Natural => self.compare_names(Some(&a.name), Some(&b.name)),
                SortKey::Kind => self.compare_field(Some(a.kind), Some(b.kind)).then_with(|| {
                    match (a.extension(), b.extension()) {
                        (Some(a), Some(b)) => {
                            let order = a
                                .as_bytes()
                                .iter()
                                .map(u8::to_ascii_lowercase)
                                .cmp(b.as_bytes().iter().map(u8::to_ascii_lowercase));
                            if self.descending { order.reverse() } else { order }
                        }
                        (a, b) => b.is_some().cmp(&a.is_some()),
                    }
                }),
                SortKey::Allocated => unreachable!("配置空間僅用於搜尋結果"),
                SortKey::Size => self.compare_field(
                    (a.kind == 'f').then_some(a.size),
                    (b.kind == 'f').then_some(b.size),
                ),
                SortKey::Modified => self.compare_field(a.modified, b.modified),
            }
            .then_with(|| a.name.cmp(&b.name))
        })
    }
}

impl Entry {
    fn extension(&self) -> Option<&OsStr> {
        if self.kind != 'f' {
            return None;
        }
        Path::new(&self.name)
            .extension()
            .filter(|extension| !extension.is_empty())
    }

    fn previewable(&self) -> bool {
        matches!(self.kind, 'f' | 'l')
    }

    fn preview_anchor(name: &OsStr, fields: Option<&OsStr>) -> Option<Self> {
        let mut entry = Self {
            name: name.to_owned(),
            kind: 'f',
            size: 0,
            modified: None,
        };
        if let Some(fields) = fields {
            let (kind, rest) = fields.to_str()?.split_once('\t')?;
            let (size, modified) = rest.split_once('\t')?;
            entry.kind = match kind {
                "f" => 'f',
                "l" => 'l',
                _ => return None,
            };
            entry.size = size.parse().ok()?;
            if !modified.is_empty() {
                let (seconds, nanos) = modified.split_once(':')?;
                let nanos = nanos
                    .parse()
                    .ok()
                    .filter(|n| (0..1_000_000_000).contains(n))?;
                entry.modified = Some((seconds.parse().ok()?, nanos));
            }
        }
        Some(entry)
    }
}

fn directory_entries(path: &Path, view: Listing) -> io::Result<Vec<Entry>> {
    directory_entries_matching(path, view, usize::MAX, |_| true, |_| true, None)
}

enum FileMatch {
    Size(u64, std::cmp::Ordering),
    Modified((i64, i64), std::cmp::Ordering),
    ModifiedDay(chrono::NaiveDate),
    ModifiedPeriod(search::Bounds<chrono::NaiveDate>),
}

impl FileMatch {
    fn local_day(meta: &fs::Metadata) -> Option<chrono::NaiveDate> {
        let utc = chrono::DateTime::from_timestamp(meta.mtime(), 0)?;
        let local = utc.with_timezone(&chrono::Local);
        utc.naive_utc().checked_add_offset(*local.offset()).map(|time| time.date())
    }

    fn matches(&self, meta: &fs::Metadata) -> bool {
        meta.is_file() && match self {
            Self::Size(size, order) => meta.len().cmp(size) == *order,
            Self::Modified(time, order) => (meta.mtime(), meta.mtime_nsec()).cmp(time) == *order,
            Self::ModifiedPeriod(range) => Self::local_day(meta).is_some_and(|day| range.contains(day)),
            Self::ModifiedDay(day) => Self::local_day(meta) == Some(*day),
        }
    }
}

fn directory_entries_matching(
    path: &Path,
    view: Listing,
    limit: usize,
    include: impl Fn(&OsStr) -> bool,
    include_kind: impl Fn(char) -> bool,
    metadata_filter: Option<FileMatch>,
) -> io::Result<Vec<Entry>> {
    let mut entries = Vec::new();
    for result in fs::read_dir(path)? {
        let item = result?;
        let name = item.file_name();
        if !show_name(&name, view.hide_dotfiles) || !include(&name) {
            continue;
        }
        let kind = match item.file_type() {
            Ok(kind) => kind,
            Err(err) if err.kind() == ErrorKind::NotFound => continue,
            Err(err) => return Err(err),
        };
        let kind = if kind.is_dir() {
            'd'
        } else if kind.is_file() {
            'f'
        } else if kind.is_symlink() {
            'l'
        } else {
            'o'
        };
        if !include_kind(kind) { continue; }
        let metadata = if kind == 'f' || view.sort.is_some() {
            match item.metadata() {
                Ok(meta) => Some(meta),
                Err(err) if err.kind() == ErrorKind::NotFound => continue,
                Err(err) if kind == 'f' => return Err(err),
                Err(_) => None,
            }
        } else {
            None
        };
        if let Some(filter) = &metadata_filter
            && !metadata.as_ref().is_some_and(|m| filter.matches(m))
        {
            continue;
        }
        entries.push(Entry {
            name,
            kind,
            size: if kind == 'f' {
                metadata.as_ref().map_or(0, fs::Metadata::len)
            } else {
                0
            },
            modified: metadata.map(|meta| (meta.mtime(), meta.mtime_nsec())),
        });
        if entries.len() == limit {
            break;
        }
    }
    let sort = view.order();
    entries.sort_unstable_by(|a, b| sort.compare(a, b));
    Ok(entries)
}

fn write_listing(
    path: &Path,
    entries: &[Entry],
    start: usize,
    out: &mut impl Write,
    ui: bool,
    view: Listing,
) -> io::Result<()> {
    let detailed = view.badges || view.sort.is_some();
    let total = entries.len();
    let last = total.saturating_sub(1);
    let start = if ui && start <= last {
        start
    } else {
        start.min(last / PAGE * PAGE)
    };
    if ui {
        writeln!(
            out,
            "{}\t{}\t{start}\t{total}\t{}",
            if view.badges { "L3" } else if detailed { "L2" } else { "L" },
            hex(path.as_os_str()),
            label(path.as_os_str())
        )?;
    } else {
        writeln!(
            out,
            "{} · {}–{} / {total}",
            label(path.as_os_str()),
            start + usize::from(total > 0),
            (start + PAGE).min(total)
        )?;
    }
    for entry in entries.iter().skip(start).take(PAGE) {
        let name = label(&entry.name);
        if ui {
            write!(
                out,
                "{}\t{}\t{}\t",
                entry.kind,
                entry.size,
                hex(&entry.name)
            )?;
            if detailed {
                if let Some((seconds, nanos)) = entry.modified {
                    write!(out, "{seconds}:{nanos}")?;
                }
                write!(out, "\t")?;
            }
            if view.badges {
                let mask = if matches!(entry.kind, 'd' | 'f') {
                    tags::badges(&path.join(&entry.name))
                } else {
                    0
                };
                write!(out, "{mask}\t")?;
            }
            writeln!(out, "{name}")?;
        } else {
            writeln!(out, "{}\t{}\t{name}", entry.kind, entry.size)?;
        }
    }
    if !ui && start + PAGE < total {
        writeln!(out, "下一頁從 {} 開始", start + PAGE)?;
    }
    Ok(())
}

fn listing(
    path: &Path,
    start: usize,
    out: &mut impl Write,
    ui: bool,
    view: Listing,
) -> io::Result<()> {
    let path = fs::canonicalize(path)?;
    write_listing(
        &path,
        &directory_entries(&path, view)?,
        start,
        out,
        ui,
        view,
    )
}

pub(super) fn reveal_path(path: &Path) -> io::Result<PathBuf> {
    let Some(name) = path.file_name() else {
        return fs::canonicalize(path);
    };
    let parent = path
        .parent()
        .filter(|dir| !dir.as_os_str().is_empty())
        .unwrap_or_else(|| Path::new("."));
    // 保留最後一層的原始名稱，讓符號連結可在它所在的資料夾被選取。
    Ok(fs::canonicalize(parent)?.join(name))
}

pub(super) fn resolve_link_target(path: &Path) -> io::Result<PathBuf> {
    let link = reveal_path(path)?;
    let parent = link.parent().ok_or(ErrorKind::InvalidInput)?;
    let target = fs::read_link(&link)?;
    fs::canonicalize(parent.join(target))
}

fn reveal_listing(path: &Path, out: &mut impl Write, view: Listing) -> io::Result<()> {
    let path = reveal_path(path)?;
    let parent = path.parent().ok_or(ErrorKind::InvalidInput)?;
    let name = path.file_name().ok_or(ErrorKind::InvalidInput)?;
    let entries = directory_entries(parent, view)?;
    let index = entries
        .iter()
        .position(|entry| entry.name == name)
        .ok_or(ErrorKind::NotFound)?;
    write_listing(parent, &entries, index / PAGE * PAGE, out, true, view)
}

fn locate_prefix(
    directory: &Path,
    prefix: &OsStr,
    out: &mut impl Write,
    ui: bool,
    view: Listing,
) -> io::Result<()> {
    let prefix = prefix
        .to_str()
        .filter(|value| {
            !value.is_empty()
                && value.len() <= 255
                && !value.contains('/')
                && !value.chars().any(char::is_control)
        })
        .ok_or(ErrorKind::InvalidInput)?;
    let pattern = regex::bytes::RegexBuilder::new(&format!(r"\A{}", regex::escape(prefix)))
        .case_insensitive(true)
        .build()
        .map_err(io::Error::other)?;
    let path = fs::canonicalize(directory)?;
    let entries = directory_entries(&path, view)?;
    let Some((index, entry)) = entries
        .iter()
        .enumerate()
        .find(|(_, entry)| pattern.is_match(entry.name.as_bytes()))
    else {
        return writeln!(out, "{}", if ui { "E\tprefix_missing" } else { "null" });
    };
    let start = index / PAGE * PAGE;
    if ui {
        writeln!(out, "P1\t{}", hex(&entry.name))?;
        return write_listing(&path, &entries, start, out, true, view);
    }
    let matched = path.join(&entry.name);
    let mut result = serde_json::json!({
        "path": matched.to_string_lossy(),
        "kind": entry.kind,
        "position": index + 1,
        "page_start": start,
    });
    if matched.to_str().is_none() {
        result["path_hex"] = serde_json::Value::String(hex(matched.as_os_str()));
    }
    writeln!(out, "{result}")
}

fn select_entries(
    directory: &Path,
    range: Option<(&OsStr, &OsStr)>,
    out: &mut impl Write,
    view: Listing,
) -> io::Result<()> {
    let entries = directory_entries(directory, view)?;
    write_selection(
        entries.iter().map(|entry| entry.name.as_os_str()),
        range,
        out,
    )
}

// 先用檔名篩選，再排除資料夾及連結，避免無關項目佔用勾選額度。
fn select_related_files(
    operation: &OsStr,
    directory: &Path,
    anchor: &OsStr,
    out: &mut impl Write,
    view: Listing,
) -> io::Result<()> {
    fn key(name: &OsStr, by_stem: bool) -> Option<&OsStr> {
        let path = Path::new(name);
        if by_stem { path.file_stem() } else { path.extension().filter(|ext| !ext.is_empty()) }
    }
    use agenticos::files::file_category::Category;
    let by_stem = operation == "select-stem";
    let comparison = match operation.to_str() {
        Some("select-larger" | "select-newer") => Some(std::cmp::Ordering::Greater),
        Some("select-smaller" | "select-older") => Some(std::cmp::Ordering::Less),
        Some("select-size") => Some(std::cmp::Ordering::Equal),
        _ => None,
    };
    let by_time = operation == "select-newer" || operation == "select-older";
    let relative = comparison.is_some_and(|order| !order.is_eq());
    let identity = |meta: &fs::Metadata| {
        (meta.dev(), meta.ino(), meta.len(), by_time.then(|| (meta.mtime(), meta.mtime_nsec())))
    };
    let mut baseline = None;
    let (filter, reference) = if comparison.is_some() || operation == "select-day" {
        validate_file_names(&[anchor])?;
        if !show_name(anchor, view.hide_dotfiles) {
            return Err(ErrorKind::NotFound.into());
        }
        let meta = fs::symlink_metadata(directory.join(anchor))?;
        if !meta.is_file() {
            return Err(ErrorKind::InvalidInput.into());
        }
        let filter = if let Some(order) = comparison {
            if relative {
                baseline = Some(identity(&meta));
            }
            if by_time {
                FileMatch::Modified((meta.mtime(), meta.mtime_nsec()), order)
            } else {
                FileMatch::Size(meta.len(), order)
            }
        } else {
            FileMatch::ModifiedDay(FileMatch::local_day(&meta).ok_or(ErrorKind::InvalidData)?)
        };
        (Some(filter), None)
    } else {
        (None, Some(key(anchor, by_stem).ok_or(ErrorKind::InvalidInput)?))
    };
    // 無法分類時只選同副檔名，避免一次勾選所有未辨識的格式。
    let category = (operation == "select-category")
        .then(|| Category::for_name(anchor.as_bytes()))
        .filter(|c| *c != Category::Other);
    let entries = directory_entries_matching(
        directory, view, SELECTION_LIMIT + 1,
        |name| (!relative || name != anchor) && match category {
            Some(expected) => Category::for_name(name.as_bytes()) == expected,
            None => reference.is_none_or(|expected| {
                key(name, by_stem).is_some_and(|value| value.eq_ignore_ascii_case(expected))
            }),
        },
        |kind| kind == 'f', filter,
    )?;
    if let Some(original) = baseline {
        // 相對篩選不含基準檔，掃描後重新確認檔案身分和比較依據。
        let meta = fs::symlink_metadata(directory.join(anchor))?;
        if !meta.is_file() || identity(&meta) != original {
            return Err(ErrorKind::InvalidData.into());
        }
    } else if entries.len() <= SELECTION_LIMIT && !entries.iter().any(|e| e.name == anchor) {
        return Err(ErrorKind::NotFound.into());
    }
    write_selection(entries.iter().map(|e| e.name.as_os_str()), None, out)
}

fn select_inverse(
    directory: &Path,
    selected: &[OsString],
    out: &mut impl Write,
    view: Listing,
) -> io::Result<()> {
    if !selected.is_empty() {
        validate_file_names(selected)?;
    }
    let excluded: HashSet<_> = selected.iter().map(OsString::as_os_str).collect();
    let entries = directory_entries_matching(directory, view, SELECTION_LIMIT + 1, |name| {
        !excluded.contains(name)
    }, |_| true, None)?;
    write_selection(entries.iter().map(|entry| entry.name.as_os_str()), None, out)
}

fn write_selection<'a>(
    names: impl ExactSizeIterator<Item = &'a OsStr> + Clone,
    range: Option<(&OsStr, &OsStr)>,
    out: &mut impl Write,
) -> io::Result<()> {
    let (start, count) = if let Some((anchor, target)) = range {
        let index = |name: &OsStr| {
            names
                .clone()
                .position(|entry| entry == name)
                .ok_or(ErrorKind::NotFound)
        };
        let (a, b) = (index(anchor)?, index(target)?);
        (a.min(b), a.abs_diff(b) + 1)
    } else {
        (0, names.len())
    };
    if count > SELECTION_LIMIT {
        writeln!(out, "E\tselection_limit")?;
        return Ok(());
    }
    writeln!(out, "N\t{count}")?;
    for name in names.skip(start).take(count) {
        writeln!(out, "{}", hex(name))?;
    }
    Ok(())
}

fn restore_batch(
    keys: &[OsString],
    destination: Option<&Path>,
    out: &mut impl Write,
    ui: bool,
) -> io::Result<()> {
    let mut seen = HashSet::new();
    if keys.is_empty()
        || keys.len() > SELECTION_LIMIT
        || keys.iter().any(|key| {
            key.len() != 64
                || !key
                    .as_bytes()
                    .iter()
                    .all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(b))
                || !seen.insert(key)
        })
    {
        return Err(io::Error::new(
            ErrorKind::InvalidInput,
            "批次還原的識別碼無效、重複或超過上限",
        ));
    }
    let failures = trash::restore_batch(keys, destination)?;
    if ui {
        return write_batch(out, keys.len(), &failures);
    }
    for &(index, kind) in &failures {
        writeln!(
            out,
            "{}\t{}",
            keys[index].to_string_lossy(),
            io::Error::from(kind)
        )?;
    }
    writeln!(
        out,
        "已還原 {} 項，失敗 {} 項。",
        keys.len() - failures.len(),
        failures.len()
    )?;
    if failures.is_empty() {
        Ok(())
    } else {
        out.flush()?;
        Err(io::Error::other("垃圾桶批次還原未完成"))
    }
}

#[derive(Clone, Copy)]
enum Batch<'a> {
    Copy(&'a Path, bool),
    Move(&'a Path, bool),
    Drop(&'a Path),
    Duplicate,
    Symlink(Option<&'a Path>),
    Trash,
}

fn validate_batch_names(directory: &Path, names: &[OsString]) -> io::Result<()> {
    if !directory.is_absolute() {
        return Err(ErrorKind::InvalidInput.into());
    }
    validate_file_names(names)
}

fn validate_file_names(names: &[impl AsRef<OsStr>]) -> io::Result<()> {
    checked_name_set(names).map(drop)
}

fn checked_name_set(names: &[impl AsRef<OsStr>]) -> io::Result<HashSet<&OsStr>> {
    let mut seen = HashSet::new();
    if names.is_empty()
        || names.len() > SELECTION_LIMIT
        || names.iter().any(|name| {
            let name = name.as_ref();
            let path = Path::new(name);
            path.file_name() != Some(name) || name.len() > 255 || !seen.insert(name)
        })
    {
        return Err(ErrorKind::InvalidInput.into());
    }
    Ok(seen)
}

fn batch_files(
    directory: &Path,
    names: &[OsString],
    op: Batch<'_>,
    out: &mut impl Write,
) -> io::Result<()> {
    validate_batch_names(directory, names)?;
    let live = matches!(op, Batch::Copy(..) | Batch::Move(..) | Batch::Drop(_) | Batch::Duplicate);
    let mut progress = transfer_progress::Progress::start(out, live, names.len())?;
    let failures = batch_failures(names, &mut progress, |name, mut observer| {
        let path = directory.join(name);
        match op {
            Batch::Copy(target, keep_both) => {
                transfer::transfer_observed(&path, target, false, keep_both, &mut observer)
            }
            Batch::Move(target, keep_both) => {
                transfer::transfer_observed(&path, target, true, keep_both, &mut observer)
            }
            Batch::Drop(target) => transfer::drop_into_folder(&path, target, &mut observer),
            Batch::Duplicate => transfer::duplicate_observed(&path, &mut observer).map(|_| ()),
            Batch::Symlink(folder) => transfer::make_symlink(&path, folder).map(|_| ()),
            Batch::Trash => trash::put(&path),
        }
    });
    write_batch_codes(out, names.len(), failures.iter().map(|(index, error)| (*index, operation_error(error))))
}

fn batch_failures(
    names: &[OsString],
    progress: &mut transfer_progress::Progress<'_>,
    mut action: impl FnMut(&OsStr, Option<&mut dyn transfer::Observer>) -> io::Result<()>,
) -> Vec<(usize, io::Error)> {
    let mut failures = Vec::new();
    for (index, name) in names.iter().enumerate() {
        if let Err(err) = action(name, progress.observer()) {
            failures.push((index, err));
        }
        if progress.cancelled {
            failures.extend((index+1..names.len()).map(|number| (number, ErrorKind::Interrupted.into())));
            break;
        }
        progress.completed += 1;
    }
    failures
}

fn group_selection(
    directory: &Path,
    name: &OsStr,
    names: &[OsString],
    ui: bool,
    out: &mut impl Write,
) -> io::Result<()> {
    // 先接收桌面的進度要求，讓建立目錄前的衝突等錯誤也能完整送回。
    let mut progress = transfer_progress::Progress::start(out, ui, names.len())?;
    let directory = std::path::absolute(directory)?;
    validate_batch_names(&directory, names)?;
    picker::validate_destination_name(name)?;
    if names.iter().any(|item| item == name) {
        return Err(ErrorKind::AlreadyExists.into());
    }
    progress.observe(transfer::Event::Checkpoint)?;
    let (parent, folder) = transfer::create_group(&directory, name)?;
    let failures = batch_failures(names, &mut progress, |item, observer| {
        transfer::move_group_item(&parent, item, &folder, observer)
    });
    if ui {
        return write_batch_codes(out, names.len(), failures.iter().map(|(index, error)| (*index, operation_error(error))));
    }
    writeln!(out, "{}", directory.join(name).display())?;
    writeln!(out, "已移入 {} 項，失敗 {} 項。", names.len() - failures.len(), failures.len())?;
    for (index, error) in &failures {
        writeln!(out, "{}\t{}", label(&names[*index]), error)?;
    }
    if !failures.is_empty() {
        out.flush()?;
        return Err(io::Error::other("部分項目無法移入新資料夾"));
    }
    Ok(())
}

fn write_batch(out: &mut impl Write, count: usize, failures: &[(usize, ErrorKind)]) -> io::Result<()> {
    write_batch_codes(out, count, failures.iter().map(|&(index, kind)| (index, file_error(kind))))
}

fn write_batch_codes(
    out: &mut impl Write,
    count: usize,
    failures: impl ExactSizeIterator<Item = (usize, &'static str)>,
) -> io::Result<()> {
    writeln!(
        out,
        "B\t{}\t{}",
        count - failures.len(),
        failures.len()
    )?;
    for (index, code) in failures {
        writeln!(out, "{index}\t{code}")?;
    }
    Ok(())
}

fn batch_to_mounted_folder(
    directory: &Path,
    target: &Path,
    expected_mount: u64,
    names: &[OsString],
    copy: bool,
    out: &mut impl Write,
) -> io::Result<()> {
    let opened = transfer::open_dir(target).and_then(|fd| {
        if transfer::mount_id(&fd)? != expected_mount {
            return Err(ErrorKind::StaleNetworkFileHandle.into());
        }
        Ok(fd)
    });
    match opened {
        Ok(fd) => {
            // 整批沿用同一個掛載的描述元。路徑被卸載或重掛時不會落到其他磁碟。
            let destination = transfer::fd_path(&fd);
            let op = if copy {
                Batch::Copy(&destination, false)
            } else {
                Batch::Drop(&destination)
            };
            batch_files(directory, names, op, out)
        }
        Err(error) => {
            validate_batch_names(directory, names)?;
            transfer_progress::Progress::start(out, true, names.len())?;
            let code = operation_error(&error);
            write_batch_codes(out, names.len(), (0..names.len()).map(|index| (index, code)))
        }
    }
}

fn folders(path: &Path, start: usize, hide_dotfiles: bool, out: &mut impl Write) -> io::Result<()> {
    let mut names = Vec::new();
    for entry in fs::read_dir(path)? {
        let entry = entry?;
        let name = entry.file_name();
        if !show_name(&name, hide_dotfiles) {
            continue;
        }
        match entry.file_type() {
            Ok(kind) if kind.is_dir() => names.push(name),
            Ok(_) => {}
            Err(err) if err.kind() == ErrorKind::NotFound => {}
            Err(err) => return Err(err),
        }
    }
    names.sort_unstable_by(|a, b| natural_name_order(a, b));
    let end = start.saturating_add(PAGE);
    let next = if end < names.len() { end } else { 0 };
    writeln!(out, "F\t{next}")?;
    for name in names.iter().skip(start).take(PAGE) {
        writeln!(out, "{}\t{}", hex(name), label(name))?;
    }
    Ok(())
}

fn image_path_json(found: &Path) -> serde_json::Value {
    let mut result = serde_json::json!({"path": found.to_string_lossy()});
    if found.to_str().is_none() {
        result["path_hex"] = serde_json::Value::String(hex(found.as_os_str()));
    }
    result
}

// 單向導覽只查詢可能更近的候選檔。完整查詢只保留兩側各一個檔名。
fn adjacent_image(path: &Path, direction: Option<Ordering>, ui: bool, out: &mut impl Write) -> io::Result<()> {
    let current = path.file_name().ok_or_else(|| io::Error::from(ErrorKind::InvalidInput))?;
    let parent = path.parent().filter(|p| !p.as_os_str().is_empty()).unwrap_or(Path::new("."));
    let directory = fs::canonicalize(parent)?;
    let mut previous: Option<OsString> = None;
    let mut next: Option<OsString> = None;
    let (mut before, mut total, mut present) = (0_u64, 0_u64, false);
    for item in fs::read_dir(&directory)? {
        let item = item?;
        let name = item.file_name();
        if !show_name(&name, true) {
            continue;
        }
        let Some(ext) = Path::new(&name).extension() else { continue };
        if !["png", "jpg", "jpeg", "gif", "bmp", "webp", "svg"].iter().any(|s| ext.eq_ignore_ascii_case(s)) {
            continue;
        }
        let order = natural_name_order(&name, current);
        if direction.is_some_and(|d| d != order) {
            continue;
        }
        let best = if order == Ordering::Less { &mut previous } else { &mut next };
        let closer = best.as_ref().is_none_or(|b| natural_name_order(b, &name) == order);
        if direction.is_some() && !closer {
            continue;
        }
        match item.file_type() {
            Ok(kind) if kind.is_file() => {}
            Ok(_) => continue,
            Err(err) if err.kind() == ErrorKind::NotFound => continue,
            Err(err) => return Err(err),
        }
        total += 1;
        before += u64::from(order == Ordering::Less);
        if order == Ordering::Equal {
            present = true;
        } else if closer {
            *best = Some(name);
        }
    }
    let Some(direction) = direction else {
        let describe = |name: OsString| image_path_json(&directory.join(name));
        let summary = serde_json::json!({
            "previous": previous.map(describe), "next": next.map(describe),
            "position": present.then_some(before + 1), "total": total,
        });
        return writeln!(out, "{summary}");
    };
    let neighbor = if direction == Ordering::Greater { next } else { previous };
    let Some(name) = neighbor else {
        return writeln!(out, "{}", if ui { "N" } else { "null" });
    };
    let found = directory.join(name);
    if ui {
        return writeln!(out, "I\t{}", hex(found.as_os_str()));
    }
    writeln!(out, "{}", image_path_json(&found))
}

fn preview_page(
    path: &Path,
    current: &Entry,
    forward: bool,
    view: Listing,
    out: &mut impl Write,
) -> io::Result<()> {
    let path = fs::canonicalize(path)?;
    let entries = directory_entries(&path, view)?;
    // 檔案尚在時使用現在的位置。移除後以清單原有的排序欄位找相鄰位置。
    let found = entries
        .iter()
        .position(|entry| entry.previewable() && entry.name == current.name);
    let boundary = found.unwrap_or_else(|| {
        let order = view.order();
        entries.partition_point(|entry| order.compare(entry, current).is_lt())
    });
    let index = if forward {
        let start = boundary + usize::from(found.is_some());
        entries[start..]
            .iter()
            .position(Entry::previewable)
            .map(|index| start + index)
    } else {
        entries[..boundary].iter().rposition(Entry::previewable)
    };
    if let Some(index) = index {
        writeln!(out, "P\t{}", index % PAGE)?;
        write_listing(
            &path,
            &entries,
            index / PAGE * PAGE,
            out,
            true,
            view,
        )
    } else {
        writeln!(out, "N")
    }
}

fn label(value: &OsStr) -> String {
    value
        .to_string_lossy()
        .chars()
        .map(|c| if c.is_control() { '�' } else { c })
        .collect()
}

pub(super) fn hex(value: &OsStr) -> String {
    let raw = value.as_bytes();
    let digits = b"0123456789abcdef";
    let mut result = String::with_capacity(raw.len() * 2);
    for byte in raw {
        result.push(digits[(byte >> 4) as usize].into());
        result.push(digits[(byte & 15) as usize].into());
    }
    result
}

pub(super) fn associated_app(path: &Path) -> Option<char> {
    default_open_handler(path, None).map(|handler| char::from(handler.wire()))
}

fn associated_extension(extension: &str) -> Option<FileHandler> {
    match extension {
        "xlsx" => Some(FileHandler::Spreadsheet),
        "docx" | "pptx" => Some(FileHandler::Office),
        "aac" | "aif" | "aiff" | "alac" | "flac" | "m4a" | "mp3" | "oga" | "ogg" | "opus"
        | "wav" | "wma" | "avi" | "flv" | "m2ts" | "m4v" | "mkv" | "mov" | "mp4" | "mpeg"
        | "mpg" | "ogv" | "webm" | "wmv" => Some(FileHandler::Media),
        "html" | "htm" | "xhtml" | "md" | "markdown" | "mkd" | "json" | "jsonc" | "jsonl"
        | "c" | "h" | "cc" | "cpp" | "hpp" | "css" | "go" | "java" | "js" | "jsx" | "kt"
        | "lua" | "php" | "py" | "rb" | "rs" | "sh" | "sql" | "swift" | "toml" | "ts"
        | "tsx" | "xml" | "yaml" | "yml" | "zig" => Some(FileHandler::Document),
        _ => None,
    }
}

fn extension_handlers(extension: &OsStr) -> &'static [FileHandler] {
    use FileHandler::{Document, Media, Office, Paint, Preview, Spreadsheet, Table, Text};
    let Some(extension) = extension.to_str() else {
        return &[];
    };
    match extension {
        "png" | "jpg" | "jpeg" | "gif" | "bmp" | "webp" => &[Preview, Paint],
        "otf" | "ttf" | "ttc" | "otc" => &[Preview],
        #[cfg(target_os = "linux")]
        "pdf" => &[Preview],
        "svg" => &[Preview, Text],
        "csv" | "tsv" | "json" | "jsonl" | "ndjson" => &[Preview, Text, Document, Table],
        "txt" | "text" | "ini" | "conf" | "log" | "properties" | "desktop" => {
            &[Preview, Text, Document]
        }
        _ => match associated_extension(extension) {
            Some(Document) => &[Preview, Text, Document],
            Some(Media) => &[Media],
            Some(Spreadsheet) => &[Spreadsheet],
            Some(Office) => &[Office],
            _ => &[],
        },
    }
}

pub(super) use agenticos::files::file_handler::FileHandler;

pub(super) fn preferred_app(path: &Path) -> Option<FileHandler> {
    let handler = association::configured(path).ok().flatten()?;
    let (_, choices) = file_handlers(path).ok()?;
    choices.contains(&handler).then_some(handler)
}

pub(super) fn default_open_handler(path: &Path, preference: Option<FileHandler>) -> Option<FileHandler> {
    preference.or_else(|| {
        let extension = path.extension()?.to_str()?.to_ascii_lowercase();
        associated_extension(&extension)
    })
}

fn write_open_handlers(path: &Path, ui: bool, out: &mut impl Write) -> io::Result<()> {
    let (path, choices) = file_handlers(path)?;
    if ui {
        let actions: String = choices.iter().map(|handler| char::from(handler.wire())).collect();
        return writeln!(out, "O\t{actions}\t{}", hex(path.as_os_str()));
    }
    let configured = association::configured(&path).ok().flatten();
    let automatic = default_open_handler(&path, configured.filter(|handler| choices.contains(handler)));
    serde_json::to_writer(&mut *out, &serde_json::json!({
        "path": label(path.as_os_str()),
        "path_hex": hex(path.as_os_str()),
        "compatible_apps": choices.iter().map(|handler| handler.name()).collect::<Vec<_>>(),
        "configured_app": configured.map(FileHandler::name),
        "default_dispatch": automatic.map_or("file-manager", FileHandler::name),
    }))?;
    writeln!(out)
}

fn table_extension(path: &Path) -> bool {
    path.extension().is_some_and(|ext| {
        extension_handlers(&ext.to_ascii_lowercase()).contains(&FileHandler::Table)
    })
}

pub(super) fn file_handlers(path: &Path) -> io::Result<(PathBuf, Vec<FileHandler>)> {
    let path = fs::canonicalize(path)?;
    if !fs::symlink_metadata(&path)?.is_file() {
        return Err(ErrorKind::Unsupported.into());
    }
    let source = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NONBLOCK | libc::O_NOFOLLOW)
        .open(&path)?;
    let meta = source.metadata()?;
    if !meta.is_file() {
        return Err(ErrorKind::Unsupported.into());
    }
    let mut reader = BufReader::with_capacity(PREVIEW, source);
    let sample = reader.fill_buf()?;
    #[cfg(target_os = "linux")]
    let pdf = pdf_preview::matches(sample);
    #[cfg(not(target_os = "linux"))]
    let pdf = false;
    let text = !pdf && preview_text(sample, (sample.len() as u64) < meta.len()).is_ok();
    let image = image_preview::format(sample).is_some();
    let office = sample.starts_with(b"PK\x03\x04").then(|| associated_app(&path)).flatten();
    let mut choices = Vec::with_capacity(FileHandler::ALL.len());
    if text || pdf || image || font_preview::matches(sample) {
        choices.push(FileHandler::Preview);
    }
    if text && meta.len() <= text_editor::DOCUMENT_LIMIT as u64 {
        let mut bytes = Vec::new();
        reader
            .take(text_editor::DOCUMENT_LIMIT as u64 + 1)
            .read_to_end(&mut bytes)?;
        if bytes.len() <= text_editor::DOCUMENT_LIMIT && text_editor::valid_content(&bytes) {
            if bytes.len() <= text_editor::LIMIT {
                choices.push(FileHandler::Text);
            }
            choices.push(FileHandler::Document);
        }
        if !bytes.is_empty() && bytes.len() <= agenticos::data::table_tools::MAX_BYTES
            && table_extension(&path) && preview_text(&bytes, false).is_ok()
        {
            choices.push(FileHandler::Table);
        }
    }
    if associated_app(&path) == Some('m') {
        choices.push(FileHandler::Media);
    }
    if image {
        choices.push(FileHandler::Paint);
    }
    if let Some(action @ ('L' | 'E')) = office {
        if let Some(handler) = FileHandler::from_wire(action as u8) { choices.push(handler); }
    }
    Ok((path, choices))
}

fn default_app(path: &Path, change: Option<&OsStr>, ui: bool, out: &mut impl Write) -> io::Result<()> {
    let (resolved, choices) = file_handlers(path)?;
    // 桌面傳回剛確認的路徑，避免連結改指後為另一個檔案類型設定預設。
    if ui && change.is_some() && path != resolved {
        return Err(ErrorKind::StaleNetworkFileHandle.into());
    }
    let path = resolved;
    let extension = association::extension(&path).ok_or(ErrorKind::Unsupported)?;
    let configured = if let Some(change) = change {
        let handler = if change == "system" {
            None
        } else {
            let handler = FileHandler::from_name(change).ok_or(ErrorKind::InvalidInput)?;
            if !choices.contains(&handler) {
                return Err(ErrorKind::Unsupported.into());
            }
            Some(handler)
        };
        association::change(&path, handler)?;
        if ui {
            return writeln!(out, "D");
        }
        handler
    } else {
        // 損壞或來自未支援版本的單項偏好可由面板重新設定。
        match association::configured(&path) {
            Err(error) if error.kind() == ErrorKind::InvalidData => None,
            result => result?,
        }
    };
    if ui {
        let actions: String = choices
            .into_iter()
            .map(|handler| char::from(handler.wire()))
            .collect();
        let default = configured.map_or('s', |handler| char::from(handler.wire()));
        writeln!(
            out,
            "O\t{actions}\t{}\t{}\t{default}",
            hex(path.as_os_str()),
            label(&extension)
        )
    } else {
        writeln!(out, "{}", configured.map_or("system", FileHandler::name))
    }
}

fn default_app_extension(
    value: &OsStr,
    option: Option<&OsStr>,
    ui: bool,
    out: &mut impl Write,
) -> io::Result<()> {
    let extension = association::supplied_extension(value)?;
    let list = option == Some(OsStr::new("--choices"));
    let json = !ui && option == Some(OsStr::new("--json"));
    let choices = extension_handlers(&extension);
    let configured = if let Some(app) = option.filter(|_| !list && !json) {
        let handler = if app == "system" {
            None
        } else {
            let handler = FileHandler::from_name(app).ok_or(ErrorKind::InvalidInput)?;
            if !choices.contains(&handler) {
                return Err(ErrorKind::Unsupported.into());
            }
            Some(handler)
        };
        association::change_extension(&extension, handler)?;
        handler
    } else {
        match association::configured_extension(&extension) {
            Err(error) if list && error.kind() == ErrorKind::InvalidData => None,
            result => result?,
        }
    };
    let app = configured.map_or("system", FileHandler::name);
    if ui {
        let code = configured.map_or('s', |handler| char::from(handler.wire()));
        if list {
            let actions: String = choices.iter().map(|handler| char::from(handler.wire())).collect();
            writeln!(out, "D\t{code}\t{actions}")
        } else {
            writeln!(out, "D\t{code}")
        }
    } else if list {
        serde_json::to_writer(
            &mut *out,
            &serde_json::json!({
                "extension": label(&extension),
                "app": app,
                "choices": choices.iter().copied().map(FileHandler::name).collect::<Vec<_>>(),
            }),
        )?;
        writeln!(out)
    } else if json {
        serde_json::to_writer(
            &mut *out,
            &serde_json::json!({"extension": label(&extension), "app": app}),
        )?;
        writeln!(out)
    } else {
        writeln!(out, "{app}")
    }
}

fn preview_text(bytes: &[u8], truncated: bool) -> io::Result<&str> {
    let text = match std::str::from_utf8(bytes) {
        Ok(text) => text,
        Err(err) if err.error_len().is_none() && truncated => {
            std::str::from_utf8(&bytes[..err.valid_up_to()]).expect("有效 UTF-8 前綴")
        }
        Err(_) => return Err(ErrorKind::InvalidData.into()),
    };
    if text
        .chars()
        .any(|c| c.is_control() && !matches!(c, '\n' | '\r' | '\t'))
    {
        return Err(ErrorKind::InvalidData.into());
    }
    Ok(text)
}

fn byte_offset(value: &OsStr) -> io::Result<u64> {
    let invalid = || io::Error::new(ErrorKind::InvalidInput, "偏移量須為十進位或以 0x 開頭");
    let value = value.to_str().ok_or_else(invalid)?;
    match value.strip_prefix("0x").or_else(|| value.strip_prefix("0X")) {
        Some(hex) if hex.bytes().all(|b| b.is_ascii_hexdigit()) => {
            u64::from_str_radix(hex, 16).map_err(|_| invalid())
        }
        None if value.bytes().all(|b| b.is_ascii_digit()) => value.parse().map_err(|_| invalid()),
        _ => Err(invalid()),
    }
}

#[cfg(target_os = "linux")]
fn pdf_page(path: &Path, page: u32, fit: Option<(u32, u32)>, expected: Option<&str>, out: &mut impl Write) -> io::Result<()> {
    let preview = pdf_preview::render(path, page, fit.unwrap_or(image_preview::MAX_PREVIEW), expected)?;
    let (w, h) = preview.pixels.dimensions();
    writeln!(out, "Y\t{w}\t{h}\t{page}\t{}\t{}", preview.count, preview.revision)?;
    image_preview::write_pixels(&preview.pixels, out)
}

fn preview(path: &Path, out: &mut impl Write, ui: bool, fit: Option<(u32, u32)>) -> io::Result<()> {
    // 私有草稿由桌面開啟單一附件，降權後只從繼承的輸入讀取，不重開路徑。
    if ui && fit.is_some() && path == Path::new("/dev/stdin") {
        let mut input = io::stdin().lock();
        let format = image_preview::format(input.fill_buf()?).ok_or(ErrorKind::InvalidData)?;
        return image_preview::write(input, format, fit, out);
    }
    if !fs::symlink_metadata(path)?.is_file() {
        return Err(ErrorKind::Unsupported.into());
    }
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NONBLOCK | libc::O_NOFOLLOW)
        .open(path)?;
    if !file.metadata()?.is_file() {
        return Err(ErrorKind::Unsupported.into());
    }
    let mut file = BufReader::new(file);
    #[cfg(target_os = "linux")]
    if ui && pdf_preview::matches(file.fill_buf()?) {
        return pdf_page(path, 1, fit, None, out);
    }
    #[cfg(target_os = "linux")]
    if ui && path.extension().is_some_and(|ext| ext.eq_ignore_ascii_case("svg")) {
        return image_preview::write_svg(file, fit, out);
    }
    if ui && font_preview::matches(file.fill_buf()?) {
        match font_preview::draw(&mut file, 0, fit, out) {
            Err(err) if err.kind() == ErrorKind::InvalidData => file.rewind()?,
            result => return result,
        }
    }
    if ui && let Some(format) = image_preview::format(file.fill_buf()?) {
        match image_preview::write(&mut file, format, fit, out) {
            // 部分檔案簽章是 ASCII 開頭。解碼失敗時仍可檢查是否為既有的文字預覽。
            Err(err) if err.kind() == ErrorKind::InvalidData => file.rewind()?,
            result => return result,
        }
    }
    let mut bytes = Vec::new();
    file.take((PREVIEW + 1) as u64).read_to_end(&mut bytes)?;
    let truncated = bytes.len() > PREVIEW;
    bytes.truncate(PREVIEW);
    let text = match preview_text(&bytes, truncated) {
        Err(_) if ui => {
            return file_bytes::read(path, 0, file_bytes::PREVIEW_BYTES, None)?.write_preview(out);
        }
        result => result?,
    };
    if ui {
        writeln!(out, "V\t{}", u8::from(truncated))?;
    }
    out.write_all(text.as_bytes())?;
    if truncated && !ui {
        writeln!(out, "\n只顯示開頭 {PREVIEW} 位元組")?;
    }
    Ok(())
}

fn thumbnail_edge(input: &OsStr, limit: u32) -> io::Result<u32> {
    input.to_str().and_then(|value| value.parse().ok())
        .filter(|value| (1..=limit).contains(value))
        .ok_or(ErrorKind::InvalidInput.into())
}

fn thumbnail_strip(directory: &Path, edge: u32, names: &[OsString], out: &mut impl Write) -> io::Result<()> {
    if names.len() > PAGE { return Err(ErrorKind::InvalidInput.into()); }
    validate_batch_names(directory,names)?;
    let dir = rustix::fs::open(directory,rustix::fs::OFlags::RDONLY | rustix::fs::OFlags::DIRECTORY |
                             rustix::fs::OFlags::NOFOLLOW | rustix::fs::OFlags::CLOEXEC,rustix::fs::Mode::empty())?;
    for name in names {
        match image_preview::thumbnail(&dir,name,edge) {
            Ok(rgb) => {
                out.write_all(&[rgb.width() as u8,rgb.height() as u8])?;
                image_preview::write_pixels(&rgb,out)?;
            }
            Err(_) => out.write_all(&[0,0])?,
        }
        out.flush()?;
    }
    Ok(())
}

fn thumbnail_png(path: &Path, edge: u32, out: &mut impl Write) -> io::Result<()> {
    use image::ImageEncoder;
    let name = path.file_name().ok_or(ErrorKind::InvalidInput)?;
    let parent = path.parent().filter(|parent| !parent.as_os_str().is_empty()).unwrap_or(Path::new("."));
    let dir = rustix::fs::open(parent,rustix::fs::OFlags::RDONLY | rustix::fs::OFlags::DIRECTORY |
                              rustix::fs::OFlags::CLOEXEC,rustix::fs::Mode::empty())?;
    let rgb = image_preview::thumbnail(&dir,name,edge)?;
    image::codecs::png::PngEncoder::new(out)
        .write_image(rgb.as_raw(),rgb.width(),rgb.height(),image::ExtendedColorType::Rgb8)
        .map_err(image_preview::decode_error)
}

fn open_ui_file(
    original: &Path,
    path: &Path,
    fit: Option<(u32, u32)>,
    out: &mut impl Write,
) -> io::Result<()> {
    if let Some(handler) = preferred_app(path) {
        if handler == FileHandler::Preview {
            return preview(path, out, true, fit);
        }
        return writeln!(
            out,
            "H\t{}\t{}",
            char::from(handler.wire()),
            hex(path.as_os_str())
        );
    }
    if app_package::matches(original) {
        return app_package::inspect(original, out, true);
    }
    if app_package::matches(path) {
        return app_package::inspect(path, out, true);
    }
    let archive = archive::matches(path)
        || original
            .extension()
            .is_some_and(|extension| extension.as_bytes().eq_ignore_ascii_case(b"zip"));
    if let Some(app) = if archive { Some('z') } else { associated_app(path) } {
        return writeln!(out, "H\t{app}\t{}", hex(path.as_os_str()));
    }
    preview(path, out, true, fit)
}

fn rename(path: &Path, name: &OsStr) -> io::Result<Option<(PathBuf, rustix::fs::Stat, rename_undo::Entry)>> {
    let mut parts = Path::new(name).components();
    if parts.next() != Some(Component::Normal(name))
        || parts.next().is_some()
        || path.file_name().is_none()
    {
        return Err(ErrorKind::InvalidInput.into());
    }
    if path.file_name() == Some(name) {
        return fs::symlink_metadata(path).map(|_| None);
    }
    let before = path.file_name().unwrap();
    let parent = path.parent().filter(|part| !part.as_os_str().is_empty()).unwrap_or(Path::new("."));
    let folder = rename_undo::open_folder(parent).ok().and_then(|(dir, fd, folder)| {
        let stat = rustix::fs::statat(&fd, before, rustix::fs::AtFlags::SYMLINK_NOFOLLOW).ok()?;
        Some((dir, fd, folder, stat))
    });
    // 由核心在同一個操作檢查名稱衝突，避免更名覆蓋同時新建的檔案。
    let destination: PathBuf = path.with_file_name(name);
    renameat_with(CWD, path, CWD, &destination, RenameFlags::NOREPLACE)?;
    Ok(folder.and_then(|(dir, fd, folder, stat)| {
        let entry = rename_undo::changed(&fd, before, name, &stat)?;
        Some((dir, folder, entry))
    }))
}

fn list_trash(query: &str, start: usize, out: &mut impl Write, ui: bool) -> io::Result<()> {
    let (items, total) = trash::search_prefix(query, start.saturating_add(PAGE))?;
    let last = total.saturating_sub(1);
    let start = if ui && start <= last {
        start
    } else {
        start.min(last / PAGE * PAGE)
    };
    if ui {
        let empty = if query.is_empty() { "\ttrash_empty" } else { "" };
        writeln!(out, "T\t{start}\t{total}{empty}")?;
    }
    for item in items.into_iter().skip(start).take(PAGE) {
        let name = label(&item.name);
        let location = item
            .original
            .as_deref()
            .map(|path| label(path.as_os_str()))
            .unwrap_or_default();
        if ui {
            let mut end = location.len().min(511);
            while !location.is_char_boundary(end) {
                end -= 1;
            }
            writeln!(
                out,
                "{}\t0\t{}\t{name}\t{}\t{}",
                item.kind,
                hex(OsStr::new(&item.key)),
                item.date,
                &location[..end]
            )?;
        } else {
            let path = if location.is_empty() {
                "原始位置不明"
            } else {
                &location
            };
            writeln!(out, "{}\t{}\t{}", item.key, item.date, path)?;
        }
    }
    if !ui && start + PAGE < total {
        writeln!(out, "下一頁從 {} 開始", start + PAGE)?;
    }
    Ok(())
}

fn trash_json(query: &str, start: usize, out: &mut impl Write) -> io::Result<()> {
    const JSON_PAGE: usize = 8;
    let (items, total) = trash::search_prefix(query, start.saturating_add(JSON_PAGE))?;
    let start = start.min(total);
    let end = (start + JSON_PAGE).min(total);
    let entries: Vec<_> = items[start..end]
        .iter()
        .map(|item| {
            let original = item.original.as_deref().map(Path::as_os_str);
            let kind = match item.kind {
                'f' => "file",
                'd' => "directory",
                'l' => "symlink",
                _ => "other",
            };
            serde_json::json!({
                "id": item.key, "name": item.name.to_string_lossy(),
                "name_hex": item.name.to_str().is_none().then(|| hex(&item.name)),
                "original_path": original.map(OsStr::to_string_lossy),
                "original_path_hex": original.filter(|path| path.to_str().is_none()).map(hex),
                "deleted_at_local": (!item.date.is_empty()).then_some(item.date.as_str()),
                "kind": kind,
            })
        })
        .collect();
    serde_json::to_writer(
        &mut *out,
        &serde_json::json!({
            "total": total, "start": start, "next_start": (end < total).then_some(end), "entries": entries,
        }),
    )?;
    writeln!(out)
}

fn trash_query(query: &OsStr) -> io::Result<&str> {
    query.to_str().filter(|text| text.len() < 4096 && !text.chars().any(char::is_control))
        .ok_or_else(|| io::Error::from(ErrorKind::InvalidInput))
}

fn execute(args: &[OsString], out: &mut impl Write, ui: bool, opened: &mut Option<PathBuf>) -> io::Result<()> {
    let invalid = || io::Error::new(ErrorKind::InvalidInput, USAGE);
    let badges = ui && args.first().is_some_and(|flag| flag == "--tag-badges");
    let args = &args[usize::from(badges)..];
    let hide_dotfiles = ui && args.first().is_some_and(|flag| flag == "--hide-dotfiles");
    let args = &args[usize::from(hide_dotfiles)..];
    let (sort, args) = match args {
        [flag, value, rest @ ..] if flag == "--sort" => {
            let parsed = match rest.first().and_then(|cmd| cmd.to_str()) {
                Some("search" | "search-name-json" | "search-filtered" | "search-filtered-json" | "search-content" | "search-content-json") => Sort::parse_search(value),
                Some("list") => Sort::parse(value),
                Some("prefix-json") if !ui => Sort::parse(value),
                Some("reveal-entry" | "prefix-entry" | "open" | "preview-next" | "preview-previous" | "select-entries" | "select-inverse" | "select-extension" | "select-category" | "select-size" | "select-larger" | "select-smaller" | "select-newer" | "select-older" | "select-day" | "select-stem" | "select-files" | "select-folders" | "select-empty" | "select-today" | "select-yesterday" | "select-thisweek" | "select-lastweek" | "select-thismonth" | "select-lastmonth" | "select-noext" | "select-hidden" | "select-links" | "select-filter") if ui => Sort::parse(value),
                _ => None,
            };
            (Some(parsed.ok_or_else(invalid)?), rest)
        }
        _ => (None, args),
    };
    if hide_dotfiles
        && !matches!(
            args.first().and_then(|cmd| cmd.to_str()),
            Some(
                "list"
                    | "reveal-entry"
                    | "prefix-entry"
                    | "open"
                    | "preview-next"
                    | "preview-previous"
                    | "folders"
                    | "search"
                    | "search-content"
                    | "search-filtered"
                    | "search-tag"
                    | "recent"
                    | "select-entries"
                    | "select-inverse"
                    | "select-extension" | "select-category" | "select-size" | "select-larger" | "select-smaller" | "select-newer" | "select-older" | "select-day" | "select-stem" | "select-files" | "select-folders" | "select-empty" | "select-today" | "select-yesterday" | "select-thisweek" | "select-lastweek" | "select-thismonth" | "select-lastmonth" | "select-noext" | "select-hidden" | "select-links" | "select-filter"
            )
        )
    {
        return Err(invalid());
    }
    if badges && !args.first().is_some_and(|cmd| matches!(cmd.to_str(), Some("list" | "reveal-entry" | "prefix-entry" | "open" | "preview-next" | "preview-previous"))) {
        return Err(invalid());
    }
    let view = Listing {
        sort,
        hide_dotfiles,
        badges,
        desktop: ui,
    };
    match args {
        [cmd, path] if cmd == "image-next" || cmd == "image-previous" => {
            let order = if cmd == "image-next" { Ordering::Greater } else { Ordering::Less };
            adjacent_image(Path::new(path), Some(order), ui, out)
        }
        [cmd, path] if !ui && cmd == "image-neighbors" => {
            adjacent_image(Path::new(path), None, false, out)
        }
        [cmd, path] if matches!(cmd.to_str(), Some("tags" | "tags-json")) => {
            tags::read(Path::new(path), ui, cmd == "tags-json", out)
        }
        [cmd, path, color] if !ui && matches!(cmd.to_str(), Some("tag-add" | "tag-remove")) => {
            tags::change(Path::new(path), tags::Tag::parse(color)?, cmd == "tag-add", None, out)
        }
        [cmd, path, color, mode, token] if ui && cmd == "tag-change" => {
            let add = match mode.to_str() {
                Some("add") => true,
                Some("remove") => false,
                _ => return Err(invalid()),
            };
            tags::change(Path::new(path), tags::Tag::parse(color)?, add, Some(token.to_str().ok_or_else(invalid)?), out)
        }
        [cmd, directory, names @ ..] if cmd == "tags-batch" => {
            tags::batch(Path::new(directory), names, None, ui, out)
        }
        [cmd, directory, mode, color, items @ ..] if cmd == "tag-batch" => {
            let add = match mode.to_str() {
                Some("add") => true,
                Some("remove") => false,
                _ => return Err(invalid()),
            };
            let tag = tags::Tag::parse(color)?;
            let (token, names) = if ui {
                let (token, names) = items.split_first().ok_or_else(invalid)?;
                (Some(token.to_str().ok_or_else(invalid)?), names)
            } else {
                (None, items)
            };
            tags::batch(Path::new(directory), names, Some(tags::BatchChange { tag, add, token }), ui, out)
        }
        [cmd, path, color] if matches!(cmd.to_str(), Some("search-tag" | "search-tag-json")) => {
            let output = if cmd == "search-tag-json" {
                search::Output::Agent
            } else if ui {
                search::Output::Desktop
            } else {
                search::Output::Terminal
            };
            search::tagged(Path::new(path), tags::Tag::parse(color)?, hide_dotfiles || output == search::Output::Agent, output, out)
        }
        [cmd, directory, first, filter, visibility] if ui && cmd == "picker-list" => {
            let first = first
                .to_str()
                .and_then(|value| value.parse().ok())
                .ok_or_else(invalid)?;
            picker::list(Path::new(directory), first, filter, visibility, out)
        }
        [cmd, path, filter] if ui && cmd == "picker-accept" => {
            picker::accept(Path::new(path), filter, out)
        }
        [cmd, directory, filter, names @ ..] if ui && cmd == "picker-accept-many" => {
            picker::accept_many(Path::new(directory), filter, names, out)
        }
        [cmd, path] if cmd == "app-info" => app_package::inspect(Path::new(path), out, ui),
        [cmd, path] if ui && matches!(cmd.to_str(), Some("editor-read" | "editor-read-format")) => {
            text_editor::read(Path::new(path), cmd == "editor-read-format", None, text_editor::LIMIT, out)
        }
        [cmd, path, query, flags @ ..] if ui && cmd == "editor-read-match" => {
            let query = search::TextQuery::compile(query, search::TextMode::from_flags(flags)?)?;
            text_editor::read(Path::new(path), true, Some(&query), text_editor::LIMIT, out)
        }
        [cmd, path] if ui && cmd == "table-read" => text_editor::read_table(Path::new(path), out),
        [cmd, path] if ui && cmd == "document-read" => {
            text_editor::read(Path::new(path), true, None, text_editor::DOCUMENT_LIMIT, out)
        }
        [cmd, length] if ui && cmd == "document-markdown" => {
            let length = length.to_str().and_then(|size| size.parse().ok()).ok_or_else(invalid)?;
            text_editor::markdown(length, out)
        }
        [cmd, dir, name] if ui && cmd == "picker-destination" => {
            picker::destination(Path::new(dir), name, out)
        }
        [cmd, path, parameter, length]
            if ui && matches!(cmd.to_str(), Some("editor-save" | "editor-copy" | "document-save" | "document-copy" | "table-copy")) =>
        {
            let length = length
                .to_str()
                .and_then(|size| size.parse().ok())
                .ok_or_else(invalid)?;
            let parameter = parameter.to_str().ok_or_else(invalid)?;
            let limit = if cmd == "document-save" || cmd == "document-copy" || cmd == "table-copy" {
                text_editor::DOCUMENT_LIMIT
            } else {
                text_editor::LIMIT
            };
            if cmd == "editor-save" || cmd == "document-save" {
                text_editor::save(Path::new(path), parameter, length, limit, out)
            } else {
                let format = if cmd == "table-copy" {
                    text_editor::CopyFormat::Table(parameter)
                } else {
                    text_editor::CopyFormat::Text(parameter.parse().map_err(|_| invalid())?)
                };
                text_editor::save_copy(Path::new(path), format, length, limit, out)
            }
        }
        [cmd, dir, query, change @ ..] if ui && cmd == "select-filter" => {
            search::select(Path::new(dir), query, change, view, out)
        }
        [cmd, dir] if ui && cmd == "select-entries" => {
            select_entries(Path::new(dir), None, out, view)
        }
        [cmd, dir, anchor, target] if ui && cmd == "select-entries" => {
            select_entries(Path::new(dir), Some((anchor, target)), out, view)
        }
        [cmd, dir, anchor] if ui && matches!(cmd.to_str(), Some("select-extension" | "select-category" | "select-size" | "select-larger" | "select-smaller" | "select-newer" | "select-older" | "select-day" | "select-stem")) => {
            select_related_files(cmd, Path::new(dir), anchor, out, view)
        }
        [cmd, dir] if ui && matches!(cmd.to_str(), Some("select-files" | "select-folders" | "select-empty" | "select-today" | "select-yesterday" | "select-thisweek" | "select-lastweek" | "select-thismonth" | "select-lastmonth" | "select-noext" | "select-hidden" | "select-links")) => {
            let wanted = match cmd.to_str() {
                Some("select-folders") => 'd',
                Some("select-links") => 'l',
                _ => 'f',
            };
            let entries = directory_entries_matching(
                Path::new(dir), view, SELECTION_LIMIT + 1,
                |name| match cmd.to_str() {
                    Some("select-hidden") => name.as_bytes().starts_with(b"."),
                    Some("select-noext") => Path::new(name).extension().is_none_or(OsStr::is_empty),
                    _ => true,
                },
                |kind| cmd == "select-hidden" || kind == wanted,
                match cmd.to_str() {
                    Some("select-empty") => Some(FileMatch::Size(0, std::cmp::Ordering::Equal)),
                    // 與搜尋共用當地日曆，整次選取只讀取一次日期。
                    Some(period @ ("select-today" | "select-yesterday" | "select-thisweek"
                        | "select-lastweek" | "select-thismonth" | "select-lastmonth")) => {
                        let today = chrono::Local::now().date_naive();
                        let range = search::calendar_period(&period["select-".len()..], today)?;
                        Some(FileMatch::ModifiedPeriod(range))
                    }
                    _ => None,
                },
            )?;
            write_selection(entries.iter().map(|e| e.name.as_os_str()), None, out)
        }
        [cmd, dir, selected @ ..] if ui && cmd == "select-inverse" => {
            select_inverse(Path::new(dir), selected, out, view)
        }
        [cmd, args @ ..] if ui && (cmd == "trash-inverse" || cmd == "trash-search-inverse") => {
            let (query, selected) = if cmd == "trash-search-inverse" {
                let (query, selected) = args.split_first().ok_or_else(invalid)?;
                (trash_query(query)?, selected)
            } else { ("", args) };
            if !selected.is_empty() { validate_file_names(selected)?; }
            let excluded: HashSet<_> = selected.iter().map(OsString::as_os_str).collect();
            let items = trash::selection(query, &excluded, None)?;
            write_selection(items.iter().map(|item| OsStr::new(&item.key)), None, out)
        }
        [cmd, args @ ..] if ui && (cmd == "trash-select" || cmd == "trash-search-select") => {
            let (query, edges) = if cmd == "trash-search-select" {
                let (query, edges) = args.split_first().ok_or_else(invalid)?;
                (trash_query(query)?, edges)
            } else { ("", args) };
            let range = match edges {
                [] => None,
                [anchor, target] => Some((anchor.as_os_str(), target.as_os_str())),
                _ => return Err(invalid()),
            };
            let items = trash::selection(query, &HashSet::new(), range)?;
            write_selection(items.iter().map(|item| OsStr::new(&item.key)), None, out)
        }
        [cmd, keys @ ..]
            if (ui && cmd == "restore-set") || (!ui && cmd == "restore" && keys.len() > 1) =>
        {
            restore_batch(keys, None, out, ui)
        }
        [cmd, folder, keys @ ..] if cmd == "restore-to" => {
            restore_batch(keys, Some(Path::new(folder)), out, ui)
        }
        [cmd, dir, target, names @ ..]
            if ui && matches!(cmd.to_str(),
                Some("copy-set" | "move-set" | "drop-set" | "copy-keep-both-set" | "move-keep-both-set")) =>
        {
            let target = Path::new(target);
            let op = match cmd.to_str() {
                Some("copy-set" | "copy-keep-both-set") => Batch::Copy(target, cmd == "copy-keep-both-set"),
                Some("move-set" | "move-keep-both-set") => Batch::Move(target, cmd == "move-keep-both-set"),
                _ => Batch::Drop(target),
            };
            batch_files(Path::new(dir), names, op, out)
        }
        [cmd, dir, name, names @ ..] if cmd == "group-selection" => {
            group_selection(Path::new(dir), name, names, ui, out)
        }
        [cmd, dir, target, id, names @ ..]
            if ui && matches!(cmd.to_str(), Some("copy-mounted-set" | "drop-mounted-set")) =>
        {
            let id = id
                .to_str()
                .and_then(|value| value.parse::<u64>().ok())
                .filter(|id| *id > 0)
                .ok_or_else(invalid)?;
            batch_to_mounted_folder(
                Path::new(dir),
                Path::new(target),
                id,
                names,
                cmd == "copy-mounted-set",
                out,
            )
        }
        [cmd, dir, names @ ..] if ui && cmd == "trash-set" => {
            batch_files(Path::new(dir), names, Batch::Trash, out)
        }
        [cmd, dir, folder, names @ ..] if ui && cmd == "symlink-to-set" => {
            batch_files(Path::new(dir), names, Batch::Symlink(Some(Path::new(folder))), out)
        }
        [cmd, dir, names @ ..] if ui && (cmd == "duplicate-set" || cmd == "symlink-set") => {
            let op = if cmd == "symlink-set" {
                Batch::Symlink(None)
            } else {
                Batch::Duplicate
            };
            batch_files(Path::new(dir), names, op, out)
        }
        [cmd, dir, rules @ ..] if cmd == "rename-preview" || cmd == "rename-apply" => {
            let format = if ui { rename_batch::Output::Ui } else { rename_batch::Output::Text };
            rename_batch::run(Path::new(dir), rules, cmd == "rename-apply", out, format)
        }
        [cmd, dir] if !ui && cmd == "rename-preview-json" => {
            rename_batch::run_json(Path::new(dir), None, out)
        }
        [cmd, dir, token] if !ui && cmd == "rename-apply-json" => {
            rename_batch::run_json(Path::new(dir), Some(token), out)
        }
        [cmd, dir, flags @ ..] if cmd == "rename-undo-status" || cmd == "rename-redo-status" => {
            use rename_undo::Direction;
            let direction = if cmd == "rename-redo-status" { Direction::Redo } else { Direction::Undo };
            let json = match flags {
                [] => false,
                [flag] if !ui && flag == "--json" => true,
                _ => return Err(invalid()),
            };
            rename_undo::status(Path::new(dir), direction, ui, json, out)
        }
        [cmd, dir, id] if cmd == "rename-undo" || cmd == "rename-redo" ||
            (!ui && (cmd == "rename-undo-json" || cmd == "rename-redo-json")) => {
            use rename_batch::Output;
            use rename_undo::Direction;
            let direction = if cmd == "rename-redo" || cmd == "rename-redo-json" { Direction::Redo } else { Direction::Undo };
            let format = if ui { Output::Ui } else if cmd == "rename-undo-json" || cmd == "rename-redo-json" { Output::Json } else { Output::Text };
            rename_undo::apply(Path::new(dir), id, direction, format, out)
        }
        [cmd] if cmd == "favorites" => favorites::run(None, out, ui),
        [cmd, path] if cmd == "favorite-add" => {
            favorites::run(Some(favorites::Change::Add(Path::new(path))), out, ui)
        }
        [cmd, path] if cmd == "favorite-remove" => {
            favorites::run(Some(favorites::Change::Remove(Path::new(path))), out, ui)
        }
        [cmd] if cmd == "recent" => recents::list(out, ui, hide_dotfiles),
        [cmd] if !ui && cmd == "recent-json" => recents::find(out, OsStr::new(""), false),
        [cmd, query] if (ui && cmd == "recent-launch") || (!ui && cmd == "recent-json") => {
            recents::find(out, query, ui)
        }
        [cmd, confirm] if cmd == "recent-clear" && confirm == "--yes" => {
            recents::clear()?;
            if ui { writeln!(out, "D")?; }
            Ok(())
        }
        [cmd, path] if ui && cmd == "recent-touch" => {
            let path = fs::canonicalize(path)?;
            recents::remember(&path)?;
            writeln!(out, "D")
        }
        [cmd] if cmd == "saved-search-list" => saved_searches::list(out, ui),
        [cmd, name, mode, root, query, visibility, options @ ..] if cmd == "saved-search-add" => {
            let filter = match options {
                [] => None,
                [option, filter] if option == "--filter" => Some(filter.as_os_str()),
                _ => return Err(invalid()),
            };
            saved_searches::add(name, mode, Path::new(root), query, visibility, filter)?;
            if ui { writeln!(out, "D")?; }
            Ok(())
        }
        [cmd, name] if cmd == "saved-search-remove" => {
            saved_searches::remove(name)?;
            if ui { saved_searches::list(out, true)?; }
            Ok(())
        }
        [cmd, name] if cmd == "saved-search-run" => saved_searches::run(name, out, ui),
        [cmd, path, query, options @ ..] if cmd == "archive-search-json" => {
            let (first, expected) = match options {
                [] => (0, None),
                [first, revision] => (first.to_str().and_then(|v| v.parse().ok()).ok_or_else(invalid)?,
                    Some(revision.to_str().ok_or_else(invalid)?)),
                _ => return Err(invalid()),
            };
            archive::listing(Path::new(path), first, expected,
                archive::Listing::Search(query.to_str().ok_or_else(invalid)?), out)
        }
        [cmd, path, options @ ..] if (ui && (cmd == "archive-list" || cmd == "archive-page")) || cmd == "archive-list-json" => {
            let (first, expected) = match options {
                [] => (0, None),
                [first] => (first.to_str().and_then(|s| s.parse().ok()).ok_or_else(invalid)?, None),
                [first, revision] => (
                    first.to_str().and_then(|s| s.parse().ok()).ok_or_else(invalid)?,
                    Some(revision.to_str().ok_or_else(invalid)?),
                ),
                _ => return Err(invalid()),
            };
            let output = match cmd.to_str() {
                Some("archive-list") => archive::Listing::Legacy,
                Some("archive-page") => archive::Listing::Desktop,
                _ => archive::Listing::Json,
            };
            archive::listing(Path::new(path), first, expected, output, out)
        }
        [cmd, path, expected, args @ ..] if !ui && (cmd == "archive-add" || cmd == "archive-remove") => {
            archive::edit(Path::new(path), expected.to_str().ok_or_else(invalid)?, cmd == "archive-remove", args, out)
        }
        [cmd, path, expected, selection, destination] if !ui && cmd == "archive-extract-to" => {
            archive::extract_to(Path::new(path), expected.to_str().ok_or_else(invalid)?, selection, Path::new(destination), out)
        }
        [cmd, path, index, expected] if cmd == "archive-preview" => {
            let index = index.to_str().and_then(|s| s.parse().ok()).ok_or_else(invalid)?;
            archive::preview(Path::new(path), index, expected.to_str().ok_or_else(invalid)?, out)
        }
        [cmd, path, index, expected] if cmd == "archive-extract" => {
            let index = index.to_str().and_then(|s| s.parse().ok()).ok_or_else(invalid)?;
            archive::unpack_member(Path::new(path), index, expected.to_str().ok_or_else(invalid)?, ui, out)
        }
        [cmd, path] if cmd == "archive-test" => archive::verify(Path::new(path), None, out),
        [cmd, path, expected, count] if ui && cmd == "archive-test" => {
            let expected = expected.to_str().ok_or_else(invalid)?;
            let count = count.to_str().and_then(|value| value.parse().ok()).ok_or_else(invalid)?;
            archive::verify(Path::new(path), Some((expected, count)), out)
        }
        [cmd, path] if ui && cmd == "archive-pack" => archive::pack(Path::new(path), out),
        [cmd, directory, names @ ..] if ui && cmd == "archive-pack-set" => {
            archive::pack_set(Path::new(directory), names, out)
        }
        [cmd, path] if cmd == "archive-unpack" => archive::unpack(Path::new(path), None, ui, out),
        [cmd, path, expected] if cmd == "archive-unpack" => {
            archive::unpack(Path::new(path), Some(expected.to_str().ok_or_else(invalid)?), ui, out)
        }
        [cmd, mib, paths @ ..] if !ui && (cmd == "zip-volumes" || cmd == "zip-volumes-plan") => {
            let mib = mib.to_str().and_then(|s| s.parse::<u32>().ok()).filter(|n| *n > 0).ok_or_else(invalid)?;
            archive::pack_volumes(paths, u64::from(mib) << 20, cmd == "zip-volumes-plan", out)
        }
        [cmd, paths @ ..] if !ui && cmd == "zip" => archive::pack_cli(paths, out),
        [cmd, path] if ui && cmd == "info" => info::path(Path::new(path), out),
        [cmd, directory, names @ ..] if ui && cmd == "selection-info-in" => {
            info::selection_in(Path::new(directory), names, out)
        }
        [cmd, keys @ ..] if ui && cmd == "selection-info-trash" => info::trash_selection(keys, out),
        [cmd, paths @ ..] if !ui && matches!(cmd.to_str(), Some("selection-info" | "selection-info-json")) => {
            info::selection(paths, cmd == "selection-info-json", out)
        }
        [cmd, path, expected] if ui && cmd == "acl" => {
            info::acl(Path::new(path), file_identity(expected)?, out)
        }
        [cmd, path, expected] if ui && cmd == "xattrs" => {
            info::xattrs(Path::new(path), Some(file_identity(expected)?), 0, out)
        }
        [cmd, path, tail @ ..] if !ui && cmd == "xattrs-json" && tail.len() <= 1 => {
            let start = match tail {
                [] => 0,
                [value] => value.to_str().and_then(|value| value.parse().ok()).ok_or_else(invalid)?,
                _ => unreachable!(),
            };
            info::xattrs(Path::new(path), None, start, out)
        }
        [cmd, path, expected] if ui && cmd == "checksum" => {
            checksum(Path::new(path), expected, out)
        }
        [cmd, path, expected] if ui && cmd == "verify-sha256" => {
            checksums::desktop(Path::new(path), file_identity(expected)?, out)
        }
        [cmd, dir, names @ ..] if ui && cmd == "create-sha256" => {
            checksums::create_desktop(Path::new(dir), names, out)
        }
        [cmd, destination, names @ ..] if !ui && cmd == "create-sha256" => {
            checksums::create_cli(Path::new(destination), names, out)
        }
        [cmd, dir, names @ ..] if !ui && (cmd == "sha256-manifest" || cmd == "sha256-manifest-json") => {
            checksums::generated(Path::new(dir), names, cmd == "sha256-manifest-json", out)
        }
        [cmd, path] if !ui && cmd == "verify-sha256" => {
            checksums::report(Path::new(path), 256, false, out)
        }
        [cmd, path, tail @ ..] if cmd == "verify-sha256-json" && tail.len() <= 1 => {
            let limit = match tail {
                [] => 256,
                [value] => value.to_str().and_then(|value| value.parse::<usize>().ok())
                    .filter(|limit| *limit <= agenticos::files::checksum_manifest::MAX_ENTRIES).ok_or_else(invalid)?,
                _ => unreachable!(),
            };
            checksums::report(Path::new(path), limit, true, out)
        }
        [cmd, first, second, expected] if ui && cmd == "compare" => {
            compare_files(Path::new(first), Path::new(second), expected, out)
        }
        [cmd, first, second, expected] if ui && matches!(cmd.to_str(), Some("text-diff" | "text-diff-indexed")) => {
            let result = agenticos::files::file_compare::text::compare(
                Path::new(first), Path::new(second), Some(file_identity(expected)?), true,
            )?;
            if cmd == "text-diff-indexed" {
                let [older, newer] = result.versions.each_ref().map(|(bytes, token)| {
                    if *bytes <= text_editor::LIMIT as u64 { token.as_str() } else { "-" }
                });
                writeln!(out, "D2\t{}\t{older}\t{newer}", u8::from(result.truncated))?;
                for range in result.preview_ranges {
                    writeln!(out, "{}\t{}\t{}", range.offset,
                        range.first_removed.unwrap_or_default(), range.first_added.unwrap_or_default())?;
                }
                writeln!(out)?;
            } else {
                writeln!(out, "D\t{}", u8::from(result.truncated))?;
            }
            out.write_all(result.preview.as_bytes())
        }
        [cmd, first, second] if cmd == "text-diff-summary" => {
            let result = agenticos::files::file_compare::text::compare(
                Path::new(first), Path::new(second), None, false,
            )?;
            serde_json::to_writer(&mut *out, &result.summary).map_err(io::Error::other)?;
            writeln!(out)
        }
        [cmd, first, second] if cmd == "compare-json" => {
            let result = agenticos::files::file_compare::compare(
                Path::new(first), Path::new(second), None, |_, _| Ok(()),
            )?;
            serde_json::to_writer(out, &result).map_err(io::Error::other)
        }
        [cmd, first, second, expected] if ui && cmd == "compare-tree" => {
            compare_directories(Path::new(first), Path::new(second), expected, out)
        }
        [cmd, first, second, kind, start] if ui && cmd == "compare-tree-page" => {
            let filter = kind.to_str().ok_or_else(invalid)?;
            let offset = start.to_str().and_then(|n| n.parse::<usize>().ok()).ok_or_else(invalid)?;
            agenticos::files::directory_compare::page(Path::new(first), Path::new(second), filter, offset, 16, out)
        }
        [cmd, first, second, limit @ ..] if cmd == "compare-tree-json" => {
            let limit = match limit {
                [] => DIRECTORY_RESULTS,
                [limit] => limit.to_str().and_then(|n| n.parse::<usize>().ok())
                    .filter(|n| (1..=DIRECTORY_RESULTS).contains(n))
                    .ok_or_else(invalid)?,
                _ => return Err(invalid()),
            };
            compare_directories_json(Path::new(first), Path::new(second), limit, out)
        }
        [cmd, path, expected, mode] if ui && cmd == "chmod" => {
            info::change_mode(Path::new(path), expected, mode, out)
        }
        [cmd, path, expected] if ui && cmd == "chgrp-candidates" => {
            info::group_choices(Path::new(path), expected, out)
        }
        [cmd, path, expected, group] if ui && cmd == "chgrp" => {
            info::change_group(Path::new(path), expected, group, out)
        }
        [cmd, key] if ui && cmd == "trash-info" => info::trashed(key, out),
        [cmd, directory, edge, names @ ..] if ui && cmd == "thumbnail-strip" => {
            thumbnail_strip(Path::new(directory),thumbnail_edge(edge,image_preview::GRID_THUMB_EDGE)?,names,out)
        }
        [cmd, path] if !ui && cmd == "thumbnail-png" => thumbnail_png(Path::new(path),128,out),
        [cmd, path, edge] if !ui && cmd == "thumbnail-png" => {
            thumbnail_png(Path::new(path),thumbnail_edge(edge,image_preview::CLI_THUMB_EDGE)?,out)
        }
        [cmd, root, query] if cmd == "search" || (!ui && cmd == "search-name-json") => {
            let output = if ui {
                search::Output::Desktop
            } else if cmd == "search-name-json" {
                search::Output::Agent
            } else {
                search::Output::Terminal
            };
            search::name(Path::new(root), query, hide_dotfiles, output, sort, out)
        }
        [cmd, query] if cmd == "search-home" => {
            let output = if ui { search::Output::Desktop } else { search::Output::Terminal };
            search::home(query, output, out)
        }
        [cmd, query] if !ui && cmd == "search-home-json" => {
            search::home(query, search::Output::Agent, out)
        }
        [cmd, root, query] if cmd == "search-filtered" || (!ui && cmd == "search-filtered-json") => {
            let output = if ui {
                search::Output::Desktop
            } else if cmd == "search-filtered-json" {
                search::Output::Agent
            } else {
                search::Output::Terminal
            };
            search::filtered(Path::new(root), query, hide_dotfiles, output, sort, out)
        }
        [cmd, path, query, flags @ ..] if ui && cmd == "preview-match" => {
            let query = search::TextQuery::compile(query, search::TextMode::from_flags(flags)?)?;
            search::preview(Path::new(path), &query, out)
        }
        [cmd, root, query, flags @ ..] if cmd == "search-content" || (!ui && cmd == "search-content-json") => {
            let output = if ui {
                search::Output::Desktop
            } else if cmd == "search-content-json" {
                search::Output::Agent
            } else {
                search::Output::Terminal
            };
            let (mode, criteria) = match search::content_options(flags) {
                Err(_) if ui && flags.iter().any(|flag| flag == "--filter") => {
                    return writeln!(out, "E\tsearch_criteria");
                }
                parsed => parsed?,
            };
            let query = search::TextQuery::compile(query, mode)?;
            search::content(
                Path::new(root),
                &query,
                criteria.as_ref(),
                hide_dotfiles || output == search::Output::Agent,
                output,
                sort,
                out,
            )
        }
        [cmd, flags @ ..] if cmd == "desktop-directory" => desktop_folder::run(flags,out,ui),
        [cmd] if cmd == "list" => listing(Path::new("."), 0, out, ui, view),
        [cmd, path] if cmd == "list" => listing(Path::new(path), 0, out, ui, view),
        [cmd, path] if ui && cmd == "reveal-entry" => reveal_listing(Path::new(path), out, view),
        [cmd, directory, prefix] if ui && cmd == "prefix-entry" => {
            locate_prefix(Path::new(directory), prefix, out, true, view)
        }
        [cmd, directory, prefix, options @ ..] if !ui && cmd == "prefix-json" => {
            if !options.is_empty() && !matches!(options, [flag] if flag == "--show-hidden") {
                return Err(invalid());
            }
            locate_prefix(
                Path::new(directory), prefix, out, false,
                Listing { hide_dotfiles: options.is_empty(), ..view },
            )
        }
        [cmd, path] if ui && cmd == "resolve-link" => {
            let target = resolve_link_target(Path::new(path))?;
            writeln!(out, "L\t{}", hex(target.as_os_str()))
        }
        [cmd, path, start] if cmd == "list" || (ui && cmd == "folders") => {
            let start = start
                .to_str()
                .and_then(|s| s.parse().ok())
                .ok_or_else(invalid)?;
            if cmd == "folders" {
                folders(Path::new(path), start, hide_dotfiles, out)
            } else {
                listing(Path::new(path), start, out, ui, view)
            }
        }
        [cmd, path] if cmd == "open-handlers" => write_open_handlers(Path::new(path), ui, out),
        [cmd, path] if cmd == "table-preview" || (ui && cmd == "table-preview-wire") => {
            table_preview::preview(Path::new(path), out, cmd == "table-preview-wire")
        }
        [cmd, path, offset, revision] if ui && cmd == "hex-page" => {
            let revision = revision.to_str().ok_or_else(invalid)?;
            file_bytes::read(
                Path::new(path),
                byte_offset(offset)?,
                file_bytes::PREVIEW_BYTES,
                (!revision.is_empty()).then_some(revision),
            )?
            .write_preview(out)
        }
        [cmd, path, fields @ ..] if !ui && cmd == "hex" => {
            let (offset, count) = match fields {
                [] => (0, file_bytes::PREVIEW_BYTES),
                [offset] => (byte_offset(offset)?, file_bytes::PREVIEW_BYTES),
                [offset, count] => (
                    byte_offset(offset)?,
                    count.to_str().and_then(|n| n.parse().ok()).ok_or_else(invalid)?,
                ),
                _ => return Err(invalid()),
            };
            file_bytes::read(Path::new(path), offset, count, None)?.write_dump(out)
        }
        [cmd, path, change @ ..] if cmd == "default-app" && change.len() <= 1 => {
            default_app(
                Path::new(path),
                change.first().map(OsString::as_os_str),
                ui,
                out,
            )
        }
        [cmd, extension, option @ ..] if cmd == "default-app-extension" && option.len() <= 1 => {
            default_app_extension(extension, option.first().map(OsString::as_os_str), ui, out)
        }
        [cmd, dir, name, rest @ ..]
            if ui && (cmd == "preview-next" || cmd == "preview-previous") =>
        {
            let fields = match rest {
                [] if sort.is_none() => None,
                [fields] if sort.is_some() => Some(fields.as_os_str()),
                _ => return Err(invalid()),
            };
            let anchor = Entry::preview_anchor(name, fields).ok_or_else(invalid)?;
            preview_page(Path::new(dir), &anchor, cmd == "preview-next", view, out)
        }
        [cmd, path, index, size] if ui && cmd == "font-preview" => {
            let index = index.to_str().and_then(|index| index.parse().ok()).ok_or_else(invalid)?;
            let fit = image_preview::viewport(size)?;
            font_preview::draw(font_preview::open(Path::new(path))?, index, Some(fit), out)
        }
        #[cfg(target_os = "linux")]
        [cmd, path, index, size, revision] if ui && cmd == "pdf-page" => {
            let index = index.to_str().and_then(|index| index.parse().ok()).ok_or_else(invalid)?;
            let fit = image_preview::viewport(size)?;
            pdf_page(Path::new(path), index, Some(fit), Some(revision.to_str().ok_or_else(invalid)?), out)
        }
        [cmd, source, destination, options] if cmd == "image-transform" =>
            image_export::transform(Path::new(source),Path::new(destination),options,out),
        [cmd, path] if cmd == "image-info" => image_export::info(Path::new(path),out),
        [cmd, source, destination, extra @ ..] if cmd == "image-export" && extra.len() <= 1 => {
            image_export::run(Path::new(source),Path::new(destination),extra.first().map(OsString::as_os_str),ui,out)
        }
        [cmd, path, extra @ ..] if cmd == "font-info" => {
            let index = match extra {
                [] => 0,
                [index] => index.to_str().and_then(|index| index.parse().ok()).ok_or_else(invalid)?,
                _ => return Err(invalid()),
            };
            font_preview::info(font_preview::open(Path::new(path))?, index, out)
        }
        [cmd, path, extra @ ..]
            if cmd == "preview" || cmd == "open" || (ui && cmd == "preview-link") =>
        {
            let fit = match extra {
                [] => None,
                [size] if ui => Some(image_preview::viewport(size)?),
                _ => return Err(invalid()),
            };
            if cmd == "open" || cmd == "preview-link" {
                let original = Path::new(path);
                let resolved = fs::canonicalize(original)?;
                let metadata = fs::metadata(&resolved)?;
                if cmd == "open" && metadata.is_dir() {
                    listing(&resolved, 0, out, ui, view)
                } else if cmd == "open" && ui && metadata.is_file() {
                    open_ui_file(original, &resolved, fit, out)?;
                    *opened = Some(resolved);
                    Ok(())
                } else if ui && metadata.is_file() && archive::matches(&resolved) {
                    writeln!(out, "H\tz\t{}", hex(resolved.as_os_str()))
                } else {
                    preview(&resolved, out, ui, fit)
                }
            } else if ui && archive::matches(Path::new(path)) && fs::symlink_metadata(path)?.is_file() {
                let resolved = fs::canonicalize(path)?;
                writeln!(out, "H\tz\t{}", hex(resolved.as_os_str()))
            } else {
                preview(Path::new(path), out, ui, fit)
            }
        }
        [cmd, path] if cmd == "mkdir" || cmd == "create-file" => {
            if cmd == "mkdir" {
                fs::create_dir(path)?;
            } else {
                OpenOptions::new().write(true).create_new(true).open(path)?;
            }
            if ui {
                writeln!(out, "D")?;
            }
            Ok(())
        }
        [cmd, path, name] if cmd == "rename" => {
            if let Some((directory, folder, entry)) = rename(Path::new(path), name)? {
                let _ = rename_undo::remember(&directory, &folder, vec![entry]);
            }
            if ui {
                writeln!(out, "D")?;
            }
            Ok(())
        }
        [cmd, arguments @ ..] if cmd == "copy" || cmd == "move" => {
            let (keep_both, from, to) = match arguments {
                [from, to] => (false, Path::new(from), Path::new(to)),
                [flag, from, to] if flag == "--keep-both" => (true, Path::new(from), Path::new(to)),
                _ => return Err(invalid()),
            };
            if ui {
                let mut progress = transfer_progress::Progress::start(out,true,1)?;
                transfer::transfer_observed(from, to, cmd == "move", keep_both, &mut progress.observer())?;
                writeln!(out, "D")?;
            } else if keep_both {
                transfer::transfer_observed(from, to, cmd == "move", true, &mut None)?;
            } else {
                transfer::transfer(from, to, cmd == "move")?;
            }
            Ok(())
        }
        [cmd, path] if !ui && (cmd == "duplicate" || cmd == "symlink") => {
            let path = Path::new(path);
            let destination = if cmd == "symlink" {
                transfer::make_symlink(path, None)?
            } else {
                transfer::duplicate(path)?
            };
            out.write_all(destination.as_os_str().as_bytes())?;
            writeln!(out)
        }
        [cmd, path] if cmd == "trash" || cmd == "restore" => {
            if cmd == "trash" {
                trash::put(Path::new(path))?;
            } else {
                trash::restore(path)?;
            }
            if ui {
                writeln!(out, "D")?;
            }
            Ok(())
        }
        [cmd] if cmd == "trash-list" => list_trash("", 0, out, ui),
        [cmd] if !ui && cmd == "trash-list-json" => trash_json("", 0, out),
        [cmd, start] if !ui && cmd == "trash-list-json" => {
            trash_json("", start.to_str().and_then(|value| value.parse().ok()).ok_or_else(invalid)?, out)
        }
        [cmd, query, options @ ..] if !ui && cmd == "trash-search" => {
            let (offset, json) = match options {
                [options @ .., last] if last == "--json" => (options, true),
                _ => (options, false),
            };
            let offset = match offset {
                [] => 0,
                [start] => start.to_str().and_then(|value| value.parse().ok()).ok_or_else(invalid)?,
                _ => return Err(invalid()),
            };
            let query = trash_query(query)?;
            if json { trash_json(query, offset, out) }
            else { list_trash(query, offset, out, false) }
        }
        [cmd, start, query] if ui && cmd == "trash-search-v1" => {
            let start = start.to_str().and_then(|value| value.parse().ok()).ok_or_else(invalid)?;
            match list_trash(trash_query(query)?, start, out, true) {
                Err(e) if e.kind() == ErrorKind::InvalidInput => writeln!(out, "E\tsearch_criteria"),
                result => result,
            }
        }
        [cmd, confirm] if cmd == "trash-empty" && confirm == "--yes" => {
            let result = trash::empty()?;
            if ui {
                writeln!(out, "X\t{}\t{}", result.removed, result.errors)?;
            } else {
                writeln!(out, "已移除 {} 項，錯誤 {}。", result.removed, result.errors)?;
                if result.errors > 0 {
                    out.flush()?;
                    return Err(io::Error::other("垃圾桶清空未完成"));
                }
            }
            Ok(())
        }
        [cmd, start] if cmd == "trash-list" || (ui && (cmd == "trash-list-v2" || cmd == "trash-list-v3")) => {
            let start = start
                .to_str()
                .and_then(|s| s.parse().ok())
                .ok_or_else(invalid)?;
            list_trash("", start, out, ui)
        }
        _ => Err(invalid()),
    }
}

fn file_identity(expected: &OsStr) -> io::Result<(u64, u64)> {
    let invalid = || io::Error::new(ErrorKind::InvalidInput, "無效的檔案身分");
    let (device, inode) = expected
        .to_str()
        .and_then(|value| value.split_once(':'))
        .ok_or_else(invalid)?;
    Ok((
        device.parse().map_err(|_| invalid())?,
        inode.parse().map_err(|_| invalid())?,
    ))
}

fn compare_files(
    first: &Path,
    second: &Path,
    expected: &OsStr,
    out: &mut impl Write,
) -> io::Result<()> {
    use agenticos::files::file_compare::{DifferenceKind, compare};
    let expected = file_identity(expected)?;
    writeln!(out, "N\t{}", label(second.as_os_str()))?;
    let mut previous = None;
    let result = compare(first, second, Some(expected), |read, size| {
        let step = if size == 0 {
            read / (1024 * 1024)
        } else {
            (u128::from(read) * 100 / u128::from(size)).min(99) as u64
        };
        if previous != Some((step, size)) {
            previous = Some((step, size));
            writeln!(out, "H\t{read}\t{size}")?;
            out.flush()?;
        }
        Ok(())
    })?;
    let (status, byte, line) = result.first_difference.map_or(('e', 0, 0), |difference| {
        let status = match difference.kind {
            DifferenceKind::Content => 'd',
            DifferenceKind::LeftEof => 'l',
            DifferenceKind::RightEof => 'r',
        };
        (status, difference.byte, difference.line)
    });
    writeln!(
        out, "D\t{status}\t{byte}\t{line}\t{}\t{}", result.left_size, result.right_size,
    )
}

const DIRECTORY_RESULTS: usize = 256;

fn compare_directories(
    first: &Path,
    second: &Path,
    expected: &OsStr,
    out: &mut impl Write,
) -> io::Result<()> {
    use agenticos::files::directory_compare::{Event, compare};
    let identity = file_identity(expected)?;
    writeln!(out, "N\t{}", label(second.as_os_str()))?;
    let mut rows = 0;
    let summary = compare(first, second, Some(identity), |event| {
        match event {
            Event::Progress(n) if n % 32 == 0 => writeln!(out, "H\t{n}\t0")?,
            Event::Difference(path, kind) if rows < DIRECTORY_RESULTS => {
                writeln!(out, "I\t{}\t{}", kind.code(), label(path.as_os_str()))?;
                rows += 1;
            }
            _ => return Ok(()),
        }
        out.flush()
    })?;
    writeln!(
        out, "F\t{}\t{}\t{}\t{}",
        summary.scanned, summary.differences, summary.unchecked, usize::from(summary.limited),
    )
}

fn compare_directories_json(
    first: &Path,
    second: &Path,
    limit: usize,
    out: &mut impl Write,
) -> io::Result<()> {
    use agenticos::files::directory_compare::{Event, Row, Summary, compare};
    #[derive(serde::Serialize)]
    struct Report {
        #[serde(flatten)]
        summary: Summary,
        rows_truncated: bool,
        rows: Vec<Row>,
    }
    let mut rows = Vec::new();
    let summary = compare(first, second, None, |event| {
        if let Event::Difference(path, kind) = event
            && rows.len() < limit
        {
            rows.push(Row::new(path, kind));
        }
        Ok(())
    })?;
    let rows_truncated = summary.differences + summary.unchecked > rows.len();
    let report = Report { summary, rows_truncated, rows };
    serde_json::to_writer(out, &report).map_err(io::Error::other)
}

fn checksum(path: &Path, expected: &OsStr, out: &mut impl Write) -> io::Result<()> {
    let identity = file_identity(expected)?;
    let mut previous = None;
    let hash = agenticos::files::file_checksum::sha256(path, Some(identity), |read, length| {
        let percent = if length == 0 {
            0
        } else {
            (u128::from(read) * 100 / u128::from(length)).min(99)
        };
        if previous != Some(percent) {
            previous = Some(percent);
            writeln!(out, "H\t{percent}")?;
            out.flush()?;
        }
        Ok(())
    })?;
    writeln!(out, "D\t{hash}")
}

fn file_error(kind: ErrorKind) -> &'static str {
    match kind {
        ErrorKind::PermissionDenied => "permission",
        ErrorKind::AlreadyExists => "exists",
        ErrorKind::NotFound => "missing",
        ErrorKind::NotADirectory => "not_directory",
        ErrorKind::CrossesDevices => "cross_device",
        ErrorKind::StorageFull => "storage_full",
        ErrorKind::Interrupted => "cancelled",
        ErrorKind::StaleNetworkFileHandle => "changed",
        ErrorKind::InvalidData | ErrorKind::Unsupported => "unsupported",
        ErrorKind::InvalidInput => "invalid",
        _ => "io",
    }
}

fn operation_error(error: &io::Error) -> &'static str {
    if transfer::source_retained(error) {
        "move_incomplete"
    } else {
        file_error(error.kind())
    }
}

pub fn run(args: Vec<OsString>) -> anyhow::Result<()> {
    let ui = args.first().is_some_and(|arg| arg == "--ui");
    let mut out = io::BufWriter::new(io::stdout().lock());
    if args.is_empty() || (args.len() == 1 && (args[0] == "--help" || args[0] == "-h")) {
        writeln!(out, "{HELP}")?;
        writeln!(out, "agenticos --files image-neighbors 圖片路徑  查詢前後圖片、位置與總張數。")?;
        writeln!(out, "agenticos --files image-next|image-previous 圖片路徑  依自然檔名順序查詢相鄰圖片，邊界輸出 null。")?;
        writeln!(out, "\nAgenticOS 資料夾排序\n  agenticos --files --sort natural:asc list 目錄 [起始索引]\n  可依 name、natural、kind、size、modified 排序，方向為 asc 或 desc。\n  natural 依檔名中的數值排序，例如第2集排在第10集前。")?;
        writeln!(out, "\nAgenticOS 檔名定位\n  agenticos --files prefix-json 目錄 檔名開頭 [--show-hidden]\n  可在命令前加上 --sort。找不到項目時輸出 null。")?;
        writeln!(out, "\nAgenticOS 圖片縮圖\n  agenticos --files thumbnail-png 圖片 [最大邊長] > 縮圖.png\n  預設 128 像素，可指定 1 至 512。")?;
        writeln!(out, "\nAgenticOS 檔案移動與同名項目\n  agenticos --files move 來源 目的目錄\n  agenticos --files move --keep-both 來源 目的目錄\n  agenticos --files copy --keep-both 來源 目的目錄")?;
        writeln!(out, "\nAgenticOS 將選取項目移入新資料夾\n  agenticos --files group-selection 目錄 新資料夾 檔名…")?;
        writeln!(out, "\nAgenticOS 選取摘要\n  agenticos --files selection-info [--] 路徑…\n  agenticos --files selection-info-json [--] 路徑…\n  列出項目類型，以及所選檔案的大小與配置空間。")?;
        writeln!(out, "\nAgenticOS 批次更名預覽\n  agenticos --files rename-preview-json 目錄\n  agenticos --files rename-apply-json 目錄 預覽代碼\n  agenticos --files rename-undo-json 目錄 復原識別碼\n  預覽和套用從標準輸入讀取 JSON，指定 mode、names 與對應的規則，最多 64 項。\n  extension 模式的 text 填 txt 或 .txt，留空移除最後一段副檔名。只變更一般檔案的名稱，不轉換格式。")?;
        writeln!(out, "\nAgenticOS 日期更名\n  agenticos --files rename-preview 目錄 date modified|created iso|compact|datetime before|after 分隔符號 檔名…\n  JSON 的 mode 填 date，指定 source、format、position，separator 預設為 -。依一般檔案的本機修改或建立時間加上日期，建立時間不明時不會套用。")?;
        writeln!(out, "\nAgenticOS 連續編號\n  agenticos --files rename-preview 目錄 number 共同名稱 起始編號 before|after 檔名…\n  agenticos --files rename-preview 目錄 number-with 共同名稱 起始編號 before|after 分隔符號 檔名…\n  依參數順序編號。共同名稱填 '' 保留各自原名，number 預設以 - 分隔，number-with 可指定分隔符號或填 '' 直接相連。起始編號可加前導零。套用時沿用相同參數及預覽識別碼。")?;
        writeln!(out, "  套用時會先移開同批會讓出名稱的項目。外部占用、重複目標及循環換名會在預覽中顯示衝突。")?;
        writeln!(out, "\nAgenticOS 復原更名\n  agenticos --files rename-undo-status 目錄 [--json]\n  agenticos --files rename-undo 目錄 紀錄識別碼")?;
        writeln!(out, "\nAgenticOS 重做更名\n  agenticos --files rename-redo-status 目錄 [--json]\n  agenticos --files rename-redo 目錄 紀錄識別碼\n  agenticos --files rename-redo-json 目錄 紀錄識別碼\n  每個資料夾保留最近一批更名。復原或重做後請重新查詢相反方向的識別碼。")?;
        writeln!(out, "\nAgenticOS 十六進位檢視\n  agenticos --files hex 檔案 [偏移量 [位元組數]]\n  偏移量可用十進位或 0x 開頭的十六進位。預設讀取 256 位元組，上限 4096。")?;
        writeln!(out, "\nAgenticOS 表格預覽\n  agenticos --files table-preview 檔案.csv\n  支援 UTF-8 CSV、TSV，輸出 JSON 與截斷狀態。")?;
        writeln!(out, "\nAgenticOS 字型資訊\n  agenticos --files font-info 字型檔 [字型索引]\n  支援 TTF、OTF 與 OpenType 字型集合。字型索引從 0 開始，輸出 JSON。")?;
        writeln!(out, "\nAgenticOS 延伸屬性\n  agenticos --files xattrs-json 路徑 [起始索引]\n  顯示屬性名稱與大小。下一頁使用 next_start。")?;
        writeln!(out, "\nPDF 工具\n  pdfinfo ./文件.pdf                       顯示頁數與文件資訊\n  pdftotext ./文件.pdf -                   將文字輸出至標準輸出\n  pdftoppm -f 1 -l 1 -singlefile -png ./文件.pdf 預覽   將第一頁匯出為 PNG")?;
        writeln!(out, "\nAgenticOS 圖片資訊與匯出\n  agenticos --files image-info 圖片\n  agenticos --files image-transform 來源 新檔案 JSON（crop 或 aspect [寬,高] 搭配可選 anchor [水平%,垂直%]、rotate、flip、fit、contrast 對比、brightness 亮度、saturation 飽和度（各為 -100 至 100 整數）、filter 可用 grayscale、sepia、invert，strength 為 0 至 100）\n  agenticos --files image-export 來源 新檔案 [最大寬x最大高]\n  以目的檔副檔名選擇 PNG、JPEG 或 WebP。省略尺寸沿用原尺寸，輸出 JSON。")?;
        writeln!(out, "\nAgenticOS ZIP 壓縮\n  agenticos --files zip 路徑 [路徑…]\n  將同一資料夾中的項目打包，輸出新 ZIP 的路徑。")?;
        writeln!(out, "\nAgenticOS 封存檔（ZIP、TAR、TAR.GZ、TGZ、TAR.ZST、TZST、7Z、TAR.XZ、TXZ、TAR.BZ2、TBZ、TBZ2）\n  agenticos --files zip-volumes-plan 每卷上限MiB 同目錄一般檔案…（唯讀預檢）\n  agenticos --files zip-volumes 每卷上限MiB 同目錄一般檔案…（獨立 ZIP 與 SHA256SUMS）\n  agenticos --files archive-add 封存檔 版本識別碼 檔案...\n  agenticos --files archive-remove 封存檔 版本識別碼 逗號分隔的項目索引\n  agenticos --files archive-extract-to 封存檔 版本識別碼 all或逗號分隔的項目索引（最多64筆） 目的資料夾\n  agenticos --files archive-search-json 封存檔 關鍵字 [起始位置 版本識別碼]\n  agenticos --files archive-list-json 封存檔 [起始索引 [版本識別碼]]\n  agenticos --files archive-preview 封存檔 項目索引 版本識別碼\n  agenticos --files archive-extract 封存檔 項目索引 版本識別碼\n  agenticos --files archive-unpack 封存檔 [版本識別碼]\n  agenticos --files archive-test 封存檔\n  項目索引從 0 起算。版本識別碼由清單的 revision 欄位取得。驗證以 JSON 輸出已檢查的項目數與位元組。")?;
        writeln!(out, "\nAgenticOS 資料夾比較\n  diff -qr -- 目錄一 目錄二\n  agenticos --files compare-tree-json 目錄一 目錄二 [結果筆數]")?;
        writeln!(out, "\nAgenticOS SHA-256 校驗清單\n  agenticos --files create-sha256 清單 相對路徑…\n  agenticos --files sha256-manifest 目錄 相對路徑…\n  agenticos --files sha256-manifest-json 目錄 相對路徑…\n  agenticos --files verify-sha256 SHA256SUMS\n  agenticos --files verify-sha256-json SHA256SUMS [明細筆數]\n  建立和驗證以清單所在目錄為基準。指定相對資料夾可包含其中的檔案。")?;
        writeln!(out, "\nAgenticOS 文字差異\n  diff -u -- 檔案一 檔案二\n  agenticos --files text-diff-summary 檔案一 檔案二")?;
        writeln!(out, "\nAgenticOS 快速搜尋\n  agenticos --files search-home 關鍵字\n  agenticos --files search-home-json 關鍵字")?;
        writeln!(out, "\nAgenticOS 桌面資料夾\n  agenticos --files desktop-directory [--create]\n  顯示桌面資料夾的路徑。加入 --create 時才會建立缺少的資料夾。")?;
        writeln!(out, "\nAgenticOS 預設開啟程式\n  agenticos --files open-handlers 檔案（JSON）\n  agenticos --files default-app 檔案 [程式|system]\n  agenticos --files default-app-extension 副檔名 [--json|--choices|程式|system]\n  程式可選 preview、text-editor、document-editor、media-player、paint、spreadsheet、office、table。")?;
        writeln!(out, "\nAgenticOS 最近開啟\n  agenticos --files recent\n  agenticos --files recent-json [關鍵字]\n  agenticos --files recent-clear --yes")?;
        writeln!(out, "\nAgenticOS 彩色標籤\n  agenticos --files tags 檔案\n  agenticos --files tag-add 檔案 顏色\n  agenticos --files tag-remove 檔案 顏色\n  agenticos --files tags-batch 目錄 檔名…\n  agenticos --files tag-batch 目錄 add|remove 顏色 檔名…\n  agenticos --files search-tag 目錄 顏色\n  顏色為 red、orange、yellow、green、blue、purple、gray。批次命令、tags-json 和 search-tag-json 輸出 JSON。")?;
        writeln!(out, "\nAgenticOS 條件搜尋\n  agenticos --files search-filtered 目錄 'kind:file ext:pdf ext:docx 季報'\n  glob:季報-????.pdf 比對完整檔名，* 代表零或多個字元，? 代表一個字元。可重複 glob:，-glob:\"舊 *\" 排除符合項目。\n  type:images 依副檔名分類，可重複指定任一類別。支援 images、documents、audio、video、archives、packages、disk-images、models、code、other。\n  tag:red tag:blue 任一色符合，-tag:gray 排除灰色。tag:none 未標記，-tag:none 已標記。支援 red、orange、yellow、green、blue、purple、gray，略過符號連結。\n  owner:me、owner:other 或 owner:1000 依擁有者比對，group:primary、group:other 或 group:100 依主要群組或指定 GID 比對。兩欄可合用，符號連結比對連結本身。\n  suffix:none 找沒有副檔名的一般檔案，suffix:present 找有副檔名的一般檔案。單一開頭點或結尾點不算副檔名。\n  重複 ext: 可符合任一副檔名，-ext:bak 排除備份檔。\n  dir:src dir:\"舊 資料\" 只列出任一同名子資料夾內的項目，包含下層。\n  -dir:build -dir:\"舊 資料\" 略過同名子資料夾及其內容（不分大小寫）。\n  size:0B 找空檔案。可用 >、>=、<、<=、= 比較大小，例如 'size:>100MB'。MB 為十進位，MiB 為二進位。\n  perm:readonly 找沒有寫入位元的一般檔案，perm:executable 找有執行位元的一般檔案。並列時須同時符合。\n  allocated:100MiB.. 依一般檔案的已配置空間篩選，單位及範圍語法與 size: 相同，可同時使用。\n  storage:linked 找有多個硬連結的一般檔案，storage:compact 找配置空間小於檔案長度的一般檔案。兩者可搭配 size: 和 perm: 使用。\n  created: 依建立日期篩選，如 created:last7d。檔案系統未提供時略過並計入 skipped，不以修改時間替代。\n  accessed: 依存取日期篩選，與 modified: 共用日期語法。存取紀錄受磁碟掛載設定影響。\n  日期可用 =、<、<=、>、>=，例如 'kind:file size:>100MB accessed:<last30d' 找最近 30 個日曆日之前存取的大檔案。\n  modified:thisweek 本週、modified:lastweek 上週、modified:thismonth 本月、modified:lastmonth 上月。每週從週一開始。\n  modified:thisquarter 本季、modified:lastquarter 上季、modified:thisyear 今年、modified:lastyear 去年。日曆季從 1、4、7、10 月開始，當期只到今天。\n  modified:today 今天、modified:yesterday 昨天、modified:last7d 近 7 個本地日曆日（含今天，1 至 36500 天）。\n  agenticos --files search-filtered-json 目錄 'size:1MiB..10MiB sort:modified:desc'")?;
        writeln!(out, "  agenticos --files --sort size:desc search 目錄 檔名\n  搜尋可依 name、natural、size、allocated（已配置空間）、modified 排序，方向為 asc 或 desc。")?;
        writeln!(out, "\nAgenticOS 內容搜尋選項\n  agenticos --files search-content 目錄 查詢 [--case-sensitive] [--regex|--whole-word] [--filter 'ext:log depth:2']\n  agenticos --files search-content-json 目錄 查詢 [--case-sensitive] [--regex|--whole-word] [--filter 條件]")?;
        writeln!(out, "\nAgenticOS 儲存的搜尋\n  agenticos --files saved-search-add 名稱 模式 目錄 查詢 visible|all\n  模式為 name、criteria、content、content-case、content-regex、content-regex-case、content-word 或 content-word-case。\n  內容搜尋可加上 --filter 條件。\n  agenticos --files saved-search-list\n  agenticos --files saved-search-run 名稱\n  agenticos --files saved-search-remove 名稱")?;
        out.flush()?;
        return Ok(());
    }
    let commands = &args[usize::from(ui)..];
    let archive = commands.first().is_some_and(|cmd| {
        matches!(
            (ui, cmd.to_str()),
            (true, Some("archive-list" | "archive-page" | "archive-search-json" | "archive-list-json" | "archive-pack" | "archive-pack-set" | "archive-unpack" | "archive-extract" | "archive-preview" | "archive-test"))
                | (false, Some("zip" | "zip-volumes" | "zip-volumes-plan" | "archive-add" | "archive-remove" | "archive-extract-to" | "archive-search-json" | "archive-list-json" | "archive-unpack" | "archive-extract" | "archive-preview" | "archive-test"))
        )
    });
    let favorite = ui && commands.first().is_some_and(|cmd| {
        matches!(cmd.to_str(), Some("favorites" | "favorite-add" | "favorite-remove"))
    });
    let saved_search = ui && commands.first().is_some_and(|cmd| {
        matches!(cmd.to_str(), Some("saved-search-list" | "saved-search-add" | "saved-search-remove"))
    });
    let text_diff = commands.first().is_some_and(|cmd| {
        matches!(cmd.to_str(), Some("text-diff" | "text-diff-indexed" | "text-diff-summary"))
    });
    let table = commands.first().is_some_and(|cmd| matches!(cmd.to_str(), Some("table-preview" | "table-preview-wire")));
    let manifest_creation = ui && commands.first().is_some_and(|cmd| cmd == "create-sha256");
    let mut opened = None;
    let result = if archive {
        archive::bound_worker_memory().and_then(|()| execute(commands, &mut out, ui, &mut opened))
    } else {
        execute(commands, &mut out, ui, &mut opened)
    };
    match result {
        Err(err) if ui => {
            if err.kind() == ErrorKind::InvalidData && commands.first().is_some_and(|command| {
                command == "verify-sha256" || command == "verify-sha256-json"
            }) {
                writeln!(out, "E\tmanifest_invalid")?;
                out.flush()?;
                return Ok(());
            }
            if commands.first().is_some_and(|command| command == "resolve-link")
                && err.raw_os_error() == Some(libc::ELOOP)
            {
                writeln!(out, "E\tlink_loop")?;
                out.flush()?;
                return Ok(());
            }
            #[cfg(target_os = "linux")]
            if let Some(error) = err.get_ref().and_then(|value| value.downcast_ref::<pdf_preview::Failure>()) {
                let status = match error {
                    pdf_preview::Failure::Engine => "pdf_engine",
                    pdf_preview::Failure::Password => "pdf_password",
                    pdf_preview::Failure::Invalid => "pdf_invalid",
                    pdf_preview::Failure::Timeout => "pdf_timeout",
                };
                writeln!(out, "E\t{status}")?;
                out.flush()?;
                return Ok(());
            }
            let password = archive && matches!(
                err.get_ref().and_then(|cause| cause.downcast_ref::<zip::result::ZipError>()),
                Some(zip::result::ZipError::UnsupportedArchive(zip::result::ZipError::PASSWORD_REQUIRED))
            );
            let status = match err.kind() {
                ErrorKind::InvalidInput if err.get_ref().is_some_and(|cause| cause.is::<regex::Error>()) => "search_pattern",
                ErrorKind::InvalidData if text_diff => "diff_binary",
                ErrorKind::InvalidData if table => "table_invalid",
                ErrorKind::FileTooLarge if text_diff => "diff_limit",
                ErrorKind::Unsupported if text_diff => "diff_tool",
                ErrorKind::TimedOut if text_diff => "diff_timeout",
                ErrorKind::StorageFull if archive => "archive_full",
                ErrorKind::FileTooLarge if archive => "archive_limit",
                ErrorKind::InvalidData if archive => "archive_invalid",
                ErrorKind::Unsupported if password => "archive_password",
                ErrorKind::Unsupported if archive => "archive_unsupported",
                ErrorKind::InvalidData if manifest_creation => "manifest_empty",
                ErrorKind::FileTooLarge if manifest_creation => "manifest_limit",
                ErrorKind::Unsupported | ErrorKind::CrossesDevices if manifest_creation => "manifest_kind",
                ErrorKind::FileTooLarge if favorite => "favorites_full",
                ErrorKind::FileTooLarge if saved_search => "saved_search_full",
                ErrorKind::FileTooLarge => "preview_limits",
                _ => operation_error(&err),
            };
            writeln!(out, "E\t{status}")?;
        }
        result => result?,
    }
    if let Some(path) = opened {
        let _ = recents::remember(&path);
    }
    out.flush()?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn execute(args: &[OsString], out: &mut impl Write, ui: bool) -> io::Result<()> {
        super::execute(args, out, ui, &mut None)
    }

    #[test]
    fn thumbnails_keep_order_and_fit_png() -> io::Result<()> {
        let directory = tempfile::tempdir()?;
        let image = directory.path().join("照片\u{3000}01.png");
        image::RgbImage::from_pixel(80,40,image::Rgb([31,72,194]))
            .save(&image).map_err(image_preview::decode_error)?;
        std::os::unix::fs::symlink(&image,directory.path().join("link.png"))?;
        fs::write(directory.path().join("broken.png"),b"invalid png")?;
        // 拒絕重複的名稱，單筆檔案失敗後繼續依序回覆。
        let mut strip = Vec::new();
        execute(&["thumbnail-strip".into(),directory.path().as_os_str().into(),"48".into(),
                  "link.png".into(),image.file_name().unwrap().into(),"broken.png".into(),
                  image.file_name().unwrap().into()],&mut strip,true).unwrap_err();
        assert!(strip.is_empty());
        execute(&["thumbnail-strip".into(),directory.path().as_os_str().into(),"48".into(),
                  "link.png".into(),image.file_name().unwrap().into(),"broken.png".into()],&mut strip,true)?;
        assert_eq!(&strip[..8], &[0,0,48,24,194,72,31,0]);
        assert_eq!(strip.len(),6+48*24*4);
        assert_eq!(&strip[strip.len()-2..], &[0,0]);
        let mut png = Vec::new();
        execute(&["thumbnail-png".into(),image.as_os_str().into(),"24".into()],&mut png,false)?;
        let actual = image::load_from_memory(&png).map_err(image_preview::decode_error)?.into_rgb8();
        assert_eq!(actual.dimensions(),(24,12));
        assert_eq!(actual.get_pixel(0,0).0,[31,72,194]);
        Ok(())
    }

    #[test]
    fn create_file_preserves_existing_entries() -> io::Result<()> {
        let directory = tempfile::tempdir()?;
        let path = directory.path().join("空白 檔案.txt");
        let mut args = ["create-file".into(), path.clone().into_os_string()];
        let mut reply = Vec::new();
        execute(&args, &mut reply, true)?;
        assert_eq!(reply, b"D\n");
        assert!(fs::read(&path)?.is_empty());

        fs::write(&path, "原有內容")?;
        assert_eq!(
            execute(&args, &mut Vec::new(), false).unwrap_err().kind(),
            ErrorKind::AlreadyExists
        );
        assert_eq!(fs::read_to_string(path)?, "原有內容");

        let link = directory.path().join("連結");
        let missing = directory.path().join("不存在");
        std::os::unix::fs::symlink(&missing, &link)?;
        args[1] = link.clone().into_os_string();
        assert_eq!(
            execute(&args, &mut Vec::new(), true).unwrap_err().kind(),
            ErrorKind::AlreadyExists
        );
        assert_eq!(fs::read_link(link)?, missing);
        assert!(!missing.exists());
        Ok(())
    }
    use std::os::unix::ffi::OsStringExt;

    #[test]
    fn resolve_link_target_preserves_raw_path_and_handles_broken_links() -> io::Result<()> {
        use std::os::unix::fs::symlink;
        let root = tempfile::tempdir()?;
        let directory = root.path().join("捷徑");
        fs::create_dir(&directory)?;
        let name = OsString::from_vec(b".target-\xff".to_vec());
        let target = root.path().join(&name);
        fs::write(&target, "原始內容")?;
        let relative = directory.join("相對");
        symlink(Path::new("..").join(name), &relative)?;
        let chain = root.path().join("絕對");
        symlink(&relative, &chain)?;
        let mut reply = Vec::new();
        execute(&["resolve-link".into(), chain.clone().into_os_string()], &mut reply, true)?;
        assert_eq!(reply, format!("L\t{}\n", hex(fs::canonicalize(&target)?.as_os_str())).as_bytes());
        assert_eq!(resolve_link_target(&target).unwrap_err().raw_os_error(), Some(libc::EINVAL));
        fs::remove_file(&target)?;
        assert_eq!(resolve_link_target(&chain).unwrap_err().kind(), ErrorKind::NotFound);
        fs::remove_file(&relative)?;
        symlink(&chain, &relative)?;
        assert_eq!(resolve_link_target(&chain).unwrap_err().raw_os_error(), Some(libc::ELOOP));
        Ok(())
    }

    #[test]
    fn desktop_open_resolves_associations_after_following_links() -> io::Result<()> {
        let directory = tempfile::tempdir()?;
        let note = directory.path().join("報告.MD");
        let media = directory.path().join("demo.MP4");
        let link = directory.path().join("播放");
        let folder = directory.path().join("notes.md");
        fs::write(&note, "# 範例")?;
        fs::write(&media, [])?;
        fs::create_dir(&folder)?;
        std::os::unix::fs::symlink(&media, &link)?;

        let request = |command, path: &Path, ui| {
            let mut out = Vec::new();
            execute(&[OsString::from(command), path.as_os_str().to_owned()], &mut out, ui)?;
            Ok::<_, io::Error>(String::from_utf8(out).unwrap())
        };
        assert_eq!(
            request("open", &note, true)?,
            format!("H\td\t{}\n", hex(fs::canonicalize(&note)?.as_os_str()))
        );
        assert_eq!(
            request("open", &link, true)?,
            format!("H\tm\t{}\n", hex(fs::canonicalize(media)?.as_os_str()))
        );
        assert!(request("open", &folder, true)?.starts_with("L"));
        assert!(request("preview", &note, true)?.contains("# 範例"));
        assert_eq!(request("open", &note, false)?, "# 範例");
        Ok(())
    }

    #[test]
    fn reveal_entry_queries_the_page_of_the_original_directory_item() -> io::Result<()> {
        let root = tempfile::tempdir()?;
        let directory = root.path().join("資料夾");
        fs::create_dir(&directory)?;
        for i in 0..PAGE * 2 {
            fs::write(directory.join(format!("{i:03}.txt")), "文件")?;
        }
        let alias = root.path().join("捷徑");
        std::os::unix::fs::symlink(&directory, &alias)?;
        let name = OsString::from_vec(b"z-link-\xff".to_vec());
        let link = alias.join(&name);
        std::os::unix::fs::symlink("不存在", &link)?;
        assert_eq!(
            reveal_path(&link)?,
            fs::canonicalize(&directory)?.join(&name)
        );
        let mut out = Vec::new();
        let mut args = [
            "--tag-badges",
            "--hide-dotfiles",
            "--sort",
            "size:desc",
            "reveal-entry",
        ]
        .map(OsString::from)
        .to_vec();
        args.push(link.as_os_str().to_owned());
        execute(&args, &mut out, true)?;
        let result = String::from_utf8(out).unwrap();
        let mut rows = result.lines();
        let header = rows.next().unwrap();
        assert!(header.starts_with(&format!(
            "L3\t{}\t{}\t{}\t",
            hex(fs::canonicalize(&directory)?.as_os_str()),
            PAGE * 2,
            PAGE * 2 + 1
        )));
        assert!(
            rows.next()
                .unwrap()
                .starts_with(&format!("l\t0\t{}\t", hex(&name)))
        );
        assert!(rows.next().is_none());
        fs::remove_file(link)?;
        assert_eq!(
            execute(&args, &mut Vec::new(), true).unwrap_err().kind(),
            ErrorKind::NotFound
        );
        Ok(())
    }

    #[test]
    fn next_preview_page_can_follow_a_name_removed_from_the_directory() -> io::Result<()> {
        let home = tempfile::tempdir()?;
        for i in 0..PAGE + 2 {
            fs::write(home.path().join(format!("{i:03}")), "")?;
        }
        let removed = format!("{PAGE:03}");
        fs::remove_file(home.path().join(&removed))?;
        let mut page = Vec::new();
        let anchor = Entry::preview_anchor(OsStr::new(&removed), None).unwrap();
        preview_page(home.path(), &anchor, true, Listing::default(), &mut page)?;
        let page = String::from_utf8(page).unwrap();
        assert!(page.starts_with("P\t0\nL\t"));
        assert!(page.contains(&format!("\t{PAGE}\t{}\t", PAGE + 1)));
        assert!(page.ends_with(&format!("\t{:03}\n", PAGE + 1)));
        Ok(())
    }

    #[test]
    fn natural_file_names_handle_long_runs_and_keep_raw_names() {
        let lesser = format!("item-{}", "9".repeat(40));
        let greater = format!("item-1{}", "0".repeat(40));
        for (left, right) in [
            (lesser.as_str(), greater.as_str()),
            ("第2集", "第10集"),
            ("1-2", "1-10"),
            ("1-2", "01-3"),
            ("item-02", "item-2"),
            ("item-000", "item-0-a"),
            ("item-2", "item-20"),
        ] {
            assert_eq!(natural_name_order(OsStr::new(left), OsStr::new(right)), Ordering::Less);
            assert_eq!(natural_name_order(OsStr::new(right), OsStr::new(left)), Ordering::Greater);
        }
        let raw = OsString::from_vec(b"item-2-\xff".to_vec());
        let other = OsString::from_vec(b"item-10-\xff".to_vec());
        assert_eq!(natural_name_order(&raw, &other), Ordering::Less);
        assert_eq!(natural_name_order(&raw, &raw), Ordering::Equal);
    }

    #[test]
    fn natural_file_names_are_shared_across_desktop_and_cli() -> io::Result<()> {
        let directory = tempfile::Builder::new().prefix("aos-filenames-").tempdir()?;
        let root = directory.path().to_str().unwrap();
        fs::create_dir(directory.path().join("folder-10"))?;
        fs::create_dir(directory.path().join("folder-2"))?;
        for number in (1..=28).rev() {
            fs::write(directory.path().join(format!("第{number}集.txt")), "sample")?;
        }

        let command = |ui, args: &[&str]| -> io::Result<String> {
            let args = args.iter().map(OsString::from).collect::<Vec<_>>();
            let mut out = Vec::new();
            execute(&args, &mut out, ui)
                .map_err(|err| io::Error::new(err.kind(), format!("{args:?} 執行失敗：{err}")))?;
            Ok(String::from_utf8(out).unwrap())
        };
        let first_rows = |text: &str, count| -> Vec<String> {
            text.lines()
                .skip(1)
                .take(count)
                .map(|row| row.rsplit_once('\t').unwrap().1.to_owned())
                .collect()
        };
        let expected = ["folder-2", "folder-10", "第1集.txt", "第2集.txt"];
        let list = command(true, &["--sort", "name:asc", "list", root])?;
        assert_eq!(first_rows(&list, 4), expected);
        let cli = command(false, &["--sort", "natural:asc", "list", root])?;
        assert_eq!(first_rows(&cli, 4), expected);
        let descent = command(true, &["--sort", "name:desc", "list", root])?;
        assert_eq!(
            first_rows(&descent, 4),
            ["folder-10", "folder-2", "第28集.txt", "第27集.txt"]
        );
        let lexical = command(false, &["list", root])?;
        assert_eq!(first_rows(&lexical, 3), ["folder-10", "folder-2", "第10集.txt"]);
        let tree = command(true, &["folders", root, "0"])?;
        assert_eq!(first_rows(&tree, 2), expected[..2]);
        let picker = command(true, &["picker-list", root, "0", "txt", "hide"])?;
        assert_eq!(first_rows(&picker, 4), expected);

        let anchor = directory.path().join("第23集.txt");
        let args = ["--sort", "name:asc", "reveal-entry", anchor.to_str().unwrap()];
        let reveal = command(true, &args)?;
        assert_eq!(first_rows(&reveal, 1), ["第23集.txt"]);
        let args = ["--sort", "name:asc", "preview-next", root, "第22集.txt", "f\t6\t"];
        let preview = command(true, &args)?;
        assert!(preview.starts_with("P\t0\n"), "{preview}");
        assert!(preview.lines().nth(2).unwrap().ends_with("\t第23集.txt"));
        fs::remove_file(directory.path().join("第22集.txt"))?;
        let preview = command(true, &args)?;
        assert!(preview.starts_with("P\t23\n"), "{preview}");
        assert!(preview.lines().nth(25).unwrap().ends_with("\t第23集.txt"));

        for (ui, args) in [
            (false, &["search-filtered-json", root, "ext:txt sort:natural:asc"][..]),
            (true, &["--sort", "name:asc", "search", root, ".txt"][..]),
        ] {
            let search = command(ui, args)?;
            let first = search.find("第1集.txt").unwrap();
            let second = search.find("第2集.txt").unwrap();
            assert!(first < second && second < search.find("第10集.txt").unwrap(), "{search}");
        }
        Ok(())
    }

    #[test]
    fn sorted_directory_pages_and_preview_share_the_same_order() -> io::Result<()> {
        use std::time::{Duration, UNIX_EPOCH};

        let home = tempfile::tempdir()?;
        let directory = home.path().join("檔案");
        fs::create_dir(&directory)?;
        fs::create_dir(directory.join("資料夾"))?;
        std::os::unix::fs::symlink("檔案", home.path().join("link"))?;
        for index in 0..PAGE + 2 {
            let path = directory.join(format!("{index:03}"));
            fs::write(&path, vec![b'a'; index + 1])?;
            fs::File::open(&path)?.set_modified(UNIX_EPOCH + Duration::new(100, index as u32))?;
        }
        let sort = Sort::parse(OsStr::new("size:desc")).unwrap();
        let mut page = Vec::new();
        let view = Listing {
            sort: Some(sort),
            ..Listing::default()
        };
        listing(&directory, PAGE, &mut page, true, view)?;
        let page = String::from_utf8(page).unwrap();
        assert!(page.starts_with("L2\t") && page.contains("\t24\t27\t"));
        assert_eq!(
            page.lines()
                .skip(1)
                .map(|row| row.rsplit_once('\t').unwrap().1)
                .collect::<Vec<_>>(),
            ["002", "001", "000"]
        );

        let open = [
            "--sort".into(),
            "size:desc".into(),
            "open".into(),
            home.path().join("link").into_os_string(),
        ];
        let mut via_link = Vec::new();
        execute(&open, &mut via_link, true)?;
        let via_link = String::from_utf8(via_link).unwrap();
        assert!(via_link.lines().nth(1).unwrap().ends_with("\t資料夾"));
        assert!(via_link.lines().nth(2).unwrap().ends_with("\t025"));
        let unrelated = ["--sort", "size:desc", "archive-pack", "."].map(OsString::from);
        assert_eq!(
            execute(&unrelated, &mut Vec::new(), true).unwrap_err().kind(),
            ErrorKind::InvalidInput
        );

        let time_order = Sort::parse(OsStr::new("modified:desc")).unwrap();
        let saved =
            Entry::preview_anchor(OsStr::new("003"), Some(OsStr::new("f\t4\t100:3"))).unwrap();
        fs::remove_file(directory.join(&saved.name))?;
        for (forward, index, name) in [(true, 23, "002"), (false, 22, "004")] {
            let mut next = Vec::new();
            let view = Listing {
                sort: Some(time_order),
                ..Listing::default()
            };
            preview_page(&directory, &saved, forward, view, &mut next)?;
            let next = String::from_utf8(next).unwrap();
            assert!(next.starts_with(&format!("P\t{index}\nL2\t")), "{next}");
            assert!(
                next.lines()
                    .nth(index + 2)
                    .unwrap()
                    .ends_with(&format!("\t{name}"))
            );
        }
        Ok(())
    }

    #[test]
    fn hidden_items_are_filtered_before_paging_and_searching() -> io::Result<()> {
        let home = tempfile::tempdir()?;
        let root = home.path().as_os_str().to_owned();
        let view = Listing {
            sort: Some(Sort::default()),
            hide_dotfiles: true,
            ..Listing::default()
        };
        fs::create_dir(home.path().join(".cache"))?;
        fs::write(home.path().join(".cache/report.txt"), "")?;
        fs::write(
            home.path()
                .join(OsString::from_vec(b".report-\xff".to_vec())),
            "",
        )?;
        for i in 0..PAGE + 2 {
            fs::write(home.path().join(format!("report-{i:02}")), "")?;
        }
        let mut out = Vec::new();
        listing(home.path(), PAGE, &mut out, true, view)?;
        let page = String::from_utf8(out).unwrap();
        assert!(page.contains("\t24\t26\t") && page.ends_with("\treport-25\n"));
        let anchor = Entry::preview_anchor(OsStr::new("report-23"), None).unwrap();
        let mut out = Vec::new();
        preview_page(home.path(), &anchor, true, view, &mut out)?;
        let preview = String::from_utf8(out).unwrap();
        assert!(preview.starts_with("P\t0\nL2\t") && preview.contains("\treport-24\n"));
        let mut out = Vec::new();
        execute(
            &[
                "--hide-dotfiles".into(),
                "folders".into(),
                root.clone(),
                "0".into(),
            ],
            &mut out,
            true,
        )?;
        assert_eq!(out, b"F\t0\n");
        let mut out = Vec::new();
        execute(
            &["folders".into(), root.clone(), "0".into()],
            &mut out,
            true,
        )?;
        assert!(out.ends_with(b".cache\n"));
        let mut out = Vec::new();
        execute(
            &[
                "--hide-dotfiles".into(),
                "search".into(),
                root.clone(),
                "report".into(),
            ],
            &mut out,
            true,
        )?;
        let search = String::from_utf8(out).unwrap();
        assert_eq!(
            search
                .lines()
                .filter(|line| line.starts_with("R\t"))
                .count(),
            PAGE + 2
        );
        assert!(!search.contains(".report") && !search.contains(".cache"));
        let mut out = Vec::new();
        execute(&["search".into(), root, "report".into()], &mut out, true)?;
        let search = String::from_utf8(out).unwrap();
        assert_eq!(
            search
                .lines()
                .filter(|line| line.starts_with("R\t"))
                .count(),
            PAGE + 4
        );
        assert!(search.contains(".report-�") && search.contains(".cache"));
        Ok(())
    }

    #[test]
    fn browsing_and_renaming_preserve_names_and_never_replace_a_file() -> io::Result<()> {
        let home = tempfile::tempdir()?;
        let initial = home.path().join("報告.txt");
        let collision = home.path().join("保留.txt");
        fs::write(&initial, "內容")?;
        fs::write(&collision, "保留")?;
        fs::create_dir(home.path().join("文件"))?;
        let raw = OsString::from_vec(vec![b'x', b'\n', 0xff]);
        fs::write(home.path().join(&raw), "raw")?;
        let mut wire = Vec::new();
        listing(home.path(), 0, &mut wire, true, Listing::default())?;
        let view = std::str::from_utf8(&wire).unwrap();
        assert!(view.lines().nth(1).unwrap().starts_with("d\t"));
        assert!(view.contains("\t780aff\tx��\n"));
        assert_eq!(
            rename(&initial, OsStr::new("保留.txt")).unwrap_err().kind(),
            ErrorKind::AlreadyExists
        );
        assert_eq!(fs::read_to_string(&collision)?, "保留");
        rename(&initial, OsStr::new("新名稱.txt"))?;
        assert_eq!(fs::read_to_string(home.path().join("新名稱.txt"))?, "內容");
        assert_eq!(
            rename(&collision, OsStr::new("../保留.txt"))
                .unwrap_err()
                .kind(),
            ErrorKind::InvalidInput
        );
        Ok(())
    }

    #[test]
    fn preview_caps_text_without_cutting_utf8_or_opening_special_files() -> io::Result<()> {
        let home = tempfile::tempdir()?;
        let path = home.path().join("large.txt");
        fs::write(&path, "測".repeat(PREVIEW))?;
        let mut wire = Vec::new();
        preview(&path, &mut wire, true, None)?;
        assert!(wire.starts_with(b"V\t1\n"));
        assert!(std::str::from_utf8(&wire).is_ok());
        assert!(wire.len() < PREVIEW + 4);
        let link = home.path().join("link");
        std::os::unix::fs::symlink(path, &link)?;
        assert_eq!(
            preview(&link, &mut wire, true, None).unwrap_err().kind(),
            ErrorKind::Unsupported
        );
        let binary = home.path().join("image");
        fs::write(&binary, b"a\0b")?;
        wire.clear();
        preview(&binary, &mut wire, true, None)?;
        assert!(wire.starts_with(b"Q\t0\t3\t") && wire.ends_with(b"\n610062"));
        assert_eq!(
            preview(&binary, &mut wire, false, None).unwrap_err().kind(),
            ErrorKind::InvalidData
        );
        Ok(())
    }

    #[test]
    fn interrupted_transfer_disposes_staging_and_preserves_source() -> io::Result<()> {
        struct StopAfterChunk(u64);
        impl transfer::Observer for StopAfterChunk {
            fn update(&mut self, event: transfer::Event) -> io::Result<()> {
                if let transfer::Event::Copied(bytes) = event {
                    self.0 += bytes;
                    return Err(ErrorKind::Interrupted.into());
                }
                Ok(())
            }
        }
        let root = tempfile::tempdir()?;
        let folder = root.path().join("來源");
        let target = root.path().join("目的");
        fs::create_dir(&folder)?;
        fs::create_dir(&target)?;
        let source = folder.join("large.txt");
        fs::File::create(&source)?.set_len(3 * 1024 * 1024)?;
        let mut stop = StopAfterChunk(0);
        let error = transfer::transfer_observed(&folder,&target,false,false,&mut Some(&mut stop)).unwrap_err();
        assert_eq!(error.kind(),ErrorKind::Interrupted);
        assert!((1..=3 * 1024 * 1024).contains(&stop.0));
        assert_eq!(fs::metadata(&source)?.len(),3 * 1024 * 1024);
        assert_eq!(fs::read_dir(&target)?.count(),0);

        let mut stop = StopAfterChunk(0);
        let error = transfer::duplicate_observed(&source,&mut Some(&mut stop)).unwrap_err();
        assert_eq!(error.kind(),ErrorKind::Interrupted);
        assert_eq!(fs::read_dir(&folder)?.count(),1);
        Ok(())
    }

    #[test]
    fn sparse_copy_keeps_logical_size_contents_and_progress() -> io::Result<()> {
        use std::os::unix::fs::{FileExt, MetadataExt};

        #[derive(Default)]
        struct Progress {
            size: u64,
            copied: u64,
        }
        impl transfer::Observer for Progress {
            fn update(&mut self, event: transfer::Event) -> io::Result<()> {
                match event {
                    transfer::Event::RootSize(size) => self.size = size,
                    transfer::Event::Copied(bytes) => self.copied += bytes,
                    transfer::Event::Checkpoint => (),
                }
                Ok(())
            }
        }
        let root = tempfile::tempdir()?;
        let source = root.path().join("磁碟.img");
        let target = root.path().join("副本");
        fs::create_dir(&target)?;
        let file = fs::File::create(&source)?;
        let size = 8 * 1024 * 1024 + 7;
        file.set_len(size)?;
        file.write_all_at(b"one", 1024 * 1024 + 11)?;
        file.write_all_at(b"two", 4 * 1024 * 1024 - 1)?;
        file.sync_all()?;
        let mut progress = Progress::default();
        transfer::transfer_observed(&source, &target, false, false, &mut Some(&mut progress))?;
        let copied = target.join("磁碟.img");
        let source_stat = fs::metadata(&source)?;
        let copied_stat = fs::metadata(&copied)?;
        assert_eq!(progress.size, size);
        assert_eq!(progress.copied, size);
        assert_eq!(copied_stat.len(), size);
        assert_ne!(source_stat.ino(), copied_stat.ino());
        assert_eq!(fs::read(&source)?, fs::read(&copied)?);
        if rustix::fs::seek(fs::File::open(&source)?, rustix::fs::SeekFrom::Data(0))
            .is_ok_and(|data| data > 0)
        {
            assert!(copied_stat.blocks() * 512 < size / 4);
        }
        file.write_all_at(b"new", 1024 * 1024 + 11)?;
        let mut unchanged = [0; 3];
        fs::File::open(&copied)?.read_exact_at(&mut unchanged, 1024 * 1024 + 11)?;
        assert_eq!(&unchanged, b"one");
        Ok(())
    }

    #[test]
    fn copying_a_tree_preserves_symlinks_and_commits_without_replacing_items() -> io::Result<()> {
        let root = tempfile::tempdir()?;
        let source = root.path().join("來源");
        let target = root.path().join("目的");
        let child = source.join("子資料夾");
        fs::create_dir_all(&child)?;
        fs::create_dir(&target)?;
        let raw = OsString::from_vec(vec![b'a', 0xff]);
        fs::write(child.join(&raw), [0, 1, 255])?;
        std::os::unix::fs::symlink("子資料夾", source.join("連結"))?;
        assert_eq!(
            transfer::transfer(&source, &child, false)
                .unwrap_err()
                .kind(),
            ErrorKind::InvalidInput
        );
        transfer::transfer(&source, &target, false)?;
        let copied = target.join("來源");
        assert_eq!(fs::read(copied.join("子資料夾").join(raw))?, [0, 1, 255]);
        assert_eq!(fs::read_link(copied.join("連結"))?, Path::new("子資料夾"));
        for is_move in [false, true] {
            assert_eq!(
                transfer::transfer(&source, &target, is_move)
                    .unwrap_err()
                    .kind(),
                ErrorKind::AlreadyExists
            );
        }
        assert!(source.is_dir() && copied.is_dir());
        let movable = root.path().join("檔案");
        fs::write(&movable, "內容")?;
        transfer::transfer(&movable, &target, true)?;
        assert!(!movable.exists());
        assert_eq!(fs::read_to_string(target.join("檔案"))?, "內容");
        Ok(())
    }

    #[test]
    fn keeping_both_preserves_names_under_concurrent_copy_and_move() -> io::Result<()> {
        let root = tempfile::tempdir()?;
        let target = root.path().join("目的");
        let source = root.path().join("來源");
        let another = root.path().join("另一份");
        for dir in [&target, &source, &another] {
            fs::create_dir(dir)?;
        }
        let name = "報告.txt";
        let from = source.join(name);
        let moved = another.join(name);
        fs::write(&from, "複製")?;
        fs::write(&moved, "移動")?;
        fs::write(target.join(name), "原檔")?;
        fs::write(target.join("報告 (copy).txt"), "先前的副本")?;

        let run = |operation: &str, path: &Path, directory: &Path| {
            execute(
                &[
                    operation.into(),
                    "--keep-both".into(),
                    path.as_os_str().into(),
                    directory.as_os_str().into(),
                ],
                &mut Vec::new(),
                false,
            )
        };
        let start = std::sync::Barrier::new(2);
        std::thread::scope(|scope| -> io::Result<()> {
            let copy = scope.spawn(|| {
                start.wait();
                run("copy", &from, &target)
            });
            start.wait();
            run("move", &moved, &target)?;
            copy.join().unwrap()
        })?;
        assert_eq!(fs::read_to_string(target.join(name))?, "原檔");
        assert_eq!(fs::read_to_string(target.join("報告 (copy).txt"))?, "先前的副本");
        let mut created = [
            fs::read_to_string(target.join("報告 (copy 2).txt"))?,
            fs::read_to_string(target.join("報告 (copy 3).txt"))?,
        ];
        created.sort();
        assert_eq!(created, ["移動", "複製"]);
        assert!(from.exists() && !moved.exists());

        let directory = source.join("資料.v1");
        fs::create_dir(&directory)?;
        fs::create_dir(target.join("資料.v1"))?;
        std::os::unix::fs::symlink("../報告.txt", directory.join("連結"))?;
        run("copy", &directory, &target)?;
        assert_eq!(fs::read_link(target.join("資料.v1 (copy)/連結"))?, Path::new("../報告.txt"));
        let unique = source.join("新檔");
        fs::write(&unique, b"hello")?;
        run("copy", &unique, &target)?;
        run("move", &target.join("新檔"), &target)?;
        assert_eq!(fs::read(target.join("新檔"))?, b"hello");
        assert!(!target.join("新檔 (copy)").exists());
        assert!(!fs::read_dir(&target)?.any(|entry| {
            entry.unwrap().file_name().as_bytes().starts_with(b".agenticos-copy-")
        }));
        Ok(())
    }

    #[test]
    fn creating_links_keeps_the_original_path_and_never_replaces_entries() -> io::Result<()> {
        use std::os::unix::fs::symlink;

        let root = tempfile::tempdir()?;
        let directory = root.path().join("資料.v1");
        fs::create_dir(&directory)?;
        let source = directory.join("原文.txt");
        fs::write(&source, "原始內容")?;
        let existing = directory.join("原文 (link).txt");
        symlink("不存在", &existing)?;
        let alias = root.path().join("資料夾別名");
        symlink(&directory, &alias)?;
        let mut out = Vec::new();
        execute(
            &["symlink".into(), alias.join("原文.txt").into_os_string()],
            &mut out,
            false,
        )?;
        let link = alias.join("原文 (link 2).txt");
        assert_eq!(out, [link.as_os_str().as_bytes(), b"\n"].concat());
        assert_eq!(fs::read_link(&existing)?, Path::new("不存在"));
        assert_eq!(fs::read_link(&link)?, source);
        let moved = root.path().join("移動後.txt");
        fs::rename(&link, &moved)?;
        assert_eq!(fs::read_to_string(&moved)?, "原始內容");
        fs::remove_file(moved)?;
        assert!(source.is_file());

        let folder_link = transfer::make_symlink(&directory, None)?;
        assert_eq!(folder_link, root.path().join("資料.v1 (link)"));
        assert_eq!(fs::read_link(&folder_link)?, directory);
        assert!(folder_link.is_dir());
        Ok(())
    }

    #[test]
    fn unsupported_source_leaves_no_partial_target() -> io::Result<()> {
        let root = tempfile::tempdir()?;
        let source = root.path().join("來源");
        let target = root.path().join("目的");
        fs::create_dir(&source)?;
        fs::create_dir(&target)?;
        fs::write(source.join("一般檔案"), "內容")?;
        let _socket = std::os::unix::net::UnixListener::bind(source.join("常駐程式.sock"))?;
        assert_eq!(
            transfer::transfer(&source, &target, false)
                .unwrap_err()
                .kind(),
            ErrorKind::Unsupported
        );
        assert!(fs::read_dir(&target)?.next().is_none());
        Ok(())
    }
}
