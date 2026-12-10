use super::{hex, label};
use std::{
    collections::BTreeMap,
    ffi::{OsStr, OsString},
    fs::{self, OpenOptions},
    io::{self, ErrorKind, Read, Write},
    os::unix::{
        ffi::{OsStrExt, OsStringExt},
        fs::OpenOptionsExt,
    },
    path::{Path, PathBuf},
};

// 與桌面圖示快照的上限一致。完整清單仍可在檔案視窗檢視。
const MAX_ITEMS: usize = 96;
const MAX_CONFIG_BYTES: usize = 64 * 1024;

fn configured_path(home: &Path, config: &[u8]) -> Option<PathBuf> {
    let value = config
        .split(|&byte| byte == b'\n')
        .find_map(|line| line.trim_ascii().strip_prefix(b"XDG_DESKTOP_DIR="))?
        .trim_ascii();
    let value = value.strip_prefix(b"\"")?.strip_suffix(b"\"")?;
    let (base, suffix) = if let Some(suffix) = value.strip_prefix(b"$HOME/") {
        (home.to_path_buf(), suffix)
    } else if value == b"$HOME" {
        return Some(home.to_path_buf());
    } else {
        (PathBuf::from("/"), value.strip_prefix(b"/")?)
    };
    let mut bytes = Vec::with_capacity(suffix.len());
    let mut rest = suffix.iter().copied();
    while let Some(byte) = rest.next() {
        match byte {
            b'\\' => {
                let escaped = rest.next()?;
                if !matches!(escaped, b'\\' | b'"' | b'$' | b'`') {
                    bytes.push(b'\\');
                }
                bytes.push(escaped);
            }
            b'"' | b'$' | b'`' | 0 => return None,
            _ => bytes.push(byte),
        }
    }
    if bytes.contains(&0) {
        return None;
    }
    Some(base.join(OsString::from_vec(bytes)))
}

fn desktop_path(home: &Path, config_dir: &Path) -> PathBuf {
    let configured = (|| {
        let file = OpenOptions::new()
            .read(true)
            .custom_flags(libc::O_NONBLOCK)
            .open(config_dir.join("user-dirs.dirs"))
            .ok()?;
        if !file.metadata().ok()?.is_file() {
            return None;
        }
        let mut data = Vec::new();
        file.take((MAX_CONFIG_BYTES + 1) as u64)
            .read_to_end(&mut data)
            .ok()?;
        if data.len() > MAX_CONFIG_BYTES {
            return None;
        }
        configured_path(home, &data)
    })();
    configured.unwrap_or_else(|| home.join("Desktop"))
}

fn desktop_items(path: &Path, out: &mut impl Write) -> io::Result<()> {
    let mut items = BTreeMap::new();
    for item in fs::read_dir(path)? {
        let item = item?;
        let name = item.file_name();
        if name.as_bytes().starts_with(b".") || name.len() > 255 {
            continue;
        }
        let kind = match item.file_type() {
            Ok(kind) if kind.is_dir() => 'd',
            Ok(kind) if kind.is_file() => 'f',
            Ok(kind) if kind.is_symlink() => 'l',
            Ok(_) => continue,
            Err(error) if error.kind() == ErrorKind::NotFound => continue,
            Err(error) => return Err(error),
        };
        items.insert(name, kind);
        if items.len() > MAX_ITEMS {
            items.pop_last();
        }
    }
    for (name, kind) in &items {
        writeln!(out, "F\t{kind}\t{}\t{}", hex(name), label(name))?;
    }
    Ok(())
}

