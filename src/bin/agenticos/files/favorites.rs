//! 常用資料夾存於檔案管理員所使用的一般帳號。
use super::{hex, label};
use rustix::fs::{FlockOperation, flock};
use std::{
    env,
    ffi::OsString,
    fs::{self, File, OpenOptions},
    io::{self, ErrorKind, Read, Write},
    os::unix::{ffi::OsStringExt, fs::OpenOptionsExt},
    path::{Path, PathBuf},
};

pub(super) const ITEM_LIMIT: usize = 32;
// 回覆連同每個捷徑的顯示名稱必須容納於桌面的檔案回覆緩衝區。
const BYTE_LIMIT: usize = 60 * 1024;
pub(super) const PATH_LIMIT: usize = 4096;

pub(super) enum Change<'a> {
    Add(&'a Path),
    Remove(&'a Path),
}

pub(super) fn run(change: Option<Change<'_>>, out: &mut impl Write, ui: bool) -> io::Result<()> {
    let config = config_dir()?;
    let rows = match change {
        Some(change) => update(&config, change)?,
        None => load(&config.join("file-favorites"))?,
    };
    if ui {
        out.write_all(b"Q\n")?;
        for path in &rows {
            let name = path.file_name().unwrap_or(path.as_os_str());
            writeln!(out, "{}\t{}", hex(path.as_os_str()), label(name))?;
        }
    } else {
        for path in &rows {
            writeln!(out, "{}", label(path.as_os_str()))?;
        }
    }
    Ok(())
}

pub(super) fn config_dir() -> io::Result<PathBuf> {
    env::var_os("HOME")
        .map(PathBuf::from)
        .filter(|path| path.is_absolute())
        .map(|home| home.join(".config/agenticos"))
        .ok_or(ErrorKind::NotFound.into())
}

pub(super) fn open_regular(path: &Path, create: bool) -> io::Result<File> {
    let file = OpenOptions::new()
        .read(true)
        .write(create)
        .create(create)
        .mode(0o600)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(path)?;
    if !file.metadata()?.is_file() {
        return Err(ErrorKind::InvalidData.into());
    }
    Ok(file)
}

pub(super) fn decode_raw(line: &str) -> Option<OsString> {
    if line.len() % 2 != 0 || line.len() / 2 >= PATH_LIMIT {
        return None;
    }
    let data = line
        .as_bytes()
        .chunks_exact(2)
        .map(|pair| {
            let high = (pair[0] as char).to_digit(16)?;
            let low = (pair[1] as char).to_digit(16)?;
            let byte = (high * 16 + low) as u8;
            (byte != 0).then_some(byte)
        })
        .collect::<Option<Vec<_>>>()?;
    Some(OsString::from_vec(data))
}

pub(super) fn decode(line: &str) -> Option<PathBuf> {
    let path = PathBuf::from(decode_raw(line)?);
    path.is_absolute().then_some(path)
}

pub(super) fn validate(rows: &[PathBuf]) -> io::Result<()> {
    let bytes = rows
        .iter()
        .map(|p| {
            let name = p.file_name().unwrap_or(p.as_os_str());
            2 * p.as_os_str().len() + label(name).len() + 2
        })
        .sum::<usize>();
    if rows.len() > ITEM_LIMIT || bytes + 2 > BYTE_LIMIT {
        return Err(ErrorKind::FileTooLarge.into());
    }
    Ok(())
}

pub(super) fn load(path: &Path) -> io::Result<Vec<PathBuf>> {
    let file = match open_regular(path, false) {
        Ok(file) => file,
        Err(e) if e.kind() == ErrorKind::NotFound => return Ok(Vec::new()),
        Err(e) => return Err(e),
    };
    let mut data = String::new();
    file.take((BYTE_LIMIT + 1) as u64)
        .read_to_string(&mut data)?;
    if data.len() > BYTE_LIMIT {
        return Err(ErrorKind::FileTooLarge.into());
    }
    let mut rows = Vec::new();
    for line in data.lines() {
        let path = decode(line).ok_or(ErrorKind::InvalidData)?;
        if !rows.contains(&path) {
            rows.push(path);
        }
        if rows.len() > ITEM_LIMIT {
            return Err(ErrorKind::FileTooLarge.into());
        }
    }
    validate(&rows)?;
    Ok(rows)
}

pub(super) fn with_lock<T>(
    dir: &Path,
    name: &str,
    action: impl FnOnce(&Path) -> io::Result<T>,
) -> io::Result<T> {
    fs::create_dir_all(dir)?;
    let lock = open_regular(&dir.join(format!("{name}.lock")), true)?;
    flock(&lock, FlockOperation::LockExclusive)?;
    action(&dir.join(name))
}

pub(super) fn save(db: &Path, rows: &[PathBuf]) -> io::Result<()> {
    validate(rows)?;
    let dir = db.parent().ok_or(ErrorKind::InvalidInput)?;
    let mut pending = tempfile::NamedTempFile::new_in(dir)?;
    for path in rows {
        writeln!(pending, "{}", hex(path.as_os_str()))?;
    }
    pending.as_file().sync_all()?;
    pending.persist(db).map_err(|error| error.error)?;
    File::open(dir)?.sync_all()
}

fn update(dir: &Path, change: Change<'_>) -> io::Result<Vec<PathBuf>> {
    with_lock(dir, "file-favorites", |db| apply_change(db, change))
}

fn apply_change(db: &Path, change: Change<'_>) -> io::Result<Vec<PathBuf>> {
    let mut rows = load(db)?;
    match change {
        Change::Add(path) => {
            let path = fs::canonicalize(path)?;
            if path.as_os_str().len() >= PATH_LIMIT {
                return Err(ErrorKind::InvalidInput.into());
            }
            // 以目錄的實際權限核對可讀取性，並保留已解析的絕對路徑。
            fs::read_dir(&path)?;
            if rows.contains(&path) {
                return Ok(rows);
            }
            rows.push(path);
        }
        Change::Remove(path) => {
            let absolute = std::path::absolute(path)?;
            let target = if rows.contains(&absolute) {
                absolute
            } else {
                fs::canonicalize(path).unwrap_or(absolute)
            };
            let previous = rows.len();
            rows.retain(|path| path != &target);
            if rows.len() == previous {
                return Ok(rows);
            }
        }
    }
    save(db, &rows)?;
    Ok(rows)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn favorites_keep_raw_paths_and_remove_stale_shortcuts() -> io::Result<()> {
        let temp = tempfile::tempdir()?;
        let config = temp.path().join("config");
        let raw = temp
            .path()
            .join(OsString::from_vec(b"folder-\xff\t\n".to_vec()));
        let alias = temp.path().join("alias");
        fs::create_dir(&raw)?;
        std::os::unix::fs::symlink(&raw, &alias)?;
        let expected = vec![fs::canonicalize(&raw)?];
        assert_eq!(update(&config, Change::Add(&alias))?, expected);
        assert_eq!(update(&config, Change::Add(&raw))?, expected);
        assert_eq!(load(&config.join("file-favorites"))?, expected);
        fs::remove_dir(&raw)?;
        assert!(update(&config, Change::Remove(&expected[0]))?.is_empty());
        Ok(())
    }

    #[test]
    fn concurrent_favorite_updates_do_not_lose_entries() -> io::Result<()> {
        let temp = tempfile::tempdir()?;
        let config = temp.path().join("config");
        let a = temp.path().join("a");
        let b = temp.path().join("b");
        fs::create_dir(&a)?;
        fs::create_dir(&b)?;
        std::thread::scope(|scope| -> io::Result<()> {
            let first = scope.spawn(|| update(&config, Change::Add(&a)));
            update(&config, Change::Add(&b))?;
            first.join().unwrap()?;
            Ok(())
        })?;
        let rows = load(&config.join("file-favorites"))?;
        assert_eq!(rows.len(), 2);
        assert!(rows.contains(&fs::canonicalize(a)?));
        assert!(rows.contains(&fs::canonicalize(b)?));
        Ok(())
    }
}
