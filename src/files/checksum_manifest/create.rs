use super::{MAX_ENTRIES, MAX_MANIFEST_BYTES, Root, file_checksum, valid_path};
use rustix::fs::{self, AtFlags, Dir, Mode, OFlags};
use std::{
    collections::BTreeMap,
    ffi::{OsStr, OsString},
    fs::{File, Metadata},
    io::{self, ErrorKind, Write},
    os::{
        fd::AsRawFd,
        unix::{ffi::OsStrExt, fs::MetadataExt},
    },
    path::{Component, Path, PathBuf},
};

const MAX_SCANNED: usize = MAX_ENTRIES * 2;

pub enum CreationEvent {
    Checkpoint,
    Prepared { files: usize, bytes: u64 },
    Read(u64),
    Completed,
}

pub struct Manifest {
    pub entries: usize,
    pub content: Vec<u8>,
}

fn child_path(root: &Root, path: &Path) -> io::Result<File> {
    if path.as_os_str().is_empty() {
        return root.directory.try_clone();
    }
    root.entry(path)
}

fn selection(path: &Path) -> io::Result<PathBuf> {
    if path == Path::new(".") {
        return Ok(PathBuf::new());
    }
    if !valid_path(path) {
        return Err(ErrorKind::InvalidInput.into());
    }
    Ok(path
        .components()
        .filter_map(|part| match part {
            Component::Normal(name) => Some(name),
            _ => None,
        })
        .collect())
}

fn scan(
    root: &Root,
    mut pending: Vec<PathBuf>,
    event: &mut impl FnMut(CreationEvent) -> io::Result<()>,
) -> io::Result<BTreeMap<PathBuf, Metadata>> {
    let mut nodes = BTreeMap::new();
    let mut assigned = pending.len();
    let mut path_bytes = pending
        .iter()
        .map(|path| path.as_os_str().len())
        .sum::<usize>();
    if path_bytes > 4 * MAX_MANIFEST_BYTES {
        return Err(ErrorKind::FileTooLarge.into());
    }
    while let Some(path) = pending.pop() {
        event(CreationEvent::Checkpoint)?;
        if nodes.contains_key(&path) {
            continue;
        }
        let entry = child_path(root, &path)?;
        let metadata = entry.metadata()?;
        if metadata.is_dir() {
            let readable = fs::openat(
                &entry,
                c".",
                OFlags::RDONLY | OFlags::DIRECTORY | OFlags::CLOEXEC,
                Mode::empty(),
            )?;
            for child in Dir::new(readable)? {
                event(CreationEvent::Checkpoint)?;
                let child = child?;
                let name = child.file_name().to_bytes();
                if matches!(name, b"." | b"..") {
                    continue;
                }
                let relative = path.join(OsStr::from_bytes(name));
                assigned += 1;
                path_bytes += relative.as_os_str().len();
                if assigned > MAX_SCANNED
                    || path_bytes > 4 * MAX_MANIFEST_BYTES
                    || !valid_path(&relative)
                {
                    return Err(ErrorKind::FileTooLarge.into());
                }
                pending.push(relative);
            }
        } else if !metadata.is_file() {
            return Err(ErrorKind::Unsupported.into());
        }
        nodes.insert(path, metadata);
    }
    Ok(nodes)
}

fn append_record(content: &mut Vec<u8>, digest: &str, path: &Path) -> io::Result<()> {
    let mut name = path.as_os_str().as_bytes();
    if name == b"-" {
        name = b"./-";
    }
    let escapes = name
        .iter()
        .filter(|&&byte| matches!(byte, b'\\' | b'\n' | b'\r'))
        .count();
    if content.len() + 67 + name.len() + escapes + usize::from(escapes > 0) > MAX_MANIFEST_BYTES {
        return Err(ErrorKind::FileTooLarge.into());
    }
    if escapes > 0 {
        content.push(b'\\');
    }
    content.extend_from_slice(digest.as_bytes());
    content.extend_from_slice(b"  ");
    for &byte in name {
        match byte {
            b'\\' => content.extend_from_slice(b"\\\\"),
            b'\n' => content.extend_from_slice(b"\\n"),
            b'\r' => content.extend_from_slice(b"\\r"),
            _ => content.push(byte),
        }
    }
    content.push(b'\n');
    Ok(())
}

