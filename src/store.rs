use crate::apps::Package;
use crate::plans::{Reading, State};
use crate::models::prompt_usage::ReplyUsage;
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Deserializer, Serialize, de::DeserializeOwned};
use sha2::{Digest, Sha256};
use std::{
    collections::{BTreeMap, BTreeSet},
    fmt::Write as _,
    fs::{self, File},
    io::{self, BufReader, BufWriter, Write},
    os::unix::fs::{DirBuilderExt, OpenOptionsExt},
    path::{Path, PathBuf},
};
use tempfile::NamedTempFile;
use uuid::Uuid;

mod tool_log;
mod reply_attempt;
mod reply_preview;
mod thread_read;
mod memory;
#[cfg(any(target_os = "linux", test))]
pub(crate) mod followups;
pub(crate) use memory::search_pattern as memory_search_pattern;
pub use memory::cli as global_memory_cli;
pub(crate) use memory::chat_prompt as load_global_memory_prompt;
pub(crate) use reply_preview::{PREVIEW_FILE, ReplyPreview, ReplyPreviewWriter, saved_preview};
pub(crate) use reply_attempt::{AttemptEnd, AttemptState, RETAINED_ATTEMPTS, ReplyAttempt};
pub(crate) use tool_log::ToolLogSnapshot;
pub use thread_read::ThreadReadState;
pub(crate) use thread_read::{ReadEdit, ReadUpdate};

// 舊桌面以 null 表示尚無資料的陣列與對照表。
pub(crate) fn null_default<'de, D, T>(d: D) -> Result<T, D::Error>
where
    D: Deserializer<'de>,
    T: Deserialize<'de> + Default,
{
    Ok(Option::<T>::deserialize(d)?.unwrap_or_default())
}

#[derive(Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct Message {
    pub role: String,
    pub content: String,
}
impl Message {
    pub(crate) fn visible(&self) -> bool {
        matches!(self.role.as_str(), "user" | "assistant")
    }
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct BranchOrigin {
    pub thread_id: String,
    pub message_index: usize,
}

pub(crate) const CONTEXT_SUMMARY_LIMIT: usize = 4096;

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub(crate) struct ContextCheckpoint {
    pub through: usize,
    pub summary: String,
}

#[derive(Clone, Serialize, Deserialize)]
struct QuestionTrace {
    first: usize,
    last: usize,
    runs: Vec<String>,
}

fn trace_runs(traces: &[QuestionTrace], message: usize) -> Option<&[String]> {
    traces
        .get(traces.partition_point(|trace| trace.last < message))
        .filter(|trace| trace.first <= message && message <= trace.last)
        .map(|trace| trace.runs.as_slice())
}

#[derive(Clone, Default, Serialize, Deserialize)]
#[serde(default, rename_all = "PascalCase")]
pub struct Thread {
    #[serde(rename = "ID")]
    pub id: String,
    pub title: String,
    #[serde(skip_serializing_if = "std::ops::Not::not")]
    pub pinned: bool,
    #[serde(skip_serializing_if = "std::ops::Not::not")]
    pub archived: bool,
    #[serde(skip_serializing_if = "ThreadReadState::is_default")]
    read_state: ThreadReadState,
    #[serde(deserialize_with = "null_default")]
    pub messages: Vec<Message>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub origin: Option<BranchOrigin>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub(crate) fork_draft: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub(crate) context_checkpoint: Option<ContextCheckpoint>,
    #[serde(skip_serializing_if = "std::ops::Not::not")]
    pub(crate) auto_compact: bool,
    #[serde(skip_serializing_if = "Option::is_none")]
    last_saved_run: Option<String>,
    #[serde(skip_serializing_if = "Vec::is_empty")]
    unanswered_runs: Vec<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    parked_reply: Option<String>,
    #[serde(skip_serializing_if = "Vec::is_empty")]
    question_attempts: Vec<String>,
    #[serde(skip_serializing_if = "Vec::is_empty")]
    question_traces: Vec<QuestionTrace>,
    #[serde(default, deserialize_with = "null_default", skip_serializing_if = "Vec::is_empty")]
    pub(crate) reply_attempts: Vec<ReplyAttempt>,
    #[serde(skip_serializing_if = "Option::is_none")]
    reply_question: Option<AwaitingReplyQuestion>,
    #[serde(skip_serializing_if = "Option::is_none")]
    incomplete_reply: Option<ReplyPreview>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub(crate) last_reply_usage: Option<ReplyUsage>,
    #[serde(skip_serializing_if = "Option::is_none")]
    conversation_usage: Option<ReplyUsage>,
}
impl Thread {
    pub(crate) fn fork(&self, id: String, message_index: usize, title: String, replacing: bool) -> Result<Self> {
        ensure!(!self.archived, "找不到來源對話");
        let selected = message_index.checked_sub(1).and_then(|index| self.messages.get(index))
            .filter(|message| message.visible()).context("找不到可分支的訊息")?;
        ensure!(!replacing || selected.role == "user", "來源訊息須為使用者提問");
        let through = message_index - usize::from(replacing);
        let prefix = &self.messages[..through];
        let context_checkpoint = self.checkpoint().filter(|point| point.through <= through).map(|point| {
            ContextCheckpoint {
                through: prefix[..point.through].iter().filter(|message| message.visible()).count(),
                summary: point.summary.clone(),
            }
        });
        Ok(Self {
            id,
            title,
            messages: prefix.iter().filter(|message| message.visible()).cloned().collect(),
            origin: Some(BranchOrigin { thread_id: self.id.clone(), message_index }),
            context_checkpoint,
            ..Self::default()
        })
    }

    pub(crate) fn checkpoint(&self) -> Option<&ContextCheckpoint> {
        self.context_checkpoint.as_ref().filter(|point| {
            !point.summary.trim().is_empty() && point.summary.len() <= CONTEXT_SUMMARY_LIMIT
                && point.through.checked_sub(1).and_then(|index| self.messages.get(index))
                    .is_some_and(|message| message.role == "assistant")
        })
    }
    pub(crate) fn conversation_usage(&self) -> Option<ReplyUsage> {
        // 舊存檔可核實的用量只有最後一筆。第一次追加時納入這筆，之後沿用累計值。
        self.conversation_usage.as_ref().or(self.last_reply_usage.as_ref()).map(ReplyUsage::totals)
    }
    pub(crate) fn resumable_run(&self) -> Option<&str> {
        self.unanswered_runs().last().map(String::as_str)
    }

    pub(crate) fn unanswered_runs(&self) -> &[String] {
        let runs = self.saved_unanswered_runs();
        if runs.last().is_some_and(|run| self.parked_reply.as_ref() == Some(run)) {
            return &[];
        }
        runs
    }

    pub(crate) fn parked_reply_run(&self) -> Option<&str> {
        self.saved_unanswered_runs().last()
            .filter(|run| self.parked_reply.as_ref() == Some(*run))
            .map(String::as_str)
    }

    fn saved_unanswered_runs(&self) -> &[String] {
        if !self
            .messages
            .last()
            .is_some_and(|message| message.role == "user")
        {
            return &[];
        }
        if self.unanswered_runs.is_empty() {
            // 舊存檔只有最後一次保存的識別碼。
            return self.last_saved_run.as_slice();
        }
        &self.unanswered_runs
    }

    pub(crate) fn question_attempts(&self) -> &[String] {
        if self.saved_unanswered_runs().is_empty() {
            return &[];
        }
        self.latest_question_runs()
    }

    pub(crate) fn latest_question_runs(&self) -> &[String] {
        latest_question_runs(&self.question_attempts, &self.last_saved_run)
    }

    // 僅追溯同一提問的補充指示，不能把先前未回答的獨立提問一起算入。
    pub(crate) fn steered_question_start(&self) -> Option<usize> {
        let trace = self.question_traces.last()?;
        if trace.last != self.messages.len() || trace.first >= trace.last {
            return None;
        }
        let start = trace.first.checked_sub(1)?;
        self.messages[start..].iter().all(|m| m.role == "user").then_some(start)
    }

    pub(crate) fn question_runs(&self, message: usize) -> Option<&[String]> {
        trace_runs(&self.question_traces, message)
    }

    // 延用已保存的執行時間。舊紀錄或分支若無對應資料，不以開啟時間代替。
    pub(crate) fn message_time_ms(&self, index: usize) -> Option<u64> {
        let message = self.messages.get(index.checked_sub(1)?)?;
        let runs = self.question_runs(index)?;
        let reply = message.role == "assistant";
        let run = if reply { runs.last()? } else {
            let trace = &self.question_traces[self.question_traces.partition_point(|t| t.last < index)];
            if index == trace.first { runs.first()? }
            else if trace.last == index || (trace.last == index + 1 && self.messages.get(index)?.role == "assistant") {
                runs.last()?
            } else { return None }
        };
        let attempt = self.reply_attempts.iter().rev().find(|a| &a.run_id == run)?;
        if reply { attempt.end.finished_at_ms } else { attempt.started_at_ms }
    }

    pub(crate) fn completed_reply(&self, attempt: &ReplyAttempt) -> Option<&str> {
        if attempt.end.state != AttemptState::Completed {
            return None;
        }
        let question = attempt.question_index?;
        let trace = self.question_traces.iter().rev().find(|trace| {
            trace.first == question && trace.last > question
                && trace.runs.last() == Some(&attempt.run_id)
        })?;
        let message = self.messages.get(trace.last - 1)?;
        (message.role == "assistant").then_some(message.content.as_str())
    }

    #[cfg(any(target_os = "linux", test))]
    fn completed_question(&self, run: &str) -> bool {
        self.question_traces.iter().rev().any(|trace| {
            trace.last > trace.first && trace.runs.iter().any(|id| id == run)
                && self.messages.get(trace.last - 1).is_some_and(|message| message.role == "assistant")
        })
    }

    #[cfg(any(target_os = "linux", test))]
    fn recorded_run(&self, run: &str) -> bool {
        self.last_saved_run.as_deref() == Some(run)
            || self.reply_attempts.iter().any(|attempt| attempt.run_id == run)
            || self.question_traces.iter().rev().any(|trace| trace.runs.iter().any(|id| id == run))
    }

    pub(crate) fn reply_notification_position(&self, run: &str) -> usize {
        self.question_traces.iter().rev().find(|trace| trace.runs.iter().any(|id| id == run))
            .map_or(0, |trace| trace.last)
    }

