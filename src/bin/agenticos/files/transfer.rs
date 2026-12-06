//! Linux 檔案複製、移動與連結，供檔案視窗和命令列共用。
use rustix::{
    fs::{
        CWD, Dir, FileType, Mode, OFlags, RenameFlags, Stat, fstat, fstatfs, openat, readlinkat,
        renameat_with, symlinkat,
    },
    io::Errno,
};
use std::{
    ffi::{OsStr, OsString},
    fs::{DirBuilder, File, OpenOptions, read_link, read_to_string},
    io::{self, ErrorKind, Read},
    os::{
        fd::{AsFd, AsRawFd, OwnedFd},
        unix::{
            ffi::OsStrExt,
            fs::{DirBuilderExt, OpenOptionsExt, symlink},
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

pub(super) fn mount_id(fd: &impl AsRawFd) -> io::Result<u64> {
    read_to_string(format!("/proc/self/fdinfo/{}", fd.as_raw_fd()))?
        .lines()
        .find_map(|line| line.strip_prefix("mnt_id:"))
        .and_then(|id| id.trim().parse().ok())
        .ok_or(ErrorKind::Unsupported.into())
}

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

fn copy_entry(
    source: &OwnedFd,
    target: &Path,
    ancestors: &mut Vec<FileId>,
    watch: &mut Watch<'_>,
) -> io::Result<()> {
    emit(watch, Event::Checkpoint)?;
    let stat = fstat(source)?;
    match FileType::from_raw_mode(stat.st_mode) {
        FileType::RegularFile => {
            let mut input = File::open(fd_path(source))?;
            let mut output = OpenOptions::new()
                .write(true)
                .create_new(true)
                .mode(stat.st_mode & 0o777)
                .open(target)?;
            if watch.is_none() {
                io::copy(&mut input, &mut output)?;
            } else {
                const SEGMENT: u64 = 1024 * 1024;
                loop {
                    let copied = io::copy(&mut input.by_ref().take(SEGMENT), &mut output)?;
                    emit(watch, Event::Copied(copied))?;
                    if copied < SEGMENT {
                        break;
                    }
                }
            }
            super::tags::copy(source, target)?;
        }
        FileType::Symlink => {
            let link = readlinkat(source, "", Vec::new())?;
            symlink(OsStr::from_bytes(link.as_bytes()), target)?;
        }
        FileType::Directory => {
            let id = file_id(&stat);
            if ancestors.contains(&id) {
                return Err(Errno::LOOP.into());
            }
            DirBuilder::new()
                .mode(0o700 | (stat.st_mode & 0o077))
                .create(target)?;
            super::tags::copy(source, target)?;
            ancestors.push(id);
            let listing = openat(
                source,
                ".",
                OFlags::RDONLY | OFlags::DIRECTORY | OFlags::CLOEXEC,
                Mode::empty(),
            )?;
            for entry in Dir::new(listing)? {
                let entry = entry?;
                let name = entry.file_name();
                if matches!(name.to_bytes(), b"." | b"..") {
                    continue;
                }
                let child = openat(source, name, ITEM_FLAGS, Mode::empty())?;
                copy_entry(
                    &child,
                    &target.join(OsStr::from_bytes(name.to_bytes())),
                    ancestors,
                    watch,
                )?;
            }
            ancestors.pop();
        }
        _ => return Err(ErrorKind::Unsupported.into()),
    }
    Ok(())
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
    // 暫存目錄與目的地在同一掛載點，複製完成後以更名一次公開。
    let staged = tempfile::Builder::new()
        .prefix(".agenticos-copy-")
        .tempdir_in(fd_path(target))?;
    let staging_dir = open_dir(staged.path())?;
    let mut ancestors = vec![file_id(&fstat(&staging_dir)?)];
    copy_entry(entry, &staged.path().join("item"), &mut ancestors, watch)?;
    Ok((staged, staging_dir))
}

pub(super) fn transfer(source: &Path, folder: &Path, is_move: bool) -> io::Result<()> {
    transfer_observed(source, folder, is_move, false, &mut None)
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
        if keep_both {
            let (parent, name) = open_parent(source)?;
            if file_id(&fstat(&parent)?) == file_id(&fstat(&target)?) {
                openat(&parent, name, ITEM_FLAGS, Mode::empty())?;
                return Ok(());
            }
            return publish(&parent, name, &target, name, true, watch);
        }
        return publish(&CWD, source.as_os_str(), &target, name, keep_both, watch);
    }

    let entry = openat(CWD, source, ITEM_FLAGS, Mode::empty())?;
    if !keep_both {
        match openat(&target, name, ITEM_FLAGS, Mode::empty()) {
            Ok(_) => return Err(ErrorKind::AlreadyExists.into()),
            Err(Errno::NOENT) => (),
            Err(error) => return Err(error.into()),
        }
    }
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

pub(super) fn make_symlink(source: &Path) -> io::Result<PathBuf> {
    let (parent, name) = open_parent(source)?;
    let entry = openat(&parent, name, ITEM_FLAGS, Mode::empty())?;
    let directory = FileType::from_raw_mode(fstat(&entry)?.st_mode) == FileType::Directory;
    let limit = (fstatfs(&parent)?.f_namelen as usize).min(255);
    let target = read_link(fd_path(&parent))?.join(name);
    for attempt in 1..=1000 {
        let candidate = sibling_name(name, directory, "link", attempt, limit)?;
        match symlinkat(&target, &parent, &candidate) {
            Ok(()) => return Ok(source.with_file_name(candidate)),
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
    match transfer_observed(source, folder, true, false, watch) {
        Err(err) if err.kind() == ErrorKind::CrossesDevices => {
            transfer_observed(source, folder, false, false, watch)
        }
        result => result,
    }
}
