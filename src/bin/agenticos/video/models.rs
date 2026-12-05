//! 用隨附的模型清單計算空間，並監看可續傳的背景下載。
use super::{data_dir, job_lock, record, run_worker};
use anyhow::{Context, Result, bail, ensure};
use std::{
    ffi::OsString,
    fs::{self, File, OpenOptions},
    io::{self, ErrorKind},
    os::unix::fs::{MetadataExt, OpenOptionsExt},
    path::{Path, PathBuf},
    process::Command,
    time::{Duration, Instant},
};

const MANIFEST: &str = include_str!("../../../../linux/h3/model-files");
const FETCHER: &[u8] = include_bytes!("../../../../linux/h3/fetch-model");

#[derive(Debug)]
pub(super) enum Preflight {
    Location,
    Space,
}
impl Preflight {
    pub(super) fn status(&self) -> &'static str {
        match self {
            Self::Location => "model_location",
            Self::Space => "model_no_space",
        }
    }
}
impl std::fmt::Display for Preflight {
    fn fmt(&self, output: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        output.write_str(match self {
            Self::Location => "下載目錄須是以 h3 結尾的絕對路徑",
            Self::Space => "模型目錄的可用空間不足",
        })
    }
}
impl std::error::Error for Preflight {}

#[derive(Clone, Copy)]
enum Mode {
    Text,
    Keyframes,
}
impl Mode {
    fn parse(value: &OsString) -> Result<Self> {
        match value.to_str() {
            Some("text") => Ok(Self::Text),
            Some("keyframes") => Ok(Self::Keyframes),
            _ => bail!("模型模式須為 text 或 keyframes"),
        }
    }
    fn name(self) -> &'static str {
        match self {
            Self::Text => "text",
            Self::Keyframes => "keyframes",
        }
    }
}

struct Entry<'a> {
    path: &'a str,
    bytes: u64,
}
fn entries(manifest: &str, mode: Mode) -> Result<Vec<Entry<'_>>> {
    let mut values = Vec::new();
    for row in manifest
        .lines()
        .filter(|line| !line.is_empty() && !line.starts_with('#'))
    {
        let mut fields = row.split_ascii_whitespace();
        let (Some(kind), Some(bytes), Some(_), Some(path), None) = (
            fields.next(),
            fields.next(),
            fields.next(),
            fields.next(),
            fields.next(),
        ) else {
            bail!("模型檔案清單格式無效");
        };
        if kind == "common" || (kind == "keyframes" && matches!(mode, Mode::Keyframes)) {
            values.push(Entry {
                path,
                bytes: bytes.parse()?,
            });
        }
    }
    ensure!(!values.is_empty(), "模型檔案清單為空");
    Ok(values)
}

