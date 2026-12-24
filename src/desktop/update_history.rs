//! 保存已確認的系統更新交易。桌面與 Agent 共用本機唯讀資料。
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use std::{
    fs::{self, DirBuilder, File},
    io::{ErrorKind, Read, Write},
    os::unix::fs::{DirBuilderExt, MetadataExt, OpenOptionsExt, PermissionsExt},
    path::Path,
    time::{SystemTime, UNIX_EPOCH},
};

const DIRECTORY: &str = "/var/lib/agenticos-ota";
const FILE: &str = "history.json";
const KEEP: usize = 24;
const MAX_COMPONENTS: usize = 64;
const MAX_FILE: u64 = 512 * 1024;

#[derive(Clone, Copy, Debug, Deserialize, PartialEq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Outcome {
    Pending,
    Installed,
    Failed,
    Interrupted,
}

impl Outcome {
    pub fn code(self) -> &'static str {
        match self {
            Self::Pending => "pending",
            Self::Installed => "installed",
            Self::Failed => "failed",
            Self::Interrupted => "interrupted",
        }
    }
}

#[derive(Deserialize, Serialize)]
pub struct Component {
    pub name: String,
    pub version: String,
    pub kind: String,
}

#[derive(Deserialize, Serialize)]
pub struct Attempt {
    pub id: u64,
    pub started_at: u64,
    pub finished_at: Option<u64>,
    pub outcome: Outcome,
    pub source_version: Option<String>,
    pub target_version: String,
    pub sequence: u64,
    pub planned_bytes: u64,
    pub component_count: usize,
    pub components: Vec<Component>,
}

#[derive(Deserialize, Serialize)]
pub struct History {
    pub schema_version: u32,
    pub attempts: Vec<Attempt>,
}

fn now() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_secs()
}

fn field(value: &str, limit: usize) -> String {
    value
        .chars()
        .take(limit)
        .map(|c| {
            if (c == ' ' || c.is_ascii_graphic()) && c != '|' {
                c
            } else {
                '?'
            }
        })
        .collect()
}

impl Attempt {
    pub fn new<'a>(
        source: Option<&str>,
        target: &str,
        sequence: u64,
        bytes: u64,
        components: impl ExactSizeIterator<Item = (&'a str, &'a str, &'a str)>,
    ) -> Self {
        let component_count = components.len();
        let components = components
            .take(MAX_COMPONENTS)
            .map(|(name, version, kind)| Component {
                name: field(name, 96),
                version: field(version, 60),
                kind: field(kind, 16),
            })
            .collect();
        Self {
            id: 0,
            started_at: now(),
            finished_at: None,
            outcome: Outcome::Pending,
            source_version: source.map(|s| field(s, 60)).filter(|s| !s.is_empty()),
            target_version: field(target, 60),
            sequence,
            planned_bytes: bytes,
            component_count,
            components,
        }
    }
}

pub struct Store<'a> {
    dir: &'a Path,
    owner: u32,
}

impl Store<'static> {
    pub fn system() -> Self {
        Self {
            dir: Path::new(DIRECTORY),
            owner: 0,
        }
    }
}

