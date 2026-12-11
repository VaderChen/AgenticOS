//! 儲存目前檔案帳號最近開啟的一般檔案路徑。
use super::{favorites, hex, label, search};
use serde_json::json;
use std::{
    ffi::OsStr,
    fs,
    io::{self, ErrorKind, Write},
    path::Path,
};

const DB: &str = "file-recents";

pub(crate) fn remember(path: &Path) -> io::Result<()> {
    remember_in(&favorites::config_dir()?, path)
}

fn remember_in(dir: &Path, path: &Path) -> io::Result<()> {
    if !path.is_absolute()
        || path.as_os_str().len() >= favorites::PATH_LIMIT
        || !fs::symlink_metadata(path)?.is_file()
    {
        return Err(ErrorKind::InvalidInput.into());
    }
    favorites::with_lock(dir, DB, |db| {
        let mut paths = favorites::load(db)?;
        if paths.first().is_some_and(|latest| latest == path) {
            return Ok(());
        }
        paths.retain(|old| old != path);
        paths.insert(0, path.to_owned());
        paths.truncate(favorites::ITEM_LIMIT);
        while favorites::validate(&paths).is_err() {
            paths.pop();
        }
        favorites::save(db, &paths)
    })
}

pub(crate) fn latest_name() -> io::Result<String> {
    let paths = favorites::load(&favorites::config_dir()?.join(DB))?;
    Ok(paths.into_iter()
        .filter(|path| path.is_file() && path.iter().all(|part| super::show_name(part, true)))
        .find_map(|path| path.file_name().map(label))
        .unwrap_or_default())
}

pub(super) fn list(out: &mut impl Write, ui: bool, hide_dotfiles: bool) -> io::Result<()> {
    for path in favorites::load(&favorites::config_dir()?.join(DB))? {
        let Some(name) = path.file_name() else {
            continue;
        };
        if hide_dotfiles && path.iter().any(|part| !super::show_name(part, true)) {
            continue;
        }
        if ui {
            search::record(out, &path, name, 'f', None)?;
        } else {
            writeln!(out, "{}", label(path.as_os_str()))?;
        }
    }
    if ui {
        writeln!(out, "S\t0\t0")?;
    }
    Ok(())
}

pub(super) fn clear() -> io::Result<()> {
    favorites::with_lock(&favorites::config_dir()?, DB, |db| favorites::save(db, &[]))
}

pub(super) fn find(out: &mut impl Write, query: &OsStr, ui: bool) -> io::Result<()> {
    find_in(&favorites::config_dir()?, out, query, ui)
}

fn find_in(dir: &Path, out: &mut impl Write, query: &OsStr, ui: bool) -> io::Result<()> {
    let query = query
        .to_str()
        .filter(|text| text.len() <= 2048 && !text.contains('\0'))
        .ok_or(ErrorKind::InvalidInput)?
        .to_lowercase();
    let mut items = Vec::new();
    for path in favorites::load(&dir.join(DB))? {
        let Some(name) = path.file_name() else {
            continue;
        };
        if path.iter().any(|part| !super::show_name(part, true)) {
            continue;
        }
        if !query.is_empty() {
            let folded = path.to_string_lossy().to_lowercase();
            if !query.split_whitespace().all(|word| folded.contains(word)) {
                continue;
            }
        }
        if ui {
            search::record(out, &path, name, 'f', None)?;
        } else {
            let mut item = json!({"path":path.to_string_lossy(),"name":label(name)});
            if path.to_str().is_none() {
                item["path_hex"] = json!(hex(path.as_os_str()));
            }
            items.push(item);
        }
    }
    if ui {
        writeln!(out, "S\t0\t0\t0")
    } else {
        serde_json::to_writer(&mut *out, &json!({"items":items})).map_err(io::Error::other)?;
        writeln!(out)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{ffi::OsString, os::unix::ffi::OsStringExt};

    #[test]
    fn recents_are_bounded_deduplicated_and_keep_raw_filenames() -> io::Result<()> {
        let temp = tempfile::tempdir()?;
        let paths: Vec<_> = (0..favorites::ITEM_LIMIT + 2)
            .map(|i| {
                temp.path()
                    .join(OsString::from_vec(format!("{i}\t\n").into_bytes()))
            })
            .collect();
        for path in &paths {
            fs::write(path, b"sample")?;
            remember_in(temp.path(), path)?;
        }
        remember_in(temp.path(), &paths[2])?;
        let saved = favorites::load(&temp.path().join(DB))?;
        assert_eq!(saved.len(), favorites::ITEM_LIMIT);
        assert_eq!(
            &saved[..2],
            &[paths[2].clone(), paths.last().unwrap().clone()]
        );
        assert!(!saved.contains(&paths[1]));
        favorites::with_lock(temp.path(), DB, |db| favorites::save(db, &[]))?;
        assert!(favorites::load(&temp.path().join(DB))?.is_empty());
        assert!(paths.iter().all(|path| path.is_file()));
        Ok(())
    }
}