    pub(crate) fn incomplete_reply(&self) -> Option<&ReplyPreview> {
        self.saved_unanswered_runs().last()?;
        self.incomplete_reply.as_ref()
    }
}

fn latest_question_runs<'a>(attempts: &'a [String], last: &'a Option<String>) -> &'a [String] {
    if attempts.is_empty() {
        // 舊檔只有前一次已保存的執行，可確認它屬於最後一則提問。
        last.as_slice()
    } else {
        attempts
    }
}
#[derive(Clone, PartialEq, Eq, Serialize, Deserialize)]
pub(crate) struct AwaitingReplyQuestion {
    pub(crate) call_id: String,
    pub(crate) prompt: String,
    pub(crate) options: String,
}
#[derive(Serialize, Deserialize)]
pub(crate) struct PendingReply {
    thread: String,
    pub(crate) run: String,
    pub(crate) question: Message,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub(crate) resumes: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub(crate) started_at_ms: Option<u64>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    terminal: Option<AttemptEnd>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    instruction: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    reply_question: Option<AwaitingReplyQuestion>,
}
impl PendingReply {
    pub(crate) fn identity(&self) -> (&str, &str) {
        (&self.thread, &self.run)
    }

    pub(crate) fn is_resume(&self) -> bool {
        self.resumes.is_some()
    }

    fn matches_thread(&self, thread: &Thread) -> bool {
        self.resumes.as_deref().is_none_or(|run| {
            thread.resumable_run() == Some(run) && thread.messages.last() == Some(&self.question)
        })
    }

    pub(crate) fn uncommitted_for(&self, thread: &Thread) -> bool {
        self.thread == thread.id && thread.last_saved_run.as_deref() != Some(self.run.as_str())
            && self.matches_thread(thread)
            && !thread.reply_attempts.iter().any(|attempt| attempt.run_id == self.run)
    }

    fn saved_attempt(&self, question_index: Option<usize>, end: AttemptEnd) -> ReplyAttempt {
        ReplyAttempt {
            run_id: self.run.clone(),
            previous_run_id: self.resumes.clone(),
            question_index,
            started_at_ms: self.started_at_ms,
            end,
        }
    }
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
    pub(crate) duration_ms: Option<u32>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub(crate) recorded_at_ms: Option<u64>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub(crate) guest_outcome: Option<GuestOutcome>,
    #[serde(default, skip_serializing_if = "std::ops::Not::not")]
    pub(crate) not_dispatched: bool,
}
impl Observation {
    pub(crate) fn mark_recorded(&mut self) {
        self.recorded_at_ms = if self.result_is_private() {
            None
        } else {
            chrono::Utc::now().timestamp_millis().try_into().ok()
        };
    }

    pub(crate) fn recorded_at_ms(&self) -> Option<u64> {
        if self.result_is_private() { None } else { self.recorded_at_ms }
    }

    pub(crate) fn namespace(&self) -> Option<&str> {
        let (namespace, _) = self.arguments.split_once(' ')?;
        matches!(namespace, "cli" | "desktop" | "system").then_some(namespace)
    }

    pub(crate) fn result_ref(&self) -> String {
        format!("history:{}:{}", self.run, self.call)
    }

    pub(crate) fn identity_digest(&self) -> String {
        let mut hash = Sha256::new();
        for field in [&self.thread, &self.run, &self.call, &self.name] {
            hash.update((field.len() as u64).to_le_bytes());
            hash.update(field.as_bytes());
        }
        let mut reference = String::with_capacity(32);
        for byte in &hash.finalize()[..16] {
            write!(reference, "{byte:02x}").unwrap();
        }
        reference
    }

    pub(crate) fn result_is_private(&self) -> bool {
        self.name.starts_with("vault_")
    }

    pub(crate) fn is_result_lookup(&self) -> bool {
        matches!(
            self.name.as_str(),
            "list_tool_results" | "read_tool_result" | "read_tool_result_field" | "read_tool_result_field_page"
                | "search_tool_result" | "find_tool_results" | "find_tool_results_by_field" | "compare_tool_results" | "compare_tool_records" | "transform_tool_result"
        )
    }
}
#[derive(Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub(crate) enum GuestOutcome {
    Unconfirmed,
    Verified,
}
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub(crate) enum ConversationAppearance {
    ClassicOrb,
    LargeText,
    #[default]
    #[serde(other)]
    LightRibbon,
}
impl ConversationAppearance {
    pub(crate) fn name(self) -> &'static str {
        match self {
            Self::LightRibbon => "light-ribbon",
            Self::LargeText => "large-text",
            Self::ClassicOrb => "classic-orb",
        }
    }
    pub(crate) fn parse(value: &str) -> Option<Self> {
        match value {
            "light-ribbon" => Some(Self::LightRibbon),
            "large-text" => Some(Self::LargeText),
            "classic-orb" => Some(Self::ClassicOrb),
            _ => None,
        }
    }
}
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum HomeMode {
    Conversation,
    Agent,
    Desktop,
}

impl HomeMode {
    pub(crate) fn from_wire(value: &str) -> Option<Self> {
        match value {
            "simple" => Some(Self::Conversation),
            "advanced" | "agent" => Some(Self::Agent),
            "desktop" => Some(Self::Desktop),
            _ => None,
        }
    }

    pub(crate) fn wire(self) -> &'static str {
        match self {
            Self::Conversation => "simple",
            Self::Agent => "advanced",
            Self::Desktop => "desktop",
        }
    }
}

#[derive(Clone, Serialize, Deserialize)]
#[serde(default, rename_all = "PascalCase")]
pub struct Desktop {
    pub advanced_home: bool,
    desktop_home: bool,
    pub(crate) conversation_appearance: ConversationAppearance,
    pub language: String,
    #[serde(default, skip_serializing_if = "BTreeMap::is_empty")]
    pub(crate) input_methods: BTreeMap<String, String>,
    pub voice: String,
    pub speech_rate: u16,
    pub current: String,
    #[serde(deserialize_with = "null_default")]
    pub threads: Vec<Thread>,
    #[serde(deserialize_with = "null_default")]
    pub apps: BTreeMap<String, Package>,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub(crate) dock_apps: Vec<String>,
    #[serde(deserialize_with = "null_default")]
    pub observations: Vec<Observation>,
    #[serde(default)]
    pub plans: Vec<crate::plans::Plan>,
    #[serde(skip_serializing_if = "crate::session::notifications::History::is_empty")]
    pub(crate) notifications: crate::session::notifications::History,
    #[serde(skip_serializing_if = "Option::is_none")]
    observation_checkpoint: Option<String>,
}
impl Default for Desktop {
    fn default() -> Self {
        Self {
            advanced_home: false,
            desktop_home: false,
            conversation_appearance: Default::default(),
            language: "en".into(),
            input_methods: BTreeMap::new(),
            voice: "system".into(),
            speech_rate: 100,
            current: String::new(),
            threads: vec![],
            apps: BTreeMap::new(),
            dock_apps: Vec::new(),
            observations: vec![],
            plans: vec![],
            notifications: Default::default(),
            observation_checkpoint: None,
        }
    }
}
impl Desktop {
    pub fn new_thread_id() -> String {
        // 原生桌面的訊框保留 23 個字元。新 ID 與列表位置無關，刪除後也不會重用。
        Uuid::new_v4().simple().to_string()[..22].to_owned()
    }

    pub(crate) fn home_mode(&self) -> HomeMode {
        if self.desktop_home {
            HomeMode::Desktop
        } else if self.advanced_home {
            HomeMode::Agent
        } else {
            HomeMode::Conversation
        }
    }

    pub(crate) fn set_home_mode(&mut self, mode: HomeMode) {
        self.advanced_home = mode == HomeMode::Agent;
        self.desktop_home = mode == HomeMode::Desktop;
    }

