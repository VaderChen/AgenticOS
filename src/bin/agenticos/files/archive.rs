//! 封存內容在同一掛載點準備完成，最後才公開檔名。
#[path = "archive/tar_format.rs"]
mod tar_format;
#[path = "archive/preview.rs"]
mod preview;
pub(super) use preview::preview;
#[path = "archive/verify.rs"]
mod verify;
#[path = "archive/volumes.rs"]
mod volumes;
pub(super) use volumes::pack_volumes;
#[path = "archive/seven.rs"]
mod seven;
#[path = "archive/edit.rs"]
mod edit;
pub(super) use edit::edit;
pub(super) use verify::verify;

use super::{
    PAGE, SELECTION_LIMIT, hex, label,
    transfer::{Event, fd_path, name_with_suffix, open_dir, open_parent},
    transfer_progress::{Progress, cancel_pending},
    validate_batch_names, validate_file_names,
};
use chrono::{Datelike, Local, TimeZone, Timelike};
use serde::Serialize;
use rustix::{
    fs::{self, AtFlags, Dir, FileType, Mode, OFlags, RenameFlags, fstat, openat, renameat_with},
    io::Errno,
};
use std::{
    ffi::{OsStr, OsString},
    fs::{File, FileTimes, OpenOptions, create_dir, create_dir_all, hard_link},
    io::{self, ErrorKind, Read, Write},
    os::{
        fd::OwnedFd,
        unix::{
            ffi::{OsStrExt, OsStringExt},
            fs::{MetadataExt, OpenOptionsExt, symlink},
        },
    },
    path::{Component, Path, PathBuf},
    time::SystemTime,
};
use zip::{CompressionMethod, ZipArchive, ZipWriter, result::ZipError, write::SimpleFileOptions};
use tar_format::Compression;

const ENTRY_FLAGS: OFlags = OFlags::PATH.union(OFlags::NOFOLLOW).union(OFlags::CLOEXEC);
const MAX_DEPTH: usize = 128;
const MAX_ENTRIES: usize = 65_536;
const MAX_PATH: usize = 4095;
type FileId = (u64, u64);

fn zip_error(error: ZipError) -> io::Error {
    match error {
        ZipError::Io(error) => error,
        ZipError::UnsupportedArchive(_) => io::Error::new(ErrorKind::Unsupported, error),
        _ => io::Error::new(ErrorKind::InvalidData, error),
    }
}

#[derive(Clone, Copy)]
enum Format {
    Zip,
    Seven,
    Tar,
    CompressedTar(Compression),
}

fn format_and_suffix(name: &OsStr) -> Option<(Format, usize)> {
    let name = name.as_bytes();
    [
        (Format::Zip, b".zip".as_slice()),
        (Format::Tar, b".tar"),
        (Format::Seven, b".7z"),
        (Format::CompressedTar(Compression::Xz), b".tar.xz"),
        (Format::CompressedTar(Compression::Xz), b".txz"),
        (Format::CompressedTar(Compression::Bzip), b".tar.bz2"),
        (Format::CompressedTar(Compression::Bzip), b".tbz"),
        (Format::CompressedTar(Compression::Bzip), b".tbz2"),
        (Format::CompressedTar(Compression::Gzip), b".tar.gz"),
        (Format::CompressedTar(Compression::Gzip), b".tgz"),
        (Format::CompressedTar(Compression::Zstandard), b".tar.zst"),
        (Format::CompressedTar(Compression::Zstandard), b".tzst"),
    ]
    .into_iter()
    .find_map(|(format, suffix)| {
        let start = name.len().checked_sub(suffix.len())?;
        name[start..]
            .eq_ignore_ascii_case(suffix)
            .then_some((format, start))
    })
}

pub(super) fn matches(path: &Path) -> bool {
    path.file_name().and_then(format_and_suffix).is_some()
}

fn open_archive(dir: &OwnedFd, name: &OsStr) -> io::Result<File> {
    let entry = openat(dir, name, ENTRY_FLAGS, Mode::empty())?;
    if FileType::from_raw_mode(fstat(&entry)?.st_mode) != FileType::RegularFile {
        return Err(ErrorKind::Unsupported.into());
    }
    File::open(fd_path(&entry))
}

fn zip_reader(file: File) -> io::Result<ZipArchive<File>> {
    let archive = ZipArchive::new(file).map_err(zip_error)?;
    if archive.len() > MAX_ENTRIES {
        return Err(ErrorKind::FileTooLarge.into());
    }
    Ok(archive)
}

// 封存索引與延伸標頭由函式庫解析。僅限制處理封存的獨立子程序。
pub(super) fn bound_worker_memory() -> io::Result<()> {
    let limits = agenticos::worker_address_space(256 * 1024 * 1024)?;
    if unsafe { libc::setrlimit(libc::RLIMIT_AS, &limits) } != 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}

fn revision(file: &File) -> io::Result<String> {
    let meta = file.metadata()?;
    Ok(format!(
        "{:x}:{:x}:{:x}:{:x}:{:x}:{:x}:{:x}",
        meta.dev(), meta.ino(), meta.len(), meta.mtime(), meta.mtime_nsec(),
        meta.ctime(), meta.ctime_nsec(),
    ))
}

