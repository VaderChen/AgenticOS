//! 以檔案描述元核對 Linux 目錄走訪的掛載範圍。
use rustix::{
    fs::{self, Mode, OFlags, ResolveFlags},
    io::Errno,
};
use std::{
    ffi::CStr,
    fs::read_to_string,
    io::{self, ErrorKind},
    os::fd::{AsRawFd, BorrowedFd, OwnedFd},
};

pub fn mount_id(fd: &impl AsRawFd) -> io::Result<u64> {
    read_to_string(format!("/proc/self/fdinfo/{}", fd.as_raw_fd()))?
        .lines()
        .find_map(|line| line.strip_prefix("mnt_id:"))
        .and_then(|id| id.trim().parse().ok())
        .ok_or(ErrorKind::Unsupported.into())
}

#[derive(Clone, Copy)]
pub enum MountScope {
    Kernel,
    Descriptor(u64),
}

impl MountScope {
    pub const ENTRY: OFlags = OFlags::PATH.union(OFlags::NOFOLLOW).union(OFlags::CLOEXEC);

    pub fn starting_at(root: BorrowedFd<'_>) -> io::Result<Self> {
        match fs::openat2(
            root,
            c".",
            Self::ENTRY,
            Mode::empty(),
            ResolveFlags::NO_XDEV,
        ) {
            Ok(_) => Ok(Self::Kernel),
            // 舊核心或限制 openat2 的環境仍需識別同裝置的 bind mount。
            Err(Errno::NOSYS | Errno::INVAL | Errno::OPNOTSUPP | Errno::PERM) => mount_id(&root)
                .map(Self::Descriptor)
                .map_err(|_| io::Error::new(ErrorKind::Unsupported, "無法辨識起點的掛載範圍")),
            Err(error) => Err(error.into()),
        }
    }

    pub fn entry(self, parent: BorrowedFd<'_>, name: &CStr) -> io::Result<Option<OwnedFd>> {
        self.open(parent, name, Self::ENTRY)
    }

    pub fn open(self, parent: BorrowedFd<'_>, name: &CStr, flags: OFlags) -> io::Result<Option<OwnedFd>> {
        match self {
            Self::Kernel => match fs::openat2(
                parent,
                name,
                flags,
                Mode::empty(),
                ResolveFlags::NO_XDEV,
            ) {
                Ok(entry) => Ok(Some(entry)),
                Err(Errno::XDEV) => Ok(None),
                Err(error) => Err(error.into()),
            },
            Self::Descriptor(root) => {
                let entry = fs::openat(parent, name, flags, Mode::empty())?;
                Ok((mount_id(&entry)? == root).then_some(entry))
            }
        }
    }
}
