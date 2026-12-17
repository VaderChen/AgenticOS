use super::*;
use sevenz_rust2::{ArchiveEntry, ArchiveReader, Password};

pub(super) fn error(e: sevenz_rust2::Error) -> io::Error {
    match e {
        sevenz_rust2::Error::Io(inner, _) => inner,
        other => io::Error::new(ErrorKind::InvalidData, other.to_string()),
    }
}

fn reader(file: File) -> io::Result<ArchiveReader<File>> {
    let archive = ArchiveReader::new(file, Password::empty()).map_err(error)?;
    if archive.archive().files.len() > MAX_ENTRIES {
        return Err(ErrorKind::FileTooLarge.into());
    }
    if archive
        .archive()
        .files
        .iter()
        .any(|e| e.is_anti_item || e.name.len() > MAX_PATH)
    {
        return Err(ErrorKind::Unsupported.into());
    }
    Ok(archive)
}

pub(super) fn listing(file: File, first: usize, query: &str) -> io::Result<MemberPage> {
    let archive = reader(file)?;
    let entries = &archive.archive().files;
    let matches: Vec<_> = entries
        .iter()
        .enumerate()
        .filter(|(_, e)| query.is_empty() || e.name.to_lowercase().contains(query))
        .collect();
    let start = first.min(matches.len().saturating_sub(1));
    let page = matches
        .iter()
        .skip(start)
        .take(PAGE)
        .map(|&(i, e)| {
            listing_row(
                i,
                if e.is_directory { 'd' } else { 'f' },
                OsStr::new(&e.name),
                e.size,
                None,
            )
        })
        .collect();
    Ok((start, matches.len(), page))
}

// 固實壓縮及空檔的解碼次序可能與目錄不同，沿用清單的原始索引。
pub(super) fn walk(
    file: File,
    mut visit: impl FnMut(usize, &ArchiveEntry, &mut dyn Read) -> io::Result<()>,
) -> io::Result<()> {
    let mut r = reader(file)?;
    let mut indices = std::collections::HashMap::new();
    for (i, e) in r.archive().files.iter().enumerate() {
        if indices.insert(e.name.clone(), i).is_some() {
            return Err(ErrorKind::InvalidData.into());
        }
    }
    r.for_each_entries(|e, stream| {
        let i = indices
            .remove(&e.name)
            .ok_or_else(|| io::Error::from(ErrorKind::InvalidData))?;
        visit(i, e, stream)?;
        io::copy(stream, &mut io::sink())?;
        Ok(true)
    })
    .map_err(error)?;
    if !indices.is_empty() {
        return Err(ErrorKind::InvalidData.into());
    }
    Ok(())
}

pub(super) fn unpack(
    file: File,
    result: &mut Extraction,
    mut single: Option<(usize, &mut Progress<'_>)>,
) -> io::Result<()> {
    let mut found = false;
    walk(file, |i, e, input| {
        let name = OsStr::new(&e.name);
        if let Some((index, progress)) = &mut single {
            if *index == i && !e.is_directory {
                found = true;
                result.member(name, e.size, 0o644, None, input, progress)?;
            }
        } else if result.pending.is_none() || (!e.is_directory && result.include(i)) {
            let path = entry_path(name)?;
            if e.is_directory {
                result.directory(&path, None)?
            } else {
                result.file(&path, e.size, 0o644, None, input)?
            }
        }
        Ok(())
    })?;
    if single.is_some() && !found {
        return Err(ErrorKind::NotFound.into());
    }
    Ok(())
}
