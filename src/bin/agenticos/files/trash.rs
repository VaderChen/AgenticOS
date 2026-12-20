//! Linux 垃圾桶。檔案與原始位置分開保存，移入及還原皆用同磁碟更名。
use super::transfer::{fd_path, mount_id, open_dir};
use super::search::{self, Bounds};
use chrono::{Local, NaiveDate};
use rustix::{
    fs::{
        AtFlags, CWD, Dir, FileType, FlockOperation, Mode, OFlags, RenameFlags, flock, fstat,
        mkdirat, openat, renameat_with, statat, unlinkat,
    },
    io::Errno,
};
use sha2::{Digest, Sha256};
use std::{
    collections::{HashMap, HashSet},
    ffi::{OsStr, OsString},
    fs::{self, File},
    io::{self, ErrorKind, Read, Write},
    os::{
        fd::{AsFd, OwnedFd},
        unix::ffi::{OsStrExt, OsStringExt},
    },
    path::{Component, Path, PathBuf},
};
use uuid::Uuid;

const DIRECTORY: OFlags = OFlags::RDONLY
    .union(OFlags::DIRECTORY)
    .union(OFlags::NOFOLLOW)
    .union(OFlags::CLOEXEC);

struct Trash {
    root: File,
    files: File,
    info: File,
    location: PathBuf,
    base: PathBuf,
    home: bool,
}

pub(super) struct Item {
    pub key: String,
    pub name: OsString,
    pub original: Option<PathBuf>,
    pub date: String,
    pub kind: char,
    trash: usize,
    stored_name: OsString,
    staged: bool,
}

fn private_dir(parent: impl AsFd, name: &OsStr, create: bool) -> io::Result<File> {
    let mode = Mode::RUSR | Mode::WUSR | Mode::XUSR;
    if create {
        match mkdirat(&parent, name, mode) {
            Ok(()) | Err(Errno::EXIST) => (),
            Err(error) => return Err(error.into()),
        }
    }
    let fd = openat(parent, name, DIRECTORY, Mode::empty())?;
    let stat = fstat(&fd)?;
    if stat.st_uid != unsafe { libc::geteuid() } || stat.st_mode & 0o077 != 0 {
        return Err(ErrorKind::PermissionDenied.into());
    }
    Ok(fd.into())
}

fn home_base() -> io::Result<PathBuf> {
    if let Some(dir) = std::env::var_os("XDG_DATA_HOME")
        .map(PathBuf::from)
        .filter(|dir| dir.is_absolute())
    {
        return Ok(dir);
    }
    let home = std::env::var_os("HOME")
        .map(PathBuf::from)
        .filter(|dir| dir.is_absolute())
        .ok_or(ErrorKind::NotFound)?;
    Ok(home.join(".local/share"))
}

fn mounts() -> io::Result<Vec<(u64, PathBuf)>> {
    let text = fs::read("/proc/self/mountinfo")?;
    Ok(text
        .split(|byte| *byte == b'\n')
        .filter_map(|line| {
            let mut fields = line.split(|byte| *byte == b' ');
            let id = std::str::from_utf8(fields.next()?).ok()?.parse().ok()?;
            let mut input = fields.nth(3)?;
            let mut path = Vec::new();
            while let Some((&byte, rest)) = input.split_first() {
                input = rest;
                if byte == b'\\' {
                    let digits = rest.get(..3)?;
                    let escaped = u8::from_str_radix(std::str::from_utf8(digits).ok()?, 8).ok()?;
                    path.push(escaped);
                    input = &rest[3..];
                } else {
                    path.push(byte);
                }
            }
            Some((id, PathBuf::from(OsString::from_vec(path))))
        })
        .collect())
}

fn mount_dir(id: u64, path: &Path) -> io::Result<File> {
    let root: File = openat(CWD, path, DIRECTORY, Mode::empty())?.into();
    if mount_id(&root)? != id {
        return Err(ErrorKind::NotFound.into());
    }
    Ok(root)
}

