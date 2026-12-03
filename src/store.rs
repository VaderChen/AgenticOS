use crate::apps::Package;
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Deserializer, Serialize, de::DeserializeOwned};
use std::{
    collections::BTreeMap,
    fs::{self, File},
    io::{self, BufReader, BufWriter, Write},
    os::unix::fs::{DirBuilderExt, OpenOptionsExt},
    path::{Path, PathBuf},
};
use tempfile::NamedTempFile;
use uuid::Uuid;

// 舊桌面以 null 表示尚無資料的陣列與對照表。
pub(crate) fn null_default<'de, D, T>(d: D) -> Result<T, D::Error>
where
    D: Deserializer<'de>,
    T: Deserialize<'de> + Default,
{
    Ok(Option::<T>::deserialize(d)?.unwrap_or_default())
}

#[derive(Clone, Serialize, Deserialize)]
pub struct Message {
    pub role: String,
    pub content: String,
}
#[derive(Clone, Default, Serialize, Deserialize)]
#[serde(default, rename_all = "PascalCase")]
pub struct Thread {
    #[serde(rename = "ID")]
    pub id: String,
    pub title: String,
    #[serde(deserialize_with = "null_default")]
    pub messages: Vec<Message>,
}
#[derive(Clone, Serialize, Deserialize)]
#[serde(rename_all = "PascalCase")]
pub struct Observation {
    pub thread: String,
    pub run: String,
    pub call: String,
    pub name: String,
    pub arguments: String,
    pub result: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub(crate) guest_outcome: Option<GuestOutcome>,
}
#[derive(Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub(crate) enum GuestOutcome {
    Unconfirmed,
    Verified,
}
#[derive(Clone, Serialize, Deserialize)]
#[serde(default, rename_all = "PascalCase")]
pub struct Desktop {
    pub advanced_home: bool,
    pub language: String,
    pub voice: String,
    pub speech_rate: u16,
    pub current: String,
    #[serde(deserialize_with = "null_default")]
    pub threads: Vec<Thread>,
    #[serde(deserialize_with = "null_default")]
    pub apps: BTreeMap<String, Package>,
    #[serde(deserialize_with = "null_default")]
    pub observations: Vec<Observation>,
    #[serde(default)]
    pub plans: Vec<crate::plans::Plan>,
}
impl Default for Desktop {
    fn default() -> Self {
        Self {
            advanced_home: false,
            language: "en".into(),
            voice: "system".into(),
            speech_rate: 100,
            current: String::new(),
            threads: vec![],
            apps: BTreeMap::new(),
            observations: vec![],
            plans: vec![],
        }
    }
}
impl Desktop {
    pub fn new_thread(&mut self) {
        // 原生桌面的訊框保留 23 個字元。新 ID 與列表位置無關，刪除後也不會重用。
        let id = Uuid::new_v4().simple().to_string()[..22].to_owned();
        self.threads.push(Thread {
            id: id.clone(),
            ..Thread::default()
        });
        self.current = id;
    }
    pub fn active(&self) -> Result<&Thread> {
        self.threads
            .iter()
            .find(|t| t.id == self.current)
            .context("找不到目前的對話")
    }
    pub fn delete_thread(&mut self, id: &str) {
        let Some(index) = self.threads.iter().position(|t| t.id == id) else {
            return;
        };
        self.threads.remove(index);
        self.observations.retain(|o| o.thread != id);
        for plan in &mut self.plans {
            if plan.thread == id {
                plan.thread.clear();
            }
        }
        if self.threads.is_empty() {
            self.new_thread();
        } else if self.current == id {
            self.current
                .clone_from(&self.threads[index.min(self.threads.len() - 1)].id);
        }
    }
}
#[derive(Clone, Default, Serialize, Deserialize)]
#[serde(default)]
pub struct Tokens {
    pub access_token: String,
    pub refresh_token: String,
    pub id_token: String,
    pub scope: String,
    pub expires_in: i64,
    #[serde(default = "zero_time")]
    pub expires_at: String,
}
fn zero_time() -> String {
    "0001-01-01T00:00:00Z".into()
}
#[derive(Clone, Default, Serialize, Deserialize)]
#[serde(default, rename_all = "PascalCase")]
pub struct Identity {
    pub host: String,
    pub pending: String,
    pub client: String,
    pub subject: String,
    pub email: String,
    pub tokens: Tokens,
}

pub struct Store {
    dir: PathBuf,
    lock: File,
    pub desktop: Desktop,
    pub identity: Identity,
}

impl Drop for Store {
    fn drop(&mut self) {
        // 子程序可能在 exec 前暫時繼承描述元。結束工作階段時直接解除鎖。
        let _ = self.lock.unlock();
    }
}

