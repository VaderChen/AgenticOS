//! Linux 檔案複製與移動，供檔案視窗和命令列共用。
use rustix::{
    fs::{
        CWD, Dir, FileType, Mode, OFlags, RenameFlags, Stat, fstat, openat, readlinkat,
        renameat_with,
    },
    io::Errno,
};
use std::{
    ffi::OsStr,
    fs::{DirBuilder, File, OpenOptions},
    io::{self, ErrorKind},
    os::{
        fd::{AsRawFd, OwnedFd},
        unix::{
            ffi::OsStrExt,
            fs::{DirBuilderExt, OpenOptionsExt, symlink},
        },
    },
    path::{Path, PathBuf},
};

type FileId = (u64, u64);

fn file_id(stat: &Stat) -> FileId {
    (stat.st_dev, stat.st_ino)
}

pub(super) fn fd_path(fd: &OwnedFd) -> PathBuf {
    Path::new("/proc/self/fd").join(fd.as_raw_fd().to_string())
}

pub(super) fn open_dir(path: &Path) -> io::Result<OwnedFd> {
    Ok(openat(
        CWD,
        path,
        OFlags::PATH | OFlags::DIRECTORY | OFlags::CLOEXEC,
        Mode::empty(),
    )?)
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

fn copy_entry(source: &OwnedFd, target: &Path, ancestors: &mut Vec<FileId>) -> io::Result<()> {
    let stat = fstat(source)?;
    match FileType::from_raw_mode(stat.st_mode) {
        FileType::RegularFile => {
            let mut input = File::open(fd_path(source))?;
            let mut output = OpenOptions::new()
                .write(true)
                .create_new(true)
                .mode(stat.st_mode & 0o777)
                .open(target)?;
            io::copy(&mut input, &mut output)?;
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
                let flags = OFlags::PATH | OFlags::NOFOLLOW | OFlags::CLOEXEC;
                let child = openat(source, name, flags, Mode::empty())?;
                copy_entry(
                    &child,
                    &target.join(OsStr::from_bytes(name.to_bytes())),
                    ancestors,
                )?;
            }
            ancestors.pop();
        }
        _ => return Err(ErrorKind::Unsupported.into()),
    }
    Ok(())
}

pub(super) fn transfer(source: &Path, folder: &Path, is_move: bool) -> io::Result<()> {
    let name = source.file_name().ok_or(ErrorKind::InvalidInput)?;
    let target = open_dir(folder)?;
    if is_move {
        return Ok(renameat_with(
            CWD,
            source,
            &target,
            name,
            RenameFlags::NOREPLACE,
        )?);
    }

    let flags = OFlags::PATH | OFlags::NOFOLLOW | OFlags::CLOEXEC;
    let entry = openat(CWD, source, flags, Mode::empty())?;
    match openat(&target, name, flags, Mode::empty()) {
        Ok(_) => return Err(ErrorKind::AlreadyExists.into()),
        Err(Errno::NOENT) => (),
        Err(error) => return Err(error.into()),
    }
    let stat = fstat(&entry)?;
    if FileType::from_raw_mode(stat.st_mode) == FileType::Directory {
        reject_descendant(&target, file_id(&stat))?;
    }

    // 暫存目錄在目的地磁碟上。完整複製後才由核心一次公開新名稱。
    let staged = tempfile::Builder::new()
        .prefix(".agenticos-copy-")
        .tempdir_in(fd_path(&target))?;
    let staging_dir = open_dir(staged.path())?;
    let mut ancestors = vec![file_id(&fstat(&staging_dir)?)];
    copy_entry(&entry, &staged.path().join("item"), &mut ancestors)?;
    Ok(renameat_with(
        &staging_dir,
        "item",
        &target,
        name,
        RenameFlags::NOREPLACE,
    )?)
}

pub(super) fn drop_into_folder(source: &Path, folder: &Path) -> io::Result<()> {
    match transfer(source, folder, true) {
        Err(err) if err.kind() == ErrorKind::CrossesDevices => transfer(source, folder, false),
        result => result,
    }
}
