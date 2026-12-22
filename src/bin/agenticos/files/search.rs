//! 逐項搜尋本機檔名、UTF-8 文字或標籤，供桌面、終端機與 Agent 共用。
use super::{
    PREVIEW, Sort, SortKey, association, hex, label, show_name,
    tags::{self, Tag},
};
pub(super) use agenticos::file_range::Bounds;
use agenticos::{file_category::Category, file_range::size_bounds, mount_scope::MountScope};
#[cfg(test)]
use agenticos::mount_scope::mount_id;
use chrono::{DateTime, Datelike, Days, Local, Months, NaiveDate};
use rustix::{
    fs::{
        AtFlags, CWD, Dir, FileType, Mode, OFlags, Stat, fstat, fstatfs, openat,
        statat,
    },
};
use serde_json::json;
use std::{
    cmp::Ordering,
    collections::BinaryHeap,
    ffi::{CStr, OsStr, OsString},
    fs::{self, File},
    io::{self, ErrorKind, Read, Write},
    num::NonZeroUsize,
    os::{
        fd::{AsFd, BorrowedFd, OwnedFd},
        unix::ffi::OsStrExt,
    },
    path::{Path, PathBuf},
    time::{Duration, Instant},
};

const DIRECTORY: OFlags = OFlags::RDONLY
    .union(OFlags::DIRECTORY)
    .union(OFlags::NOFOLLOW)
    .union(OFlags::CLOEXEC);
const GUI_LIMIT: usize = 512;
const AGENT_LIMIT: usize = 64;
const MAX_TEXT_BYTES: usize = 2 * 1024 * 1024;
const CONTENT_FILTER_LIMIT: usize = 1024;
const TEXT_FILE: OFlags = OFlags::RDONLY.union(OFlags::NOFOLLOW).union(OFlags::NONBLOCK).union(OFlags::CLOEXEC);

#[derive(Clone, Copy)]
struct SearchBudget {
    limit: usize,
    duration: Option<Duration>,
    sort: Option<Sort>,
}

const HOME_BUDGET: SearchBudget = SearchBudget {
    limit: 16,
    duration: Some(Duration::from_secs(8)),
    sort: None,
};

#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) enum Output {
    Desktop,
    Terminal,
    Agent,
}

impl Output {
    fn budget(self, sort: Option<Sort>) -> SearchBudget {
        if self == Self::Agent {
            SearchBudget {
                limit: AGENT_LIMIT,
                duration: Some(Duration::from_secs(12)),
                sort,
            }
        } else {
            SearchBudget {
                limit: GUI_LIMIT,
                duration: None,
                sort: if self == Self::Desktop { sort.map(Sort::for_desktop) } else { sort },
            }
        }
    }
}

#[derive(Default)]
struct Summary {
    skipped: usize,
    limited: bool,
    timed_out: bool,
}

struct Folder {
    entries: Dir,
    // 進入任一指定子樹後沿用命中狀態，回到父層便自動還原。
    in_scope: bool,
    identity: (u64, u64),
}