fn verify_revision(dir: &OwnedFd, name: &OsStr, file: &File, expected: &str) -> io::Result<()> {
    if revision(file)? != expected || revision(&open_archive(dir, name)?)? != expected {
        return Err(ErrorKind::StaleNetworkFileHandle.into());
    }
    Ok(())
}

pub(super) enum Listing<'a> {
    Search(&'a str),
    Legacy,
    Desktop,
    Json,
}

pub(super) fn listing(
    path: &Path, first: usize, expected: Option<&str>, output: Listing<'_>, out: &mut impl Write,
) -> io::Result<()> {
    let (dir, name) = open_parent(path)?;
    let file = open_archive(&dir, name)?;
    let version = revision(&file)?;
    if expected.is_some_and(|expected| expected != version) {
        return Err(ErrorKind::StaleNetworkFileHandle.into());
    }
    let (format, _) = format_and_suffix(name).unwrap_or((Format::Zip, name.len()));
    let query = match output {
        Listing::Search(value) if !value.is_empty() && value.len() <= 1024 => value.to_lowercase(),
        Listing::Search(_) => return Err(ErrorKind::InvalidInput.into()),
        _ => String::new(),
    };
    let (start, total, entries) = match format {
        Format::Seven => seven::listing(file.try_clone()?, first, &query)?,
        Format::Zip => zip_listing(file.try_clone()?, first, &query)?,
        Format::Tar => tar_format::listing(file.try_clone()?, first, &query)?,
        Format::CompressedTar(compression) => tar_format::listing_compressed(file.try_clone()?, first, compression, &query)?,
    };
    verify_revision(&dir, name, &file, &version)?;
    if matches!(output, Listing::Json | Listing::Search(_)) {
        let end = start + entries.len();
        serde_json::to_writer(&mut *out, &serde_json::json!({
            "name": label(name), "start": start, "total": total, "revision": version,
            "next_start": (end < total).then_some(end), "entries": entries,
        }))?;
        return writeln!(out);
    }
    write!(out, "Z\t{start}\t{total}")?;
    if matches!(output, Listing::Desktop) {
        write!(out, "\t{version}")?;
    }
    writeln!(out)?;
    for entry in entries {
        writeln!(out, "{}\t{}\t{}\t{}",
            entry.kind, entry.size, entry.compressed_size.unwrap_or(0), entry.name)?;
    }
    Ok(())
}

#[derive(Serialize)]
struct Member {
    index: usize,
    kind: char,
    name: String,
    name_truncated: bool,
    size: u64,
    compressed_size: Option<u64>,
}

type MemberPage = (usize, usize, Vec<Member>);

fn listing_row(index: usize, kind: char, name: &OsStr, size: u64, compressed_size: Option<u64>) -> Member {
    let name = label(name);
    let mut end = name.len().min(768);
    while !name.is_char_boundary(end) {
        end -= 1;
    }
    let name_truncated = end != name.len();
    let name = if name_truncated { format!("{}…", &name[..end]) } else { name };
    Member { index, kind, name, name_truncated, size, compressed_size }
}

fn zip_listing(file: File, first: usize, query: &str) -> io::Result<MemberPage> {
    let mut archive = zip_reader(file)?;
    // 搜尋只保存這一頁的原始索引，解壓時仍依封存檔順序尋址。
    let mut total = archive.len();
    let mut indices = Vec::with_capacity(PAGE);
    if query.is_empty() {
        let start = first.min(total.saturating_sub(1));
        indices.extend(start..total.min(start + PAGE));
    } else {
        total = 0;
        let mut last = None;
        for i in 0..archive.len() {
            // 僅查中央目錄，避免逐檔跳讀本機標頭。
            let name = archive.name_for_index(i).ok_or(ErrorKind::InvalidData)?;
            if name.to_lowercase().contains(query) {
                if total >= first && indices.len() < PAGE { indices.push(i); }
                last = Some(i);
                total += 1;
            }
        }
        if indices.is_empty() { indices.extend(last); }
    }
    let first = first.min(total.saturating_sub(1));
    let mut page = Vec::new();
    for i in indices {
        let item = archive.by_index_raw(i).map_err(zip_error)?;
        let kind = if item.is_symlink() {
            'l'
        } else if item.is_dir() {
            'd'
        } else if item.unix_mode().is_some_and(|mode| !matches!(mode & 0o170000, 0 | 0o100000)) {
            'o'
        } else {
            'f'
        };
        page.push(listing_row(
            i,
            kind,
            OsStr::new(item.name()),
            item.size(),
            Some(item.compressed_size()),
        ));
    }
    Ok((first,total,page))
}

fn portable(path: &[u8]) -> bool {
    !path.contains(&0)
        && !path.contains(&b'\\')
        && !(path.len() >= 2 && path[0].is_ascii_alphabetic() && path[1] == b':')
}

fn safe_link(path: &Path, target: &OsStr) -> bool {
    if target.is_empty() || !portable(target.as_bytes()) {
        return false;
    }
    let mut remaining = path.components().count().saturating_sub(1);
    let mut descending = false;
    for part in Path::new(target).components() {
        match part {
            Component::Normal(_) => descending = true,
            Component::CurDir => (),
            Component::ParentDir if !descending && remaining > 0 => remaining -= 1,
            _ => return false,
        }
    }
    true
}