impl Trash {
    fn open(
        directory: &impl AsFd,
        name: &OsStr,
        base: &Path,
        location: PathBuf,
        home: bool,
        create: bool,
    ) -> io::Result<Self> {
        let root = private_dir(directory, name, create)?;
        Ok(Self {
            files: private_dir(&root, OsStr::new("files"), create)?,
            info: private_dir(&root, OsStr::new("info"), create)?,
            root,
            location,
            base: base.to_owned(),
            home,
        })
    }

    fn home(base: &Path, create: bool) -> io::Result<Self> {
        if create {
            fs::create_dir_all(base)?;
        }
        let base = fs::canonicalize(base)?;
        let directory = File::open(&base)?;
        Self::open(
            &directory,
            OsStr::new("Trash"),
            &base,
            base.join("Trash"),
            true,
            create,
        )
    }

    fn volume(root: &File, top: &Path, shared: bool, create: bool) -> io::Result<Self> {
        let uid = unsafe { libc::geteuid() };
        if shared {
            let directory: File = openat(root, ".Trash", DIRECTORY, Mode::empty())?.into();
            if fstat(&directory)?.st_mode & libc::S_ISVTX == 0 {
                return Err(ErrorKind::PermissionDenied.into());
            }
            let name = uid.to_string();
            Self::open(
                &directory,
                OsStr::new(&name),
                top,
                top.join(".Trash").join(&name),
                false,
                create,
            )
        } else {
            let name = format!(".Trash-{uid}");
            Self::open(root, OsStr::new(&name), top, top.join(&name), false, create)
        }
    }

    fn put(&self, source: &impl AsFd, name: &OsStr, original: &Path) -> io::Result<()> {
        let _lock = self.lock()?;
        if original.starts_with(&self.location) || self.location.starts_with(original) {
            return Err(ErrorKind::InvalidInput.into());
        }
        let path = if self.home {
            original
        } else {
            original
                .strip_prefix(&self.base)
                .map_err(|_| ErrorKind::InvalidInput)?
        };
        let stored = Uuid::new_v4().simple().to_string();
        let metadata = format!("{stored}.trashinfo");
        let flags = OFlags::WRONLY | OFlags::CREATE | OFlags::EXCL | OFlags::CLOEXEC;
        let mut info: File = openat(&self.info, &metadata, flags, Mode::RUSR | Mode::WUSR)?.into();
        let result = (|| -> io::Result<()> {
            writeln!(
                info,
                "[Trash Info]\nPath={}\nDeletionDate={}",
                escaped(path),
                Local::now().format("%Y-%m-%dT%H:%M:%S")
            )?;
            info.sync_all()?;
            self.info.sync_all()?;
            renameat_with(source, name, &self.files, &stored, RenameFlags::NOREPLACE)?;
            Ok(())
        })();
        if result.is_err() {
            let _ = unlinkat(&self.info, &metadata, AtFlags::empty());
            return result;
        }
        self.files.sync_all()
    }

    fn metadata_name(name: &OsStr) -> OsString {
        let mut path = name.to_os_string();
        path.push(".trashinfo");
        path
    }

    fn metadata(&self, name: &OsStr) -> io::Result<(PathBuf, String, Option<NaiveDate>)> {
        let mut text = String::new();
        let flags = OFlags::RDONLY | OFlags::NOFOLLOW | OFlags::NONBLOCK | OFlags::CLOEXEC;
        let file: File =
            openat(&self.info, Self::metadata_name(name), flags, Mode::empty())?.into();
        if !file.metadata()?.is_file() {
            return Err(ErrorKind::InvalidData.into());
        }
        file.take(16 * 1024).read_to_string(&mut text)?;
        let mut lines = text.lines();
        if lines.next() != Some("[Trash Info]") {
            return Err(ErrorKind::InvalidData.into());
        }
        let field = |prefix: &str| lines.clone().find_map(|line| line.strip_prefix(prefix));
        let path = unescape(field("Path=").ok_or(ErrorKind::InvalidData)?)?;
        if path.file_name().is_none()
            || path.components().any(|part| part == Component::ParentDir)
            || (!self.home && path.is_absolute())
        {
            return Err(ErrorKind::InvalidData.into());
        }
        let original = self.base.join(path);
        let raw = field("DeletionDate=").unwrap_or("");
        let day = chrono::NaiveDateTime::parse_from_str(raw, "%Y-%m-%dT%H:%M:%S")
            .ok().map(|stamp| stamp.date());
        let date = if day.is_some() { raw.to_owned() } else { String::new() };
        Ok((original, date, day))
    }

