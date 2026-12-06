//! 標籤存放於檔案系統的擴充屬性。各色獨立寫入，保留同時進行的其他標籤變更。
use super::transfer::fd_path;
use rustix::{
    fd::{AsFd, OwnedFd},
    fs::{self, CWD, FileType, Mode, OFlags, XattrFlags},
    io::Errno,
};
use std::{
    ffi::OsStr,
    io::{self, ErrorKind, Write},
    path::Path,
};

const NAMESPACE: &str = "user.agenticos.tag.";
const COLORS: [&str; 7] = ["red", "orange", "yellow", "green", "blue", "purple", "gray"];

#[derive(Clone, Copy)]
pub(super) struct Tag(usize);

impl Tag {
    pub(super) fn parse(value: &OsStr) -> io::Result<Self> {
        COLORS
            .iter()
            .position(|color| value == *color)
            .map(Self)
            .ok_or_else(|| {
                io::Error::new(
                    ErrorKind::InvalidInput,
                    "標籤顏色須為 red、orange、yellow、green、blue、purple 或 gray",
                )
            })
    }

    fn key(self) -> String {
        format!("{NAMESPACE}{}", COLORS[self.0])
    }
}

fn open(parent: impl AsFd, path: &OsStr) -> io::Result<(OwnedFd, fs::Stat)> {
    let file = fs::openat(
        parent,
        path,
        OFlags::PATH | OFlags::NOFOLLOW | OFlags::CLOEXEC,
        Mode::empty(),
    )?;
    let stat = fs::fstat(&file)?;
    if !matches!(
        FileType::from_raw_mode(stat.st_mode),
        FileType::RegularFile | FileType::Directory
    ) {
        return Err(ErrorKind::Unsupported.into());
    }
    Ok((file, stat))
}

fn mask(file: &OwnedFd) -> io::Result<u8> {
    let path = fd_path(file);
    let mut buffer = [0; 512];
    let large;
    let names = match fs::listxattr(&path, &mut buffer[..]) {
        Ok(length) => &buffer[..length],
        Err(Errno::RANGE) => {
            let mut buffer = vec![0; 65536];
            let length = fs::listxattr(&path, buffer.as_mut_slice())?;
            buffer.truncate(length);
            large = buffer;
            &large[..]
        }
        Err(error) => return Err(error.into()),
    };
    let mut mask = 0;
    for name in names.split(|byte| *byte == 0) {
        if let Some(color) = name.strip_prefix(NAMESPACE.as_bytes()) {
            if let Some(index) = COLORS.iter().position(|known| known.as_bytes() == color) {
                mask |= 1 << index;
            }
        }
    }
    Ok(mask)
}

pub(super) fn badges(path: &Path) -> u8 {
    open(CWD, path.as_os_str())
        .and_then(|(file, _)| mask(&file))
        .unwrap_or(0)
}

pub(super) fn contains(parent: impl AsFd, path: &OsStr, tag: Tag) -> io::Result<bool> {
    let (file, _) = open(parent, path)?;
    match fs::getxattr_query(fd_path(&file), tag.key()) {
        Ok(_) => Ok(true),
        Err(Errno::NODATA | Errno::NOTSUP) => Ok(false),
        Err(error) => Err(error.into()),
    }
}

fn identity(stat: &fs::Stat) -> String {
    format!("{:x}:{:x}", stat.st_dev, stat.st_ino)
}

fn write_snapshot(out: &mut impl Write, file: &OwnedFd, stat: &fs::Stat) -> io::Result<()> {
    writeln!(out, "G\t{}\t{}", identity(stat), mask(file)?)
}

fn colors(mask: u8) -> impl Iterator<Item = &'static str> {
    COLORS
        .into_iter()
        .enumerate()
        .filter_map(move |(index, color)| (mask & (1 << index) != 0).then_some(color))
}

pub(super) fn read(path: &Path, ui: bool, json: bool, out: &mut impl Write) -> io::Result<()> {
    let (file, stat) = open(CWD, path.as_os_str())?;
    if ui && !json {
        return write_snapshot(out, &file, &stat);
    }
    let colors = colors(mask(&file)?);
    if json {
        serde_json::to_writer(
            &mut *out,
            &serde_json::json!({"tags":colors.collect::<Vec<_>>()}),
        )?;
        writeln!(out)?;
    } else {
        for color in colors {
            writeln!(out, "{color}")?;
        }
    }
    Ok(())
}

pub(super) fn change(
    path: &Path,
    tag: Tag,
    add: bool,
    token: Option<&str>,
    out: &mut impl Write,
) -> io::Result<()> {
    let (file, stat) = open(CWD, path.as_os_str())?;
    if token.is_some_and(|token| token != identity(&stat)) {
        return Err(ErrorKind::StaleNetworkFileHandle.into());
    }
    let pinned = fd_path(&file);
    if add {
        fs::setxattr(pinned, tag.key(), &[], XattrFlags::empty())?;
    } else {
        match fs::removexattr(pinned, tag.key()) {
            Ok(()) | Err(Errno::NODATA) => {}
            Err(error) => return Err(error.into()),
        }
    }
    if token.is_some() {
        write_snapshot(out, &file, &stat)?;
    }
    Ok(())
}

pub(super) fn copy(source: &OwnedFd, target: &Path) -> io::Result<()> {
    let mask = mask(source).unwrap_or(0);
    if mask == 0 {
        return Ok(());
    }
    let mode = Mode::from_raw_mode(fs::stat(target)?.st_mode);
    let read_only = !mode.contains(Mode::WUSR);
    // 目的項目仍在傳輸暫存目錄內。唯讀檔案寫入標籤後恢復原權限。
    if read_only {
        fs::chmod(target, mode | Mode::WUSR)?;
    }
    for color in colors(mask) {
        let _ = fs::setxattr(
            target,
            format!("{NAMESPACE}{color}"),
            &[],
            XattrFlags::empty(),
        );
    }
    if read_only {
        fs::chmod(target, mode)?;
    }
    Ok(())
}
