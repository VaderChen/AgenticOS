//! 使用系統 diff 比較一般文字檔。暫存副本只存在匿名記憶體檔案中。
use crate::{
    files::file_checksum::{read_unchanged, revision_token},
    process,
};
use serde::{Deserialize, Serialize};
use std::{
    ffi::OsStr,
    fs::File,
    io::{self, ErrorKind, Read, Write},
    os::{
        fd::{AsRawFd, FromRawFd},
        unix::process::CommandExt,
    },
    path::Path,
    process::Command,
    time::{Duration, Instant},
};

const FILE_BYTES: u64 = 1024 * 1024;
const FILE_LINES: usize = 50_000;
const PREVIEW_BYTES: usize = 16 * 1024;
const SUMMARY_RANGES: usize = 24;

#[derive(Debug, Default, PartialEq, Eq, Deserialize, Serialize)]
pub struct Summary {
    pub equal: bool,
    pub added_lines: u64,
    pub removed_lines: u64,
    pub hunks: u64,
    pub change_ranges: Vec<ChangeRange>,
    pub ranges_truncated: bool,
}

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Deserialize, Serialize)]
pub struct ChangeRange {
    pub old_start: u32,
    pub old_lines: u32,
    pub new_start: u32,
    pub new_lines: u32,
    pub first_removed: Option<u32>,
    pub first_added: Option<u32>,
}

pub struct Difference {
    pub summary: Summary,
    pub preview: String,
    pub truncated: bool,
    pub preview_ranges: Vec<PreviewRange>,
    pub versions: [(u64, String); 2],
}

pub struct PreviewRange {
    pub offset: usize,
    pub first_removed: Option<u32>,
    pub first_added: Option<u32>,
}

struct Hunk {
    offset: usize,
    range: ChangeRange,
    old_line: u32,
    new_line: u32,
    removed_end: usize,
    added_end: usize,
}

fn range(field: &str, sign: char) -> Option<(u32, u32)> {
    let number = field.strip_prefix(sign)?;
    let (start, count) = number.split_once(',').unwrap_or((number, "1"));
    let start = start.parse::<u32>().ok()?;
    let count = count.parse::<u32>().ok()?;
    (start as usize <= FILE_LINES && count as usize <= FILE_LINES && (start > 0 || count == 0))
        .then_some((start, count))
}

impl Hunk {
    fn parse(line: &[u8], offset: usize) -> Option<Self> {
        let mut fields = std::str::from_utf8(line).ok()?.split_ascii_whitespace();
        if fields.next()? != "@@" {
            return None;
        }
        let (old_start, old_lines) = range(fields.next()?, '-')?;
        let (new_start, new_lines) = range(fields.next()?, '+')?;
        if fields.next()? != "@@" {
            return None;
        }
        Some(Self {
            offset,
            range: ChangeRange {
                old_start,
                old_lines,
                new_start,
                new_lines,
                ..Default::default()
            },
            old_line: old_start,
            new_line: new_start,
            removed_end: 0,
            added_end: 0,
        })
    }
}

#[derive(Default)]
struct PatchScan {
    summary: Summary,
    current: Option<Hunk>,
    preview_hunks: Vec<Hunk>,
    // 只保留行首，長內容行與分段讀取都使用相同的狀態。
    prefix: Vec<u8>,
    position: usize,
    start: usize,
    file_headers: usize,
}

impl PatchScan {
    fn push(&mut self, chunk: &[u8], preview: bool) -> io::Result<()> {
        for part in chunk.split_inclusive(|&b| b == b'\n') {
            let take = part.len().min(64 - self.prefix.len());
            self.prefix.extend_from_slice(&part[..take]);
            self.position += part.len();
            if part.ends_with(b"\n") {
                self.finish_line(preview)?;
                self.start = self.position;
                self.prefix.clear();
            }
        }
        Ok(())
    }

    fn finish_line(&mut self, preview: bool) -> io::Result<()> {
        if self.file_headers < 2 {
            self.file_headers += 1;
        } else if self.prefix.starts_with(b"@@ ") {
            self.finish_hunk(preview);
            self.current =
                Some(Hunk::parse(&self.prefix, self.start).ok_or(ErrorKind::InvalidData)?);
            self.summary.hunks += 1;
        } else if let Some(hunk) = &mut self.current {
            match self.prefix.first() {
                Some(b'-') => {
                    if hunk.range.first_removed.is_none() {
                        hunk.range.first_removed = Some(hunk.old_line);
                        hunk.removed_end = self.position;
                    }
                    hunk.old_line += 1;
                    self.summary.removed_lines += 1;
                }
                Some(b'+') => {
                    if hunk.range.first_added.is_none() {
                        hunk.range.first_added = Some(hunk.new_line);
                        hunk.added_end = self.position;
                    }
                    hunk.new_line += 1;
                    self.summary.added_lines += 1;
                }
                Some(b' ') => {
                    hunk.old_line += 1;
                    hunk.new_line += 1;
                }
                _ => (),
            }
        }
        Ok(())
    }