    fn key(&self, name: &OsStr, staged: bool) -> String {
        let mut h = Sha256::new();
        h.update(self.location.as_os_str().as_bytes());
        h.update([0]);
        h.update(name.as_bytes());
        if staged {
            h.update(b"\0erasing");
        }
        format!("{:x}", h.finalize())
    }

    fn lock(&self) -> io::Result<File> {
        let lock: File = openat(&self.root, ".", DIRECTORY, Mode::empty())?.into();
        flock(&lock, FlockOperation::LockExclusive)?;
        Ok(lock)
    }

    fn staging(&self, create: bool) -> io::Result<Option<File>> {
        match private_dir(&self.root, OsStr::new(".agenticos-erasing"), create) {
            Ok(dir) if mount_id(&dir)? == mount_id(&self.files)? => Ok(Some(dir)),
            Ok(_) => Err(ErrorKind::CrossesDevices.into()),
            Err(error) if !create && error.kind() == ErrorKind::NotFound => Ok(None),
            Err(error) => Err(error),
        }
    }

    fn active_entry(&self, name: &OsStr) -> io::Result<bool> {
        match statat(&self.files, name, AtFlags::SYMLINK_NOFOLLOW) {
            Ok(_) => Ok(true),
            Err(Errno::NOENT) => Ok(false),
            Err(error) => Err(error.into()),
        }
    }
}

fn escaped(path: &Path) -> String {
    use std::fmt::Write;
    let mut result = String::new();
    for &byte in path.as_os_str().as_bytes() {
        if byte.is_ascii_alphanumeric() || b"-._~/".contains(&byte) {
            result.push(byte.into());
        } else {
            let _ = write!(result, "%{byte:02X}");
        }
    }
    result
}

fn unescape(text: &str) -> io::Result<PathBuf> {
    let mut input = text.as_bytes();
    let mut result = Vec::new();
    while let Some((&byte, rest)) = input.split_first() {
        input = rest;
        let value = if byte == b'%' {
            let digits = rest.get(..2).ok_or(ErrorKind::InvalidData)?;
            input = &rest[2..];
            u8::from_str_radix(
                std::str::from_utf8(digits).map_err(|_| ErrorKind::InvalidData)?,
                16,
            )
            .map_err(|_| ErrorKind::InvalidData)?
        } else {
            byte
        };
        if value == 0 {
            return Err(ErrorKind::InvalidData.into());
        }
        result.push(value);
    }
    Ok(PathBuf::from(OsString::from_vec(result)))
}

pub(super) fn put(path: &Path) -> io::Result<()> {
    let name = path.file_name().ok_or(ErrorKind::InvalidInput)?;
    let parent = path
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .unwrap_or(Path::new("."));
    let parent = fs::canonicalize(parent)?;
    let source = openat(
        CWD,
        &parent,
        OFlags::PATH | OFlags::DIRECTORY | OFlags::CLOEXEC,
        Mode::empty(),
    )?;
    statat(&source, name, AtFlags::SYMLINK_NOFOLLOW)?;
    let original = parent.join(name);
    let home = home_base()?;
    if home.join("Trash").starts_with(&original) {
        return Err(ErrorKind::InvalidInput.into());
    }
    let id = mount_id(&source)?;
    let (_, top) = mounts()?
        .into_iter()
        .find(|(number, _)| *number == id)
        .ok_or(ErrorKind::Unsupported)?;
    let uid = unsafe { libc::geteuid() };
    for reserved in [top.join(".Trash"), top.join(format!(".Trash-{uid}"))] {
        if original.starts_with(&reserved) || reserved.starts_with(&original) {
            return Err(ErrorKind::InvalidInput.into());
        }
    }
    let home = Trash::home(&home, true)?;
    if mount_id(&home.files)? == id {
        match home.put(&source, name, &original) {
            Err(error) if error.kind() == ErrorKind::CrossesDevices => (),
            outcome => return outcome,
        }
    }
    let root = mount_dir(id, &top)?;
    Trash::volume(&root, &top, true, true)
        .or_else(|_| Trash::volume(&root, &top, false, true))?
        .put(&source, name, &original)
}

