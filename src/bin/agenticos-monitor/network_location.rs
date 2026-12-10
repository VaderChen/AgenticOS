use super::system_io::{MountEntry, fd_mount_id, mount_entries, proc_table, unescape, write_hex};
use anyhow::{Context, Result, ensure};
use rustix::{
    fs::{self, Mode, OFlags, ResolveFlags},
    io::Errno,
};
use std::{
    ffi::{OsStr, OsString},
    io::{self, Write},
    net::Ipv6Addr,
    os::fd::OwnedFd,
    os::unix::ffi::{OsStrExt, OsStringExt},
    path::{Path, PathBuf},
};

#[derive(PartialEq, Eq)]
enum Protocol {
    Smb,
    Nfs,
}

#[derive(PartialEq, Eq)]
enum Host {
    Name(String),
    Ipv6(Ipv6Addr),
}

impl Host {
    fn parse(raw: &[u8], source: bool) -> Option<Self> {
        let host = std::str::from_utf8(raw).ok()?;
        if let Some(address) = host.strip_prefix('[').and_then(|s| s.strip_suffix(']')) {
            return Some(Self::Ipv6(address.parse().ok()?));
        }
        if source && host.contains(':') {
            return Some(Self::Ipv6(host.parse().ok()?));
        }
        let name = host.strip_suffix('.').unwrap_or(host);
        (!name.is_empty()
            && name.len() <= 253
            && name
                .bytes()
                .all(|b| b.is_ascii_alphanumeric() || b".-_".contains(&b)))
        .then(|| Self::Name(name.to_ascii_lowercase()))
    }
}

struct Location {
    protocol: Protocol,
    host: Host,
    parts: Vec<Vec<u8>>,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum LocationError {
    Invalid,
    Unmounted,
    Missing,
    Permission,
    Changed,
    Io,
}

impl LocationError {
    fn describe(self) -> (&'static str, &'static str) {
        match self {
            Self::Invalid => ("network_address", "無效的 SMB、NFS 或 UNC 資料夾位址"),
            Self::Unmounted => ("network_unmounted", "這個網路資料夾尚未掛載"),
            Self::Missing => ("missing", "掛載內找不到可開啟的資料夾"),
            Self::Permission => ("permission", "沒有開啟此資料夾的權限"),
            Self::Changed => ("mount_gone", "掛載已更換或資料夾已指向另一個掛載"),
            Self::Io => ("io", "無法讀取網路資料夾的掛載資訊"),
        }
    }

    fn from_errno(error: Errno) -> Self {
        match error {
            Errno::NOENT | Errno::NOTDIR | Errno::LOOP => Self::Missing,
            Errno::ACCESS | Errno::PERM => Self::Permission,
            Errno::STALE | Errno::XDEV => Self::Changed,
            _ => Self::Io,
        }
    }
}

fn parts(path: &[u8], delimiter: u8, uri: bool, smb: bool) -> Option<Vec<Vec<u8>>> {
    if path.is_empty() {
        return Some(Vec::new());
    }
    let path = path.strip_suffix(&[delimiter]).unwrap_or(path);
    path.split(|&b| b == delimiter)
        .map(|part| {
            let part = if uri { decode(part)? } else { part.to_vec() };
            if part.is_empty()
                || part == b"."
                || part == b".."
                || part
                    .iter()
                    .any(|&b| b == 0 || b == b'/' || (smb && b == b'\\'))
            {
                return None;
            }
            Some(part)
        })
        .collect()
}

fn split_at_byte(input: &[u8], delimiter: u8) -> Option<(&[u8], &[u8])> {
    let index = input.iter().position(|&byte| byte == delimiter)?;
    Some((&input[..index], &input[index + 1..]))
}

fn decode(raw: &[u8]) -> Option<Vec<u8>> {
    let mut bytes = Vec::with_capacity(raw.len());
    let mut raw = raw.iter().copied();
    while let Some(byte) = raw.next() {
        if byte == b'%' {
            let high = (raw.next()? as char).to_digit(16)?;
            let low = (raw.next()? as char).to_digit(16)?;
            bytes.push((high * 16 + low) as u8);
        } else {
            bytes.push(byte);
        }
    }
    Some(bytes)
}

impl Location {
    fn parse(address: &[u8]) -> Option<Self> {
        if address.len() >= libc::PATH_MAX as usize || address.iter().any(u8::is_ascii_control) {
            return None;
        }
        if let Some(unc) = address.strip_prefix(b"\\\\") {
            let (host, path) = split_at_byte(unc, b'\\')?;
            return Self::new(Protocol::Smb, host, parts(path, b'\\', false, true)?, false);
        }
        let (scheme, rest) = split_at_byte(address, b':')?;
        let protocol = if scheme.eq_ignore_ascii_case(b"smb") {
            Protocol::Smb
        } else if scheme.eq_ignore_ascii_case(b"nfs") {
            Protocol::Nfs
        } else {
            return None;
        };
        let (host, path) = split_at_byte(rest.strip_prefix(b"//")?, b'/')?;
        if path.iter().any(|b| b"?#\\".contains(b)) {
            return None;
        }
        let path = parts(path, b'/', true, protocol == Protocol::Smb)?;
        Self::new(protocol, host, path, false)
    }

