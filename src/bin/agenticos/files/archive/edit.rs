use super::*;
use sevenz_rust2::{ArchiveEntry, ArchiveWriter};
use std::collections::BTreeSet;

// 只接受明確選取的普通檔案。封存內既有的同名檔案及目錄不覆寫。
pub(in super::super) fn edit(
    path: &Path,
    expected: &str,
    remove: bool,
    args: &[OsString],
    out: &mut impl Write,
) -> io::Result<()> {
    if args.is_empty() || args.len() > 64 || remove && args.len() != 1 {
        return Err(ErrorKind::InvalidInput.into());
    }
    let (dir, name) = open_parent(path)?;
    let file = open_archive(&dir, name)?;
    file.try_lock().map_err(io::Error::from)?;
    verify_revision(&dir, name, &file, expected)?;
    let meta = file.metadata()?;
    let mut pending = BTreeSet::new();
    let mut additions = Vec::new();
    let mut roots = BTreeSet::new();
    if remove {
        pending.extend(selection_indices(&args[0])?)
    } else {
        for arg in args {
            let (parent, leaf) = open_parent(Path::new(arg))?;
            let src = open_archive(&parent, leaf)?;
            let stat = src.metadata()?;
            let key = leaf.to_str().ok_or(ErrorKind::InvalidInput)?;
            entry_path(leaf)?;
            if (stat.dev(), stat.ino()) == (meta.dev(), meta.ino()) || !roots.insert(key) {
                return Err(ErrorKind::AlreadyExists.into());
            }
            additions.push((key, src));
        }
    }
    let mut count = additions.len();
    let mut keep = |i: usize, key: &str, directory: bool| -> io::Result<bool> {
        let path = entry_path(OsStr::new(key))?;
        let root = path
            .iter()
            .next()
            .and_then(OsStr::to_str)
            .ok_or(ErrorKind::InvalidData)?;
        if roots.contains(root) {
            return Err(ErrorKind::AlreadyExists.into());
        }
        if pending.remove(&i) {
            if directory {
                return Err(ErrorKind::InvalidInput.into());
            }
            return Ok(false);
        }
        count += 1;
        if count > MAX_ENTRIES {
            return Err(ErrorKind::FileTooLarge.into());
        }
        Ok(true)
    };
    let parent = fd_path(&dir);
    let stage = tempfile::NamedTempFile::new_in(&parent)?;
    let dest = stage.as_file().try_clone()?;
    match format_and_suffix(name).map(|v| v.0) {
        Some(Format::Zip) => {
            let mut src = zip_reader(file.try_clone()?)?;
            let mut writer = ZipWriter::new(dest);
            writer.set_raw_comment(src.comment().into());
            for i in 0..src.len() {
                let item = src.by_index_raw(i).map_err(zip_error)?;
                if item.encrypted() || item.is_symlink() {
                    return Err(ErrorKind::Unsupported.into());
                }
                if keep(i, item.name(), item.is_dir())? {
                    writer.raw_copy_file(item).map_err(zip_error)?;
                }
            }
            for (key, mut input) in additions {
                let size = input.metadata()?.len();
                writer
                    .start_file(
                        key,
                        SimpleFileOptions::default().large_file(size >= u32::MAX as u64),
                    )
                    .map_err(zip_error)?;
                if io::copy(&mut input, &mut writer)? != size {
                    return Err(ErrorKind::InvalidData.into());
                }
            }
            writer.finish().map_err(zip_error)?;
        }
        Some(Format::Seven) => {
            let mut writer = ArchiveWriter::new(dest).map_err(seven::error)?;
            writer.set_content_methods(vec![
                sevenz_rust2::encoder_options::Lzma2Options::from_level(2).into(),
            ]);
            seven::walk(file.try_clone()?, |i, e, stream| {
                if keep(i, &e.name, e.is_directory)? {
                    // sevenz-rust2 0.20.2 的 write_file_anti_items 將無串流項目的
                    // is_anti_item 反向寫入。來源已排除刪除標記，輸出前再讀回確認。
                    let mut entry = e.clone();
                    entry.is_anti_item = !entry.has_stream;
                    let written = writer
                        .push_archive_entry(entry, e.has_stream.then_some(stream))
                        .map_err(seven::error)?;
                    if written.size != e.size {
                        return Err(ErrorKind::InvalidData.into());
                    }
                }
                Ok(())
            })?;
            for (key, input) in additions {
                let size = input.metadata()?.len();
                let e = writer
                    .push_archive_entry(ArchiveEntry::new_file(key), Some(input))
                    .map_err(seven::error)?;
                if e.size != size {
                    return Err(ErrorKind::InvalidData.into());
                }
            }
            writer.finish()?;
            let (_, total, _) = seven::listing(stage.reopen()?, 0, "")?;
            if total != count {
                return Err(ErrorKind::InvalidData.into());
            }
        }
        _ => return Err(ErrorKind::Unsupported.into()),
    }
    if !pending.is_empty() {
        return Err(ErrorKind::NotFound.into());
    }
    fs::fchmod(stage.as_file(), Mode::from_raw_mode(meta.mode() & 0o777))?;
    stage.as_file().sync_all()?;
    verify_revision(&dir, name, &file, expected)?;
    stage.persist(parent.join(name)).map_err(|e| e.error)?;
    listing(path, 0, None, Listing::Json, out)
}