fn build(
    root: &Root,
    paths: &[impl AsRef<Path>],
    event: &mut impl FnMut(CreationEvent) -> io::Result<()>,
) -> io::Result<Manifest> {
    if paths.is_empty() || paths.len() > MAX_ENTRIES {
        return Err(ErrorKind::InvalidInput.into());
    }
    let paths = paths
        .iter()
        .map(|path| selection(path.as_ref()))
        .collect::<io::Result<_>>()?;
    let nodes = scan(root, paths, event)?;
    let files = nodes.iter().filter(|(_, metadata)| metadata.is_file());
    let (entries, bytes) = files.clone().fold((0, 0u64), |(count, size), (_, meta)| {
        (count + 1, size.saturating_add(meta.len()))
    });
    if entries == 0 {
        return Err(io::Error::new(
            ErrorKind::InvalidData,
            "沒有可建立校驗清單的一般檔案",
        ));
    }
    if entries > MAX_ENTRIES {
        return Err(ErrorKind::FileTooLarge.into());
    }
    event(CreationEvent::Prepared {
        files: entries,
        bytes,
    })?;
    let mut content = Vec::new();
    for (path, before) in files {
        event(CreationEvent::Checkpoint)?;
        let mut offset = 0;
        let digest = root.read(path, Some((before.dev(), before.ino())), |file, opened| {
            if !file_checksum::same_revision(before, opened) {
                return Err(file_checksum::changed());
            }
            file_checksum::hash_open(file, opened.len(), |read, _| {
                let delta = read - offset;
                offset = read;
                event(CreationEvent::Read(delta))
            })
        })?;
        append_record(&mut content, &digest, path)?;
        event(CreationEvent::Completed)?;
    }
    // 檔案內容在讀取時驗證，整批完成後再核對先前檔案及目錄的版本。
    for (path, before) in nodes {
        event(CreationEvent::Checkpoint)?;
        let after = child_path(root, &path)
            .and_then(|fd| fd.metadata())
            .map_err(|_| file_checksum::changed())?;
        if !file_checksum::same_revision(&before, &after) {
            return Err(file_checksum::changed());
        }
    }
    Ok(Manifest { entries, content })
}

pub fn generate(
    directory: &Path,
    paths: &[impl AsRef<Path>],
    mut event: impl FnMut(CreationEvent) -> io::Result<()>,
) -> io::Result<Manifest> {
    build(&Root::open(directory)?, paths, &mut event)
}