fn load<T: Default + DeserializeOwned>(path: &Path) -> Result<T> {
    match File::open(path) {
        Ok(f) => Ok(serde_json::from_reader(BufReader::new(f))
            .with_context(|| format!("無法解析 {}", path.display()))?),
        Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(T::default()),
        Err(e) => Err(e.into()),
    }
}
fn replace_snapshot<T: Serialize>(dir: &Path, name: &str, value: &T) -> Result<File> {
    let directory = File::open(dir)?;
    let mut tmp = NamedTempFile::new_in(dir)?;
    {
        let mut writer = BufWriter::new(tmp.as_file_mut());
        serde_json::to_writer(&mut writer, value)?;
        writer.flush()?;
    }
    tmp.as_file().sync_all()?;
    tmp.persist(dir.join(name))?;
    Ok(directory)
}
impl Store {
    pub fn open(dir: &Path) -> Result<Self> {
        fs::DirBuilder::new()
            .recursive(true)
            .mode(0o700)
            .create(dir)?;
        let lock = File::options()
            .read(true)
            .write(true)
            .create(true)
            .truncate(false)
            .mode(0o600)
            .open(dir.join("session.lock"))?;
        lock.try_lock()
            .context("桌面資料已由另一個工作階段使用，或無法取得鎖")?;
        let mut store = Self {
            dir: dir.into(),
            lock,
            desktop: load(&dir.join("desktop.json"))?,
            identity: load(&dir.join("identity.json"))?,
        };
        if store.identity.host.is_empty() {
            let mut id = store.identity.clone();
            id.host = format!("urn:uuid:{}", Uuid::new_v4());
            store.set_identity(id)?;
        }
        if store.desktop.threads.is_empty() {
            store.update(|d| {
                d.new_thread();
                Ok(())
            })?;
        }
        store.desktop.active()?;
        Ok(store)
    }
    pub fn update<T>(&mut self, f: impl FnOnce(&mut Desktop) -> Result<T>) -> Result<T> {
        let mut next = self.desktop.clone();
        let value = f(&mut next)?;
        let directory = replace_snapshot(&self.dir, "desktop.json", &next)?;
        self.desktop = next;
        directory.sync_all()?;
        Ok(value)
    }
    pub(crate) fn append_observations(
        &mut self,
        observations: impl IntoIterator<Item = Observation>,
    ) -> Result<()> {
        // 唯讀工具只新增紀錄，可以用長度回復這筆變更，省去複製整份桌面。
        let previous_len = self.desktop.observations.len();
        self.desktop.observations.extend(observations);
        if self.desktop.observations.len() == previous_len {
            return Ok(());
        }
        let directory = match replace_snapshot(&self.dir, "desktop.json", &self.desktop) {
            Ok(directory) => directory,
            Err(error) => {
                self.desktop.observations.truncate(previous_len);
                return Err(error);
            }
        };
        // 檔案已完成替換，即使目錄同步失敗，記憶體仍須反映目前可讀的檔案。
        directory.sync_all()?;
        Ok(())
    }
    pub(crate) fn confirm_last_observation(&mut self, result: String) -> Result<()> {
        let last = self
            .desktop
            .observations
            .last_mut()
            .context("缺少待確認的工具紀錄")?;
        ensure!(
            last.guest_outcome == Some(GuestOutcome::Unconfirmed),
            "最後一筆工具紀錄已確認"
        );
        let previous = std::mem::replace(&mut last.result, result);
        last.guest_outcome = None;
        let directory = match replace_snapshot(&self.dir, "desktop.json", &self.desktop) {
            Ok(directory) => directory,
            Err(error) => {
                let last = self.desktop.observations.last_mut().unwrap();
                last.result = previous;
                last.guest_outcome = Some(GuestOutcome::Unconfirmed);
                return Err(error);
            }
        };
        directory.sync_all()?;
        Ok(())
    }
    pub(crate) fn append_exchange(
        &mut self,
        thread_id: &str,
        question: Message,
        answer: String,
    ) -> Result<()> {
        let index = self
            .desktop
            .threads
            .iter()
            .position(|thread| thread.id == thread_id)
            .context("找不到對話")?;
        let thread = &mut self.desktop.threads[index];
        let previous_len = thread.messages.len();
        let new_title = thread.title.is_empty();
        if new_title {
            thread.title = question.content.chars().take(28).collect();
        }
        thread.messages.extend([
            question,
            Message {
                role: "assistant".into(),
                content: answer,
            },
        ]);
        let directory = match replace_snapshot(&self.dir, "desktop.json", &self.desktop) {
            Ok(directory) => directory,
            Err(error) => {
                let thread = &mut self.desktop.threads[index];
                thread.messages.truncate(previous_len);
                if new_title {
                    thread.title.clear();
                }
                return Err(error);
            }
        };
        directory.sync_all()?;
        Ok(())
    }
    pub fn set_identity(&mut self, mut id: Identity) -> Result<()> {
        if id.tokens.expires_at.is_empty() {
            id.tokens.expires_at = zero_time();
        }
        let directory = replace_snapshot(&self.dir, "identity.json", &id)?;
        self.identity = id;
        directory.sync_all()?;
        Ok(())
    }
    pub fn seed(&mut self, root: &Path) -> Result<()> {
        let mut manifests = Vec::new();
        for entry in fs::read_dir(root.join("apps"))? {
            let path = entry?.path();
            if path.extension().is_some_and(|x| x == "aosapp") {
                manifests.push(crate::apps::parse(&fs::read_to_string(path)?)?);
            }
        }
        if manifests.iter().all(|m| {
            self.desktop
                .apps
                .get(&m.id)
                .is_some_and(|p| p.manifest == *m || p.manifest.revision > m.revision)
        }) {
            return Ok(());
        }
        self.update(|d| {
            for m in manifests {
                if d.apps
                    .get(&m.id)
                    .is_some_and(|p| p.manifest.revision > m.revision)
                {
                    continue;
                }
                if let Some(old) = d.apps.get_mut(&m.id)
                    && (m.extends_translations(&old.manifest)
                        || (old.native.is_none() && m.updates_bundled_view(&old.manifest)?))
                {
                    old.manifest = m;
                } else {
                    d.design(m)?;
                }
            }
            Ok(())
        })
    }
    pub fn select_thread(&mut self, id: &str) -> Result<()> {
        self.update(|d| {
            ensure!(d.threads.iter().any(|t| t.id == id), "找不到對話");
            d.current = id.into();
            Ok(())
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn append_exchange_persists_title_and_restores_state_on_failure() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let id = store.desktop.current.clone();
        let path = dir.path().join("desktop.json");
        let question = |content: &str| Message {
            role: "user".into(),
            content: content.into(),
        };
        let preserved = dir.path().join("previous.json");
        fs::rename(&path, &preserved)?;
        fs::create_dir(&path)?;
        assert!(
            store
                .append_exchange(&id, question("未儲存"), "未儲存".into())
                .is_err()
        );
        assert_eq!(store.desktop.active()?.title, "");
        assert!(store.desktop.active()?.messages.is_empty());
        fs::remove_dir(&path)?;
        fs::rename(preserved, &path)?;
        store.append_exchange(&id, question("第一個問題"), "第一個回答".into())?;
        store.append_exchange(&id, question("第二個問題"), "第二個回答".into())?;
        let persisted: Desktop = load(&path)?;
        let thread = persisted.active()?;
        assert_eq!(thread.title, "第一個問題");
        assert_eq!(thread.messages.len(), 4);
        assert_eq!(thread.messages[3].role, "assistant");
        assert_eq!(thread.messages[3].content, "第二個回答");
        Ok(())
    }

    #[test]
    fn session_lock_is_released_when_store_closes() -> Result<()> {
        let temp = tempfile::tempdir()?;
        let store = Store::open(temp.path())?;
        let inherited = store.lock.try_clone()?;
        assert!(Store::open(temp.path()).is_err());
        drop(store);
        // 模擬短暫繼承同一個檔案描述元、尚未完成 exec 的子程序。
        let reopened = Store::open(temp.path())?;
        drop(inherited);
        assert!(Store::open(temp.path()).is_err());
        drop(reopened);
        Ok(())
    }

    #[test]
    fn read_only_observations_are_durable_and_append_rolls_back_on_write_failure() -> Result<()> {
        let temp = tempfile::tempdir()?;
        let mut store = Store::open(temp.path())?;
        let make = |call: &str| Observation {
            thread: store.desktop.current.clone(),
            run: "fixture".into(),
            call: call.into(),
            name: "system_info".into(),
            arguments: "{}".into(),
            result: call.into(),
            guest_outcome: None,
        };
        let first = make("first");
        let second = make("second");
        let rejected = make("rejected");
        store.append_observations([first, second])?;
        let path = temp.path().join("desktop.json");
        let persisted: Desktop = load(&path)?;
        assert_eq!(persisted.observations[1].result, "second");
        fs::rename(&path, temp.path().join("preserved.json"))?;
        fs::create_dir(&path)?;
        assert!(store.append_observations([rejected]).is_err());
        assert_eq!(store.desktop.observations.len(), 2);
        assert_eq!(store.desktop.observations[1].call, "second");
        Ok(())
    }

    #[test]
    fn failed_confirmation_leaves_the_durable_guest_outcome_unconfirmed() -> Result<()> {
        let temp = tempfile::tempdir()?;
        let mut store = Store::open(temp.path())?;
        let path = temp.path().join("desktop.json");
        let preserved = temp.path().join("pending.json");
        store.append_observations([Observation {
            thread: store.desktop.current.clone(),
            run: "fixture".into(),
            call: "write".into(),
            name: "write".into(),
            arguments: "system {}".into(),
            result: "結果未知".into(),
            guest_outcome: Some(GuestOutcome::Unconfirmed),
        }])?;
        fs::rename(&path, &preserved)?;
        fs::create_dir(&path)?;
        assert!(store.confirm_last_observation("客體已回覆".into()).is_err());
        assert_eq!(store.desktop.observations[0].result, "結果未知");
        assert!(store.desktop.observations[0].guest_outcome == Some(GuestOutcome::Unconfirmed));
        fs::remove_dir(&path)?;
        fs::rename(preserved, &path)?;
        drop(store);
        let reopened = Store::open(temp.path())?;
        assert_eq!(reopened.desktop.observations[0].result, "結果未知");
        assert!(reopened.desktop.observations[0].guest_outcome == Some(GuestOutcome::Unconfirmed));
        Ok(())
    }
}
