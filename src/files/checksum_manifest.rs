//! 在選定的目錄範圍內建立或驗證 SHA-256 清單。
mod create;
use crate::{files::file_checksum, files::mount_scope::MountScope};
pub use create::{CreationEvent, Manifest, create, generate};
use rustix::fs::{self, Mode, OFlags, ResolveFlags};
use serde::Serialize;
use std::{
    borrow::Cow,
    ffi::{CString, OsStr},
    fs::{File, Metadata},
    io::{self, ErrorKind, Read},
    os::{
        fd::{AsFd, AsRawFd},
        unix::{ffi::OsStrExt, fs::MetadataExt},
    },
    path::{Component, Path},
};

pub const MAX_ENTRIES: usize = 4096;
const MAX_MANIFEST_BYTES: usize = 1024 * 1024;
const MAX_PATH_BYTES: usize = 4096;

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Problem {
    Mismatch,
    Missing,
    Blocked,
    InvalidLine,
    Unreadable,
}

pub enum Event<'a> {
    Progress {
        checked: usize,
        total: usize,
    },
    Reading {
        read: u64,
        total: u64,
    },
    Issue {
        line: usize,
        path: Option<&'a OsStr>,
        problem: Problem,
    },
}

#[derive(Debug, Default, Serialize)]
pub struct Summary {
    pub entries: usize,
    pub matched: usize,
    pub mismatched: usize,
    pub missing: usize,
    pub blocked: usize,
    pub invalid: usize,
    pub unreadable: usize,
}

struct Root {
    directory: File,
    scope: MountScope,
}

impl Root {
    fn open(path: &Path) -> io::Result<Self> {
        let directory = File::from(fs::open(
            path,
            OFlags::PATH | OFlags::DIRECTORY | OFlags::CLOEXEC,
            Mode::empty(),
        )?);
        let scope = MountScope::starting_at(directory.as_fd())?;
        Ok(Self { directory, scope })
    }

    fn entry(&self, path: &Path) -> io::Result<File> {
        if !valid_path(path) {
            return Err(ErrorKind::InvalidInput.into());
        }
        if matches!(self.scope, MountScope::Kernel) {
            return Ok(File::from(fs::openat2(
                &self.directory,
                path,
                MountScope::ENTRY,
                Mode::empty(),
                ResolveFlags::BENEATH | ResolveFlags::NO_SYMLINKS | ResolveFlags::NO_XDEV,
            )?));
        }
        // 舊核心逐段開啟並核對掛載 ID，沿途的連結都不能當目錄打開。
        let mut components = path
            .components()
            .filter_map(|part| match part {
                Component::Normal(name) => Some(name),
                _ => None,
            })
            .peekable();
        let mut current = None::<File>;
        while let Some(name) = components.next() {
            let name = CString::new(name.as_bytes()).map_err(|_| ErrorKind::InvalidInput)?;
            let flags = if components.peek().is_some() {
                MountScope::ENTRY | OFlags::DIRECTORY
            } else {
                MountScope::ENTRY
            };
            let parent = current.as_ref().unwrap_or(&self.directory);
            let fd = self
                .scope
                .open(parent.as_fd(), &name, flags)?
                .ok_or(ErrorKind::CrossesDevices)?;
            current = Some(File::from(fd));
        }
        current.ok_or_else(|| ErrorKind::InvalidInput.into())
    }

    fn read<T>(
        &self,
        path: &Path,
        expected: Option<(u64, u64)>,
        read: impl FnOnce(&mut File, &Metadata) -> io::Result<T>,
    ) -> io::Result<T> {
        let pinned = self.entry(path)?;
        let before = pinned.metadata()?;
        if expected.is_some_and(|id| id != (before.dev(), before.ino())) {
            return Err(file_checksum::changed());
        }
        if !before.is_file() {
            return Err(ErrorKind::InvalidInput.into());
        }
        // 先以 O_PATH 核對類型，再開啟固定的 inode，避免接觸管線或裝置。
        let mut file = File::open(format!("/proc/self/fd/{}", pinned.as_raw_fd()))?;
        let value = read(&mut file, &before)?;
        let visible = self
            .entry(path)
            .and_then(|fd| fd.metadata())
            .map_err(|_| file_checksum::changed())?;
        if !file_checksum::same_revision(&before, &visible)
            || !file_checksum::same_revision(&before, &file.metadata()?)
        {
            return Err(file_checksum::changed());
        }
        Ok(value)
    }
}

fn valid_path(path: &Path) -> bool {
    let raw = path.as_os_str().as_bytes();
    let mut normal = false;
    !raw.is_empty()
        && raw.len() < MAX_PATH_BYTES
        && !raw.contains(&0)
        && path.components().all(|part| match part {
            Component::Normal(_) => {
                normal = true;
                true
            }
            Component::CurDir => true,
            _ => false,
        })
        && normal
}