fn render(
    home: &Path,
    requested: &Path,
    create: bool,
    ui: bool,
    out: &mut impl Write,
) -> io::Result<()> {
    let existing = match fs::canonicalize(requested) {
        Ok(path) => Some(path),
        Err(error) if error.kind() == ErrorKind::NotFound => None,
        Err(error) => return Err(error),
    };
    if let Some(path) = &existing {
        if path == home || path == Path::new("/") {
            return if ui {
                writeln!(out, "X")
            } else {
                Err(ErrorKind::Unsupported.into())
            };
        }
        if !path.is_dir() {
            return Err(ErrorKind::NotADirectory.into());
        }
    }
    let (path, exists) = match existing {
        Some(path) => (path, true),
        None if create => {
            fs::create_dir_all(requested)?;
            let path = fs::canonicalize(requested)?;
            if path == home || path == Path::new("/") {
                return Err(ErrorKind::Unsupported.into());
            }
            (path, true)
        }
        None => (requested.to_path_buf(), false),
    };
    if !ui {
        out.write_all(path.as_os_str().as_bytes())?;
        return out.write_all(b"\n");
    }
    let watch = if exists {
        path.clone()
    } else {
        path.ancestors()
            .skip(1)
            .find_map(|parent| fs::canonicalize(parent).ok().filter(|p| p.is_dir()))
            .ok_or(ErrorKind::NotFound)?
    };
    writeln!(
        out,
        "D\t{}\t{}\t{}",
        hex(path.as_os_str()),
        hex(watch.as_os_str()),
        u8::from(exists)
    )?;
    if exists {
        desktop_items(&path, out)?;
    }
    writeln!(out, "Z")
}

pub(super) fn run(flags: &[OsString], out: &mut impl Write, ui: bool) -> io::Result<()> {
    let create = match flags {
        [] => false,
        [flag] if flag == OsStr::new("--create") => true,
        _ => return Err(ErrorKind::InvalidInput.into()),
    };
    let home = PathBuf::from(std::env::var_os("HOME").ok_or(ErrorKind::NotFound)?);
    if !home.is_absolute() {
        return Err(ErrorKind::InvalidInput.into());
    }
    let config = std::env::var_os("XDG_CONFIG_HOME")
        .map(PathBuf::from)
        .filter(|path| path.is_absolute())
        .unwrap_or_else(|| home.join(".config"));
    render(
        &home.canonicalize()?,
        &desktop_path(&home, &config),
        create,
        ui,
        out,
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn snapshot_uses_configured_path_preserves_raw_names_and_handles_absence() -> io::Result<()> {
        let temporary = tempfile::tempdir()?;
        let home = temporary.path().canonicalize()?;
        let config = home.join(".config");
        fs::create_dir(&config)?;
        fs::write(
            config.join("user-dirs.dirs"),
            b"# User directories\nXDG_DESKTOP_DIR=\"$HOME/Desk \\$1\"\n",
        )?;
        let path = desktop_path(&home, &config);
        assert_eq!(path, home.join("Desk $1"));
        let mut bytes = Vec::new();
        render(&home, &path, false, true, &mut bytes)?;
        assert!(!path.exists());
        assert!(String::from_utf8(bytes).unwrap().ends_with("\t0\nZ\n"));
        render(&home, &path, true, false, &mut Vec::new())?;
        fs::create_dir(path.join("Sub"))?;
        fs::write(path.join(".隱藏"), b"")?;
        let name = OsStr::from_bytes(b"report\n\xff.txt");
        fs::write(path.join(name), b"sample")?;
        std::os::unix::fs::symlink("Sub", path.join("link"))?;
        let mut bytes = Vec::new();
        render(&home, &path, false, true, &mut bytes)?;
        let result = String::from_utf8(bytes).unwrap();
        assert!(result.contains(&format!("F\tf\t{}\t", hex(name))));
        assert!(result.contains(&format!("F\td\t{}\tSub\n", hex(OsStr::new("Sub")))));
        assert!(result.contains(&format!("F\tl\t{}\tlink\n", hex(OsStr::new("link")))));
        assert_eq!(result.lines().count(), 5);
        let mut disabled = Vec::new();
        render(&home, &home, false, true, &mut disabled)?;
        assert_eq!(disabled, b"X\n");
        assert!(configured_path(&home, b"XDG_DESKTOP_DIR=\"$HOME/$(bad)\"").is_none());
        Ok(())
    }
}
