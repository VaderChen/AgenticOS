//! 使用系統 diff 比較一般文字檔。暫存副本只存在匿名記憶體檔案中。
use crate::{file_checksum::read_unchanged, process};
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

#[derive(Debug, Default, PartialEq, Eq, Deserialize, Serialize)]
pub struct Summary {
    pub equal: bool,
    pub added_lines: u64,
    pub removed_lines: u64,
    pub hunks: u64,
}

pub struct Difference {
    pub summary: Summary,
    pub preview: String,
    pub truncated: bool,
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
            let mut summary = Summary::default();
            let mut headers = 2;
            let mut beginning = true;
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
                    for line in chunk.split_inclusive(|&b| b == b'\n') {
                        if beginning {
                            if headers > 0 {
                                headers -= 1;
                            } else {
                                match line[0] {
                                    b'@' => summary.hunks += 1,
                                    b'+' => summary.added_lines += 1,
                                    b'-' => summary.removed_lines += 1,
                                    _ => (),
                                }
                            }
                        }
                        beginning = line.ends_with(b"\n");
                    }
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
            summary.equal = match status.code() {
                Some(0) => true,
                Some(1) if summary.hunks > 0 => false,
                _ => return Err(io::Error::other("無法產生文字差異")),
            };
            if truncated {
                patch.truncate(patch.iter().rposition(|&b| b == b'\n').map_or(0, |i| i + 1));
            }
            let preview = String::from_utf8(patch).map_err(|_| ErrorKind::InvalidData)?;
            Ok(Difference {
                summary,
                preview,
                truncated,
            })
        })
    })
}
