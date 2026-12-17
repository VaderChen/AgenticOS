use super::{ArchiveInput, Extraction, MAX_ENTRIES, Member, MemberPage, PAGE, Progress, entry_path, listing_row};
use flate2::bufread::MultiGzDecoder;
use std::{
    ffi::OsStr,
    fs::File,
    io::{self, BufReader, ErrorKind, Read},
    os::unix::ffi::OsStrExt,
    time::{Duration, UNIX_EPOCH},
};
use tar::{Archive, Entries, Entry};

pub(super) fn parse_error(error: io::Error) -> io::Error {
    match error.kind() {
        ErrorKind::Other | ErrorKind::UnexpectedEof => {
            io::Error::new(ErrorKind::InvalidData, error)
        }
        _ => error,
    }
}

#[derive(Clone, Copy)]
pub(super) enum Compression {
    Xz,
    Bzip,
    Gzip,
    Zstandard,
}

pub(super) fn decoder(input: impl Read + 'static, compression: Compression) -> io::Result<Box<dyn Read>> {
    match compression {
        Compression::Xz => Ok(Box::new(lzma_rust2::XzReader::new(BufReader::new(input), true))),
        Compression::Bzip => Ok(Box::new(bzip2::read::MultiBzDecoder::new(BufReader::new(input)))),
        Compression::Gzip => Ok(Box::new(MultiGzDecoder::new(BufReader::new(input)))),
        Compression::Zstandard => {
            let mut decoder = zstd::stream::read::Decoder::new(input).map_err(parse_error)?;
            // 限制解碼視窗至 128 MiB，保留封存工作程序內的解析空間。
            decoder.window_log_max(27).map_err(parse_error)?;
            Ok(Box::new(decoder))
        }
    }
}

pub(super) fn preview_row<R: Read>(index: usize, entry: &Entry<'_, R>) -> Member {
    let kind = entry.header().entry_type();
    let code = if kind.is_dir() {
        'd'
    } else if kind.is_hard_link() || kind.is_symlink() {
        'l'
    } else if kind.is_file() || kind.is_gnu_sparse() {
        'f'
    } else {
        'o'
    };
    listing_row(
        index,
        code,
        OsStr::from_bytes(&entry.path_bytes()),
        entry.size(),
        None,
    )
}

fn index<R: Read>(entries: Entries<'_, R>, first: usize, query: &str) -> io::Result<MemberPage> {
    let mut page = Vec::new();
    let mut previous = None;
    let mut total = 0;
    let end = first.saturating_add(PAGE);
    for (original, entry) in entries.enumerate() {
        let entry = entry.map_err(parse_error)?;
        if original == MAX_ENTRIES {
            return Err(ErrorKind::FileTooLarge.into());
        }
        if !query.is_empty() && !String::from_utf8_lossy(&entry.path_bytes()).to_lowercase().contains(query) {
            continue;
        }
        if total < first {
            previous = Some((original, entry));
        } else if total < end {
            page.push(preview_row(original,&entry));
        }
        total += 1;
    }
    if page.is_empty()
        && let Some((original, entry)) = previous
    {
        page.push(preview_row(original,&entry));
    }
    Ok((first.min(total.saturating_sub(1)), total, page))
}

pub(super) fn listing(file: File, first: usize, query: &str) -> io::Result<MemberPage> {
    let mut archive = Archive::new(BufReader::new(file));
    index(archive.entries_with_seek().map_err(parse_error)?, first, query)
}

pub(super) fn listing_compressed(file: File, first: usize, compression: Compression, query: &str) -> io::Result<MemberPage> {
    let mut archive = Archive::new(decoder(file, compression)?);
    let page = index(archive.entries().map_err(parse_error)?, first, query)?;
    // TAR 讀到結束標頭就會停止，繼續驗證壓縮串流結尾。
    io::copy(&mut archive.into_inner(), &mut io::sink()).map_err(parse_error)?;
    Ok(page)
}