fn locations() -> io::Result<Vec<Trash>> {
    let mut trash = Vec::new();
    match Trash::home(&home_base()?, false) {
        Ok(home) => trash.push(home),
        Err(error) if error.kind() == ErrorKind::NotFound => (),
        Err(error) => return Err(error),
    }
    for (id, top) in mounts()? {
        let Ok(root) = mount_dir(id, &top) else {
            continue;
        };
        for shared in [true, false] {
            if let Ok(volume) = Trash::volume(&root, &top, shared, false) {
                trash.push(volume);
            }
        }
    }
    Ok(trash)
}

fn collect(trash: &[Trash], only: Option<&OsStr>) -> io::Result<Vec<Item>> {
    collect_matching(
        trash,
        |key| only.is_none_or(|wanted| key == wanted),
        if only.is_some() { 1 } else { usize::MAX },
        "",
    )
}

fn collect_matching(
    trash: &[Trash],
    matches: impl Fn(&OsStr) -> bool,
    limit: usize,
    query: &str,
) -> io::Result<Vec<Item>> {
    let mut items = Vec::new();
    visit_matching(trash, matches, query, |item| {
        items.push(item);
        items.len() != limit
    })?;
    Ok(items)
}

enum Deleted {
    Unknown,
    Period(Bounds<NaiveDate>),
}

#[derive(Default)]
struct Filter<'a> {
    kind: Option<char>,
    deleted: Option<Deleted>,
    text: &'a str,
}

impl<'a> Filter<'a> {
    // 僅辨識最前方的條件。其餘文字視為單一片段，保留路徑內的空白。
    fn parse(mut query: &'a str) -> io::Result<Self> {
        let mut filter = Self::default();
        loop {
            if let Some(text) = query.strip_prefix("text:") {
                if text.is_empty() {
                    return Err(ErrorKind::InvalidInput.into());
                }
                filter.text = text;
                break;
            }
            let (token, rest) = query.split_once(' ').unwrap_or((query, ""));
            if let Some(value) = token.strip_prefix("kind:") {
                if filter.kind.is_some() { return Err(ErrorKind::InvalidInput.into()); }
                filter.kind = Some(match value {
                    "file" => 'f',
                    "folder" => 'd',
                    "link" => 'l',
                    "other" => 'o',
                    _ => return Err(ErrorKind::InvalidInput.into()),
                });
            } else if let Some(value) = token.strip_prefix("deleted:") {
                if filter.deleted.is_some() { return Err(ErrorKind::InvalidInput.into()); }
                filter.deleted = Some(if value == "unknown" {
                    Deleted::Unknown
                } else {
                    Deleted::Period(search::calendar_days(value, Local::now().date_naive())?)
                });
            } else {
                filter.text = query;
                break;
            }
            query = rest.trim_start_matches(' ');
        }
        Ok(filter)
    }

    fn accepts_day(&self, day: Option<NaiveDate>) -> bool {
        match &self.deleted {
            None => true,
            Some(Deleted::Unknown) => day.is_none(),
            Some(Deleted::Period(bounds)) => day.is_some_and(|d| bounds.contains(d)),
        }
    }
}