#[derive(Clone, Copy)]
enum Filter<'a> {
    Name(&'a OsStr),
    Criteria(&'a Criteria),
    Content(&'a TextQuery, Option<&'a Criteria>),
    Tag(Tag),
}

fn parse_day(token: &str) -> io::Result<NaiveDate> {
    if token.len() != 10 || !token.bytes().enumerate().all(|(i, b)| {
        if matches!(i, 4 | 7) { b == b'-' } else { b.is_ascii_digit() }
    }) {
        return Err(ErrorKind::InvalidInput.into());
    }
    NaiveDate::parse_from_str(token, "%Y-%m-%d").map_err(|_| ErrorKind::InvalidInput.into())
}

// 同一個搜尋只取一次當地日期，以日曆日為單位，跨越夏令時間仍包含完整日期。
pub(super) fn calendar_days(value: &str, today: NaiveDate) -> io::Result<Bounds<NaiveDate>> {
    // 比較一段期間時，早於取起日之前，晚於取迄日之後。
    for op in [">=", "<=", ">", "<", "="] {
        if let Some(raw) = value.strip_prefix(op) {
            if raw.contains("..") {
                return Err(ErrorKind::InvalidInput.into());
            }
            let period = calendar_period(raw, today)?;
            let start = period.low.ok_or(ErrorKind::InvalidInput)?;
            let end = period.high.ok_or(ErrorKind::InvalidInput)?;
            let (low, high) = match op {
                ">=" => (Some(start), None),
                "<=" => (None, Some(end)),
                ">" => (Some(end.succ_opt().ok_or(ErrorKind::InvalidInput)?), None),
                "<" => (None, Some(start.pred_opt().ok_or(ErrorKind::InvalidInput)?)),
                _ => return Ok(period),
            };
            return Ok(Bounds { low, high });
        }
    }
    calendar_period(value, today)
}

pub(super) fn calendar_period(value: &str, today: NaiveDate) -> io::Result<Bounds<NaiveDate>> {
    // 以週期的第一天為基準，避免月底扣月截短及跨年誤差。
    let period = match value {
        "thisweek" | "lastweek" => {
            let monday = Days::new(u64::from(today.weekday().num_days_from_monday()));
            let first = today.checked_sub_days(monday).ok_or(ErrorKind::InvalidInput)?;
            Some((first, first.checked_sub_days(Days::new(7))))
        }
        "thismonth" | "lastmonth" | "thisquarter" | "lastquarter" | "thisyear" | "lastyear" => {
            let months = if value.ends_with("year") { 12 } else if value.ends_with("quarter") { 3 } else { 1 };
            let start_month = today.month0() / months * months + 1;
            let first = NaiveDate::from_ymd_opt(today.year(), start_month, 1)
                .ok_or(ErrorKind::InvalidInput)?;
            Some((first, first.checked_sub_months(Months::new(months))))
        }
        _ => None,
    };
    if let Some((first, previous)) = period {
        let (low, high) = if value.starts_with("last") {
            (previous, first.pred_opt())
        } else {
            (Some(first), Some(today))
        };
        return Ok(Bounds {
            low: Some(low.ok_or(ErrorKind::InvalidInput)?),
            high: Some(high.ok_or(ErrorKind::InvalidInput)?),
        });
    }
    if let Some(days) = value.strip_prefix("last").and_then(|v| v.strip_suffix('d')) {
        let n = days.parse::<u32>().map_err(|_| ErrorKind::InvalidInput)?;
        if !(1..=36500).contains(&n) || !days.bytes().all(|b| b.is_ascii_digit()) {
            return Err(ErrorKind::InvalidInput.into());
        }
        let first = today.checked_sub_days(chrono::Days::new(u64::from(n - 1)))
            .ok_or(ErrorKind::InvalidInput)?;
        return Ok(Bounds { low: Some(first), high: Some(today) });
    }
    Bounds::parse(value, |token| match token {
        "today" => Ok(today),
        "yesterday" => today.pred_opt().ok_or_else(|| ErrorKind::InvalidInput.into()),
        _ => parse_day(token),
    })
}

#[derive(Default)]
struct Extensions {
    // 僅按最後一個點後是否有內容判定，保留非 UTF-8 檔名。
    suffix: Option<bool>,
    include: Vec<OsString>,
    exclude: Vec<OsString>,
}

impl Extensions {
    fn is_empty(&self) -> bool {
        self.suffix.is_none() && self.include.is_empty() && self.exclude.is_empty()
    }

    fn add(&mut self, value: &str, exclude: bool) -> io::Result<()> {
        let ext = association::supplied_extension(OsStr::new(value))?;
        let (target, other) = if exclude {
            (&mut self.exclude, &self.include)
        } else {
            (&mut self.include, &self.exclude)
        };
        if other.contains(&ext) {
            return Err(ErrorKind::InvalidInput.into());
        }
        if !target.contains(&ext) {
            target.push(ext);
        }
        Ok(())
    }

    fn matches(&self, name: &OsStr, kind: char) -> bool {
        if self.is_empty() {
            return true;
        }
        if kind == 'd' {
            return false;
        }
        let path = Path::new(name);
        let ext = path.extension().filter(|value| !value.is_empty());
        if self.suffix.is_some_and(|required| kind != 'f' || required != ext.is_some()) {
            return false;
        }
        let Some(ext) = ext else {
            return self.include.is_empty();
        };
        // 一般副檔名直接比對位元組。非 ASCII 名稱只需正規化一次。
        let normalized = (!ext.is_ascii()).then(|| association::extension(path)).flatten();
        let matches = |candidate: &OsString| {
            normalized.as_ref().map_or_else(|| ext.eq_ignore_ascii_case(candidate), |value| value == candidate)
        };
        (self.include.is_empty() || self.include.iter().any(matches))
            && !self.exclude.iter().any(matches)
    }
}

// 只接受 * 與 ?，其餘字元一律按字面比對。每次搜尋只編譯一次。
fn compile_globs(patterns: Vec<String>) -> io::Result<Option<regex::Regex>> {
    if patterns.is_empty() {
        return Ok(None);
    }
    let source = format!(r"\A(?:{})\z", patterns.join("|"));
    regex::RegexBuilder::new(&source)
        .case_insensitive(true)
        .dot_matches_new_line(true)
        .size_limit(2 * 1024 * 1024)
        .build()
        .map(Some)
        .map_err(|_| ErrorKind::InvalidInput.into())
}

// 只檢查一般檔案的中繼資料，不代表目前使用者的有效權限。
#[derive(Default)]
struct FileTraits {
    readonly: bool,
    executable: bool,
    linked: bool,
    compact: bool,
    allocated: Option<Bounds<u64>>,
}

impl FileTraits {
    fn active(&self) -> bool {
        self.readonly || self.executable || self.linked || self.compact || self.allocated.is_some()
    }

    fn allocated_bytes(stat: &Stat) -> Option<u64> {
        u64::try_from(stat.st_blocks).ok()?.checked_mul(512)
    }

    fn matches(&self, stat: &Stat) -> bool {
        (!self.readonly || stat.st_mode & 0o222 == 0)
            && (!self.executable || stat.st_mode & 0o111 != 0)
            && (!self.linked || stat.st_nlink > 1)
            // Linux st_blocks 以 512 位元組為單位，壓縮與稀疏檔都可能符合。
            && self.allocated.as_ref().is_none_or(|bounds| {
                Self::allocated_bytes(stat)
                    .is_some_and(|bytes| bounds.contains(bytes))
            })
            && (!self.compact || (stat.st_blocks >= 0
                && i128::from(stat.st_blocks) * 512 < i128::from(stat.st_size)))
    }
}

// 每次執行搜尋才解析相對身分，讓已儲存的條件跟隨執行帳號。
// 對照中繼資料的數值，無須逐檔查詢帳號資料庫。
#[derive(Clone, Copy)]
enum IdMatch {
    Equal(u32),
    Different(u32),
}

impl IdMatch {
    fn parse(value: &str, current: &str, id: impl FnOnce() -> u32) -> io::Result<Self> {
        match value {
            "other" => Ok(Self::Different(id())),
            v if v == current => Ok(Self::Equal(id())),
            v if v.bytes().all(|c| c.is_ascii_digit()) => {
                let value = v.parse::<u32>().map_err(|_| ErrorKind::InvalidInput)?;
                if value == u32::MAX {
                    return Err(ErrorKind::InvalidInput.into());
                }
                Ok(Self::Equal(value))
            }
            _ => Err(ErrorKind::InvalidInput.into()),
        }
    }

    fn matches(self, id: u32) -> bool {
        match self {
            Self::Equal(value) => id == value,
            Self::Different(value) => id != value,
        }
    }
}

pub(super) struct Criteria {
    owner: Option<IdMatch>,
    group: Option<IdMatch>,
    traits: FileTraits,
    tags: tags::Filter,
    kind: Option<char>,
    categories: Vec<Category>,
    extensions: Extensions,
    included_dirs: Vec<String>,
    excluded_dirs: Vec<String>,
    include_glob: Option<regex::Regex>,
    exclude_glob: Option<regex::Regex>,
    name: String,
    depth: Option<NonZeroUsize>,
    same_mount: bool,
    size: Option<Bounds<u64>>,
    modified: Option<Bounds<NaiveDate>>,
    accessed: Option<Bounds<NaiveDate>>,
    created: Option<Bounds<NaiveDate>>,
    sort: Option<Sort>,
}

impl Criteria {
    pub(super) fn for_selection(query: &OsStr) -> io::Result<Self> {
        if query.len() > 1024 || !query.to_str().is_some_and(|s| !s.chars().any(char::is_control)) {
            return Err(ErrorKind::InvalidInput.into());
        }
        let c = Self::parse(query)?;
        if c.depth.is_some() || c.same_mount || c.sort.is_some()
            || !c.included_dirs.is_empty() || !c.excluded_dirs.is_empty()
        {
            return Err(ErrorKind::InvalidInput.into());
        }
        Ok(c)
    }

    pub(super) fn for_content(query: &OsStr) -> io::Result<Self> {
        if query.len() > CONTENT_FILTER_LIMIT || !query.to_str().is_some_and(|query| !query.chars().any(char::is_control)) {
            return Err(ErrorKind::InvalidInput.into());
        }
        let parsed = Self::parse(query)?;
        if parsed.kind.is_some_and(|kind| kind != 'f') {
            return Err(ErrorKind::InvalidInput.into());
        }
        Ok(parsed)
    }

    pub(super) fn parse(query: &OsStr) -> io::Result<Self> {
        let normalized = normalized_query(query, true)?;
        let mut name = normalized.as_str();
        let mut kind = None;
        let (mut owner, mut group) = (None, None);
        let mut traits = FileTraits::default();
        let mut tags = tags::Filter::default();
        let mut categories = Vec::new();
        let mut extensions = Extensions::default();
        let mut included_dirs = Vec::new();
        let mut excluded_dirs = Vec::new();
        let mut include = Vec::new();
        let mut exclude = Vec::new();
        let mut depth = None;
        let mut same_mount = false;
        let mut size = None;
        let mut modified = None;
        let mut accessed = None;
        let mut created = None;
        let today = std::cell::LazyCell::new(|| Local::now().date_naive());
        let mut sort = None;
        loop {
            let quoted = ["dir:\"", "-dir:\"", "glob:\"", "-glob:\""].into_iter().find(|p| name.starts_with(p));
            let boundary = if let Some(prefix) = quoted {
                let end = name[prefix.len()..].find('"').ok_or(ErrorKind::InvalidInput)? + prefix.len() + 1;
                if !name[end..].is_empty() && !name[end..].starts_with(char::is_whitespace) {
                    return Err(ErrorKind::InvalidInput.into());
                }
                end
            } else {
                name.find(char::is_whitespace).unwrap_or(name.len())
            };
            match name[..boundary].split_once(':') {
                Some(("kind", value)) if kind.is_none() => {
                    kind = Some(match value {
                        "file" => 'f',
                        "folder" | "directory" => 'd',
                        "link" | "symlink" => 'l',
                        _ => return Err(ErrorKind::InvalidInput.into()),
                    });
                }
                Some((key @ ("tag" | "-tag"), value)) => tags.add(value, key == "-tag")?,
                Some(("owner", value)) if owner.is_none() => {
                    owner = Some(IdMatch::parse(value, "me", || rustix::process::geteuid().as_raw())?);
                }
                Some(("group", value)) if group.is_none() => {
                    group = Some(IdMatch::parse(value, "primary", || rustix::process::getegid().as_raw())?);
                }
                Some(("owner" | "group", _)) => return Err(ErrorKind::InvalidInput.into()),
                Some(("suffix", value)) => {
                    let present = match value {
                        "none" => false,
                        "present" => true,
                        _ => return Err(ErrorKind::InvalidInput.into()),
                    };
                    if extensions.suffix.replace(present).is_some_and(|old| old != present) {
                        return Err(ErrorKind::InvalidInput.into());
                    }
                }
                Some(("perm", "readonly")) => traits.readonly = true,
                Some(("perm", "executable")) => traits.executable = true,
                Some(("storage", "linked")) => traits.linked = true,
                Some(("storage", "compact")) => traits.compact = true,
                Some(("perm" | "storage", _)) => return Err(ErrorKind::InvalidInput.into()),
                Some(("type", value)) => {
                    let category = Category::from_filter(value).ok_or(ErrorKind::InvalidInput)?;
                    if !categories.contains(&category) {
                        categories.push(category);
                    }
                }
                Some((key @ ("ext" | "-ext"), value)) if !value.chars().any(char::is_control) => {
                    extensions.add(value, key == "-ext")?;
                }
                Some((key @ ("glob" | "-glob"), value)) => {
                    let pattern = value.strip_prefix('"').and_then(|v| v.strip_suffix('"')).unwrap_or(value);
                    if pattern.is_empty() || pattern.contains(['/', '"']) || pattern.chars().any(char::is_control) {
                        return Err(ErrorKind::InvalidInput.into());
                    }
                    let target = if key == "glob" { &mut include } else { &mut exclude };
                    target.push(regex::escape(pattern).replace(r"\*", ".*").replace(r"\?", "."));
                }
                Some((key @ ("dir" | "-dir"), value)) => {
                    let dir = value.strip_prefix('"').and_then(|v| v.strip_suffix('"')).unwrap_or(value);
                    if matches!(dir, "" | "." | "..") || dir.contains(['/', '"']) || dir.chars().any(char::is_control) {
                        return Err(ErrorKind::InvalidInput.into());
                    }
                    let dirs = if key == "dir" { &mut included_dirs } else { &mut excluded_dirs };
                    if !dirs.iter().any(|other| other == dir) {
                        dirs.push(dir.to_owned());
                    }
                }
                Some(("scope", "volume")) if !same_mount => same_mount = true,
                Some(("depth", value))
                    if depth.is_none() && value.bytes().all(|byte| byte.is_ascii_digit()) =>
                {
                    depth = Some(value.parse().map_err(|_| ErrorKind::InvalidInput)?);
                }
                Some(("allocated", value)) if traits.allocated.is_none() => {
                    traits.allocated = Some(size_bounds(value)?);
                }
                Some(("size", value)) if size.is_none() => size = Some(size_bounds(value)?),
                Some(("modified", value)) if modified.is_none() => {
                    modified = Some(calendar_days(value, *today)?);
                }
                Some(("created", value)) if created.is_none() => {
                    created = Some(calendar_days(value, *today)?);
                }
                Some(("accessed", value)) if accessed.is_none() => {
                    accessed = Some(calendar_days(value, *today)?);
                }
                Some(("sort", value)) if sort.is_none() => {
                    sort = Some(Sort::parse_search(OsStr::new(value)).ok_or(ErrorKind::InvalidInput)?);
                }
                Some(("kind" | "ext" | "-ext" | "scope" | "depth" | "size" | "allocated" | "modified" | "accessed" | "created" | "sort", _)) => {
                    return Err(ErrorKind::InvalidInput.into());
                }
                _ => break,
            }
            name = name[boundary..].trim_start();
        }
        if (kind.is_none() && owner.is_none() && group.is_none() && !tags.active() && !traits.active() && categories.is_empty() && extensions.is_empty() && included_dirs.is_empty() && excluded_dirs.is_empty()
            && include.is_empty() && exclude.is_empty() && depth.is_none() && !same_mount
            && size.is_none() && modified.is_none() && accessed.is_none() && created.is_none() && sort.is_none())
            || (kind == Some('d') && !extensions.is_empty())
            || (extensions.suffix == Some(false) && !extensions.include.is_empty())
            || ((extensions.suffix.is_some() || tags.active()) && kind == Some('l'))
            || ((size.is_some() || traits.active() || !categories.is_empty()) && kind.is_some_and(|kind| kind != 'f'))
        {
            return Err(ErrorKind::InvalidInput.into());
        }
        Ok(Self {
            owner,
            group,
            kind,
            traits,
            tags,
            categories,
            extensions,
            included_dirs,
            excluded_dirs,
            include_glob: compile_globs(include)?,
            exclude_glob: compile_globs(exclude)?,
            name: name.to_owned(),
            depth,
            same_mount,
            size,
            modified,
            accessed,
            created,
            sort,
        })
    }

    fn matches(&self, name: &OsStr, kind: char) -> bool {
        self.kind.is_none_or(|expected| kind == expected)
            && (!self.tags.active() || matches!(kind, 'f' | 'd'))
            && ((self.size.is_none() && !self.traits.active()) || kind == 'f')
            && (self.categories.is_empty()
                || (kind == 'f' && self.categories.contains(&Category::for_name(name.as_bytes()))))
            && self.extensions.matches(name, kind)
            && (self.name.is_empty() || matches(name, &self.name))
            && self.include_glob.as_ref().is_none_or(|re| re.is_match(&name.to_string_lossy()))
            && self.exclude_glob.as_ref().is_none_or(|re| !re.is_match(&name.to_string_lossy()))
    }

    fn directory_matches(dirs: &[String], name: &OsStr) -> bool {
        if dirs.is_empty() {
            return false;
        }
        let Some(name) = name.to_str() else { return false };
        if name.is_ascii() {
            dirs.iter().any(|dir| name.eq_ignore_ascii_case(dir))
        } else {
            dirs.contains(&name.to_lowercase())
        }
    }

    fn checks_ownership(&self) -> bool {
        self.owner.is_some() || self.group.is_some()
    }

    fn needs_stat(&self) -> bool {
        self.checks_ownership() || self.tags.active() || self.traits.active() || self.size.is_some() || self.modified.is_some() || self.accessed.is_some() || self.created.is_some()
    }

    // 標籤與中繼資料必須取自同一個項目。沿用磁碟範圍檢查已開啟的描述符。
    fn candidate_stat(
        &self,
        parent: BorrowedFd<'_>,
        name: &CStr,
        pinned: &mut Option<OwnedFd>,
        cached: Option<Stat>,
    ) -> rustix::io::Result<Stat> {
        if (self.tags.active() || self.created.is_some()) && pinned.is_none() {
            *pinned = Some(openat(parent, name, MountScope::ENTRY, Mode::empty())?);
        } else if let Some(stat) = cached {
            return Ok(stat);
        }
        match pinned {
            Some(fd) => fstat(fd),
            None => statat(parent, name, AtFlags::SYMLINK_NOFOLLOW),
        }
    }

    fn matches_metadata(&self, stat: &Stat, pinned: Option<&OwnedFd>) -> io::Result<bool> {
        if !self.matches_stat(stat) {
            return Ok(false);
        }
        // 僅在其他條件吻合時查詢建立時間。缺值時搜尋列入略過數，勾選則保留原選取。
        if let Some(bounds) = &self.created {
            let (seconds, _) = super::creation_time(pinned.ok_or(ErrorKind::InvalidData)?)?
                .ok_or(ErrorKind::Unsupported)?;
            if !Self::matches_date(bounds, seconds) {
                return Ok(false);
            }
        }
        if !self.tags.active() {
            return Ok(true);
        }
        if !matches!(FileType::from_raw_mode(stat.st_mode), FileType::RegularFile | FileType::Directory) {
            return Ok(false);
        }
        self.tags.matches(pinned.ok_or(ErrorKind::InvalidData)?)
    }

    fn matches_date(bounds: &Bounds<NaiveDate>, seconds: i64) -> bool {
        DateTime::from_timestamp(seconds, 0)
            .is_some_and(|time| bounds.contains(time.with_timezone(&Local).date_naive()))
    }

    fn matches_stat(&self, stat: &Stat) -> bool {
        self.owner.is_none_or(|test| test.matches(stat.st_uid))
            && self.group.is_none_or(|test| test.matches(stat.st_gid))
            && self.traits.matches(stat)
            && self.size.as_ref().is_none_or(|bounds| {
                u64::try_from(stat.st_size).is_ok_and(|bytes| bounds.contains(bytes))
            })
            && [(self.modified.as_ref(), stat.st_mtime), (self.accessed.as_ref(), stat.st_atime)]
                .into_iter()
                .all(|(filter, seconds)| filter.is_none_or(|bounds| Self::matches_date(bounds, seconds)))
    }
}

// 「加入」遇到原有項目時直接保留。「移除」與「只保留」只查現有選取，
// 即使資料夾中有超過選取上限的符合項目，也只限制最後的集合。
#[derive(Clone, Copy, PartialEq)]
enum SelectionTest {
    Matches,
    Excludes,
    Preserve,
}

impl Criteria {
    fn selection_entry(
        &self,
        parent: BorrowedFd<'_>,
        raw: &CStr,
        ty: FileType,
        test: SelectionTest,
        sort_by_stat: bool,
    ) -> io::Result<Option<super::Entry>> {
        fn kind_of(ty: FileType) -> char {
            match ty {
                FileType::Directory => 'd',
                FileType::RegularFile => 'f',
                FileType::Symlink => 'l',
                _ => 'o',
            }
        }
        let name = OsStr::from_bytes(raw.to_bytes());
        let mut kind = kind_of(ty);
        let mut candidate = test != SelectionTest::Preserve
            && (ty == FileType::Unknown || (kind != 'o' && self.matches(name, kind)));
        if !candidate && test == SelectionTest::Matches {
            return Ok(None);
        }
        let mut size = 0;
        let mut modified = None;
        // d_type 即可確定結果時，僅在排序需要大小或日期時讀取中繼資料。
        if sort_by_stat || ty == FileType::Unknown || (candidate && self.needs_stat()) {
            let mut pinned = None;
            let stat = if candidate && self.needs_stat() {
                self.candidate_stat(parent, raw, &mut pinned, None)
            } else {
                statat(parent, raw, AtFlags::SYMLINK_NOFOLLOW)
            };
            let stat = match stat {
                Ok(stat) => stat,
                Err(rustix::io::Errno::NOENT) => return Ok(None),
                Err(err) => return Err(err.into()),
            };
            let actual = FileType::from_raw_mode(stat.st_mode);
            if actual != ty {
                kind = kind_of(actual);
                candidate = test != SelectionTest::Preserve && kind != 'o' && self.matches(name, kind);
            }
            if candidate {
                candidate = self.matches_metadata(&stat, pinned.as_ref())?;
            }
            if kind == 'f' {
                size = stat.st_size.max(0) as u64;
            }
            modified = Some((stat.st_mtime, stat.st_mtime_nsec as i64));
        }
        if test != SelectionTest::Preserve && candidate != (test == SelectionTest::Matches) {
            return Ok(None);
        }
        Ok(Some(super::Entry { name: name.to_owned(), kind, size, modified }))
    }
}

pub(super) fn select(
    path: &Path,
    query: &OsStr,
    change: &[OsString],
    view: super::Listing,
    out: &mut impl Write,
) -> io::Result<()> {
    let Ok(criteria) = Criteria::for_selection(query) else {
        return writeln!(out, "E\tsearch_criteria");
    };
    let (action, names) = match change {
        [] => ("replace", change),
        [action, names @ ..] => match action.to_str() {
            Some(mode @ ("add" | "remove" | "keep")) => (mode, names),
            _ => return Err(ErrorKind::InvalidInput.into()),
        },
    };
    let selected = if names.is_empty() { Default::default() } else { super::checked_name_set(names)? };
    let directory = openat(CWD, path, OFlags::DIRECTORY | OFlags::CLOEXEC | OFlags::RDONLY, Mode::empty())?;
    let mut entries = Vec::new();
    let sort = view.order();
    let by_stat = matches!(sort.key, SortKey::Modified | SortKey::Size);
    if matches!(action, "keep" | "remove") {
        let test = if action == "keep" { SelectionTest::Matches } else { SelectionTest::Excludes };
        for name in names {
            if !show_name(name, view.hide_dotfiles) { continue; }
            let raw = std::ffi::CString::new(name.as_bytes())?;
            if let Some(entry) = criteria.selection_entry(directory.as_fd(), &raw, FileType::Unknown, test, by_stat)? {
                entries.push(entry);
            }
        }
    } else {
        let mut dir = Dir::new(directory)?;
        while let Some(item) = dir.next() {
            let item = item?;
            let name = OsStr::from_bytes(item.file_name().to_bytes());
            if matches!(name.as_bytes(), b"." | b"..") || !show_name(name, view.hide_dotfiles) {
                continue;
            }
            let test = if selected.contains(name) { SelectionTest::Preserve } else { SelectionTest::Matches };
            if let Some(entry) = criteria.selection_entry(dir.fd()?, item.file_name(), item.file_type(), test, by_stat)? {
                entries.push(entry);
                if entries.len() > super::SELECTION_LIMIT {
                    return writeln!(out, "E\tselection_limit");
                }
            }
        }
    }
    entries.sort_unstable_by(|a, b| sort.compare(a, b));
    super::write_selection(entries.iter().map(|e| e.name.as_os_str()), None, out)
}

fn pin_on_mount(
    mount: Option<MountScope>,
    parent: BorrowedFd<'_>,
    name: &CStr,
    pinned: &mut Option<OwnedFd>,
    summary: &mut Summary,
) -> bool {
    let Some(scope) = mount.filter(|_| pinned.is_none()) else {
        return true;
    };
    match scope.entry(parent, name) {
        Ok(Some(entry)) => {
            *pinned = Some(entry);
            true
        }
        Ok(None) => false,
        Err(_) => {
            summary.skipped += 1;
            false
        }
    }
}

pub(super) fn matches(name: &OsStr, query: &str) -> bool {
    if query.is_empty() { return true; }
    let name = name.to_string_lossy();
    if name.is_ascii() && query.is_ascii() {
        name.as_bytes()
            .windows(query.len())
            .any(|part| part.eq_ignore_ascii_case(query.as_bytes()))
    } else {
        name.to_lowercase().contains(query)
    }
}

fn skip_kernel_fs(fd: &impl std::os::fd::AsFd) -> bool {
    // 從一般目錄跨入核心的虛擬資訊樹時，跳過其遞迴遍歷。
    fstatfs(fd).is_ok_and(|s| {
        matches!(
            s.f_type as libc::c_long,
            libc::PROC_SUPER_MAGIC
                | libc::SYSFS_MAGIC
                | libc::DEVPTS_SUPER_MAGIC
                | libc::CGROUP_SUPER_MAGIC
                | libc::CGROUP2_SUPER_MAGIC
        )
    })
}

pub(super) fn record(
    out: &mut impl Write,
    path: &Path,
    name: &OsStr,
    kind: char,
    line: Option<usize>,
) -> io::Result<()> {
    let parent = path.parent().unwrap_or(Path::new("/"));
    let folder = label(parent.as_os_str());
    let mut end = folder.len().min(511);
    while !folder.is_char_boundary(end) {
        end -= 1;
    }
    let encoded = hex(path.as_os_str());
    if let Some(line) = line {
        writeln!(
            out,
            "C\t{encoded}\t{line}\t{}\t{}",
            label(name),
            &folder[..end]
        )?;
    } else {
        writeln!(
            out,
            "R\t{kind}\t{encoded}\t{}\t{}",
            label(name),
            &folder[..end]
        )?;
    }
    out.flush()
}

fn read_candidate(bytes: &mut Vec<u8>, fd: OwnedFd, metadata: &Stat) -> io::Result<bool> {
    // 即使檔案在走訪和開啟之間被替換，描述元也只能供一般檔案讀取。
    if FileType::from_raw_mode(metadata.st_mode) != FileType::RegularFile {
        return Ok(false);
    }
    if metadata.st_size > MAX_TEXT_BYTES as i64 || skip_kernel_fs(&fd) {
        return Err(ErrorKind::FileTooLarge.into());
    }
    bytes.clear();
    File::from(fd)
        .take(MAX_TEXT_BYTES as u64 + 1)
        .read_to_end(bytes)?;
    if bytes.len() > MAX_TEXT_BYTES {
        return Err(ErrorKind::FileTooLarge.into());
    }
    Ok(!bytes.contains(&0))
}

fn first_line(
    bytes: &mut Vec<u8>,
    fd: OwnedFd,
    query: &TextQuery,
    criteria: Option<&Criteria>,
) -> io::Result<Option<(usize, Stat)>> {
    let stat = fstat(&fd)?;
    if let Some(criteria) = criteria
        && !criteria.matches_metadata(&stat, Some(&fd))?
    {
        return Ok(None);
    }
    if !read_candidate(bytes, fd, &stat)? {
        return Ok(None);
    }
    if let TextQuery::Folded(query) = query
        && bytes.is_ascii()
    {
        if !query.is_ascii() {
            return Ok(None);
        }
        bytes.make_ascii_lowercase();
        let text = std::str::from_utf8(bytes).map_err(io::Error::other)?;
        return Ok(text.find(query).map(|offset| (line_number(text, offset), stat)));
    }
    let Ok(text) = std::str::from_utf8(bytes) else {
        return Ok(None);
    };
    Ok(query.find(text).map(|hit| (hit.line, stat)))
}

fn line_number(text: &str, offset: usize) -> usize {
    1 + text.as_bytes()[..offset]
        .iter()
        .filter(|&&byte| byte == b'\n')
        .count()
}

struct TextMatch {
    line: usize,
    column: usize,
}

fn folded_match(text: &str, query: &str) -> Option<TextMatch> {
    let mut remaining = text;
    let mut chunk_bytes = 16 * 1024;
    while !remaining.is_empty() {
        // 查詢限單行。只在換行處切段，保留希臘文等依前後文字決定的小寫規則。
        let end = if remaining.len() <= chunk_bytes {
            remaining.len()
        } else {
            let mut limit = chunk_bytes;
            while !remaining.is_char_boundary(limit) {
                limit -= 1;
            }
            remaining[..limit]
                .rfind('\n')
                .or_else(|| remaining[limit..].find('\n').map(|newline| limit + newline))
                .map_or(remaining.len(), |newline| newline + 1)
        };
        let folded = remaining[..end].to_lowercase();
        if let Some(offset) = folded.find(query) {
            let base = line_number(text, text.len() - remaining.len());
            let line = base + line_number(&folded, offset) - 1;
            let column = folded[..offset]
                .rsplit_once('\n')
                .map_or(offset, |(_, tail)| tail.len());
            return Some(TextMatch {
                line,
                column,
            });
        }
        remaining = &remaining[end..];
        // 檔案開頭先用較小的區段，未命中時再增加每次處理量。
        chunk_bytes = 64 * 1024;
    }
    None
}

fn normalized_query(query: &OsStr, content: bool) -> io::Result<String> {
    query
        .to_str()
        .map(str::trim)
        .filter(|text| !text.is_empty() && (!content || !text.contains(['\0', '\n', '\r'])))
        .ok_or(ErrorKind::InvalidInput)
        .map(str::to_lowercase)
        .map_err(Into::into)
}

#[derive(Clone, Copy, Default, PartialEq, Eq)]
pub(super) enum TextMode {
    #[default]
    Folded,
    Exact,
    Regex,
    RegexExact,
    Word,
    WordExact,
}

impl TextMode {
    pub(super) fn key(self) -> &'static str {
        match self {
            Self::Folded => "content",
            Self::Exact => "content-case",
            Self::Regex => "content-regex",
            Self::RegexExact => "content-regex-case",
            Self::Word => "content-word",
            Self::WordExact => "content-word-case",
        }
    }

    pub(super) fn from_key(key: &OsStr) -> Option<Self> {
        [Self::Folded, Self::Exact, Self::Regex, Self::RegexExact, Self::Word, Self::WordExact]
            .into_iter()
            .find(|mode| key == mode.key())
    }

    pub(super) fn from_flags<'a>(flags: impl IntoIterator<Item = &'a OsString>) -> io::Result<Self> {
        let (mut exact, mut regex, mut word) = (false, false, false);
        for flag in flags {
            match flag.to_str() {
                Some("--case-sensitive") if !exact => exact = true,
                Some("--regex") if !regex && !word => regex = true,
                Some("--whole-word") if !word && !regex => word = true,
                _ => return Err(ErrorKind::InvalidInput.into()),
            }
        }
        if word { return Ok(if exact { Self::WordExact } else { Self::Word }); }
        Ok(match (exact, regex) {
            (false, false) => Self::Folded,
            (true, false) => Self::Exact,
            (false, true) => Self::Regex,
            (true, true) => Self::RegexExact,
        })
    }

}

