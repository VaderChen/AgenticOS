//! 輸出新增的完整日誌行，並處理 syslog 檔案輪替。
use super::{Source, journal_command, matches_line, open_log_file, prepare_command, service_tag, source, system_keyword};
use anyhow::{Context, Result, ensure};
use rustix::fs::inotify::{self, CreateFlags, ReadFlags, WatchFlags};
use std::{
    fs::{File, Metadata},
    io::{self, Read, Seek, SeekFrom},
    mem::MaybeUninit,
    os::unix::{
        ffi::OsStrExt,
        fs::{FileExt, MetadataExt},
    },
    path::Path,
    process::Command,
};

const LINE_BYTES: usize = 4096;

pub enum FollowEvent<'a> {
    Ready(&'a str),
    Entry {
        source: &'a str,
        text: &'a str,
        truncated: bool,
    },
}

pub fn follow_system(filter: &str, emit: impl FnMut(FollowEvent<'_>) -> Result<()>) -> Result<()> {
    let keyword = system_keyword(filter)?;
    follow(None, &keyword, emit)
}

pub fn follow_service(service: &str, emit: impl FnMut(FollowEvent<'_>) -> Result<()>) -> Result<()> {
    follow(Some(service_tag(service)?), "", emit)
}

fn follow(tag: Option<&str>, keyword: &str, emit: impl FnMut(FollowEvent<'_>) -> Result<()>) -> Result<()> {
    match source().context("找不到可讀取的系統日誌來源")? {
        Source::File(path) => follow_file(Path::new(path), tag, keyword, emit),
        Source::Journal(path) => {
            let mut cmd = journal_command(path);
            cmd.args(["--follow", "--lines=0"]);
            if let Some(tag) = tag {
                cmd.arg(format!("--unit={tag}.service"));
            }
            // journalctl 已選好服務，也可能輸出獨立的續行。
            follow_command(cmd, "journal", None, keyword, emit)
        }
        Source::Logread(path) => {
            let mut cmd = Command::new(path);
            cmd.arg("-f");
            follow_command(cmd, "logread", tag, keyword, emit)
        }
    }
}

#[derive(Default)]
struct Lines {
    bytes: Vec<u8>,
    truncated: bool,
    ignore_partial: bool,
}

impl Lines {
    fn push(
        &mut self,
        bytes: &[u8],
        source: &str,
        tag: Option<&str>,
        keyword: &str,
        emit: &mut impl FnMut(FollowEvent<'_>) -> Result<()>,
    ) -> Result<()> {
        for fragment in bytes.split_inclusive(|&byte| byte == b'\n') {
            let complete = fragment.ends_with(b"\n");
            if self.ignore_partial {
                if complete {
                    self.ignore_partial = false;
                }
                continue;
            }
            let content = &fragment[..fragment.len() - usize::from(complete)];
            let take = content.len().min(LINE_BYTES - self.bytes.len());
            self.bytes.extend_from_slice(&content[..take]);
            self.truncated |= take != content.len();
            if complete {
                let message = self.bytes.strip_suffix(b"\r").unwrap_or(&self.bytes);
                let text = String::from_utf8_lossy(message);
                if matches_line(&text, tag, keyword) {
                    emit(FollowEvent::Entry {
                        source,
                        text: &text,
                        truncated: self.truncated,
                    })?;
                }
                self.bytes.clear();
                self.truncated = false;
            }
        }
        Ok(())
    }

    fn reset(&mut self) {
        self.bytes.clear();
        self.truncated = false;
        self.ignore_partial = false;
    }
}

fn follow_command(
    mut cmd: Command,
    source: &str,
    tag: Option<&str>,
    keyword: &str,
    mut emit: impl FnMut(FollowEvent<'_>) -> Result<()>,
) -> Result<()> {
    prepare_command(&mut cmd);
    let mut lines = Lines::default();
    emit(FollowEvent::Ready(source))?;
    let status = crate::process::observe_output(&mut cmd, b"", None, u64::MAX, None, |chunk| {
        lines.push(chunk, source, tag, keyword, &mut emit)
    })?;
    ensure!(status.success(), "日誌追蹤工具結束碼 {status}");
    Ok(())
}

fn same_file(old: &Metadata, new: &Metadata) -> bool {
    (old.dev(), old.ino()) == (new.dev(), new.ino())
}

fn drain_file(
    file: &mut File,
    lines: &mut Lines,
    mut push: impl FnMut(&mut Lines, &[u8]) -> Result<()>,
) -> Result<()> {
    if file.metadata()?.len() < file.stream_position()? {
        file.rewind()?;
        lines.reset();
    }
    let mut buffer = [0; 8192];
    loop {
        match file.read(&mut buffer) {
            Ok(0) => return Ok(()),
            Ok(count) => push(lines, &buffer[..count])?,
            Err(error) if error.kind() == io::ErrorKind::Interrupted => continue,
            Err(error) => return Err(error.into()),
        }
    }
}

fn follow_file(
    path: &Path,
    tag: Option<&str>,
    keyword: &str,
    mut emit: impl FnMut(FollowEvent<'_>) -> Result<()>,
) -> Result<()> {
    let source = path.to_string_lossy();
    let target = path.canonicalize()?;
    let path = target.as_path();
    let name = path.file_name().context("無效的系統日誌路徑")?.as_bytes();
    let directory = path.parent().context("缺少系統日誌目錄")?;
    let watch = inotify::init(CreateFlags::CLOEXEC).map_err(io::Error::from)?;
    inotify::add_watch(
        &watch,
        directory,
        WatchFlags::ONLYDIR
            | WatchFlags::MODIFY
            | WatchFlags::CREATE
            | WatchFlags::MOVE
            | WatchFlags::DELETE
            | WatchFlags::ATTRIB
            | WatchFlags::DELETE_SELF
            | WatchFlags::MOVE_SELF,
    )
    .map_err(io::Error::from)?;
    let mut file = open_log_file(path)?;
    let end = file.seek(SeekFrom::End(0))?;
    let mut prior = [0];
    let mut lines = Lines {
        ignore_partial: end > 0 && file.read_at(&mut prior, end - 1)? == 1 && prior[0] != b'\n',
        ..Lines::default()
    };
    emit(FollowEvent::Ready(&source))?;
    let mut push = |lines: &mut Lines, chunk: &[u8]| lines.push(chunk, &source, tag, keyword, &mut emit);
    let mut buffer = [MaybeUninit::uninit(); 4096];
    let mut events = inotify::Reader::new(&watch, &mut buffer);
    loop {
        let event = match events.next() {
            Err(rustix::io::Errno::INTR) => continue,
            result => result.map_err(io::Error::from)?,
        };
        let flags = event.events();
        ensure!(
            !flags.intersects(
                ReadFlags::DELETE_SELF
                    | ReadFlags::MOVE_SELF
                    | ReadFlags::IGNORED
                    | ReadFlags::UNMOUNT
            ),
            "系統日誌目錄已移動或卸載"
        );
        if !flags.contains(ReadFlags::QUEUE_OVERFLOW)
            && !event
                .file_name()
                .is_some_and(|file| file.to_bytes() == name)
        {
            continue;
        }
        let replacement = match open_log_file(path) {
            Ok(candidate) if !same_file(&file.metadata()?, &candidate.metadata()?) => {
                Some(candidate)
            }
            Ok(_) => None,
            Err(error)
                if error
                    .downcast_ref::<io::Error>()
                    .is_some_and(|e| e.kind() == io::ErrorKind::NotFound) =>
            {
                None
            }
            Err(error) => return Err(error),
        };
        drain_file(&mut file, &mut lines, &mut push)?;
        if let Some(replacement) = replacement {
            // 先讀完輪替前的檔案，再從新檔起點接續。
            file = replacement;
            lines.reset();
            drain_file(&mut file, &mut lines, &mut push)?;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{fs, fs::OpenOptions, io::Write, sync::mpsc, thread, time::Duration};

    #[test]
    fn service_follow_matches_the_tag_across_input_chunks() -> Result<()> {
        let mut lines = Lines::default();
        let mut seen = Vec::new();
        let mut collect = |event: FollowEvent<'_>| {
            if let FollowEvent::Entry { text, .. } = event {
                seen.push(text.to_owned());
            }
            Ok(())
        };
        let first = "Dec  9 12:01:00 host sshd-helper[8]: sshd 假比對\nDec  9 12:01:01 host ssh";
        let second = "d[9]: 已登入\nDec  9 12:01:02 host cron: 訊息提到 sshd\n";
        lines.push(first.as_bytes(),"syslog",Some("sshd"),"",&mut collect)?;
        lines.push(second.as_bytes(),"syslog",Some("sshd"),"",&mut collect)?;
        assert_eq!(seen, ["Dec  9 12:01:01 host sshd[9]: 已登入"]);
        assert_eq!(service_tag("sshd.service")?, "sshd");
        assert!(service_tag("ssh*.service").is_err());
        Ok(())
    }

    #[test]
    fn file_follow_keeps_complete_records_across_rotation_and_truncation() -> Result<()> {
        let temporary = tempfile::tempdir()?;
        let path = temporary.path().join("messages");
        let rotated = temporary.path().join("messages.0");
        fs::write(&path, "NET 舊紀錄\nNET 舊片段")?;
        let watching = path.clone();
        let (sender, receiver) = mpsc::channel();
        let worker = thread::spawn(move || {
            follow_file(&watching, None, "net", |event| {
                match event {
                    FollowEvent::Ready(_) => sender.send(String::new())?,
                    FollowEvent::Entry {
                        text: "NET 結束", ..
                    } => anyhow::bail!("測試結束"),
                    FollowEvent::Entry { text, .. } => sender.send(text.into())?,
                }
                Ok(())
            })
        });
        let next = || receiver.recv_timeout(Duration::from_secs(3));
        assert!(next()?.is_empty());
        let append = |path: &Path, bytes: &[u8]| {
            OpenOptions::new().append(true).open(path)?.write_all(bytes)
        };
        append(&path, "補齊\n忽略此行\nnet 連線".as_bytes())?;
        assert!(matches!(
            receiver.recv_timeout(Duration::from_millis(60)),
            Err(mpsc::RecvTimeoutError::Timeout)
        ));
        append(&path, "完成\n".as_bytes())?;
        assert_eq!(next()?, "net 連線完成");
        fs::rename(&path, &rotated)?;
        append(&rotated, "NET 輪替前末筆\n".as_bytes())?;
        fs::write(&path, "Net 輪替後第一筆，這行刻意比下一行長\n")?;
        assert_eq!(next()?, "NET 輪替前末筆");
        assert_eq!(next()?, "Net 輪替後第一筆，這行刻意比下一行長");
        fs::write(&path, "NET 截短\n")?;
        assert_eq!(next()?, "NET 截短");
        append(&path, "NET 結束\n".as_bytes())?;
        assert_eq!(
            worker
                .join()
                .expect("追蹤執行緒異常")
                .unwrap_err()
                .to_string(),
            "測試結束"
        );
        Ok(())
    }
}