    pub fn new_thread(&mut self) {
        let id = Self::new_thread_id();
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
    pub(crate) fn branch_thread(&mut self, id: &str, message_index: usize, title: String, activate: bool) -> Result<()> {
        let source = self.threads.iter().find(|thread| thread.id == id && !thread.archived)
            .context("找不到來源對話")?;
        let branch = source.fork(Self::new_thread_id(), message_index, title, false)?;
        if activate {
            self.current.clone_from(&branch.id);
        }
        self.threads.push(branch);
        Ok(())
    }
    pub(crate) fn sidebar_threads(&self) -> impl Iterator<Item = &Thread> {
        self.threads.iter().rev().filter(|thread| !thread.archived && thread.pinned)
            .chain(self.threads.iter().rev().filter(|thread| !thread.archived && !thread.pinned))
    }
    fn select_remaining_thread(&mut self) {
        if let Some(thread) = self.threads.iter().rev().find(|thread| !thread.archived) {
            self.current.clone_from(&thread.id);
        } else {
            self.new_thread();
        }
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
        if self.current == id {
            if let Some(thread) = self.threads.iter().skip(index).find(|thread| !thread.archived) {
                self.current.clone_from(&thread.id);
            } else {
                self.select_remaining_thread();
            }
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
    reply_dispatch: Option<File>,
    snapshot_observations: usize,
    pub desktop: Desktop,
    pub identity: Identity,
}

const JOURNAL_PREFIX: &str = "observations-";
pub(crate) const PENDING_REPLY: &str = "pending-reply.json";
const REPLY_TOOL_PROGRESS: &str = "pending-reply-tools.json";
pub(crate) const REPLY_TOOL_DISPATCH: &str = "pending-reply-dispatch.json";
const MIN_JOURNAL_SNAPSHOT: u64 = 1024 * 1024;
const MAX_JOURNAL_OBSERVATIONS: usize = 64;
const MAX_JOURNAL_TEXT: usize = 1024 * 1024;

fn valid_checkpoint(id: &str) -> bool {
    id.len() == 32
        && id
            .bytes()
            .all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b))
}

fn journal_name(id: &str) -> String {
    format!("{JOURNAL_PREFIX}{id}.json")
}

fn observations_fit_journal(observations: &[Observation]) -> bool {
    observations.len() <= MAX_JOURNAL_OBSERVATIONS
        && observations
            .iter()
            .map(|o| {
                o.thread.len()
                    + o.run.len()
                    + o.call.len()
                    + o.name.len()
                    + o.arguments.len()
                    + o.result.len()
            })
            .sum::<usize>()
            <= MAX_JOURNAL_TEXT
}

impl Drop for Store {
    fn drop(&mut self) {
        // 子程序可能在 exec 前暫時繼承描述元。結束工作階段時直接解除鎖。
        if let Some(dispatch) = &self.reply_dispatch {
            let _ = dispatch.unlock();
        }
        let _ = self.lock.unlock();
    }
}

// 一般存檔在預算內直接從位元組切片解碼，免去逐位元組讀取的成本。
// 較大的歷史資料仍採串流處理，避免額外配置整份存檔的大小。
const SNAPSHOT_BUFFER_LIMIT: u64 = 8 * 1024 * 1024;

fn read_snapshot<T: DeserializeOwned>(mut file: File) -> Result<T> {
    use std::io::{Read, Seek};
    if let Ok(meta) = file.metadata()
        && meta.is_file()
        && meta.len() <= SNAPSHOT_BUFFER_LIMIT
    {
        let mut bytes = Vec::with_capacity(meta.len() as usize + 1);
        (&mut file).take(meta.len() + 1).read_to_end(&mut bytes)?;
        if bytes.len() as u64 <= meta.len() {
            return Ok(serde_json::from_slice(&bytes)?);
        }
        // 讀取期間檔案變長時，必須檢查完整內容，不能接受截斷的 JSON。
        file.rewind()?;
    }
    Ok(serde_json::from_reader(BufReader::new(file))?)
}

fn load<T: Default + DeserializeOwned>(path: &Path) -> Result<T> {
    match File::open(path) {
        Ok(f) => read_snapshot(f).with_context(|| format!("無法解析 {}", path.display())),
        Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(T::default()),
        Err(e) => Err(e.into()),
    }
}
fn prepare_snapshot<T: Serialize>(dir: &Path, value: &T) -> Result<NamedTempFile> {
    let mut tmp = NamedTempFile::new_in(dir)?;
    {
        let mut writer = BufWriter::with_capacity(64 * 1024, tmp.as_file_mut());
        serde_json::to_writer(&mut writer, value)?;
        writer.flush()?;
    }
    tmp.as_file().sync_all()?;
    Ok(tmp)
}

fn replace_snapshot<T: Serialize>(dir: &Path, name: &str, value: &T) -> Result<File> {
    let directory = File::open(dir)?;
    prepare_snapshot(dir, value)?.persist(dir.join(name))?;
    Ok(directory)
}

// 呼叫端須先持有工作階段的鎖。上次完整存檔之後的工具批次接在既有紀錄後面。
pub(crate) fn load_desktop(dir: &Path) -> Result<(Desktop, usize)> {
    let mut desktop: Desktop = load(&dir.join("desktop.json"))?;
    let snapshot_observations = desktop.observations.len();
    if let Some(id) = desktop.observation_checkpoint.as_deref() {
        ensure!(valid_checkpoint(id), "桌面工具紀錄的存檔識別無效");
        let pending: Vec<Observation> = load(&dir.join(journal_name(id)))?;
        ensure!(
            observations_fit_journal(&pending) && pending.iter().all(|o| o.guest_outcome.is_none()),
            "暫存工具紀錄內容無效"
        );
        desktop.observations.extend(pending);
    }
    Ok((desktop, snapshot_observations))
}

fn replace_desktop(dir: &Path, desktop: &mut Desktop) -> Result<(File, Option<String>)> {
    let previous = desktop
        .observation_checkpoint
        .replace(Uuid::new_v4().simple().to_string());
    match replace_snapshot(dir, "desktop.json", desktop) {
        Ok(directory) => Ok((directory, previous)),
        Err(error) => {
            desktop.observation_checkpoint = previous;
            Err(error)
        }
    }
}

fn remove_stale_journals(dir: &Path, current: Option<&str>) -> Result<()> {
    let mut directory = None;
    for entry in fs::read_dir(dir)? {
        let entry = entry?;
        let name = entry.file_name();
        let id = name
            .to_str()
            .and_then(|name| name.strip_prefix(JOURNAL_PREFIX))
            .and_then(|name| name.strip_suffix(".json"));
        if !id.is_some_and(valid_checkpoint) || id == current || !entry.file_type()?.is_file() {
            continue;
        }
        if directory.is_none() {
            // 前一程序可能在替換桌面後、同步目錄前結束。
            let file = File::open(dir)?;
            file.sync_all()?;
            directory = Some(file);
        }
        fs::remove_file(entry.path())?;
    }
    if let Some(directory) = directory {
        directory.sync_all()?;
    }
    Ok(())
}

impl Store {
    pub(crate) fn chats_use_memory(&self) -> Result<bool> {
        memory::chats_enabled(&self.dir)
    }

    pub(crate) fn set_chats_use_memory(&self, enabled: bool) -> Result<()> {
        memory::set_chats_enabled(&self.dir, enabled)
    }

    pub(crate) fn plans_use_memory(&self) -> Result<bool> {
        memory::plans_enabled(&self.dir)
    }

    pub(crate) fn set_plans_use_memory(&self, enabled: bool) -> Result<()> {
        memory::set_plans_enabled(&self.dir, enabled)
    }

    pub(crate) fn plan_memory_prompt(&self) -> Result<Option<serde_json::Value>> {
        if self.plans_use_memory()? { memory::prompt(&self.dir) } else { Ok(None) }
    }

    pub(crate) fn global_memory_prompt(&self) -> Result<Option<serde_json::Value>> {
        load_global_memory_prompt(&self.dir)
    }

    pub(crate) fn remember(&self, key: &str, text: &str) -> Result<()> {
        memory::set(&self.dir, key, text)
    }

    pub(crate) fn forget(&self, key: &str) -> Result<()> {
        memory::remove(&self.dir, key)
    }

    #[cfg(target_os = "linux")]
    pub(crate) fn memory_backup(&self) -> Result<Vec<u8>> {
        memory::backup(&self.dir)
    }

    pub(crate) fn memory_entries(
        &self,
        pattern: Option<&regex::Regex>,
    ) -> Result<impl Iterator<Item = (String, String, String)> + use<>> {
        Ok(memory::load_matching(&self.dir, pattern)?.into_iter().map(|(key, text)| {
            let revision = memory::revision(&text);
            (key, revision, text)
        }))
    }

    pub(crate) fn edit_memory(&self, key: &str, revision: &str, text: Option<&str>) -> Result<()> {
        memory::change(&self.dir, key, text, Some(revision))
    }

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
        let (desktop, snapshot_observations) = load_desktop(dir)?;
        let mut store = Self {
            dir: dir.into(),
            lock,
            reply_dispatch: None,
            snapshot_observations,
            desktop,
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
        store.recover_reply()?;
        remove_stale_journals(dir, store.desktop.observation_checkpoint.as_deref())?;
        Ok(store)
    }
    fn finish_checkpoint(&mut self, (directory, previous): (File, Option<String>)) -> Result<()> {
        self.snapshot_observations = self.desktop.observations.len();
        directory.sync_all()?;
        // 舊暫存須等完整存檔同步後才能移除。新舊存檔各自對應不同檔名。
        if let Some(id) = previous {
            match fs::remove_file(self.dir.join(journal_name(&id))) {
                Ok(()) => directory.sync_all()?,
                Err(error) if error.kind() == io::ErrorKind::NotFound => (),
                Err(error) => return Err(error.into()),
            }
        }
        Ok(())
    }
    pub fn update<T>(&mut self, f: impl FnOnce(&mut Desktop) -> Result<T>) -> Result<T> {
        let mut next = self.desktop.clone();
        let value = f(&mut next)?;
        next.observation_checkpoint
            .clone_from(&self.desktop.observation_checkpoint);
        let checkpoint = replace_desktop(&self.dir, &mut next)?;
        self.desktop = next;
        self.finish_checkpoint(checkpoint)?;
        Ok(value)
    }
    pub(crate) fn set_home_mode(&mut self, mode: HomeMode) -> Result<()> {
        if self.desktop.home_mode() == mode {
            return Ok(());
        }
        let previous = (self.desktop.advanced_home, self.desktop.desktop_home);
        self.desktop.set_home_mode(mode);
        let checkpoint = match replace_desktop(&self.dir, &mut self.desktop) {
            Ok(checkpoint) => checkpoint,
            Err(error) => {
                (self.desktop.advanced_home, self.desktop.desktop_home) = previous;
                return Err(error);
            }
        };
        self.finish_checkpoint(checkpoint)
    }