fn visit_matching(
    trash: &[Trash],
    matches: impl Fn(&OsStr) -> bool,
    query: &str,
    mut visit: impl FnMut(Item) -> bool,
) -> io::Result<()> {
    let normalized = query.to_lowercase();
    let filter = Filter::parse(&normalized)
        .map_err(|_| io::Error::new(ErrorKind::InvalidInput, "垃圾桶日期或類型條件無效"))?;
    for (index, directory) in trash.iter().enumerate() {
        let staging = directory.staging(false).ok().flatten();
        for (stored, staged) in [(&directory.files, false)]
            .into_iter()
            .chain(staging.iter().map(|dir| (dir, true)))
        {
            for entry in Dir::read_from(stored)? {
                let entry = entry?;
                let raw = entry.file_name().to_bytes();
                if matches!(raw, b"." | b"..") {
                    continue;
                }
                let entry_type = match entry.file_type() {
                    // 部分檔案系統未在目錄項目提供類型，須查詢連結本身。
                    FileType::Unknown => match statat(stored, entry.file_name(), AtFlags::SYMLINK_NOFOLLOW) {
                        Ok(stat) => FileType::from_raw_mode(stat.st_mode),
                        Err(Errno::NOENT) => continue,
                        Err(error) => return Err(error.into()),
                    },
                    kind => kind,
                };
                let kind = match entry_type {
                    FileType::Directory => 'd',
                    FileType::RegularFile => 'f',
                    FileType::Symlink => 'l',
                    _ => 'o',
                };
                if filter.kind.is_some_and(|wanted| wanted != kind) {
                    continue;
                }
                let stored_name = OsString::from_vec(raw.to_vec());
                let key = directory.key(&stored_name, staged);
                if !matches(OsStr::new(&key)) {
                    continue;
                }
                let metadata = if staged && directory.active_entry(&stored_name)? {
                    Err(ErrorKind::AlreadyExists.into())
                } else {
                    directory.metadata(&stored_name)
                };
                let (original, date, day) = metadata
                    .map(|(path, date, day)| (Some(path), date, day)).unwrap_or_default();
                if !filter.accepts_day(day) {
                    continue;
                }
                let path = original.as_deref().map(Path::as_os_str).unwrap_or(&stored_name);
                if !search::matches(path, filter.text) {
                    continue;
                }
                let name = original.as_ref().and_then(|path| path.file_name()).unwrap_or(&stored_name);
                if !visit(Item {
                    name: name.to_os_string(),
                    key,
                    original,
                    date,
                    kind,
                    trash: index,
                    stored_name,
                    staged,
                }) {
                    return Ok(());
                }
            }
        }
    }
    Ok(())
}

fn display_order(a: &Item, b: &Item) -> std::cmp::Ordering {
    b.date.cmp(&a.date)
        .then_with(|| a.name.cmp(&b.name))
        .then_with(|| a.key.cmp(&b.key))
}

// 仍遍歷所有磁碟以取得正確總數。每累積兩倍所需筆數，便淘汰不會進入這一頁的項目。
pub(super) fn search_prefix(query: &str, keep: usize) -> io::Result<(Vec<Item>, usize)> {
    let mut items = Vec::new();
    let mut total = 0;
    let threshold = keep.saturating_mul(2);
    visit_matching(&locations()?, |_| true, query, |item| {
        total += 1;
        items.push(item);
        if items.len() >= threshold && items.len() > keep {
            items.select_nth_unstable_by(keep, display_order);
            items.truncate(keep);
        }
        true
    })?;
    items.sort_unstable_by(display_order);
    items.truncate(keep);
    Ok((items, total))
}

