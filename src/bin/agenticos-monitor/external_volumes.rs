use std::{
    ffi::{CStr, CString},
    fs::{self, File},
    io::{self, Write},
    os::{
        fd::AsRawFd,
        unix::fs::{FileTypeExt, MetadataExt},
    },
    path::{Path, PathBuf},
    process::Command,
};

use anyhow::{Result, bail, ensure};
use linux_raw_sys::loop_device::{
    LO_FLAGS_AUTOCLEAR, LO_FLAGS_READ_ONLY, LOOP_CONFIGURE, LOOP_CTL_GET_FREE, loop_config,
};
use rustix::{
    fs::{Mode, OFlags, mkdirat, open, openat},
    io::Errno,
};
use serde::Serialize;
use sha2::{Digest, Sha256};

use super::{clean, system_io};

const MOUNT_ROOT: &str = "/run/media/agenticos-volumes";
const FOLDER: OFlags = OFlags::RDONLY
    .union(OFlags::DIRECTORY)
    .union(OFlags::NOFOLLOW)
    .union(OFlags::CLOEXEC);

#[derive(Serialize)]
pub(super) struct Volume {
    pub path: String,
    pub label: String,
    pub token: String,
    pub filesystem: String,
    pub read_only: bool,
}

fn attribute(path: &Path, name: &str) -> String {
    fs::read_to_string(path.join(name))
        .unwrap_or_default()
        .trim()
        .to_owned()
}

fn device_path(name: &str) -> Option<PathBuf> {
    (!name.is_empty()
        && name.len() <= 64
        && name
            .bytes()
            .next()
            .is_some_and(|b| b.is_ascii_alphanumeric())
        && name
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b"-_".contains(&b)))
    .then(|| Path::new("/dev").join(name))
}

fn external_disk(disk: &Path) -> bool {
    attribute(disk, "removable") == "1"
        || disk
            .ancestors()
            .take_while(|p| p.starts_with("/sys/devices"))
            .any(|p| {
                fs::read_link(p.join("subsystem"))
                    .is_ok_and(|link| link.file_name().is_some_and(|name| name == "usb"))
            })
}

fn identity(node: &Path, disk: &Path) -> io::Result<String> {
    Ok(format!(
        "{}:{}:{}:{}:{}",
        node.metadata()?.ino(),
        disk.metadata()?.ino(),
        attribute(disk, "diskseq"),
        attribute(node, "start"),
        attribute(node, "size"),
    ))
}

fn probe(file: &File) -> Option<(String, String, String)> {
    // 子行程透過本行程的描述元探測同一個裝置，即使 /dev 的名稱已被重用。
    let path = format!("/proc/{}/fd/{}", std::process::id(), file.as_raw_fd());
    let full = ["/sbin/blkid", "/usr/sbin/blkid", "/usr/bin/blkid"]
        .iter()
        .find(|p| fs::canonicalize(p).is_ok_and(|p| !p.ends_with("busybox")));
    let output = if let Some(program) = full {
        Command::new(program)
            .args(["-p", "-o", "export", &path])
            .output()
            .ok()?
    } else {
        Command::new("/bin/busybox")
            .args(["blkid", &path])
            .output()
            .ok()?
    };
    if !output.status.success() {
        return None;
    }
    let result = String::from_utf8_lossy(&output.stdout);
    let (kind, label, uuid) = if full.is_some() {
        let field = |key| {
            result
                .lines()
                .find_map(|row| row.strip_prefix(key))
                .unwrap_or("")
        };
        if matches!(
            field("PART_ENTRY_TYPE=").to_ascii_lowercase().as_str(),
            "c12a7328-f81f-11d2-ba4b-00a0c93ec93b" | "0xef"
        ) {
            return None;
        }
        (field("TYPE="), field("LABEL="), field("UUID="))
    } else {
        let field = |key| {
            result
                .split_once(key)
                .and_then(|(_, data)| data.split_once('"'))
                .map_or("", |(value, _)| value)
        };
        (field(" TYPE=\""), field(" LABEL=\""), field(" UUID=\""))
    };
    if matches!(label, "AOSPACKAGES" | "AOSRESCUE") || uuid.is_empty() {
        return None;
    }
    let filesystem = match kind {
        "ext2" | "ext3" | "ext4" => "ext4",
        "ntfs" => "ntfs3",
        "vfat" | "exfat" => kind,
        _ => return None,
    };
    Some((filesystem.to_owned(), label.to_owned(), uuid.to_owned()))
}