fn zip_time(seconds: i64) -> Option<zip::DateTime> {
    let time = Local.timestamp_opt(seconds, 0).single()?;
    zip::DateTime::from_date_and_time(
        time.year().try_into().ok()?,
        time.month() as u8,
        time.day() as u8,
        time.hour() as u8,
        time.minute() as u8,
        time.second() as u8,
    )
    .ok()
}

fn unpack_time(time: Option<zip::DateTime>) -> Option<SystemTime> {
    let time = time?;
    Local
        .with_ymd_and_hms(
            time.year().into(),
            time.month().into(),
            time.day().into(),
            time.hour().into(),
            time.minute().into(),
            time.second().into(),
        )
        .earliest()
        .map(SystemTime::from)
}

struct Pack {
    writer: ZipWriter<File>,
    ancestors: Vec<FileId>,
    count: usize,
    buffer: Option<Box<[u8]>>,
}

impl Pack {
    fn copy_file(&mut self, mut input: File, progress: &mut Progress<'_>) -> io::Result<()> {
        let Some(observer) = progress.observer() else {
            io::copy(&mut input, &mut self.writer)?;
            return Ok(());
        };
        let buffer = self
            .buffer
            .get_or_insert_with(|| vec![0; 64 * 1024].into_boxed_slice());
        loop {
            let count = match input.read(buffer) {
                Err(error) if error.kind() == ErrorKind::Interrupted => continue,
                result => result?,
            };
            if count == 0 {
                return Ok(());
            }
            self.writer.write_all(&buffer[..count])?;
            observer.update(Event::Copied(count as u64))?;
        }
    }

    fn add(
        &mut self,
        source: &OwnedFd,
        path: &Path,
        progress: &mut Progress<'_>,
    ) -> io::Result<()> {
        progress.observe(Event::Checkpoint)?;
        self.count += 1;
        if self.count > MAX_ENTRIES
            || self.ancestors.len() >= MAX_DEPTH
            || path.as_os_str().len() > MAX_PATH
        {
            return Err(ErrorKind::FileTooLarge.into());
        }
        let name = path
            .to_str()
            .filter(|name| portable(name.as_bytes()))
            .ok_or(ErrorKind::Unsupported)?;
        let stat = fstat(source)?;
        let mode = stat.st_mode & 0o777;
        let mut options = SimpleFileOptions::default()
            .unix_permissions(mode)
            .large_file(stat.st_size >= u32::MAX.into());
        if let Some(time) = zip_time(stat.st_mtime) {
            options = options.last_modified_time(time);
        }
        let stat_result = match FileType::from_raw_mode(stat.st_mode) {
            FileType::RegularFile => {
                if self.ancestors.is_empty() {
                    progress.observe(Event::RootSize(stat.st_size as u64))?;
                }
                let input = File::open(fd_path(source))?;
                self.writer
                    .start_file(
                        name,
                        options.compression_method(CompressionMethod::Deflated),
                    )
                    .map_err(zip_error)?;
                self.copy_file(input, progress)
            }
            FileType::Directory => {
                let id = (stat.st_dev, stat.st_ino);
                if self.ancestors.contains(&id) {
                    return Err(ErrorKind::InvalidInput.into());
                }
                self.writer
                    .add_directory(name, options)
                    .map_err(zip_error)?;
                let fd = openat(
                    source,
                    ".",
                    OFlags::RDONLY | OFlags::DIRECTORY | OFlags::CLOEXEC,
                    Mode::empty(),
                )?;
                self.ancestors.push(id);
                for child in Dir::new(fd)? {
                    let child = child?;
                    let bytes = child.file_name().to_bytes();
                    if matches!(bytes, b"." | b"..") {
                        continue;
                    }
                    let fd = openat(source, child.file_name(), ENTRY_FLAGS, Mode::empty())?;
                    self.add(&fd, &path.join(OsStr::from_bytes(bytes)), progress)?;
                }
                self.ancestors.pop();
                Ok(())
            }
            FileType::Symlink => {
                let link = fs::readlinkat(source, c"", Vec::new())?;
                let target = OsStr::from_bytes(link.as_bytes());
                if !safe_link(path, target) {
                    return Err(ErrorKind::Unsupported.into());
                }
                self.writer
                    .add_symlink(
                        name,
                        target.to_str().ok_or(ErrorKind::Unsupported)?,
                        options,
                    )
                    .map_err(zip_error)
            }
            _ => Err(ErrorKind::Unsupported.into()),
        };
        stat_result
    }
}

fn numbered(base: &OsStr, extension: &OsStr, attempt: usize) -> OsString {
    let mut suffix = if attempt == 1 {
        Vec::new()
    } else {
        format!(" {attempt}").into_bytes()
    };
    suffix.extend_from_slice(extension.as_bytes());
    name_with_suffix(base, &suffix, 255)
}

fn publish(
    stage: &OwnedFd,
    from: &OsStr,
    dir: &OwnedFd,
    name: &OsStr,
    ext: &OsStr,
) -> io::Result<(char, OsString)> {
    let stat = fs::statat(stage, from, AtFlags::SYMLINK_NOFOLLOW)?;
    let kind = if FileType::from_raw_mode(stat.st_mode) == FileType::Directory {
        'd'
    } else {
        'f'
    };
    for attempt in 1..=1000 {
        let target = numbered(name, ext, attempt);
        match renameat_with(stage, from, dir, &target, RenameFlags::NOREPLACE) {
            Ok(()) => return Ok((kind, target)),
            Err(Errno::EXIST) => continue,
            Err(error) => return Err(error.into()),
        }
    }
    Err(ErrorKind::AlreadyExists.into())
}

