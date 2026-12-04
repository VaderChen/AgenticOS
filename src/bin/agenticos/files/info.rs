use super::{label, trash};
use chrono::{DateTime, Local, Utc};
use rustix::fs::{self, AtFlags, Mode, OFlags, StatxFlags, open, readlinkat};
use std::{
    ffi::OsStr,
    fs::{File, FileType},
    io::{self, Write},
    os::unix::{
        ffi::OsStrExt,
        fs::{FileTypeExt, MetadataExt},
    },
    path::Path,
};

fn kind(file: FileType) -> char {
    if file.is_dir() {
        'd'
    } else if file.is_file() {
        'f'
    } else if file.is_symlink() {
        'l'
    } else if file.is_block_device() {
        'b'
    } else if file.is_char_device() {
        'c'
    } else if file.is_fifo() {
        'p'
    } else if file.is_socket() {
        's'
    } else {
        'o'
    }
}

fn permissions(mode: u32) -> String {
    let mut value = *b"rwxrwxrwx";
    for (index, ch) in value.iter_mut().enumerate() {
        if mode & (1 << (8 - index)) == 0 {
            *ch = b'-';
        }
    }
    for (flag, index, lower, upper) in [
        (0o4000, 2, b's', b'S'),
        (0o2000, 5, b's', b'S'),
        (0o1000, 8, b't', b'T'),
    ] {
        if mode & flag != 0 {
            value[index] = if value[index] == b'x' { lower } else { upper };
        }
    }
    format!(
        "{} ({:04o})",
        String::from_utf8_lossy(&value),
        mode & 0o7777
    )
}

fn timestamp(seconds: i64, nanos: i64) -> Option<DateTime<Utc>> {
    DateTime::from_timestamp(seconds, nanos.try_into().ok()?)
}

fn write_time(out: &mut impl Write, key: &str, time: Option<DateTime<Utc>>) -> io::Result<()> {
    if let Some(time) = time {
        writeln!(
            out,
            "{key}\t{}",
            time.with_timezone(&Local).format("%Y-%m-%d %H:%M:%S %:z")
        )?;
    }
    Ok(())
}

fn write_metadata(file: &File, out: &mut impl Write) -> io::Result<()> {
    let meta = file.metadata()?;
    let kind = kind(meta.file_type());
    writeln!(out, "I\t{kind}\t{}\t{}", meta.dev(), meta.ino())?;
    writeln!(
        out,
        "size\t{}\nallocated\t{}",
        meta.len(),
        meta.blocks().saturating_mul(512)
    )?;
    writeln!(
        out,
        "mode\t{}\nowner\t{}\ngroup\t{}",
        permissions(meta.mode()),
        meta.uid(),
        meta.gid()
    )?;
    writeln!(
        out,
        "links\t{}\ndevice\t{}:{}\ninode\t{}",
        meta.nlink(),
        fs::major(meta.dev()),
        fs::minor(meta.dev()),
        meta.ino()
    )?;
    write_time(out, "modified", timestamp(meta.mtime(), meta.mtime_nsec()))?;
    write_time(out, "accessed", timestamp(meta.atime(), meta.atime_nsec()))?;
    let created = fs::statx(file, c"", AtFlags::EMPTY_PATH, StatxFlags::BTIME)
        .ok()
        .filter(|stat| stat.stx_mask & StatxFlags::BTIME.bits() != 0)
        .and_then(|stat| timestamp(stat.stx_btime.tv_sec, stat.stx_btime.tv_nsec.into()));
    write_time(out, "created", created)?;
    if kind == 'l' {
        // O_PATH 描述元固定連結本身，讀取目標時不會跟隨它。
        if let Ok(target) = readlinkat(file, c"", Vec::new()) {
            writeln!(
                out,
                "target\t{}",
                label(OsStr::from_bytes(target.as_bytes()))
            )?;
        }
    }
    Ok(())
}

pub(super) fn path(path: &Path, out: &mut impl Write) -> io::Result<()> {
    let file: File = open(
        path,
        OFlags::PATH | OFlags::NOFOLLOW | OFlags::CLOEXEC,
        Mode::empty(),
    )?
    .into();
    write_metadata(&file, out)?;
    writeln!(out, "location\t{}", label(path.as_os_str()))
}

pub(super) fn trashed(key: &OsStr, out: &mut impl Write) -> io::Result<()> {
    let (file, original, date) = trash::open_item(key)?;
    write_metadata(&file, out)?;
    if let Some(original) = original {
        writeln!(out, "location\t{}", label(original.as_os_str()))?;
    }
    if !date.is_empty() {
        writeln!(out, "trashed\t{date}")?;
    }
    Ok(())
}