fn device_number(metadata: &fs::Metadata) -> String {
    let number = metadata.rdev();
    format!("{}:{}", libc::major(number), libc::minor(number))
}

fn candidate(name: &str, mounts: &[u8], exclusive: bool) -> Result<(Volume, File)> {
    let path = device_path(name).ok_or(Errno::INVAL)?;
    let node = fs::canonicalize(Path::new("/sys/class/block").join(name))?;
    ensure!(node.starts_with("/sys/devices"), "無法辨識磁碟裝置");
    let partition = node.join("partition").exists();
    let disk = if partition {
        node.parent().ok_or(Errno::INVAL)?
    } else {
        &node
    };
    if !external_disk(disk)
        || fs::read_dir(node.join("holders"))?.next().is_some()
        || (!partition
            && fs::read_dir(&node)?
                .flatten()
                .any(|entry| entry.path().join("partition").exists()))
    {
        return Err(Errno::NOTSUP.into());
    }
    let device_id = attribute(&node, "dev");
    let managed_path = format!("{MOUNT_ROOT}/{name}");
    if system_io::block_in_use(mounts, &device_id, &attribute(disk, "dev"))
        || system_io::mount_entries(mounts).any(|entry| entry.path == managed_path.as_bytes())
    {
        return Err(Errno::BUSY.into());
    }
    let stamp = identity(&node, disk)?;
    let mut flags = OFlags::RDONLY | OFlags::NONBLOCK | OFlags::NOFOLLOW | OFlags::CLOEXEC;
    flags.set(OFlags::EXCL, exclusive);
    let file = File::from(open(&path, flags, Mode::empty())?);
    let descriptor = file.metadata()?;
    let device = device_number(&descriptor);
    if !descriptor.file_type().is_block_device() || device != device_id {
        return Err(Errno::STALE.into());
    }
    let (filesystem, label, uuid) = probe(&file).ok_or(Errno::NOTSUP)?;
    if stamp != identity(&node, disk)? {
        return Err(Errno::STALE.into());
    }
    let token = format!(
        "{:x}",
        Sha256::digest(format!("{name}:{device}:{stamp}:{filesystem}:{uuid}"))
    );
    let read_only = attribute(&node, "ro") == "1" || attribute(disk, "ro") == "1";
    let label = if label.is_empty() {
        name.to_owned()
    } else {
        clean(&label).into_owned()
    };
    Ok((
        Volume {
            path: format!("/dev/{name}"),
            label,
            filesystem,
            token,
            read_only,
        },
        file,
    ))
}

pub(super) fn scan(mounts: &[u8]) -> io::Result<Vec<Volume>> {
    let mut list = fs::read_dir("/sys/class/block")?
        .flatten()
        .filter_map(|entry| {
            candidate(entry.file_name().to_str()?, mounts, false)
                .ok()
                .map(|(volume, _)| volume)
        })
        .collect::<Vec<_>>();
    list.sort_unstable_by(|a, b| a.path.cmp(&b.path));
    Ok(list)
}

fn ensure_root_folder(parent: &File, name: &str) -> Result<File> {
    match mkdirat(parent, name, Mode::from_bits_truncate(0o755)) {
        Ok(()) | Err(Errno::EXIST) => {}
        Err(error) => return Err(error.into()),
    }
    let dir = File::from(openat(parent, name, FOLDER, Mode::empty())?);
    let metadata = dir.metadata()?;
    if metadata.uid() != 0 || metadata.mode() & 0o022 != 0 {
        return Err(Errno::PERM.into());
    }
    Ok(dir)
}

