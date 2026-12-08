//! 本機帳號的檔案類型偏好。每個副檔名獨立更新。
use super::FileHandler;
use sha2::{Digest, Sha256};
use std::{
    env,
    ffi::{OsStr, OsString},
    fs::{self, File, OpenOptions},
    io::{self, ErrorKind, Read, Write},
    os::unix::{ffi::OsStrExt, fs::OpenOptionsExt},
    path::{Path, PathBuf},
};

pub(super) fn extension(path: &Path) -> Option<OsString> {
    let extension = path.extension()?;
    (!extension.is_empty()).then(|| normalized(extension))
}

fn normalized(extension: &OsStr) -> OsString {
    extension.to_str().map_or_else(
        || extension.to_ascii_lowercase(),
        |name| name.to_lowercase().into(),
    )
}

pub(super) fn supplied_extension(value: &OsStr) -> io::Result<OsString> {
    let raw = value.as_bytes();
    let raw = raw.strip_prefix(b".").unwrap_or(raw);
    if raw.is_empty() || raw.len() > 255 * 3 || raw.iter().any(|c| matches!(c, b'.' | b'/' | 0)) {
        return Err(ErrorKind::InvalidInput.into());
    }
    Ok(normalized(OsStr::from_bytes(raw)))
}

fn directory() -> io::Result<PathBuf> {
    let home = env::var_os("HOME")
        .map(PathBuf::from)
        .filter(|p| p.is_absolute())
        .ok_or(ErrorKind::NotFound)?;
    Ok(home.join(".config/agenticos/file-associations"))
}

fn key(extension: &OsStr) -> String {
    format!("{:x}", Sha256::digest(extension.as_bytes()))
}

pub(super) fn configured(path: &Path) -> io::Result<Option<FileHandler>> {
    let Some(extension) = extension(path) else {
        return Ok(None);
    };
    configured_extension(&extension)
}

pub(super) fn configured_extension(extension: &OsStr) -> io::Result<Option<FileHandler>> {
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NONBLOCK | libc::O_NOFOLLOW)
        .open(directory()?.join(key(extension)));
    let file = match file {
        Err(error) if error.kind() == ErrorKind::NotFound => return Ok(None),
        result => result?,
    };
    if !file.metadata()?.is_file() {
        return Err(ErrorKind::InvalidData.into());
    }
    let mut bytes = Vec::new();
    file.take(3).read_to_end(&mut bytes)?;
    match bytes.as_slice() {
        [code, b'\n'] => FileHandler::from_wire(*code)
            .map(Some)
            .ok_or(ErrorKind::InvalidData.into()),
        _ => Err(ErrorKind::InvalidData.into()),
    }
}

pub(super) fn change(path: &Path, handler: Option<FileHandler>) -> io::Result<()> {
    let extension = extension(path).ok_or(ErrorKind::Unsupported)?;
    change_extension(&extension, handler)
}

pub(super) fn change_extension(extension: &OsStr, handler: Option<FileHandler>) -> io::Result<()> {
    let directory = directory()?;
    let target = directory.join(key(extension));
    if let Some(handler) = handler {
        fs::create_dir_all(&directory)?;
        let mut file = tempfile::NamedTempFile::new_in(&directory)?;
        file.write_all(&[handler.wire(), b'\n'])?;
        file.as_file().sync_all()?;
        file.persist(target).map_err(|error| error.error)?;
    } else {
        match fs::remove_file(target) {
            Err(error) if error.kind() == ErrorKind::NotFound => return Ok(()),
            result => result?,
        }
    }
    File::open(directory)?.sync_all()
}
