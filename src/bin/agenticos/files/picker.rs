//! 檔案選擇視窗使用桌面帳號列出與確認項目。
use super::{Entry, Sort, hex, show_name, write_listing};
use std::{
    ffi::{OsStr, OsString},
    fs::{self, File, FileType, OpenOptions},
    io::{self, ErrorKind, Write},
    os::unix::{ffi::OsStrExt, fs::OpenOptionsExt},
    path::Path,
};

#[derive(Clone, Copy)]
enum Filter<'a> {
    Directories,
    Files(&'a str),
}

impl<'a> Filter<'a> {
    fn parse(value: &'a OsStr) -> io::Result<Self> {
        if let Some(value) = value.to_str().filter(|value| value.len() <= 64) {
            if value == "/" {
                return Ok(Self::Directories);
            }
            if value == "*"
                || value.split(',').all(|part| {
                    !part.is_empty() && part.bytes().all(|byte| byte.is_ascii_alphanumeric())
                })
            {
                return Ok(Self::Files(value));
            }
        }
        Err(ErrorKind::InvalidInput.into())
    }

    fn matches_file(self, path: &Path) -> bool {
        match self {
            Self::Directories => false,
            Self::Files("*") => true,
            Self::Files(list) => path
                .extension()
                .and_then(OsStr::to_str)
                .is_some_and(|ext| list.split(',').any(|part| part.eq_ignore_ascii_case(ext))),
        }
    }

    fn accepts(self, path: &Path, kind: FileType) -> bool {
        match self {
            Self::Directories => kind.is_dir(),
            Self::Files(_) => kind.is_file() && self.matches_file(path),
        }
    }
}

pub(super) fn list(
    directory: &Path,
    first: usize,
    filter: &OsStr,
    visibility: &OsStr,
    out: &mut impl Write,
) -> io::Result<()> {
    let filter = Filter::parse(filter)?;
    let hide_dotfiles = match visibility.to_str() {
        Some("hide") => true,
        Some("show") => false,
        _ => return Err(ErrorKind::InvalidInput.into()),
    };
    let directory = fs::canonicalize(directory)?;
    let mut entries = Vec::new();
    for result in fs::read_dir(&directory)? {
        let item = result?;
        let name = item.file_name();
        if !show_name(&name, hide_dotfiles) {
            continue;
        }
        let kind = match item.file_type() {
            Ok(kind) if kind.is_symlink() => match fs::metadata(item.path()) {
                Ok(metadata) => metadata.file_type(),
                Err(_) => continue,
            },
            Ok(kind) => kind,
            Err(err) if err.kind() == ErrorKind::NotFound => continue,
            Err(err) => return Err(err),
        };
        let kind = if kind.is_dir() {
            'd'
        } else if filter.accepts(Path::new(&name), kind) {
            'f'
        } else {
            continue;
        };
        entries.push(Entry {
            name,
            kind,
            size: 0,
            modified: None,
        });
    }
    let order = Sort::default().for_desktop();
    entries.sort_unstable_by(|a, b| order.compare(a, b));
    write_listing(&directory, &entries, first, out, true, super::Listing::default())
}

fn validate_choice(path: &Path, filter: Filter<'_>) -> io::Result<()> {
    if !path.is_absolute() || !filter.accepts(path, fs::metadata(path)?.file_type()) {
        return Err(ErrorKind::InvalidInput.into());
    }
    Ok(())
}

pub(super) fn open_regular_file(path: &Path) -> io::Result<File> {
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NONBLOCK)
        .open(path)?;
    if !file.metadata()?.is_file() {
        return Err(ErrorKind::InvalidInput.into());
    }
    Ok(file)
}

pub(super) fn accept(path: &Path, filter: &OsStr, out: &mut impl Write) -> io::Result<()> {
    let filter = Filter::parse(filter)?;
    validate_choice(path, filter)?;
    if matches!(filter, Filter::Directories) {
        fs::read_dir(path)?;
    } else {
        open_regular_file(path)?;
    }
    writeln!(out, "K\t{}", hex(path.as_os_str()))
}

pub(super) fn accept_many(
    directory: &Path,
    filter: &OsStr,
    names: &[OsString],
    out: &mut impl Write,
) -> io::Result<()> {
    const CHOICE_LIMIT: usize = 64;
    let filter = Filter::parse(filter)?;
    if !directory.is_absolute()
        || !matches!(filter, Filter::Files(_))
        || !(2..=CHOICE_LIMIT).contains(&names.len())
    {
        return Err(ErrorKind::InvalidInput.into());
    }
    for name in names {
        if Path::new(name).file_name() != Some(name.as_os_str()) || name.len() > 255 {
            return Err(ErrorKind::InvalidInput.into());
        }
        let path = directory.join(name);
        validate_choice(&path, filter)?;
        open_regular_file(&path)?;
    }
    writeln!(out, "K")
}

pub(super) fn validate_destination_name(name: &OsStr) -> io::Result<()> {
    if Path::new(name).file_name() != Some(name)
        || name.len() > 255
        || name.as_bytes().iter().any(u8::is_ascii_control)
    {
        return Err(ErrorKind::InvalidInput.into());
    }
    Ok(())
}

pub(super) fn destination(directory: &Path, name: &OsStr, out: &mut impl Write) -> io::Result<()> {
    validate_destination_name(name)?;
    let directory = fs::canonicalize(directory)?;
    if !directory.is_dir() {
        return Err(ErrorKind::NotADirectory.into());
    }
    let path = directory.join(name);
    match fs::symlink_metadata(&path) {
        Ok(_) => Err(ErrorKind::AlreadyExists.into()),
        Err(error) if error.kind() == ErrorKind::NotFound => {
            writeln!(out, "K\t{}", hex(path.as_os_str()))
        }
        Err(error) => Err(error),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn batch_accept_checks_every_file_before_replying() -> io::Result<()> {
        let directory = tempfile::tempdir()?;
        let directory = directory.path();
        let names = [OsString::from("音樂 1.WAV"), OsString::from("音樂 2.flac")];
        for name in &names {
            fs::write(directory.join(name), [])?;
        }
        let mut out = Vec::new();
        accept_many(directory, OsStr::new("wav,flac"), &names, &mut out)?;
        assert_eq!(out, b"K\n");

        out.clear();
        fs::remove_file(directory.join(&names[1]))?;
        assert_eq!(
            accept_many(directory, OsStr::new("wav,flac"), &names, &mut out)
                .unwrap_err()
                .kind(),
            ErrorKind::NotFound
        );
        let outside = [names[0].clone(), OsString::from("../outside.wav")];
        assert_eq!(
            accept_many(directory, OsStr::new("wav"), &outside, &mut out)
                .unwrap_err()
                .kind(),
            ErrorKind::InvalidInput
        );
        assert!(out.is_empty());
        Ok(())
    }
}
