//! 跨掛載點移動以已提交的目的地為前提，再核對及清理來源。
use super::{FileId, Watch, copy_entry, copy_stage, fd_path, file_id, publish};
use agenticos::files::mount_scope::MountScope;
use rustix::{
    fs::{
        self, AtFlags, CWD, Dir, FileType, Mode, OFlags, RenameFlags, Stat, Timespec, Timestamps,
        XattrFlags,
    },
    io::Errno,
};
use std::{
    collections::HashMap,
    ffi::{CStr, CString, OsStr, OsString},
    fmt,
    fs::File,
    io::{self, ErrorKind},
    os::{
        fd::{AsFd, OwnedFd},
        unix::ffi::OsStrExt,
    },
    path::{Path, PathBuf},
};

const DIR: OFlags = OFlags::RDONLY
    .union(OFlags::DIRECTORY)
    .union(OFlags::NOFOLLOW)
    .union(OFlags::CLOEXEC);

pub(super) struct MoveCopy {
    scope: MountScope,
    links: HashMap<FileId, PathBuf>,
}

impl MoveCopy {
    pub(super) fn open(&self, parent: &OwnedFd, name: &CStr) -> io::Result<OwnedFd> {
        open(self.scope, parent, name)
    }

    pub(super) fn link(&mut self, stat: &Stat, path: &Path) -> io::Result<bool> {
        if stat.st_nlink < 2 {
            return Ok(false);
        }
        let id = file_id(stat);
        if let Some(first) = self.links.get(&id) {
            return match std::fs::hard_link(first, path) {
                Ok(()) => Ok(true),
                Err(error)
                    if matches!(error.raw_os_error(), Some(libc::EPERM | libc::EOPNOTSUPP)) =>
                {
                    Ok(false)
                }
                Err(error) => Err(error),
            };
        }
        self.links.insert(id, path.to_owned());
        Ok(false)
    }
}

fn open(scope: MountScope, parent: &impl AsFd, name: &CStr) -> io::Result<OwnedFd> {
    scope
        .entry(parent.as_fd(), name)?
        .ok_or(ErrorKind::CrossesDevices.into())
}

fn component(name: &OsStr) -> io::Result<CString> {
    CString::new(name.as_bytes()).map_err(|_| ErrorKind::InvalidInput.into())
}

#[derive(Clone, Copy, PartialEq, Eq)]
struct Stamp {
    id: FileId,
    mode: u32,
    size: i64,
    uid: u32,
    gid: u32,
    links: u64,
    modified: (i64, i64),
    changed: (i64, i64),
}

impl From<&Stat> for Stamp {
    fn from(stat: &Stat) -> Self {
        Self {
            id: file_id(stat),
            mode: stat.st_mode as u32,
            size: stat.st_size as i64,
            uid: stat.st_uid,
            gid: stat.st_gid,
            links: stat.st_nlink as u64,
            modified: (stat.st_mtime as i64, stat.st_mtime_nsec as i64),
            changed: (stat.st_ctime as i64, stat.st_ctime_nsec as i64),
        }
    }
}

impl Stamp {
    fn check(self, mut observed: Self, renamed: bool) -> io::Result<()> {
        if renamed {
            observed.changed = self.changed;
        }
        if self == observed {
            Ok(())
        } else {
            Err(Errno::STALE.into())
        }
    }

    fn read(entry: &impl AsFd) -> io::Result<Self> {
        Ok(Self::from(&fs::fstat(entry)?))
    }
}

pub(super) struct MoveEntry {
    stamp: Stamp,
    children: Vec<(OsString, Self)>,
}

impl MoveEntry {
    pub(super) fn record(
        source: &OwnedFd,
        original: &Stat,
        children: Vec<(OsString, Self)>,
    ) -> io::Result<Self> {
        let stamp = Stamp::from(original);
        stamp.check(Stamp::read(source)?, false)?;
        Ok(Self { stamp, children })
    }

    fn directory(&self) -> bool {
        FileType::from_raw_mode(self.stamp.mode) == FileType::Directory
    }

    fn verify(
        &self,
        entry: &OwnedFd,
        scope: MountScope,
        renamed: bool,
        watch: &mut Watch<'_>,
    ) -> io::Result<()> {
        super::emit(watch, super::Event::Checkpoint)?;
        self.stamp.check(Stamp::read(entry)?, renamed)?;
        if self.directory() {
            let mut count = 0;
            let directory = fs::openat(entry, ".", DIR, Mode::empty())?;
            for member in Dir::new(directory)? {
                if !matches!(member?.file_name().to_bytes(), b"." | b"..") {
                    count += 1;
                }
            }
            if count != self.children.len() {
                return Err(Errno::STALE.into());
            }
            for (name, child) in &self.children {
                let fd = open(scope, entry, &component(name)?)?;
                child.verify(&fd, scope, false, watch)?;
            }
            self.stamp.check(Stamp::read(entry)?, renamed)?;
        }
        Ok(())
    }

