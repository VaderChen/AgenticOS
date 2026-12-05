//! 桌面、CLI 與 Agent 共用的唯讀資料夾比較。
use crate::{file_checksum::changed, file_compare};
use rustix::fs::{self, AtFlags, CWD, Dir, FileType, Mode, OFlags, Stat};
use serde::Serialize;
use std::{
    collections::BTreeMap,
    ffi::{OsStr, OsString},
    io,
    os::{
        fd::{AsFd, AsRawFd, BorrowedFd, OwnedFd},
        unix::ffi::OsStrExt,
    },
    path::{Path, PathBuf},
};

const MAX_NAMES: usize = 32_768;
const MAX_DEPTH: usize = 40;
const ITEM: OFlags = OFlags::PATH.union(OFlags::NOFOLLOW).union(OFlags::CLOEXEC);
const DIRECTORY: OFlags = OFlags::DIRECTORY
    .union(OFlags::NOFOLLOW)
    .union(OFlags::CLOEXEC);

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Difference {
    LeftOnly,
    RightOnly,
    Content,
    Type,
    LinkTarget,
    Unchecked,
}

impl Difference {
    pub fn code(self) -> char {
        match self {
            Self::LeftOnly => 'l',
            Self::RightOnly => 'r',
            Self::Content => 'c',
            Self::Type => 't',
            Self::LinkTarget => 's',
            Self::Unchecked => 'u',
        }
    }
}

#[derive(Default, Debug, Serialize)]
pub struct Summary {
    pub scanned: usize,
    pub differences: usize,
    pub unchecked: usize,
    pub limited: bool,
    pub equal: Option<bool>,
}

pub enum Event<'a> {
    Progress(usize),
    Difference(&'a Path, Difference),
}

fn identity(stat: &Stat) -> (u64, u64) {
    (stat.st_dev, stat.st_ino)
}

fn same_revision(a: &Stat, b: &Stat) -> bool {
    identity(a) == identity(b)
        && a.st_mode == b.st_mode
        && a.st_size == b.st_size
        && (a.st_mtime, a.st_mtime_nsec, a.st_ctime, a.st_ctime_nsec)
            == (b.st_mtime, b.st_mtime_nsec, b.st_ctime, b.st_ctime_nsec)
}

fn verify(fd: BorrowedFd<'_>, name: &OsStr, before: &Stat) -> io::Result<()> {
    let current = fs::statat(fd, name, AtFlags::SYMLINK_NOFOLLOW).map_err(|err| {
        if err == rustix::io::Errno::NOENT {
            changed()
        } else {
            err.into()
        }
    })?;
    if !same_revision(before, &current) {
        return Err(changed());
    }
    Ok(())
}

struct Scan<F> {
    event: F,
    summary: Summary,
    names_remaining: usize,
}

impl<F: FnMut(Event<'_>) -> io::Result<()>> Scan<F> {
    fn names(
        &mut self,
        folder: &OwnedFd,
        names: &mut BTreeMap<OsString, u8>,
        side: u8,
    ) -> io::Result<()> {
        for entry in Dir::read_from(folder)? {
            let entry = entry?;
            let name = entry.file_name().to_bytes();
            if matches!(name, b"." | b"..") {
                continue;
            }
            if self.names_remaining == 0 {
                self.summary.limited = true;
                break;
            }
            self.names_remaining -= 1;
            *names.entry(OsStr::from_bytes(name).to_owned()).or_default() |= side;
        }
        Ok(())
    }

    fn report(&mut self, path: &Path, difference: Difference) -> io::Result<()> {
        if difference == Difference::Unchecked {
            self.summary.unchecked += 1;
        } else {
            self.summary.differences += 1;
        }
        (self.event)(Event::Difference(path, difference))
    }

    fn folder(&mut self, pair: [&OwnedFd; 2], path: &mut PathBuf, depth: usize) -> io::Result<()> {
        if depth == MAX_DEPTH {
            return self.report(path, Difference::Unchecked);
        }
        let mut names = BTreeMap::new();
        for (index, folder) in pair.iter().enumerate() {
            if let Err(error) = self.names(folder, &mut names, 1 << index) {
                return if depth == 0 {
                    Err(error)
                } else {
                    self.report(path, Difference::Unchecked)
                };
            }
            if self.summary.limited {
                return Ok(());
            }
        }
        for (name, sides) in names {
            path.push(&name);
            self.summary.scanned += 1;
            (self.event)(Event::Progress(self.summary.scanned))?;
            match sides {
                1 => self.report(path, Difference::LeftOnly)?,
                2 => self.report(path, Difference::RightOnly)?,
                _ => self.item(pair, &name, path, depth)?,
            }
            path.pop();
            if self.summary.limited {
                break;
            }
        }
        Ok(())
    }

    fn item(
        &mut self,
        pair: [&OwnedFd; 2],
        name: &OsStr,
        path: &mut PathBuf,
        depth: usize,
    ) -> io::Result<()> {
        let opened = pair.map(|dir| -> io::Result<_> {
            let fd = fs::openat(dir, name, ITEM, Mode::empty())?;
            let before = fs::fstat(&fd)?;
            Ok((fd, before, FileType::from_raw_mode(before.st_mode)))
        });
        let [Ok((a, left, left_type)), Ok((b, right, right_type))] = opened else {
            return self.report(path, Difference::Unchecked);
        };
        let difference = match (left_type, right_type) {
            (l, r) if l != r => Some(Difference::Type),
            (FileType::Directory, FileType::Directory) => {
                match [&a, &b].map(|fd| fs::openat(fd, ".", DIRECTORY, Mode::empty())) {
                    [Ok(a), Ok(b)] => {
                        self.folder([&a, &b], path, depth + 1)?;
                        None
                    }
                    _ => Some(Difference::Unchecked),
                }
            }
            (FileType::RegularFile, FileType::RegularFile) => {
                let result = if left.st_size == right.st_size {
                    let proc_path =
                        |fd: &OwnedFd| Path::new("/proc/self/fd").join(fd.as_raw_fd().to_string());
                    file_compare::compare(&proc_path(&a), &proc_path(&b), None, |_, _| Ok(()))
                        .map(|result| result.equal)
                } else {
                    Ok(false)
                };
                match result {
                    Ok(true) => None,
                    Ok(false) => Some(Difference::Content),
                    Err(error) if error.kind() == io::ErrorKind::StaleNetworkFileHandle => {
                        return Err(error);
                    }
                    Err(_) => Some(Difference::Unchecked),
                }
            }
            (FileType::Symlink, FileType::Symlink) => {
                match [&a, &b].map(|fd| fs::readlinkat(fd, "", Vec::new())) {
                    [Ok(a), Ok(b)] => (a != b).then_some(Difference::LinkTarget),
                    _ => Some(Difference::Unchecked),
                }
            }
            _ => Some(Difference::Unchecked),
        };
        verify(pair[0].as_fd(), name, &left)?;
        verify(pair[1].as_fd(), name, &right)?;
        if let Some(difference) = difference {
            self.report(path, difference)?;
        }
        Ok(())
    }
}

