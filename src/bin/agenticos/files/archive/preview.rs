//! 只讀取指定成員的文字開頭，不建立解壓目錄，也不追蹤連結。
use super::*;

const LIMIT: usize = 8192;
const SCAN_LIMIT: u64 = 128 * 1024 * 1024;

fn read_text(member: Member, input: impl Read) -> io::Result<(Member, String)> {
    if member.kind != 'f' {
        return Err(ErrorKind::Unsupported.into());
    }
    let mut bytes = Vec::with_capacity(LIMIT + 1);
    input.take((LIMIT + 1) as u64).read_to_end(&mut bytes)?;
    if bytes.len() as u64 != member.size.min((LIMIT + 1) as u64) {
        return Err(ErrorKind::InvalidData.into());
    }
    let prefix = &bytes[..bytes.len().min(LIMIT)];
    let text = match std::str::from_utf8(prefix) {
        Ok(text) => text,
        Err(err) if bytes.len() > LIMIT && err.error_len().is_none() => {
            std::str::from_utf8(&prefix[..err.valid_up_to()]).map_err(|_| ErrorKind::InvalidData)?
        }
        Err(_) => return Err(ErrorKind::Unsupported.into()),
    };
    if text
        .chars()
        .any(|c| c.is_control() && !matches!(c, '\t' | '\r' | '\n'))
    {
        return Err(ErrorKind::Unsupported.into());
    }
    Ok((member, text.to_owned()))
}

fn tar_text(input: impl Read, index: usize) -> io::Result<(Member, String)> {
    let mut archive = tar::Archive::new(input.take(SCAN_LIMIT));
    for (i, entry) in archive.entries()?.enumerate() {
        let item = entry?;
        if i == index {
            return read_text(tar_format::preview_row(i, &item), item);
        }
    }
    Err(ErrorKind::InvalidInput.into())
}

pub(in super::super) fn preview(
    path: &Path,
    index: usize,
    expected: &str,
    out: &mut impl Write,
) -> io::Result<()> {
    if index >= MAX_ENTRIES || expected.is_empty() {
        return Err(ErrorKind::InvalidInput.into());
    }
    let (dir, name) = open_parent(path)?;
    let file = open_archive(&dir, name)?;
    verify_revision(&dir, name, &file, expected)?;
    let input = file.try_clone()?;
    let (entry, text) = match format_and_suffix(name).map_or(Format::Zip, |v| v.0) {
        Format::Zip => {
            let mut zip = zip_reader(input)?;
            let item = zip.by_index(index).map_err(zip_error)?;
            if item.is_dir()
                || item.is_symlink()
                || item
                    .unix_mode()
                    .is_some_and(|m| !matches!(m & 0o170000, 0 | 0o100000))
            {
                return Err(ErrorKind::Unsupported.into());
            }
            let member = listing_row(
                index,
                'f',
                OsStr::new(item.name()),
                item.size(),
                Some(item.compressed_size()),
            );
            read_text(member, item)?
        }
        Format::Tar => tar_text(io::BufReader::new(input), index)?,
        Format::CompressedTar(c) => tar_text(tar_format::decoder(input, c)?, index)?,
        Format::Seven => {
            let mut result = None;
            let mut remaining = SCAN_LIMIT;
            seven::walk(input, |i, item, stream| {
                remaining = remaining
                    .checked_sub(item.size)
                    .ok_or(ErrorKind::FileTooLarge)?;
                if i == index {
                    if item.is_directory {
                        return Err(ErrorKind::Unsupported.into());
                    }
                    let member = listing_row(i, 'f', OsStr::new(&item.name), item.size, None);
                    result = Some(read_text(member, stream)?);
                }
                Ok(())
            })?;
            result.ok_or(ErrorKind::InvalidInput)?
        }
    };
    verify_revision(&dir, name, &file, expected)?;
    serde_json::to_writer(
        &mut *out,
        &serde_json::json!({
            "revision": expected, "entry": entry, "text": text,
            "truncated": entry.size > text.len() as u64
        }),
    )?;
    writeln!(out)
}
