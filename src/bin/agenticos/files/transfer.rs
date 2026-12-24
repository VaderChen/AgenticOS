//! Linux 檔案複製、移動與連結，供檔案視窗和命令列共用。
#[path = "cross_move.rs"]
mod cross_move;
use cross_move::{MoveCopy, MoveEntry};
use rustix::{
    fs::{
        CWD, Dir, FileType, Mode, OFlags, RenameFlags, SeekFrom, Stat, fstat, fstatfs,
        ioctl_ficlone, mkdirat, openat, readlinkat, renameat_with, seek, symlinkat,
    },
    io::Errno,
};
use std::{
    ffi::{OsStr, OsString},
    fs::{DirBuilder, File, OpenOptions, read_link},
    io::{self, ErrorKind, Read},
    ops::Range,
    os::{
        fd::{AsFd, AsRawFd, OwnedFd},
        unix::{
            ffi::OsStrExt,
            fs::{DirBuilderExt, FileExt, OpenOptionsExt, symlink},
        },
    },
    path::{Path, PathBuf},
};

type FileId = (u64, u64);
const ITEM_FLAGS: OFlags = OFlags::PATH.union(OFlags::NOFOLLOW).union(OFlags::CLOEXEC);

pub(super) enum Event {
    Checkpoint,
    RootSize(u64),
    Copied(u64),
}

pub(super) trait Observer {
    fn update(&mut self, event: Event) -> io::Result<()>;
}

type Watch<'a> = Option<&'a mut dyn Observer>;

fn emit(watch: &mut Watch<'_>, event: Event) -> io::Result<()> {
    if let Some(observer) = watch {
        observer.update(event)?;
    }
    Ok(())
}

fn file_id(stat: &Stat) -> FileId {
    (stat.st_dev, stat.st_ino)
}

pub(super) fn fd_path(fd: &impl AsRawFd) -> PathBuf {
    Path::new("/proc/self/fd").join(fd.as_raw_fd().to_string())
}

pub(super) use agenticos::files::mount_scope::mount_id;

pub(super) fn open_dir(path: &Path) -> io::Result<OwnedFd> {
    Ok(openat(
        CWD,
        path,
        OFlags::PATH | OFlags::DIRECTORY | OFlags::CLOEXEC,
        Mode::empty(),
    )?)
}

pub(super) fn open_parent(path: &Path) -> io::Result<(OwnedFd, &OsStr)> {
    let name = path.file_name().ok_or(ErrorKind::InvalidInput)?;
    let parent = path
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .unwrap_or(Path::new("."));
    Ok((open_dir(parent)?, name))
}

pub(super) fn name_with_suffix(base: &OsStr, suffix: &[u8], limit: usize) -> OsString {
    let raw = base.as_bytes();
    let mut end = raw.len().min(limit.saturating_sub(suffix.len()));
    if let Some(text) = base.to_str() {
        while !text.is_char_boundary(end) {
            end -= 1;
        }
    }
    let mut name = OsString::from(OsStr::from_bytes(&raw[..end]));
    name.push(OsStr::from_bytes(suffix));
    name
}

fn reject_descendant(folder: &OwnedFd, source: FileId) -> io::Result<()> {
    let flags = OFlags::PATH | OFlags::DIRECTORY | OFlags::CLOEXEC;
    let mut current = openat(folder, ".", flags, Mode::empty())?;
    loop {
        let here = file_id(&fstat(&current)?);
        if here == source {
            return Err(ErrorKind::InvalidInput.into());
        }
        let parent = openat(&current, "..", flags, Mode::empty())?;
        if file_id(&fstat(&parent)?) == here {
            return Ok(());
        }
        current = parent;
    }
}

fn copy_bytes(mut input: impl Read, output: &mut File, watch: &mut Watch<'_>) -> io::Result<u64> {
    if watch.is_none() {
        return io::copy(&mut input, output);
    }
    const SEGMENT: u64 = 1024 * 1024;
    let mut total = 0;
    loop {
        let copied = io::copy(&mut input.by_ref().take(SEGMENT), output)?;
        emit(watch, Event::Copied(copied))?;
        total += copied;
        if copied < SEGMENT {
            return Ok(total);
        }
    }
}

