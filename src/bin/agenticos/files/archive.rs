//! ZIP 內容在同一掛載點準備完成，最後才公開檔名。
use super::{
    PAGE, hex, label,
    transfer::{fd_path, open_dir},
};
use chrono::{Datelike, Local, TimeZone, Timelike};
use rustix::{
    fs::{self, AtFlags, Dir, FileType, Mode, OFlags, RenameFlags, fstat, openat, renameat_with},
    io::Errno,
};
use std::{
    ffi::{OsStr, OsString},
    fs::{File, FileTimes, OpenOptions, create_dir, create_dir_all},
    io::{self, ErrorKind, Read, Write},
    os::{
        fd::OwnedFd,
        unix::{
            ffi::{OsStrExt, OsStringExt},
            fs::{OpenOptionsExt, symlink},
        },
    },
    path::{Component, Path, PathBuf},
    time::SystemTime,
};
use zip::{CompressionMethod, ZipArchive, ZipWriter, result::ZipError, write::SimpleFileOptions};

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

fn source(path: &Path) -> io::Result<(OwnedFd, &OsStr)> {
    let name = path.file_name().ok_or(ErrorKind::InvalidInput)?;
    let dir = path
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .unwrap_or(Path::new("."));
    Ok((open_dir(dir)?, name))
}

fn zip_reader(dir: &OwnedFd, name: &OsStr) -> io::Result<ZipArchive<File>> {
    let entry = openat(dir, name, ENTRY_FLAGS, Mode::empty())?;
    if FileType::from_raw_mode(fstat(&entry)?.st_mode) != FileType::RegularFile {
        return Err(ErrorKind::Unsupported.into());
    }
    let archive = ZipArchive::new(File::open(fd_path(&entry))?).map_err(zip_error)?;
    if archive.len() > MAX_ENTRIES {
        return Err(ErrorKind::FileTooLarge.into());
    }
    Ok(archive)
}

// ZIP 中央目錄由函式庫整批解析。僅限制處理 ZIP 的獨立桌面子程序。
pub(super) fn bound_worker_memory() -> io::Result<()> {
    let mut limits = libc::rlimit {
        rlim_cur: 0,
        rlim_max: 0,
    };
    if unsafe { libc::getrlimit(libc::RLIMIT_AS, &mut limits) } != 0 {
        return Err(io::Error::last_os_error());
    }
    let pages: u64 = std::fs::read_to_string("/proc/self/statm")?
        .split_whitespace()
        .next()
        .and_then(|value| value.parse().ok())
        .ok_or(ErrorKind::InvalidData)?;
    let page_size = unsafe { libc::sysconf(libc::_SC_PAGESIZE) };
    if page_size <= 0 {
        return Err(io::Error::last_os_error());
    }
    let mapped = pages.saturating_mul(page_size as u64);
    limits.rlim_cur = limits
        .rlim_cur
        .min(mapped.saturating_add(256 * 1024 * 1024));
    if unsafe { libc::setrlimit(libc::RLIMIT_AS, &limits) } != 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}

pub(super) fn listing(path: &Path, first: usize, out: &mut impl Write) -> io::Result<()> {
    let (dir, name) = source(path)?;
    let mut archive = zip_reader(&dir, name)?;
    let total = archive.len();
    let first = first.min(total.saturating_sub(1));
    writeln!(out, "Z\t{first}\t{total}")?;
    for i in first..total.min(first + PAGE) {
        let item = archive.by_index_raw(i).map_err(zip_error)?;
        let kind = if item.is_symlink() {
            'l'
        } else if item.is_dir() {
            'd'
        } else {
            'f'
        };
        let name = label(OsStr::new(item.name()));
        let mut end = name.len().min(768);
        while !name.is_char_boundary(end) {
            end -= 1;
        }
        let suffix = if end == name.len() { "" } else { "…" };
        writeln!(
            out,
            "{kind}\t{}\t{}\t{}{suffix}",
            item.size(),
            item.compressed_size(),
            &name[..end]
        )?;
    }
    Ok(())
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
}

