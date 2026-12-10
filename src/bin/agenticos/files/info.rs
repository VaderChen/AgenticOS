use super::{
    SELECTION_LIMIT, hex, label,
    transfer::{fd_path, open_parent},
    trash, validate_batch_names,
};
use chrono::{DateTime, Local, Utc};
use rustix::{
    fs::{self, AtFlags, Mode, OFlags, StatxFlags, open, readlinkat},
    process::{Gid, getegid, geteuid, getgroups},
};
use serde::Serialize;
use std::{
    collections::HashSet,
    ffi::{CStr, OsStr, OsString},
    fs::{File, FileType, Metadata},
    io::{self, ErrorKind, Write},
    os::fd::AsRawFd,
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

fn editable(meta: &Metadata) -> bool {
    let file = meta.file_type();
    (file.is_file() || file.is_dir()) && meta.uid() == geteuid().as_raw()
}

fn owner_name(uid: u32) -> Option<String> {
    let mut buffer = [0; 8192];
    let mut account = std::mem::MaybeUninit::<libc::passwd>::uninit();
    let mut result = std::ptr::null_mut();
    // 查詢成功時，名稱位於呼叫端提供的緩衝區。
    unsafe {
        let rc = libc::getpwuid_r(
            uid,
            account.as_mut_ptr(),
            buffer.as_mut_ptr(),
            buffer.len(),
            &mut result,
        );
        (rc == 0 && !result.is_null()).then(|| identity_label((*result).pw_name, uid))
    }
}

fn group_name(gid: u32) -> Option<String> {
    let mut buffer = [0; 8192];
    let mut group = std::mem::MaybeUninit::<libc::group>::uninit();
    let mut result = std::ptr::null_mut();
    // 查詢成功時，名稱位於呼叫端提供的緩衝區。
    unsafe {
        let rc = libc::getgrgid_r(
            gid,
            group.as_mut_ptr(),
            buffer.as_mut_ptr(),
            buffer.len(),
            &mut result,
        );
        (rc == 0 && !result.is_null()).then(|| identity_label((*result).gr_name, gid))
    }
}

unsafe fn identity_label(name: *const libc::c_char, id: u32) -> String {
    let name = unsafe { CStr::from_ptr(name) };
    let name = label(OsStr::from_bytes(name.to_bytes()));
    let name = name
        .char_indices()
        .nth(80)
        .map_or(name.as_str(), |(end, _)| &name[..end]);
    format!("{name} ({id})")
}

fn permission_stamp(meta: &Metadata) -> String {
    format!(
        "{}:{}:{}:{}:{:04o}",
        meta.dev(),
        meta.ino(),
        meta.ctime(),
        meta.ctime_nsec(),
        meta.mode() & 0o7777
    )
}

fn write_metadata(file: &File, allow_edit: bool, out: &mut impl Write) -> io::Result<()> {
    let meta = file.metadata()?;
    let kind = kind(meta.file_type());
    writeln!(out, "I\t{kind}\t{}\t{}", meta.dev(), meta.ino())?;
    if kind == 'f' && allow_edit {
        writeln!(out, "checksum\t1")?;
    }
    if matches!(kind, 'f' | 'd') && allow_edit {
        writeln!(out, "compare\t1\ndiff_index\t1\nacl\t1\nxattrs\t1")?;
    }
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
    if let Some(name) = owner_name(meta.uid()) {
        writeln!(out, "owner-name\t{name}")?;
    }
    if let Some(name) = group_name(meta.gid()) {
        writeln!(out, "group-name\t{name}")?;
    }
    if allow_edit && editable(&meta) {
        writeln!(
            out,
            "edit-group\t1\nedit-mode\t{}\t{}",
            meta.mode() & 0o777,
            permission_stamp(&meta)
        )?;
    }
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

fn open_entry(path: &Path) -> io::Result<File> {
    let flags = OFlags::PATH | OFlags::NOFOLLOW | OFlags::CLOEXEC;
    let file = if path.file_name().is_some() {
        let (parent, name) = open_parent(path)?;
        fs::openat(parent, name, flags, Mode::empty())?
    } else {
        open(path, flags, Mode::empty())?
    };
    Ok(file.into())
}

fn write_path(file: &File, path: &Path, out: &mut impl Write) -> io::Result<()> {
    write_metadata(file, true, out)?;
    writeln!(out, "location\t{}", label(path.as_os_str()))
}

pub(super) fn path(path: &Path, out: &mut impl Write) -> io::Result<()> {
    write_path(&open_entry(path)?, path, out)
}

#[derive(Default, Serialize)]
struct SelectionInfo {
    selected: usize,
    files: usize,
    folders: usize,
    symlinks: usize,
    other: usize,
    unavailable: usize,
    file_bytes: u64,
    allocated_file_bytes: u64,
}

impl SelectionInfo {
    fn read(selected: usize, entries: impl Iterator<Item = io::Result<Metadata>>) -> Self {
        let mut info = Self { selected, unavailable: selected, ..Self::default() };
        let mut allocated = HashSet::new();
        for meta in entries.flatten() {
            info.unavailable -= 1;
            match kind(meta.file_type()) {
                'f' => {
                    info.files += 1;
                    info.file_bytes = info.file_bytes.saturating_add(meta.len());
                    if allocated.insert((meta.dev(), meta.ino())) {
                        info.allocated_file_bytes = info.allocated_file_bytes
                            .saturating_add(meta.blocks().saturating_mul(512));
                    }
                }
                'd' => info.folders += 1,
                'l' => info.symlinks += 1,
                _ => info.other += 1,
            }
        }
        info
    }

    fn desktop(&self, out: &mut impl Write) -> io::Result<()> {
        writeln!(out, "S\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}",
            self.selected, self.files, self.folders, self.symlinks, self.other,
            self.unavailable, self.file_bytes, self.allocated_file_bytes)
    }
}

pub(super) fn selection_in(directory: &Path, names: &[OsString], out: &mut impl Write) -> io::Result<()> {
    validate_batch_names(directory, names)?;
    let parent = open(directory, OFlags::PATH | OFlags::DIRECTORY | OFlags::CLOEXEC, Mode::empty())?;
    let entries = names.iter().map(|name| {
        let flags = OFlags::PATH | OFlags::NOFOLLOW | OFlags::CLOEXEC;
        File::from(fs::openat(&parent, name, flags, Mode::empty())?).metadata()
    });
    SelectionInfo::read(names.len(), entries).desktop(out)
}

pub(super) fn trash_selection(keys: &[OsString], out: &mut impl Write) -> io::Result<()> {
    if keys.is_empty() || keys.len() > SELECTION_LIMIT ||
        keys.iter().collect::<HashSet<_>>().len() != keys.len() {
        return Err(ErrorKind::InvalidInput.into());
    }
    SelectionInfo::read(keys.len(), trash::selected_metadata(keys)?).desktop(out)
}

pub(super) fn selection(paths: &[OsString], json: bool, out: &mut impl Write) -> io::Result<()> {
    let paths = paths.strip_prefix(&[OsString::from("--")]).unwrap_or(paths);
    if paths.is_empty() || paths.len() > SELECTION_LIMIT {
        return Err(ErrorKind::InvalidInput.into());
    }
    let entries = paths.iter().map(|path| open_entry(Path::new(path))?.metadata());
    let info = SelectionInfo::read(paths.len(), entries);
    if json {
        serde_json::to_writer(&mut *out, &info)?;
        return writeln!(out);
    }
    writeln!(out, "選取項目 {}\n檔案 {}\n資料夾 {}\n符號連結 {}\n其他項目 {}\n無法讀取 {}\n所選檔案大小 {} B\n所選檔案配置空間 {} B",
        info.selected, info.files, info.folders, info.symlinks, info.other, info.unavailable,
        info.file_bytes, info.allocated_file_bytes)
}

pub(super) fn acl(path: &Path, expected: (u64, u64), out: &mut impl Write) -> io::Result<()> {
    let file = open_entry(path)?;
    let meta = file.metadata()?;
    if (meta.dev(), meta.ino()) != expected {
        return Err(ErrorKind::StaleNetworkFileHandle.into());
    }
    if !meta.is_file() && !meta.is_dir() {
        return Err(ErrorKind::Unsupported.into());
    }
    // 固定原始項目，避免工具執行時路徑已被移動或換成符號連結。
    let pinned = format!("/proc/{}/fd/{}", std::process::id(), file.as_raw_fd());
    let acl = agenticos::file_acl::entries(Path::new(&pinned))?;
    writeln!(out, "ACL")?;
    for entry in acl.lines().filter(|line| !line.is_empty() && !line.starts_with('#')) {
        writeln!(out, "{}", entry.replace('\t', "  "))?;
    }
    Ok(())
}

pub(super) fn xattrs(
    path: &Path,
    expected: Option<(u64, u64)>,
    start: usize,
    out: &mut impl Write,
) -> io::Result<()> {
    const PAGE: usize = 32;
    #[derive(serde::Serialize)]
    struct Attribute {
        name: String,
        #[serde(skip_serializing_if = "Option::is_none")]
        name_hex: Option<String>,
        bytes: Option<usize>,
    }

    let file = open_entry(path)?;
    let meta = file.metadata()?;
    let identity = (meta.dev(), meta.ino());
    if expected.is_some_and(|expected| expected != identity) {
        return Err(ErrorKind::StaleNetworkFileHandle.into());
    }
    if !meta.is_file() && !meta.is_dir() {
        return Err(ErrorKind::Unsupported.into());
    }
    // 以 O_PATH 描述元固定檔案，即使沒有讀取檔案內容的權限仍可查屬性名稱。
    let pinned = fd_path(&file);
    let mut buffer = vec![0; 4096];
    let length = match fs::listxattr(&pinned, buffer.as_mut_slice()) {
        Err(rustix::io::Errno::RANGE) => {
            buffer.resize(64 * 1024, 0);
            fs::listxattr(&pinned, buffer.as_mut_slice())?
        }
        result => result?,
    };
    let mut names: Vec<_> = buffer[..length].split(|byte| *byte == 0)
        .filter(|name| !name.is_empty()).collect();
    names.sort_unstable();
    let total = names.len();
    if start > total {
        return Err(ErrorKind::InvalidInput.into());
    }
    let entries: Vec<_> = names.into_iter().skip(start).take(PAGE).map(|raw| {
        let name = OsStr::from_bytes(raw);
        let display = label(name);
        Attribute {
            name_hex: (display.as_bytes() != raw).then(|| hex(name)),
            name: display,
            bytes: fs::getxattr_query(&pinned, name).ok(),
        }
    }).collect();
    let current = open_entry(path)?.metadata()?;
    if (current.dev(), current.ino()) != identity
        || (current.ctime(), current.ctime_nsec()) != (meta.ctime(), meta.ctime_nsec())
    {
        return Err(ErrorKind::StaleNetworkFileHandle.into());
    }
    if expected.is_some() {
        writeln!(out, "XATTR\t{total}")?;
        for entry in entries {
            let size = entry.bytes.map_or_else(|| "-".into(), |size| size.to_string());
            writeln!(out, "{size}\t{}", entry.name)?;
        }
    } else {
        let remaining = start+entries.len();
        serde_json::to_writer(&mut *out, &serde_json::json!({
            "total": total, "start": start, "next_start": (remaining < total).then_some(remaining),
            "attributes": entries,
        }))?;
        writeln!(out)?;
    }
    Ok(())
}

fn open_owned_for_permissions(path: &Path, expected: &OsStr) -> io::Result<(File, Metadata)> {
    let file = match open_entry(path) {
        Err(error) if matches!(error.kind(), ErrorKind::NotFound | ErrorKind::NotADirectory) => {
            return Err(ErrorKind::StaleNetworkFileHandle.into());
        }
        result => result?,
    };
    let meta = file.metadata()?;
    if expected != OsStr::new(&permission_stamp(&meta)) {
        return Err(ErrorKind::StaleNetworkFileHandle.into());
    }
    if !editable(&meta) {
        return Err(ErrorKind::PermissionDenied.into());
    }
    Ok((file, meta))
}

pub(super) fn change_mode(
    path: &Path,
    expected: &OsStr,
    mode: &OsStr,
    out: &mut impl Write,
) -> io::Result<()> {
    let bits = mode
        .to_str()
        .filter(|value| value.len() == 3 && value.bytes().all(|byte| (b'0'..=b'7').contains(&byte)))
        .and_then(|value| u32::from_str_radix(value, 8).ok())
        .ok_or(ErrorKind::InvalidInput)?;
    let (file, meta) = open_owned_for_permissions(path, expected)?;
    if bits != meta.mode() & 0o777 {
        // 經由已固定的描述元修改原項目。O_PATH 可處理本身沒有讀取權限的檔案。
        fs::chmod(
            fd_path(&file),
            Mode::from_bits_retain((meta.mode() & 0o7000) | bits),
        )?;
    }
    write_path(&file, path, out)
}

pub(super) fn group_choices(path: &Path, expected: &OsStr, out: &mut impl Write) -> io::Result<()> {
    const LIMIT: usize = 128;
    let (_, meta) = open_owned_for_permissions(path, expected)?;
    let mut groups = getgroups()?;
    groups.push(getegid());
    groups.sort_unstable_by_key(|group| group.as_raw());
    groups.dedup();
    writeln!(out, "GROUPS\t{}\t{}", meta.gid(), groups.len())?;
    for group in groups.into_iter().take(LIMIT) {
        let id = group.as_raw();
        let name = group_name(id).unwrap_or_else(|| id.to_string());
        writeln!(out, "{id}\t{name}")?;
    }
    Ok(())
}

pub(super) fn change_group(
    path: &Path,
    expected: &OsStr,
    group: &OsStr,
    out: &mut impl Write,
) -> io::Result<()> {
    let id: u32 = group
        .to_str()
        .and_then(|value| value.parse().ok())
        .filter(|&id| id != u32::MAX)
        .ok_or(ErrorKind::InvalidInput)?;
    let (file, meta) = open_owned_for_permissions(path, expected)?;
    let group = Gid::from_raw(id);
    if group != getegid() && !getgroups()?.contains(&group) {
        return Err(ErrorKind::PermissionDenied.into());
    }
    if id != meta.gid() {
        // 和 chmod 一樣，透過已開啟的描述元維持對原項目的參照。
        fs::chown(fd_path(&file), None, Some(group))?;
    }
    write_path(&file, path, out)
}

pub(super) fn trashed(key: &OsStr, out: &mut impl Write) -> io::Result<()> {
    let (file, original, date) = trash::open_item(key)?;
    write_metadata(&file, false, out)?;
    if let Some(original) = original {
        writeln!(out, "location\t{}", label(original.as_os_str()))?;
    }
    if !date.is_empty() {
        writeln!(out, "trashed\t{date}")?;
    }
    Ok(())
}