fn modified(header: &tar::Header) -> Option<std::time::SystemTime> {
    header.mtime().ok().and_then(|secs| UNIX_EPOCH.checked_add(Duration::from_secs(secs)))
}

fn extract<R: Read>(archive: &mut Archive<R>, result: &mut Extraction) -> io::Result<()> {
    for (index, entry) in archive.entries().map_err(parse_error)?.enumerate() {
        let entry = entry.map_err(parse_error)?;
        if index == MAX_ENTRIES {
            return Err(ErrorKind::FileTooLarge.into());
        }
        if !result.include(index) { continue; }
        let ty = entry.header().entry_type();
        if result.pending.is_some() && !(ty.is_file() || ty.is_gnu_sparse()) {
            return Err(ErrorKind::Unsupported.into());
        }
        let name = entry_path(OsStr::from_bytes(&entry.path_bytes()))?;
        let header = entry.header();
        let kind = header.entry_type();
        let modified = modified(header);
        if kind.is_dir() {
            result.directory(&name, modified)?;
        } else if kind.is_symlink() || kind.is_hard_link() {
            let link = entry.link_name_bytes().ok_or(ErrorKind::InvalidData)?;
            let link = OsStr::from_bytes(&link);
            if kind.is_symlink() {
                result.symlink(&name, link.to_owned())?;
            } else {
                result.hard_link(&name, link)?;
            }
        } else if kind.is_file() || kind.is_gnu_sparse() {
            result.file(
                &name,
                entry.size(),
                header.mode().map_err(parse_error)?,
                modified,
                entry,
            )?;
        } else {
            return Err(ErrorKind::Unsupported.into());
        }
    }
    Ok(())
}

pub(super) fn unpack(file: File, result: &mut Extraction) -> io::Result<()> {
    extract(&mut Archive::new(BufReader::new(file)), result)
}

pub(super) fn unpack_compressed(file: File, result: &mut Extraction, compression: Compression) -> io::Result<()> {
    let mut archive = Archive::new(decoder(file, compression)?);
    extract(&mut archive, result)?;
    io::copy(&mut archive.into_inner(), &mut io::sink()).map_err(parse_error)?;
    Ok(())
}

fn extract_member<R: Read>(
    entries: Entries<'_, R>, index: usize, result: &mut Extraction, progress: &mut Progress<'_>,
) -> io::Result<()> {
    for (current, entry) in entries.enumerate() {
        let entry = entry.map_err(parse_error)?;
        progress.observe(super::Event::Checkpoint)?;
        if current != index {
            continue;
        }
        let header = entry.header();
        let kind = header.entry_type();
        if !kind.is_file() && !kind.is_gnu_sparse() {
            return Err(ErrorKind::Unsupported.into());
        }
        let name = entry.path_bytes().into_owned();
        return result.member(
            OsStr::from_bytes(&name), entry.size(), header.mode().map_err(parse_error)?,
            modified(header), entry, progress,
        ).map_err(parse_error);
    }
    Err(ErrorKind::NotFound.into())
}

pub(super) fn unpack_member(
    file: File, index: usize, result: &mut Extraction, progress: &mut Progress<'_>,
) -> io::Result<()> {
    let mut archive = Archive::new(BufReader::new(file));
    extract_member(archive.entries_with_seek().map_err(parse_error)?, index, result, progress)
}

pub(super) fn unpack_compressed_member(
    file: File, index: usize, result: &mut Extraction, progress: &mut Progress<'_>, compression: Compression,
) -> io::Result<()> {
    let input = ArchiveInput { file, cancellable: progress.enabled() };
    let mut archive = Archive::new(decoder(input, compression)?);
    extract_member(archive.entries().map_err(parse_error)?, index, result, progress)?;
    io::copy(&mut archive.into_inner(), &mut io::sink()).map_err(parse_error)?;
    Ok(())
}
