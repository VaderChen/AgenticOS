//! 串流驗證封存檔，沿用預覽的版本識別碼與檔案服務權限。
use super::{
    ArchiveInput, Compression, Event, Format, MAX_ENTRIES, MemberInput, Progress, format_and_suffix,
    open_archive, open_parent, revision, tar_format::{decoder, parse_error}, verify_revision,
    zip_error, zip_reader,
};
use serde::Serialize;
use std::{
    fs::File,
    io::{self, BufReader, ErrorKind, Read, Write},
    path::Path,
};
use tar::Archive;

#[derive(Serialize)]
struct Verification {
    format: &'static str,
    checked_entries: usize,
    checked_bytes: u64,
    crc32: bool,
    revision: String,
}

fn check_entry(
    input: impl Read,
    size: u64,
    total: &mut u64,
    progress: &mut Progress<'_>,
) -> io::Result<()> {
    if progress.completed == MAX_ENTRIES {
        return Err(ErrorKind::FileTooLarge.into());
    }
    let bytes = io::copy(&mut MemberInput { input, progress }, &mut io::sink())?;
    if bytes != size {
        return Err(io::Error::new(
            ErrorKind::InvalidData,
            "封存項目的資料長度不符",
        ));
    }
    *total = total.checked_add(bytes).ok_or(ErrorKind::FileTooLarge)?;
    progress.completed += 1;
    progress.observe(Event::Checkpoint)
}

fn verify_zip(file: File, progress: &mut Progress<'_>) -> io::Result<u64> {
    let mut archive = zip_reader(file)?;
    let mut bytes = 0;
    for index in 0..archive.len() {
        let item = archive.by_index(index).map_err(zip_error)?;
        let size = item.size();
        // 讀到 EOF 才會比對該成員的 CRC，零位元組項目也要讀。
        check_entry(item, size, &mut bytes, progress)?;
    }
    Ok(bytes)
}

fn verify_tar(input: impl Read, progress: &mut Progress<'_>) -> io::Result<u64> {
    let mut archive = Archive::new(input);
    let mut bytes = 0;
    for entry in archive.entries().map_err(parse_error)? {
        let item = entry.map_err(parse_error)?;
        let size = item.size();
        check_entry(item, size, &mut bytes, progress).map_err(parse_error)?;
    }
    let mut input = archive.into_inner();
    let mut block = [0; 8192];
    // tar 已取走第一個全零區塊。核對第二個區塊，再讀至串流尾端。
    input.read_exact(&mut block[..512]).map_err(parse_error)?;
    if block[..512].iter().any(|&byte| byte != 0) {
        return Err(io::Error::new(ErrorKind::InvalidData, "TAR 結尾區塊不完整"));
    }
    loop {
        progress.observe(Event::Checkpoint)?;
        let count = input.read(&mut block).map_err(parse_error)?;
        if count == 0 {
            return Ok(bytes);
        }
        if block[..count].iter().any(|&byte| byte != 0) {
            return Err(io::Error::new(ErrorKind::InvalidData, "TAR 結尾後有資料"));
        }
    }
}