pub(super) fn content_options(flags: &[OsString]) -> io::Result<(TextMode, Option<Criteria>)> {
    let mut remaining = flags.iter();
    let mut mode_flags = Vec::new();
    let mut criteria = None;
    while let Some(flag) = remaining.next() {
        if flag == "--filter" && criteria.is_none() {
            let value = remaining.next().ok_or(ErrorKind::InvalidInput)?;
            criteria = Some(Criteria::for_content(value)?);
        } else {
            mode_flags.push(flag);
        }
    }
    Ok((TextMode::from_flags(mode_flags)?, criteria))
}

pub(super) enum TextQuery {
    Folded(String),
    Exact(String),
    Pattern(regex::Regex),
}

impl TextQuery {
    pub(super) fn compile(query: &OsStr, mode: TextMode) -> io::Result<Self> {
        let text = query
            .to_str()
            .filter(|text| !text.trim().is_empty() && !text.contains(['\0', '\n', '\r']))
            .ok_or(ErrorKind::InvalidInput)?;
        Ok(match mode {
            TextMode::Folded => Self::Folded(text.trim().to_lowercase()),
            TextMode::Exact => Self::Exact(text.trim().to_owned()),
            TextMode::Regex | TextMode::RegexExact | TextMode::Word | TextMode::WordExact => {
                if text.len() > 4096 {
                    return Err(ErrorKind::InvalidInput.into());
                }
                // 僅限制左右鄰字，讓 C++ 等含標點的字面詞也能命中。
                let literal;
                let source = if matches!(mode, TextMode::Word | TextMode::WordExact) {
                    literal = format!(r"\b{{start-half}}{}\b{{end-half}}", regex::escape(text.trim()));
                    &literal
                } else {
                    text
                };
                let pattern = regex::RegexBuilder::new(source)
                    .case_insensitive(matches!(mode, TextMode::Regex | TextMode::Word))
                    .size_limit(1024 * 1024)
                    .build()
                    .map_err(|err| io::Error::new(ErrorKind::InvalidInput, err))?;
                Self::Pattern(pattern)
            }
        })
    }