fn read_only_loop(device: &File) -> Result<File> {
    let control = || {
        open(
            "/dev/loop-control",
            OFlags::RDWR | OFlags::CLOEXEC | OFlags::NOFOLLOW,
            Mode::empty(),
        )
    };
    let control = match control() {
        Err(Errno::NOENT | Errno::NODEV) => {
            if !Command::new("/sbin/modprobe")
                .arg("loop")
                .output()
                .is_ok_and(|output| output.status.success())
            {
                return Err(Errno::NOTSUP.into());
            }
            control()?
        }
        result => result?,
    };
    let mut block_size: libc::c_int = 0;
    if unsafe { libc::ioctl(device.as_raw_fd(), libc::BLKSSZGET, &mut block_size) } != 0 {
        return Err(io::Error::last_os_error().into());
    }
    let mut config: loop_config = unsafe { std::mem::zeroed() };
    config.fd = device.as_raw_fd() as u32;
    config.block_size = block_size as u32;
    // 核心保留以唯讀與獨占模式開啟的來源，直到卸載後最後一個 loop 描述元關閉。
    config.info.lo_flags = LO_FLAGS_READ_ONLY as u32 | LO_FLAGS_AUTOCLEAR as u32;
    for _ in 0..8 {
        let number = unsafe {
            libc::ioctl(
                control.as_raw_fd(),
                LOOP_CTL_GET_FREE as _,
                std::ptr::null_mut::<libc::c_void>(),
            )
        };
        if number < 0 {
            return Err(io::Error::last_os_error().into());
        }
        let name = format!("loop{number}");
        let path = Path::new("/dev").join(&name);
        let handle = File::from(open(
            path,
            OFlags::RDWR | OFlags::CLOEXEC | OFlags::NOFOLLOW,
            Mode::empty(),
        )?);
        let metadata = handle.metadata()?;
        let node = Path::new("/sys/class/block").join(&name);
        if !metadata.file_type().is_block_device()
            || device_number(&metadata) != attribute(&node, "dev")
        {
            return Err(Errno::STALE.into());
        }
        if unsafe { libc::ioctl(handle.as_raw_fd(), LOOP_CONFIGURE as _, &config) } == 0 {
            return Ok(handle);
        }
        let error = io::Error::last_os_error();
        if Errno::from_io_error(&error) != Some(Errno::BUSY) {
            return Err(error.into());
        }
    }
    Err(Errno::BUSY.into())
}

