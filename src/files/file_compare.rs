//! 逐位元組比對一般檔案，並核對讀取期間的檔案身分和版本。
#[cfg(target_os = "linux")]
pub mod text;

use crate::files::file_checksum::{changed, read_unchanged};
use serde::{Deserialize, Serialize};
use std::{
    fs::File,
    io::{self, ErrorKind, Read},
    path::Path,
};

const BLOCK: usize = 64 * 1024;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum DifferenceKind {
    Content,
    LeftEof,
    RightEof,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub struct Difference {
    pub kind: DifferenceKind,
    pub byte: u64,
    pub line: u64,
}

#[derive(Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct Comparison {
    pub equal: bool,
    pub left_size: u64,
    pub right_size: u64,
    pub matching_prefix_bytes: u64,
    pub first_difference: Option<Difference>,
}

fn read_block(file: &mut File, buffer: &mut [u8], done: u64, size: u64) -> io::Result<usize> {
    let mut read = 0;
    while read < buffer.len() {
        match file.read(&mut buffer[read..]) {
            Ok(0) => break,
            Ok(count) => {
                read += count;
                // 虛擬檔案可能回報零長度。允許讀取穩定內容，持續增長則及早退出。
                if done.saturating_add(read as u64) > size && file.metadata()?.len() != size {
                    return Err(changed());
                }
            }
            Err(err) if err.kind() == ErrorKind::Interrupted => {}
            Err(err) => return Err(err),
        }
    }
    Ok(read)
}

// 目錄比對只需知道內容是否相同。整次掃描共用兩塊緩衝區，略過行號計算。
#[cfg(any(target_os = "linux", target_os = "macos"))]
#[derive(Default)]
pub(crate) struct ContentBuffers(Vec<u8>);

#[cfg(any(target_os = "linux", target_os = "macos"))]
impl ContentBuffers {
    pub fn equal(&mut self, a: &mut File, b: &mut File, size: u64) -> io::Result<bool> {
        self.0.resize(2 * BLOCK, 0);
        let (left, right) = self.0.split_at_mut(BLOCK);
        let mut read = 0;
        loop {
            let n = read_block(a, left, read, size)?;
            let m = read_block(b, right, read, size)?;
            if n != m || left[..n] != right[..m] {
                return Ok(false);
            }
            read += n as u64;
            if n < BLOCK {
                return Ok(true);
            }
        }
    }
}

pub fn compare(
    left: &Path,
    right: &Path,
    expected_left: Option<(u64, u64)>,
    mut progress: impl FnMut(u64, u64) -> io::Result<()>,
) -> io::Result<Comparison> {
    progress(0, 0)?;
    read_unchanged(left, expected_left, |left, left_metadata| {
        read_unchanged(right, None, |right, right_metadata| {
            let (left_size, right_size) = (left_metadata.len(), right_metadata.len());
            let mut left_block = [0; BLOCK];
            let mut right_block = [0; BLOCK];
            let mut matched = 0;
            let mut line = 1;
            let first_difference = loop {
                progress(matched, left_size.min(right_size))?;
                let a = read_block(left, &mut left_block, matched, left_size)?;
                let b = read_block(right, &mut right_block, matched, right_size)?;
                let common = a.min(b);
                let matching = if left_block[..common] == right_block[..common] {
                    common
                } else {
                    (0..common)
                        .find(|&i| left_block[i] != right_block[i])
                        .unwrap_or(common)
                };
                matched += matching as u64;
                line += left_block[..matching]
                    .iter()
                    .filter(|&&byte| byte == b'\n')
                    .count() as u64;
                let kind = if matching < common {
                    DifferenceKind::Content
                } else if a < b {
                    DifferenceKind::LeftEof
                } else if a > b {
                    DifferenceKind::RightEof
                } else if a < BLOCK {
                    break None;
                } else {
                    continue;
                };
                break Some(Difference {
                    kind,
                    byte: matched + 1,
                    line,
                });
            };
            Ok(Comparison {
                equal: first_difference.is_none(),
                left_size,
                right_size,
                matching_prefix_bytes: matched,
                first_difference,
            })
        })
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{fs, os::unix::fs::symlink};

    #[test]
    fn compares_binary_data_and_reports_a_one_based_byte_and_line() -> io::Result<()> {
        let dir = tempfile::tempdir()?;
        let a = dir.path().join("甲");
        let b = dir.path().join("乙");
        let mut content = vec![0; BLOCK + 3];
        content[12] = b'\n';
        content[BLOCK] = b'\n';
        fs::write(&a, &content)?;
        fs::write(&b, &content)?;
        let equal = compare(&a, &b, None, |_, _| Ok(()))?;
        assert!(equal.equal && equal.matching_prefix_bytes == (BLOCK + 3) as u64);
        content[BLOCK + 1] = b'x';
        fs::write(&b, &content)?;
        assert_eq!(
            compare(&a, &b, None, |_, _| Ok(()))?.first_difference,
            Some(Difference {
                kind: DifferenceKind::Content,
                byte: BLOCK as u64 + 2,
                line: 3,
            })
        );
        fs::write(&a, [])?;
        assert_eq!(
            compare(&a, &b, None, |_, _| Ok(()))?.first_difference,
            Some(Difference {
                kind: DifferenceKind::LeftEof,
                byte: 1,
                line: 1,
            })
        );
        assert_eq!(
            compare(&b, &a, None, |_, _| Ok(()))?
                .first_difference
                .unwrap()
                .kind,
            DifferenceKind::RightEof
        );
        fs::write(&b, [])?;
        assert!(compare(&a, &b, None, |_, _| Ok(()))?.equal);
        Ok(())
    }

    #[test]
    fn verifies_identity_and_honors_cancellation() -> io::Result<()> {
        use std::os::unix::fs::MetadataExt;
        let dir = tempfile::tempdir()?;
        let a = dir.path().join("a");
        let b = dir.path().join("b");
        let link = dir.path().join("link");
        fs::write(&a, vec![0; BLOCK * 2])?;
        fs::write(&b, vec![0; BLOCK * 2])?;
        symlink(&a, &link)?;
        let metadata = fs::metadata(&a)?;
        let expected = Some((metadata.dev(), metadata.ino()));
        assert!(compare(&a, &link, expected, |_, _| Ok(()))?.equal);
        assert_eq!(
            compare(&link, &b, expected, |_, _| Ok(()))
                .unwrap_err()
                .kind(),
            ErrorKind::StaleNetworkFileHandle
        );
        let replaced = compare(&a, &b, expected, |read, _| {
            if read == BLOCK as u64 {
                fs::rename(&b, dir.path().join("old"))?;
                fs::write(&b, [0])?;
            }
            Ok(())
        });
        assert_eq!(
            replaced.unwrap_err().kind(),
            ErrorKind::StaleNetworkFileHandle
        );
        let cancelled = compare(&a, &b, expected, |_, _| Err(ErrorKind::Interrupted.into()));
        assert_eq!(cancelled.unwrap_err().kind(), ErrorKind::Interrupted);
        Ok(())
    }
}
