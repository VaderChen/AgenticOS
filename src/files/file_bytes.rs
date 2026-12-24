//! 一次讀取一般檔案的指定範圍，翻頁時沿用原檔版本。
use crate::files::file_checksum::{changed, read_unchanged};
use std::{
    fs::Metadata,
    io::{self, ErrorKind, Read, Seek, SeekFrom, Write},
    os::unix::fs::MetadataExt,
    path::Path,
};

pub(crate) fn revision_key(meta: &Metadata) -> String {
    format!(
        "{:x}:{:x}:{:x}:{:x}:{:x}:{:x}:{:x}",
        meta.dev(), meta.ino(), meta.len(), meta.mtime(), meta.mtime_nsec(),
        meta.ctime(), meta.ctime_nsec()
    )
}

pub const PREVIEW_BYTES: usize = 256;
pub const MAX_BYTES: usize = 4096;

pub struct BytePage {
    offset: u64,
    total: u64,
    revision: String,
    bytes: Vec<u8>,
}

pub fn read(
    path: &Path,
    offset: u64,
    limit: usize,
    expected: Option<&str>,
) -> io::Result<BytePage> {
    if !(1..=MAX_BYTES).contains(&limit) || !path.metadata()?.is_file() {
        return Err(ErrorKind::InvalidInput.into());
    }
    read_unchanged(path, None, |file, meta| {
        let revision = revision_key(meta);
        if expected.is_some_and(|previous| previous != revision.as_str()) {
            return Err(changed());
        }
        let total = meta.len();
        let remaining = total
            .checked_sub(offset)
            .ok_or_else(|| io::Error::new(ErrorKind::InvalidInput, "偏移量超出檔案結尾"))?;
        let mut bytes = vec![0; remaining.min(limit as u64) as usize];
        if !bytes.is_empty() {
            file.seek(SeekFrom::Start(offset))?;
            file.read_exact(&mut bytes).map_err(|err| {
                if err.kind() == ErrorKind::UnexpectedEof {
                    changed()
                } else {
                    err
                }
            })?;
        }
        Ok(BytePage {
            offset,
            total,
            revision,
            bytes,
        })
    })
}

impl BytePage {
    pub fn write_preview(&self, mut out: impl Write) -> io::Result<()> {
        writeln!(out, "Q\t{}\t{}\t{}", self.offset, self.total, self.revision)?;
        for byte in &self.bytes {
            write!(out, "{byte:02x}")?;
        }
        Ok(())
    }

    pub fn write_dump(&self, mut out: impl Write) -> io::Result<()> {
        const ROW: usize = 16;
        for (row, bytes) in self.bytes.chunks(ROW).enumerate() {
            let offset = self.offset + (row * ROW) as u64;
            write!(out, "{offset:08x} ")?;
            for column in 0..ROW {
                if column == ROW / 2 {
                    out.write_all(b" ")?;
                }
                if let Some(byte) = bytes.get(column) {
                    write!(out, " {byte:02x}")?;
                } else {
                    out.write_all(b"   ")?;
                }
            }
            out.write_all(b"  |")?;
            for &byte in bytes {
                out.write_all(&[if (b' '..=b'~').contains(&byte) {
                    byte
                } else {
                    b'.'
                }])?;
            }
            writeln!(out, "|")?;
        }
        writeln!(out, "{:08x}", self.offset + self.bytes.len() as u64)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{fs, fs::File};

    #[test]
    fn reads_only_the_requested_part_of_a_large_sparse_file() -> io::Result<()> {
        let directory = tempfile::tempdir()?;
        let path = directory.path().join("大檔");
        let mut file = File::create(&path)?;
        let offset = 1u64 << 33;
        file.seek(SeekFrom::Start(offset))?;
        file.write_all(&[0, b'A', 0xff])?;
        let page = read(&path, offset, PREVIEW_BYTES, None)?;
        assert_eq!(page.total, offset + 3);
        let mut dump = Vec::new();
        page.write_dump(&mut dump)?;
        let dump = String::from_utf8(dump).unwrap();
        assert!(dump.starts_with("200000000  00 41 ff"));
        assert!(dump.ends_with("|.A.|\n200000003\n"));
        assert!(
            read(&path, page.total, 1, Some(&page.revision))?
                .bytes
                .is_empty()
        );
        assert!(read(&path, page.total + 1, 1, None).is_err());
        fs::write(&path, [0, b'A', 0xff])?;
        assert!(matches!(read(&path, 0, 1, Some(&page.revision)),
            Err(error) if error.kind() == ErrorKind::StaleNetworkFileHandle));
        Ok(())
    }
}