fn parse_line(mut line: &[u8]) -> Option<(&[u8], Cow<'_, [u8]>)> {
    let escaped = line.starts_with(b"\\");
    if escaped {
        line = &line[1..];
    }
    let (digest, filename) = if let Some(tagged) = line.strip_prefix(b"SHA256 (") {
        let (filename, suffix) = tagged.split_at_checked(tagged.len().checked_sub(68)?)?;
        (suffix.strip_prefix(b") = ")?, filename)
    } else {
        let (digest, rest) = line.split_at_checked(64)?;
        let mode = rest.get(..2)?;
        if mode != b"  " && mode != b" *" {
            return None;
        }
        (digest, &rest[2..])
    };
    if digest.len() != 64 || !digest.iter().all(u8::is_ascii_hexdigit) || filename.is_empty() {
        return None;
    }
    if !escaped {
        return Some((digest, Cow::Borrowed(filename)));
    }
    let mut filename = filename.iter().copied();
    let mut decoded = Vec::new();
    while let Some(byte) = filename.next() {
        decoded.push(if byte == b'\\' {
            match filename.next()? {
                b'\\' => b'\\',
                b'n' => b'\n',
                b'r' => b'\r',
                _ => return None,
            }
        } else {
            byte
        });
    }
    Some((digest, Cow::Owned(decoded)))
}

fn data_lines(bytes: &[u8]) -> impl Iterator<Item = (usize, &[u8])> {
    bytes
        .split(|&byte| byte == b'\n')
        .enumerate()
        .filter_map(|(line, bytes)| {
            let bytes = bytes.strip_suffix(b"\r").unwrap_or(bytes);
            (!bytes.starts_with(b"#") && !bytes.iter().all(u8::is_ascii_whitespace))
                .then_some((line + 1, bytes))
        })
}

