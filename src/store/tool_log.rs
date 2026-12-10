//! 讀取執行中的服務所提交的工具紀錄，沿用現有存檔與檢查點。
use super::{
    JOURNAL_PREFIX, Observation, PENDING_REPLY, QuestionTrace, REPLY_TOOL_DISPATCH,
    REPLY_TOOL_PROGRESS, journal_name,
    latest_question_runs, null_default, observations_fit_journal, trace_runs, valid_checkpoint,
};
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, de::DeserializeOwned};
use std::{
    collections::BTreeSet,
    fs::{File, OpenOptions, TryLockError},
    io::{self, BufReader},
    os::unix::fs::{MetadataExt, OpenOptionsExt},
    path::{Path, PathBuf},
};

#[derive(Default, Deserialize)]
#[serde(default, rename_all = "PascalCase")]
struct ThreadScope {
    #[serde(rename = "ID")]
    id: String,
    last_saved_run: Option<String>,
    question_attempts: Vec<String>,
    question_traces: Vec<QuestionTrace>,
    #[serde(deserialize_with = "null_default")]
    messages: Vec<MessageScope>,
}

#[derive(Deserialize)]
struct MessageScope {
    role: String,
}

#[derive(Deserialize)]
struct PendingScope {
    thread: String,
    run: String,
    resumes: Option<String>,
}

#[derive(Default, Deserialize)]
#[serde(default, rename_all = "PascalCase")]
pub(crate) struct ToolLogSnapshot {
    pub(crate) current: String,
    #[serde(deserialize_with = "null_default")]
    threads: Vec<ThreadScope>,
    #[serde(deserialize_with = "null_default")]
    pub(crate) observations: Vec<Observation>,
    observation_checkpoint: Option<String>,
    #[serde(skip)]
    pending_reply: Option<PendingScope>,
    #[serde(skip)]
    pub(crate) checkpoint: Vec<Observation>,
    #[serde(skip)]
    pub(crate) running: Vec<Observation>,
}

struct SnapshotFile {
    path: PathBuf,
    file: Option<File>,
    stamp: Option<FileStamp>,
}

#[derive(PartialEq, Eq)]
struct FileStamp {
    device: u64,
    inode: u64,
    length: u64,
    modified: (i64, i64),
    changed: (i64, i64),
}

impl FileStamp {
    fn read(file: &File) -> io::Result<Self> {
        let meta = file.metadata()?;
        Ok(Self {
            device: meta.dev(),
            inode: meta.ino(),
            length: meta.len(),
            modified: (meta.mtime(), meta.mtime_nsec()),
            changed: (meta.ctime(), meta.ctime_nsec()),
        })
    }
}

fn open_regular(path: &Path) -> Result<Option<File>> {
    match OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK | libc::O_NOCTTY)
        .open(path)
    {
        Ok(file) => {
            ensure!(file.metadata()?.is_file(), "工具紀錄存檔須為一般檔案");
            Ok(Some(file))
        }
        Err(error) if error.kind() == io::ErrorKind::NotFound => Ok(None),
        Err(error) => Err(error).with_context(|| format!("無法開啟 {}", path.display())),
    }
}

impl SnapshotFile {
    fn open(dir: &Path, name: &str) -> Result<Self> {
        let path = dir.join(name);
        let file = open_regular(&path)?;
        let stamp = file.as_ref().map(FileStamp::read).transpose()?;
        Ok(Self { path, file, stamp })
    }

    fn read<T: DeserializeOwned>(&self) -> Result<Option<T>> {
        self.file
            .as_ref()
            .map(|file| {
                serde_json::from_reader(BufReader::new(file))
                    .with_context(|| format!("無法解析 {}", self.path.display()))
            })
            .transpose()
    }

    fn unchanged(&self) -> Result<bool> {
        let now = open_regular(&self.path)?;
        Ok(self.stamp == now.as_ref().map(FileStamp::read).transpose()?)
    }

    fn locked(&self) -> Result<bool> {
        let Some(file) = &self.file else { return Ok(false); };
        match file.try_lock_shared() {
            Ok(()) => {
                file.unlock()?;
                Ok(false)
            }
            Err(TryLockError::WouldBlock) => Ok(true),
            Err(TryLockError::Error(error)) => Err(error).context("無法核對工具派送狀態"),
        }
    }
}

pub(crate) struct ToolLogRevision {
    reply_files: [SnapshotFile; 2],
    dispatch: SnapshotFile,
    dispatch_locked: bool,
    journal: Option<SnapshotFile>,
    base: SnapshotFile,
}

impl ToolLogRevision {
    pub(crate) fn has_live_dispatch(&self) -> bool {
        self.dispatch_locked
    }

    pub(crate) fn unchanged(&self) -> Result<bool> {
        for file in self.reply_files.iter().chain(&self.journal).chain(std::iter::once(&self.base)) {
            if !file.unchanged()? {
                return Ok(false);
            }
        }
        Ok(self.dispatch.unchanged()? && self.dispatch_locked == self.dispatch.locked()?)
    }
}

impl ToolLogSnapshot {
    pub(crate) fn read(dir: &Path) -> Result<Self> {
        Self::read_with_revision(dir)?
            .map(|(data, _)| data)
            .context("工具紀錄正在變更，請重新查詢")
    }