// 先以不透明識別碼定位範圍端點，只讀取兩筆中繼資料。第二次走訪才套用搜尋條件，
// 至多保留上限加一筆，排序後再核對兩端仍在結果內。超限時不傳回部分選取。
pub(super) fn selection(
    query: &str,
    excluded: &HashSet<&OsStr>,
    range: Option<(&OsStr, &OsStr)>,
) -> io::Result<Vec<Item>> {
    let trash = locations()?;
    let mut edges = Vec::new();
    if let Some((a, b)) = range {
        let count = if a == b { 1 } else { 2 };
        edges = collect_matching(&trash, |key| key == a || key == b, count, "")?;
        if edges.len() != count {
            return Err(ErrorKind::NotFound.into());
        }
        edges.sort_unstable_by(display_order);
    }
    let mut items = Vec::new();
    visit_matching(&trash, |key| !excluded.contains(key), query, |item| {
        if let (Some(first), Some(last)) = (edges.first(), edges.last()) {
            if display_order(&item, first).is_lt() || display_order(&item, last).is_gt() {
                return true;
            }
        }
        items.push(item);
        items.len() <= super::SELECTION_LIMIT
    })?;
    if items.len() <= super::SELECTION_LIMIT {
        items.sort_unstable_by(display_order);
        if let Some((a, b)) = range {
            let contains = |key: &OsStr| items.iter().any(|item| OsStr::new(&item.key) == key);
            if !contains(a) || !contains(b) {
                return Err(ErrorKind::NotFound.into());
            }
        }
    }
    Ok(items)
}

pub(super) fn open_item(key: &OsStr) -> io::Result<(File, Option<PathBuf>, String)> {
    let trash = locations()?;
    let item = collect(&trash, Some(key))?
        .into_iter()
        .next()
        .ok_or(ErrorKind::NotFound)?;
    let file = open_stored_item(&trash, &item)?;
    Ok((file, item.original, item.date))
}

pub(super) fn selected_metadata(
    keys: &[OsString],
) -> io::Result<impl Iterator<Item = io::Result<fs::Metadata>>> {
    let trash = locations()?;
    let keys: HashSet<_> = keys.iter().map(OsString::as_os_str).collect();
    let items = collect_matching(&trash, |key| keys.contains(key), keys.len(), "")?;
    Ok(items
        .into_iter()
        .map(move |item| open_stored_item(&trash, &item)?.metadata()))
}

fn open_stored_item(trash: &[Trash], item: &Item) -> io::Result<File> {
    let directory = &trash[item.trash];
    let staging = if item.staged {
        directory.staging(false)?
    } else {
        None
    };
    let storage = if item.staged {
        staging.as_ref().ok_or(ErrorKind::NotFound)?
    } else {
        &directory.files
    };
    let file = openat(
        storage,
        &item.stored_name,
        OFlags::PATH | OFlags::NOFOLLOW | OFlags::CLOEXEC,
        Mode::empty(),
    )?;
    Ok(file.into())
}

pub(super) fn restore(key: &OsStr) -> io::Result<()> {
    let trash = locations()?;
    let item = collect(&trash, Some(key))?
        .into_iter()
        .next()
        .ok_or(ErrorKind::NotFound)?;
    restore_item(&trash, item, None)
}

pub(super) fn restore_batch(
    keys: &[OsString],
    destination: Option<&Path>,
) -> io::Result<Vec<(usize, ErrorKind)>> {
    let trash = locations()?;
    let destination = destination.map(|path| open_restore_folder(&trash, path));
    let wanted: HashSet<_> = keys.iter().map(OsString::as_os_str).collect();
    let mut items: HashMap<_, _> =
        collect_matching(&trash, |key| wanted.contains(key), keys.len(), "")?
            .into_iter()
            .map(|item| (OsString::from(&item.key), item))
            .collect();
    let mut failures = Vec::new();
    for (index, key) in keys.iter().enumerate() {
        let result = items
            .remove(key)
            .ok_or_else(|| ErrorKind::NotFound.into())
            .and_then(|item| match destination.as_ref() {
                Some(Err(error)) => Err(error.kind().into()),
                Some(Ok(folder)) => restore_item(&trash, item, Some(folder)),
                None => restore_item(&trash, item, None),
            });
        if let Err(error) = result {
            failures.push((index, error.kind()));
        }
    }
    Ok(failures)
}

fn open_restore_folder(trash: &[Trash], path: &Path) -> io::Result<OwnedFd> {
    let folder = open_dir(path)?;
    let actual_path = fs::read_link(fd_path(&folder))?;
    if trash
        .iter()
        .any(|bin| actual_path.starts_with(&bin.location))
    {
        return Err(ErrorKind::InvalidInput.into());
    }
    Ok(folder)
}