fn data_extent(input: &File, position: u64, size: u64) -> rustix::io::Result<Range<u64>> {
    let start = match seek(input, SeekFrom::Data(position)) {
        Ok(start) => start.min(size),
        Err(Errno::NXIO) => size,
        Err(error) => return Err(error),
    };
    if start == size {
        return Ok(size..size);
    }
    let end = seek(input, SeekFrom::Hole(start))?.min(size);
    if start < position || end <= start {
        return Err(Errno::STALE);
    }
    Ok(start..end)
}

fn copy_sparse(
    input: &mut File,
    output: &mut File,
    stat: &Stat,
    size: u64,
    watch: &mut Watch<'_>,
) -> io::Result<bool> {
    let mut extent = match data_extent(input, 0, size) {
        Ok(extent) => extent,
        Err(Errno::INVAL | Errno::OPNOTSUPP | Errno::NOSYS | Errno::SPIPE) => {
            if let Err(error) = seek(&*input, SeekFrom::Start(0))
                && error != Errno::SPIPE
            {
                return Err(error.into());
            }
            return Ok(false);
        }
        Err(error) => return Err(error.into()),
    };
    // 虛擬檔案可能回報固定長度。沒有資料區段時先確認邏輯檔尾可讀。
    if extent.start == size {
        let mut last = [0];
        if !matches!(input.read_at(&mut last, size - 1), Ok(1)) || last[0] != 0 {
            seek(&*input, SeekFrom::Start(0))?;
            return Ok(false);
        }
    } else if extent == (0..size) {
        seek(&*input, SeekFrom::Start(0))?;
        return Ok(false);
    }
    let mut position = 0;
    loop {
        if extent.start > position {
            emit(watch, Event::Copied(extent.start - position))?;
        }
        if extent.is_empty() {
            break;
        }
        seek(&*input, SeekFrom::Start(extent.start))?;
        seek(&*output, SeekFrom::Start(extent.start))?;
        let bytes = extent.end - extent.start;
        if copy_bytes((&mut *input).take(bytes), output, watch)? != bytes {
            return Err(Errno::STALE.into());
        }
        position = extent.end;
        if position == size {
            break;
        }
        extent = data_extent(input, position, size)?;
    }
    let after = fstat(&*input)?;
    if after.st_size != stat.st_size
        || after.st_mtime != stat.st_mtime
        || after.st_mtime_nsec != stat.st_mtime_nsec
        || after.st_ctime != stat.st_ctime
        || after.st_ctime_nsec != stat.st_ctime_nsec
    {
        return Err(Errno::STALE.into());
    }
    output.set_len(size)?;
    Ok(true)
}

fn copy_regular(
    input: &mut File,
    output: &mut File,
    stat: &Stat,
    watch: &mut Watch<'_>,
) -> io::Result<()> {
    let size = u64::try_from(stat.st_size).unwrap_or(0);
    if size > 0 {
        match ioctl_ficlone(&*output, &*input) {
            Ok(()) => return emit(watch, Event::Copied(output.metadata()?.len())),
            Err(
                Errno::OPNOTSUPP
                | Errno::NOTTY
                | Errno::XDEV
                | Errno::INVAL
                | Errno::NOSYS
                | Errno::BADF
                | Errno::PERM
                | Errno::TXTBSY,
            ) => (),
            Err(error) => return Err(error.into()),
        }
        if u64::try_from(stat.st_blocks)
            .unwrap_or(u64::MAX)
            .saturating_mul(512)
            < size
            && copy_sparse(input, output, stat, size, watch)?
        {
            return Ok(());
        }
    }
    copy_bytes(input, output, watch)?;
    Ok(())
}