pub(in super::super) fn verify(
    path: &Path,
    expected: Option<(&str, usize)>,
    out: &mut impl Write,
) -> io::Result<()> {
    let (dir, name) = open_parent(path)?;
    let file = open_archive(&dir, name)?;
    let version = revision(&file)?;
    if let Some((stamp, total)) = expected {
        if stamp != version {
            return Err(ErrorKind::StaleNetworkFileHandle.into());
        }
        if total > MAX_ENTRIES {
            return Err(ErrorKind::FileTooLarge.into());
        }
    }
    let format = format_and_suffix(&name).map_or(Format::Zip, |(format, _)| format);
    let (entries, result) = {
        let mut progress = Progress::start(
            out,
            expected.is_some(),
            expected.map_or(1, |(_, total)| total.max(1)),
        )?;
        progress.observe(Event::Checkpoint)?;
        let input = ArchiveInput { file: file.try_clone()?, cancellable: progress.enabled() };
        let result = match format {
            Format::Seven => {
                let mut bytes = 0;
                super::seven::walk(input.file, |_, entry, stream| {
                    check_entry(stream, entry.size, &mut bytes, &mut progress)
                }).map(|_| bytes)
            }
            Format::Zip => verify_zip(input.file, &mut progress),
            Format::Tar => verify_tar(BufReader::new(input), &mut progress),
            Format::CompressedTar(compression) => {
                verify_tar(decoder(input, compression)?, &mut progress).map_err(|error| {
                    // flate2 用 InvalidInput 回報 gzip 尾端的 CRC 或長度不符。
                    if matches!(compression, Compression::Gzip) && error.kind() == ErrorKind::InvalidInput {
                        io::Error::new(ErrorKind::InvalidData, error)
                    } else {
                        error
                    }
                })
            }
        };
        progress.observe(Event::Checkpoint)?;
        (progress.completed, result)
    };
    if result.as_ref().is_err_and(|error| {
        matches!(
            error.kind(),
            ErrorKind::ConnectionAborted | ErrorKind::Interrupted
        )
    }) {
        return Err(ErrorKind::Interrupted.into());
    }
    verify_revision(&dir, &name, &file, &version)?;
    let bytes = result?;
    if expected.is_some_and(|(_, total)| total != entries) {
        return Err(ErrorKind::StaleNetworkFileHandle.into());
    }
    let (format, code, crc32) = match format {
        Format::Zip => ("zip", 'Z', true),
        Format::Seven => ("7z", '7', false),
        Format::CompressedTar(Compression::Xz) => ("tar_xz", 'X', false),
        Format::CompressedTar(Compression::Bzip) => ("tar_bzip2", 'B', true),
        Format::Tar => ("tar", 'T', false),
        Format::CompressedTar(Compression::Gzip) => ("tar_gzip", 'G', true),
        Format::CompressedTar(Compression::Zstandard) => ("tar_zstd", 'S', false),
    };
    if expected.is_some() {
        writeln!(out, "V\t{code}\t{entries}\t{bytes}")
    } else {
        serde_json::to_writer(
            &mut *out,
            &Verification {
                format,
                checked_entries: entries,
                checked_bytes: bytes,
                crc32,
                revision: version,
            },
        )?;
        writeln!(out)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use flate2::{Compression, write::GzEncoder};
    use std::{fs, io::Cursor};
    use zip::{CompressionMethod, ZipWriter, write::SimpleFileOptions};

    #[test]
    fn archive_verification_checks_payload_crc_and_tar_end() -> anyhow::Result<()> {
        let root = tempfile::tempdir()?;
        let path = |name: &str| root.path().join(name);
        let bytes = b"Archive verification payload for CJK file names.";

        let mut zip = ZipWriter::new(Cursor::new(Vec::new()));
        zip.start_file(
            "驗證.txt",
            SimpleFileOptions::default().compression_method(CompressionMethod::Stored),
        )?;
        zip.write_all(bytes)?;
        zip.start_file(
            "空白.txt",
            SimpleFileOptions::default().compression_method(CompressionMethod::Deflated),
        )?;
        let mut zip = zip.finish()?.into_inner();
        fs::write(path("valid.zip"), &zip)?;
        let location = zip
            .windows(bytes.len())
            .position(|part| part == bytes)
            .unwrap();
        zip[location] ^= 1;
        fs::write(path("bad.zip"), &zip)?;

        let mut tar = tar::Builder::new(Vec::new());
        let mut header = tar::Header::new_gnu();
        header.set_size(bytes.len() as u64);
        header.set_mode(0o644);
        header.set_cksum();
        tar.append_data(&mut header, "驗證.txt", &bytes[..])?;
        let tar = tar.into_inner()?;
        fs::write(path("valid.tar"), &tar)?;
        fs::write(path("short.tar"), &tar[..512 + bytes.len() - 1])?;
        fs::write(path("missing-end.tar"), &tar[..tar.len() - 512])?;
        let mut gzip = GzEncoder::new(Vec::new(), Compression::default());
        gzip.write_all(&tar)?;
        let mut gzip = gzip.finish()?;
        fs::write(path("valid.tgz"), &gzip)?;
        let checksum = gzip.len() - 8;
        gzip[checksum] ^= 1;
        fs::write(path("bad-gzip.tgz"), &gzip)?;

        for (name, format, count, crc) in [
            ("valid.zip", "zip", 2, true),
            ("valid.tar", "tar", 1, false),
            ("valid.tgz", "tar_gzip", 1, true),
        ] {
            let mut out = Vec::new();
            verify(&path(name), None, &mut out)?;
            let report: serde_json::Value = serde_json::from_slice(&out)?;
            assert_eq!(report["format"], format);
            assert_eq!(report["checked_entries"], count);
            assert_eq!(report["checked_bytes"], bytes.len());
            assert_eq!(report["crc32"], crc);
        }
        for name in ["bad.zip", "short.tar", "missing-end.tar", "bad-gzip.tgz"] {
            let mut out = Vec::new();
            assert_eq!(
                verify(&path(name), None, &mut out).unwrap_err().kind(),
                ErrorKind::InvalidData,
                "{name}"
            );
            assert!(out.is_empty());
        }
        let mut out = Vec::new();
        assert_eq!(
            verify(&path("valid.zip"), Some(("stale", 2)), &mut out)
                .unwrap_err()
                .kind(),
            ErrorKind::StaleNetworkFileHandle
        );
        assert_eq!(fs::read_dir(root.path())?.count(), 7);
        Ok(())
    }
}