    fn new(protocol: Protocol, host: &[u8], parts: Vec<Vec<u8>>, source: bool) -> Option<Self> {
        if protocol == Protocol::Smb && parts.is_empty() {
            return None;
        }
        Some(Self {
            protocol,
            host: Host::parse(host, source)?,
            parts,
        })
    }

    fn from_mount(entry: &MountEntry<'_>) -> Option<Self> {
        if !matches!(entry.kind, b"cifs" | b"smb3" | b"nfs" | b"nfs4") {
            return None;
        }
        let source = unescape(entry.source);
        match entry.kind {
            b"cifs" | b"smb3" => {
                let (host, path) = split_at_byte(source.strip_prefix(b"//")?, b'/')?;
                let mut source = parts(path, b'/', false, true)?;
                let root = unescape(entry.root);
                let root = parts(root.strip_prefix(b"/")?, b'/', false, true)?;
                // CIFS 可能同時在來源與掛載根目錄記錄子目錄。
                // 只有兩者可明確對應時才採用，避免把子目錄重複加進路徑。
                if !root.is_empty() {
                    let suffix = source.get(1..)?;
                    if !root.starts_with(suffix) {
                        return None;
                    }
                    source.truncate(1);
                    source.extend(root);
                }
                Self::new(Protocol::Smb, host, source, true)
            }
            b"nfs" | b"nfs4" => {
                // Linux NFS 的 show_devname 已包含掛載根目錄的遠端路徑。
                let separator = source.windows(2).position(|pair| pair == b":/")?;
                let (host, path) = source.split_at(separator);
                Self::new(
                    Protocol::Nfs,
                    host,
                    parts(&path[2..], b'/', false, false)?,
                    true,
                )
            }
            _ => None,
        }
    }

