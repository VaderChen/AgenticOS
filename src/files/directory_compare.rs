//! 桌面、CLI 與 Agent 共用的唯讀資料夾比較。
use crate::{files::file_checksum::changed, files::file_compare};
use rustix::fs::{self, AtFlags, CWD, Dir, FileType, Mode, OFlags, Stat};
use serde::Serialize;
use std::fs::File;
#[cfg(target_os = "linux")]
use std::os::fd::AsRawFd;
mod page;
pub use page::{Row, cli, page};
use std::{
    collections::BTreeMap,
    ffi::OsStr,
    io,
    os::{
        fd::{AsFd, BorrowedFd, OwnedFd},
        unix::ffi::OsStrExt,
    },
    path::{Path, PathBuf},
};

const MAX_NAMES: usize = 32_768;
const MAX_DEPTH: usize = 40;
#[cfg(target_os = "linux")]
const ITEM: OFlags = OFlags::PATH.union(OFlags::NOFOLLOW).union(OFlags::CLOEXEC);
const DIRECTORY: OFlags = OFlags::RDONLY
    .union(OFlags::DIRECTORY)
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
    (stat.st_dev as u64, stat.st_ino)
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

// 逐層以資料夾描述元存取。Linux 先固定一般檔案，再以唯讀開啟，避免換檔時開到裝置。
// Darwin 逐層拒絕符號連結，開啟後及讀取完成時都重新核對版本。
fn open_checked(parent: &OwnedFd, name: &OsStr, stat: &Stat, folder: bool) -> io::Result<OwnedFd> {
    let fd = if folder {
        fs::openat(parent, name, DIRECTORY, Mode::empty())?
    } else {
        let flags = OFlags::RDONLY | OFlags::NONBLOCK | OFlags::NOCTTY | OFlags::CLOEXEC;
        #[cfg(target_os = "linux")]
        {
            let pinned = fs::openat(parent, name, ITEM, Mode::empty())?;
            if !same_revision(stat, &fs::fstat(&pinned)?) {
                return Err(changed());
            }
            fs::open(
                format!("/proc/self/fd/{}", pinned.as_raw_fd()),
                flags,
                Mode::empty(),
            )?
        }
        #[cfg(target_os = "macos")]
        {
            fs::openat(parent, name, flags | OFlags::NOFOLLOW, Mode::empty())?
        }
    };
    if !same_revision(stat, &fs::fstat(&fd)?) {
        return Err(changed());
    }
    Ok(fd)
}

struct Scan<F> {
    event: F,
    summary: Summary,
    names_remaining: usize,
    buffers: file_compare::ContentBuffers,
}

impl<F: FnMut(Event<'_>) -> io::Result<()>> Scan<F> {
    fn names(
        &mut self,
        folder: &OwnedFd,
        names: &mut BTreeMap<Box<OsStr>, u8>,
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
            // 名稱不再修改，索引只存位址與長度。一次查找就合併同名項目。
            *names.entry(OsStr::from_bytes(name).into()).or_default() |= side;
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
            path.push(name.as_ref());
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
        let [Ok(left), Ok(right)] =
            pair.map(|dir| fs::statat(dir, name, AtFlags::SYMLINK_NOFOLLOW))
        else {
            return self.report(path, Difference::Unchecked);
        };
        #[cfg(target_os = "macos")]
        if crate::data::reports::scan::offline(&left) || crate::data::reports::scan::offline(&right)
        {
            return self.report(path, Difference::Unchecked);
        }
        let kinds = [left.st_mode, right.st_mode].map(FileType::from_raw_mode);
        let difference = if kinds == [FileType::Directory; 2] {
            match (
                open_checked(pair[0], name, &left, true),
                open_checked(pair[1], name, &right, true),
            ) {
                (Ok(a), Ok(b)) => {
                    self.folder([&a, &b], path, depth + 1)?;
                    None
                }
                (Err(e), _) | (_, Err(e)) if e.kind() == io::ErrorKind::StaleNetworkFileHandle => {
                    return Err(e);
                }
                _ => Some(Difference::Unchecked),
            }
        } else {
            match self.non_directory(pair, name, &left, &right, kinds) {
                Ok(diff) => diff,
                Err(e)
                    if matches!(
                        e.kind(),
                        io::ErrorKind::StaleNetworkFileHandle | io::ErrorKind::Interrupted
                    ) =>
                {
                    return Err(e);
                }
                Err(_) => Some(Difference::Unchecked),
            }
        };
        verify(pair[0].as_fd(), name, &left)?;
        verify(pair[1].as_fd(), name, &right)?;
        if let Some(difference) = difference {
            self.report(path, difference)?;
        }
        Ok(())
    }
    fn non_directory(
        &mut self,
        pair: [&OwnedFd; 2],
        name: &OsStr,
        left: &Stat,
        right: &Stat,
        kinds: [FileType; 2],
    ) -> io::Result<Option<Difference>> {
        Ok(match kinds {
            [l, r] if l != r => Some(Difference::Type),
            [FileType::RegularFile, FileType::RegularFile] => {
                if left.st_size != right.st_size {
                    Some(Difference::Content)
                } else {
                    let mut a = File::from(open_checked(pair[0], name, left, false)?);
                    let mut b = File::from(open_checked(pair[1], name, right, false)?);
                    let equal = self.buffers.equal(&mut a, &mut b, left.st_size as u64)?;
                    if !same_revision(left, &fs::fstat(&a)?)
                        || !same_revision(right, &fs::fstat(&b)?)
                    {
                        return Err(changed());
                    }
                    (!equal).then_some(Difference::Content)
                }
            }
            [FileType::Symlink, FileType::Symlink] => {
                let a = fs::readlinkat(pair[0], name, Vec::new())?;
                let b = fs::readlinkat(pair[1], name, Vec::new())?;
                (a != b).then_some(Difference::LinkTarget)
            }
            _ => Some(Difference::Unchecked),
        })
    }
}

pub fn compare(
    left: &Path,
    right: &Path,
    expected_left: Option<(u64, u64)>,
    event: impl FnMut(Event<'_>) -> io::Result<()>,
) -> io::Result<Summary> {
    // 移除結尾的分隔符，避免以「連結/」繞過 O_NOFOLLOW。
    let left: PathBuf = left.components().collect();
    let right: PathBuf = right.components().collect();
    let open = |path: &Path| -> io::Result<_> {
        let folder = fs::openat(CWD, path, DIRECTORY, Mode::empty())?;
        let before = fs::fstat(&folder)?;
        #[cfg(target_os = "macos")]
        if crate::data::reports::scan::offline(&before) {
            return Err(io::Error::new(
                io::ErrorKind::InvalidInput,
                "請先下載此資料夾",
            ));
        }
        Ok((folder, before))
    };
    let (a, left_before) = open(&left)?;
    if expected_left.is_some_and(|id| id != identity(&left_before)) {
        return Err(changed());
    }
    let (b, right_before) = open(&right)?;
    let mut scan = Scan {
        event,
        summary: Summary::default(),
        names_remaining: MAX_NAMES,
        buffers: Default::default(),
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