    pub(crate) fn changed_file(name: &[u8]) -> bool {
        name == b"desktop.json"
            || name == PENDING_REPLY.as_bytes()
            || name == REPLY_TOOL_PROGRESS.as_bytes()
            || name == REPLY_TOOL_DISPATCH.as_bytes()
            || (name.starts_with(JOURNAL_PREFIX.as_bytes()) && name.ends_with(b".json"))
    }

    pub(crate) fn read_with_revision(dir: &Path) -> Result<Option<(Self, ToolLogRevision)>> {
        for _ in 0..5 {
            let base = SnapshotFile::open(dir, "desktop.json")?;
            let mut data: Self = base.read()?.context("找不到桌面資料存檔")?;
            let journal = if let Some(id) = data.observation_checkpoint.as_deref() {
                ensure!(valid_checkpoint(id), "桌面工具紀錄的存檔識別無效");
                let journal = SnapshotFile::open(dir, &journal_name(id))?;
                let observations: Vec<Observation> = journal.read()?.unwrap_or_default();
                ensure!(
                    observations_fit_journal(&observations)
                        && observations
                            .iter()
                            .all(|entry| entry.guest_outcome.is_none()),
                    "暫存工具紀錄內容無效"
                );
                data.observations.extend(observations);
                Some(journal)
            } else {
                None
            };
            let pending = SnapshotFile::open(dir, PENDING_REPLY)?;
            data.pending_reply = pending.read()?;
            let checkpoint = SnapshotFile::open(dir, REPLY_TOOL_PROGRESS)?;
            let dispatch = SnapshotFile::open(dir, REPLY_TOOL_DISPATCH)?;
            let dispatch_locked = dispatch.locked()?;
            if let Some(reply) = &data.pending_reply {
                let entries: Vec<Observation> = checkpoint.read()?.unwrap_or_default();
                let mut seen: BTreeSet<_> = data
                    .observations
                    .iter()
                    .filter(|entry| entry.thread == reply.thread && entry.run == reply.run)
                    .map(|entry| entry.call.clone())
                    .collect();
                data.checkpoint = entries
                    .into_iter()
                    .filter(|entry| {
                        entry.thread == reply.thread
                            && entry.run == reply.run
                            && entry.guest_outcome.is_none()
                            && seen.insert(entry.call.clone())
                    })
                    .collect();
                let dispatched: Vec<Observation> = dispatch.read()?.unwrap_or_default();
                let outstanding = dispatched.into_iter().filter(|entry| {
                    entry.thread == reply.thread
                        && entry.run == reply.run
                        && (entry.namespace() == Some("cli")
                            || (entry.namespace() == Some("desktop") && entry.name == "build_native_app")
                            || (entry.not_dispatched && entry.namespace().is_some()))
                        && entry.guest_outcome.is_none()
                        && seen.insert(entry.call.clone())
                });
                if dispatch_locked {
                    data.running = outstanding.filter(|entry| !entry.not_dispatched).collect();
                } else {
                    data.checkpoint.extend(outstanding);
                }
            }

            // 服務以原子更名替換存檔。若讀取期間曾合併檢查點，從新版本重讀。
            let revision = ToolLogRevision {
                reply_files: [pending, checkpoint],
                dispatch,
                dispatch_locked,
                journal,
                base,
            };
            if revision.unchanged()? {
                return Ok(Some((data, revision)));
            }
        }
        Ok(None)
    }

    pub(crate) fn has_thread(&self, id: &str) -> bool {
        self.threads.iter().any(|thread| thread.id == id)
    }

    pub(crate) fn answer_runs(&self, id: &str, message: usize) -> Option<&[String]> {
        let thread = self.threads.iter().find(|thread| thread.id == id)?;
        (thread.messages.get(message.checked_sub(1)?)?.role == "assistant").then_some(())?;
        trace_runs(&thread.question_traces, message)
    }

    pub(crate) fn message_runs(&self, id: &str, message: usize) -> Option<Vec<&str>> {
        let thread = self.threads.iter().find(|thread| thread.id == id)?;
        let mut runs: Vec<_> = trace_runs(&thread.question_traces, message)?
            .iter().map(String::as_str).collect();
        if let Some(reply) = &self.pending_reply
            && reply.thread == id
            && reply.resumes.as_deref().is_some_and(|previous| runs.contains(&previous))
            && !runs.contains(&reply.run.as_str())
        {
            runs.push(&reply.run);
        }
        Some(runs)
    }

    pub(crate) fn latest_runs(&self, id: &str) -> Vec<&str> {
        let pending = self
            .pending_reply
            .as_ref()
            .filter(|reply| reply.thread == id);
        let saved = self
            .threads
            .iter()
            .find(|thread| thread.id == id)
            .map_or(&[][..], |thread| {
                latest_question_runs(&thread.question_attempts, &thread.last_saved_run)
            });
        let mut runs: Vec<_> = match pending {
            Some(reply) if reply.resumes.is_none() && !saved.contains(&reply.run) => Vec::new(),
            _ => saved.iter().map(String::as_str).collect(),
        };
        if let Some(reply) = pending
            && !runs.contains(&reply.run.as_str())
        {
            runs.push(&reply.run);
        }
        runs
    }
}