fn report((kind, target): (char, OsString), out: &mut impl Write) -> io::Result<()> {
    writeln!(out, "A\t{kind}\t{}\t{}", hex(&target), label(&target))
}

fn pack_entries(
    dir: &OwnedFd,
    names: &[impl AsRef<OsStr>],
    progress: &mut Progress<'_>,
) -> io::Result<(char, OsString)> {
    progress.observe(Event::Checkpoint)?;
    let base = match names {
        [] => return Err(ErrorKind::InvalidInput.into()),
        [name] => name.as_ref(),
        _ => OsStr::new("Archive"),
    };
    let stage = tempfile::Builder::new()
        .prefix(".agenticos-archive-")
        .tempdir_in(fd_path(dir))?;
    let stage_fd = open_dir(stage.path())?;
    let mut pack = Pack {
        writer: ZipWriter::new(File::create(stage.path().join("item"))?),
        ancestors: Vec::new(),
        count: 0,
        buffer: None,
    };
    for name in names {
        let name = name.as_ref();
        let entry = openat(dir, name, ENTRY_FLAGS, Mode::empty())?;
        pack.add(&entry, Path::new(name), progress)?;
        progress.completed += 1;
        progress.observe(Event::Checkpoint)?;
    }
    pack.writer.finish().map_err(zip_error)?.sync_all()?;
    progress.observe(Event::Checkpoint)?;
    publish(&stage_fd, OsStr::new("item"), dir, base, OsStr::new(".zip"))
}

pub(super) fn pack(path: &Path, out: &mut impl Write) -> io::Result<()> {
    let (dir, name) = open_parent(path)?;
    let result = pack_entries(&dir, &[name], &mut Progress::start(out, true, 1)?)?;
    report(result, out)
}

pub(super) fn pack_set(
    directory: &Path,
    names: &[OsString],
    out: &mut impl Write,
) -> io::Result<()> {
    validate_batch_names(directory, names)?;
    let dir = open_dir(directory)?;
    let result = pack_entries(&dir, names, &mut Progress::start(out, true, names.len())?)?;
    report(result, out)
}

fn sources(paths: &[OsString]) -> io::Result<(OwnedFd, Vec<&OsStr>)> {
    let Some((first, rest)) = paths
        .split_first()
        .filter(|_| paths.len() <= SELECTION_LIMIT)
    else {
        return Err(ErrorKind::InvalidInput.into());
    };
    let first = Path::new(first);
    let (directory, name) = open_parent(first)?;
    let stat = fstat(&directory)?;
    let mut names = Vec::with_capacity(paths.len());
    names.push(name);
    for path in rest {
        let (parent, name) = open_parent(Path::new(path))?;
        let other = fstat(&parent)?;
        if (other.st_dev, other.st_ino) != (stat.st_dev, stat.st_ino) {
            return Err(io::Error::new(
                ErrorKind::InvalidInput,
                "請指定同一資料夾中的項目",
            ));
        }
        names.push(name);
    }
    validate_file_names(&names)?;
    Ok((directory, names))
}

pub(super) fn pack_cli(paths: &[OsString], out: &mut impl Write) -> io::Result<()> {
    let (directory, names) = sources(paths)?;
    let first = Path::new(&paths[0]);
    let (_, name) = pack_entries(
        &directory,
        &names,
        &mut Progress::start(out, false, names.len())?,
    )?;
    let target = first.with_file_name(name);
    out.write_all(target.as_os_str().as_bytes())?;
    out.write_all(b"\n")
}

fn entry_path(name: &OsStr) -> io::Result<PathBuf> {
    if !portable(name.as_bytes()) || name.len() > MAX_PATH {
        return Err(ErrorKind::InvalidData.into());
    }
    let mut safe = PathBuf::new();
    for component in Path::new(name).components() {
        match component {
            Component::Normal(item) => safe.push(item),
            Component::CurDir => (),
            _ => return Err(ErrorKind::InvalidData.into()),
        }
    }
    if safe.components().count() > MAX_DEPTH {
        return Err(ErrorKind::FileTooLarge.into());
    }
    Ok(safe)
}

struct Extraction {
    pending: Option<std::collections::BTreeSet<usize>>,
    root: PathBuf,
    remaining: u64,
    links: Vec<(PathBuf, OsString)>,
    hard_links: Vec<(PathBuf, PathBuf)>,
    directory_times: Vec<(PathBuf, SystemTime)>,
}

impl Extraction {
    // 多選沿用整包解壓的暫存區，所有索引成功後才發布。
    fn include(&mut self, index: usize) -> bool {
        self.pending.as_mut().is_none_or(|set| set.remove(&index))
    }

    fn directory(&mut self, name: &Path, modified: Option<SystemTime>) -> io::Result<()> {
        let target = self.root.join(name);
        create_dir_all(&target)?;
        if let Some(time) = modified {
            self.directory_times.push((target, time));
        }
        Ok(())
    }

    fn symlink(&mut self, name: &Path, link: OsString) -> io::Result<()> {
        if name.as_os_str().is_empty() || link.len() > MAX_PATH || !safe_link(name, &link) {
            return Err(ErrorKind::InvalidData.into());
        }
        let target = self.root.join(name);
        create_dir_all(target.parent().ok_or(ErrorKind::InvalidData)?)?;
        self.links.push((target, link));
        Ok(())
    }

