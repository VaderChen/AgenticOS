//! 標籤存放於檔案系統的擴充屬性。各色獨立寫入，保留同時進行的其他標籤變更。
use super::{
    file_error,
    transfer::{fd_path, open_dir},
    validate_file_names,
};
use rustix::{
    fd::{AsFd, OwnedFd},
    fs::{self, CWD, FileType, Mode, OFlags, XattrFlags},
    io::Errno,
};
use sha2::{Digest, Sha256};
use std::{
    ffi::{OsStr, OsString},
    io::{self, ErrorKind, Write},
    os::unix::ffi::OsStrExt,
    path::Path,
};

const NAMESPACE: &str = "user.agenticos.tag.";
const COLORS: [&str; 7] = ["red", "orange", "yellow", "green", "blue", "purple", "gray"];

#[derive(Clone, Copy)]
pub(super) struct Tag(usize);

#[derive(Default)]
pub(super) struct Filter {
    include: u8,
    exclude: u8,
}

impl Filter {
    // 七個顏色各佔一位，剩下一位代表沒有任何標籤。
    const NONE: u8 = 1 << COLORS.len();

    pub(super) fn add(&mut self, value: &str, exclude: bool) -> io::Result<()> {
        let bit = match value {
            "none" => Self::NONE,
            _ => 1 << Tag::parse(OsStr::new(value))?.0,
        };
        if exclude {
            self.exclude |= bit;
        } else {
            self.include |= bit;
        }
        if self.include & self.exclude != 0 {
            return Err(ErrorKind::InvalidInput.into());
        }
        Ok(())
    }

    pub(super) fn active(&self) -> bool {
        self.include | self.exclude != 0
    }

    pub(super) fn matches(&self, file: &OwnedFd) -> io::Result<bool> {
        let colors = match mask(file)? {
            0 => Self::NONE,
            bits => bits,
        };
        Ok((self.include == 0 || self.include & colors != 0) && self.exclude & colors == 0)
    }
}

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

pub(super) struct BatchChange<'a> {
    pub tag: Tag,
    pub add: bool,
    pub token: Option<&'a str>,
}

#[derive(PartialEq, Eq)]
struct EntryIdentity {
    device: u64,
    inode: u64,
    birth: Option<(i64, u32)>,
}

impl EntryIdentity {
    fn read(file: &OwnedFd, stat: &fs::Stat) -> Self {
        let birth = super::creation_time(file).ok().flatten();
        Self {
            device: stat.st_dev.into(),
            inode: stat.st_ino.into(),
            birth,
        }
    }

    fn hash_into(&self, hash: &mut Sha256) {
        hash.update(self.device.to_le_bytes());
        hash.update(self.inode.to_le_bytes());
        hash.update([u8::from(self.birth.is_some())]);
        if let Some((seconds, nanos)) = self.birth {
            hash.update(seconds.to_le_bytes());
            hash.update(nanos.to_le_bytes());
        }
    }
}

fn writable_entry_error(error: io::Error, bound: bool) -> io::Error {
    if bound
        && matches!(
            error.kind(),
            ErrorKind::NotFound | ErrorKind::NotADirectory | ErrorKind::Unsupported
        )
    {
        ErrorKind::StaleNetworkFileHandle.into()
    } else {
        error
    }
}

fn change_one(file: &OwnedFd, change: &BatchChange<'_>) -> io::Result<bool> {
    let tagged = mask(file)? & (1u8 << change.tag.0) != 0;
    if tagged == change.add {
        return Ok(false);
    }
    let path = fd_path(file);
    let key = change.tag.key();
    let result = if change.add {
        fs::setxattr(path, key, &[], XattrFlags::CREATE)
    } else {
        fs::removexattr(path, key)
    };
    match result {
        Ok(()) => Ok(true),
        Err(Errno::EXIST) if change.add => Ok(false),
        Err(Errno::NODATA) if !change.add => Ok(false),
        Err(error) => Err(error.into()),
    }
}

pub(super) fn batch(
    directory: &Path,
    names: &[OsString],
    change: Option<BatchChange<'_>>,
    ui: bool,
    out: &mut impl Write,
) -> io::Result<()> {
    validate_file_names(names)?;
    let expected = change.as_ref().and_then(|change| change.token);
    let parent =
        open_dir(directory).map_err(|error| writable_entry_error(error, expected.is_some()))?;
    let mut hash = Sha256::new();
    EntryIdentity::read(&parent, &fs::fstat(&parent)?).hash_into(&mut hash);
    let mut identities = Vec::with_capacity(names.len());
    let mut masks = Vec::with_capacity(names.len());
    for name in names {
        let (file, stat) =
            open(&parent, name).map_err(|error| writable_entry_error(error, expected.is_some()))?;
        let identity = EntryIdentity::read(&file, &stat);
        hash.update((name.len() as u16).to_le_bytes());
        hash.update(name.as_bytes());
        identity.hash_into(&mut hash);
        identities.push(identity);
        if change.is_none() {
            masks.push(Some(mask(&file)?));
        }
    }
    let token = format!("{:x}", hash.finalize());
    if expected.is_some_and(|expected| expected != token) {
        return Err(ErrorKind::StaleNetworkFileHandle.into());
    }

    let mut changed = 0;
    let mut unchanged = 0;
    let mut failures = Vec::new();
    if let Some(change) = change {
        for (index, (name, identity)) in names.iter().zip(identities).enumerate() {
            // 預檢與套用之間也可能改名。再次核對後只經由已開啟的描述符寫入。
            let entry = open(&parent, name)
                .map_err(|error| writable_entry_error(error, true))
                .and_then(|(file, stat)| {
                    if identity != EntryIdentity::read(&file, &stat) {
                        return Err(ErrorKind::StaleNetworkFileHandle.into());
                    }
                    Ok(file)
                });
            let (result, current) = match entry {
                Ok(file) => (change_one(&file, &change), mask(&file).ok()),
                Err(error) => (Err(error), None),
            };
            match result {
                Ok(true) => changed += 1,
                Ok(false) => unchanged += 1,
                Err(error) => failures
                    .push(serde_json::json!({"item":index+1,"code":file_error(error.kind())})),
            }
            masks.push(current);
        }
    }

    let known = masks.iter().flatten().count();
    if ui {
        let token = if known == names.len() { &token } else { "-" };
        writeln!(
            out,
            "J\t{token}\t{changed}\t{unchanged}\t{}",
            failures.len()
        )?;
        for mask in masks {
            write!(out, "{:02x}", mask.unwrap_or(0xff))?;
        }
        return writeln!(out);
    }
    let counts = COLORS
        .iter()
        .enumerate()
        .map(|(index, &color)| {
            let count = masks
                .iter()
                .flatten()
                .filter(|&&mask| mask & (1u8 << index) != 0)
                .count();
            (color, count)
        })
        .collect::<std::collections::BTreeMap<_, _>>();
    serde_json::to_writer(
        &mut *out,
        &serde_json::json!({
            "total":names.len(), "known":known, "changed":changed, "unchanged":unchanged,
            "failed":failures.len(), "failures":failures, "color_counts":counts,
        }),
    )?;
    writeln!(out)?;
    if failures.is_empty() {
        Ok(())
    } else {
        out.flush()?;
        Err(io::Error::other("部分項目無法變更標籤"))
    }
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