    fn find(&self, text: &str) -> Option<TextMatch> {
        match self {
            Self::Folded(query) => folded_match(text, query),
            Self::Exact(query) => text.find(query).map(|offset| TextMatch {
                line: line_number(text, offset),
                column: text[..offset].rsplit_once('\n').map_or(offset, |(_, tail)| tail.len()),
            }),
            Self::Pattern(regex) => text.lines().enumerate().find_map(|(index, raw)| {
                let line = if index == 0 {
                    raw.strip_prefix('\u{feff}').unwrap_or(raw)
                } else {
                    raw
                };
                regex.find(line).map(|hit| TextMatch {
                    line: index + 1,
                    column: raw.len() - line.len() + hit.start(),
                })
            }),
        }
    }

    pub(super) fn line(&self, text: &str) -> Option<usize> {
        self.find(text).map(|hit| hit.line)
    }
}

pub(super) fn preview(path: &Path, query: &TextQuery, out: &mut impl Write) -> io::Result<()> {
    let mut bytes = Vec::new();
    match openat(CWD, path, TEXT_FILE, Mode::empty()).map_err(io::Error::from).and_then(|fd| {
        let stat = fstat(&fd)?;
        read_candidate(&mut bytes, fd, &stat)
    }) {
        Ok(true) => {}
        Ok(false) => return Err(ErrorKind::Unsupported.into()),
        Err(err) if err.raw_os_error() == Some(libc::ELOOP) => {
            return Err(ErrorKind::Unsupported.into());
        }
        Err(err) => return Err(err),
    }
    let text = std::str::from_utf8(&bytes).map_err(|_| ErrorKind::InvalidData)?;
    let Some(TextMatch { line, column }) = query.find(text) else {
        return writeln!(out, "E\tmatch_gone");
    };
    let remaining = text
        .splitn(line, '\n')
        .nth(line - 1)
        .expect("大小寫轉換保留換行");
    // Unicode 小寫轉換可能增加字元的位元組數，從原文換算偏移。
    let mut start = 0;
    if column > 96 {
        let mut matched_bytes = 0;
        for (index, ch) in remaining.char_indices() {
            if matched_bytes >= column - 48 {
                start = index;
                break;
            }
            matched_bytes += if matches!(query, TextQuery::Folded(_)) {
                ch.to_lowercase().map(char::len_utf8).sum::<usize>()
            } else {
                ch.len_utf8()
            };
        }
    }
    let rest = &remaining[start..];
    let mut end = rest.len().min(PREVIEW);
    while !rest.is_char_boundary(end) {
        end -= 1;
    }
    let excerpt = &rest[..end];
    if excerpt
        .chars()
        .any(|ch| ch.is_control() && !matches!(ch, '\n' | '\r' | '\t'))
    {
        return Err(ErrorKind::InvalidData.into());
    }
    writeln!(
        out,
        "J\t{line}\t{}",
        u8::from(start != 0 || end < rest.len())
    )?;
    out.write_all(excerpt.as_bytes())
}

#[derive(Clone, Copy)]
struct MatchFields {
    kind: char,
    ownership: Option<(u32, u32)>,
    line: Option<usize>,
    size: Option<u64>,
    modified: Option<(i64, u32)>,
}

struct RankedMatch {
    sort: Sort,
    path: PathBuf,
    fields: MatchFields,
}

fn compare_matches(
    sort: Sort,
    (a_path, a): (&Path, MatchFields),
    (b_path, b): (&Path, MatchFields),
) -> Ordering {
    match sort.key {
        SortKey::Name | SortKey::Natural => sort.compare_names(a_path.file_name(), b_path.file_name()),
        SortKey::Size | SortKey::Allocated => sort.compare_field(a.size, b.size),
        SortKey::Modified => sort.compare_field(a.modified, b.modified),
        SortKey::Kind => Ordering::Equal,
    }
    .then_with(|| a_path.as_os_str().cmp(b_path.as_os_str()))
}

impl Ord for RankedMatch {
    fn cmp(&self, other: &Self) -> Ordering {
        self.sort.cmp(&other.sort).then_with(|| {
            compare_matches(self.sort, (&self.path, self.fields), (&other.path, other.fields))
        })
    }
}

impl PartialOrd for RankedMatch {
    fn partial_cmp(&self, other: &Self) -> Option<Ordering> {
        Some(self.cmp(other))
    }
}

impl PartialEq for RankedMatch {
    fn eq(&self, other: &Self) -> bool {
        self.cmp(other).is_eq()
    }
}

impl Eq for RankedMatch {}