pub fn create(
    directory: &Path,
    paths: &[impl AsRef<Path>],
    output: Option<&OsStr>,
    mut event: impl FnMut(CreationEvent) -> io::Result<()>,
) -> io::Result<OsString> {
    let root = Root::open(directory)?;
    if let Some(name) = output {
        if Path::new(name).file_name() != Some(name) || name.as_bytes().contains(&b'/') {
            return Err(ErrorKind::InvalidInput.into());
        }
        match fs::statat(&root.directory, name, AtFlags::SYMLINK_NOFOLLOW) {
            Err(rustix::io::Errno::NOENT) => (),
            Ok(_) => return Err(ErrorKind::AlreadyExists.into()),
            Err(error) => return Err(error.into()),
        }
    }
    let manifest = build(&root, paths, &mut event)?;
    let pinned = root.directory.metadata()?;
    let anchored = PathBuf::from(format!("/proc/self/fd/{}", root.directory.as_raw_fd()));
    let mut temporary = tempfile::Builder::new()
        .prefix(".agenticos-sha256-")
        .tempfile_in(&anchored)?;
    temporary.write_all(&manifest.content)?;
    temporary.as_file().sync_all()?;
    for attempt in 1..=if output.is_some() { 1 } else { 1000 } {
        event(CreationEvent::Checkpoint)?;
        let current = std::fs::metadata(directory).map_err(|_| file_checksum::changed())?;
        if (current.dev(), current.ino()) != (pinned.dev(), pinned.ino()) {
            return Err(file_checksum::changed());
        }
        let name = match (output, attempt) {
            (Some(name), _) => name.into(),
            (None, 1) => OsString::from("SHA256SUMS"),
            (None, _) => format!("SHA256SUMS {attempt}.sha256").into(),
        };
        match temporary.persist_noclobber(anchored.join(&name)) {
            Ok(_) => return Ok(name),
            Err(error) if error.error.kind() == ErrorKind::AlreadyExists => temporary = error.file,
            Err(error) => return Err(error.error),
        }
    }
    Err(ErrorKind::AlreadyExists.into())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{fs, os::unix::fs::symlink};

    #[test]
    fn generated_escapes_round_trip_and_use_unique_paths() -> io::Result<()> {
        let folder = tempfile::tempdir()?;
        let root = folder.path();
        fs::create_dir(root.join("sub"))?;
        for name in [b"-".as_slice(), b"file", b"sub/a\n\r\\\xff"] {
            fs::write(root.join(OsStr::from_bytes(name)), b"abc")?;
        }
        let paths = ["sub", "file", "-", "./file"];
        let output = create(root, &paths, None, |_| Ok(()))?;
        let report = super::super::verify(&root.join(&output), None, |_| Ok(()))?;
        assert_eq!((report.entries, report.matched), (3, 3));
        let raw = fs::read(root.join(&output))?;
        assert!(raw.windows(4).any(|name| name == b"./-\n"));
        assert!(raw.windows(7).any(|name| name == b"\\n\\r\\\\\xff"));
        let second = create(root, &paths, None, |_| Ok(()))?;
        assert_eq!(second, OsStr::new("SHA256SUMS 2.sha256"));
        let error = create(root, &paths, Some(&output), |_| Ok(())).unwrap_err();
        assert_eq!(error.kind(), ErrorKind::AlreadyExists);
        assert_eq!(fs::read(root.join(output))?, raw);
        Ok(())
    }

    #[test]
    fn cancelled_modified_and_unsupported_sources_leave_no_output() -> io::Result<()> {
        let folder = tempfile::tempdir()?;
        let root = folder.path();
        fs::write(root.join("file"), b"abc")?;
        fs::create_dir(root.join("nested"))?;
        symlink("../file", root.join("nested/link"))?;
        let cancelled = create(root, &["file"], None, |event| {
            if matches!(event, CreationEvent::Read(_)) {
                return Err(ErrorKind::Interrupted.into());
            }
            Ok(())
        })
        .unwrap_err();
        assert_eq!(cancelled.kind(), ErrorKind::Interrupted);
        let changed = create(root, &["file"], None, |event| {
            if matches!(event, CreationEvent::Completed) {
                fs::write(root.join("file"), b"replacement")?;
            }
            Ok(())
        })
        .unwrap_err();
        assert_eq!(changed.kind(), ErrorKind::StaleNetworkFileHandle);
        for scope in [
            super::super::MountScope::Kernel,
            super::super::MountScope::Descriptor(crate::files::mount_scope::mount_id(
                &Root::open(root)?.directory,
            )?),
        ] {
            let mut opened = Root::open(root)?;
            opened.scope = scope;
            assert!(
                matches!(build(&opened, &["nested"], &mut |_| Ok(())), Err(error) if error.kind() == ErrorKind::Unsupported)
            );
        }
        assert_eq!(fs::read_dir(root)?.count(), 2);
        Ok(())
    }
}