    fn remove(
        &self,
        parent: &OwnedFd,
        name: &CStr,
        scope: MountScope,
        renamed: bool,
        links: &mut HashMap<FileId, Stamp>,
    ) -> io::Result<()> {
        let entry = open(scope, parent, name)?;
        let previous = links.get(&self.stamp.id).copied().unwrap_or(self.stamp);
        previous.check(Stamp::read(&entry)?, renamed)?;
        if self.directory() {
            for (child_name, child) in &self.children {
                child.remove(&entry, &component(child_name)?, scope, false, links)?;
            }
            if previous.id != Stamp::read(&open(scope, parent, name)?)?.id {
                return Err(Errno::STALE.into());
            }
            fs::unlinkat(parent, name, AtFlags::REMOVEDIR)?;
        } else {
            fs::unlinkat(parent, name, AtFlags::empty())?;
            if previous.links > 1 {
                let observed = Stamp::read(&entry)?;
                let expected = Stamp {
                    links: previous.links - 1,
                    ..previous
                };
                expected.check(observed, true)?;
                links.insert(previous.id, observed);
            }
        }
        Ok(())
    }
}

fn times(stat: &Stat) -> Timestamps {
    Timestamps {
        last_access: Timespec {
            tv_sec: stat.st_atime as _,
            tv_nsec: stat.st_atime_nsec as _,
        },
        last_modification: Timespec {
            tv_sec: stat.st_mtime as _,
            tv_nsec: stat.st_mtime_nsec as _,
        },
    }
}

pub(super) fn finish_metadata(source: impl AsFd, target: &File, stat: &Stat) -> io::Result<()> {
    let source = source.as_fd();
    let capacity = match fs::flistxattr_query(source) {
        Ok(capacity) => capacity,
        Err(Errno::OPNOTSUPP) => 0,
        Err(error) => return Err(error.into()),
    };
    if capacity != 0 {
        let mut names = vec![0; capacity];
        let length = fs::flistxattr(source, names.as_mut_slice())?;
        for name in names[..length]
            .split(|byte| *byte == 0)
            .filter(|name| !name.is_empty())
        {
            let acl = matches!(
                name,
                b"system.posix_acl_access" | b"system.posix_acl_default"
            );
            if !acl && !name.starts_with(b"user.") {
                continue;
            }
            let name = OsStr::from_bytes(name);
            let mut value = vec![0; fs::fgetxattr_query(source, name)?];
            let length = fs::fgetxattr(source, name, value.as_mut_slice())?;
            match fs::fsetxattr(target, name, &value[..length], XattrFlags::empty()) {
                Ok(()) => (),
                Err(Errno::OPNOTSUPP) if !acl => (),
                Err(error) => return Err(error.into()),
            }
        }
    }
    let mode = Mode::from_raw_mode(stat.st_mode & 0o777);
    if let Err(error) = fs::fchmod(target, mode) {
        // FAT 類媒體的權限由掛載方式決定。
        let filesystem = fs::fstatfs(target)?.f_type as u64;
        if !matches!(filesystem, 0x4d44 | 0x2011bab0)
            || !matches!(error, Errno::PERM | Errno::OPNOTSUPP)
        {
            return Err(error.into());
        }
    }
    fs::futimens(target, &times(stat))?;
    target.sync_all()
}

pub(super) fn finish_file(source: &File, target: &File, stat: &Stat) -> io::Result<()> {
    if target.metadata()?.len() != stat.st_size as u64 {
        return Err(Errno::STALE.into());
    }
    finish_metadata(source, target, stat)
}

pub(super) fn finish_symlink(target: &Path, stat: &Stat) -> io::Result<()> {
    Ok(fs::utimensat(
        CWD,
        target,
        &times(stat),
        AtFlags::SYMLINK_NOFOLLOW,
    )?)
}

// 未公開的目錄可能已恢復成來源的唯讀權限。先讓私有暫存可清理，再由 TempDir 移除。
struct CopyStage<'a>(&'a OwnedFd);

impl Drop for CopyStage<'_> {
    fn drop(&mut self) {
        fn writable(scope: MountScope, fd: &OwnedFd) -> io::Result<()> {
            if FileType::from_raw_mode(fs::fstat(fd)?.st_mode) != FileType::Directory {
                return Ok(());
            }
            fs::chmod(fd_path(fd), Mode::from_raw_mode(0o700))?;
            let children = fs::openat(fd, ".", DIR, Mode::empty())?;
            for entry in Dir::new(children)? {
                let entry = entry?;
                if !matches!(entry.file_name().to_bytes(), b"." | b"..")
                    && let Some(child) = scope.entry(fd.as_fd(), entry.file_name())?
                {
                    writable(scope, &child)?;
                }
            }
            Ok(())
        }
        if let Ok(scope) = MountScope::starting_at(self.0.as_fd())
            && let Ok(Some(item)) = scope.entry(self.0.as_fd(), c"item")
        {
            let _ = writable(scope, &item);
        }
    }
}

#[derive(Debug)]
pub(super) struct PublishedMove {
    cause: io::Error,
    retained: Option<PathBuf>,
}