fn scan(
    root: &Path,
    filter: Filter<'_>,
    hide_dotfiles: bool,
    output: Output,
    budget: SearchBudget,
    mut emit: impl FnMut(&Path, &OsStr, MatchFields) -> io::Result<()>,
) -> io::Result<Summary> {
    let query = match filter {
        Filter::Name(query) => normalized_query(query, false)?,
        Filter::Content(_, _) | Filter::Criteria(_) | Filter::Tag(_) => String::new(),
    };
    let mut path = fs::canonicalize(root)?;
    if output == Output::Agent
        && (!root.is_absolute()
            || path.components().any(
                |part| matches!(part,std::path::Component::Normal(name) if !show_name(name,true)),
            ))
    {
        return Err(ErrorKind::InvalidInput.into());
    }
    let root = openat(CWD, &path, DIRECTORY, Mode::empty())?;
    if (!matches!(filter, Filter::Name(_) | Filter::Criteria(_)) || output == Output::Agent)
        && skip_kernel_fs(&root)
    {
        return Err(ErrorKind::InvalidInput.into());
    }
    let stat = fstat(&root)?;
    let criteria = match filter {
        Filter::Criteria(criteria) | Filter::Content(_, Some(criteria)) => Some(criteria),
        _ => None,
    };
    let (depth, mount) = match criteria {
        Some(criteria) => (
            criteria.depth,
            criteria
                .same_mount
                .then(|| MountScope::starting_at(root.as_fd()))
                .transpose()?,
        ),
        _ => (None, None),
    };
    let mut stack = vec![Folder {
        entries: Dir::new(root)?,
        in_scope: criteria.is_none_or(|c| c.included_dirs.is_empty()),
        identity: (stat.st_dev, stat.st_ino),
    }];
    let mut count = 0;
    let mut ranked = BinaryHeap::<RankedMatch>::new();
    let mut summary = Summary::default();
    let mut text = Vec::new();
    let cutoff = budget.duration.map(|duration| Instant::now() + duration);

    while let Some((folder, parents)) = stack.split_last_mut() {
        if cutoff.is_some_and(|end| Instant::now() >= end) {
            summary.timed_out = true;
            break;
        }
        let Some(item) = folder.entries.next() else {
            stack.pop();
            path.pop();
            continue;
        };
        let item = match item {
            Ok(item) => item,
            Err(_) => {
                summary.skipped += 1;
                continue;
            }
        };
        let name = item.file_name();
        let name_os = OsStr::from_bytes(name.to_bytes());
        if matches!(name.to_bytes(), b"." | b"..") || !show_name(name_os, hide_dotfiles) {
            continue;
        }
        let parent = folder.entries.fd()?;
        let mut scoped_entry = None;
        let mut metadata = None;
        let entry_stat = |entry: Option<&OwnedFd>| match entry {
            Some(entry) => fstat(entry),
            None => statat(parent, name, AtFlags::SYMLINK_NOFOLLOW),
        };
        let file_type = if item.file_type() == FileType::Unknown {
            if !pin_on_mount(mount, parent, name, &mut scoped_entry, &mut summary) {
                continue;
            }
            match entry_stat(scoped_entry.as_ref()) {
                Ok(stat) => {
                    let file_type = FileType::from_raw_mode(stat.st_mode);
                    metadata = Some(stat);
                    file_type
                }
                Err(_) => {
                    summary.skipped += 1;
                    continue;
                }
            }
        } else {
            item.file_type()
        };
        let kind = match file_type {
            FileType::Directory => 'd',
            FileType::RegularFile => 'f',
            FileType::Symlink => 'l',
            _ => continue,
        };
        // 排除整個子樹，避免開啟資料夾、讀取內容或占用搜尋筆數。
        if kind == 'd' && criteria.is_some_and(|c| Criteria::directory_matches(&c.excluded_dirs, name_os)) {
            continue;
        }
        // 尚未進入指定子樹時仍走訪資料夾，但不開啟其他檔案或取用排序欄位。
        if !folder.in_scope && kind != 'd' {
            continue;
        }
        let in_scope = folder.in_scope || criteria.is_some_and(|c| Criteria::directory_matches(&c.included_dirs, name_os));
        let matched = match filter {
            _ if !folder.in_scope => None,
            Filter::Content(query, criteria) if kind == 'f' && criteria.is_none_or(|filter| filter.matches(name_os,kind)) => {
                let opened = match mount {
                    Some(scope) => scope.open(parent, name, TEXT_FILE),
                    None => openat(parent, name, TEXT_FILE, Mode::empty()).map(Some).map_err(Into::into),
                };
                match opened.and_then(|fd| {
                    fd.map(|fd| first_line(&mut text, fd, query, criteria)).transpose().map(Option::flatten)
                }) {
                    Ok(Some((line, stat))) => {
                        metadata = Some(stat);
                        Some(Some(line))
                    }
                    Ok(None) => None,
                    Err(_) => {
                        summary.skipped += 1;
                        None
                    }
                }
            }
            Filter::Name(_) if matches(name_os, &query) => Some(None),
            Filter::Criteria(criteria) if criteria.matches(name_os, kind) => {
                if !criteria.needs_stat() {
                    Some(None)
                } else {
                    if !pin_on_mount(mount, parent, name, &mut scoped_entry, &mut summary) {
                        continue;
                    }
                    let stat = criteria.candidate_stat(parent, name, &mut scoped_entry, metadata);
                    match stat {
                        Ok(stat) if FileType::from_raw_mode(stat.st_mode) == file_type => {
                            metadata = Some(stat);
                            match criteria.matches_metadata(&stat, scoped_entry.as_ref()) {
                                Ok(true) => Some(None),
                                Ok(false) => None,
                                Err(_) => {
                                    summary.skipped += 1;
                                    None
                                }
                            }
                        }
                        Ok(_) | Err(_) => {
                            summary.skipped += 1;
                            None
                        }
                    }
                }
            }
            Filter::Tag(tag) if kind != 'l' => match tags::contains(parent, name_os, tag) {
                Ok(true) => Some(None),
                Ok(false) => None,
                Err(_) => {
                    summary.skipped += 1;
                    None
                }
            },
            _ => None,
        };
        let descend = kind == 'd' && depth.is_none_or(|max| parents.len() + 1 < max.get());
        if (descend || matched.is_some()) && !pin_on_mount(mount, parent, name, &mut scoped_entry, &mut summary) {
            continue;
        }
        path.push(name_os);
        if let Some(line) = matched {
            if path.as_os_str().len() >= 4096
                || (output == Output::Agent && path.to_str().is_none())
            {
                summary.skipped += 1;
            } else {
                let ownership = if output == Output::Agent && criteria.is_some_and(Criteria::checks_ownership) {
                    metadata.map(|stat| (stat.st_uid, stat.st_gid))
                } else {
                    None
                };
                let mut fields = MatchFields { kind, line, ownership, size: None, modified: None };
                if let Some(sort) = budget.sort {
                    if sort.key == SortKey::Modified || (matches!(sort.key, SortKey::Size | SortKey::Allocated) && kind == 'f') {
                        match metadata.map_or_else(|| entry_stat(scoped_entry.as_ref()), Ok) {
                            Ok(stat) if FileType::from_raw_mode(stat.st_mode) == file_type => {
                                if sort.key == SortKey::Allocated {
                                    fields.size = FileTraits::allocated_bytes(&stat);
                                } else if sort.key == SortKey::Size {
                                    fields.size = u64::try_from(stat.st_size).ok();
                                } else {
                                    fields.modified = u32::try_from(stat.st_mtime_nsec)
                                        .ok().map(|nanos| (stat.st_mtime, nanos));
                                }
                            }
                            _ => summary.skipped += 1,
                        }
                    }
                    if ranked.len() < budget.limit {
                        ranked.push(RankedMatch { sort, path: path.clone(), fields });
                    } else {
                        summary.limited = true;
                        if let Some(mut worst) = ranked.peek_mut() {
                            if compare_matches(sort, (&path, fields), (&worst.path, worst.fields)).is_lt() {
                                worst.path.clone_from(&path);
                                worst.fields = fields;
                            }
                        }
                    }
                } else if count == budget.limit {
                    summary.limited = true;
                    break;
                } else {
                    emit(&path, name_os, fields)?;
                    count += 1;
                }
            }
        }
        if descend {
            let dev = folder.identity.0;
            let (directory, entry) = scoped_entry
                .as_ref()
                .map_or((parent, name), |directory| (directory.as_fd(), c"."));
            let open = openat(directory, entry, DIRECTORY, Mode::empty())
                .and_then(|fd| Ok((fstat(&fd)?, fd)));
            match open {
                Ok((stat, fd)) if stat.st_dev != dev && skip_kernel_fs(&fd) => (),
                Ok((stat, fd)) => {
                    let identity = (stat.st_dev, stat.st_ino);
                    if !stack.iter().any(|entry| entry.identity == identity) {
                        stack.push(Folder {
                            entries: Dir::new(fd)?,
                            in_scope,
                            identity,
                        });
                        continue;
                    }
                }
                Err(_) => summary.skipped += 1,
            }
        }
        path.pop();
    }
    for entry in ranked.into_sorted_vec() {
        let name = entry.path.file_name().ok_or(ErrorKind::InvalidData)?;
        emit(&entry.path, name, entry.fields)?;
    }
    Ok(summary)
}

pub(super) fn name(
    root: &Path,
    query: &OsStr,
    hide_dotfiles: bool,
    output: Output,
    sort: Option<Sort>,
    out: &mut impl Write,
) -> io::Result<()> {
    names(
        root,
        Filter::Name(query),
        hide_dotfiles,
        output,
        output.budget(sort),
        out,
    )
}

fn names_json_with_budget(
    root: &Path,
    query: &OsStr,
    budget: SearchBudget,
    out: &mut impl Write,
) -> io::Result<()> {
    names(root, Filter::Name(query), true, Output::Agent, budget, out)
}

pub(super) fn filtered(
    root: &Path,
    query: &OsStr,
    hide_dotfiles: bool,
    output: Output,
    sort: Option<Sort>,
    out: &mut impl Write,
) -> io::Result<()> {
    let criteria = match Criteria::parse(query) {
        Ok(value) => value,
        Err(_) if output == Output::Desktop => return writeln!(out, "E\tsearch_criteria"),
        Err(error) => return Err(error),
    };
    names(
        root,
        Filter::Criteria(&criteria),
        hide_dotfiles,
        output,
        output.budget(sort.or(criteria.sort)),
        out,
    )
}

fn names(
    root: &Path,
    filter: Filter<'_>,
    hide_dotfiles: bool,
    output: Output,
    budget: SearchBudget,
    out: &mut impl Write,
) -> io::Result<()> {
    let mut matches = Vec::new();
    desktop_sort(out, output, budget.sort)?;
    let result = scan(
        root,
        filter,
        hide_dotfiles || output == Output::Agent,
        output,
        budget,
        |path, name, fields| match output {
            Output::Desktop => record(out, path, name, fields.kind, None),
            Output::Terminal => writeln!(out, "{}", label(path.as_os_str())),
            Output::Agent => {
                let kind = match fields.kind {
                    'd' => "directory",
                    'l' => "symlink",
                    _ => "file",
                };
                matches.push(fields.with_metadata(json!({"path":path,"kind":kind}), budget.sort));
                Ok(())
            }
        },
    )?;
    match output {
        Output::Desktop => writeln!(out, "S\t{}\t{}", result.skipped, u8::from(result.limited)),
        Output::Terminal => {
            report_terminal_summary(&result);
            Ok(())
        }
        Output::Agent => write_matches_json(out, matches, &result),
    }
}

pub(super) fn home(query: &OsStr, output: Output, out: &mut impl Write) -> io::Result<()> {
    let home = std::env::var_os("HOME")
        .map(std::path::PathBuf::from)
        .filter(|path| path.is_absolute())
        .ok_or(ErrorKind::InvalidInput)?;
    home_at(&home, query, output, out)
}

fn home_at(home: &Path, query: &OsStr, output: Output, out: &mut impl Write) -> io::Result<()> {
    if output == Output::Agent {
        return names_json_with_budget(home, query, HOME_BUDGET, out);
    }
    let result = scan(
        home,
        Filter::Name(query),
        true,
        output,
        HOME_BUDGET,
        |path, name, fields| match output {
            Output::Desktop => record(out, path, name, fields.kind, fields.line),
            _ => writeln!(out, "{}", label(path.as_os_str())),
        },
    )?;
    if output == Output::Desktop {
        writeln!(
            out,
            "S\t{}\t{}\t{}",
            result.skipped,
            u8::from(result.limited),
            u8::from(result.timed_out)
        )
    } else {
        if result.limited || result.timed_out {
            eprintln!("只顯示部分結果。可縮小搜尋範圍後再試。");
        }
        if result.skipped > 0 {
            eprintln!("略過或無法讀取 {} 項。", result.skipped);
        }
        Ok(())
    }
}

pub(super) fn content(
    root: &Path,
    query: &TextQuery,
    criteria: Option<&Criteria>,
    hide_dotfiles: bool,
    output: Output,
    sort: Option<Sort>,
    out: &mut impl Write,
) -> io::Result<()> {
    let mut matches = Vec::new();
    let sort = sort.or(criteria.and_then(|criteria| criteria.sort));
    desktop_sort(out, output, sort)?;
    let result = scan(
        root,
        Filter::Content(query, criteria),
        hide_dotfiles,
        output,
        output.budget(sort),
        |path, name, fields| {
            let Some(number) = fields.line else {
                return Err(ErrorKind::InvalidData.into());
            };
            match output {
                Output::Desktop => record(out, path, name, fields.kind, fields.line),
                Output::Terminal => writeln!(out, "{}:{number}", label(path.as_os_str())),
                Output::Agent => {
                    matches.push(fields.with_metadata(json!({"path":path,"line":number}), sort));
                    Ok(())
                }
            }
        },
    )?;
    match output {
        Output::Desktop => writeln!(out, "S\t{}\t{}", result.skipped, u8::from(result.limited)),
        Output::Terminal => {
            report_terminal_summary(&result);
            Ok(())
        }
        Output::Agent => write_matches_json(out, matches, &result),
    }
}

pub(super) fn tagged(
    root: &Path,
    tag: Tag,
    hide_dotfiles: bool,
    output: Output,
    out: &mut impl Write,
) -> io::Result<()> {
    let mut matches = Vec::new();
    let budget = SearchBudget {
        duration: Some(Duration::from_secs(12)),
        ..output.budget(None)
    };
    let result = scan(
        root,
        Filter::Tag(tag),
        hide_dotfiles,
        output,
        budget,
        |path, name, fields| match output {
            Output::Desktop => record(out, path, name, fields.kind, fields.line),
            Output::Terminal => writeln!(out, "{}", label(path.as_os_str())),
            Output::Agent => {
                let kind = if fields.kind == 'd' { "directory" } else { "file" };
                matches.push(json!({"path":path,"kind":kind}));
                Ok(())
            }
        },
    )?;
    match output {
        Output::Desktop => writeln!(
            out,
            "S\t{}\t{}\t{}",
            result.skipped,
            u8::from(result.limited),
            u8::from(result.timed_out)
        ),
        Output::Terminal => {
            report_terminal_summary(&result);
            if result.timed_out {
                eprintln!("只顯示部分結果。標籤搜尋已達 12 秒上限。");
            }
            Ok(())
        }
        Output::Agent => write_matches_json(out, matches, &result),
    }
}