    pub(crate) fn set_desktop_field<T: PartialEq>(
        &mut self,
        field: impl Fn(&mut Desktop) -> &mut T,
        value: T,
    ) -> Result<()> {
        let slot = field(&mut self.desktop);
        if *slot == value {
            return Ok(());
        }
        // 單一欄位只保留原值供回復，避開複製對話與工具紀錄。
        let previous = std::mem::replace(slot, value);
        let checkpoint = match replace_desktop(&self.dir, &mut self.desktop) {
            Ok(checkpoint) => checkpoint,
            Err(error) => {
                *field(&mut self.desktop) = previous;
                return Err(error);
            }
        };
        self.finish_checkpoint(checkpoint)
    }
    pub(crate) fn update_background_plan<T>(
        &mut self,
        id: &str,
        change: impl FnOnce(&mut Desktop) -> Result<T>,
    ) -> Result<(T, bool)> {
        let before = self.desktop.plans.iter().find(|p| p.id == id).map(|p| p.state);
        self.update(|next| {
            let value = change(next)?;
            let added = next.plans.iter().find(|p| p.id == id).is_some_and(|plan| {
                next.notifications.record_plan(before, plan)
            });
            Ok((value, added))
        })
    }
    pub(crate) fn record_background_plan_sample(
        &mut self,
        id: &str,
        generation: u32,
        index: usize,
        reading: Reading,
    ) -> Result<(Option<(usize, usize)>, bool)> {
        let Some(position) = self.desktop.plans.iter().position(|plan| {
            plan.id == id && plan.generation == generation && plan.state == State::Running
        }) else {
            return Ok((None, false));
        };
        // 查詢完成只會變更同一份計畫及其通知。保留大型對話與工具紀錄的配置。
        let mut next = self.desktop.plans[position].clone();
        let Some(progress) = next.record_host_sample(index, reading)? else {
            return Ok((None, false));
        };
        let previous = std::mem::replace(&mut self.desktop.plans[position], next);
        let plan = &self.desktop.plans[position];
        let previous_notices =
            (previous.state != plan.state).then(|| self.desktop.notifications.clone());
        let notification = previous_notices.is_some()
            && self.desktop.notifications.record_plan(Some(previous.state), plan);
        let checkpoint = match replace_desktop(&self.dir, &mut self.desktop) {
            Ok(checkpoint) => checkpoint,
            Err(error) => {
                self.desktop.plans[position] = previous;
                if let Some(notices) = previous_notices {
                    self.desktop.notifications = notices;
                }
                return Err(error);
            }
        };
        self.finish_checkpoint(checkpoint)?;
        Ok((Some(progress), notification))
    }
    pub(crate) fn append_observations(
        &mut self,
        observations: impl IntoIterator<Item = Observation>,
    ) -> Result<()> {
        // 只新增紀錄，可以用原長度回復，省去複製整份桌面。
        let previous_len = self.desktop.observations.len();
        self.desktop.observations.extend(observations);
        if self.desktop.observations.len() == previous_len {
            return Ok(());
        }
        let pending = &self.desktop.observations[self.snapshot_observations..];
        if let Some(id) = self.desktop.observation_checkpoint.as_deref()
            && pending.iter().all(|o| o.guest_outcome.is_none())
            && observations_fit_journal(pending)
            && (previous_len > self.snapshot_observations
                || fs::metadata(self.dir.join("desktop.json"))
                    .is_ok_and(|m| m.is_file() && m.len() >= MIN_JOURNAL_SNAPSHOT))
        {
            let directory = match replace_snapshot(&self.dir, &journal_name(id), &pending) {
                Ok(directory) => directory,
                Err(error) => {
                    self.desktop.observations.truncate(previous_len);
                    return Err(error);
                }
            };
            // 改名後即使目錄同步失敗，記憶體也反映目前可讀的檔案。
            directory.sync_all()?;
            return Ok(());
        }
        // 小型資料直接保存。舊資料、超出暫存上限或客體變更也走完整存檔。
        let checkpoint = match replace_desktop(&self.dir, &mut self.desktop) {
            Ok(checkpoint) => checkpoint,
            Err(error) => {
                self.desktop.observations.truncate(previous_len);
                return Err(error);
            }
        };
        self.finish_checkpoint(checkpoint)
    }
    pub(crate) fn confirm_last_observation(
        &mut self,
        result: String,
        not_dispatched: bool,
        duration_ms: Option<u32>,
    ) -> Result<()> {
        let last = self
            .desktop
            .observations
            .last_mut()
            .context("缺少待確認的工具紀錄")?;
        ensure!(
            crate::tool_outcome::ToolOutcome::of(last) == crate::tool_outcome::ToolOutcome::Unknown,
            "最後一筆工具紀錄已確認"
        );
        let previous = std::mem::replace(&mut last.result, result);
        let previous_duration = std::mem::replace(&mut last.duration_ms, duration_ms);
        let previous_dispatch = std::mem::replace(&mut last.not_dispatched, not_dispatched);
        let previous_time = last.recorded_at_ms;
        let previous_outcome = last.guest_outcome.take();
        last.mark_recorded();
        let checkpoint = match replace_desktop(&self.dir, &mut self.desktop) {
            Ok(checkpoint) => checkpoint,
            Err(error) => {
                let last = self.desktop.observations.last_mut().unwrap();
                last.result = previous;
                last.duration_ms = previous_duration;
                last.recorded_at_ms = previous_time;
                last.guest_outcome = previous_outcome;
                last.not_dispatched = previous_dispatch;
                return Err(error);
            }
        };
        self.finish_checkpoint(checkpoint)
    }
    pub(crate) fn begin_reply(&mut self, thread: String, question: Message) -> Result<PendingReply> {
        self.recover_reply()?;
        ensure!(
            self.desktop.threads.iter().any(|t| t.id == thread && !t.archived),
            "找不到對話"
        );
        self.journal_reply(thread, question, None, None, Uuid::new_v4().to_string())
    }

    #[cfg(any(target_os = "linux", test))]
    pub(crate) fn begin_new_thread_reply(&mut self, thread: &str, question: Message) -> Result<PendingReply> {
        self.begin_thread_reply(Thread { id: thread.to_owned(), ..Thread::default() }, question)
    }

    #[cfg(any(target_os = "linux", test))]
    pub(crate) fn begin_thread_reply(&mut self, thread: Thread, question: Message) -> Result<PendingReply> {
        self.recover_reply()?;
        let id = thread.id.clone();
        ensure!(self.desktop.threads.iter().all(|candidate| candidate.id != id), "對話已存在");
        // 先同步首則提問。若中途停止，復原會依對話是否已提交來決定是否保留提問。
        let pending = self.journal_reply(id.clone(), question, None, None, Uuid::new_v4().to_string())?;
        let result = self.update(|desktop| {
            desktop.current.clone_from(&id);
            desktop.set_home_mode(HomeMode::Agent);
            desktop.threads.push(thread);
            Ok(())
        });
        if let Err(error) = result {
            // 快照若已替換，仍可在重啟後從待回覆紀錄復原。
            if self.desktop.current != id {
                self.discard_reply()?;
            }
            return Err(error);
        }
        Ok(pending)
    }

    pub(crate) fn begin_reply_resume(
        &mut self,
        thread_id: &str,
        run: &str,
    ) -> Result<Option<PendingReply>> {
        self.recover_reply()?;
        let Some(thread) = self.desktop.threads.iter().find(|thread| {
            thread.id == thread_id && !thread.archived && thread.resumable_run() == Some(run)
        }) else {
            return Ok(None);
        };
        let question = thread.messages.last().context("找不到原提問")?.clone();
        self.journal_reply(
            thread.id.clone(), question, Some(run.to_owned()), thread.reply_question.clone(), Uuid::new_v4().to_string(),
        ).map(Some)
    }

    #[cfg(any(target_os = "linux", test))]
    pub(crate) fn followup_directory(&self) -> &Path {
        &self.dir
    }

    #[cfg(any(target_os = "linux", test))]
    fn begin_followup(&mut self, item: &followups::FollowUp) -> Result<PendingReply> {
        let question = Message { role: "user".into(), content: item.prompt.clone() };
        self.journal_reply(item.thread_id.clone(), question, None, None, item.run_id.clone())
    }

    pub(crate) fn set_reply_parked(&mut self, id: &str, run: &str, parked: bool) -> Result<bool> {
        let Some(index) = self.desktop.threads.iter().position(|thread| {
            thread.id == id && !thread.archived && thread.saved_unanswered_runs().last().is_some_and(|last| last == run)
        }) else {
            return Ok(false);
        };
        let thread = &mut self.desktop.threads[index];
        if thread.parked_reply_run().is_some() == parked {
            return Ok(true);
        }
        let previous = std::mem::replace(&mut thread.parked_reply, parked.then(|| run.to_owned()));
        let checkpoint = match replace_desktop(&self.dir, &mut self.desktop) {
            Ok(checkpoint) => checkpoint,
            Err(error) => {
                self.desktop.threads[index].parked_reply = previous;
                return Err(error);
            }
        };
        self.finish_checkpoint(checkpoint)?;
        Ok(true)
    }

    fn journal_reply(
        &self,
        thread: String,
        question: Message,
        resumes: Option<String>,
        reply_question: Option<AwaitingReplyQuestion>,
        run: String,
    ) -> Result<PendingReply> {
        let pending = PendingReply {
            thread,
            run,
            question,
            resumes,
            started_at_ms: reply_attempt::timestamp(),
            terminal: None,
            instruction: None,
            reply_question,
        };
        // 提問小檔可獨立同步。工具變更桌面時也不會把尚未完成的提問提前寫入模型歷史。
        replace_snapshot(&self.dir, PENDING_REPLY, &pending)?.sync_all()?;
        Ok(pending)
    }
    pub(crate) fn steer_reply(&mut self, mut pending: PendingReply, instruction: String, elapsed: std::time::Duration) -> Result<(String,String)> {
        ensure!(crate::wire::valid_reply_instruction(&instruction), "補充指示格式無效");
        pending.instruction = Some(instruction);
        pending.reply_question = None;
        pending.terminal = Some(AttemptEnd::now(AttemptState::Steered, elapsed, None));
        replace_snapshot(&self.dir, PENDING_REPLY, &pending)?.sync_all()?;
        // 與斷線復原共用同一個提交，將舊嘗試的工具紀錄連到補充指示。
        self.recover_reply()?;
        Ok((pending.thread,pending.run))
    }
    fn active_reply_journal(&self, run: &str) -> Result<Option<PendingReply>> {
        let saved: Option<PendingReply> = load(&self.dir.join(PENDING_REPLY))?;
        Ok(saved.filter(|pending| pending.run == run && pending.thread == self.desktop.current))
    }
    pub(crate) fn pending_reply_question(&self, run: &str) -> Result<Option<AwaitingReplyQuestion>> {
        Ok(self.active_reply_journal(run)?.and_then(|pending| pending.reply_question))
    }
    pub(crate) fn journal_reply_question(
        &self, run: &str, waiting: Option<AwaitingReplyQuestion>,
    ) -> Result<bool> {
        let Some(mut pending) = self.active_reply_journal(run)? else {
            return Ok(false);
        };
        if pending.reply_question != waiting {
            pending.reply_question = waiting;
            replace_snapshot(&self.dir, PENDING_REPLY, &pending)?.sync_all()?;
        }
        Ok(true)
    }
    #[cfg(test)]
    pub(crate) fn finish_reply(&mut self, pending: PendingReply, answer: String) -> Result<()> {
        self.finish_reply_with_usage(pending, answer, None, std::time::Duration::ZERO)
    }

    pub(crate) fn finish_reply_with_usage(
        &mut self,
        pending: PendingReply,
        answer: String,
        usage: Option<ReplyUsage>,
        elapsed: std::time::Duration,
    ) -> Result<()> {
        self.save_reply(pending, Some(answer), usage, AttemptEnd::now(AttemptState::Completed, elapsed, None))?;
        self.discard_reply()
    }

    pub(crate) fn checkpoint_reply_tools(&self, completed: &[&Observation]) -> Result<()> {
        replace_snapshot(&self.dir, REPLY_TOOL_PROGRESS, &completed)?.sync_all()?;
        Ok(())
    }

    pub(crate) fn checkpoint_reply_dispatch<'a>(
        &mut self, entries: impl IntoIterator<Item = &'a Observation>,
    ) -> Result<()> {
        let directory = File::open(&self.dir)?;
        let entries: Vec<_> = entries.into_iter().collect();
        let snapshot = prepare_snapshot(&self.dir, &entries)?;
        // 先鎖定新檔再公開。讀者即使在重新開機前查詢，仍能區分執行中與遺留紀錄。
        snapshot.as_file().try_lock()?;
        let dispatch = snapshot.persist(self.dir.join(REPLY_TOOL_DISPATCH))?;
        if let Some(previous) = self.reply_dispatch.replace(dispatch) {
            previous.unlock()?;
        }
        directory.sync_all()?;
        Ok(())
    }

    fn remove_reply_file(&self, name: &str) -> Result<()> {
        match fs::remove_file(self.dir.join(name)) {
            Ok(()) => Ok(File::open(&self.dir)?.sync_all()?),
            Err(error) if error.kind() == io::ErrorKind::NotFound => Ok(()),
            Err(error) => Err(error.into()),
        }
    }