impl fmt::Display for PublishedMove {
    fn fmt(&self, format: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(format, "目的地已儲存，來源清理未能確認（{}）", self.cause)?;
        if let Some(directory) = &self.retained {
            write!(format, "，保留位置 {}", directory.display())?;
        }
        Ok(())
    }
}

impl std::error::Error for PublishedMove {}

pub(super) fn move_item(
    source: &Path,
    target: &OwnedFd,
    keep_both: bool,
    watch: &mut Watch<'_>,
) -> io::Result<()> {
    let (parent, name) = super::open_parent(source)?;
    let raw = source.as_os_str().as_bytes();
    let last = raw
        .rsplit(|byte| *byte == b'/')
        .find(|part| !part.is_empty());
    if !keep_both && last != Some(name.as_bytes()) {
        return Err(Errno::BUSY.into());
    }
    let name_c = component(name)?;
    let scope = MountScope::starting_at(parent.as_fd())?;
    let entry = open(scope, &parent, &name_c)?;
    let stat = fs::fstat(&entry)?;
    if !keep_both
        && raw.ends_with(b"/")
        && FileType::from_raw_mode(stat.st_mode) != FileType::Directory
    {
        return Err(Errno::NOTDIR.into());
    }
    super::require_unused_name(target, name, keep_both)?;
    let target_sync = File::from(fs::openat(target, ".", DIR, Mode::empty())?);
    let source_sync = File::from(fs::openat(&parent, ".", DIR, Mode::empty())?);
    if FileType::from_raw_mode(stat.st_mode) == FileType::Directory {
        super::reject_descendant(target, file_id(&stat))?;
    } else if FileType::from_raw_mode(stat.st_mode) == FileType::RegularFile {
        super::emit(watch, super::Event::RootSize(stat.st_size as u64))?;
    }
    let (stage, from) = copy_stage(target)?;
    let _cleanup = CopyStage(&from);
    let mut ancestors = vec![file_id(&fs::fstat(&from)?)];
    let mut movement = MoveCopy {
        scope,
        links: HashMap::new(),
    };
    let record = copy_entry(
        &entry,
        &stage.path().join("item"),
        &mut ancestors,
        watch,
        Some(&mut movement),
    )?
    .ok_or(ErrorKind::InvalidData)?;
    Stamp::from(&stat).check(Stamp::read(&entry)?, false)?;
    record.verify(&open(scope, &parent, &name_c)?, scope, false, watch)?;

    let holding = tempfile::Builder::new()
        .prefix(".agenticos-move-")
        .tempdir_in(fd_path(&parent))?;
    let custody = super::open_dir(holding.path())?;
    let restore_mode =
        if record.directory() && !Mode::from_raw_mode(stat.st_mode).contains(Mode::WUSR) {
            let directory = fs::openat(&from, c"item", DIR, Mode::empty())?;
            let mode = Mode::from_raw_mode(fs::fstat(&directory)?.st_mode & 0o777);
            // Linux 移動目錄到另一個上層時，需要修改目錄的上層連結。
            if mode.contains(Mode::WUSR) {
                None
            } else {
                fs::fchmod(&directory, mode | Mode::WUSR)?;
                Some((File::from(directory), mode))
            }
        } else {
            None
        };
    publish(&from, OsStr::new("item"), target, name, keep_both, watch)?;
    // 目的地的名稱及內容持久化後才處理來源。從這裡開始不再接受中途取消。
    let commit = || -> io::Result<()> {
        if let Some((directory, mode)) = restore_mode {
            fs::fchmod(&directory, mode)?;
            directory.sync_all()?;
        }
        target_sync.sync_all()?;
        record
            .stamp
            .check(Stamp::read(&open(scope, &parent, &name_c)?)?, false)?;
        // 先取消自動刪除，避免例外退出時誤清掉已搬進暫存的來源。
        let held = holding.keep();
        if let Err(error) =
            fs::renameat_with(&parent, &name_c, &custody, &name_c, RenameFlags::NOREPLACE)
        {
            let _ = std::fs::remove_dir(held);
            return Err(error.into());
        }
        let removal = (|| {
            record.verify(&open(scope, &custody, &name_c)?, scope, true, &mut None)?;
            record.remove(&custody, &name_c, scope, true, &mut HashMap::new())
        })();
        if let Err(cause) = removal {
            if fs::renameat_with(&custody, &name_c, &parent, &name_c, RenameFlags::NOREPLACE)
                .is_err()
            {
                let retained = std::fs::canonicalize(&held).ok();
                return Err(io::Error::other(PublishedMove { cause, retained }));
            }
            let _ = std::fs::remove_dir(held);
            return Err(cause);
        }
        std::fs::remove_dir(held)?;
        source_sync.sync_all()
    };
    commit().map_err(|cause| {
        if cause
            .get_ref()
            .is_some_and(|error| error.is::<PublishedMove>())
        {
            cause
        } else {
            io::Error::other(PublishedMove {
                cause,
                retained: None,
            })
        }
    })
}