fn desktop_sort(out: &mut impl Write, output: Output, sort: Option<Sort>) -> io::Result<()> {
    if let (Output::Desktop, Some(sort)) = (output, sort) {
        let field = match sort.key {
            SortKey::Name | SortKey::Natural => "name",
            SortKey::Size => "size",
            SortKey::Allocated => "allocated",
            SortKey::Modified => "modified",
            SortKey::Kind => return Err(ErrorKind::InvalidInput.into()),
        };
        writeln!(out, "O\t{field}:{}", if sort.descending { "desc" } else { "asc" })?;
    }
    Ok(())
}

impl MatchFields {
    fn with_metadata(self, mut entry: serde_json::Value, sort: Option<Sort>) -> serde_json::Value {
        if let Some((uid, gid)) = self.ownership {
            entry["uid"] = uid.into();
            entry["gid"] = gid.into();
        }
        match sort.map(|sort| sort.key) {
            Some(SortKey::Allocated) => entry["allocated_bytes"] = json!(self.size),
            Some(SortKey::Size) => entry["size_bytes"] = json!(self.size),
            Some(SortKey::Modified) => {
                entry["modified_unix_seconds"] = json!(self.modified.map(|(seconds, _)| seconds));
                entry["modified_nanoseconds"] = json!(self.modified.map(|(_, nanos)| nanos));
            }
            _ => (),
        }
        entry
    }
}

fn write_matches_json(
    out: &mut impl Write,
    matches: Vec<serde_json::Value>,
    result: &Summary,
) -> io::Result<()> {
    serde_json::to_writer(
        out,
        &json!({
            "matches":matches,"skipped":result.skipped,
            "limited":result.limited,"timed_out":result.timed_out,
        }),
    )
    .map_err(io::Error::other)
}