    fn finish_hunk(&mut self, preview: bool) {
        let Some(hunk) = self.current.take() else {
            return;
        };
        if self.summary.change_ranges.len() < SUMMARY_RANGES {
            self.summary.change_ranges.push(hunk.range);
        } else {
            self.summary.ranges_truncated = true;
        }
        if preview && hunk.offset < PREVIEW_BYTES {
            self.preview_hunks.push(hunk);
        }
    }
}

fn snapshot(file: &mut File, size: u64) -> io::Result<File> {
    if size > FILE_BYTES {
        return Err(ErrorKind::FileTooLarge.into());
    }
    let mut bytes = Vec::with_capacity(size as usize);
    file.take(FILE_BYTES + 1).read_to_end(&mut bytes)?;
    if bytes.len() as u64 > FILE_BYTES
        || bytes.split_inclusive(|&b| b == b'\n').count() > FILE_LINES
    {
        return Err(ErrorKind::FileTooLarge.into());
    }
    let text = std::str::from_utf8(&bytes).map_err(|_| ErrorKind::InvalidData)?;
    if text
        .chars()
        .any(|c| c.is_control() && !matches!(c, '\r' | '\n' | '\t'))
    {
        return Err(ErrorKind::InvalidData.into());
    }
    let raw = unsafe { libc::memfd_create(c"agenticos-diff".as_ptr(), libc::MFD_CLOEXEC) };
    if raw < 0 {
        return Err(io::Error::last_os_error());
    }
    let mut copy = unsafe { File::from_raw_fd(raw) };
    copy.write_all(&bytes)?;
    Ok(copy)
}

fn display_name(path: &Path) -> String {
    path.file_name()
        .unwrap_or_else(|| OsStr::new("file"))
        .to_string_lossy()
        .chars()
        .map(|c| if c.is_control() { '�' } else { c })
        .collect()
}

pub fn compare(
    left: &Path,
    right: &Path,
    expected_left: Option<(u64, u64)>,
    preview: bool,
) -> io::Result<Difference> {
    let executable = [Path::new("/usr/bin/diff"), Path::new("/bin/diff")]
        .into_iter()
        .find(|p| p.is_file())
        .ok_or(ErrorKind::Unsupported)?;
    read_unchanged(left, expected_left, |first, left_meta| {
        let first = snapshot(first, left_meta.len())?;
        read_unchanged(right, None, |second, right_meta| {
            let second = snapshot(second, right_meta.len())?;
            let descriptors = [first.as_raw_fd(), second.as_raw_fd()];
            let mut command = Command::new(executable);
            command
                .env_clear()
                .env("LC_ALL", "C")
                .args(["-a", "-U", "3", "-L"])
                .arg(display_name(left))
                .arg("-L")
                .arg(display_name(right))
                .args(descriptors.map(|fd| format!("/proc/self/fd/{fd}")));
            process::stop_with_parent(&mut command);
            // 僅在子程序中保留這兩個描述元。diff 開啟 /proc 項目時從開頭讀取。
            unsafe {
                command.pre_exec(move || {
                    for fd in descriptors {
                        if libc::fcntl(fd, libc::F_SETFD, 0) < 0 {
                            return Err(io::Error::last_os_error());
                        }
                    }
                    Ok(())
                });
            }
            let mut patch = Vec::new();
            let mut scan = PatchScan::default();
            let mut truncated = false;
            let deadline = Instant::now() + Duration::from_secs(4);
            let status = process::observe_output(
                &mut command,
                &[],
                None,
                4 * FILE_BYTES,
                Some(deadline),
                |chunk| {
                    if preview {
                        let n = chunk.len().min(PREVIEW_BYTES - patch.len());
                        patch.extend_from_slice(&chunk[..n]);
                        truncated |= n < chunk.len();
                    }
                    scan.push(chunk, preview)?;
                    Ok(())
                },
            )
            .map_err(|error| {
                if Instant::now() >= deadline {
                    ErrorKind::TimedOut.into()
                } else {
                    error
                        .downcast::<io::Error>()
                        .unwrap_or_else(io::Error::other)
                }
            })?;
            scan.finish_hunk(preview);
            scan.summary.equal = match status.code() {
                Some(0) => true,
                Some(1) if scan.summary.hunks > 0 => false,
                _ => return Err(io::Error::other("無法產生文字差異")),
            };
            if truncated {
                patch.truncate(patch.iter().rposition(|&b| b == b'\n').map_or(0, |i| i + 1));
            }
            let preview = String::from_utf8(patch).map_err(|_| ErrorKind::InvalidData)?;
            let preview_ranges = scan
                .preview_hunks
                .into_iter()
                .filter(|hunk| preview.as_bytes().get(hunk.offset..hunk.offset + 3) == Some(b"@@ "))
                .map(|hunk| PreviewRange {
                    offset: hunk.offset,
                    first_removed: hunk
                        .range
                        .first_removed
                        .filter(|_| hunk.removed_end <= preview.len()),
                    first_added: hunk
                        .range
                        .first_added
                        .filter(|_| hunk.added_end <= preview.len()),
                })
                .collect();
            let versions = [left_meta, right_meta].map(|meta| (meta.len(), revision_token(meta)));
            Ok(Difference {
                summary: scan.summary,
                preview,
                truncated,
                preview_ranges,
                versions,
            })
        })
    })
}
