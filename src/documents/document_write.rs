//! 以一般桌面帳號檢查來源檔版本、權限，並在同一資料夾原子換檔。
use crate::files::file_checksum::revision_token;
use rustix::fs::{self as fd, FlockOperation, XattrFlags};
use std::{
    ffi::OsStr,
    fs::{self, File, Metadata, OpenOptions},
    io::{self, ErrorKind},
    os::unix::{
        ffi::OsStrExt,
        fs::{MetadataExt, OpenOptionsExt, PermissionsExt},
        io::AsRawFd,
    },
    path::Path,
};
use tempfile::NamedTempFile;

/// 鎖定預期版本的可寫一般檔案，讓使用同一介面的編輯器依序發佈。
pub fn lock_original(path: &Path, expected: &str) -> io::Result<File> {
    let file = OpenOptions::new()
        .read(true)
        .write(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK | libc::O_NOCTTY)
        .open(path)?;
    fd::flock(&file, FlockOperation::NonBlockingLockExclusive)?;
    let meta = file.metadata()?;
    if !meta.is_file()
        || meta.nlink() != 1
        || meta.uid() != unsafe { libc::geteuid() }
        || meta.mode() & 0o7000 != 0
    {
        return Err(ErrorKind::PermissionDenied.into());
    }
    if revision_token(&meta) != expected || revision_token(&fs::symlink_metadata(path)?) != expected
    {
        return Err(ErrorKind::StaleNetworkFileHandle.into());
    }
    Ok(file)
}

fn preserve_attributes(source: &File, target: &File, meta: &Metadata) -> io::Result<()> {
    if target.metadata()?.gid() != meta.gid() {
        let changed = unsafe { libc::fchown(target.as_raw_fd(), u32::MAX, meta.gid()) };
        if changed != 0 {
            return Err(io::Error::last_os_error());
        }
    }
    target.set_permissions(fs::Permissions::from_mode(meta.mode() & 0o777))?;
    let capacity = match fd::flistxattr_query(source) {
        Ok(capacity) => capacity,
        Err(rustix::io::Errno::NOTSUP) => 0,
        Err(error) => return Err(error.into()),
    };
    if capacity > 0 {
        let mut names = vec![0; capacity];
        let count = fd::flistxattr(source, names.as_mut_slice())?;
        for name in names[..count]
            .split(|&byte| byte == 0)
            .filter(|name| !name.is_empty())
        {
            let name = OsStr::from_bytes(name);
            let mut value = vec![0; fd::fgetxattr_query(source, name)?];
            let length = fd::fgetxattr(source, name, value.as_mut_slice())?;
            fd::fsetxattr(target, name, &value[..length], XattrFlags::empty())?;
        }
    }
    Ok(())
}

/// 儲存前再核對路徑和來源，協作寫入方應一直持有 lock_original 的鎖。
pub fn persist_update(
    path: &Path,
    parent: &File,
    original: &File,
    expected: &str,
    pending: NamedTempFile,
) -> io::Result<File> {
    let directory = format!("/proc/self/fd/{}", parent.as_raw_fd());
    let anchored = Path::new(&directory).join(path.file_name().ok_or(ErrorKind::InvalidInput)?);
    preserve_attributes(original, pending.as_file(), &original.metadata()?)?;
    pending.as_file().sync_all()?;
    if revision_token(&fs::symlink_metadata(&anchored)?) != expected
        || revision_token(&fs::symlink_metadata(path)?) != expected
    {
        return Err(ErrorKind::StaleNetworkFileHandle.into());
    }
    pending.persist(&anchored).map_err(|error| error.error)
}