    fn hard_link(&mut self, name: &Path, link: &OsStr) -> io::Result<()> {
        let link = entry_path(link)?;
        if name.as_os_str().is_empty() || link.as_os_str().is_empty() {
            return Err(ErrorKind::InvalidData.into());
        }
        let target = self.root.join(name);
        create_dir_all(target.parent().ok_or(ErrorKind::InvalidData)?)?;
        self.hard_links.push((target, self.root.join(link)));
        Ok(())
    }

    fn file(
        &mut self,
        name: &Path,
        size: u64,
        mode: u32,
        modified: Option<SystemTime>,
        input: impl Read,
    ) -> io::Result<()> {
        if name.as_os_str().is_empty() {
            return Err(ErrorKind::InvalidData.into());
        }
        self.remaining = self
            .remaining
            .checked_sub(size)
            .ok_or(ErrorKind::StorageFull)?;
        let target = self.root.join(name);
        create_dir_all(target.parent().ok_or(ErrorKind::InvalidData)?)?;
        let mut file = OpenOptions::new()
            .write(true)
            .create_new(true)
            .mode(mode & 0o777)
            .open(&target)?;
        if io::copy(&mut input.take(size.saturating_add(1)), &mut file)? != size {
            return Err(ErrorKind::InvalidData.into());
        }
        if let Some(time) = modified {
            file.set_times(FileTimes::new().set_modified(time))?;
        }
        Ok(())
    }

    fn member(
        &mut self, path: &OsStr, size: u64, mode: u32, modified: Option<SystemTime>,
        input: impl Read, progress: &mut Progress<'_>,
    ) -> io::Result<()> {
        let safe = entry_path(path)?;
        let name = safe.file_name().ok_or(ErrorKind::InvalidData)?;
        progress.observe(Event::RootSize(size))?;
        self.file(Path::new(name), size, mode, modified, MemberInput { input, progress })
    }

    fn publish(
        self,
        stage: &OwnedFd,
        dir: &OwnedFd,
        base: &OsStr,
    ) -> io::Result<(char, OsString)> {
        // 解析封存檔時永遠不經過封存內的符號連結。硬連結也只能指向已寫入的檔案。
        for (path, source) in &self.hard_links {
            if !std::fs::symlink_metadata(source)?.is_file() {
                return Err(ErrorKind::InvalidData.into());
            }
            hard_link(source, path)?;
        }
        for (path, target) in &self.links {
            symlink(target, path)?;
        }
        for (path, time) in self.directory_times {
            File::open(path)?.set_times(FileTimes::new().set_modified(time))?;
        }
        let mut entries = std::fs::read_dir(&self.root)?;
        let first = entries.next().transpose()?;
        if let Some(single) = first.filter(|_| entries.next().is_none()) {
            let single_path = single.path();
            let kind = single.file_type()?;
            if kind.is_file()
                || (kind.is_dir()
                    && self.links.iter().all(|(path, target)| {
                        path.strip_prefix(&single_path)
                            .is_ok_and(|path| safe_link(path, target))
                    }))
            {
                let name = single.file_name();
                let mut extension = OsString::new();
                let base = if kind.is_file() {
                    let path = Path::new(&name);
                    if let Some(ext) = path.extension().filter(|ext| ext.len() <= 240) {
                        extension.push(".");
                        extension.push(ext);
                    }
                    if extension.is_empty() {
                        &name
                    } else {
                        path.file_stem().unwrap_or(&name)
                    }
                } else {
                    &name
                };
                return publish(&open_dir(&self.root)?, &name, dir, base, &extension);
            }
        }
        publish(stage, OsStr::new("item"), dir, base, OsStr::new(""))
    }
}

struct MemberInput<'a, 'b, R> {
    input: R,
    progress: &'a mut Progress<'b>,
}

impl<R: Read> Read for MemberInput<'_, '_, R> {
    fn read(&mut self, buffer: &mut [u8]) -> io::Result<usize> {
        if self.progress.cancelled {
            return Err(ErrorKind::ConnectionAborted.into());
        }
        let count = self.input.read(buffer)?;
        self.progress.observe(Event::Copied(count as u64)).map_err(|err| {
            // io::copy 會重試 Interrupted，直到來源資料讀完。
            if self.progress.cancelled { ErrorKind::ConnectionAborted.into() } else { err }
        })?;
        Ok(count)
    }
}

struct ArchiveInput {
    file: File,
    cancellable: bool,
}

impl Read for ArchiveInput {
    fn read(&mut self, buffer: &mut [u8]) -> io::Result<usize> {
        if self.cancellable && cancel_pending() {
            return Err(ErrorKind::ConnectionAborted.into());
        }
        self.file.read(buffer)
    }
}

fn unpack_zip_member(
    file: File, index: usize, result: &mut Extraction, progress: &mut Progress<'_>,
) -> io::Result<()> {
    let mut archive = zip_reader(file)?;
    if index >= archive.len() {
        return Err(ErrorKind::NotFound.into());
    }
    let item = archive.by_index(index).map_err(zip_error)?;
    let mode = item.unix_mode().unwrap_or(0o644);
    if item.is_dir() || item.is_symlink() || !matches!(mode & 0o170000, 0 | 0o100000) {
        return Err(ErrorKind::Unsupported.into());
    }
    let name = item.name().to_owned();
    result.member(OsStr::new(&name), item.size(), mode, unpack_time(item.last_modified()), item, progress)
}