fn copy_entry(
    source: &OwnedFd,
    target: &Path,
    ancestors: &mut Vec<FileId>,
    watch: &mut Watch<'_>,
    mut movement: Option<&mut MoveCopy>,
) -> io::Result<Option<MoveEntry>> {
    emit(watch, Event::Checkpoint)?;
    let stat = fstat(source)?;
    let mut children = Vec::new();
    match FileType::from_raw_mode(stat.st_mode) {
        FileType::RegularFile => {
            let linked = movement
                .as_mut()
                .map_or(Ok(false), |record| record.link(&stat, target))?;
            if !linked {
                let mut input = File::open(fd_path(source))?;
                let mut output = OpenOptions::new()
                    .write(true)
                    .create_new(true)
                    .mode(if movement.is_some() { 0o600 } else { stat.st_mode & 0o777 })
                    .open(target)?;
                copy_regular(&mut input, &mut output, &stat, watch)?;
                if movement.is_some() {
                    cross_move::finish_file(&input, &output, &stat)?;
                } else {
                    super::tags::copy(source, target)?;
                }
            }
        }
        FileType::Symlink => {
            let link = readlinkat(source, "", Vec::new())?;
            symlink(OsStr::from_bytes(link.as_bytes()), target)?;
            if movement.is_some() {
                cross_move::finish_symlink(target, &stat)?;
            }
        }
        FileType::Directory => {
            let id = file_id(&stat);
            if ancestors.contains(&id) {
                return Err(Errno::LOOP.into());
            }
            DirBuilder::new()
                .mode(0o700 | (stat.st_mode & 0o077))
                .create(target)?;
            if movement.is_none() {
                super::tags::copy(source, target)?;
            }
            ancestors.push(id);
            let mut listing = Dir::new(openat(
                source,
                ".",
                OFlags::RDONLY | OFlags::DIRECTORY | OFlags::CLOEXEC,
                Mode::empty(),
            )?)?;
            for entry in listing.by_ref() {
                let entry = entry?;
                let name = entry.file_name();
                if matches!(name.to_bytes(), b"." | b"..") {
                    continue;
                }
                let child = match &movement {
                    Some(record) => record.open(source, name)?,
                    None => openat(source, name, ITEM_FLAGS, Mode::empty())?,
                };
                let filename = OsStr::from_bytes(name.to_bytes());
                let recorded = copy_entry(
                    &child,
                    &target.join(filename),
                    ancestors,
                    watch,
                    movement.as_deref_mut(),
                )?;
                if let Some(recorded) = recorded {
                    children.push((filename.to_owned(), recorded));
                }
            }
            ancestors.pop();
            if movement.is_some() {
                cross_move::finish_metadata(listing.fd()?, &File::open(target)?, &stat)?;
            }
        }
        _ => return Err(ErrorKind::Unsupported.into()),
    }
    movement.map(|_| MoveEntry::record(source, &stat, children)).transpose()
}

fn stage_copy(
    entry: &OwnedFd,
    stat: &Stat,
    target: &OwnedFd,
    watch: &mut Watch<'_>,
) -> io::Result<(tempfile::TempDir, OwnedFd)> {
    match FileType::from_raw_mode(stat.st_mode) {
        FileType::Directory => reject_descendant(target, file_id(stat))?,
        FileType::RegularFile => emit(
            watch,
            Event::RootSize(u64::try_from(stat.st_size).unwrap_or(0)),
        )?,
        _ => (),
    }
    let (staged, staging_dir) = copy_stage(target)?;
    let mut ancestors = vec![file_id(&fstat(&staging_dir)?)];
    copy_entry(entry, &staged.path().join("item"), &mut ancestors, watch, None)?;
    Ok((staged, staging_dir))
}

fn copy_stage(target: &OwnedFd) -> io::Result<(tempfile::TempDir, OwnedFd)> {
    // 暫存目錄與目的地在同一掛載點，複製完成後以更名一次公開。
    let staged = tempfile::Builder::new()
        .prefix(".agenticos-copy-")
        .tempdir_in(fd_path(target))?;
    let staging_dir = open_dir(staged.path())?;
    Ok((staged, staging_dir))
}

pub(super) fn transfer(source: &Path, folder: &Path, is_move: bool) -> io::Result<()> {
    transfer_observed(source, folder, is_move, false, &mut None)
}

