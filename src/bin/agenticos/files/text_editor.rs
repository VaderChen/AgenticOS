//! 一般帳號的純文字讀寫、格式辨識與原子換檔。
use super::{hex, label, picker::validate_destination_name, search};
use rustix::fs::{self as fd, FlockOperation, XattrFlags};
use std::{
    ffi::OsStr,
    fs::{self, File, Metadata, OpenOptions},
    io::{self, ErrorKind, Read, Write},
    os::unix::{
        ffi::OsStrExt,
        fs::{MetadataExt, OpenOptionsExt, PermissionsExt},
        io::AsRawFd,
    },
    path::Path,
};

pub(super) const LIMIT: usize = 64 * 1024;
pub(super) const DOCUMENT_LIMIT: usize = 512 * 1024;
const BOM: &[u8] = &[0xef, 0xbb, 0xbf];

struct TextFormat {
    bom: bool,
    crlf: bool,
}

impl TextFormat {
    fn code(&self) -> u8 {
        u8::from(self.bom) | (u8::from(self.crlf) << 1)
    }

    fn parse(code: u8) -> io::Result<Self> {
        if code > 3 {
            return Err(ErrorKind::InvalidInput.into());
        }
        Ok(Self {
            bom: code & 1 != 0,
            crlf: code & 2 != 0,
        })
    }
}

fn open_file(path: &Path, write: bool) -> io::Result<File> {
    let file = OpenOptions::new()
        .read(true)
        .write(write)
        .custom_flags(libc::O_NONBLOCK | libc::O_NOFOLLOW)
        .open(path)?;
    if !file.metadata()?.is_file() {
        return Err(ErrorKind::InvalidInput.into());
    }
    Ok(file)
}

fn version(meta: &Metadata) -> String {
    format!(
        "{:x}:{:x}:{:x}:{:x}:{:x}:{:x}:{:x}",
        meta.dev(),
        meta.ino(),
        meta.len(),
        meta.mtime(),
        meta.mtime_nsec(),
        meta.ctime(),
        meta.ctime_nsec()
    )
}

fn stale() -> io::Error {
    ErrorKind::StaleNetworkFileHandle.into()
}

fn bounded(reader: impl Read, limit: usize) -> io::Result<Vec<u8>> {
    let mut bytes = Vec::new();
    reader.take((limit + 1) as u64).read_to_end(&mut bytes)?;
    if bytes.len() > limit {
        return Err(ErrorKind::FileTooLarge.into());
    }
    Ok(bytes)
}

fn plain(text: &[u8]) -> io::Result<&str> {
    let text = std::str::from_utf8(text).map_err(|_| ErrorKind::InvalidData)?;
    if text
        .chars()
        .any(|c| c.is_control() && !matches!(c, '\r' | '\n' | '\t'))
    {
        return Err(ErrorKind::InvalidData.into());
    }
    Ok(text)
}

fn original(bytes: &[u8]) -> io::Result<(TextFormat, String)> {
    let bom = bytes.starts_with(BOM);
    let text = plain(bytes.strip_prefix(BOM).unwrap_or(bytes))?;
    let crlf = text.contains("\r\n");
    let normalized = if crlf {
        text.replace("\r\n", "\n")
    } else {
        text.to_owned()
    };
    if normalized.contains('\r')
        || (crlf
            && normalized.bytes().filter(|&c| c == b'\n').count() != text.matches("\r\n").count())
    {
        return Err(ErrorKind::InvalidData.into());
    }
    Ok((TextFormat { bom, crlf }, normalized))
}

pub(super) fn valid_content(bytes: &[u8]) -> bool {
    original(bytes).is_ok()
}