fn mount_volume(name: &str, token: &str, requested_read_only: bool) -> Result<String> {
    if unsafe { libc::geteuid() } != 0 {
        return Err(Errno::PERM.into());
    }
    let run = File::from(open("/run", FOLDER, Mode::empty())?);
    let media = ensure_root_folder(&run, "media")?;
    let root = ensure_root_folder(&media, "agenticos-volumes")?;
    // 同一命名空間內序列化本工具的掛載。關閉描述元時釋放鎖定。
    if unsafe { libc::flock(root.as_raw_fd(), libc::LOCK_EX) } != 0 {
        return Err(io::Error::last_os_error().into());
    }
    let mounts = fs::read("/proc/self/mountinfo")?;
    let (volume, device) = candidate(name, &mounts, requested_read_only)?;
    if volume.token != token {
        return Err(Errno::STALE.into());
    }
    let folder = ensure_root_folder(&root, name)?;
    if system_io::fd_mount_id(&folder)? != system_io::fd_mount_id(&root)?
        || fs::read_dir(format!("/proc/self/fd/{}", folder.as_raw_fd()))?
            .next()
            .is_some()
    {
        return Err(Errno::BUSY.into());
    }
    let read_only = requested_read_only || volume.read_only;
    let protected = requested_read_only
        .then(|| read_only_loop(&device))
        .transpose()?;
    let source = CString::new(format!(
        "/proc/self/fd/{}",
        protected.as_ref().unwrap_or(&device).as_raw_fd()
    ))?;
    let target = CString::new(format!("/proc/self/fd/{}", folder.as_raw_fd()))?;
    let kind = CString::new(volume.filesystem)?;
    let options = if kind.as_c_str() == c"ext4" {
        read_only.then(|| c"noload".to_owned())
    } else {
        // Files 的 I/O 一直使用 agenticos 系統帳號。FAT 類磁碟無法保存 Unix 權限。
        let user = unsafe { libc::getpwnam(c"agenticos".as_ptr()) };
        let (uid, gid) = if user.is_null() {
            (0, 0)
        } else {
            unsafe { ((*user).pw_uid, (*user).pw_gid) }
        };
        Some(CString::new(format!(
            "uid={uid},gid={gid},dmask=022,fmask=133"
        ))?)
    };
    let flags = libc::MS_NODEV | libc::MS_NOSUID | if read_only { libc::MS_RDONLY } else { 0 };
    if unsafe {
        libc::mount(
            source.as_ptr(),
            target.as_ptr(),
            kind.as_ptr(),
            flags,
            options
                .as_deref()
                .map_or(std::ptr::null(), |v: &CStr| v.as_ptr().cast()),
        )
    } != 0
    {
        let error = io::Error::last_os_error();
        return match Errno::from_io_error(&error) {
            Some(Errno::NODEV) => Err(Errno::NOTSUP.into()),
            _ => Err(error.into()),
        };
    }
    Ok(format!("{MOUNT_ROOT}/{name}"))
}

pub(super) fn print_list(json: bool) -> Result<()> {
    ensure!(
        unsafe { libc::geteuid() } == 0,
        "請以管理員權限查詢外接磁碟區"
    );
    let list = scan(&fs::read("/proc/self/mountinfo")?)?;
    if json {
        println!("{}", serde_json::to_string(&list)?);
    } else {
        println!("DEVICE\tFILESYSTEM\tACCESS\tLABEL\tTOKEN");
        for volume in list {
            println!(
                "{}\t{}\t{}\t{}\t{}",
                volume.path,
                volume.filesystem,
                if volume.read_only { "ro" } else { "rw" },
                volume.label,
                volume.token
            );
        }
    }
    Ok(())
}

pub(super) const MOUNT_USAGE: &str =
    "用法：agenticos-monitor mount-volume /dev/裝置 掛載識別碼 [--read-only]";

pub(super) fn print_mount(path: &str, token: &str, ui: bool, read_only: bool) -> Result<()> {
    let Some(name) = path
        .strip_prefix("/dev/")
        .filter(|name| device_path(name).is_some())
    else {
        bail!("{MOUNT_USAGE}");
    };
    ensure!(
        token.len() == 64 && token.bytes().all(|b| b.is_ascii_hexdigit()),
        "掛載識別碼無效"
    );
    let result = mount_volume(name, token, read_only);
    if ui {
        let mut out = io::stdout().lock();
        match result {
            Ok(path) => {
                write!(out, "V\t")?;
                system_io::write_hex(&mut out, path.as_bytes())?;
                writeln!(out)?;
            }
            Err(error) => {
                let code = match error.downcast_ref::<Errno>().copied().or_else(|| {
                    error
                        .downcast_ref::<io::Error>()
                        .and_then(Errno::from_io_error)
                }) {
                    Some(Errno::STALE | Errno::NOENT | Errno::NODEV | Errno::NXIO) => "mount_gone",
                    Some(Errno::BUSY) => "mount_busy",
                    Some(Errno::ACCESS | Errno::PERM) => "permission",
                    Some(Errno::NOTSUP) => "mount_unsupported",
                    _ => "io",
                };
                writeln!(out, "E\t{code}")?;
            }
        }
    } else {
        println!("{}", result?);
    }
    Ok(())
}