    pub(crate) fn clear_reply_tool_checkpoint(&mut self) -> Result<()> {
        self.remove_reply_file(REPLY_TOOL_DISPATCH)?;
        if let Some(dispatch) = self.reply_dispatch.take() {
            dispatch.unlock()?;
        }
        self.remove_reply_file(REPLY_TOOL_PROGRESS)
    }

    pub(crate) fn recover_reply_tools(&mut self, pending: &PendingReply) -> Result<()> {
        let checkpoint: Vec<Observation> = load(&self.dir.join(REPLY_TOOL_PROGRESS))?;
        let dispatch: Vec<Observation> = load(&self.dir.join(REPLY_TOOL_DISPATCH))?;
        if checkpoint.is_empty() && dispatch.is_empty() {
            return Ok(());
        }
        // 已回寫的主紀錄優先。程序可能在合併後、刪除檢查點前中斷。
        let mut seen: BTreeSet<_> = self
            .desktop
            .observations
            .iter()
            .filter(|entry| entry.thread == pending.thread && entry.run == pending.run)
            .map(|entry| entry.call.clone())
            .collect();
        // 已完成的檢查點優先於派送紀錄，避免已取得結果的工具在重啟後被還原成未知。
        self.append_observations(checkpoint.into_iter().chain(dispatch).filter(|entry| {
            entry.thread == pending.thread
                && entry.run == pending.run
                && entry.guest_outcome.is_none()
                && seen.insert(entry.call.clone())
        }))?;
        self.clear_reply_tool_checkpoint()
    }

    pub(crate) fn discard_reply(&mut self) -> Result<()> {
        self.clear_reply_tool_checkpoint()?;
        self.clear_reply_preview()?;
        self.remove_reply_file(PENDING_REPLY)
    }

    pub(crate) fn recover_reply(&mut self) -> Result<()> {
        self.recover_reply_with_end(None)
    }

    pub(crate) fn recover_reply_with_end(&mut self, end: Option<(&str, AttemptEnd)>) -> Result<()> {
        let Some(pending) = load::<Option<PendingReply>>(&self.dir.join(PENDING_REPLY))? else {
            self.clear_reply_tool_checkpoint()?;
            return self.clear_reply_preview();
        };
        ensure!(
            Uuid::parse_str(&pending.run).is_ok() && pending.question.role == "user"
                && pending.instruction.as_deref().is_none_or(crate::wire::valid_reply_instruction),
            "待回覆提問格式無效"
        );
        if self.desktop.threads.iter().any(|thread| pending.uncommitted_for(thread)) {
            self.recover_reply_tools(&pending)?;
            // 接續既有提問時，只需要將這次嘗試連到原本的訊息。
            let terminal = end.filter(|(run, _)| *run == pending.run).map(|(_, end)| end)
                .or_else(|| pending.terminal.clone())
                .unwrap_or_else(|| AttemptEnd::recovered(if pending.instruction.is_some() {
                    AttemptState::Steered
                } else { AttemptState::Recovered }));
            self.save_reply(pending, None, None, terminal)?;
        }
        self.discard_reply()
    }

    pub(crate) fn retire_reply(&mut self, pending: &PendingReply, end: AttemptEnd) -> Result<()> {
        // 舊客戶端仍可丟棄未送達的文字，終止狀態則保留在原對話且不附帶原文。
        let index = self.desktop.threads.iter().position(|thread| pending.uncommitted_for(thread))
            .context("找不到待結束的回覆")?;
        let thread = &mut self.desktop.threads[index];
        let previous = thread.reply_attempts.clone();
        let previous_notices = self.desktop.notifications.record_reply(end.state, &thread.title, &thread.id, &pending.run);
        reply_attempt::append(&mut thread.reply_attempts, pending.saved_attempt(None, end));
        let checkpoint = match replace_desktop(&self.dir, &mut self.desktop) {
            Ok(checkpoint) => checkpoint,
            Err(error) => {
                self.desktop.threads[index].reply_attempts = previous;
                if let Some(history) = previous_notices {
                    self.desktop.notifications = history;
                }
                return Err(error);
            }
        };
        self.finish_checkpoint(checkpoint)?;
        self.discard_reply()
    }

    fn save_reply(
        &mut self,
        pending: PendingReply,
        answer: Option<String>,
        usage: Option<ReplyUsage>,
        end: AttemptEnd,
    ) -> Result<()> {
        let keep_preview = answer.is_none() && pending.instruction.is_none();
        let preview = keep_preview
            .then(|| saved_preview(&self.dir, &pending.run))
            .flatten();
        let waiting = pending.reply_question.as_ref().filter(|question| {
            answer.is_none() && !self.desktop.observations.iter().rev().any(|entry| {
                entry.thread == pending.thread && entry.run == pending.run &&
                    entry.call == question.call_id && entry.namespace() == Some("desktop") &&
                    entry.name == "ask_user"
            })
        }).cloned();
        let index = self
            .desktop
            .threads
            .iter()
            .position(|thread| thread.id == pending.thread)
            .context("找不到對話")?;
        let thread = &mut self.desktop.threads[index];
        ensure!(pending.matches_thread(thread), "原提問已變更");
        let previous_len = thread.messages.len();
        let resumed = pending.is_resume();
        let first = if resumed {
            thread.question_traces.last().filter(|trace| trace.last == previous_len)
                .map_or(previous_len, |trace| trace.first)
        } else { previous_len + 1 };
        let previous_history = thread.reply_attempts.clone();
        let attempt_state = end.state;
        reply_attempt::append(&mut thread.reply_attempts, pending.saved_attempt(Some(first), end));
        let new_title = thread.title.is_empty();
        if new_title {
            thread.title = pending.question.content.chars().take(28).collect();
        }
        let previous_notices = self.desktop.notifications.record_reply(attempt_state, &thread.title, &thread.id, &pending.run);
        let next_unanswered = if answer.is_none() {
            let mut runs = thread.unanswered_runs().to_vec();
            runs.push(pending.run.clone());
            runs
        } else {
            Vec::new()
        };
        let mut attempts = if resumed {
            thread.question_attempts().to_vec()
        } else {
            Vec::new()
        };
        attempts.push(pending.run.clone());
        let previous_attempts = std::mem::replace(&mut thread.question_attempts, attempts);
        let previous_unanswered = std::mem::replace(&mut thread.unanswered_runs, next_unanswered);
        let previous_parked = thread.parked_reply.take();
        let previous_question = std::mem::replace(&mut thread.reply_question, waiting);
        let previous_fork_draft = if resumed { None } else { thread.fork_draft.take() };
        let previous_preview = thread.incomplete_reply.clone();
        if preview.is_some() || !keep_preview || !resumed {
            thread.incomplete_reply = preview;
        }
        if !resumed {
            thread.messages.push(pending.question);
        }
        if let Some(content) = pending.instruction {
            thread.messages.push(Message { role: "user".into(), content });
        }
        let previous_run = thread.last_saved_run.replace(pending.run);
        let previous_usage = thread.last_reply_usage.clone();
        let previous_total = thread.conversation_usage.clone();
        let previous_read = thread.read_state;
        if let Some(answer) = answer {
            let mut total = thread.conversation_usage();
            if let Some(usage) = &usage {
                total.get_or_insert_with(ReplyUsage::default).merge(usage);
            }
            thread.conversation_usage = total;
            thread.last_reply_usage = usage.and_then(ReplyUsage::observed);
            thread.messages.push(Message {
                role: "assistant".into(),
                content: answer,
            });
            thread.read_state.delivered(thread.messages.len());
        }
        // 接續和補充指示使用同一段訊息範圍。舊存檔從已知的最後一則提問開始關聯。
        let previous_trace = if resumed
            && thread.question_traces.last().is_some_and(|trace| trace.last == previous_len)
        {
            thread.question_traces.pop()
        } else {
            None
        };
        thread.question_traces.push(QuestionTrace {
            first,
            last: thread.messages.len(),
            runs: thread.question_attempts.clone(),
        });
        let checkpoint = match replace_desktop(&self.dir, &mut self.desktop) {
            Ok(checkpoint) => checkpoint,
            Err(error) => {
                let thread = &mut self.desktop.threads[index];
                thread.messages.truncate(previous_len);
                thread.last_saved_run = previous_run;
                thread.unanswered_runs = previous_unanswered;
                thread.parked_reply = previous_parked;
                thread.question_attempts = previous_attempts;
                thread.reply_question = previous_question;
                if !resumed { thread.fork_draft = previous_fork_draft; }
                thread.reply_attempts = previous_history;
                thread.incomplete_reply = previous_preview;
                thread.last_reply_usage = previous_usage;
                thread.conversation_usage = previous_total;
                thread.read_state = previous_read;
                thread.question_traces.pop();
                thread.question_traces.extend(previous_trace);
                if new_title {
                    thread.title.clear();
                }
                if let Some(history) = previous_notices {
                    self.desktop.notifications = history;
                }
                return Err(error);
            }
        };
        self.finish_checkpoint(checkpoint)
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
        // 個別套件的版本或資料衝突不能阻止桌面啟動，也不應在每次啟動重寫設定。
        let mut updates = Vec::new();
        let bundled = crate::apps::bundled_apps(root)?;
        // 分組獨立升級，某一組被自訂套件占用時，保留該組的獨立入口。
        let mut consolidate = BTreeSet::new();
        for group in crate::workspace::daily::GROUPS {
            let (new, _) = bundled.iter().find(|(m, _)| m.id == group.id)
                .context("缺少試算套件")?;
            if let Some(old) = self.desktop.apps.get(group.id)
                && !crate::workspace::daily::stock(old, new)? {
                continue;
            }
            consolidate.insert(group.id);
        }
        let mut folded = BTreeMap::new();
        for (m, _) in bundled {
            if crate::workspace::daily::group(&m.id).is_some() && !consolidate.contains(m.id.as_str()) {
                continue;
            }
            if let Some(group) = crate::workspace::daily::parent(&m.id) {
                if let Some(old) = self.desktop.apps.get(&m.id) {
                    if !crate::workspace::daily::stock(old, &m)? { continue; }
                    if consolidate.contains(group.id) {
                        folded.insert(m.id, group.id);
                        continue;
                    }
                } else if consolidate.contains(group.id) {
                    continue;
                }
            }
            let mut refresh = false;
            if let Some(old) = self.desktop.apps.get(&m.id) {
                if old.manifest == m || old.manifest.revision > m.revision {
                    continue;
                }
                refresh = old.native.is_none()
                    && old.manifest.revision == m.revision
                    && (m.extends_translations(&old.manifest)
                        || m.updates_bundled_view(&old.manifest)?);
                if !refresh && let Some(reason) = old.upgrade_conflict(&m) {
                    eprintln!(
                        "保留既有套件 {}（現有版本 {}，內建版本 {}）：{reason}",
                        m.id, old.manifest.revision, m.revision
                    );
                    continue;
                }
            }
            updates.push((m, refresh));
        }
        if updates.is_empty() && folded.is_empty() {
            return Ok(());
        }
        self.update(|d| {
            for (m, refresh) in updates {
                if refresh {
                    let old = d.apps.get_mut(&m.id).context("unknown_package")?;
                    old.manifest = m;
                } else {
                    let install = (crate::agent::local_tools::APPS.contains(&m.id.as_str()) || matches!(
                        m.id.as_str(),
                        crate::workspace::workbench_apps::PAINT
                            | crate::workspace::workbench_apps::MAIL
                            | crate::workspace::workbench_apps::DAYBOOK
                            | crate::workspace::workbench_apps::MATTER
                            | crate::workspace::workbench_apps::SHOPPING
                            | crate::workspace::workbench_apps::PACKING
                            | crate::workspace::workbench_apps::OCCASIONS
                            | crate::workspace::workbench_apps::HABITS
                            | crate::workspace::workbench_apps::LENDING
                            | crate::workspace::workbench_apps::INVENTORY
                            | crate::workspace::workbench_apps::TASKS
                            | crate::workspace::workbench_apps::CONTACTS
                            | crate::workspace::workbench_apps::CALENDAR
                            | crate::data::table_tools::ID
                            | crate::data::codec::ID
                            | crate::data::json_tools::ID
                            | crate::workspace::workbench_apps::WEATHER
                            | crate::workspace::workbench_apps::SPATIAL_AUDIO
                            | crate::workspace::workbench_apps::SPREADSHEET
                            | crate::workspace::workbench_apps::OFFICE
                            | crate::workspace::workbench_apps::PRESENTATIONS
                            | crate::workspace::workbench_apps::OFFICE_SUITE
                            | crate::apps::FRESHWATER_ID
                            | crate::apps::MARINE_ID
                            | crate::apps::NETFLIX_ID
                            | crate::apps::SPOTIFY_ID
                            | crate::apps::YOURDESK_ID
                            | crate::apps::VNC_SHARE_ID
                            | crate::apps::VNC_VIEWER_ID
                    ))
                        && !d.apps.contains_key(&m.id);
                    let id = m.id.clone();
                    d.design(m)?;
                    if install { d.install(&id,true)?; }
                }
            }
            if !folded.is_empty() {
                let mut pinned = BTreeSet::new();
                d.dock_apps.retain_mut(|id| {
                    if let Some(group) = folded.get(id) { *id = (*group).into(); }
                    crate::workspace::daily::group(id).is_none()
                        || (d.apps[id].installed && pinned.insert(id.clone()))
                });
                for id in folded.keys() { d.apps.remove(id); }
            }
            Ok(())
        })
    }
    pub fn select_thread(&mut self, id: &str) -> Result<()> {
        ensure!(self.desktop.threads.iter().any(|thread| thread.id == id && !thread.archived), "找不到對話");
        self.set_desktop_field(|desktop| &mut desktop.current, id.into())
    }