fn total_bytes(parts: &[Entry<'_>]) -> u64 {
    parts.iter().map(|part| part.bytes).sum()
}

pub(super) fn offer() -> Result<()> {
    let text = total_bytes(&entries(MANIFEST, Mode::Text)?);
    let keyframes = total_bytes(&entries(MANIFEST, Mode::Keyframes)?);
    record("M", &format!("{text} {keyframes}"))?;
    Ok(())
}

fn current_size(path: &Path, partial: bool) -> Result<Option<u64>> {
    match fs::symlink_metadata(path) {
        Ok(meta) if meta.is_file() && (!partial || meta.nlink() == 1) => Ok(Some(meta.len())),
        Ok(_) => bail!("模型目標不是一般檔案 · {}", path.display()),
        Err(err) if err.kind() == ErrorKind::NotFound => Ok(None),
        Err(err) => Err(err.into()),
    }
}

fn check_directories(root: &Path, path: &Path) -> Result<()> {
    let mut directory = root.to_path_buf();
    for part in path.parent().into_iter().flat_map(Path::components) {
        directory.push(part);
        match fs::symlink_metadata(&directory) {
            Ok(meta) if meta.is_dir() => {}
            Ok(_) => bail!("模型路徑須使用實際資料夾 · {}", directory.display()),
            Err(err) if err.kind() == ErrorKind::NotFound => break,
            Err(err) => return Err(err.into()),
        }
    }
    Ok(())
}

#[derive(Clone, Copy)]
struct Progress {
    bytes: u64,
    ready: u64,
}

fn progress(root: &Path, parts: &[Entry<'_>]) -> Result<Progress> {
    let mut value = Progress { bytes: 0, ready: 0 };
    for part in parts {
        let path = root.join(part.path);
        if let Some(length) = current_size(&path, false)? {
            ensure!(
                length == part.bytes,
                "既有模型檔案的大小不符 · {}",
                part.path
            );
            value.ready += length;
            value.bytes += length;
        } else if let Some(length) = current_size(&root.join(format!("{}.part", part.path)), true)?
        {
            ensure!(length <= part.bytes, "續傳檔案超過模型大小 · {}", part.path);
            value.bytes += length;
        }
    }
    Ok(value)
}

fn download_lock(root: &Path) -> Result<File> {
    let lock = OpenOptions::new()
        .write(true)
        .create(true)
        .truncate(false)
        .mode(0o600)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(root.join(".agenticos-h3-download.lock"))?;
    ensure!(lock.metadata()?.is_file(), "模型目錄的下載鎖無效");
    lock.try_lock().context("此目錄已有模型下載正在執行")?;
    Ok(lock)
}

fn publish_progress(bytes: u64, total: u64) -> io::Result<()> {
    record("B", &format!("{bytes} {total}"))?;
    record("P", &(100 * bytes / total).min(99).to_string())
}

fn fetch(root: &Path, mode: Mode, manifest: &str, runtime: &Path) -> Result<()> {
    let parts = entries(manifest, mode)?;
    for part in &parts {
        check_directories(root, Path::new(part.path))?;
    }
    let total = total_bytes(&parts);
    let mut downloaded = progress(root, &parts)?.bytes;
    let volume = rustix::fs::statvfs(root)?;
    let available = volume.f_frsize.saturating_mul(volume.f_bavail);
    let needed = total.saturating_sub(downloaded);
    publish_progress(downloaded, total)?;
    if available < needed {
        record("F", &format!("{available} {needed}"))?;
        return Err(Preflight::Space.into());
    }
    let stage = tempfile::Builder::new()
        .prefix(".h3-download-")
        .tempdir_in(runtime)?;
    let script = stage.path().join("fetch-model");
    fs::write(&script, FETCHER)?;
    fs::write(stage.path().join("model-files"), manifest)?;
    let mut command = Command::new("/bin/sh");
    command
        .arg(script)
        .arg(mode.name())
        .arg(root)
        .env("AGENTICOS_H3_MANAGED_LOCK", "1");
    let mut next_update = Instant::now();
    let finished = run_worker(
        command,
        "H3 模型下載器",
        |line| {
            if line.is_empty() {
                Ok(())
            } else {
                record("L", line)
            }
        },
        || {
            let now = Instant::now();
            if now >= next_update {
                next_update = now + Duration::from_secs(1);
                let bytes = progress(root, &parts)?.bytes;
                if bytes > downloaded {
                    downloaded = bytes;
                    publish_progress(downloaded, total)?;
                }
            }
            Ok(())
        },
    )?;
    if finished {
        ensure!(
            progress(root, &parts)?.ready == total,
            "仍有模型檔案尚未完成"
        );
        record("B", &format!("{total} {total}"))?;
        record("P", "100")?;
        record("S", "models_ready")?;
    } else {
        record("S", "cancelled")?;
    }
    Ok(())
}

pub(super) fn download(args: &[OsString]) -> Result<()> {
    ensure!(
        (1..=2).contains(&args.len()),
        "用法 download-models text|keyframes [模型目錄]"
    );
    let mode = Mode::parse(&args[0])?;
    let models = args
        .get(1)
        .map(PathBuf::from)
        .unwrap_or(data_dir()?.join("models/h3"));
    if !models.is_absolute() || !models.file_name().is_some_and(|name| name == "h3") {
        return Err(Preflight::Location.into());
    }
    let parent = models.parent().context("缺少模型的上層資料夾")?;
    let _job = job_lock()?;
    fs::create_dir_all(parent)?;
    let parent = fs::canonicalize(parent)?;
    let _directory = download_lock(&parent)?;
    fetch(&parent, mode, MANIFEST, &data_dir()?)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn download_profiles_cover_every_runtime_requirement() -> Result<()> {
        let text = entries(MANIFEST, Mode::Text)?;
        let frames = entries(MANIFEST, Mode::Keyframes)?;
        for &part in super::super::CORE {
            assert!(
                text.iter()
                    .any(|entry| entry.path.strip_prefix("h3/") == Some(part))
            );
        }
        for &part in super::super::KEYFRAMES {
            assert!(
                frames
                    .iter()
                    .any(|entry| entry.path.strip_prefix("h3/") == Some(part))
            );
            assert!(
                !text
                    .iter()
                    .any(|entry| entry.path.strip_prefix("h3/") == Some(part))
            );
        }
        assert_eq!(total_bytes(&text), 127_498_194_981);
        assert_eq!(total_bytes(&frames), 130_352_739_521);
        Ok(())
    }

    #[test]
    fn promotes_verified_partial_download_and_keeps_corrupt_files_unpublished() -> Result<()> {
        let temp = tempfile::tempdir()?;
        let parent = temp.path();
        fs::create_dir(parent.join("h3"))?;
        let part = parent.join("h3/test.bin.part");
        let completed = parent.join("h3/test.bin");
        let manifest = "common 5 2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824 h3/test.bin\n";
        fs::write(&part, b"error")?;
        assert!(fetch(parent, Mode::Text, manifest, parent).is_err());
        assert!(!completed.exists() && fs::read(&part)? == b"error");
        fs::write(&part, b"hello")?;
        fetch(parent, Mode::Text, manifest, parent)?;
        assert!(!part.exists() && fs::read(&completed)? == b"hello");
        Ok(())
    }
}
