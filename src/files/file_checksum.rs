//! 提供桌面與 Agent 共用的唯讀檔案校驗。
use sha2::{Digest, Sha256};
use std::{
    fs::{self, File, Metadata, OpenOptions},
    io::{self, ErrorKind, Read},
    os::unix::fs::{MetadataExt, OpenOptionsExt},
    path::Path,
};

fn identity(meta: &Metadata) -> (u64, u64) {
    (meta.dev(), meta.ino())
}

fn revision(meta: &Metadata) -> (u64, i64, i64, i64, i64) {
    (
        meta.len(),
        meta.mtime(),
        meta.mtime_nsec(),
        meta.ctime(),
        meta.ctime_nsec(),
    )
}

pub(crate) fn same_revision(before: &Metadata, after: &Metadata) -> bool {
    identity(before) == identity(after) && revision(before) == revision(after)
}

/// 檔案服務用來比對已讀取版本的本機識別碼。
pub fn revision_token(meta: &Metadata) -> String {
    let (dev, ino) = identity(meta);
    let (bytes, mtime, mtime_ns, ctime, ctime_ns) = revision(meta);
    format!("{dev:x}:{ino:x}:{bytes:x}:{mtime:x}:{mtime_ns:x}:{ctime:x}:{ctime_ns:x}")
}

pub(crate) fn changed() -> io::Error {
    io::Error::new(
        ErrorKind::StaleNetworkFileHandle,
        "校驗期間檔案已變更，請重試",
    )
}

pub(crate) fn read_unchanged<T>(
    path: &Path,
    expected: Option<(u64, u64)>,
    read: impl FnOnce(&mut File, &Metadata) -> io::Result<T>,
) -> io::Result<T> {
    // 先用非阻塞方式開啟，具名管線或裝置不會卡住檔案類型檢查。
    let flags = libc::O_NONBLOCK
        | libc::O_NOCTTY
        | if expected.is_some() {
            libc::O_NOFOLLOW
        } else {
            0
        };
    let mut file = OpenOptions::new()
        .read(true)
        .custom_flags(flags)
        .open(path)
        .map_err(|error| {
            if expected.is_some() && error.raw_os_error() == Some(libc::ELOOP) {
                changed()
            } else {
                error
            }
        })?;
    let before = file.metadata()?;
    if expected.is_some_and(|id| id != identity(&before)) {
        return Err(changed());
    }
    if !before.is_file() {
        return Err(io::Error::new(ErrorKind::InvalidInput, "請指定一般檔案"));
    }
    let result = read(&mut file, &before)?;
    let after = if expected.is_some() {
        fs::symlink_metadata(path)
    } else {
        fs::metadata(path)
    }
    .map_err(|error| {
        if error.kind() == ErrorKind::NotFound {
            changed()
        } else {
            error
        }
    })?;
    if !same_revision(&before, &after) || !same_revision(&before, &file.metadata()?) {
        return Err(changed());
    }
    Ok(result)
}

pub fn sha256(
    path: &Path,
    expected: Option<(u64, u64)>,
    progress: impl FnMut(u64, u64) -> io::Result<()>,
) -> io::Result<String> {
    read_unchanged(path, expected, |file, before| hash_open(file, before.len(), progress))
}

pub(crate) fn hash_open(
    file: &mut File,
    initial_len: u64,
    mut progress: impl FnMut(u64, u64) -> io::Result<()>,
) -> io::Result<String> {
    let mut hash = Sha256::new();
    let mut buffer = [0; 64 * 1024];
    let mut total = 0u64;
    loop {
        progress(total, initial_len)?;
        let read = match file.read(&mut buffer) {
            Ok(0) => break,
            Ok(count) => count,
            Err(error) if error.kind() == ErrorKind::Interrupted => continue,
            Err(error) => return Err(error),
        };
        total += read as u64;
        // procfs 可回報零長度。允許讀完穩定的檔案，持續增長的檔案及早退出。
        if total > initial_len && file.metadata()?.len() != initial_len {
            return Err(changed());
        }
        hash.update(&buffer[..read]);
    }
    Ok(format!("{:x}", hash.finalize()))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn digest_rejects_a_file_replaced_during_reading() -> io::Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("image.iso");
        let replacement = dir.path().join("replacement.iso");
        fs::write(&path, [b'a'; 128 * 1024])?;
        fs::write(&replacement, [b'b'; 128 * 1024])?;
        let expected = identity(&fs::metadata(&path)?);
        let error = sha256(&path, Some(expected), |read, _| {
            if read == 64 * 1024 {
                fs::rename(&replacement, &path)?;
            }
            Ok(())
        })
        .unwrap_err();
        assert_eq!(error.kind(), ErrorKind::StaleNetworkFileHandle);
        assert_eq!(
            sha256(&path, Some(expected), |_, _| Ok(()))
                .unwrap_err()
                .kind(),
            ErrorKind::StaleNetworkFileHandle
        );
        Ok(())
    }
}