fn restore_item(trash: &[Trash], item: Item, destination: Option<&OwnedFd>) -> io::Result<()> {
    let directory = &trash[item.trash];
    let _lock = directory.lock()?;
    let staging = if item.staged {
        directory.staging(false)?
    } else {
        None
    };
    let storage = if item.staged {
        staging.as_ref().ok_or(ErrorKind::NotFound)?
    } else {
        &directory.files
    };
    if item.staged && directory.active_entry(&item.stored_name)? {
        return Err(ErrorKind::AlreadyExists.into());
    }
    let original = directory
        .metadata(&item.stored_name)
        .ok()
        .map(|(path, _, _)| path);
    if original != item.original {
        return Err(ErrorKind::InvalidData.into());
    }
    let original_parent;
    let target = if let Some(folder) = destination {
        folder
    } else {
        let path = original.as_deref().ok_or(ErrorKind::InvalidData)?;
        if trash.iter().any(|bin| path.starts_with(&bin.location)) {
            return Err(ErrorKind::InvalidInput.into());
        }
        original_parent = open_restore_folder(trash, path.parent().ok_or(ErrorKind::InvalidData)?)?;
        &original_parent
    };
    renameat_with(
        storage,
        &item.stored_name,
        target,
        &item.name,
        RenameFlags::NOREPLACE,
    )?;
    let _ = unlinkat(
        &directory.info,
        Trash::metadata_name(&item.stored_name),
        AtFlags::empty(),
    );
    storage.sync_all()
}

#[derive(Default)]
pub(super) struct EmptyResult {
    pub removed: usize,
    pub errors: usize,
}

fn stored_names(dir: &File) -> io::Result<Vec<OsString>> {
    let mut names = Vec::new();
    for item in Dir::read_from(dir)? {
        let item = item?;
        let name = item.file_name().to_bytes();
        if !matches!(name, b"." | b"..") {
            names.push(OsString::from_vec(name.to_vec()));
        }
    }
    Ok(names)
}

fn remove_entry(parent: &File, name: &OsStr, mount: u64) -> io::Result<()> {
    match unlinkat(parent, name, AtFlags::empty()) {
        Ok(()) | Err(Errno::NOENT) => return Ok(()),
        Err(Errno::ISDIR) => (),
        Err(error) => return Err(error.into()),
    }
    let directory: File = openat(parent, name, DIRECTORY, Mode::empty())?.into();
    if mount_id(&directory)? != mount {
        return Err(ErrorKind::CrossesDevices.into());
    }
    for item in Dir::read_from(&directory)? {
        let item = item?;
        let name = item.file_name().to_bytes();
        if !matches!(name, b"." | b"..") {
            remove_entry(&directory, OsStr::from_bytes(name), mount)?;
        }
    }
    unlinkat(parent, name, AtFlags::REMOVEDIR)?;
    Ok(())
}

fn remove_metadata(parent: &File, name: &OsStr) -> io::Result<()> {
    match unlinkat(parent, name, AtFlags::empty()) {
        Ok(()) | Err(Errno::NOENT) => Ok(()),
        Err(error) => Err(error.into()),
    }
}

impl Trash {
    fn erase_claimed(
        &self,
        staging: &File,
        name: &OsStr,
        mount: u64,
        result: &mut EmptyResult,
    ) -> io::Result<()> {
        if let Err(error) = remove_entry(staging, name, mount) {
            // 讓尚存內容回到原本的垃圾桶。名稱被占用時仍可從清單看到暫存項目。
            let _ = renameat_with(staging, name, &self.files, name, RenameFlags::NOREPLACE);
            return Err(error);
        }
        result.removed += 1;
        if !self.active_entry(name)? {
            remove_metadata(&self.info, &Self::metadata_name(name))?;
        }
        Ok(())
    }