pub(super) fn read(
    path: &Path,
    include_format: bool,
    query: Option<&OsStr>,
    limit: usize,
    out: &mut impl Write,
) -> io::Result<()> {
    let resolved = fs::canonicalize(path)?;
    if query.is_some() && resolved != path {
        return Err(ErrorKind::Unsupported.into());
    }
    let file = open_file(&resolved, false)?;
    let snapshot = version(&file.metadata()?);
    let (format, text) = original(&bounded(&file, limit)?)?;
    if version(&file.metadata()?) != snapshot {
        return Err(stale());
    }
    let line = if let Some(query) = query {
        let Some(line) = search::matching_line(&text, query)? else {
            return writeln!(out, "E\tmatch_gone");
        };
        Some(line)
    } else {
        None
    };
    write!(out, "T\t{snapshot}")?;
    if include_format {
        write!(out, "\t{}", format.code())?;
    }
    if let Some(line) = line {
        write!(out, "\t{line}")?;
    }
    writeln!(
        out,
        "\n{}\n{}",
        hex(resolved.as_os_str()),
        label(resolved.file_name().unwrap_or_default())
    )?;
    out.write_all(text.as_bytes())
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

fn input(length: usize, limit: usize) -> io::Result<Vec<u8>> {
    let supplied = bounded(io::stdin().lock(), limit)?;
    if supplied.len() != length {
        return Err(ErrorKind::UnexpectedEof.into());
    }
    let text = plain(&supplied)?;
    if text.contains('\r') {
        return Err(ErrorKind::InvalidInput.into());
    }
    Ok(supplied)
}

fn stage(
    directory: &str,
    supplied: &[u8],
    format: TextFormat,
    limit: usize,
) -> io::Result<tempfile::NamedTempFile> {
    let text = plain(supplied)?;
    let encoded = if format.crlf {
        text.replace('\n', "\r\n")
    } else {
        text.to_owned()
    };
    if encoded.len() + BOM.len() * usize::from(format.bom) > limit {
        return Err(ErrorKind::FileTooLarge.into());
    }
    let mut pending = tempfile::NamedTempFile::new_in(directory)?;
    if format.bom {
        pending.write_all(BOM)?;
    }
    pending.write_all(encoded.as_bytes())?;
    Ok(pending)
}

pub(super) fn save(
    path: &Path,
    expected: &str,
    length: usize,
    limit: usize,
    out: &mut impl Write,
) -> io::Result<()> {
    if !path.is_absolute() {
        return Err(ErrorKind::InvalidInput.into());
    }
    let supplied = input(length, limit)?;
    let file = open_file(path, true)?;
    fd::flock(&file, FlockOperation::NonBlockingLockExclusive)?;
    let meta = file.metadata()?;
    if version(&meta) != expected {
        return Err(stale());
    }
    if meta.nlink() != 1 || meta.uid() != unsafe { libc::geteuid() } || meta.mode() & 0o7000 != 0 {
        return Err(ErrorKind::PermissionDenied.into());
    }
    let (format, _) = original(&bounded(&file, limit)?)?;
    let parent = File::open(path.parent().ok_or(ErrorKind::InvalidInput)?)?;
    let directory = format!("/proc/self/fd/{}", parent.as_raw_fd());
    let anchored = Path::new(&directory).join(path.file_name().ok_or(ErrorKind::InvalidInput)?);
    let pending = stage(&directory, &supplied, format, limit)?;
    preserve_attributes(&file, pending.as_file(), &meta)?;
    pending.as_file().sync_all()?;
    if version(&fs::symlink_metadata(&anchored)?) != expected
        || version(&fs::symlink_metadata(path)?) != expected
    {
        return Err(stale());
    }
    let saved = pending.persist(&anchored).map_err(|error| error.error)?;
    let result = if parent.sync_all().is_ok() { 'S' } else { 'U' };
    writeln!(out, "{result}\t{}", version(&saved.metadata()?))
}

pub(super) fn save_copy(
    path: &Path,
    format: u8,
    length: usize,
    limit: usize,
    out: &mut impl Write,
) -> io::Result<()> {
    let name = path.file_name().ok_or(ErrorKind::InvalidInput)?;
    validate_destination_name(name)?;
    if !path.is_absolute() {
        return Err(ErrorKind::InvalidInput.into());
    }
    let supplied = input(length, limit)?;
    let format = TextFormat::parse(format)?;
    let parent_path = path.parent().ok_or(ErrorKind::InvalidInput)?;
    let parent = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_DIRECTORY | libc::O_NOFOLLOW)
        .open(parent_path)?;
    let directory = format!("/proc/self/fd/{}", parent.as_raw_fd());
    let anchored = Path::new(&directory).join(name);
    let pending = stage(&directory, &supplied, format, limit)?;
    pending.as_file().sync_all()?;
    let saved = pending
        .persist_noclobber(&anchored)
        .map_err(|error| error.error)?;
    let result = if parent.sync_all().is_ok() { 'S' } else { 'U' };
    writeln!(
        out,
        "{result}\t{}\n{}",
        version(&saved.metadata()?),
        label(name)
    )
}

pub(super) fn markdown(length: usize, out: &mut impl Write) -> io::Result<()> {
    use pulldown_cmark::{Event, Options, Parser, html};
    let bytes = input(length, DOCUMENT_LIMIT)?;
    let text = plain(&bytes)?;
    let options = Options::ENABLE_TABLES
        | Options::ENABLE_TASKLISTS
        | Options::ENABLE_STRIKETHROUGH
        | Options::ENABLE_FOOTNOTES;
    let events = Parser::new_ext(text, options).map(|event| match event {
        Event::Html(value) | Event::InlineHtml(value) => Event::Text(value),
        other => other,
    });
    writeln!(out, "M")?;
    html::write_html_io(out, events)
}
