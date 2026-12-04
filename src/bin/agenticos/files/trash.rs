//! Linux 垃圾桶。檔案與原始位置分開保存，移入及還原皆用同磁碟更名。
use chrono::Local;
use rustix::{
    fs::{
        AtFlags, CWD, Dir, FileType, Mode, OFlags, RenameFlags, fstat, mkdirat, openat,
        renameat_with, statat, unlinkat,
    },
    io::Errno,
};
use sha2::{Digest, Sha256};
use std::{
    ffi::{OsStr, OsString},
    fs::{self, File},
    io::{self, ErrorKind, Read, Write},
    os::{
        fd::{AsFd, AsRawFd},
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

fn mount_id(fd: &impl AsRawFd) -> io::Result<u64> {
    fs::read_to_string(format!("/proc/self/fdinfo/{}", fd.as_raw_fd()))?
        .lines()
        .find_map(|line| line.strip_prefix("mnt_id:"))
        .and_then(|id| id.trim().parse().ok())
        .ok_or(ErrorKind::Unsupported.into())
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

    fn metadata(&self, name: &OsStr) -> io::Result<(PathBuf, String)> {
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
        let date = field("DeletionDate=")
            .filter(|date| chrono::NaiveDateTime::parse_from_str(date, "%Y-%m-%dT%H:%M:%S").is_ok())
            .unwrap_or("");
        Ok((original, date.to_owned()))
    }

    fn key(&self, name: &OsStr) -> String {
        let mut h = Sha256::new();
        h.update(self.location.as_os_str().as_bytes());
        h.update([0]);
        h.update(name.as_bytes());
        format!("{:x}", h.finalize())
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
    let mut items = Vec::new();
    for (index, directory) in trash.iter().enumerate() {
        for entry in Dir::read_from(&directory.files)? {
            let entry = entry?;
            let raw = entry.file_name().to_bytes();
            if matches!(raw, b"." | b"..") {
                continue;
            }
            let stored_name = OsString::from_vec(raw.to_vec());
            let key = directory.key(&stored_name);
            if only.is_some_and(|wanted| OsStr::new(&key) != wanted) {
                continue;
            }
            let (original, date) = directory
                .metadata(&stored_name)
                .map_or((None, String::new()), |(path, date)| (Some(path), date));
            let name = original
                .as_ref()
                .and_then(|path| path.file_name())
                .unwrap_or(&stored_name)
                .to_os_string();
            let kind = match entry.file_type() {
                FileType::Directory => 'd',
                FileType::RegularFile => 'f',
                FileType::Symlink => 'l',
                _ => 'o',
            };
            items.push(Item {
                name,
                key,
                original,
                date,
                kind,
                trash: index,
                stored_name,
            });
            if only.is_some() {
                return Ok(items);
            }
        }
    }
    Ok(items)
}

pub(super) fn list() -> io::Result<Vec<Item>> {
    let mut items = collect(&locations()?, None)?;
    items.sort_unstable_by(|a, b| {
        b.date
            .cmp(&a.date)
            .then_with(|| a.name.cmp(&b.name))
            .then_with(|| a.key.cmp(&b.key))
    });
    Ok(items)
}

pub(super) fn open_item(key: &OsStr) -> io::Result<(File, Option<PathBuf>, String)> {
    let trash = locations()?;
    let item = collect(&trash, Some(key))?
        .into_iter()
        .next()
        .ok_or(ErrorKind::NotFound)?;
    let file = openat(
        &trash[item.trash].files,
        &item.stored_name,
        OFlags::PATH | OFlags::NOFOLLOW | OFlags::CLOEXEC,
        Mode::empty(),
    )?;
    Ok((file.into(), item.original, item.date))
}

pub(super) fn restore(key: &OsStr) -> io::Result<()> {
    let trash = locations()?;
    let item = collect(&trash, Some(key))?
        .into_iter()
        .next()
        .ok_or(ErrorKind::NotFound)?;
    let directory = &trash[item.trash];
    let path = item.original.ok_or(ErrorKind::InvalidData)?;
    if trash.iter().any(|bin| path.starts_with(&bin.location)) {
        return Err(ErrorKind::InvalidInput.into());
    }
    let target = openat(
        CWD,
        path.parent().ok_or(ErrorKind::InvalidData)?,
        OFlags::PATH | OFlags::DIRECTORY | OFlags::CLOEXEC,
        Mode::empty(),
    )?;
    let filename = path.file_name().ok_or(ErrorKind::InvalidData)?;
    renameat_with(
        &directory.files,
        &item.stored_name,
        target,
        filename,
        RenameFlags::NOREPLACE,
    )?;
    let _ = unlinkat(
        &directory.info,
        Trash::metadata_name(&item.stored_name),
        AtFlags::empty(),
    );
    directory.files.sync_all()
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
}