    pub(crate) fn set_thread_archived(&mut self, id: &str, archived: bool) -> Result<bool> {
        let Some(index) = self.desktop.threads.iter().position(|thread| thread.id == id) else {
            return Ok(false);
        };
        if self.desktop.threads[index].archived == archived {
            return Ok(true);
        }
        self.update(|desktop| {
            desktop.threads[index].archived = archived;
            if archived && desktop.current == id {
                desktop.select_remaining_thread();
            }
            Ok(true)
        })
    }
}

#[cfg(test)]
pub(crate) fn seed_large_snapshot(store: &mut Store) -> Result<()> {
    store.update(|desktop| {
        desktop.threads[0].messages.push(Message {
            role: "user".into(),
            content: "a".repeat(MIN_JOURNAL_SNAPSHOT as usize),
        });
        Ok(())
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::MetadataExt;

    #[test]
    fn snapshot_reader_checks_both_sides_of_buffer_limit() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("desktop.json");
        assert_eq!(load::<Desktop>(&path)?.language, Desktop::default().language);
        let mut bytes = br#"{"Language":"zh-TW"}"#.to_vec();
        for len in [bytes.len(), SNAPSHOT_BUFFER_LIMIT as usize, SNAPSHOT_BUFFER_LIMIT as usize + 1] {
            bytes.resize(len, b' ');
            fs::write(&path, &bytes)?;
            assert_eq!(load::<Desktop>(&path)?.language, "zh-TW");
            fs::OpenOptions::new().append(true).open(&path)?.write_all(b"!")?;
            assert!(load::<Desktop>(&path).is_err());
        }
        Ok(())
    }

    fn observation(thread: &str, call: &str) -> Observation {
        Observation {
            thread: thread.into(),
            run: "fixture".into(),
            call: call.into(),
            name: "system_info".into(),
            arguments: "{}".into(),
            result: call.into(),
            duration_ms: None,
            recorded_at_ms: None,
            guest_outcome: None,
            not_dispatched: false,
        }
    }

    #[test]
    fn background_samples_keep_history_in_place_and_resume_after_reopen() -> Result<()> {
        use crate::plans::{Inspection, Plan};

        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let path = dir.path().join("desktop.json");
        let thread = store.desktop.current.clone();
        let mut plan = Plan::new("核對主機", &thread, "zh-TW", true)?;
        plan.state = State::Running;
        plan.steps.push("收集讀值".into());
        let inspection = serde_json::from_value::<Inspection>(serde_json::json!({
            "target": "host_batch",
            "calls": [
                {"name":"current_identity","arguments":{}},
                {"name":"system_load","arguments":{}}
            ]
        }))?;
        plan.inspection = Some(inspection.clone());
        let id = plan.id.clone();
        store.update(|desktop| {
            desktop.plans.push(plan);
            desktop.threads[0].messages.push(Message {
                role: "user".into(),
                content: "a".repeat(2 * 1024 * 1024),
            });
            desktop.observations.push(observation(&thread, "existing"));
            Ok(())
        })?;
        let reading = |tool: &str| Reading {
            command: format!("cli.{tool}"),
            path: String::new(),
            arguments: BTreeMap::new(),
            output: r#"{"exit_code":0,"stdout":"test"}"#.into(),
        };
        let second = || reading("system_load");
        let first = || reading("current_identity");
        let message = store.desktop.threads[0].messages[0].content.as_ptr();
        let observation = store.desktop.observations[0].result.as_ptr();
        let inode = fs::metadata(&path)?.ino();
        assert_eq!(store.record_background_plan_sample(&id, 1, 1, second())?, (None, false));
        assert_eq!(inode, fs::metadata(&path)?.ino());
        assert_eq!(store.record_background_plan_sample(&id, 0, 1, second())?, (Some((1, 2)), false));
        assert_eq!(message, store.desktop.threads[0].messages[0].content.as_ptr());
        assert_eq!(observation, store.desktop.observations[0].result.as_ptr());
        let inode = fs::metadata(&path)?.ino();
        assert_eq!(store.record_background_plan_sample(&id, 0, 1, second())?, (None, false));
        assert_eq!(inode, fs::metadata(&path)?.ino());
        drop(store);

        let mut store = Store::open(dir.path())?;
        assert_eq!(store.desktop.plans[0].batch_progress(), Some((1, 2)));
        assert_eq!(store.record_background_plan_sample(&id, 0, 0, first())?, (Some((2, 2)), false));
        assert_eq!(store.desktop.plans[0].steps[0].readings.len(), 2);
        assert_eq!(store.desktop.plans[0].steps[0].readings[1].command, "cli.system_load");
        store.update(|desktop| {
            let plan = &mut desktop.plans[0];
            plan.inspection = Some(inspection);
            plan.idle = 1;
            Ok(())
        })?;
        assert_eq!(store.record_background_plan_sample(&id, 0, 0, first())?, (Some((1, 2)), false));
        let preserved = dir.path().join("preserved.json");
        fs::rename(&path, &preserved)?;
        fs::create_dir(&path)?;
        assert!(store.record_background_plan_sample(&id, 0, 1, second()).is_err());
        assert_eq!(store.desktop.plans[0].state, State::Running);
        assert_eq!(store.desktop.plans[0].batch_progress(), Some((1, 2)));
        assert!(store.desktop.notifications.is_empty());
        fs::remove_dir(&path)?;
        fs::rename(preserved, &path)?;
        assert_eq!(store.record_background_plan_sample(&id, 0, 1, second())?, (Some((2, 2)), true));
        drop(store);

        let reopened = Store::open(dir.path())?;
        assert_eq!(reopened.desktop.plans[0].state, State::Paused);
        assert!(reopened.desktop.plans[0].inspection.is_none());
        assert_eq!(reopened.desktop.plans[0].steps[0].readings.len(), 2);
        assert!(!reopened.desktop.notifications.is_empty());
        Ok(())
    }

    #[test]
    fn setting_one_field_skips_unchanged_writes_and_rolls_back_on_failed_replace() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let current = store.desktop.current.clone();
        let snapshot = dir.path().join("desktop.json");
        let inode = fs::metadata(&snapshot)?.ino();
        store.select_thread(&current)?;
        assert_eq!(inode, fs::metadata(&snapshot)?.ino());
        let preserved = dir.path().join("preserved.json");
        fs::rename(&snapshot, &preserved)?;
        fs::create_dir(&snapshot)?;
        assert!(store.set_desktop_field(|desktop| &mut desktop.language, "zh-TW".into()).is_err());
        assert_eq!(store.desktop.language, "en");
        fs::remove_dir(&snapshot)?;
        fs::rename(preserved, &snapshot)?;
        store.set_desktop_field(|desktop| &mut desktop.language, "zh-TW".into())?;
        drop(store);
        let reopened = Store::open(dir.path())?;
        assert_eq!(reopened.desktop.language, "zh-TW");
        assert_eq!(reopened.desktop.current, current);
        Ok(())
    }

    #[test]
    fn finish_reply_persists_title_and_restores_state_on_failure() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let id = store.desktop.current.clone();
        let path = dir.path().join("desktop.json");
        let question = |content: &str| Message {
            role: "user".into(),
            content: content.into(),
        };
        let pending = store.begin_reply(id.clone(), question("未儲存"))?;
        let preserved = dir.path().join("previous.json");
        fs::rename(&path, &preserved)?;
        fs::create_dir(&path)?;
        let mut reading = ReplyUsage::default();
        reading.record(Some(crate::models::prompt_usage::InputUsage { input_tokens: 20, cached_tokens: Some(0) }));
        assert!(store.finish_reply_with_usage(pending, "未儲存".into(), Some(reading), std::time::Duration::ZERO).is_err());
        assert!(store.desktop.active()?.conversation_usage().is_none());
        assert_eq!(store.desktop.active()?.title, "");
        assert!(store.desktop.active()?.messages.is_empty());
        assert!(store.desktop.active()?.last_saved_run.is_none());
        assert!(store.desktop.active()?.question_runs(1).is_none());
        assert!(store.desktop.notifications.is_empty());
        assert!(dir.path().join(PENDING_REPLY).is_file());
        fs::remove_dir(&path)?;
        fs::rename(preserved, &path)?;
        store.discard_reply()?;
        let first = store.begin_reply(id.clone(), question("第一個問題"))?;
        store.finish_reply(first, "第一個回答".into())?;
        let second = store.begin_reply(id, question("第二個問題"))?;
        store.finish_reply(second, "第二個回答".into())?;
        let persisted: Desktop = load(&path)?;
        let thread = persisted.active()?;
        assert_eq!(thread.title, "第一個問題");
        assert_eq!(thread.messages.len(), 4);
        assert_eq!(thread.messages[3].role, "assistant");
        assert_eq!(thread.messages[3].content, "第二個回答");
        assert_eq!(thread.message_time_ms(1), thread.reply_attempts[0].started_at_ms);
        assert_eq!(thread.message_time_ms(2), thread.reply_attempts[0].end.finished_at_ms);
        assert!(thread.message_time_ms(4).is_some());
        assert!(thread.message_time_ms(5).is_none());
        assert_eq!(thread.question_runs(1),thread.question_runs(2));
        assert_eq!(thread.question_runs(3),thread.question_runs(4));
        assert_ne!(thread.question_runs(1),thread.question_runs(3));
        assert!(!dir.path().join(PENDING_REPLY).exists());
        Ok(())
    }

    #[test]
    fn legacy_usage_accumulates_once_and_branches_start_empty() -> Result<()> {
        use crate::models::prompt_usage::InputUsage;
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let mut first = ReplyUsage::default();
        first.record(Some(InputUsage { input_tokens: 600, cached_tokens: Some(300) }));
        store.update(|desktop| {
            desktop.threads[0].last_reply_usage = Some(first.clone());
            Ok(())
        })?;
        drop(store);
        let mut store = Store::open(dir.path())?;
        assert_eq!(store.desktop.active()?.conversation_usage(), Some(first));
        let id = store.desktop.current.clone();
        let mut second = ReplyUsage::default();
        second.record(Some(InputUsage { input_tokens: 400, cached_tokens: Some(0) }));
        second.record(Some(InputUsage { input_tokens: 500, cached_tokens: None }));
        let question = || Message { role: "user".into(), content: "問".into() };
        let pending = store.begin_reply(id.clone(), question())?;
        let journal = fs::read(dir.path().join(PENDING_REPLY))?;
        store.finish_reply_with_usage(pending, "答".into(), Some(second), std::time::Duration::ZERO)?;
        fs::write(dir.path().join(PENDING_REPLY), journal)?;
        drop(store);
        let mut store = Store::open(dir.path())?;
        let mut no_report = ReplyUsage::default();
        no_report.record(None);
        let pending = store.begin_reply(id.clone(), question())?;
        store.finish_reply_with_usage(pending, "答".into(), Some(no_report), std::time::Duration::ZERO)?;
        let thread = store.desktop.active()?;
        assert!(thread.last_reply_usage.is_none());
        let total = thread.conversation_usage().unwrap();
        assert_eq!((total.rounds, total.reported_rounds, total.input_tokens), (4, 3, 1500));
        let cache = total.cache.unwrap();
        assert_eq!((cache.reported_rounds, cache.cached_tokens, cache.input_tokens), (2, 300, 1000));
        store.update(|desktop| desktop.branch_thread(&id, 2, "分支".into(), true))?;
        assert!(store.desktop.active()?.conversation_usage().is_none());
        Ok(())
    }

    #[test]
    fn new_thread_prompt_recovers_only_after_its_thread_is_committed() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let store = Store::open(dir.path())?;
        let original = store.desktop.current.clone();
        let fresh = Desktop::new_thread_id();
        let question = || Message { role: "user".into(), content: "首則提問\n\t保留縮排".into() };
        store.journal_reply(fresh.clone(), question(), None, None, Uuid::new_v4().to_string())?;
        drop(store);

        let mut store = Store::open(dir.path())?;
        assert_eq!(store.desktop.current, original);
        assert_eq!(store.desktop.threads.len(), 1);
        assert!(!dir.path().join(PENDING_REPLY).exists());

        let snapshot = dir.path().join("desktop.json");
        let preserved = dir.path().join("previous.json");
        fs::rename(&snapshot, &preserved)?;
        fs::create_dir(&snapshot)?;
        assert!(store.begin_new_thread_reply(&fresh, question()).is_err());
        assert_eq!(store.desktop.current, original);
        assert!(!dir.path().join(PENDING_REPLY).exists());
        fs::remove_dir(&snapshot)?;
        fs::rename(preserved, &snapshot)?;

        let pending = store.begin_new_thread_reply(&fresh, question())?;
        assert_eq!(store.desktop.current, fresh);
        assert!(store.desktop.active()?.messages.is_empty());
        drop(store);
        let store = Store::open(dir.path())?;
        assert!(store.desktop.home_mode() == HomeMode::Agent);
        assert_eq!(store.desktop.current, fresh);
        assert_eq!(store.desktop.threads.len(), 2);
        assert!(store.desktop.active()?.messages == [question()]);
        assert_eq!(store.desktop.active()?.resumable_run(), Some(pending.run.as_str()));
        assert!(!dir.path().join(PENDING_REPLY).exists());
        Ok(())
    }

    #[test]
    fn interrupted_reply_only_restores_the_original_question_once() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let path = dir.path().join(PENDING_REPLY);
        let original = fs::read(dir.path().join("desktop.json"))?;
        let thread = store.desktop.current.clone();
        let question = |content: &str| Message {
            role: "user".into(),
            content: content.into(),
        };
        let pending = store.begin_reply(thread.clone(), question("中斷的使用者問題"))?;
        let staged = fs::read(&path)?;
        assert_eq!(original, fs::read(dir.path().join("desktop.json"))?);
        let mut tool = observation(&thread, "sent");
        tool.run = pending.run.clone();
        store.append_observations([tool])?;
        drop(store);

        let mut reopened = Store::open(dir.path())?;
        let recovered = reopened.desktop.active()?;
        assert_eq!(recovered.title, pending.question.content);
        assert_eq!(recovered.messages.len(), 1);
        assert_eq!(recovered.messages[0].role, "user");
        assert_eq!(recovered.messages[0].content, pending.question.content);
        assert_eq!(reopened.desktop.observations[0].run, pending.run);
        assert!(!path.exists());

        fs::write(&path, staged)?;
        reopened.recover_reply()?;
        assert_eq!(reopened.desktop.active()?.messages.len(), 1);
        // 舊版只有最後一次執行的識別碼，升級後仍可沿用。
        reopened.update(|desktop| {
            desktop.threads[0].unanswered_runs.clear();
            desktop.threads[0].question_attempts.clear();
            Ok(())
        })?;
        assert_eq!(
            reopened.desktop.active()?.unanswered_runs(),
            std::slice::from_ref(&pending.run)
        );
        let interrupted = reopened.begin_reply(thread.clone(), question("繼續"))?;
        reopened.recover_reply()?;
        assert_eq!(
            reopened.desktop.active()?.unanswered_runs(),
            &[pending.run, interrupted.run.clone()]
        );
        assert_eq!(reopened.desktop.active()?.question_attempts(), &[interrupted.run]);
        let next = reopened.begin_reply(thread, question("再次接續"))?;
        let staged = fs::read(&path)?;
        reopened.finish_reply(next, "新回覆".into())?;
        drop(reopened);

        // 完整存檔已取代舊檔，但上次還沒移除提問小檔。
        fs::write(&path, staged)?;
        let completed = Store::open(dir.path())?;
        let messages = &completed.desktop.active()?.messages;
        assert_eq!(messages.len(), 4);
        assert_eq!(messages[1].content, "繼續");
        assert_eq!(messages[2].content, "再次接續");
        assert_eq!(messages[3].content, "新回覆");
        assert!(completed.desktop.active()?.unanswered_runs().is_empty());
        assert!(!path.exists());
        Ok(())
    }

    #[test]
    fn reply_instruction_survives_recovery_without_repeating_the_original_message() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let thread = store.desktop.current.clone();
        let mut pending = store.begin_reply(thread.clone(), Message {
            role: "user".into(), content: "原提問".into(),
        })?;
        pending.instruction = Some("請增加中文摘要".into());
        replace_snapshot(&store.dir,PENDING_REPLY,&pending)?.sync_all()?;
        let mut tool = observation(&thread,"prepared");
        tool.run = pending.run.clone();
        store.checkpoint_reply_tools(&[&tool])?;
        drop(store);

        let mut store = Store::open(dir.path())?;
        assert_eq!(store.desktop.active()?.resumable_run(),Some(pending.run.as_str()));
        assert_eq!(store.desktop.active()?.messages[1].content,"請增加中文摘要");
        assert_eq!(store.desktop.observations[0].run,pending.run);
        let resumed = store.begin_reply_resume(&thread,&pending.run)?.unwrap();
        let runs = [pending.run,resumed.run.clone()];
        store.finish_reply(resumed,"已完成".into())?;
        drop(store);
        let store = Store::open(dir.path())?;
        assert_eq!(store.desktop.active()?.messages.iter().map(|msg| msg.content.as_str()).collect::<Vec<_>>(),
                   ["原提問","請增加中文摘要","已完成"]);
        for index in 1..=3 {
            assert_eq!(store.desktop.active()?.question_runs(index),Some(runs.as_slice()));
        }
        Ok(())
    }

    #[test]
    fn reply_question_recovery_uses_the_saved_result_if_cleanup_was_interrupted() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let thread = store.desktop.current.clone();
        let pending = store.begin_reply(
            thread.clone(),
            Message { role: "user".into(), content: "整理報告".into() },
        )?;
        let question = AwaitingReplyQuestion {
            call_id: "format".into(), prompt: "選擇格式".into(), options: "PDF\nMarkdown".into(),
        };
        assert!(store.journal_reply_question(&pending.run, Some(question))?);
        let mut result = observation(&thread, "format");
        result.run.clone_from(&pending.run);
        result.name = "ask_user".into();
        result.arguments = "desktop {\"prompt\":\"選擇格式\",\"options\":\"PDF\\nMarkdown\"}".into();
        result.result = r#"{"answered":true,"answer":"PDF"}"#.into();
        store.append_observations([result])?;
        drop(store);

        let mut store = Store::open(dir.path())?;
        assert_eq!(store.desktop.active()?.resumable_run(), Some(pending.run.as_str()));
        let resumed = store.begin_reply_resume(&thread, &pending.run)?.unwrap();
        assert!(store.pending_reply_question(&resumed.run)?.is_none());
        assert_eq!(store.desktop.observations.len(), 1);
        assert!(store.desktop.observations[0].result.contains("PDF"));
        Ok(())
    }

    #[test]
    fn interrupted_resume_links_its_tool_checkpoint_to_the_same_question() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let thread = store.desktop.current.clone();
        let previous = store.begin_reply(thread.clone(), Message {
            role: "user".into(),
            content: "上個問題".into(),
        })?;
        store.recover_reply()?;
        let first = store.begin_reply(thread.clone(), Message {
            role: "user".into(),
            content: "原提問".into(),
        })?;
        store.recover_reply()?;

        let retry = store.begin_reply_resume(&thread, &first.run)?.unwrap();
        let mut tool = observation(&thread, "continued");
        tool.run = retry.run.clone();
        store.checkpoint_reply_tools(&[&tool])?;
        drop(store);

        let mut store = Store::open(dir.path())?;
        assert_eq!(store.desktop.active()?.messages.len(), 2);
        assert_eq!(store.desktop.active()?.unanswered_runs(), &[previous.run, first.run.clone(), retry.run.clone()]);
        assert_eq!(store.desktop.active()?.question_attempts(), &[first.run.clone(), retry.run.clone()]);
        assert_eq!(store.desktop.observations[0].run, retry.run);
        assert!(store.begin_reply_resume(&thread, &first.run)?.is_none());
        let final_reply = store.begin_reply_resume(&thread, &retry.run)?.unwrap();
        let staged = fs::read(dir.path().join(PENDING_REPLY))?;
        store.finish_reply(final_reply, "完成".into())?;
        drop(store);

        // 保存問答後、清理暫存檔前中斷，也只能留下同一組問答。
        fs::write(dir.path().join(PENDING_REPLY), staged)?;
        let store = Store::open(dir.path())?;
        let thread = store.desktop.active()?;
        assert_eq!(thread.messages.len(), 3);
        assert_eq!(thread.messages[0].content, "上個問題");
        assert_eq!(thread.messages[1].content, "原提問");
        assert_eq!(thread.messages[2].content, "完成");
        assert!(thread.resumable_run().is_none());
        assert!(thread.question_attempts().is_empty());
        assert_eq!(store.desktop.observations.len(), 1);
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
    fn reply_tool_checkpoint_uses_committed_results_and_merges_the_rest_once() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let thread = store.desktop.current.clone();
        let pending = store.begin_reply(
            thread.clone(),
            Message {
                role: "user".into(),
                content: "接續診斷".into(),
            },
        )?;
        let mut first = observation(&thread, "first");
        first.run.clone_from(&pending.run);
        let mut second = observation(&thread, "second");
        second.run.clone_from(&pending.run);
        let stale = observation(&thread, "stale");
        store.checkpoint_reply_tools(&[&first, &second, &stale])?;
        let pending_result = |mut row: Observation| {
            row.result = r#"{"error":"cli_result_not_recorded","execution_state":"outcome_unknown"}"#.into();
            row
        };
        let mut third = observation(&thread, "unconfirmed");
        third.run.clone_from(&pending.run);
        store.checkpoint_reply_dispatch(&[
            pending_result(first.clone()), pending_result(second.clone()),
            pending_result(third), pending_result(stale),
        ])?;
        first.result = "已正式保存".into();
        store.append_observations([first])?;
        drop(store);

        let store = Store::open(dir.path())?;
        assert_eq!(store.desktop.observations.len(), 3);
        assert_eq!(store.desktop.observations[0].result, "已正式保存");
        assert_eq!(store.desktop.observations[1].call, "second");
        assert_eq!(store.desktop.observations[2].call, "unconfirmed");
        assert_eq!(store.desktop.active()?.messages.len(), 1);
        assert!(!dir.path().join(REPLY_TOOL_PROGRESS).exists());
        assert!(!dir.path().join(REPLY_TOOL_DISPATCH).exists());
        Ok(())
    }

    #[test]
    fn read_only_observations_are_durable_and_append_rolls_back_on_write_failure() -> Result<()> {
        let temp = tempfile::tempdir()?;
        let mut store = Store::open(temp.path())?;
        seed_large_snapshot(&mut store)?;
        let thread = store.desktop.current.clone();
        store.append_observations([observation(&thread, "first")])?;
        store.append_observations([observation(&thread, "第二筆")])?;
        let id = store.desktop.observation_checkpoint.as_deref().unwrap();
        let path = temp.path().join(journal_name(id));
        let preserved = temp.path().join("preserved.json");
        fs::rename(&path, &preserved)?;
        fs::create_dir(&path)?;
        assert!(
            store
                .append_observations([observation(&thread, "rejected")])
                .is_err()
        );
        assert_eq!(store.desktop.observations.len(), 2);
        assert_eq!(store.desktop.observations[1].call, "第二筆");
        fs::remove_dir(&path)?;
        fs::rename(preserved, path)?;
        drop(store);
        let reopened = Store::open(temp.path())?;
        assert_eq!(reopened.snapshot_observations, 0);
        assert_eq!(reopened.desktop.observations[0].call, "first");
        assert_eq!(reopened.desktop.observations[1].result, "第二筆");
        Ok(())
    }

    #[test]
    fn legacy_checkpoints_keep_history_and_ignore_a_retired_journal_after_restart() -> Result<()> {
        let temp = tempfile::tempdir()?;
        let base = temp.path().join("desktop.json");
        fs::write(
            &base,
            include_bytes!("../tests/fixtures/legacy/desktop.json"),
        )?;
        let mut store = Store::open(temp.path())?;
        let thread = store.desktop.current.clone();
        let legacy_count = store.desktop.observations.len();
        assert!(store.desktop.observation_checkpoint.is_none());
        let mut first = observation(&thread, "first");
        first.result = "a".repeat(MIN_JOURNAL_SNAPSHOT as usize);
        store.append_observations([first])?;
        assert_eq!(store.snapshot_observations, legacy_count + 1);
        store.append_observations([observation(&thread, "second")])?;

        let old_id = store.desktop.observation_checkpoint.as_deref().unwrap();
        let retired = temp.path().join(journal_name(old_id));
        let old_bytes = fs::read(&retired)?;
        let pending = store.begin_reply(
            thread,
            Message {
                role: "user".into(),
                content: "查系統資訊".into(),
            },
        )?;
        store.finish_reply(pending, "完成".into())?;
        assert!(!retired.exists());
        let snapshot: Desktop = load(&base)?;
        assert_eq!(snapshot.observations.len(), legacy_count + 2);
        assert_eq!(snapshot.active()?.messages.last().unwrap().content, "完成");
        // 模擬完整存檔已可讀，但遺留檔尚未清除。
        fs::write(&retired, old_bytes)?;
        drop(store);
        let reopened = Store::open(temp.path())?;
        assert_eq!(reopened.desktop.observations.len(), legacy_count + 2);
        assert_eq!(reopened.desktop.observations[0].run, "old-run");
        assert_eq!(reopened.desktop.observations[legacy_count].call, "first");
        assert_eq!(
            reopened.desktop.observations[legacy_count + 1].call,
            "second"
        );
        assert!(!retired.exists());
        Ok(())
    }

    #[test]
    fn journal_limit_and_thread_deletion() -> Result<()> {
        let temp = tempfile::tempdir()?;
        let mut store = Store::open(temp.path())?;
        let thread = store.desktop.current.clone();
        store.append_observations([observation(&thread, "small")])?;
        assert_eq!(store.snapshot_observations, 1);
        seed_large_snapshot(&mut store)?;
        let mut large = observation(&thread, "large");
        large.result = "a".repeat(MAX_JOURNAL_TEXT);
        store.append_observations([large])?;
        assert_eq!(store.snapshot_observations, 2);
        store.append_observations([observation(&thread, "刪除此工具紀錄")])?;
        let id = store.desktop.observation_checkpoint.as_deref().unwrap();
        let pending = temp.path().join(journal_name(id));
        assert!(pending.exists());
        store.update(|desktop| {
            desktop.delete_thread(&thread);
            Ok(())
        })?;
        assert!(!pending.exists());
        drop(store);
        let reopened = Store::open(temp.path())?;
        assert!(reopened.desktop.observations.is_empty());
        assert_ne!(reopened.desktop.current, thread);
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
            duration_ms: None,
            recorded_at_ms: Some(7),
            guest_outcome: Some(GuestOutcome::Unconfirmed),
            not_dispatched: false,
        }])?;
        fs::rename(&path, &preserved)?;
        fs::create_dir(&path)?;
        assert!(
            store
                .confirm_last_observation("客體尚未收到請求".into(), true, None)
                .is_err()
        );
        assert!(
            store
                .confirm_last_observation("已回覆".into(), false, Some(12))
                .is_err()
        );
        assert_eq!(store.desktop.observations[0].result, "結果未知");
        assert_eq!(store.desktop.observations[0].duration_ms, None);
        assert_eq!(store.desktop.observations[0].recorded_at_ms(), Some(7));
        assert!(!store.desktop.observations[0].not_dispatched);
        assert!(store.desktop.observations[0].guest_outcome == Some(GuestOutcome::Unconfirmed));
        fs::remove_dir(&path)?;
        fs::rename(preserved, &path)?;
        drop(store);
        let mut reopened = Store::open(temp.path())?;
        assert_eq!(reopened.desktop.observations[0].result, "結果未知");
        assert!(reopened.desktop.observations[0].guest_outcome == Some(GuestOutcome::Unconfirmed));
        assert_eq!(reopened.desktop.observations[0].recorded_at_ms(), Some(7));
        reopened.confirm_last_observation("已回覆".into(), false, Some(12))?;
        let recorded = reopened.desktop.observations[0].recorded_at_ms().unwrap();
        assert!(recorded > 7);
        drop(reopened);
        assert_eq!(Store::open(temp.path())?.desktop.observations[0].recorded_at_ms(), Some(recorded));
        Ok(())
    }
}