    fn empty(&self, result: &mut EmptyResult) -> io::Result<()> {
        let _lock = self.lock()?;
        let mount = mount_id(&self.files)?;
        if mount_id(&self.root)? != mount || mount_id(&self.info)? != mount {
            return Err(ErrorKind::CrossesDevices.into());
        }
        let names = stored_names(&self.files)?;
        let Some(staging) = self.staging(!names.is_empty())? else {
            return Ok(());
        };
        let pending = stored_names(&staging)?;
        if pending.is_empty() && names.is_empty() {
            return Ok(());
        }
        for name in pending {
            if self.erase_claimed(&staging, &name, mount, result).is_err() {
                result.errors += 1;
            }
        }
        for name in names {
            // 先搬離一般垃圾桶，避免其他檔案管理員在刪除內容時把目錄還原。
            match renameat_with(&self.files, &name, &staging, &name, RenameFlags::NOREPLACE) {
                Ok(()) => {
                    if self.erase_claimed(&staging, &name, mount, result).is_err() {
                        result.errors += 1;
                    }
                }
                Err(Errno::NOENT) => (),
                Err(_) => result.errors += 1,
            }
        }
        remove_metadata(&self.root, OsStr::new("directorysizes"))?;
        staging.sync_all()?;
        self.files.sync_all()?;
        self.info.sync_all()?;
        self.root.sync_all()
    }
}

pub(super) fn empty() -> io::Result<EmptyResult> {
    let mut result = EmptyResult::default();
    for bin in locations()? {
        if bin.empty(&mut result).is_err() {
            result.errors += 1;
        }
    }
    Ok(result)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn trash_info_round_trips_raw_name_and_keeps_same_names_separate() -> io::Result<()> {
        let work = tempfile::tempdir()?;
        let root = fs::canonicalize(work.path())?;
        let bin = Trash::home(&root.join("share"), true)?;
        let folder = File::open(&root)?;
        let name = OsStr::from_bytes(b"report %\n\xff");
        let original = root.join(name);
        for content in ["第一份", "第二份"] {
            fs::write(&original, content)?;
            bin.put(&folder, name, &original)?;
        }
        let rows = collect(std::slice::from_ref(&bin), None)?;
        assert_eq!(rows.len(), 2);
        assert_ne!(rows[0].key, rows[1].key);
        for row in rows {
            assert_eq!(row.original.as_deref(), Some(original.as_path()));
            assert_eq!(row.name, name);
            assert_eq!(row.date.len(), 19);
        }
        Ok(())
    }

    #[test]
    fn restore_to_uses_the_original_name_and_keeps_conflicts_in_trash() -> io::Result<()> {
        let work = tempfile::tempdir()?;
        let root = fs::canonicalize(work.path())?;
        let source = root.join("source");
        let destination = root.join("destination");
        fs::create_dir(&source)?;
        fs::create_dir(&destination)?;
        let bin = Trash::home(&root.join("share"), true)?;
        let bins = std::slice::from_ref(&bin);
        let name = OsStr::from_bytes(b"recovered \xff");
        let original = source.join(name);
        fs::write(&original, "原檔案")?;
        bin.put(&File::open(&source)?, name, &original)?;
        fs::remove_dir(&source)?;

        let target = destination.join(name);
        fs::write(&target, "同名檔案")?;
        let folder = open_restore_folder(bins, &destination)?;
        let row = collect(bins, None)?.pop().unwrap();
        assert_eq!(
            restore_item(bins, row, Some(&folder)).unwrap_err().kind(),
            ErrorKind::AlreadyExists
        );
        assert_eq!(fs::read_to_string(&target)?, "同名檔案");
        fs::remove_file(&target)?;
        let row = collect(bins, None)?.pop().unwrap();
        restore_item(bins, row, Some(&folder))?;
        assert!(collect(bins, None)?.is_empty());
        assert_eq!(fs::read_to_string(&target)?, "原檔案");

        let unsafe_folder = root.join("trash-alias");
        std::os::unix::fs::symlink(&bin.location, &unsafe_folder)?;
        assert_eq!(
            open_restore_folder(bins, &unsafe_folder)
                .unwrap_err()
                .kind(),
            ErrorKind::InvalidInput
        );
        Ok(())
    }
}