fn unpack_zip(file: File, result: &mut Extraction) -> io::Result<()> {
    let mut archive = zip_reader(file)?;
    for i in 0..archive.len() {
        if !result.include(i) { continue; }
        let mut item = archive.by_index(i).map_err(zip_error)?;
        if result.pending.is_some() && (item.is_dir() || item.is_symlink()) {
            return Err(ErrorKind::Unsupported.into());
        }
        let safe = entry_path(OsStr::new(item.name()))?;
        if item.is_dir() && !item.is_symlink() {
            result.directory(&safe, unpack_time(item.last_modified()))?;
        } else if item.is_symlink() {
            if item.size() > MAX_PATH as u64 {
                return Err(ErrorKind::FileTooLarge.into());
            }
            let mut data = Vec::new();
            (&mut item)
                .take(MAX_PATH as u64 + 1)
                .read_to_end(&mut data)?;
            if data.len() as u64 != item.size() {
                return Err(ErrorKind::InvalidData.into());
            }
            result.symlink(&safe, OsString::from_vec(data))?;
        } else {
            let mode = item.unix_mode().unwrap_or(0o644);
            if mode & 0o170000 != 0 && mode & 0o170000 != 0o100000 {
                return Err(ErrorKind::Unsupported.into());
            }
            result.file(
                &safe,
                item.size(),
                mode,
                unpack_time(item.last_modified()),
                item,
            )?;
        }
    }
    Ok(())
}

fn unpack_to(
    path: &Path, indices: &[usize], expected: Option<&str>, destination: Option<&Path>, ui: bool, out: &mut impl Write,
) -> io::Result<(char, OsString)> {
    let member = if let [i] = indices { Some(*i) } else { None };
    let mut progress = member.map(|_| Progress::start(out, ui, 1)).transpose()?;
    if let Some(progress) = &mut progress {
        progress.observe(Event::Checkpoint)?;
    }
    let (dir, name) = open_parent(path)?;
    let (format, suffix) = format_and_suffix(name).unwrap_or((Format::Zip, name.len()));
    let base = OsStr::from_bytes(&name.as_bytes()[..if suffix == 0 { name.len() } else { suffix }]);
    let base = if matches!(base.as_bytes(), b"." | b"..") {
        OsStr::new("Archive")
    } else {
        base
    };
    let file = open_archive(&dir, name)?;
    let version = revision(&file)?;
    if expected.is_some_and(|expected| expected != version) {
        return Err(ErrorKind::StaleNetworkFileHandle.into());
    }
    // 暫存與發布都綁定在使用者選取的目的資料夾，來源仍以原始目錄檢查版本。
    let target = destination.map(open_dir).transpose()?;
    let output = target.as_ref().unwrap_or(&dir);
    let available = fs::fstatvfs(output)?;
    let remaining = if available.f_blocks == 0 || available.f_frsize == 0 {
        u64::MAX
    } else {
        available.f_bavail.saturating_mul(available.f_frsize)
    };
    let stage = tempfile::Builder::new()
        .prefix(".agenticos-archive-")
        .tempdir_in(fd_path(output))?;
    let stage_fd = open_dir(stage.path())?;
    let mut result = Extraction {
        pending: (indices.len() > 1).then(|| indices.iter().copied().collect()),
        root: stage.path().join("item"),
        remaining,
        links: Vec::new(),
        hard_links: Vec::new(),
        directory_times: Vec::new(),
    };
    create_dir(&result.root)?;
    let input = file.try_clone()?;
    if let (Some(index), Some(progress)) = (member, &mut progress) {
        let extracted = match format {
            Format::Seven => seven::unpack(input, &mut result, Some((index, progress))),
            Format::Zip => unpack_zip_member(input, index, &mut result, progress),
            Format::Tar => tar_format::unpack_member(input, index, &mut result, progress),
            Format::CompressedTar(compression) => {
                tar_format::unpack_compressed_member(input, index, &mut result, progress, compression)
            }
        };
        progress.observe(Event::Checkpoint)?;
        extracted?;
    } else {
        match format {
            Format::Seven => seven::unpack(input, &mut result, None)?,
            Format::Zip => unpack_zip(input, &mut result)?,
            Format::Tar => tar_format::unpack(input, &mut result)?,
            Format::CompressedTar(compression) => tar_format::unpack_compressed(input, &mut result, compression)?,
        }
    }
    verify_revision(&dir, name, &file, &version)?;
    if let Some(progress) = &mut progress {
        progress.observe(Event::Checkpoint)?;
    }
    if result.pending.as_ref().is_some_and(|set| !set.is_empty()) {
        return Err(ErrorKind::NotFound.into());
    }
    result.publish(&stage_fd, output, base)
}

pub(super) fn extract_to(path: &Path, expected: &str, selection: &OsStr, destination: &Path, out: &mut impl Write) -> io::Result<()> {
    let indices = if selection == "all" { Vec::new() } else { selection_indices(selection)? };
    let (_, name) = unpack_to(path, &indices, Some(expected), Some(destination), false, out)?;
    out.write_all(destination.join(name).as_os_str().as_bytes())?;
    writeln!(out)
}