pub fn verify(
    manifest: &Path,
    expected: Option<(u64, u64)>,
    mut event: impl FnMut(Event<'_>) -> io::Result<()>,
) -> io::Result<Summary> {
    let name = manifest.file_name().ok_or(ErrorKind::InvalidInput)?;
    let parent = manifest
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .unwrap_or(Path::new("."));
    let root = Root::open(parent)?;
    root.read(Path::new(name), expected, |file, manifest_before| {
        let mut bytes = Vec::new();
        file.take((MAX_MANIFEST_BYTES + 1) as u64)
            .read_to_end(&mut bytes)?;
        if bytes.len() > MAX_MANIFEST_BYTES {
            return Err(io::Error::new(ErrorKind::InvalidData, "校驗清單超過 1 MiB"));
        }
        let total = data_lines(&bytes).take(MAX_ENTRIES + 1).count();
        if total == 0 || total > MAX_ENTRIES {
            return Err(io::Error::new(
                ErrorKind::InvalidData,
                "校驗清單須含 1 至 4096 筆項目",
            ));
        }
        let mut summary = Summary {
            entries: total,
            ..Summary::default()
        };
        event(Event::Progress { checked: 0, total })?;
        for (index, (line, text)) in data_lines(&bytes).enumerate() {
            if let Some((digest, filename)) = parse_line(text) {
                let path = OsStr::from_bytes(&filename);
                let mut callback_error = None;
                let hash = root.read(Path::new(path), None, |file, before| {
                    file_checksum::hash_open(file, before.len(), |read, total| {
                        if let Err(error) = event(Event::Reading { read, total }) {
                            callback_error = Some(error);
                            return Err(ErrorKind::Interrupted.into());
                        }
                        Ok(())
                    })
                });
                if let Some(error) = callback_error {
                    return Err(error);
                }
                let problem = match hash {
                    Ok(actual) if digest.eq_ignore_ascii_case(actual.as_bytes()) => {
                        summary.matched += 1;
                        None
                    }
                    Ok(_) => {
                        summary.mismatched += 1;
                        Some(Problem::Mismatch)
                    }
                    Err(e) if e.kind() == ErrorKind::NotFound => {
                        summary.missing += 1;
                        Some(Problem::Missing)
                    }
                    Err(e)
                        if matches!(
                            e.kind(),
                            ErrorKind::InvalidInput
                                | ErrorKind::CrossesDevices
                                | ErrorKind::NotADirectory
                        ) || e.raw_os_error() == Some(libc::ELOOP) =>
                    {
                        summary.blocked += 1;
                        Some(Problem::Blocked)
                    }
                    Err(_) => {
                        summary.unreadable += 1;
                        Some(Problem::Unreadable)
                    }
                };
                if let Some(problem) = problem {
                    event(Event::Issue {
                        line,
                        path: (filename.len() < MAX_PATH_BYTES).then_some(path),
                        problem,
                    })?;
                }
            } else {
                summary.invalid += 1;
                event(Event::Issue {
                    line,
                    path: None,
                    problem: Problem::InvalidLine,
                })?;
            }
            event(Event::Progress {
                checked: index + 1,
                total,
            })?;
        }
        let visible = std::fs::symlink_metadata(manifest).map_err(|_| file_checksum::changed())?;
        if !file_checksum::same_revision(manifest_before, &visible) {
            return Err(file_checksum::changed());
        }
        Ok(summary)
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::symlink;

    const ABC: &str = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

    #[test]
    fn verifies_gnu_and_tagged_entries_and_keeps_names_as_bytes() -> io::Result<()> {
        let temp = tempfile::tempdir()?;
        let root = temp.path();
        std::fs::create_dir(root.join("區"))?;
        std::fs::write(root.join("區/一 份.iso"), b"abc")?;
        std::fs::write(root.join("row\nend\\.bin"), b"abc")?;
        let non_utf8 = OsStr::from_bytes(b"byte-\xff");
        std::fs::write(root.join(non_utf8), b"abc")?;
        let manifest = root.join("SHA256SUMS");
        let mut data = format!("# comment\r\n{} *./區/一 份.iso\r\n\\{ABC}  row\\nend\\\\.bin\nSHA256 (missing) = {ABC}\nbad line\n{ABC}  ", ABC.to_ascii_uppercase()).into_bytes();
        data.extend(non_utf8.as_bytes());
        std::fs::write(&manifest, data)?;
        let mut problems = Vec::new();
        let summary = verify(&manifest, None, |event| {
            if let Event::Issue {
                line,
                path,
                problem,
            } = event
            {
                problems.push((line, path.map(OsStr::to_os_string), problem));
            }
            Ok(())
        })?;
        assert_eq!(
            (
                summary.entries,
                summary.matched,
                summary.missing,
                summary.invalid
            ),
            (5, 3, 1, 1)
        );
        assert_eq!(
            problems,
            [
                (4, Some("missing".into()), Problem::Missing),
                (5, None, Problem::InvalidLine)
            ]
        );
        Ok(())
    }

    #[test]
    fn rejects_escaped_paths_and_links_on_both_kernel_paths() -> io::Result<()> {
        let temp = tempfile::tempdir()?;
        let root = temp.path();
        std::fs::create_dir(root.join("nested"))?;
        std::fs::write(root.join("outside"), b"abc")?;
        let chosen = root.join("nested");
        symlink("../outside", chosen.join("link"))?;
        symlink("..", chosen.join("dir"))?;
        let manifest = chosen.join("SHA256SUMS");
        std::fs::write(
            &manifest,
            format!("{ABC}  ../outside\n{ABC}  /etc/passwd\n{ABC}  link\n{ABC}  dir/outside\n"),
        )?;
        let summary = verify(&manifest, None, |event| {
            assert!(!matches!(event, Event::Reading { .. }));
            Ok(())
        })?;
        assert_eq!(
            (summary.entries, summary.blocked, summary.matched),
            (4, 4, 0)
        );
        let directory = File::open(&chosen)?;
        let scope = MountScope::Descriptor(crate::files::mount_scope::mount_id(&directory)?);
        let fallback = Root { directory, scope };
        assert!(
            fallback
                .read(Path::new("link"), None, |_, _| Ok(()))
                .is_err()
        );
        assert!(
            fallback
                .read(Path::new("dir/outside"), None, |_, _| Ok(()))
                .is_err()
        );
        assert!(
            fallback
                .read(Path::new("./SHA256SUMS"), None, |_, _| Ok(()))
                .is_ok()
        );
        Ok(())
    }

    #[test]
    fn rejects_changes_and_preserves_cancellation() -> io::Result<()> {
        let temp = tempfile::tempdir()?;
        let file = temp.path().join("file");
        let manifest = temp.path().join("SHA256SUMS");
        let entry = format!("{ABC}  file\n");
        std::fs::write(&file, b"abc")?;
        std::fs::write(&manifest, &entry)?;
        let report = verify(&manifest, None, |event| {
            if matches!(event, Event::Reading { read: 0, .. }) {
                std::fs::write(&file, b"abcd")?;
            }
            Ok(())
        })?;
        assert_eq!((report.matched, report.unreadable), (0, 1));
        let interrupted = verify(&manifest, None, |event| {
            if matches!(event, Event::Reading { .. }) {
                return Err(ErrorKind::Interrupted.into());
            }
            Ok(())
        })
        .unwrap_err();
        assert_eq!(interrupted.kind(), ErrorKind::Interrupted);
        let changed = verify(&manifest, None, |event| {
            if matches!(event, Event::Progress { checked: 0, .. }) {
                std::fs::write(&manifest, format!("{entry}\n"))?;
            }
            Ok(())
        })
        .unwrap_err();
        assert_eq!(changed.kind(), ErrorKind::StaleNetworkFileHandle);
        Ok(())
    }
}