pub(super) fn source_retained(error: &io::Error) -> bool {
    error.get_ref().is_some_and(|source| source.is::<cross_move::PublishedMove>())
}

fn require_unused_name(target: &OwnedFd, name: &OsStr, keep_both: bool) -> io::Result<()> {
    if keep_both {
        return Ok(());
    }
    match openat(target, name, ITEM_FLAGS, Mode::empty()) {
        Ok(_) => Err(ErrorKind::AlreadyExists.into()),
        Err(Errno::NOENT) => Ok(()),
        Err(error) => Err(error.into()),
    }
}

pub(super) fn transfer_observed(
    source: &Path,
    folder: &Path,
    is_move: bool,
    keep_both: bool,
    watch: &mut Watch<'_>,
) -> io::Result<()> {
    emit(watch, Event::Checkpoint)?;
    let name = source.file_name().ok_or(ErrorKind::InvalidInput)?;
    let target = open_dir(folder)?;
    if is_move {
        let result = if keep_both {
            let (parent, name) = open_parent(source)?;
            if file_id(&fstat(&parent)?) == file_id(&fstat(&target)?) {
                openat(&parent, name, ITEM_FLAGS, Mode::empty())?;
                return Ok(());
            }
            publish(&parent, name, &target, name, true, watch)
        } else {
            publish(&CWD, source.as_os_str(), &target, name, false, watch)
        };
        return match result {
            Err(error) if error.kind() == ErrorKind::CrossesDevices => {
                cross_move::move_item(source, &target, keep_both, watch)
            }
            result => result,
        };
    }

    let entry = openat(CWD, source, ITEM_FLAGS, Mode::empty())?;
    require_unused_name(&target, name, keep_both)?;
    let (_staged, staging_dir) = stage_copy(&entry, &fstat(&entry)?, &target, watch)?;
    publish(&staging_dir, OsStr::new("item"), &target, name, keep_both, watch)
}

fn publish(
    from: &impl AsFd,
    entry: &OsStr,
    target: &OwnedFd,
    name: &OsStr,
    keep_both: bool,
    watch: &mut Watch<'_>,
) -> io::Result<()> {
    emit(watch, Event::Checkpoint)?;
    match renameat_with(from, entry, target, name, RenameFlags::NOREPLACE) {
        Err(Errno::EXIST) if keep_both => {
            let source = openat(from, entry, ITEM_FLAGS, Mode::empty())?;
            let directory = FileType::from_raw_mode(fstat(&source)?.st_mode) == FileType::Directory;
            publish_sibling(from, entry, target, name, directory, watch).map(|_| ())
        }
        result => Ok(result?),
    }
}

pub(super) fn create_group(directory: &Path, name: &OsStr) -> io::Result<(OwnedFd, OwnedFd)> {
    let parent = open_dir(directory)?;
    // 先開啟準備好的目錄，再公開名稱。後續只使用描述元，避免被同名路徑改指。
    let pending = tempfile::Builder::new()
        .prefix(".agenticos-group-")
        .tempdir_in(fd_path(&parent))?;
    let staging = open_dir(pending.path())?;
    mkdirat(&staging, "folder", Mode::from_raw_mode(0o777))?;
    let folder = openat(
        &staging, "folder", OFlags::PATH | OFlags::DIRECTORY | OFlags::NOFOLLOW | OFlags::CLOEXEC,
        Mode::empty(),
    )?;
    renameat_with(&staging, "folder", &parent, name, RenameFlags::NOREPLACE)?;
    Ok((parent, folder))
}

pub(super) fn move_group_item(
    parent: &OwnedFd, name: &OsStr, folder: &OwnedFd, mut watch: Watch<'_>,
) -> io::Result<()> {
    // 項目和新資料夾都在同一個來源目錄中。掛載點不能更名時留在原處。
    publish(parent, name, folder, name, false, &mut watch)
}