impl Pack {
    fn add(&mut self, source: &OwnedFd, path: &Path) -> io::Result<()> {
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
                let mut input = File::open(fd_path(source))?;
                self.writer
                    .start_file(
                        name,
                        options.compression_method(CompressionMethod::Deflated),
                    )
                    .map_err(zip_error)?;
                io::copy(&mut input, &mut self.writer)?;
                Ok(())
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
                    self.add(&fd, &path.join(OsStr::from_bytes(bytes)))?;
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
    let raw = base.as_bytes();
    let mut end = raw.len().min(255usize.saturating_sub(suffix.len()));
    if let Some(text) = base.to_str() {
        while !text.is_char_boundary(end) {
            end -= 1;
        }
    }
    let mut name = raw[..end].to_vec();
    name.extend_from_slice(&suffix);
    OsString::from_vec(name)
}

fn publish(
    stage: &OwnedFd,
    from: &OsStr,
    dir: &OwnedFd,
    name: &OsStr,
    ext: &OsStr,
    out: &mut impl Write,
) -> io::Result<()> {
    let stat = fs::statat(stage, from, AtFlags::SYMLINK_NOFOLLOW)?;
    let kind = if FileType::from_raw_mode(stat.st_mode) == FileType::Directory {
        'd'
    } else {
        'f'
    };
    for attempt in 1..=1000 {
        let target = numbered(name, ext, attempt);
        match renameat_with(stage, from, dir, &target, RenameFlags::NOREPLACE) {
            Ok(()) => return writeln!(out, "A\t{kind}\t{}\t{}", hex(&target), label(&target)),
            Err(Errno::EXIST) => continue,
            Err(error) => return Err(error.into()),
        }
    }
    Err(ErrorKind::AlreadyExists.into())
}

pub(super) fn pack(path: &Path, out: &mut impl Write) -> io::Result<()> {
    let (dir, name) = source(path)?;
    let entry = openat(&dir, name, ENTRY_FLAGS, Mode::empty())?;
    let stage = tempfile::Builder::new()
        .prefix(".agenticos-archive-")
        .tempdir_in(fd_path(&dir))?;
    let stage_fd = open_dir(stage.path())?;
    let mut pack = Pack {
        writer: ZipWriter::new(File::create(stage.path().join("item"))?),
        ancestors: Vec::new(),
        count: 0,
    };
    pack.add(&entry, Path::new(name))?;
    pack.writer.finish().map_err(zip_error)?.sync_all()?;
    publish(
        &stage_fd,
        OsStr::new("item"),
        &dir,
        name,
        OsStr::new(".zip"),
        out,
    )
}

fn entry_path(name: &str) -> io::Result<PathBuf> {
    let path = Path::new(name);
    if !portable(name.as_bytes()) || name.len() > MAX_PATH {
        return Err(ErrorKind::InvalidData.into());
    }
    let mut safe = PathBuf::new();
    for component in path.components() {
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

pub(super) fn unpack(path: &Path, out: &mut impl Write) -> io::Result<()> {
    let (dir, name) = source(path)?;
    let base = name.as_bytes();
    let base = if base.len() > 4 && base[base.len() - 4..].eq_ignore_ascii_case(b".zip") {
        OsStr::from_bytes(&base[..base.len() - 4])
    } else {
        name
    };
    let base = if matches!(base.as_bytes(), b"." | b"..") {
        OsStr::new("Archive")
    } else {
        base
    };
    let mut archive = zip_reader(&dir, name)?;
    let available = fs::fstatvfs(&dir)?;
    let mut remaining = if available.f_blocks == 0 || available.f_frsize == 0 {
        u64::MAX
    } else {
        available.f_bavail.saturating_mul(available.f_frsize)
    };
    let stage = tempfile::Builder::new()
        .prefix(".agenticos-archive-")
        .tempdir_in(fd_path(&dir))?;
    let stage_fd = open_dir(stage.path())?;
    let root = stage.path().join("item");
    create_dir(&root)?;
    let mut links = Vec::new();
    let mut directory_times = Vec::new();
    for i in 0..archive.len() {
        let mut item = archive.by_index(i).map_err(zip_error)?;
        let safe = entry_path(item.name())?;
        let target = root.join(&safe);
        if item.is_dir() && !item.is_symlink() {
            create_dir_all(&target)?;
            if let Some(time) = unpack_time(item.last_modified()) {
                directory_times.push((target, time));
            }
            continue;
        }
        if safe.as_os_str().is_empty() {
            return Err(ErrorKind::InvalidData.into());
        }
        if item.is_symlink() {
            if item.size() > MAX_PATH as u64 {
                return Err(ErrorKind::FileTooLarge.into());
            }
            let mut data = Vec::new();
            (&mut item)
                .take(MAX_PATH as u64 + 1)
                .read_to_end(&mut data)?;
            let value = OsString::from_vec(data);
            if value.len() as u64 != item.size() || !safe_link(&safe, &value) {
                return Err(ErrorKind::InvalidData.into());
            }
            create_dir_all(target.parent().ok_or(ErrorKind::InvalidData)?)?;
            links.push((target, value));
            continue;
        }
        let mode = item.unix_mode().unwrap_or(0);
        if mode & 0o170000 != 0 && mode & 0o170000 != 0o100000 {
            return Err(ErrorKind::Unsupported.into());
        }
        let size = item.size();
        let modified = unpack_time(item.last_modified());
        remaining = remaining.checked_sub(size).ok_or(ErrorKind::StorageFull)?;
        create_dir_all(target.parent().ok_or(ErrorKind::InvalidData)?)?;
        let mut file = OpenOptions::new()
            .write(true)
            .create_new(true)
            .mode(item.unix_mode().unwrap_or(0o644) & 0o777)
            .open(&target)?;
        if io::copy(&mut item.take(size.saturating_add(1)), &mut file)? != size {
            return Err(ErrorKind::InvalidData.into());
        }
        if let Some(time) = modified {
            file.set_times(FileTimes::new().set_modified(time))?;
        }
    }
    // 先完成一般檔案與目錄；解析壓縮檔時永遠不經過封存內的符號連結。
    for (path, target) in &links {
        symlink(target, path)?;
    }
    for (path, time) in directory_times {
        File::open(path)?.set_times(FileTimes::new().set_modified(time))?;
    }
    let mut entries = std::fs::read_dir(&root)?;
    let first = entries.next().transpose()?;
    if let Some(single) = first.filter(|_| entries.next().is_none()) {
        let single_path = single.path();
        let kind = single.file_type()?;
        if kind.is_file()
            || (kind.is_dir()
                && links.iter().all(|(path, target)| {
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
            return publish(&open_dir(&root)?, &name, &dir, base, &extension, out);
        }
    }
    publish(
        &stage_fd,
        OsStr::new("item"),
        &dir,
        base,
        OsStr::new(""),
        out,
    )
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;
    use std::os::unix::fs::MetadataExt;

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
        listing(&zip, 0, &mut response)?;
        let text = String::from_utf8_lossy(&response);
        assert!(text.starts_with("Z\t0\t4\n") && text.contains("資料夾/子資料夾/連結"));
        unpack(&zip, &mut Vec::new())?;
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
                unpack(&archive, &mut Vec::new()).unwrap_err().kind(),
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
        assert!(unpack(&archive, &mut Vec::new()).is_err());
        assert_eq!(fs::read_dir(directory.path())?.count(), 1);
        Ok(())
    }
}