    fn relative_to(&self, remote: &Self) -> Option<&[Vec<u8>]> {
        if self.protocol != remote.protocol || self.host != remote.host {
            return None;
        }
        let (prefix, remaining) = self.parts.split_at_checked(remote.parts.len())?;
        prefix
            .iter()
            .zip(&remote.parts)
            .enumerate()
            .all(|(index, (left, right))| {
                if index == 0 && self.protocol == Protocol::Smb {
                    left.eq_ignore_ascii_case(right)
                } else {
                    left == right
                }
            })
            .then_some(remaining)
    }
}

const DIRECTORY: OFlags = OFlags::PATH
    .union(OFlags::DIRECTORY)
    .union(OFlags::CLOEXEC)
    .union(OFlags::NOFOLLOW);

fn check_mount(fd: &OwnedFd, id: u64) -> std::result::Result<(), LocationError> {
    match fd_mount_id(fd) {
        Ok(Some(actual)) if actual == id => Ok(()),
        Ok(Some(_)) => Err(LocationError::Changed),
        _ => Err(LocationError::Io),
    }
}

fn validate_folder(
    root: OwnedFd,
    path: &Path,
    names: &[Vec<u8>],
    id: u64,
) -> std::result::Result<(), LocationError> {
    if names.is_empty() {
        return Ok(());
    }
    match fs::openat2(
        &root,
        path,
        DIRECTORY,
        Mode::empty(),
        ResolveFlags::BENEATH | ResolveFlags::NO_SYMLINKS | ResolveFlags::NO_XDEV,
    ) {
        Ok(_) => return Ok(()),
        Err(Errno::NOSYS | Errno::INVAL | Errno::OPNOTSUPP | Errno::PERM) => (),
        Err(error) => return Err(LocationError::from_errno(error)),
    }
    // P10 的 3.18 核心沒有 openat2。逐層禁止跟隨連結並核對掛載 ID。
    let mut folder = root;
    for part in names {
        folder = fs::openat(&folder, OsStr::from_bytes(part), DIRECTORY, Mode::empty())
            .map_err(LocationError::from_errno)?;
        check_mount(&folder, id)?;
    }
    Ok(())
}

fn resolve(
    location: &Location,
    table: &[u8],
) -> std::result::Result<(u64, PathBuf), LocationError> {
    let mut candidates: Vec<_> = mount_entries(table)
        .filter_map(|entry| {
            let remote = Location::from_mount(&entry)?;
            let relative = location.relative_to(&remote)?;
            let id = std::str::from_utf8(entry.id).ok()?.parse::<u64>().ok()?;
            let local = PathBuf::from(OsString::from_vec(unescape(entry.path)));
            (local.is_absolute() && !local.as_os_str().as_bytes().contains(&0))
                .then_some((relative, local, id))
        })
        .collect();
    candidates.sort_unstable_by(|a, b| {
        (a.0.len(), a.1.as_os_str().len(), &a.1, a.2).cmp(&(
            b.0.len(),
            b.1.as_os_str().len(),
            &b.1,
            b.2,
        ))
    });
    let mut failure = LocationError::Unmounted;
    for (remaining, mount, id) in candidates {
        let root = match fs::open(&mount, DIRECTORY, Mode::empty()) {
            Ok(root) => root,
            Err(Errno::NOENT | Errno::NOTDIR | Errno::STALE) => {
                failure = LocationError::Changed;
                continue;
            }
            Err(error) => return Err(LocationError::from_errno(error)),
        };
        match check_mount(&root, id) {
            Ok(()) => (),
            Err(LocationError::Changed) => {
                failure = LocationError::Changed;
                continue;
            }
            Err(error) => return Err(error),
        }
        let relative: PathBuf = remaining
            .iter()
            .map(|part| OsStr::from_bytes(part))
            .collect();
        let target = if relative.as_os_str().is_empty() {
            mount
        } else {
            mount.join(&relative)
        };
        if target.as_os_str().len() >= libc::PATH_MAX as usize {
            return Err(LocationError::Invalid);
        }
        validate_folder(root, &relative, remaining, id)?;
        return Ok((id, target));
    }
    Err(failure)
}

pub(super) fn run(mut args: impl Iterator<Item = OsString>) -> Result<()> {
    let usage = "用法：agenticos-monitor network-location SMB或NFS位址 [--json]";
    let address = args.next().context(usage)?;
    let flag = args.next();
    let json = flag.as_deref() == Some(OsStr::new("--json"));
    let ui = flag.as_deref() == Some(OsStr::new("--ui"));
    ensure!(
        (flag.is_none() || ui || json) && args.next().is_none(),
        usage
    );
    let location = Location::parse(address.as_bytes())
        .ok_or(LocationError::Invalid)
        .and_then(|location| {
            let table =
                proc_table(Path::new("/proc/self/mountinfo")).map_err(|_| LocationError::Io)?;
            resolve(&location, &table)
        });
    let mut out = io::stdout().lock();
    match location {
        Ok((id, path)) if json => {
            let mut hex = Vec::new();
            write_hex(&mut hex, path.as_os_str().as_bytes())?;
            let record = serde_json::json!({"mount_id": id, "path": path.to_string_lossy(),
                "path_hex": std::str::from_utf8(&hex)?});
            writeln!(out, "{record}")?;
        }
        Ok((_, path)) if ui => {
            write!(out, "V\t")?;
            write_hex(&mut out, path.as_os_str().as_bytes())?;
            writeln!(out)?;
        }
        Ok((_, path)) => writeln!(out, "{}", path.to_string_lossy().escape_debug())?,
        Err(error) => {
            let (code, message) = error.describe();
            if ui {
                writeln!(out, "E\t{code}")?;
            } else if json {
                writeln!(out, "{}", serde_json::json!({"error":code, "path":null}))?;
            } else {
                anyhow::bail!(message);
            }
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_addresses_without_decoding_unc_or_allowing_traversal() {
        let uri = Location::parse(b"SMB://NAS./Team/R%26D/one%25/").unwrap();
        let unc = Location::parse(br"\\nas\team\R&D\one%").unwrap();
        assert_eq!(uri.relative_to(&unc), Some([].as_slice()));
        assert!(Location::parse(b"nfs://[2001:db8::1]/").is_some());
        for address in [
            "smb://name@server/share",
            "smb://server:445/share",
            "smb://server/",
            "nfs://server//",
            "nfs://server/export/%2e%2e/local",
            "nfs://server/export/a%2Fb",
            "smb://server/share/%5c",
            "smb://server/share/%0",
            "smb://server/share%00",
            "smb://server/share#other",
            "nfs://server/export?query",
            r"\\?\UNC\nas\share",
        ] {
            assert!(Location::parse(address.as_bytes()).is_none(), "{address}");
        }
    }

    #[test]
    fn matches_cifs_and_nfs_mount_roots_without_repeating_subdirectories() {
        let smb = br"41 20 0:1 /Docs /mnt/My\040SMB rw - cifs //nas/Team/Docs rw";
        let nfs = br"42 20 0:2 / /mnt/nfs rw - nfs4 [2001:db8::1]:/Export/Docs rw";
        let smb = Location::from_mount(&MountEntry::parse(smb).unwrap()).unwrap();
        let nfs = Location::from_mount(&MountEntry::parse(nfs).unwrap()).unwrap();
        let addr = Location::parse(br"\\NAS\team\Docs\Shared folder").unwrap();
        assert_eq!(
            addr.relative_to(&smb),
            Some([b"Shared folder".to_vec()].as_slice())
        );
        let addr = Location::parse(b"nfs://[2001:0db8::1]/Export/Docs/%FF").unwrap();
        assert_eq!(addr.relative_to(&nfs), Some([vec![255]].as_slice()));
        let other = Location::parse(b"nfs://[2001:db8::1]/Export/Docsets").unwrap();
        assert!(other.relative_to(&nfs).is_none());
        let other = Location::parse(b"nfs://[2001:db8::1]/export/Docs").unwrap();
        assert!(other.relative_to(&nfs).is_none());
    }

    #[test]
    fn prefers_specific_mount_and_rejects_links_or_stale_ids() {
        let temp = tempfile::tempdir().unwrap();
        let broad = temp.path().join("broad");
        let specific = temp.path().join("specific");
        std::fs::create_dir(&broad).unwrap();
        std::fs::create_dir_all(specific.join("folder")).unwrap();
        std::os::unix::fs::symlink(&broad, specific.join("link")).unwrap();
        let root = fs::open(&specific, DIRECTORY, Mode::empty()).unwrap();
        let id = fd_mount_id(&root).unwrap().unwrap();
        let table = format!(
            "{id} 20 0:1 / {} rw - cifs //nas/Team rw\n{id} 20 0:1 /Docs {} rw - cifs //nas/Team rw\n",
            broad.display(),
            specific.display()
        );
        let address =
            |suffix| Location::parse(format!("smb://nas/Team/Docs/{suffix}").as_bytes()).unwrap();
        assert_eq!(
            resolve(&address("folder"), table.as_bytes()),
            Ok((id, specific.join("folder")))
        );
        assert_eq!(
            resolve(&address("link"), table.as_bytes()),
            Err(LocationError::Missing)
        );
        let stale = format!(
            "{} 20 0:1 / {} rw - cifs //nas/Team/Docs rw\n",
            id + 1,
            specific.display()
        );
        assert_eq!(
            resolve(&address("folder"), stale.as_bytes()),
            Err(LocationError::Changed)
        );
    }
}
