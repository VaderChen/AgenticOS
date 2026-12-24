//! 容量與重複檔案掃描共用的目錄存取。以描述元逐層核對掛載點，不跟隨子項連結。
#[cfg(target_os = "linux")]
pub(super) use crate::files::mount_scope::MountScope;
use rustix::fs::{self, FileType, Mode, OFlags, Stat};
use std::{
    ffi::CStr,
    io::{self, ErrorKind},
    os::fd::{BorrowedFd, OwnedFd},
    path::{Path, PathBuf},
};

#[cfg(target_os = "linux")]
pub(crate) use crate::monitor::process_location::hex_path;

#[cfg(not(target_os = "linux"))]
pub(crate) fn hex_path(path: &Path) -> String {
    use std::{fmt::Write, os::unix::ffi::OsStrExt};
    let mut result = String::with_capacity(path.as_os_str().len() * 2);
    for byte in path.as_os_str().as_bytes() {
        write!(result, "{byte:02x}").unwrap();
    }
    result
}

pub(super) const DIRECTORY: OFlags = OFlags::RDONLY
    .union(OFlags::DIRECTORY)
    .union(OFlags::CLOEXEC);
pub(super) const MAX_ENTRIES: u64 = 100_000;
pub(super) const MAX_DEPTH: usize = 64;

#[cfg(target_os = "linux")]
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

pub(super) enum Entry {
    Directory(OwnedFd),
    File(Stat),
    Other,
    Mount,
    #[cfg(target_vendor = "apple")]
    Offline,
}

#[cfg(target_os = "linux")]
pub(super) fn inspect(scope: MountScope, parent: BorrowedFd<'_>, name: &CStr) -> io::Result<Entry> {
    let Some(pinned) = scope.entry(parent, name)? else {
        return Ok(Entry::Mount);
    };
    let stat = fs::fstat(&pinned)?;
    if FileType::from_raw_mode(stat.st_mode) == FileType::Directory {
        return Ok(Entry::Directory(fs::openat(
            &pinned,
            c".",
            DIRECTORY,
            Mode::empty(),
        )?));
    }
    Ok(
        if FileType::from_raw_mode(stat.st_mode) == FileType::RegularFile {
            Entry::File(stat)
        } else {
            Entry::Other
        },
    )
}

#[cfg(not(target_os = "linux"))]
#[derive(Clone, Copy)]
pub(super) struct MountScope(fs::Dev);

#[cfg(not(target_os = "linux"))]
impl MountScope {
    pub(super) fn stat(self, parent: BorrowedFd<'_>, name: &CStr) -> io::Result<Stat> {
        let stat = fs::statat(parent, name, fs::AtFlags::SYMLINK_NOFOLLOW)?;
        if stat.st_dev != self.0 {
            return Err(ErrorKind::CrossesDevices.into());
        }
        Ok(stat)
    }

    // Darwin 沒有 O_PATH。逐層拒絕連結，開啟後再核對裝置和 inode。
    pub(super) fn open(
        self,
        parent: BorrowedFd<'_>,
        name: &CStr,
        stat: &Stat,
        flags: OFlags,
    ) -> io::Result<OwnedFd> {
        let fd = fs::openat(parent, name, flags | OFlags::NOFOLLOW, Mode::empty())?;
        let actual = fs::fstat(&fd)?;
        if (actual.st_dev, actual.st_ino) != (self.0, stat.st_ino) {
            return Err(ErrorKind::StaleNetworkFileHandle.into());
        }
        Ok(fd)
    }
}

#[cfg(target_vendor = "apple")]
pub(crate) fn offline(stat: &Stat) -> bool {
    // Darwin sys/stat.h 的 SF_DATALESS。避免為了掃描而下載僅在雲端的項目。
    stat.st_flags & 0x4000_0000 != 0
}

#[cfg(not(target_os = "linux"))]
pub(super) fn inspect(scope: MountScope, parent: BorrowedFd<'_>, name: &CStr) -> io::Result<Entry> {
    let stat = match scope.stat(parent, name) {
        Err(err) if err.kind() == ErrorKind::CrossesDevices => return Ok(Entry::Mount),
        other => other?,
    };
    #[cfg(target_vendor = "apple")]
    if offline(&stat) {
        return Ok(Entry::Offline);
    }
    if FileType::from_raw_mode(stat.st_mode) == FileType::Directory {
        return scope
            .open(parent, name, &stat, DIRECTORY)
            .map(Entry::Directory);
    }
    Ok(
        if FileType::from_raw_mode(stat.st_mode) == FileType::RegularFile {
            Entry::File(stat)
        } else {
            Entry::Other
        },
    )
}

pub(super) struct Identity {
    pub(super) path: PathBuf,
    device: fs::Dev,
    inode: u64,
}

impl Identity {
    pub(super) fn verify(&self) -> io::Result<()> {
        let current =
            fs::statat(fs::CWD, &self.path, fs::AtFlags::SYMLINK_NOFOLLOW).map_err(|error| {
                if matches!(error, rustix::io::Errno::NOENT | rustix::io::Errno::NOTDIR) {
                    io::Error::from(ErrorKind::StaleNetworkFileHandle)
                } else {
                    error.into()
                }
            })?;
        if (current.st_dev, current.st_ino) != (self.device, self.inode) {
            return Err(ErrorKind::StaleNetworkFileHandle.into());
        }
        Ok(())
    }
}

pub(super) fn open_root(
    path: &Path,
    expected: Option<(fs::Dev, u64)>,
) -> io::Result<(OwnedFd, MountScope, Identity)> {
    #[cfg(target_os = "linux")]
    use std::os::fd::AsFd;
    let path: PathBuf = path.components().collect();
    let root = fs::open(&path, DIRECTORY | OFlags::NOFOLLOW, Mode::empty())?;
    let identity = fs::fstat(&root)?;
    if expected.is_some_and(|id| id != (identity.st_dev, identity.st_ino)) {
        return Err(ErrorKind::StaleNetworkFileHandle.into());
    }
    #[cfg(target_os = "linux")]
    if excluded_filesystem(root.as_fd())? {
        return Err(ErrorKind::InvalidInput.into());
    }
    #[cfg(target_vendor = "apple")]
    if offline(&identity) {
        return Err(io::Error::new(ErrorKind::InvalidInput, "請先下載此資料夾"));
    }
    #[cfg(not(target_os = "linux"))]
    let scope = MountScope(identity.st_dev);
    #[cfg(target_os = "linux")]
    let scope = MountScope::starting_at(root.as_fd())?;
    Ok((
        root,
        scope,
        Identity {
            path,
            device: identity.st_dev,
            inode: identity.st_ino,
        },
    ))
}