fn selection_indices(selection: &OsStr) -> io::Result<Vec<usize>> {
    let mut indices = Vec::new();
    {
        for part in selection.to_str().ok_or(ErrorKind::InvalidInput)?.split(',') {
            let index = part.parse::<usize>().map_err(|_| ErrorKind::InvalidInput)?;
            if indices.len() >= 64 || index >= MAX_ENTRIES || indices.contains(&index) {
                return Err(ErrorKind::InvalidInput.into());
            }
            indices.push(index);
        }
    }
    Ok(indices)
}

fn report_extraction(path: &Path, saved: (char, OsString), ui: bool, out: &mut impl Write) -> io::Result<()> {
    if ui {
        return report(saved, out);
    }
    out.write_all(path.with_file_name(saved.1).as_os_str().as_bytes())?;
    writeln!(out)
}

pub(super) fn unpack(path: &Path, expected: Option<&str>, ui: bool, out: &mut impl Write) -> io::Result<()> {
    let saved = unpack_to(path, &[], expected, None, ui, out)?;
    report_extraction(path, saved, ui, out)
}

pub(super) fn unpack_member(
    path: &Path, index: usize, expected: &str, ui: bool, out: &mut impl Write,
) -> io::Result<()> {
    if index >= MAX_ENTRIES {
        return Err(ErrorKind::InvalidInput.into());
    }
    let saved = unpack_to(path, &[index], Some(expected), None, ui, out)?;
    report_extraction(path, saved, ui, out)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;
    use std::os::unix::fs::MetadataExt;

    #[test]
    fn tar_zstd_lists_verifies_and_extracts_concatenated_frames() -> io::Result<()> {
        let directory = tempfile::tempdir()?;
        let root = directory.path();
        let payload = "Звіт・檔案報告".as_bytes();
        let mut tar = tar::Builder::new(Vec::new());
        for index in 0..PAGE + 2 {
            let mut header = tar::Header::new_gnu();
            header.set_size(payload.len() as u64);
            header.set_mode(0o644);
            tar.append_data(&mut header, format!("附件-{index}.txt"), payload)?;
        }
        let tar = tar.into_inner()?;
        let mut encoded = Vec::new();
        for part in [&tar[..779], &tar[779..]] {
            let mut encoder = zstd::stream::write::Encoder::new(encoded, 1)?;
            encoder.include_checksum(true)?;
            encoder.write_all(part)?;
            encoded = encoder.finish()?;
        }
        let path = root.join("下載.TAR.ZST");
        fs::write(&path, &encoded)?;
        let mut out = Vec::new();
        listing(&path, 0, None, Listing::Json, &mut out)?;
        let first: serde_json::Value = serde_json::from_slice(&out)?;
        let stamp = first["revision"].as_str().unwrap();
        assert_eq!(first["next_start"], PAGE);
        out.clear();
        listing(&path, PAGE, Some(stamp), Listing::Json, &mut out)?;
        let last: serde_json::Value = serde_json::from_slice(&out)?;
        assert_eq!(last["total"], PAGE + 2);
        assert_eq!(last["entries"][1]["name"], format!("附件-{}.txt", PAGE + 1));
        assert_eq!(last["next_start"], serde_json::Value::Null);
        out.clear();
        verify(&path, None, &mut out)?;
        let verification: serde_json::Value = serde_json::from_slice(&out)?;
        assert_eq!(verification["format"], "tar_zstd");
        assert_eq!(verification["checked_entries"], PAGE + 2);
        assert_eq!(verification["checked_bytes"], payload.len() * (PAGE + 2));
        assert_eq!(verification["crc32"], false);

        out.clear();
        unpack_member(&path, PAGE + 1, stamp, false, &mut out)?;
        let member = root.join(format!("附件-{}.txt", PAGE + 1));
        assert_eq!(out.strip_suffix(b"\n").unwrap(), member.as_os_str().as_bytes());
        assert_eq!(fs::read(member)?, payload);
        fs::write(root.join("下載"), b"keep me")?;
        out.clear();
        unpack(&path, Some(stamp), false, &mut out)?;
        let extracted = root.join("下載 2");
        assert_eq!(out.strip_suffix(b"\n").unwrap(), extracted.as_os_str().as_bytes());
        assert_eq!(fs::read(root.join("下載"))?, b"keep me");
        assert_eq!(fs::read(extracted.join("附件-0.txt"))?, payload);

        let bad = root.join("損壞.TZST");
        *encoded.last_mut().unwrap() ^= 1;
        fs::write(&bad, encoded)?;
        assert!(matches(&bad));
        let entry_count = fs::read_dir(root)?.count();
        assert!(listing(&bad, 0, None, Listing::Json, &mut Vec::new()).is_err());
        assert!(verify(&bad, None, &mut Vec::new()).is_err());
        assert!(unpack(&bad, None, false, &mut Vec::new()).is_err());
        let bad_stamp = revision(&File::open(&bad)?)?;
        assert!(unpack_member(&bad, 1, &bad_stamp, false, &mut Vec::new()).is_err());
        assert_eq!(fs::read_dir(root)?.count(), entry_count);
        assert_eq!(unpack(&path, Some(&bad_stamp), false, &mut Vec::new()).unwrap_err().kind(),
                   ErrorKind::StaleNetworkFileHandle);
        Ok(())
    }

    #[test]
    fn zip_round_trip_keeps_relative_links_and_existing_names() -> io::Result<()> {
        let directory = tempfile::tempdir()?;
        let source = directory.path().join("資料夾");
        fs::create_dir_all(source.join("子資料夾"))?;
        fs::write(source.join("報告.txt"), "測試資料")?;
        symlink("../報告.txt", source.join("子資料夾/連結"))?;
        let modified = 1_700_123_456;
        let times = FileTimes::new()
            .set_modified(std::time::UNIX_EPOCH + std::time::Duration::from_secs(modified));
        File::open(source.join("報告.txt"))?.set_times(times)?;
        File::open(&source)?.set_times(times)?;
        pack(&source, &mut Vec::new())?;
        let zip = directory.path().join("資料夾.zip");
        pack(&source, &mut Vec::new())?;
        assert!(directory.path().join("資料夾 2.zip").is_file());
        let mut response = Vec::new();
        listing(&zip, 0, None, Listing::Legacy, &mut response)?;
        let text = String::from_utf8_lossy(&response);
        assert!(text.starts_with("Z\t0\t4\n") && text.contains("資料夾/子資料夾/連結"));
        unpack(&zip, None, true, &mut Vec::new())?;
        let extracted = directory.path().join("資料夾 2");
        assert_eq!(fs::read_to_string(extracted.join("報告.txt"))?, "測試資料");
        assert_eq!(
            fs::metadata(extracted.join("報告.txt"))?.mtime(),
            modified as i64
        );
        assert_eq!(fs::metadata(&extracted)?.mtime(), modified as i64);
        assert_eq!(
            fs::read_link(extracted.join("子資料夾/連結"))?,
            PathBuf::from("../報告.txt")
        );
        assert_eq!(fs::read_to_string(source.join("報告.txt"))?, "測試資料");
        Ok(())
    }

    #[test]
    fn zip_selection_keeps_both_roots_and_discarded_work_is_private() -> io::Result<()> {
        let directory = tempfile::tempdir()?;
        let root = directory.path();
        let first = root.join("筆記.txt");
        let folder = root.join("資料");
        fs::create_dir(&folder)?;
        fs::write(&first, "筆記")?;
        fs::write(folder.join("附件.txt"), "附件")?;
        fs::write(root.join("Archive.zip"), "既有檔案")?;

        let mut out = Vec::new();
        pack_cli(
            &[
                first.clone().into_os_string(),
                folder.join("../資料").into_os_string(),
            ],
            &mut out,
        )?;
        let zip = root.join("Archive 2.zip");
        assert_eq!(out.strip_suffix(b"\n").unwrap(), zip.as_os_str().as_bytes());
        assert_eq!(fs::read_to_string(root.join("Archive.zip"))?, "既有檔案");
        unpack(&zip, None, true, &mut Vec::new())?;
        assert_eq!(fs::read_to_string(root.join("Archive 2/筆記.txt"))?, "筆記");
        assert_eq!(
            fs::read_to_string(root.join("Archive 2/資料/附件.txt"))?,
            "附件"
        );

        for selection in [
            vec![
                first.clone().into_os_string(),
                folder.join("附件.txt").into_os_string(),
            ],
            vec![first.clone().into_os_string(), first.into_os_string()],
            vec![
                folder.into_os_string(),
                root.join("遺失.txt").into_os_string(),
            ],
        ] {
            let before = fs::read_dir(root)?.count();
            assert!(pack_cli(&selection, &mut Vec::new()).is_err());
            assert_eq!(before, fs::read_dir(root)?.count());
        }
        Ok(())
    }

    #[test]
    fn zip_rejects_invalid_paths_without_publishing_partial_output() -> io::Result<()> {
        let directory = tempfile::tempdir()?;
        for name in ["../外部.txt", "/absolute.txt", "子資料夾/../外部.txt"] {
            let archive = directory.path().join("invalid.zip");
            let mut zip = ZipWriter::new(File::create(&archive)?);
            zip.start_file("first.txt", SimpleFileOptions::default())
                .map_err(zip_error)?;
            zip.write_all(b"staged only")?;
            zip.start_file(name, SimpleFileOptions::default())
                .map_err(zip_error)?;
            zip.write_all(b"refused")?;
            zip.finish().map_err(zip_error)?;
            assert_eq!(
                unpack(&archive, None, true, &mut Vec::new()).unwrap_err().kind(),
                ErrorKind::InvalidData
            );
            assert_eq!(fs::read_dir(directory.path())?.count(), 1);
        }
        Ok(())
    }

    #[test]
    fn zip_link_cannot_be_an_ancestor_of_an_extracted_entry() -> io::Result<()> {
        let directory = tempfile::tempdir()?;
        let archive = directory.path().join("conflict.zip");
        let mut zip = ZipWriter::new(File::create(&archive)?);
        zip.add_symlink("alias", "internal", SimpleFileOptions::default())
            .map_err(zip_error)?;
        zip.start_file("alias/file.txt", SimpleFileOptions::default())
            .map_err(zip_error)?;
        zip.write_all(b"private draft")?;
        zip.finish().map_err(zip_error)?;
        assert!(unpack(&archive, None, true, &mut Vec::new()).is_err());
        assert_eq!(fs::read_dir(directory.path())?.count(), 1);
        Ok(())
    }
}