impl Store<'_> {
    fn exists(&self) -> Result<bool> {
        match fs::symlink_metadata(self.dir) {
            Ok(meta) => {
                ensure!(
                    meta.is_dir() && meta.uid() == self.owner && meta.mode() & 0o022 == 0,
                    "更新紀錄目錄權限不符"
                );
                Ok(true)
            }
            Err(error) if error.kind() == ErrorKind::NotFound => Ok(false),
            Err(error) => Err(error.into()),
        }
    }

    pub fn read(&self) -> Result<History> {
        let empty = History {
            schema_version: 1,
            attempts: Vec::new(),
        };
        if !self.exists()? {
            return Ok(empty);
        }
        let file = match File::options()
            .read(true)
            .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
            .open(self.dir.join(FILE))
        {
            Ok(file) => file,
            Err(error) if error.kind() == ErrorKind::NotFound => return Ok(empty),
            Err(error) => return Err(error.into()),
        };
        let meta = file.metadata()?;
        ensure!(
            meta.is_file() && meta.uid() == self.owner && meta.mode() & 0o022 == 0,
            "更新紀錄檔案權限不符"
        );
        ensure!(meta.len() <= MAX_FILE, "更新紀錄超過容量上限");
        let mut bytes = Vec::with_capacity(meta.len() as usize);
        file.take(MAX_FILE + 1).read_to_end(&mut bytes)?;
        ensure!(bytes.len() as u64 <= MAX_FILE, "更新紀錄超過容量上限");
        let history: History = serde_json::from_slice(&bytes).context("更新紀錄格式不符")?;
        ensure!(
            history.schema_version == 1
                && history.attempts.len() <= KEEP
                && history
                    .attempts
                    .windows(2)
                    .all(|rows| rows[0].id > rows[1].id)
                && history.attempts.iter().all(|entry| entry.id > 0
                    && entry.components.len() <= MAX_COMPONENTS
                    && entry.components.len() <= entry.component_count),
            "更新紀錄版本不相容"
        );
        Ok(history)
    }

    fn save(&self, history: &History) -> Result<()> {
        if !self.exists()? {
            DirBuilder::new().mode(0o755).create(self.dir)?;
            let dir = File::open(self.dir)?;
            // 手動更新可能在 umask 077 下執行，紀錄目錄仍須可供一般使用者查閱。
            dir.set_permissions(fs::Permissions::from_mode(0o755))?;
            dir.sync_all()?;
            File::open(self.dir.parent().context("更新紀錄缺少上層目錄")?)?.sync_all()?;
        }
        let bytes = serde_json::to_vec(history)?;
        ensure!(bytes.len() as u64 <= MAX_FILE, "更新紀錄超過容量上限");
        let mut temp = tempfile::NamedTempFile::new_in(self.dir)?;
        temp.write_all(&bytes)?;
        temp.as_file()
            .set_permissions(fs::Permissions::from_mode(0o644))?;
        temp.as_file().sync_all()?;
        temp.persist(self.dir.join(FILE))?;
        File::open(self.dir)?.sync_all()?;
        Ok(())
    }

    // 呼叫端持有系統更新鎖，舊的 pending 此時已無更新程序負責。
    pub fn begin(&self, mut attempt: Attempt) -> Result<u64> {
        let mut history = self.read()?;
        let id = history
            .attempts
            .first()
            .map_or(0, |entry| entry.id)
            .checked_add(1)
            .context("更新紀錄識別碼已用盡")?;
        for entry in &mut history.attempts {
            if entry.outcome == Outcome::Pending {
                entry.outcome = Outcome::Interrupted;
            }
        }
        attempt.id = id;
        history.attempts.insert(0, attempt);
        history.attempts.truncate(KEEP);
        self.save(&history)?;
        Ok(id)
    }

    pub fn finish(&self, id: u64, outcome: Outcome) -> Result<()> {
        let mut history = self.read()?;
        let entry = history
            .attempts
            .first_mut()
            .filter(|entry| entry.id == id && entry.outcome == Outcome::Pending)
            .context("找不到進行中的更新紀錄")?;
        entry.finished_at = Some(now());
        entry.outcome = outcome;
        self.save(&history)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn keeps_recent_attempts_and_preserves_interrupted_and_failed_results() -> Result<()> {
        let root = tempfile::tempdir()?;
        let dir = root.path().join("journal");
        let store = Store {
            dir: &dir,
            owner: unsafe { libc::geteuid() },
        };
        assert!(store.read()?.attempts.is_empty());
        let attempt = || {
            Attempt::new(
                Some("0.26.1209 build 0503"),
                "test",
                12,
                1500,
                (0..80).map(|_| ("agenticos\tdesktop", "1.0-r0", "ui")),
            )
        };
        for _ in 0..KEEP {
            let id = store.begin(attempt())?;
            store.finish(id, Outcome::Installed)?;
        }
        store.begin(attempt())?;
        let id = store.begin(attempt())?;
        store.finish(id, Outcome::Failed)?;
        let history = store.read()?;
        assert_eq!(history.attempts.len(), KEEP);
        let entries = &history.attempts;
        assert_eq!(entries[0].outcome, Outcome::Failed);
        assert!(entries[0].finished_at.is_some());
        assert_eq!(entries[1].outcome, Outcome::Interrupted);
        assert_eq!(entries[1].finished_at, None);
        assert_eq!(entries[2].outcome, Outcome::Installed);
        assert_eq!(entries[0].component_count, 80);
        assert_eq!(entries[0].components.len(), MAX_COMPONENTS);
        assert_eq!(entries[0].components[0].name, "agenticos?desktop");
        assert_eq!(fs::metadata(dir.join(FILE))?.mode() & 0o777, 0o644);
        assert_eq!(fs::read_dir(dir)?.count(), 1);
        Ok(())
    }

    #[test]
    fn rejects_corrupt_or_redirected_history() -> Result<()> {
        let root = tempfile::tempdir()?;
        let dir = root.path();
        let store = Store {
            dir,
            owner: unsafe { libc::geteuid() },
        };
        fs::write(dir.join(FILE), "broken data")?;
        assert!(store.read().is_err());
        fs::remove_file(dir.join(FILE))?;
        std::os::unix::fs::symlink("elsewhere", dir.join(FILE))?;
        assert!(store.read().is_err());
        Ok(())
    }
}