fn report_terminal_summary(result: &Summary) {
    if result.limited || result.skipped > 0 {
        eprintln!(
            "略過或無法讀取 {} 項。{}",
            result.skipped,
            if result.limited {
                "結果已達 512 項上限。"
            } else {
                ""
            }
        );
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rank_uses_full_scope_and_keeps_ties_stable() -> io::Result<()> {
        let root = tempfile::Builder::new().prefix("aos-search-order-").tempdir()?;
        for index in 0..GUI_LIMIT + 4 {
            let file = File::create(root.path().join(format!("file-{index:04}")))?;
            file.set_len(index as u64 / 2)?;
        }
        fs::create_dir(root.path().join("file-folder"))?;
        let mut out = Vec::new();
        filtered(root.path(), OsStr::new("sort:size:desc"), true, Output::Agent, None, &mut out)?;
        let result: serde_json::Value = serde_json::from_slice(&out)?;
        let entries = result["matches"].as_array().unwrap();
        assert_eq!(entries.len(), AGENT_LIMIT);
        assert_eq!(result["limited"], true);
        assert_eq!(result["timed_out"], false);
        assert_eq!(entries[0]["path"], json!(root.path().join("file-0514")));
        assert_eq!(entries[1]["path"], json!(root.path().join("file-0515")));
        assert_eq!(entries[0]["size_bytes"], 257);
        out.clear();
        let sort = Sort::parse_search(OsStr::new("name:asc"));
        name(root.path(), OsStr::new("file-"), true, Output::Desktop, sort, &mut out)?;
        let wire = String::from_utf8(out).map_err(io::Error::other)?;
        assert!(wire.starts_with("O\tname:asc\n"));
        assert!(wire.lines().nth(1).unwrap().contains("\tfile-0000\t"));
        assert_eq!(wire.lines().filter(|line| line.starts_with("R\t")).count(), GUI_LIMIT);
        assert_eq!(wire.lines().last(), Some("S\t0\t1"));
        Ok(())
    }

    #[test]
    fn calendar_periods_stop_at_today_or_the_previous_boundary() -> io::Result<()> {
        for (day, token, from, to) in [
            ("2024-02-29", "thisquarter", "2024-01-01", "2024-02-29"),
            ("2024-04-01", "lastquarter", "2024-01-01", "2024-03-31"),
            ("2024-07-31", "thisquarter", "2024-07-01", "2024-07-31"),
            ("2024-12-31", "thisquarter", "2024-10-01", "2024-12-31"),
            ("2025-01-01", "lastquarter", "2024-10-01", "2024-12-31"),
            ("2024-02-29", "thisyear", "2024-01-01", "2024-02-29"),
            ("2025-01-01", "lastyear", "2024-01-01", "2024-12-31"),
            ("2024-03-31", "lastmonth", "2024-02-01", "2024-02-29"),
            ("2025-03-31", "lastmonth", "2025-02-01", "2025-02-28"),
            ("2025-01-01", "lastmonth", "2024-12-01", "2024-12-31"),
            ("2025-01-01", "thisweek", "2024-12-30", "2025-01-01"),
            ("2025-01-01", "thismonth", "2025-01-01", "2025-01-01"),
            ("2025-01-06", "thisweek", "2025-01-06", "2025-01-06"),
            ("2025-01-06", "lastweek", "2024-12-30", "2025-01-05"),
            ("2025-01-12", "thisweek", "2025-01-06", "2025-01-12"),
        ] {
            let bounds = calendar_days(token, parse_day(day)?)?;
            assert_eq!((bounds.low, bounds.high), (Some(parse_day(from)?), Some(parse_day(to)?)));
        }
        for bad in ["lastquarter..today", "lastyear..", "thisyears", "lastmonth..today", "thisweeks", "lastweekd", "lastweek.."] {
            assert!(calendar_days(bad, parse_day("2025-01-01")?).is_err());
        }
        Ok(())
    }

    #[test]
    fn relative_dates_are_calendar_days_including_today() -> io::Result<()> {
        let today = parse_day("2024-03-01")?;
        let yesterday = parse_day("2024-02-29")?;
        assert!(calendar_days("<today", today)?.contains(yesterday));
        assert!(!calendar_days("<today", today)?.contains(today));
        assert!(calendar_days(">yesterday", today)?.contains(today));
        assert!(!calendar_days(">last7d", today)?.contains(today));
        assert!(calendar_days("<=last7d", today)?.contains(today));
        assert!(!calendar_days("<last7d", today)?.contains(yesterday));
        assert!(calendar_days(">=last7d", today)?.contains(yesterday));
        let week = calendar_days("last7d", today)?;
        assert!(week.contains(parse_day("2024-02-24")?) && week.contains(today));
        assert!(!week.contains(parse_day("2024-02-23")?) && !week.contains(parse_day("2024-03-02")?));
        assert!(calendar_days("yesterday", today)?.contains(yesterday));
        assert!(!calendar_days("today", today)?.contains(yesterday));
        assert!(calendar_days("yesterday..today", today)?.contains(yesterday));
        assert!(calendar_days("..yesterday", today)?.contains(parse_day("2023-01-01")?));
        assert!(!calendar_days("last1d", today)?.contains(yesterday));
        assert!(calendar_days("last1d", yesterday)?.contains(yesterday));
        assert!(calendar_days("last30d", parse_day("2025-01-01")?)?.contains(parse_day("2024-12-03")?));
        for bad in ["last0d","last+2d","last36501d","lastd","last7d..today","today..yesterday"] {
            assert!(calendar_days(bad,today).is_err(),"{bad}");
        }
        for parse in [Criteria::parse, Criteria::for_content] {
            assert!(parse(OsStr::new("ext:txt MODIFIED:Last7D"))?.modified.unwrap().contains(Local::now().date_naive()));
        }
        Ok(())
    }

    #[test]
    fn directory_filters_follow_subtrees_and_restore_the_parent_scope() -> io::Result<()> {
        let root = tempfile::Builder::new().prefix("aos-dir-filter-").tempdir()?;
        let data = root.path();
        for dir in ["A/SRC/nested", "A/src-old", "A/SRC/build", "B/舊 資料", "build/src", "C/src"] {
            fs::create_dir_all(data.join(dir))?;
            fs::write(data.join(dir).join("hit.txt"), "header\nmarker")?;
        }
        fs::write(data.join("hit.txt"), "marker")?;
        std::os::unix::fs::symlink("A/src-old", data.join("src"))?;
        let query = OsStr::new(r#"dir:src dir:"舊 資料" -dir:BUILD ext:txt"#);
        let mut output = Vec::new();
        filtered(data, query, false, Output::Agent, None, &mut output)?;
        let names: serde_json::Value = serde_json::from_slice(&output)?;
        let criteria = Criteria::for_content(query)?;
        let (mode, _) = content_options(&[])?;
        let text = TextQuery::compile(OsStr::new("marker"), mode)?;
        output.clear();
        content(data, &text, Some(&criteria), false, Output::Agent, None, &mut output)?;
        let hits: serde_json::Value = serde_json::from_slice(&output)?;
        let base = data.canonicalize()?;
        for report in [&names, &hits] {
            let mut paths = report["matches"].as_array().unwrap().iter().map(|row| {
                Path::new(row["path"].as_str().unwrap()).strip_prefix(&base).unwrap()
            }).collect::<Vec<_>>();
            paths.sort();
            assert_eq!(paths, ["A/SRC/nested/hit.txt", "B/舊 資料/hit.txt", "C/src/hit.txt"].map(Path::new));
        }
        assert!(hits["matches"].as_array().unwrap().iter().all(|row| row["line"] == 2));
        for invalid in ["dir:", "dir:.", "dir:..", "dir:a/b", "dir:\"broken", "dir:\"\""] {
            assert!(Criteria::parse(OsStr::new(invalid)).is_err());
        }
        Ok(())
    }

    #[test]
    fn filename_globs_are_anchored_and_shared_by_content_search() -> io::Result<()> {
        for parse in [Criteria::parse, Criteria::for_content] {
            let criteria = parse(OsStr::new(r#"glob:"季報 ?.pdf" glob:[a]+*.txt -glob:"季報 舊*" -glob:*old*"#))?;
            for name in ["季報 🌏.PDF", "[A]+.TXT", "[a]+新.txt"] {
                assert!(criteria.matches(OsStr::new(name), 'f'), "{name}");
            }
            for name in ["季報 舊.pdf", "季報 12.pdf", "季報 .pdf", "a.txt", "[a]+Old.txt", "x[a]+.txt", "[a]+.txt~"] {
                assert!(!criteria.matches(OsStr::new(name), 'f'), "{name}");
            }
            for invalid in ["glob:", "-glob:", "glob:a/b", "glob:\"\"", "glob:\"no", "-glob:\"a\"b"] {
                assert!(parse(OsStr::new(invalid)).is_err(), "{invalid}");
            }
        }
        Ok(())
    }

    #[test]
    fn criteria_match_size_and_local_date_ranges_with_inclusive_edges() -> io::Result<()> {
        use chrono::TimeZone;
        use std::fs::FileTimes;

        let root = tempfile::Builder::new().prefix("aos-metadata-").tempdir()?;
        let year = 2026;
        for (name, size, month, day, hour) in [
            ("previous.pdf", 1536, 11, 30, 23),
            ("first.pdf", 1536, 12, 1, 0),
            ("last.pdf", 2048, 12, 8, 23),
            ("next.pdf", 1536, 12, 9, 0),
            ("oversized.pdf", 2049, 12, 5, 12),
            ("empty.pdf", 0, 12, 5, 12),
            ("different.txt", 1536, 12, 1, 0),
            (".hidden.pdf", 1536, 12, 1, 0),
        ] {
            let path = root.path().join(name);
            let file = File::create(path)?;
            file.set_len(size)?;
            let time = Local.with_ymd_and_hms(year, month, day, hour, 0, 0)
                .earliest().expect("選定日期的本地時間應存在");
            let access = time.checked_add_days(Days::new(1)).unwrap();
            file.set_times(FileTimes::new().set_modified(time.into()).set_accessed(access.into()))?;
        }
        fs::create_dir(root.path().join("folder.pdf"))?;
        std::os::unix::fs::symlink("first.pdf", root.path().join("alias.pdf"))?;
        let mut out = Vec::new();
        for (query, expected) in [
            ("scope:volume ext:pdf size:1.5KiB..2KiB modified:2026-12-01..2026-12-08", vec!["first.pdf", "last.pdf"]),
            ("kind:file ext:pdf accessed:<2026-12-02", vec!["previous.pdf"]),
            ("kind:file ext:pdf modified:<=2026-12-01 accessed:>2026-12-01", vec!["first.pdf"]),
            ("kind:file ext:pdf accessed:=2026-12-09", vec!["last.pdf"]),
            ("ext:pdf size:<1.5KiB", vec!["empty.pdf"]),
            ("ext:pdf size:<=0", vec!["empty.pdf"]),
            ("ext:pdf size:>2KiB", vec!["oversized.pdf"]),
            ("ext:pdf size:>=2KiB", vec!["last.pdf", "oversized.pdf"]),
            ("ext:pdf size:=2KiB", vec!["last.pdf"]),
            ("ext:pdf size:..0", vec!["empty.pdf"]),
            ("ext:pdf size:1.5KiB modified:2026-12-01", vec!["first.pdf"]),
            ("ext:pdf size:2KiB.. modified:..2026-12-08", vec!["last.pdf", "oversized.pdf"]),
        ] {
            out.clear();
            filtered(root.path(), OsStr::new(query), false, Output::Agent, None, &mut out)?;
            let report: serde_json::Value = serde_json::from_slice(&out)?;
            let mut names: Vec<_> = report["matches"].as_array().unwrap().iter().map(|entry| {
                Path::new(entry["path"].as_str().unwrap()).file_name().unwrap().to_str().unwrap()
            }).collect();
            names.sort_unstable();
            assert_eq!(names, expected, "{query}");
            assert_eq!(report["skipped"], 0);
        }
        assert_eq!(size_bounds("0.0000000000009094947017729282379150390625tib")?.low, Some(1));
        for invalid in [
            "created:today created:today", "created:", "created:>today..", "created:2026-02-29",
            "accessed:today accessed:today", "accessed:", "modified:>today..", "accessed:==today",
            "size:<0", "size:>18446744073709551615", "size:>=", "size:=>2", "size:>=1..3", "size:==1",
            "size:", "size:..", "size:0.5B", "size:15XB", "size:18446744073709551616B",
            "size:2MiB..1MiB", "size:2B size:4B", "kind:folder size:1B..", "kind:link size:1B",
            "modified:2026-02-29", "modified:2026-2-01", "modified:..", "modified:2026-12-31..2026-12-01",
            "modified:2024-02-29 modified:2026-12-01",
        ] {
            assert!(Criteria::parse(OsStr::new(invalid)).is_err(), "{invalid}");
        }
        Ok(())
    }

    #[test]
    fn criteria_depth_limits_results_without_following_symlinks() -> io::Result<()> {
        let root = tempfile::Builder::new().prefix("aos-depth-").tempdir()?;
        let top = root.path().join("top.pdf");
        let nested = root.path().join("nested");
        fs::create_dir_all(nested.join("one-more"))?;
        fs::write(&top, "")?;
        fs::write(nested.join("next.pdf"), "")?;
        fs::write(nested.join("one-more/last.pdf"), "")?;
        std::os::unix::fs::symlink(&top, root.path().join("alias.pdf"))?;

        let mut out = Vec::new();
        for (query, count) in [
            ("-dir:NESTED ext:pdf kind:file", 1),
            ("-dir:one-more depth:3 kind:file", 2),
            ("-dir:nested kind:folder", 0),
            ("depth:1 ext:pdf kind:file", 1),
            ("scope:volume depth:2 kind:file ext:pdf", 2),
            ("scope:volume kind:file ext:pdf", 3),
            ("scope:volume kind:link", 1),
        ] {
            out.clear();
            filtered(
                root.path(),
                OsStr::new(query),
                true,
                Output::Agent,
                None,
                &mut out,
            )?;
            let report: serde_json::Value = serde_json::from_slice(&out)?;
            assert_eq!(
                report["matches"].as_array().map(Vec::len),
                Some(count),
                "{query}"
            );
            assert_eq!(report["skipped"], 0);
            assert_eq!(report["limited"], false);
        }
        for query in [
            "-dir:", "-dir:.", "-dir:..", "-dir:one/two", "-dir:\"\"", "-dir:\"x", "-dir:\"x\"y",
            "depth:0",
            "depth:-2",
            "depth:2 depth:1",
            "scope:all",
            "scope:volume scope:volume",
        ] {
            assert!(Criteria::parse(OsStr::new(query)).is_err(), "{query}");
        }
        Ok(())
    }

    #[test]
    #[ignore = "需要以 AOS_SCOPE_FIXTURE 指定包含普通項目、bind 掛載目錄及檔案的目錄"]
    fn scope_excludes_same_device_bind_mounts_with_both_kernel_checks() -> io::Result<()> {
        let fixture = std::env::var_os("AOS_SCOPE_FIXTURE").ok_or(ErrorKind::InvalidInput)?;
        let path = Path::new(&fixture);
        let root = openat(CWD, path, DIRECTORY, Mode::empty())?;
        let id = mount_id(&root)?;
        for name in [c"bound-folder", c"bound.pdf"] {
            let item = openat(&root, name, MountScope::ENTRY, Mode::empty())?;
            assert_eq!(fstat(&item)?.st_dev, fstat(&root)?.st_dev);
            assert_ne!(mount_id(&item)?, id);
        }
        for scope in [
            MountScope::starting_at(root.as_fd())?,
            MountScope::Descriptor(id),
        ] {
            assert!(scope.entry(root.as_fd(), c"bound-folder")?.is_none());
            assert!(scope.entry(root.as_fd(), c"bound.pdf")?.is_none());
            assert!(scope.entry(root.as_fd(), c"local.pdf")?.is_some());
        }
        let mut out = Vec::new();
        filtered(
            path,
            OsStr::new("scope:volume ext:pdf"),
            true,
            Output::Agent,
            None,
            &mut out,
        )?;
        let report: serde_json::Value = serde_json::from_slice(&out)?;
        assert_eq!(
            report["matches"],
            json!([{"path":path.join("local.pdf"),"kind":"file"}])
        );
        assert_eq!(report["skipped"], 0);
        Ok(())
    }

    #[test]
    fn multiple_extensions_and_exclusions_share_search_rules() -> io::Result<()> {
        for parse in [Criteria::parse, Criteria::for_content] {
            let accept = parse(OsStr::new("ext:PDF ext:.docx ext:pdf ext:Ä 報告"))?;
            for name in ["報告.pdf", "報告.DOCX", "報告.ä", "報告.Ä"] {
                assert!(accept.matches(OsStr::new(name), 'f'));
            }
            for name in ["報告.pdf.bak", "報告", "資料.pdf", "報告.doc"] {
                assert!(!accept.matches(OsStr::new(name), 'f'));
            }
            let exclude = parse(OsStr::new("-ext:bak -ext:.tmp"))?;
            assert!(!exclude.matches(OsStr::new("筆記.BAK"), 'f'));
            assert!(!exclude.matches(OsStr::new("筆記.tmp"), 'l'));
            assert!(exclude.matches(OsStr::new("README"), 'f'));
            assert!(exclude.matches(OsStr::new("data.tmp.log"), 'f'));
            assert!(!exclude.matches(OsStr::new("資料"), 'd'));
            assert!(parse(OsStr::new("ext:a,b"))?.matches(OsStr::new("file.a,b"), 'f'));
            for invalid in ["ext:pdf -ext:.PDF", "-ext:TXT ext:txt", "-ext:", "-ext:../bak", "kind:folder -ext:bak"] {
                assert!(parse(OsStr::new(invalid)).is_err(), "{invalid}");
            }
        }
        Ok(())
    }

    #[test]
    fn criteria_limit_counts_matches_and_keeps_links_and_hidden_items_separate() -> io::Result<()> {
        let root = tempfile::Builder::new().prefix("aos-criteria-").tempdir()?;
        for number in 0..70 {
            fs::write(
                root.path().join(format!("Quarterly report {number}.txt")),
                "",
            )?;
        }
        let folder = root.path().join("Quarterly report folder.pdf");
        fs::create_dir(&folder)?;
        let document = folder.join("QUARTERLY report.PDF");
        fs::write(&document, "")?;
        fs::write(folder.join(".hidden quarterly report.pdf"), "")?;
        std::os::unix::fs::symlink(&document, root.path().join("quarterly report link.pdf"))?;
        let mut out = Vec::new();
        filtered(
            root.path(),
            OsStr::new("kind:file ext:.PDF Quarterly report"),
            true,
            Output::Agent,
            None,
            &mut out,
        )?;
        let report: serde_json::Value = serde_json::from_slice(&out)?;
        assert_eq!(report["matches"], json!([{"path":document,"kind":"file"}]));
        assert_eq!(report["limited"], false);
        for (query, kind) in [
            ("kind:folder", "directory"),
            ("ext:pdf kind:link", "symlink"),
        ] {
            out.clear();
            filtered(
                root.path(),
                OsStr::new(query),
                true,
                Output::Agent,
                None,
                &mut out,
            )?;
            let report: serde_json::Value = serde_json::from_slice(&out)?;
            assert_eq!(report["matches"].as_array().map(Vec::len), Some(1));
            assert_eq!(report["matches"][0]["kind"], kind);
        }
        for query in [
            "report",
            "kind:folder ext:pdf",
            "kind:file kind:link",
            "ext:",
            "ext:../pdf",
        ] {
            out.clear();
            filtered(
                root.path(),
                OsStr::new(query),
                true,
                Output::Desktop,
                None,
                &mut out,
            )?;
            assert_eq!(out, b"E\tsearch_criteria\n");
        }
        Ok(())
    }

    #[test]
    fn home_search_shares_a_visible_filename_budget_with_the_agent() -> io::Result<()> {
        let home = tempfile::Builder::new().prefix("aos-search-").tempdir()?;
        fs::create_dir(home.path().join("Work"))?;
        fs::create_dir(home.path().join(".private"))?;
        fs::write(home.path().join(".private/hidden-report.txt"), "")?;
        fs::write(home.path().join("memo.txt"), "report")?;
        let neighbor = tempfile::tempdir()?;
        fs::write(neighbor.path().join("outside-report.txt"), "")?;
        std::os::unix::fs::symlink(neighbor.path(), home.path().join("linked"))?;
        for index in 0..18 {
            fs::write(home.path().join(format!("Work/Report {index}.md")), "")?;
        }
        let query = OsStr::new("rEpOrT");
        let mut desktop = Vec::new();
        home_at(home.path(), query, Output::Desktop, &mut desktop)?;
        let desktop = String::from_utf8(desktop).unwrap();
        assert!(desktop.ends_with("S\t0\t1\t0\n"));
        assert_eq!(
            desktop.lines().filter(|row| row.starts_with("R\t")).count(),
            16
        );
        assert!(
            desktop
                .lines()
                .filter(|row| row.starts_with("R\t"))
                .all(|row| row.contains("Report "))
        );
        let mut agent = Vec::new();
        home_at(home.path(), query, Output::Agent, &mut agent)?;
        let agent: serde_json::Value = serde_json::from_slice(&agent)?;
        let matches = agent["matches"].as_array().unwrap();
        assert_eq!(matches.len(), 16);
        assert!(
            matches
                .iter()
                .all(|row| row["path"].as_str().unwrap().contains("/Work/Report "))
        );
        assert_eq!(agent["limited"], true);
        assert_eq!(agent["timed_out"], false);
        Ok(())
    }

    #[test]
    fn chunked_content_search_preserves_unicode_context_and_late_offsets() -> io::Result<()> {
        let long_line = "İ".repeat(11_001);
        let text = format!(
            "開頭\r\n{}\nΟΣ\nΣΟΣ\n{}CAFÉ ＡＢＣK\n\n最後一行",
            "かな 한글 文字\n".repeat(3000),
            long_line
        );
        let folded = text.to_lowercase();
        for query in ["ΟΣ", "σος", "ς", "σ", "café", "k", "i\u{307}", "最後", "missing"] {
            let normalized = normalized_query(OsStr::new(query), true)?;
            let expected = folded.find(&normalized).map(|offset| {
                let column = folded[..offset]
                    .rsplit_once('\n')
                    .map_or(offset, |(_, tail)| tail.len());
                (line_number(&folded, offset), column)
            });
            assert_eq!(
                folded_match(&text, &normalized).map(|hit| (hit.line, hit.column)),
                expected,
                "{query}"
            );
            let query = TextQuery::compile(OsStr::new(query), TextMode::Folded)?;
            assert_eq!(query.line(&text), expected.map(|hit| hit.0));
        }
        Ok(())
    }

    #[test]
    fn content_preview_starts_near_a_late_unicode_match() -> io::Result<()> {
        let home = tempfile::tempdir()?;
        let path = home.path().join("文件.txt");
        fs::write(&path, format!("開頭\r\n{}CAFÉ 結尾\r\n", "İ".repeat(5000)))?;
        let mut out = Vec::new();
        let query = TextQuery::compile(OsStr::new("café"), TextMode::Folded)?;
        preview(&path, &query, &mut out)?;
        let response = std::str::from_utf8(&out).unwrap();
        let (header, excerpt) = response.split_once('\n').unwrap();
        assert_eq!(header, "J\t2\t1");
        assert!(excerpt.find("CAFÉ 結尾").unwrap() < 96);
        assert!(!excerpt.contains("開頭"));

        out.clear();
        fs::write(&path, "此處已更改\n")?;
        preview(&path, &query, &mut out)?;
        assert_eq!(out, b"E\tmatch_gone\n");

        let link = home.path().join("捷徑.txt");
        std::os::unix::fs::symlink(path, &link)?;
        assert_eq!(
            preview(&link, &query, &mut out)
                .unwrap_err()
                .kind(),
            ErrorKind::Unsupported
        );
        Ok(())
    }

    #[test]
    fn content_search_reports_first_utf8_hit_without_binary_or_symlink_content() -> io::Result<()> {
        let home = tempfile::Builder::new()
            .prefix("content-search-")
            .tempdir()?;
        let external = tempfile::tempdir()?;
        fs::create_dir(home.path().join("子資料夾"))?;
        fs::write(
            home.path().join("子資料夾/筆記.txt"),
            "第一行\r\nCAFÉ 有內容\r\ncafé 再次出現",
        )?;
        fs::write(home.path().join("café-未命中.txt"), "不同文字")?;
        fs::write(home.path().join("binary"), b"caf\xc3\xa9\0")?;
        fs::write(home.path().join("invalid"), b"caf\xc3\xa9\n\xff")?;
        fs::write(home.path().join(".hidden"), "CAFÉ")?;
        File::create(home.path().join("large"))?.set_len((MAX_TEXT_BYTES + 1) as u64)?;
        fs::write(external.path().join("external.txt"), "CAFÉ")?;
        std::os::unix::fs::symlink(external.path(), home.path().join("外部資料夾"))?;
        std::os::unix::fs::symlink(
            external.path().join("external.txt"),
            home.path().join("外部檔案"),
        )?;

        let mut out = Vec::new();
        let query = TextQuery::compile(OsStr::new("café"), TextMode::Folded)?;
        content(
            home.path(),
            &query,
            None,
            true,
            Output::Agent,
            None,
            &mut out,
        )?;
        let reply: serde_json::Value = serde_json::from_slice(&out)?;
        assert_eq!(reply["matches"].as_array().unwrap().len(), 1);
        assert_eq!(reply["matches"][0]["line"], 2);
        assert_eq!(
            reply["matches"][0]["path"],
            json!(fs::canonicalize(home.path().join("子資料夾/筆記.txt"))?)
        );
        assert_eq!(reply["skipped"], 1);
        let json = std::str::from_utf8(&out).unwrap();
        assert!(!json.contains("有內容"));

        out.clear();
        content(
            home.path(),
            &query,
            None,
            true,
            Output::Desktop,
            None,
            &mut out,
        )?;
        let record = std::str::from_utf8(&out).unwrap();
        assert!(record.starts_with("C\t") && record.contains("\t2\t筆記.txt\t"));
        assert_eq!(record.lines().last(), Some("S\t1\t0"));
        Ok(())
    }

    #[test]
    fn content_filter_excludes_unrelated_files_before_reading_them() -> io::Result<()> {
        let root = tempfile::Builder::new().prefix("aos-filter-content-").tempdir()?;
        let directory = root.path();
        fs::write(directory.join("備份.LOG"), "開頭\nERROR 42\n")?;
        fs::write(directory.join("不同.txt"), "ERROR 42\n")?;
        fs::write(directory.join(".隱藏.log"), "ERROR 42\n")?;
        fs::write(directory.join("太小.log"), "ERROR 42")?;
        fs::create_dir(directory.join("子目錄"))?;
        fs::write(directory.join("子目錄/更深.log"), "開頭\nERROR 42\n")?;
        std::os::unix::fs::symlink("備份.LOG", directory.join("連結.log"))?;
        File::create(directory.join("過大.bin"))?.set_len((MAX_TEXT_BYTES + 1) as u64)?;
        let flags = ["--regex", "--filter", "ext:log depth:1 size:10B..", "--case-sensitive"].map(OsString::from);
        let (mode, criteria) = content_options(&flags)?;
        let query = TextQuery::compile(OsStr::new("^ERROR [0-9]+"), mode)?;
        let mut out = Vec::new();
        content(directory, &query, criteria.as_ref(), true, Output::Agent, None, &mut out)?;
        let response: serde_json::Value = serde_json::from_slice(&out)?;
        assert_eq!(response["matches"], json!([{ "path": directory.canonicalize()?.join("備份.LOG"), "line":2 }]));
        assert_eq!(response["skipped"], 0);
        assert!(content_options(&["--filter", "kind:link"].map(OsString::from)).is_err());
        assert!(content_options(&["--filter", "ext:log", "--filter", "ext:txt"].map(OsString::from)).is_err());
        Ok(())
    }

    #[test]
    fn content_options_match_the_same_lines_in_search_preview_and_editor() -> io::Result<()> {
        let folder = tempfile::Builder::new().prefix("search-pattern-").tempdir()?;
        let root = folder.path().canonicalize()?;
        let path = root.join("筆記.txt");
        fs::write(&path, "\u{feff}CAFÉ 123\r\ncafé 456\r\n")?;
        for (pattern, mode, expected) in [
            ("café", TextMode::Folded, 1),
            ("café", TextMode::Exact, 2),
            ("café", TextMode::Word, 1),
            ("café", TextMode::WordExact, 2),
            ("^café [0-9]{3}$", TextMode::Regex, 1),
            ("^café [0-9]{3}$", TextMode::RegexExact, 2),
        ] {
            let query = TextQuery::compile(OsStr::new(pattern),mode)?;
            let mut stdout = Vec::new();
            content(&root,&query,None,true,Output::Agent, None, &mut stdout)?;
            let reply: serde_json::Value = serde_json::from_slice(&stdout)?;
            assert_eq!(reply["matches"][0]["line"],expected);
            assert_eq!(reply["matches"][0]["path"],json!(path));
            assert!(!String::from_utf8_lossy(&stdout).contains("CAFÉ"));

            stdout.clear();
            preview(&path,&query,&mut stdout)?;
            assert!(String::from_utf8_lossy(&stdout).starts_with(&format!("J\t{expected}\t0\n")));

            stdout.clear();
            super::super::text_editor::read(&path,true,Some(&query),8192,&mut stdout)?;
            let response = String::from_utf8_lossy(&stdout);
            assert!(response.lines().next().unwrap().ends_with(&format!("\t{expected}")));
        }
        let multiline = TextQuery::compile(OsStr::new(r"CAFÉ 123\r?\ncafé"),TextMode::Regex)?;
        assert_eq!(multiline.line("CAFÉ 123\r\ncafé"),None);
        let Err(error) = TextQuery::compile(OsStr::new("["),TextMode::Regex) else { panic!("應拒絕無效的正規表示式"); };
        assert_eq!(error.kind(),ErrorKind::InvalidInput);
        Ok(())
    }

    #[test]
    fn whole_word_boundaries_and_options() -> io::Result<()> {
        let mode = TextMode::from_flags(&["--whole-word".into()])?;
        let term = TextQuery::compile(OsStr::new("error"), mode)?;
        assert_eq!(term.line("error_count errors 錯error error2 error\u{301}\r\n(ERROR)"),Some(2));
        let literal = TextQuery::compile(OsStr::new("C++"), TextMode::WordExact)?;
        assert_eq!(literal.line("c++ C++17 XC++\nC++!"), Some(2));
        for key in ["content-word", "content-word-case"] {
            assert_eq!(TextMode::from_key(OsStr::new(key)).unwrap().key(),key);
        }
        for other in ["--regex", "--whole-word"] {
            assert!(TextMode::from_flags(&[other.into(),"--whole-word".into()]).is_err());
        }
        Ok(())
    }

    #[test]
    fn search_walks_subfolders_with_case_matching_and_leaves_symlinks_as_results() -> io::Result<()>
    {
        let home = tempfile::tempdir()?;
        let external = tempfile::tempdir()?;
        fs::create_dir(home.path().join("目錄"))?;
        fs::write(home.path().join("目錄/甲-report.txt"), "one")?;
        fs::write(home.path().join("REPORT.txt"), "two")?;
        fs::write(external.path().join("REPORT-secret.txt"), "three")?;
        std::os::unix::fs::symlink(external.path(), home.path().join("Report-link"))?;
        let mut out = Vec::new();
        name(home.path(), OsStr::new("rEpOrT"), false, Output::Desktop, None, &mut out)?;
        let text = String::from_utf8(out).unwrap();
        assert_eq!(
            text.lines().filter(|line| line.starts_with("R\t")).count(),
            3
        );
        assert!(
            text.contains("甲-report.txt")
                && text.contains("目錄")
                && text.contains("REPORT.txt")
                && text.contains("Report-link")
        );
        assert!(!text.contains("secret"));
        Ok(())
    }

    #[test]
    fn gui_stream_reports_limit_after_delivering_its_rows() -> io::Result<()> {
        let home = tempfile::tempdir()?;
        for index in 0..=GUI_LIMIT {
            fs::write(home.path().join(format!("report-{index}")), "")?;
        }
        let mut out = Vec::new();
        name(home.path(), OsStr::new("report-"), false, Output::Desktop, None, &mut out)?;
        let text = String::from_utf8(out).unwrap();
        assert_eq!(
            text.lines().filter(|line| line.starts_with("R\t")).count(),
            GUI_LIMIT
        );
        assert_eq!(text.lines().last(), Some("S\t0\t1"));
        Ok(())
    }
}