fn sibling_name(
    name: &OsStr,
    directory: bool,
    label: &str,
    attempt: usize,
    limit: usize,
) -> io::Result<OsString> {
    let mut suffix = if attempt == 1 {
        format!(" ({label})").into_bytes()
    } else {
        format!(" ({label} {attempt})").into_bytes()
    };
    if suffix.len() >= limit {
        return Err(Errno::NAMETOOLONG.into());
    }
    let path = Path::new(name);
    let base = match path.extension() {
        Some(ext) if !directory && ext.len() + suffix.len() + 1 < limit => {
            suffix.push(b'.');
            suffix.extend_from_slice(ext.as_bytes());
            path.file_stem().unwrap_or(name)
        }
        _ => name,
    };
    Ok(name_with_suffix(base, &suffix, limit))
}

pub(super) fn duplicate(source: &Path) -> io::Result<PathBuf> {
    duplicate_observed(source, &mut None)
}

pub(super) fn duplicate_observed(source: &Path, watch: &mut Watch<'_>) -> io::Result<PathBuf> {
    emit(watch, Event::Checkpoint)?;
    let (parent, name) = open_parent(source)?;
    let entry = openat(&parent, name, ITEM_FLAGS, Mode::empty())?;
    let stat = fstat(&entry)?;
    let directory = FileType::from_raw_mode(stat.st_mode) == FileType::Directory;
    let (_staged, from) = stage_copy(&entry, &stat, &parent, watch)?;
    let name = publish_sibling(&from, OsStr::new("item"), &parent, name, directory, watch)?;
    Ok(source.with_file_name(name))
}

fn publish_sibling(
    from: &impl AsFd,
    entry: &OsStr,
    target: &OwnedFd,
    name: &OsStr,
    directory: bool,
    watch: &mut Watch<'_>,
) -> io::Result<OsString> {
    let limit = (fstatfs(target)?.f_namelen as usize).min(255);
    for attempt in 1..=1000 {
        emit(watch, Event::Checkpoint)?;
        let candidate = sibling_name(name, directory, "copy", attempt, limit)?;
        match renameat_with(from, entry, target, &candidate, RenameFlags::NOREPLACE) {
            Ok(()) => return Ok(candidate),
            Err(Errno::EXIST) => continue,
            Err(error) => return Err(error.into()),
        }
    }
    Err(ErrorKind::AlreadyExists.into())
}

pub(super) fn make_symlink(source: &Path, folder: Option<&Path>) -> io::Result<PathBuf> {
    let (parent, name) = open_parent(source)?;
    let entry = openat(&parent, name, ITEM_FLAGS, Mode::empty())?;
    let directory = FileType::from_raw_mode(fstat(&entry)?.st_mode) == FileType::Directory;
    let target = read_link(fd_path(&parent))?.join(name);
    let destination = folder.map(open_dir).transpose()?;
    let destination_fd = destination.as_ref().unwrap_or(&parent);
    let limit = (fstatfs(destination_fd)?.f_namelen as usize).min(255);
    for attempt in 1..=1000 {
        let candidate = sibling_name(name, directory, "link", attempt, limit)?;
        match symlinkat(&target, destination_fd, &candidate) {
            Ok(()) => {
                return Ok(match folder {
                    Some(dir) => dir.join(candidate),
                    None => source.with_file_name(candidate),
                });
            }
            Err(Errno::EXIST) => continue,
            Err(error) => return Err(error.into()),
        }
    }
    Err(ErrorKind::AlreadyExists.into())
}

pub(super) fn drop_into_folder(
    source: &Path,
    folder: &Path,
    watch: &mut Watch<'_>,
) -> io::Result<()> {
    let name = source.file_name().ok_or(ErrorKind::InvalidInput)?;
    let target = open_dir(folder)?;
    // 一般拖放跨掛載點時沿用複製。剪下貼上和「移動到資料夾」走明確的移動流程。
    match publish(&CWD, source.as_os_str(), &target, name, false, watch) {
        Err(err) if err.kind() == ErrorKind::CrossesDevices => {
            transfer_observed(source, folder, false, false, watch)
        }
        result => result,
    }
}