pub fn compare(
    left: &Path,
    right: &Path,
    expected_left: Option<(u64, u64)>,
    event: impl FnMut(Event<'_>) -> io::Result<()>,
) -> io::Result<Summary> {
    let open = |path: &Path| -> io::Result<_> {
        let folder = fs::openat(CWD, path, DIRECTORY, Mode::empty())?;
        let before = fs::fstat(&folder)?;
        Ok((folder, before))
    };
    let (a, left_before) = open(left)?;
    if expected_left.is_some_and(|id| id != identity(&left_before)) {
        return Err(changed());
    }
    let (b, right_before) = open(right)?;
    let mut scan = Scan {
        event,
        summary: Summary::default(),
        names_remaining: MAX_NAMES,
    };
    (scan.event)(Event::Progress(0))?;
    scan.folder([&a, &b], &mut PathBuf::new(), 0)?;
    verify(CWD, left.as_os_str(), &left_before)?;
    verify(CWD, right.as_os_str(), &right_before)?;
    let mut summary = scan.summary;
    summary.equal = if summary.differences > 0 {
        Some(false)
    } else if summary.unchecked == 0 && !summary.limited {
        Some(true)
    } else {
        None
    };
    Ok(summary)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{fs as stdfs, io::ErrorKind, os::unix::fs::symlink};

    #[test]
    fn reports_exact_binary_link_and_type_differences() -> io::Result<()> {
        let root = tempfile::tempdir()?;
        let left = root.path().join("left");
        let right = root.path().join("right");
        for folder in [&left, &right] {
            stdfs::create_dir_all(folder.join("巢狀"))?;
            stdfs::write(folder.join("巢狀/same"), [0, 255])?;
            symlink("..", folder.join("cycle"))?;
        }
        assert_eq!(compare(&left, &right, None, |_| Ok(()))?.equal, Some(true));

        stdfs::write(left.join("巢狀/bin"), [0, 1])?;
        stdfs::write(right.join("巢狀/bin"), [0, 2])?;
        stdfs::create_dir_all(left.join("only-left/child"))?;
        stdfs::write(right.join(".only-right"), [])?;
        stdfs::write(left.join("type"), [])?;
        stdfs::create_dir(right.join("type"))?;
        symlink("missing-a", left.join("link"))?;
        symlink("missing-b", right.join("link"))?;
        let mut rows = BTreeMap::new();
        let summary = compare(&left, &right, None, |event| {
            if let Event::Difference(path, difference) = event {
                rows.insert(path.to_owned(), difference);
            }
            Ok(())
        })?;
        assert_eq!(summary.equal, Some(false));
        assert_eq!(summary.differences, 5);
        assert_eq!(summary.unchecked, 0);
        assert_eq!(rows[Path::new("巢狀/bin")], Difference::Content);
        assert_eq!(rows[Path::new("only-left")], Difference::LeftOnly);
        assert_eq!(rows[Path::new(".only-right")], Difference::RightOnly);
        assert_eq!(rows[Path::new("type")], Difference::Type);
        assert_eq!(rows[Path::new("link")], Difference::LinkTarget);
        Ok(())
    }

    #[test]
    fn rejects_a_replaced_root_and_honours_cancellation() -> io::Result<()> {
        let root = tempfile::tempdir()?;
        let left = root.path().join("left");
        let right = root.path().join("right");
        for folder in [&left, &right] {
            stdfs::create_dir(folder)?;
            stdfs::write(folder.join("file"), [1])?;
        }
        let cancelled = compare(&left, &right, None, |_| Err(ErrorKind::Interrupted.into()));
        assert_eq!(cancelled.unwrap_err().kind(), ErrorKind::Interrupted);
        let changed = compare(&left, &right, None, |event| {
            if let Event::Progress(1) = event {
                stdfs::rename(&left, root.path().join("old"))?;
                stdfs::create_dir(&left)?;
            }
            Ok(())
        });
        assert_eq!(
            changed.unwrap_err().kind(),
            ErrorKind::StaleNetworkFileHandle
        );
        Ok(())
    }
}
