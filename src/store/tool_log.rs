//! 讀取執行中的服務所提交的工具紀錄，沿用現有存檔與檢查點。
use super::{
    Observation, PENDING_REPLY, QuestionTrace, REPLY_TOOL_PROGRESS, journal_name, latest_question_runs,
    null_default, observations_fit_journal, trace_runs, valid_checkpoint,
};
use anyhow::{Context, Result, bail, ensure};
use serde::{Deserialize, de::DeserializeOwned};
use std::{
    collections::BTreeSet,
    fs::{File, OpenOptions},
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
}

struct SnapshotFile {
    path: PathBuf,
    file: Option<File>,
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
        Ok(Self { path, file })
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
        Ok(match (&self.file, open_regular(&self.path)?) {
            (Some(before), Some(now)) => {
                let before = before.metadata()?;
                let now = now.metadata()?;
                before.dev() == now.dev() && before.ino() == now.ino()
            }
            (None, None) => true,
            _ => false,
        })
    }
}

impl ToolLogSnapshot {
    pub(crate) fn read(dir: &Path) -> Result<Self> {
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
            }

            // 服務以原子更名替換存檔。若讀取期間曾合併檢查點，從新版本重讀。
            if pending.unchanged()?
                && checkpoint.unchanged()?
                && match &journal {
                    Some(file) => file.unchanged()?,
                    None => true,
                }
                && base.unchanged()?
            {
                return Ok(data);
            }
        }
        bail!("工具紀錄正在變更，請重新查詢")
    }

    pub(crate) fn has_thread(&self, id: &str) -> bool {
        self.threads.iter().any(|thread| thread.id == id)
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
