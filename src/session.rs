use crate::{
    agent::{Agent, Tool, kernel_tools},
    apps,
    models::auth::{Api, granted, open_url},
    fault,
    plans::{Product as PlanProduct, Reading as PlanReading, report::PlanCommand},
    process,
    models::prompt_usage::ReplyUsage,
    models::responses::Model,
    status_code,
    store::{AttemptEnd, AttemptState, ConversationAppearance, HomeMode, Message, PendingReply, ReadEdit, ReadUpdate, Store},
    valid_language,
    device::voice::Microphone,
    wire::{
        APP_DOCK, APP_IMPORT, CONVERSATION_EDIT, CONVERSATION_EXPORT, Frame, HOME_APPEARANCE,
        GLOBAL_MEMORY, HOME_PLAYBACK, Input, MEMORY_PANEL, NOTIFICATIONS, PLAN_BATCH_PROGRESS, PLAN_BUDGET, PLAN_COMPARE,
        PLAN_EVIDENCE, PLAN_ORIGIN, PLAN_QUESTION, PLAN_REPORT, PLAN_RETRY, REPLY_INSTRUCTION,
        PROMPT_USAGE, REPLY_PREVIEW, REPLY_RESUME, ReplyInstruction, TOOL_LOG, Wire,
    },
};
use anyhow::{Context, Result, ensure};
use serde_json::Value;
use std::{
    fmt::Write as _,
    fs::File,
    io::{self, Read},
    path::PathBuf,
    process::Command,
    sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
        mpsc::Sender,
    },
    time::{Duration, Instant},
};

#[cfg(target_os = "linux")]
mod apple_tools;
mod quick_launch;
mod model_menu;
#[cfg(target_os = "linux")]
pub mod images;
mod tool_log;
mod conversation_export;
mod conversation_history;
mod thread_read;
pub(crate) mod context_compaction;
pub(crate) use conversation_export::default_data_directory;
pub(crate) mod conversation_search;
mod reply_status;
mod reply_history;
mod reply_follow;
mod reply_file;
pub use reply_file::ReplyFile;
pub(crate) mod notifications;
pub use conversation_export::cli as export_conversation_cli;
pub use conversation_export::context_cli as conversation_context_cli;
pub use conversation_history::cli as conversation_history_cli;
pub use thread_read::cli as conversation_read_state_cli;
pub use conversation_search::cli as conversation_search_cli;
pub use conversation_search::valid_id as valid_conversation_id;
pub use conversation_search::message_reference as conversation_message_reference;
pub use reply_status::cli as reply_status_cli;
pub use reply_history::cli as reply_history_cli;
pub use reply_follow::{ReplySchema, accepted_with_output as follow_reply_output, accepted as follow_accepted_reply, accepted_with_schema as follow_structured_reply, cli as reply_follow_cli};
#[cfg(target_os = "linux")]
pub use crate::store::followups::list_cli as reply_followup_list_cli;
pub use tool_log::cli as tool_log_cli;
pub use notifications::cli as notifications_cli;

struct PlanWorker {
    id: String,
    generation: u32,
    stop: Arc<AtomicBool>,
    result: std::sync::mpsc::Receiver<PlanWorkerEvent>,
}
enum PlanWorkerEvent {
    Sample(usize, PlanReading),
    Finished(Result<Option<PlanProduct>>, ReplyUsage),
}
type SampleReporter<'a> = dyn FnMut(usize, PlanReading) -> Result<()> + 'a;
impl Drop for PlanWorker {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Release);
    }
}
struct PlanGuestRead {
    id: String,
    generation: u32,
    command: String,
    path: String,
    until: Instant,
}
struct CatalogRequest {
    serial: u32,
    category: usize,
    offset: usize,
    visible: usize,
    search: apps::catalog::Search,
    show_system_tools: bool,
}

impl CatalogRequest {
    const INSTALLED: usize = 7;

    fn parse(value: &str) -> Option<Self> {
        let mut args = value.splitn(6, '\t');
        let serial = args.next()?.parse().ok().filter(|serial| *serial != 0)?;
        let category = args.next()?.parse().ok().filter(|category| *category <= Self::INSTALLED)?;
        let offset = args.next()?.parse().ok()?;
        let visible = args.next()?.parse().ok().filter(|n| (1..=apps::CATALOG_WINDOW).contains(n))?;
        let search = apps::catalog::Search::new(args.next().unwrap_or_default())?;
        let show_system_tools = match args.next() {
            None => false,
            Some("system") if category == Self::INSTALLED => true,
            _ => return None,
        };
        Some(Self { serial, category, offset, visible, search, show_system_tools })
    }

    fn system_tool(app: &apps::Package) -> bool {
        let m = &app.manifest;
        // 表單、動態檢視與系統面板也是使用者介面。分類本身不足以判定匯入套件。
        if m.view.is_none() && app.rendered_view.is_none() && m.fields.is_empty() && m.actions.is_empty() {
            return true;
        }
        app.native.is_none() && app.rendered_view.is_none()
            && m.category() == apps::Category::Development
            && (crate::agent::local_tools::APPS.contains(&m.id.as_str())
                || matches!(m.id.as_str(), crate::data::codec::ID | crate::data::json_tools::ID | crate::data::table_tools::ID))
    }
}

const TEMP_LIFETIME: Duration = Duration::from_secs(30 * 60);

fn memory_command(query: &str) -> Option<(&str, &str)> {
    let (command, arguments) = query.split_once(' ').unwrap_or((query, ""));
    matches!(command, "/remember" | "/forget").then_some((command, arguments))
}

struct TemporaryChat {
    until: Instant,
    elapsed_limit: Duration,
    messages: std::sync::Arc<std::sync::Mutex<Vec<Message>>>,
    _lifetime: std::sync::mpsc::Sender<()>,
}
// Linux 的開機計時包含平板休眠，系統校時也不會延長保留期限。
pub(crate) fn retention_clock() -> Duration {
    #[cfg(target_os = "linux")]
    {
        let mut ts = libc::timespec {
            tv_sec: 0,
            tv_nsec: 0,
        };
        if unsafe { libc::clock_gettime(libc::CLOCK_BOOTTIME, &mut ts) } == 0 {
            return Duration::new(ts.tv_sec as u64, ts.tv_nsec as u32);
        }
    }
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap_or_default()
}

#[cfg(any(target_os = "linux", test))]
pub(crate) fn valid_desktop_request_deadline(value: &str) -> bool {
    let now = retention_clock().as_millis();
    value.parse::<u128>().is_ok_and(|end| end > now && end - now <= 2500)
}
impl TemporaryChat {
    fn new(lifetime: Duration) -> Result<Self> {
        let until = Instant::now() + lifetime;
        let elapsed_limit = retention_clock() + lifetime;
        let messages = std::sync::Arc::new(std::sync::Mutex::new(Vec::<Message>::new()));
        let held = messages.clone();
        let (stop, shutdown) = std::sync::mpsc::channel();
        // 即使桌面模式的對話正在等模型，臨時訊息仍會自行釋放。
        std::thread::Builder::new()
            .name("temporary-chat".into())
            .spawn(move || {
                loop {
                    let left = until
                        .saturating_duration_since(Instant::now())
                        .min(elapsed_limit.saturating_sub(retention_clock()));
                    if left.is_zero()
                        || !matches!(
                            shutdown.recv_timeout(left.min(Duration::from_secs(1))),
                            Err(std::sync::mpsc::RecvTimeoutError::Timeout)
                        )
                    {
                        break;
                    }
                }
                held.lock().unwrap_or_else(|e| e.into_inner()).clear();
            })?;
        Ok(Self {
            until,
            elapsed_limit,
            messages,
            _lifetime: stop,
        })
    }
    fn remaining(&self, now: Instant) -> Duration {
        self.until
            .saturating_duration_since(now)
            .min(self.elapsed_limit.saturating_sub(retention_clock()))
    }
}
struct BranchReceipt {
    id: String,
    #[cfg(any(target_os = "linux", test))]
    message: usize,
    durable: bool,
}

pub struct Session {
    plan_worker: Option<PlanWorker>,
    plan_guest_read: Option<PlanGuestRead>,
    #[cfg(target_os = "linux")]
    plan_report: Option<u32>,
    #[cfg(target_os = "linux")]
    conversation_report: Option<u32>,
    #[cfg(target_os = "linux")]
    memory_report: Option<u32>,
    #[cfg(target_os = "linux")]
    tool_report: Option<(u32, char)>,
    plan_cursor: usize,
    plan_selected: String,
    plan_page: usize,
    pub store: Store,
    thread_page: usize,
    thread_rows: usize,
    conversation_revision: u32,
    conversation_messages: Vec<usize>,
    conversation_bounds: Option<conversation_history::Bounds>,
    pub api: Api,
    wire: Wire,
    mic: Box<dyn Microphone>,
    pub provider: Option<(String, Box<dyn Model>)>,
    native_provider: bool,
    notifications_open: bool,
    reply_notices: bool,
    #[cfg(any(target_os = "linux", test))]
    followups_enabled: bool,
    provider_model: String,
    provider_kind: Option<crate::models::provider::Kind>,
    provider_revision: Option<[u8;32]>,
    pub observer: Option<Sender<Frame>>,
    device: Value,
    kernel: Vec<Tool>,
    kernel_catalog_received: bool,
    app: String,
    app_generation: u64,
    game_reply: Option<(u64, String, std::sync::mpsc::Receiver<Option<i16>>)>,
    dock_snapshot: String,
    aquariums: Option<u8>,
    page: usize,
    catalog_request: Option<CatalogRequest>,
    record_until: Option<Instant>,
    simple_recording: bool,
    temporary: Option<TemporaryChat>,
    meter_at: Instant,
}
fn valid_title(value: &str) -> bool {
    !value.is_empty() && value.len() <= 128 && !value.chars().any(char::is_control)
}

impl Session {
    pub fn new(store: Store, api: Api, wire: Wire, mic: Box<dyn Microphone>) -> Self {
        #[cfg(any(target_os = "linux", test))]
        let wire = {
            let mut wire = wire;
            wire.bind_followups(store.followup_directory());
            wire
        };
        Self {
            plan_worker: None,
            plan_guest_read: None,
            #[cfg(target_os = "linux")]
            plan_report: None,
            #[cfg(target_os = "linux")]
            conversation_report: None,
            #[cfg(target_os = "linux")]
            memory_report: None,
            #[cfg(target_os = "linux")]
            tool_report: None,
            plan_cursor: 0,
            plan_selected: String::new(),
            plan_page: 0,
            store,
            thread_page: 0,
            thread_rows: 10,
            conversation_revision: 0,
            conversation_messages: Vec::new(),
            conversation_bounds: None,
            api,
            wire,
            mic,
            provider: None,
            native_provider: false,
            notifications_open: false,
            reply_notices: false,
            #[cfg(any(target_os = "linux", test))]
            followups_enabled: false,
            provider_model: String::new(),
            provider_kind: None,
            provider_revision: None,
            observer: None,
            device: Value::Null,
            kernel: vec![],
            kernel_catalog_received: false,
            app: String::new(),
            app_generation: 0,
            game_reply: None,
            dock_snapshot: String::new(),
            aquariums: None,
            page: 0,
            catalog_request: None,
            record_until: None,
            simple_recording: false,
            temporary: None,
            meter_at: Instant::now(),
        }
    }
    pub fn load_linux_provider(&mut self) -> Result<()> {
        self.native_provider = true;
        self.apply_provider(crate::models::provider::ProviderManager::current()?)
    }
    fn apply_provider(&mut self, manager: crate::models::provider::ProviderManager) -> Result<()> {
        let revision = manager.revision();
        if let Some(active) = manager.connect(self.api.client.clone())? {
            self.provider = Some((active.host, active.backend));
            self.provider_model = active.model;
            self.provider_kind = Some(active.kind);
        } else {
            self.provider = None;
            self.provider_kind = None;
            self.provider_model.clear();
        }
        self.provider_revision = Some(revision);
        Ok(())
    }
    // 桌面、App 和遠端都在新回合開始時核對。同一回合的工具結果不跨供應商傳遞。
    fn refresh_provider(&mut self) -> Result<()> {
        let Some(revision) = self.provider_revision else {return Ok(())};
        let manager = crate::models::provider::ProviderManager::current()?;
        if manager.revision() != revision {
            self.apply_provider(manager)?;
            self.publish_chat_model()?;
        }
        Ok(())
    }
    fn remove_conversation(&mut self, v: &str) -> Result<()> {
        let previous = self.store.desktop.current.clone();
        let existed = self.native_provider && self.store.desktop.threads.iter().any(|t| t.id == v);
        #[cfg(target_os = "linux")]
        let generated = self.store.desktop.threads.iter().find(|thread| thread.id == v)
            .map(|thread| images::cleanup::owned(&thread.messages, self.store.followup_directory()))
            .unwrap_or_default();
        self.store.update(|d| {
            d.delete_thread(v);
            Ok(())
        })?;
        #[cfg(target_os = "linux")]
        if let Err(error) = images::cleanup::remove(generated, self.store.followup_directory(), &self.store.desktop.threads) {
            eprintln!("對話已刪除，但圖片清理未完成。{error}");
        }
        if existed {
            self.wire.send(CONVERSATION_EDIT, &format!("draft-deleted\t{v}"))?;
        }
        if previous != self.store.desktop.current {
            self.open_thread()?;
            self.wire.send(b'K', "navigation")?;
        }
        self.threads()?;
        Ok(())
    }

    fn threads(&mut self) -> Result<()> {
        let pages = self.store.desktop.threads.iter().filter(|thread| !thread.archived)
            .count().div_ceil(self.thread_rows);
        self.thread_page = self.thread_page.min(pages.saturating_sub(1));
        self.wire.send(b'T', "")?;
        self.wire.send(
            b'<',
            &format!(
                "{}{}",
                u8::from(self.thread_page > 0),
                u8::from(self.thread_page + 1 < pages)
            ),
        )?;
        let mut pinned = String::from("pins");
        let mut automatic = String::from("auto-context");
        for t in self.store.desktop.sidebar_threads()
            .skip(self.thread_page * self.thread_rows)
            .take(self.thread_rows)
        {
            let title = conversation_search::display(&t.title, 128);
            self.wire.send(b'I', &format!("{}\t{title}", t.id))?;
            if self.native_provider {
                self.wire.send(CONVERSATION_EDIT, &format!("read-state\t{}\t{}", t.id, thread_read::fields(t.read_state())))?;
            }
            if t.auto_compact {
                automatic.push('\t');
                automatic.push_str(&t.id);
            }
            if t.pinned {
                pinned.push('\t');
                pinned.push_str(&t.id);
            }
        }
        if self.native_provider {
            self.wire.send(CONVERSATION_EDIT, &automatic)?;
        }
        if pinned != "pins" {
            self.wire.send(CONVERSATION_EDIT, &pinned)?;
        }
        Ok(())
    }
    fn edit_thread(&mut self, request: &str) -> Result<()> {
        if let Some(input) = request.strip_prefix("seen-reply\t") {
            return self.acknowledge_reply_read(input);
        }
        if let Some(input) = request.strip_prefix("open-unread\t") {
            return self.open_unread_thread(input);
        }
        if let Some(id) = request.strip_prefix("fork-draft-saved\t") {
            if self.native_provider && self.store.desktop.current == id && self.store.desktop.active()?.fork_draft.is_some() {
                self.store.update(|desktop| {
                    if let Some(thread) = desktop.threads.iter_mut().find(|thread| thread.id == id) {
                        thread.fork_draft = None;
                    }
                    Ok(())
                })?;
            }
            return Ok(());
        }
        let mut fields = request.splitn(4, '\t');
        let (Some(nonce), Some(id), Some(action), Some(value)) =
            (fields.next(), fields.next(), fields.next(), fields.next()) else { return Ok(()); };
        let Ok(nonce @ 1..) = nonce.parse::<u32>() else { return Ok(()); };
        let value = value.trim();
        if let Some(edit) = action.strip_prefix("mark-").and_then(ReadEdit::parse) {
            let status = if let Ok(revision) = value.parse::<u32>() {
                match self.mark_thread_read(id, revision, edit) {
                    Ok(ReadUpdate::Saved(_)) => "ok",
                    Ok(ReadUpdate::Conflict(_)) => "chat_read_conflict",
                    Ok(ReadUpdate::Missing) => "missing",
                    Err(_) => "error",
                }
            } else { "invalid" };
            return self.wire.send(CONVERSATION_EDIT, &format!("done\t{nonce}\t{status}"));
        }
        if matches!(action, "branch" | "edit-branch" | "branch-latest" | "origin") {
            let status = self.branch_command(id, action, value)?;
            return self.wire.send(CONVERSATION_EDIT, &format!("done\t{nonce}\t{status}"));
        }
        if action == "archive" && value.is_empty() {
            let status = self.set_thread_archived(id, true)?;
            return self.wire.send(CONVERSATION_EDIT, &format!("done\t{nonce}\t{status}"));
        }
        if action == "auto-context" && matches!(value, "0" | "1") {
            let status = match self.set_auto_context(id, value == "1") {
                Ok(()) => "ok",
                Err(error) => status_code(&error),
            };
            return self.wire.send(CONVERSATION_EDIT, &format!("done\t{nonce}\t{status}"));
        }
        if value.is_empty() && matches!(action, "compact" | "reset-context") {
            let complete = |wire: &mut Wire, status: &str| {
                wire.send(CONVERSATION_EDIT, &format!("done\t{nonce}\t{status}"))
            };
            if action == "reset-context" {
                return match self.reset_compaction(id) {
                    Ok(()) => {
                        complete(&mut self.wire, "ok")?;
                        self.wire.send(b'S', "context_compact_reset")
                    }
                    Err(error) => complete(&mut self.wire, status_code(&error)),
                };
            }
            return match self.prepare_compaction(id) {
                Ok(source) => {
                    complete(&mut self.wire, "ok")?;
                    self.compact_conversation(id, source)
                }
                Err(error) => complete(&mut self.wire, status_code(&error)),
            };
        }
        let status = if !conversation_search::valid_id(id) {
            "missing"
        } else if let Some(index) = self.store.desktop.threads.iter().position(|t| t.id == id && !t.archived) {
            let thread = &self.store.desktop.threads[index];
            let changed = match action {
                "rename" if valid_title(value) =>
                    Some(thread.title != value),
                "pin" if matches!(value, "0" | "1") => Some(thread.pinned != (value == "1")),
                _ => None,
            };
            match changed {
                None => "invalid",
                Some(false) => "ok",
                Some(true) => {
                    let change = self.store.update(|desktop| {
                        let thread = &mut desktop.threads[index];
                        if action == "pin" { thread.pinned = value == "1"; }
                        else { thread.title = value.into(); }
                        Ok(())
                    });
                    if change.is_err() {
                        "error"
                    } else {
                        if action == "pin" {
                            self.thread_page = self.store.desktop.sidebar_threads()
                                .position(|thread| thread.id == id).unwrap_or_default() / self.thread_rows;
                        }
                        "ok"
                    }
                }
            }
        } else {
            "missing"
        };
        if status == "ok" { self.threads()?; }
        self.wire.send(CONVERSATION_EDIT, &format!("done\t{nonce}\t{status}"))
    }

    fn set_thread_archived(&mut self, id: &str, archived: bool) -> Result<&'static str> {
        if !conversation_search::valid_id(id) {
            return Ok("missing");
        }
        if self.record_until.is_some() {
            return Ok("busy");
        }
        let switched = archived && self.store.desktop.current == id;
        match self.store.set_thread_archived(id, archived) {
            Ok(false) => return Ok("missing"),
            Err(_) => return Ok("error"),
            Ok(true) => {}
        }
        if switched {
            self.thread_page = self.store.desktop.sidebar_threads()
                .position(|thread| thread.id == self.store.desktop.current).unwrap_or_default() / self.thread_rows;
            self.open_thread()?;
        }
        self.threads()?;
        Ok("ok")
    }
    fn open_thread(&mut self) -> Result<()> {
        self.open_history_page(conversation_history::Position::Latest)
    }

    fn branch_command(&mut self, id: &str, action: &str, value: &str) -> Result<&'static str> {
        let selected = matches!(action, "branch" | "edit-branch");
        let (revision, message) = if selected && let Some((revision, message)) = value.split_once(':') {
            (revision, message.parse::<usize>().ok())
        } else {
            (value, None)
        };
        if !self.native_provider || self.record_until.is_some()
            || !conversation_search::valid_id(id) || self.store.desktop.current != id
            || self.conversation_revision == 0 || revision.parse() != Ok(self.conversation_revision)
        {
            return Ok("stale");
        }
        if action == "origin" {
            let Some(origin) = self.store.desktop.active()?.origin.clone() else { return Ok("missing"); };
            if origin.thread_id == id || !conversation_search::valid_id(&origin.thread_id) {
                return Ok("missing");
            }
            let Some(source) = self.store.desktop.threads.iter().find(|thread| {
                thread.id == origin.thread_id && origin.message_index.checked_sub(1)
                    .and_then(|index| thread.messages.get(index)).is_some_and(Message::visible)
            }) else { return Ok("missing"); };
            if source.archived { return Ok("archived"); }
            self.open_conversation_hit(&format!("{}\t{}",origin.thread_id,origin.message_index), true)?;
            return Ok("ok");
        }
        if selected && !message.is_some_and(|message| self.conversation_messages.contains(&message)) {
            return Ok("stale");
        }
        match self.create_branch(id, message, None, true, action == "edit-branch") {
            Ok(receipt) => {
                self.refresh_branch(Some(&receipt.id))?;
                Ok(if receipt.durable { "ok" } else { "error" })
            }
            Err("missing-message") => Ok("missing"),
            Err(status) => Ok(status),
        }
    }

    fn create_branch(
        &mut self,
        id: &str,
        message: Option<usize>,
        name: Option<&str>,
        open: bool,
        edit_prompt: bool,
    ) -> Result<BranchReceipt, &'static str> {
        if self.record_until.is_some() || (open && self.temporary.is_some()) {
            return Err("busy");
        }
        let thread = self.store.desktop.threads.iter().find(|thread| thread.id == id)
            .ok_or("missing")?;
        if thread.archived {
            return Err("archived");
        }
        let message = match message {
            Some(index) if index.checked_sub(1).and_then(|i| thread.messages.get(i))
                .is_some_and(Message::visible) => index,
            Some(_) => return Err("missing-message"),
            None => thread.messages.iter().rposition(Message::visible).ok_or("missing-message")? + 1,
        };
        let title = match name.map(str::trim) {
            Some(name) if !name.is_empty() && name.len() <= 128 && !name.chars().any(char::is_control) => name.into(),
            Some(_) => return Err("invalid"),
            None => self.branch_title(&thread.title),
        };
        let draft_branch = if edit_prompt {
            let question = &thread.messages[message-1];
            if question.role != "user" { return Err("missing-message"); }
            if !crate::wire::valid_reply_instruction(&question.content) { return Err("chat_branch_edit_unavailable"); }
            let mut branch = thread.fork(crate::store::Desktop::new_thread_id(), message, title.clone(), true)
                .map_err(|_| "error")?;
            branch.fork_draft = Some(question.content.clone());
            Some(branch)
        } else { None };
        let index = self.store.desktop.threads.len();
        let durable = self.store.update(|desktop| {
            if let Some(branch) = draft_branch {
                desktop.current.clone_from(&branch.id);
                desktop.threads.push(branch);
            } else {
                desktop.branch_thread(id, message, title, open)?;
            }
            if open { desktop.set_home_mode(HomeMode::Agent); }
            Ok(())
        }).is_ok();
        // 若替換存檔已提交但同步失敗，仍可用實際建立的識別碼核對。
        let branch = self.store.desktop.threads.get(index).ok_or("error")?;
        Ok(BranchReceipt {
            id: branch.id.clone(),
            #[cfg(any(target_os = "linux", test))]
            message,
            durable,
        })
    }

    fn branch_title(&self, source: &str) -> String {
        let prefix = match self.store.desktop.language.as_str() {
            "zh-TW" => "分支",
            "ja" => "分岐",
            "ko" => "분기",
            _ => "Branch",
        };
        let source = source.trim();
        if source.is_empty() { return prefix.into(); }
        let separator = " · ";
        format!("{prefix}{separator}{}", conversation_search::display(source, 128-prefix.len()-separator.len()))
    }

    fn refresh_branch(&mut self, opened: Option<&str>) -> Result<()> {
        if let Some(id) = opened {
            self.thread_page = self.store.desktop.sidebar_threads()
                .position(|thread| thread.id == id).unwrap_or_default() / self.thread_rows;
            self.wire.send(b'@',HomeMode::Agent.wire())?;
            self.open_thread()?;
        }
        self.threads()
    }

    fn open_history_page(&mut self, position: conversation_history::Position) -> Result<()> {
        let t = self.store.desktop.active()?;
        let page = conversation_history::page(&t.messages, position, conversation_history::PAGE_SIZE);
        let bounds = conversation_history::bounds(&t.messages, &page);
        self.conversation_bounds = bounds;
        self.wire.send(b'C', &t.id)?;
        self.conversation_messages.clear();
        for item in page {
            let msg = item.message;
            self.wire.send_text(
                if msg.role == "user" { b'u' } else { b'a' },
                0x1e,
                &msg.content,
            )?;
            self.conversation_messages.push(item.index);
        }
        if self.native_provider {
            use std::fmt::Write as _;
            self.wire.send(CONVERSATION_EDIT, &format!("read-state\t{}\t{}", t.id, thread_read::fields(t.read_state())))?;
            self.conversation_revision = self.conversation_revision.wrapping_add(1).max(1);
            let mut page = format!("branch-page\t{}\t{}\t{}",t.id,self.conversation_revision,u8::from(t.origin.is_some()));
            for index in &self.conversation_messages { write!(page, "\t{index}")?; }
            self.wire.send(CONVERSATION_EDIT, &page)?;
            let mut times = format!("time-page\t{}\t{}", t.id, self.conversation_revision);
            for &index in &self.conversation_messages {
                write!(times, "\t{}", t.message_time_ms(index).unwrap_or_default())?;
            }
            self.wire.send(CONVERSATION_EDIT, &times)?;
            let traced: String = self.conversation_messages.iter()
                .map(|index| if t.question_runs(*index).is_some() { '1' } else { '0' })
                .collect();
            if traced.contains('1') {
                self.wire.send(CONVERSATION_EDIT, &format!(
                    "trace-page\t{}\t{}\t{traced}", t.id, self.conversation_revision
                ))?;
            }
            #[cfg(target_os = "linux")]
            for &index in &self.conversation_messages {
                images::preview(&mut self.wire, self.store.followup_directory(), &t.id, self.conversation_revision, index, &t.messages[index-1])?;
            }
            if let Some(files) = tool_log::file_summary(&self.store.desktop, t, &self.conversation_messages, self.conversation_revision) {
                self.wire.send(CONVERSATION_EDIT, &files)?;
            }
            if let Some(b) = bounds.filter(|b| b.older || b.newer) {
                self.wire.send(CONVERSATION_EDIT, &format!(
                    "history-page\t{}\t{}\t{}\t{}\t{}",
                    t.id, self.conversation_revision, u8::from(b.older), u8::from(b.newer),
                    u8::from(matches!(position, conversation_history::Position::After(_))),
                ))?;
            }
            if !bounds.is_some_and(|page| page.newer)
                && let Some(draft) = t.fork_draft.as_deref().filter(|text| crate::wire::valid_reply_instruction(text))
            {
                self.wire.send(CONVERSATION_EDIT, &format!("fork-draft\t{}\t{draft}", t.id))?;
            }
        }
        if let Some(b) = bounds.filter(|b| b.newer) {
            self.wire.send(REPLY_RESUME, "")?;
            self.wire.send(crate::wire::APP_LAUNCHER, &format!("chat-history\t{}\t{}", b.last, t.messages.len()))?;
        } else {
            self.publish_reply_resume()?;
            let t = self.store.desktop.active()?;
            let run = t.resumable_run().or_else(|| t.parked_reply_run());
            if let Some((run, preview)) = run.zip(t.incomplete_reply()) {
                self.wire.send(REPLY_PREVIEW, &format!(
                    "{run}\t{}\t{}", u8::from(preview.truncated), preview.text
                ))?;
            }
        }
        #[cfg(any(target_os = "linux", test))]
        self.publish_followups(true)?;
        Ok(())
    }

    fn history_command(&mut self, request: &str) -> Result<()> {
        let Some((id, rest)) = request.split_once('\t') else { return Ok(()); };
        let Some((revision, direction)) = rest.split_once('\t') else { return Ok(()); };
        let Ok(revision @ 1..) = revision.parse::<u32>() else { return Ok(()); };
        if !conversation_search::valid_id(id) { return Ok(()); }
        if self.native_provider && self.record_until.is_none() && self.store.desktop.home_mode() == HomeMode::Agent
            && self.store.desktop.current == id && self.conversation_revision == revision
            && let Some(position) = self.conversation_bounds.and_then(|b| conversation_history::next_position(b, direction))
        {
            return self.open_history_page(position);
        }
        self.wire.send(CONVERSATION_EDIT, &format!("history-rejected\t{id}\t{revision}"))
    }

    fn open_conversation_hit(&mut self, request: &str, preserve_draft: bool) -> Result<()> {
        let Some((id, message)) = request.split_once('\t') else { return Ok(()); };
        let Ok(message) = message.parse::<usize>() else { return Ok(()); };
        if conversation_search::valid_id(id) && self.open_saved_conversation(id, message, preserve_draft)? != "s" {
            return self.wire.send(b'S', "chat_search_missing");
        }
        Ok(())
    }

    fn open_saved_conversation(&mut self, id: &str, message: usize, preserve_draft: bool) -> Result<&'static str> {
        let Some(thread) = self.store.desktop.threads.iter().find(|thread| thread.id == id) else { return Ok("t"); };
        if thread.archived { return Ok("a"); }
        if message != 0 && !thread.messages.get(message-1).is_some_and(Message::visible) {
            return Ok("m");
        }
        let position = self.store.desktop.sidebar_threads().position(|thread| thread.id == id)
            .context("對話不在一般清單")?;
        let switched = self.store.desktop.current != id;
        self.cancel_recording()?;
        if self.store.desktop.home_mode() != HomeMode::Agent {
            self.store.update(|desktop| {
                desktop.set_home_mode(HomeMode::Agent);
                desktop.current = id.into();
                Ok(())
            })?;
        } else if switched {
            self.store.select_thread(id)?;
        }
        self.wire.send(b'@', HomeMode::Agent.wire())?;
        self.thread_page = position / self.thread_rows;
        if message == 0 {
            self.open_thread()?;
        } else {
            self.open_history_page(conversation_history::Position::Through(message))?;
        }
        self.threads()?;
        if switched && !preserve_draft { self.wire.send(b'K', "navigation")?; }
        Ok("s")
    }
    fn publish_reply_resume(&mut self) -> Result<()> {
        let thread = self.store.desktop.active()?;
        let payload = thread
            .resumable_run()
            .map(|run| format!("{}\t{run}", thread.id))
            .or_else(|| thread.parked_reply_run().map(|run| format!("{}\t{run}\tparked", thread.id)))
            .unwrap_or_default();
        self.wire.send(REPLY_RESUME, &payload)?;
        if self.native_provider
            && let Some(run) = thread.resumable_run()
            && let Some(attempt) = thread.reply_attempts.iter().rev().find(|attempt| attempt.run_id == run)
        {
            self.wire.send(CONVERSATION_EDIT, &format!(
                "reply-outcome\t{}\t{run}\t{}", thread.id, attempt.end.state.token()
            ))?;
        }
        Ok(())
    }
    fn publish_harness_mode(&mut self) -> Result<()> {
        let mode = if crate::models::provider::free_hand() { "free-hand" } else { "standard" };
        self.wire.send(CONVERSATION_EDIT, &format!("desktop-harness\t{mode}"))
    }

    fn publish_chat_model(&mut self) -> Result<()> {
        self.wire.send(b'm', &self.provider_model)?;
        let mut levels = String::from("desktop-efforts");
        if let Some((_, model)) = &self.provider {
            for level in ["none", "on", "low", "medium", "high", "xhigh"] {
                if model.supports_effort(level) {
                    levels.push('\t');
                    levels.push_str(level);
                }
            }
        }
        self.wire.send(CONVERSATION_EDIT, &levels)?;
        if self.native_provider {
            self.publish_harness_mode()?;
            let kind = self.provider_kind.map(|k| k.id()).unwrap_or("");
            self.wire.send(CONVERSATION_EDIT, &format!("desktop-provider\t{kind}"))?;
        }
        self.publish_installed_models()
    }

    fn refresh(&mut self) -> Result<()> {
        let id = &self.store.identity;
        let label = if id.tokens.access_token.is_empty() {
            ""
        } else if id.email.is_empty() {
            &id.subject
        } else {
            &id.email
        };
        for (k, v) in [
            (b'H', ""),
            (b'G', &self.store.desktop.language),
            (b'J', &self.store.desktop.voice),
            (b'B', label),
        ] {
            self.wire.send(k, v)?;
        }
        for (locale, method) in &self.store.desktop.input_methods {
            if valid_language(locale) && valid_input_method(method) {
                self.wire.send(crate::wire::INPUT_METHOD, &format!("{locale}\t{method}"))?;
            }
        }
        self.wire.send(
            b'>',
            &self.store.desktop.speech_rate.clamp(50, 150).to_string(),
        )?;
        self.publish_chat_model()?;
        self.wire.send(GLOBAL_MEMORY, "v1")?;
        self.wire.send(MEMORY_PANEL, "v3")?;
        #[cfg(target_os = "linux")]
        self.wire.send(MEMORY_PANEL, "backup-v1")?;
        self.wire.send(MEMORY_PANEL, "filter-v1")?;
        self.wire.send(MEMORY_PANEL, "v2")?;
        self.wire.send(MEMORY_PANEL, "v1")?;
        self.wire.send(
            HOME_APPEARANCE,
            self.store.desktop.conversation_appearance.name(),
        )?;
        self.wire.send(b'@', self.store.desktop.home_mode().wire())?;
        self.dock_snapshot.clear();
        self.aquariums = None;
        self.sync_dock()?;
        self.open_thread()?;
        self.notifications_view()?;
        self.wire.send(CONVERSATION_EDIT, "ready")?;
        self.wire.send(CONVERSATION_EDIT, "resume-search")?;
        self.wire.send(CONVERSATION_EDIT, "parked-search")?;
        self.wire.send(CONVERSATION_EDIT, "reply-queue")?;
        self.wire.send(CONVERSATION_EDIT, "archive-search")?;
        self.wire.send(CONVERSATION_EDIT, "context-compaction")?;
        self.threads()
    }
    fn sync_dock(&mut self) -> Result<()> {
        use std::fmt::Write as _;
        let d = &self.store.desktop;
        if self.native_provider {
            let installed = |id: &str| d.apps.get(id).is_some_and(|p| p.installed &&
                p.native.is_none() && p.rendered_view.is_none() &&
                matches!(&p.manifest.view, Some(apps::AppView::System { panel }) if panel.app_id()==id));
            let mask = u8::from(installed(apps::FRESHWATER_ID)) | (u8::from(installed(apps::MARINE_ID)) << 1);
            if self.aquariums != Some(mask) {
                self.wire.send(crate::wire::APP_LAUNCHER, &format!("aquariums\t{mask}"))?;
                self.aquariums = Some(mask);
            }
        }
        let mut snapshot = String::from("list\n");
        for (id, package) in d
            .dock_apps
            .iter()
            .filter_map(|id| {
                d.apps
                    .get(id)
                    .filter(|package| package.installed)
                    .map(|package| (id, package))
            })
            .take(apps::DOCK_APP_LIMIT)
        {
            let name = apps::localized(&package.manifest.name, &d.language);
            writeln!(snapshot, "{id}\t{name}")?;
        }
        if self.dock_snapshot != snapshot {
            self.wire.send(APP_DOCK, &snapshot)?;
            self.dock_snapshot = snapshot;
        }
        Ok(())
    }
    fn request_game_move(&mut self, input: &str) -> Result<()> {
        // 原生多視窗回覆跟隨開啟時的代號，舊客戶端仍以目前應用程式為準。
        let (app, input, token) = if let Some(tagged) = input.strip_prefix('@') {
            let Some((token, rest)) = tagged.split_once('\t') else { return Ok(()) };
            let Some((app, input)) = rest.split_once('\t') else { return Ok(()) };
            let Ok(token @ 1..) = token.parse::<u32>() else { return Ok(()) };
            (app, input, Some(token))
        } else {
            (self.app.as_str(), input, None)
        };
        let Some(game) = self
            .store
            .desktop
            .apps
            .get(app)
            .and_then(crate::games::Game::trusted)
        else {
            return Ok(());
        };
        let Some(request) = crate::games::MoveRequest::parse(game, input) else {
            return Ok(());
        };
        let id = match token {
            Some(token) => format!("@{token}\t{}", request.id),
            None => request.id.to_string(),
        };
        if self.game_reply.is_some() {
            return self.wire.send(crate::wire::APP_GAME, &format!("{id}|-2"));
        }
        let model = match &self.provider {
            Some((_, model)) => model.background(),
            None if self.native_provider => None,
            None => self
                .api
                .model(&mut self.store)
                .ok()
                .map(|model| Box::new(model) as Box<dyn Model>),
        };
        let Some(mut model) = model else {
            return self.wire.send(crate::wire::APP_GAME, &format!("{id}|-2"));
        };
        let (tx, rx) = std::sync::mpsc::sync_channel(1);
        let language = self.store.desktop.language.clone();
        if std::thread::Builder::new()
            .name("webview-game-ai".into())
            .spawn(move || {
                let _ = tx.send(request.play(model.as_mut(), &language));
            })
            .is_err()
        {
            return self.wire.send(crate::wire::APP_GAME, &format!("{id}|-2"));
        }
        self.game_reply = Some((self.app_generation, id, rx));
        Ok(())
    }

    fn game_tick(&mut self) -> Result<()> {
        let Some((generation, id, reply)) = self.game_reply.as_ref() else {
            return Ok(());
        };
        let played = match reply.try_recv() {
            Ok(played) => played,
            Err(std::sync::mpsc::TryRecvError::Disconnected) => None,
            Err(std::sync::mpsc::TryRecvError::Empty) => return Ok(()),
        };
        let send = id.starts_with('@') || (*generation == self.app_generation && !self.app.is_empty());
        let id = id.clone();
        self.game_reply = None;
        if send {
            self.wire.send(
                crate::wire::APP_GAME,
                &format!("{id}|{}", played.unwrap_or(-2)),
            )?;
        }
        Ok(())
    }

    fn catalog(&mut self, page: usize) -> Result<()> {
        self.app.clear();
        let d = &self.store.desktop;
        if let Some(request) = &self.catalog_request {
            use std::fmt::Write as _;
            let visible = d.apps.iter().filter(|(id, app)| {
                let in_category = match request.category {
                    0 => true,
                    CatalogRequest::INSTALLED => app.installed
                        && (request.show_system_tools || !CatalogRequest::system_tool(app)),
                    category => app.manifest.category() == apps::Category::ALL[category - 1],
                };
                in_category && request.search.rank(
                    id, apps::localized(&app.manifest.name, &d.language), &app.manifest.name,
                ).is_some()
            });
            let total = visible.clone().count();
            let offset = request.offset.min(total.saturating_sub(request.visible));
            let start = offset.saturating_sub((apps::CATALOG_WINDOW - request.visible) / 2);
            let mut frame = format!("C\t{}\t{}\t{offset}\t{start}\t{total}\n",
                                    request.serial, request.category);
            for (id, app) in visible.skip(start).take(apps::CATALOG_WINDOW) {
                let name = apps::localized(&app.manifest.name, &d.language);
                writeln!(frame, "{id}\t{}\t{name}", u8::from(app.installed))?;
            }
            self.wire.send(b'f', &frame)?;
            return self.sync_dock();
        }
        let pages = d.apps.len().div_ceil(5).max(1);
        self.page = page.min(pages - 1);
        self.wire
            .send(b'f', &format!("{}/{}", self.page + 1, pages))?;
        for (id, p) in d.apps.iter().skip(self.page * 5).take(5) {
            let name = apps::localized(&p.manifest.name, &d.language);
            self.wire
                .send(b'i', &format!("{id}\t{}\t{name}", u8::from(p.installed)))?;
        }
        self.sync_dock()
    }
    fn render(&mut self, requested: &str) -> Result<()> {
        let d = &self.store.desktop;
        let id = crate::workspace::daily::resolve(d, requested)?;
        let p = d
            .apps
            .get(id)
            .filter(|p| p.installed)
            .ok_or_else(|| fault("app_error"))?;
        self.app = id.into();
        self.app_generation = self.app_generation.wrapping_add(1);
        let view = p.rendered_view.as_ref().or(p.manifest.view.as_ref());
        if let Some(apps::AppView::System { panel }) = view {
            ensure!(
                id == panel.app_id() && p.native.is_none() && p.rendered_view.is_none(),
                fault("app_error")
            );
            if self.native_provider {
                let frame = match panel {
                    apps::SystemPanel::Freshwater | apps::SystemPanel::Marine => {
                        let scene = if id == apps::FRESHWATER_ID { 1 } else { 2 };
                        return self.wire.send(crate::wire::APP_LAUNCHER, &format!("aquarium-open\t{scene}"));
                    }
                    apps::SystemPanel::Video => crate::wire::APP_VIDEO,
                    apps::SystemPanel::Player => crate::wire::APP_MEDIA,
                    apps::SystemPanel::Netflix | apps::SystemPanel::Spotify => crate::wire::APP_STREAMING,
                    apps::SystemPanel::Yourdesk => crate::wire::YOURDESK,
                    apps::SystemPanel::VncShare => crate::wire::VNC_SHARE,
                    apps::SystemPanel::VncViewer => crate::wire::VNC_VIEWER,
                };
                self.wire.send(frame, if id == apps::SPOTIFY_ID { "spotify" } else { "" })?;
                return self.wire.send(APP_DOCK, &format!("view\ts\t{id}"));
            }
        }
        let label = |labels: &std::collections::BTreeMap<String, String>| {
            apps::localized(labels, &d.language).to_owned()
        };
        self.wire.send(b'o', &label(&p.manifest.name))?;
        if self.native_provider {
            self.wire
                .send(crate::wire::APP_DOCUMENT, &format!("window\t{id}"))?;
        }
        if let Some(game) = crate::games::Game::trusted(p) {
            self.wire.send(crate::wire::APP_GAME, "+")?;
            if matches!(game, crate::games::Game::Go | crate::games::Game::Gomoku) {
                self.wire.send(crate::wire::APP_DOCUMENT, "board-record")?;
            }
        }
        // 額外的剪貼簿介面只交給已安裝、未替換內容的內建工具。
        let mut copy_only = false;
        let trusted_tool = if p.native.is_some() || p.rendered_view.is_some() {
            false
        } else {
            match id {
                crate::data::codec::ID => crate::data::codec::manifest()? == p.manifest,
                crate::data::json_tools::ID => crate::data::json_tools::manifest()? == p.manifest,
                _ => crate::agent::local_tools::APPS.contains(&id)
                    && crate::agent::local_tools::manifest(id)? == p.manifest,
            }
        };
        if trusted_tool {
            let role = match id { "utilities.archive" => "archive", "development.uart" => "uart", crate::data::regex_lab::ID => "regex", crate::development::rea::ID => "rea", crate::data::frame_report::ID => "frame-report", crate::agent::local_tools::WORKFLOWS_APP => "agent-workflows", _ if crate::data::reports::analysis_view(id) => "analysis", crate::data::log_viewer::ID => "log-viewer", _ => "copy-only" };
            copy_only = role == "copy-only";
            self.wire.send(crate::wire::APP_DOCUMENT, role)?;
        }
        if crate::data::table_tools::trusted(p) {
            self.wire.send(crate::wire::APP_DOCUMENT, "table")?;
        }
        if crate::documents::document_editor::trusted(p) {
            self.wire.send(crate::wire::APP_DOCUMENT, "+")?;
        }
        let trusted_workbench = crate::workspace::workbench_apps::trusted(p);
        if trusted_workbench {
            self.wire.send(crate::wire::APP_DOCUMENT,
                match id { crate::workspace::workbench_apps::PAINT => "paint", crate::workspace::workbench_apps::CALENDAR => "calendar",
                    crate::workspace::workbench_apps::CONTACTS => "contacts",
                    crate::workspace::workbench_apps::DAYBOOK => "daybook",
                    crate::workspace::workbench_apps::MATTER => "matter",
                    crate::workspace::workbench_apps::SHOPPING => "shopping",
                    crate::workspace::workbench_apps::PACKING => "packing",
                    crate::workspace::workbench_apps::OCCASIONS => "occasions",
                    crate::workspace::workbench_apps::HABITS => "habits",
                    crate::workspace::workbench_apps::LENDING => "lending",
                    crate::workspace::workbench_apps::INVENTORY => "inventory",
                    crate::workspace::workbench_apps::TASKS => "tasks",
                    crate::workspace::workbench_apps::WEATHER => "weather",
                    crate::workspace::workbench_apps::SPREADSHEET => "spreadsheet",
                    crate::workspace::workbench_apps::OFFICE => "office",
                    crate::workspace::workbench_apps::PRESENTATIONS => "slides",
                    crate::workspace::workbench_apps::OFFICE_SUITE => "office-suite",
                    crate::workspace::workbench_apps::SPATIAL_AUDIO => "spatial-audio", _ => "mail" })?;
        }
        if let Some(view) = view {
            view.validate()?;
            match view {
                apps::AppView::Web { html, script } => {
                    let assembled;
                    let page = if trusted_tool && id == crate::tool_profile::ID && self.native_provider
                        && self.temporary.is_none() && let Some(snapshot) = tool_log::profile_snapshot(&self.store.desktop) {
                        assembled = html.replacen("<!--profile-->", &snapshot, 1);
                        ensure!(assembled.len() <= apps::MANIFEST_LIMIT, "invalid_webview");
                        &assembled
                    } else if trusted_tool && requested != id {
                        // resolve 只接受內建選單的固定識別碼。
                        assembled = html.replacen("id=\"tool\"", &format!("id=\"tool\" data-initial=\"{requested}\""), 1);
                        &assembled
                    } else if trusted_workbench && matches!(id, crate::workspace::workbench_apps::OFFICE | crate::workspace::workbench_apps::PRESENTATIONS) {
                        assembled = crate::workspace::workbench_apps::office_page(html);
                        ensure!(assembled.len() <= apps::MANIFEST_LIMIT, "invalid_webview");
                        &assembled
                    } else {
                        html
                    };
                    if self.native_provider && copy_only && script.contains("navigator.clipboard") {
                        let adapted = [include_str!("session/copy-only.js"), script.as_str()].concat();
                        ensure!(adapted.len() <= apps::WEB_SCRIPT_LIMIT, "invalid_webview");
                        self.wire.send(b'h', &adapted)?;
                    } else {
                        self.wire.send(b'h', script)?;
                    }
                    self.wire.send(b'b', page)?;
                }
                apps::AppView::Vulkan { vertices } => {
                    use std::fmt::Write;
                    let mut text = String::new();
                    for v in vertices {
                        let coord = |i: usize| (v[i] * 32767.0).round() as i32;
                        let channel = |i: usize| (v[i] * 255.0).round() as u32;
                        writeln!(
                            text,
                            "{} {} {} {:02x}{:02x}{:02x}",
                            coord(0),
                            coord(1),
                            coord(2),
                            channel(3),
                            channel(4),
                            channel(5)
                        )?;
                    }
                    self.wire.send(b'v', &text)?;
                }
                apps::AppView::System { .. } => {
                    let notice = match d.language.as_str() {
                        "zh-TW" => "請在 Linux 桌面開啟影片生成。",
                        "ja" => "Linux デスクトップで動画生成を開いてください。",
                        "ko" => "Linux 데스크톱에서 동영상 생성을 여세요.",
                        _ => "Open Video Generation on the Linux desktop.",
                    };
                    self.wire.send(b'w', &format!("Vulkan\t{notice}"))?;
                }
            }
        }
        for f in &p.manifest.fields {
            let value = p.display(f);
            self.wire.send(
                b'w',
                &format!(
                    "{}\t{}",
                    label(&f.label),
                    if value.is_empty() { "—" } else { &value }
                ),
            )?;
        }
        for a in &p.manifest.actions {
            self.wire
                .send(b'j', &format!("{}\t{}", a.id, label(&a.label)))?;
        }
        let dock_target = match view {
            Some(apps::AppView::Web { .. } | apps::AppView::Vulkan { .. }) => 'c',
            _ => 'a',
        };
        self.wire.send(APP_DOCK, &format!("view\t{dock_target}\t{id}"))
    }
    fn plan_view(&mut self) -> Result<()> {
        let all = &self.store.desktop.plans;
        let now = chrono::Utc::now().timestamp_millis();
        let pages = all.len().div_ceil(6).max(1);
        self.plan_page = self.plan_page.min(pages - 1);
        let mut counts = [0usize; 3];
        for plan in all {
            match plan.key() {
                "running" => counts[0] += 1,
                "done" => counts[1] += 1,
                "paused" => counts[2] += 1,
                _ => {}
            }
        }
        self.wire.send(
            b'[',
            &format!(
                "{}\t{}\t{}\t{}\t1\t{}\t{}\t{}",
                self.plan_page + 1,
                pages,
                u8::from(
                    all.iter()
                        .any(|p| p.runnable() && p.retry_at(now).is_none())
                ),
                all.len(), counts[0], counts[1], counts[2],
            ),
        )?;
        for p in all.iter().rev().skip(self.plan_page * 6).take(6) {
            self.wire.send(
                b']',
                &format!(
                    "{}\t{}\t{}\t{}\t{}",
                    p.id,
                    p.key(),
                    p.completed(),
                    p.steps.len(),
                    p.goal.replace(['\n', '\t', '\r'], " ")
                ),
            )?;
            Self::plan_retry_frame(&mut self.wire, p, now)?;
            if p.origin.is_some() {
                Self::plan_origin_frame(&mut self.wire, p)?;
            }
        }
        if let Some(p) = all.iter().find(|p| p.id == self.plan_selected) {
            self.wire.send(
                b'=',
                &format!(
                    "{}\t{}\t{}\t{}\t{}",
                    p.id,
                    p.key(),
                    p.completed(),
                    p.rounds,
                    p.goal.replace(['\t', '\n', '\r'], " ")
                ),
            )?;
            for step in &p.steps {
                self.wire.send(
                    b'+',
                    &format!(
                        "{}\t{}",
                        step.marker(),
                        step.title.replace(['\n', '\t', '\r'], " ")
                    ),
                )?;
            }
            let note = if p.note.is_empty() {
                p.steps
                    .get(p.completed())
                    .filter(|step| step.marker() == 'v')
                    .and_then(|step| step.criterion())
                    .unwrap_or("")
            } else {
                &p.note
            };
            self.wire.send(b'~', note)?;
            self.wire.send(
                PLAN_BUDGET,
                &format!(
                    "{}\t{}\t{}\t{}\t{}",
                    p.id,
                    p.round_limit(),
                    p.next_round_limit_minimum(),
                    crate::plans::MAX_ROUND_LIMIT,
                    u8::from(p.can_resume_with_budget()),
                ),
            )?;
            let usage = match &p.model_usage {
                Some(usage) => usage.frame("usage-v1", &p.id),
                None => format!("usage-v1\t{}\t-", p.id),
            };
            self.wire.send(PLAN_BUDGET, &usage)?;
            if let Some(frame) = p.model_usage.as_ref().and_then(|u| u.output_frame("output-v1", &p.id)) {
                self.wire.send(PLAN_BUDGET, &frame)?;
            }
            Self::plan_origin_frame(&mut self.wire, p)?;
            if crate::plans::comparison::Comparison::new(all, p).is_ok() {
                self.wire.send(PLAN_COMPARE, &format!("a\t{}", p.id))?;
            }
            Self::plan_retry_frame(&mut self.wire, p, now)?;
            if let Some(progress) = p.batch_progress() {
                Self::plan_progress_frame(&mut self.wire, &p.id, progress)?;
            }
            if let Some(q) = p.active_question() {
                let mut payload = format!("q\t{}\t{}\n{}", p.id, q.id, q.prompt);
                for option in &q.options {
                    payload.push('\n');
                    payload.push_str(option);
                }
                self.wire.send(PLAN_QUESTION, &payload)?;
            }
        }
        Ok(())
    }
    fn plan_origin_frame(wire: &mut Wire, plan: &crate::plans::Plan) -> Result<()> {
        let (source, copied_at) = plan.origin.as_ref().map_or(("", String::new()), |origin| {
            (
                origin.id.as_str(),
                origin
                    .copied_at()
                    .map_or_else(String::new, |time| time.format("%Y-%m-%d %H:%M").to_string()),
            )
        });
        wire.send(PLAN_ORIGIN, &format!("{}\t{source}\t{copied_at}", plan.id))
    }

    fn plan_range(&mut self, arg: &str, search: bool) -> Result<()> {
        const ROWS: usize = 48;
        const GOAL_BYTES: usize = 224;
        let mut fields = arg.splitn(4, '\t');
        let (Some(nonce), Some(offset)) = (fields.next(), fields.next()) else { return Ok(()) };
        let (Ok(nonce @ 1..=u32::MAX), Ok(offset)) = (nonce.parse::<u32>(), offset.parse::<usize>()) else {
            return Ok(());
        };
        let filter = match (search, fields.next(), fields.next()) {
            (false, None, None) => None,
            (true, Some(state), Some(query)) => {
                let Ok(filter) = crate::plans::status::PlanFilter::new(query, state) else {
                    return self.wire.send(b'[', &format!("f\t{nonce}"));
                };
                Some(filter)
            }
            _ => return Ok(()),
        };
        let plans = &self.store.desktop.plans;
        let now = chrono::Utc::now().timestamp_millis();
        let matched = filter.map(|filter| {
            plans.iter().rev().filter_map(|plan| filter.find(plan, now)).collect::<Vec<_>>()
        });
        let total = matched.as_ref().map_or(plans.len(), Vec::len);
        let first = offset.min(total.saturating_sub(ROWS));
        // 以單一訊框提交，避免桌面的可捲動清單讀到混合了不同快照的列。
        let mut payload = format!("r\t{nonce}\t{first}\t{total}\n");
        for index in first..(first + ROWS).min(total) {
            let hit = matched.as_ref().map_or_else(
                || crate::plans::status::PlanHit::unfiltered(&plans[total-index-1]),
                |matched| matched[index],
            );
            let plan = hit.plan;
            let retry = plan.retry_at(now)
                .and_then(chrono::DateTime::from_timestamp_millis)
                .map(|time| time.with_timezone(&chrono::Local).format("%H:%M:%S").to_string());
            let copied = plan.origin.as_ref().and_then(|origin| origin.copied_at())
                .map(|time| time.format("%Y-%m-%d %H:%M").to_string());
            let goal = hit.caption();
            let mut end = goal.len().min(GOAL_BYTES);
            while !goal.is_char_boundary(end) {
                end -= 1;
            }
            let ellipsis = if end < goal.len() { "…" } else { "" };
            writeln!(payload, "{}\t{}\t{}\t{}\t{}\t{}\t{}{ellipsis}",
                plan.id, if plan.needs_round_limit() { "limited" } else { plan.key() },
                plan.completed(), plan.steps.len(), retry.as_deref().unwrap_or(""),
                copied.as_deref().unwrap_or(""), &goal[..end])?;
        }
        self.wire.send(b'[', &payload)
    }

    fn plan_progress_frame(wire: &mut Wire, id: &str, (done, total): (usize, usize)) -> Result<()> {
        wire.send(PLAN_BATCH_PROGRESS, &format!("{id}\t{done}\t{total}"))
    }
    fn plan_retry_frame(wire: &mut Wire, p: &crate::plans::Plan, now: i64) -> Result<()> {
        if let Some(at) = p
            .retry_at(now)
            .and_then(chrono::DateTime::from_timestamp_millis)
        {
            let local = at.with_timezone(&chrono::Local);
            wire.send(
                PLAN_RETRY,
                &format!("{}\t{}", p.id, local.format("%H:%M:%S")),
            )?;
        }
        Ok(())
    }
    fn save_plan(&mut self, goal: &str, run: bool, requested_id: Option<&str>) -> Result<(String, &'static str)> {
        let d = &self.store.desktop;
        if let Some(id) = requested_id
            && let Some(existing) = d.plans.iter().find(|plan| plan.id == id)
        {
            ensure!(crate::plans::plan_text(goal) == Some(existing.goal.as_str()), "plan_id_conflict");
            return Ok((existing.id.clone(), existing.key()));
        }
        let mut plan = crate::plans::Plan::new(goal, &d.current, &d.language, run)?;
        if let Some(id) = requested_id {
            plan.id = id.to_owned();
        }
        let saved = (plan.id.clone(), plan.key());
        self.store.update(|d| {
            d.plans.push(plan);
            Ok(())
        })?;
        Ok(saved)
    }

    fn show_plan(&mut self, id: String) -> Result<()> {
        self.plan_selected = id;
        self.plan_page = 0;
        self.wire.send(b'{', "open")?;
        self.plan_view()
    }

    fn plan_create(&mut self, goal: &str, run: bool) -> Result<()> {
        let (id, _) = self.save_plan(goal, run, None)?;
        self.show_plan(id)
    }

    fn plan_copy(&mut self, id: &str) -> Result<()> {
        let reply_failed = |wire: &mut Wire| wire.send(PLAN_ORIGIN, &format!("e\t{id}"));
        if self.plan_selected != id {
            return reply_failed(&mut self.wire);
        }
        let d = &self.store.desktop;
        let Some(source) = d.plans.iter().find(|plan| plan.id == id) else {
            return reply_failed(&mut self.wire);
        };
        let Ok(copy) = source.copy_outline(&d.language) else {
            return reply_failed(&mut self.wire);
        };
        let new_id = copy.id.clone();
        let saved = self.store.update(|d| {
            d.plans.push(copy);
            Ok(())
        });
        if saved.is_err() {
            return reply_failed(&mut self.wire);
        }
        self.show_plan(new_id)
    }

    fn update_plan<T>(
        &mut self,
        id: &str,
        change: impl FnOnce(&mut crate::plans::Plan) -> Result<T>,
    ) -> Result<T> {
        self.store.update(|desktop| {
            let plan = desktop
                .plans
                .iter_mut()
                .find(|plan| plan.id == id)
                .context("plan_not_found")?;
            change(plan)
        })
    }

    fn control_plan(&mut self, action: &str, id: &str) -> Result<&'static str> {
        let state = self.update_plan(id, |plan| {
            plan.command(action)?;
            Ok(plan.key())
        })?;
        if matches!(action, "pause" | "cancel")
            && let Some(worker) = &self.plan_worker
            && worker.id == id
        {
            // 等程序收尾後再讓下一個計畫使用同一個工作槽。
            worker.stop.store(true, Ordering::Release);
        }
        Ok(state)
    }

    #[cfg(any(target_os = "linux", test))]
    fn desktop_control(&mut self, value: &str) -> Result<()> {
        use crate::wire::DESKTOP_PLAN_CONTROL;
        let Some((nonce, args)) = value.split_once('\t') else { return Ok(()) };
        let Ok(nonce @ 1..=u32::MAX) = nonce.parse::<u32>() else { return Ok(()) };
        let reply = |wire: &mut Wire, status: &str| {
            wire.send(DESKTOP_PLAN_CONTROL, &format!("{nonce}\t{status}"))
        };
        let mut fields = args.splitn(4, '\t');
        let (Some(deadline), Some(action), Some(id), detail) =
            (fields.next(), fields.next(), fields.next(), fields.next())
        else {
            return reply(&mut self.wire, "e");
        };
        // 本機桌面的開機時鐘包含休眠。逾期要求可能滯留在前景回覆的佇列中。
        if !valid_desktop_request_deadline(deadline) {
            return reply(&mut self.wire, "x");
        }
        if action == "mcp" {
            if self.temporary.is_some() || self.record_until.is_some() || self.plan_guest_read.is_some() {
                return reply(&mut self.wire, "b");
            }
            if detail.is_some() || id.len() > 4196 { return reply(&mut self.wire, "e"); }
            let result = (|| -> Result<serde_json::Value> {
                let request: crate::agent::local_tools::Request = serde_json::from_str(id)?;
                if let Some(app) = request.open_id()? {
                    let target = crate::workspace::daily::resolve(&self.store.desktop, app)?;
                    ensure!(self.store.desktop.apps.get(target).is_some_and(|p| p.installed), "not_installed");
                    self.render(app)?;
                    return Ok(serde_json::json!({"id":app,"view_sent":true}));
                }
                let mut agent = Agent::new(&mut self.store, &mut self.wire, &self.device, &self.kernel);
                crate::agent::local_tools::desktop(&mut agent, request)
            })().unwrap_or_else(|error| serde_json::json!({"error":error.to_string()}));
            return reply(&mut self.wire, &format!("m\t{result}"));
        }
        if matches!(action, "rename-thread" | "delete-thread") {
            if self.record_until.is_some() || self.temporary.is_some() || self.plan_guest_read.is_some() {
                return reply(&mut self.wire, "b");
            }
            if !conversation_search::valid_id(id) || !self.store.desktop.sidebar_threads().any(|t| t.id == id) {
                return reply(&mut self.wire, "t");
            }
            let result = match (action, detail) {
                ("delete-thread", None) => self.remove_conversation(id),
                ("rename-thread", Some(name)) if valid_title(name.trim()) => {
                    self.store.update(|d| {
                        d.threads.iter_mut().find(|t| t.id == id).context("missing")?.title = name.trim().into();
                        Ok(())
                    }).and_then(|_| self.threads())
                }
                _ => return reply(&mut self.wire, "i"),
            };
            return reply(&mut self.wire, if result.is_ok() { "s" } else { "e" });
        }
        // 只有明確的外層命令能要求原生格式。提問可能包含定位字元或任意 JSON。
        let (action, detail, schema) = if action == "start-schema-reply" {
            let Some((raw, rest)) = detail.and_then(|d| d.split_once('\t')) else {
                return reply(&mut self.wire, "i");
            };
            let Some((kind @ ("start-reply" | "start-new-reply" | "start-fork-reply" | "start-effort-reply"), text))
                = rest.split_once('\t') else { return reply(&mut self.wire, "i"); };
            let Ok(schema) = ReplySchema::from_native(raw) else { return reply(&mut self.wire, "i"); };
            (kind, Some(text), Some(schema))
        } else { (action, detail, None) };
        let (action, detail, effort) = if action == "start-effort-reply" {
            let Some((kind, rest)) = detail.and_then(|d| d.split_once('\t')) else {
                return reply(&mut self.wire, "i");
            };
            let Some((level, text)) = rest.split_once('\t') else { return reply(&mut self.wire, "i"); };
            if !matches!(kind, "start-new-reply" | "start-reply") ||
                !self.provider.as_ref().is_some_and(|(_, model)| model.supports_effort(level)) {
                return reply(&mut self.wire, "i");
            }
            (kind, Some(text), Some(level))
        } else { (action, detail, None) };
        if matches!(action, "start-reply" | "start-new-reply" | "start-fork-reply") {
            let (prompt, fork) = if action == "start-fork-reply" {
                let Some((source, detail)) = detail.and_then(|value| value.split_once('\t')) else {
                    return reply(&mut self.wire, "i");
                };
                let Some((index, prompt)) = detail.split_once('\t') else { return reply(&mut self.wire, "i"); };
                let Ok(index @ 1..) = index.parse::<usize>() else { return reply(&mut self.wire, "i"); };
                (Some(prompt), Some((source, index)))
            } else {
                (detail, None)
            };
            let Some(prompt) = prompt.filter(|text| crate::wire::valid_reply_instruction(text)) else {
                return reply(&mut self.wire, "i");
            };
            let pending = match self.prepare_desktop_reply(id, prompt, action != "start-reply", fork, schema.is_some()) {
                Ok(pending) => pending,
                Err(error) => return reply(&mut self.wire, match status_code(&error) {
                    "reply_thread_changed" => "t",
                    "reply_fork_message" => "m",
                    "reply_schema_unsupported" => "unsupported-schema",
                    "reply_busy" => "b",
                    "needs_login" => "l",
                    _ => "e",
                }),
            };
            self.wire.send(b'&', "Q")?;
            let (thread, run) = pending.identity();
            reply(&mut self.wire, &format!("s\t{thread}\t{run}"))?;
            if let Some((_, model)) = &mut self.provider { model.set_effort(effort); }
            let result = self.run_desktop_reply(pending, schema.as_ref());
            if let Some((_, model)) = &mut self.provider { model.set_effort(None); }
            return result;
        }
        if action == "resume-reply" {
            if !conversation_search::valid_id(id) {
                return reply(&mut self.wire, "e");
            }
            let Some(detail) = detail else {
                return reply(&mut self.wire, "e");
            };
            let (run, open) = detail.strip_suffix("\topen").map_or((detail, false), |run| (run, true));
            let Ok(run) = uuid::Uuid::parse_str(run) else {
                return reply(&mut self.wire, "e");
            };
            let pending = match self.prepare_reply_resume(id, &run.to_string(), open) {
                Ok(pending) => pending,
                Err(error) => return reply(&mut self.wire, match status_code(&error) {
                    "reply_thread_changed" => "c",
                    "reply_resume_stale" => "t",
                    "reply_busy" => "b",
                    "needs_login" => "l",
                    _ => "e",
                }),
            };
            // 待回覆提問已同步。先回傳新嘗試的識別碼，再開始模型串流。
            reply(&mut self.wire, &format!("s\t{id}\t{run}\t{}", pending.run))?;
            self.wire.send(b'&', &char::from(REPLY_RESUME).to_string())?;
            return self.run_desktop_reply(pending, None);
        }
        if matches!(action, "park-reply" | "restore-reply") {
            let Some(run) = detail else { return reply(&mut self.wire, "e") };
            return match self.set_reply_parked(id, run, action == "park-reply") {
                Ok(true) => {
                    reply(&mut self.wire, "s")?;
                    if self.store.desktop.current == id { self.publish_reply_resume()?; }
                    Ok(())
                }
                Ok(false) => reply(&mut self.wire, "t"),
                Err(error) if status_code(&error) == "reply_busy" => reply(&mut self.wire, "b"),
                Err(_) => reply(&mut self.wire, "e"),
            };
        }
        if matches!(action, "archive-thread" | "restore-thread") && detail.is_none() {
            let status = self.set_thread_archived(id, action == "archive-thread")?;
            return reply(&mut self.wire, match status {
                "ok" => "s",
                "missing" => "t",
                "busy" => "b",
                _ => "e",
            });
        }
        if action == "thread-read-state" {
            let Some((revision, edit)) = detail.and_then(|value| value.split_once('\t')) else { return reply(&mut self.wire,"e"); };
            let (Ok(revision), Some(edit)) = (revision.parse::<u32>(), ReadEdit::parse(edit)) else { return reply(&mut self.wire,"e"); };
            let status = match self.mark_thread_read(id,revision,edit) {
                Ok(ReadUpdate::Saved(state)) => format!("s\t{}",thread_read::fields(state)),
                Ok(ReadUpdate::Conflict(state)) => format!("c\t{}",thread_read::fields(state)),
                Ok(ReadUpdate::Missing) => "t".into(),
                Err(_) => "e".into(),
            };
            return reply(&mut self.wire,&status);
        }
        if action == "open-thread" {
            let message = match detail {
                Some("latest") => 0,
                Some(index) => match index.parse::<usize>() {
                    Ok(index @ 1..) => index,
                    _ => return reply(&mut self.wire, "i"),
                },
                None => return reply(&mut self.wire, "i"),
            };
            if !conversation_search::valid_id(id) { return reply(&mut self.wire, "i"); }
            if !self.native_provider || self.record_until.is_some() || self.temporary.is_some() {
                return reply(&mut self.wire, "b");
            }
            match self.open_saved_conversation(id,message,true) {
                Ok("s") => {
                    self.wire.send(CONVERSATION_EDIT,"reveal-conversation")?;
                    return reply(&mut self.wire,&format!("s\t{id}\t{message}"));
                }
                Ok(status) => return reply(&mut self.wire,status),
                Err(_) => return reply(&mut self.wire,"e"),
            }
        }
        if action == "fork-thread" {
            let Some((position, open, title)) = detail.and_then(|value| {
                let mut fields = value.splitn(3, '\t');
                Some((fields.next()?, fields.next()?, fields.next()?))
            }) else { return reply(&mut self.wire,"i"); };
            let message = if position == "latest" {
                None
            } else {
                let Ok(index @ 1..) = position.parse::<usize>() else {
                    return reply(&mut self.wire,"i");
                };
                Some(index)
            };
            if !conversation_search::valid_id(id) || !matches!(open, "0" | "1") {
                return reply(&mut self.wire,"i");
            }
            let open = open == "1";
            let receipt = match self.create_branch(id,message,(!title.is_empty()).then_some(title),open,false) {
                Ok(receipt) => receipt,
                Err(status) => return reply(&mut self.wire, match status {
                    "missing" => "t",
                    "missing-message" => "m",
                    "archived" => "a",
                    "invalid" => "i",
                    "busy" => "b",
                    _ => "e",
                }),
            };
            let status = if receipt.durable { 's' } else { 'u' };
            reply(&mut self.wire,&format!("{status}\t{}\t{}",receipt.id,receipt.message))?;
            self.refresh_branch(open.then_some(receipt.id.as_str()))?;
            if open {
                self.wire.send(CONVERSATION_EDIT,"reveal-branch")?;
            }
            return Ok(());
        }
        if matches!(action, "compact-thread" | "reset-thread-context" | "auto-context-on" | "auto-context-off") && detail.is_none() {
            let compact_error = |error: &anyhow::Error| match status_code(error) {
                "context_compact_empty" => "n",
                "context_compact_busy" => "b",
                "chat_search_missing" => "t",
                "needs_login" => "l",
                _ => "e",
            };
            if matches!(action, "auto-context-on" | "auto-context-off") {
                return match self.set_auto_context(id, action == "auto-context-on") {
                    Ok(()) => reply(&mut self.wire, "s"),
                    Err(error) => reply(&mut self.wire, compact_error(&error)),
                };
            }
            if action == "reset-thread-context" {
                return match self.reset_compaction(id) {
                    Ok(()) => {
                        reply(&mut self.wire, "s")?;
                        self.wire.send(b'S', "context_compact_reset")
                    }
                    Err(error) => reply(&mut self.wire, compact_error(&error)),
                };
            }
            return match self.prepare_compaction(id) {
                Ok(source) => {
                    reply(&mut self.wire, "s")?;
                    self.compact_conversation(id, source)
                }
                Err(error) => reply(&mut self.wire, compact_error(&error)),
            };
        }
        let Ok(parsed_id) = uuid::Uuid::parse_str(id) else {
            return reply(&mut self.wire, "e");
        };
        let canonical_id = parsed_id.to_string();
        let id = canonical_id.as_str();
        let result = match (action, detail) {
            ("create", Some(goal)) => self.save_plan(goal, false, Some(id)).map(|(_, state)| state.to_owned()),
            ("show", None) => self.store.desktop.plans.iter().find(|plan| plan.id == id)
                .map(|plan| plan.key().to_owned()).context("plan_not_found"),
            ("feedback", Some(text)) => self.update_plan(id, |plan| {
                plan.set_feedback(text)?;
                Ok(plan.key().to_owned())
            }),
            ("pause" | "run" | "cancel", None) => {
                self.control_plan(action, id).map(str::to_owned)
            }
            ("answer", Some(answer)) => {
                let mut parts = answer.splitn(3, '\t');
                let (Some(question), Some(kind), Some(value)) =
                    (parts.next(), parts.next(), parts.next())
                else {
                    return reply(&mut self.wire, "a");
                };
                if question.len() != 36 || uuid::Uuid::parse_str(question).is_err() {
                    return reply(&mut self.wire, "a");
                }
                self.update_plan(id, |plan| {
                    plan.answer_question(question, kind, value)?;
                    Ok(plan.key().to_owned())
                })
            }
            ("budget", Some(limit)) => {
                let Ok(limit) = limit.parse::<u8>() else {
                    return reply(&mut self.wire, "l");
                };
                self.update_plan(id, |plan| {
                    plan.set_round_limit(limit)?;
                    Ok(format!("{}\t{}", plan.key(), plan.round_limit()))
                })
            }
            _ => return reply(&mut self.wire, "e"),
        };
        let status = match result {
            Ok(state) => {
                if action == "show" {
                    self.show_plan(id.into())?;
                    return reply(&mut self.wire, &format!("s\t{state}"));
                }
                reply(&mut self.wire, &format!("s\t{state}"))?;
                return self.plan_view();
            }
            Err(error) => match error.to_string().as_str() {
                "plan_not_found" => "m",
                "invalid_transition" => "t",
                "plan_answer_required" => "q",
                "round_limit" => "r",
                "stale_plan_question" => "j",
                "invalid_plan_answer" | "invalid_plan_question_text" => "a",
                "invalid_round_limit" => "l",
                "invalid_goal" | "invalid_feedback" => "g",
                "plan_id_conflict" => "d",
                _ => "e",
            },
        };
        reply(&mut self.wire, status)
    }

    fn plan_command(&mut self, value: &str) -> Result<()> {
        let (op, arg) = value.split_once('\t').unwrap_or((value, ""));
        match op {
            "create" | "start" => return self.plan_create(arg, op == "start"),
            "copy" => return self.plan_copy(arg),
            "budget" => return self.plan_budget(arg),
            "answer" => return self.plan_answer(arg),
            "compare" => return self.plan_compare(arg),
            "export" => return self.export_plan(arg),
            "range" | "search-range" => return self.plan_range(arg, op == "search-range"),
            "list" => {
                self.plan_page = arg.parse().unwrap_or(0);
                self.plan_selected.clear();
            }
            "select" => self.plan_selected = arg.into(),
            "feedback" => {
                let (id, text) = arg.split_once('\t').context("缺少補充指示")?;
                self.update_plan(id, |plan| plan.set_feedback(text))?;
            }
            "result" => {
                let (id, index) = arg.split_once('\t').context("缺少步驟")?;
                let step = self
                    .store
                    .desktop
                    .plans
                    .iter()
                    .find(|p| p.id == id)
                    .and_then(|p| p.steps.get(index.parse::<usize>().ok()?))
                    .context("找不到步驟")?;
                if let Some(result) = &step.result {
                    return self.wire.send(b'%', result);
                }
                if let Some(criterion) = step.criterion_detail(&self.store.desktop.language) {
                    let progress = step.checkpoint.as_ref().map_or_else(
                        || step.title.clone(),
                        |checkpoint| checkpoint.display(&self.store.desktop.language),
                    );
                    let heading = match self.store.desktop.language.as_str() {
                        "zh-TW" => "驗收條件",
                        "ja" => "確認条件",
                        "ko" => "검증 조건",
                        _ => "Acceptance criterion",
                    };
                    return self
                        .wire
                        .send(b'%', &format!("{progress}\n\n{heading}\n{criterion}"));
                }
                if let Some(checkpoint) = &step.checkpoint {
                    return self
                        .wire
                        .send(b'%', &checkpoint.display(&self.store.desktop.language));
                }
                return self.wire.send(b'%', &step.title);
            }
            "pause" | "run" | "cancel" => {
                self.control_plan(op, arg)?;
            }
            _ => anyhow::bail!("未知的計畫指令"),
        }
        self.plan_view()
    }

    fn plan_answer(&mut self, arg: &str) -> Result<()> {
        let mut fields = arg.splitn(4, '\t');
        let (Some(id), Some(question), Some(kind), Some(value)) =
            (fields.next(), fields.next(), fields.next(), fields.next())
        else {
            return Ok(());
        };
        if uuid::Uuid::parse_str(id).is_err() || uuid::Uuid::parse_str(question).is_err() {
            return Ok(());
        }
        if id != self.plan_selected
            || self
                .update_plan(id, |plan| plan.answer_question(question, kind, value))
                .is_err()
        {
            self.wire.send(PLAN_QUESTION, &format!("e\t{id}\t{question}"))?;
        }
        self.plan_view()
    }

    fn plan_budget(&mut self, arg: &str) -> Result<()> {
        let (id, fields) = arg.split_once('\t').context("缺少計畫識別碼")?;
        let (nonce, limit) = fields.split_once('\t').context("缺少回合上限")?;
        let nonce: u32 = nonce.parse()?;
        ensure!(nonce != 0, "無效的回合上限請求識別碼");
        let mut saved = false;
        if id == self.plan_selected && let Ok(limit) = limit.parse::<u8>() {
            saved = self.update_plan(id, |plan| plan.set_round_limit(limit)).is_ok();
            self.plan_view()?;
        }
        let status = if saved { 's' } else { 'e' };
        self.wire.send(PLAN_BUDGET, &format!("{status}\t{id}\t{nonce}"))
    }

    fn plan_compare(&mut self, arg: &str) -> Result<()> {
        use crate::plans::comparison::{Comparison, wire_section};
        let (id, seq) = arg.split_once('\t').context("缺少比較識別碼")?;
        let nonce: u32 = seq.parse()?;
        ensure!(nonce != 0, "無效的比較識別碼");
        let desktop = &self.store.desktop;
        let comparison = desktop.plans.iter()
            .find(|plan| plan.id == id && plan.id == self.plan_selected)
            .and_then(|plan| Comparison::new(&desktop.plans, plan).ok());
        let Some(comparison) = comparison else {
            return self.wire.send(PLAN_COMPARE, &format!("{nonce}\te\n"));
        };
        for rows in comparison.sections(&desktop.language) {
            self.wire.send(PLAN_COMPARE, &wire_section(nonce, &rows))?;
        }
        self.wire.send(PLAN_COMPARE, &format!("{nonce}\td\n"))
    }

    fn export_plan(&mut self, request: &str) -> Result<()> {
        let (nonce, id) = request.split_once('\t').context("缺少報告識別碼")?;
        let nonce: u32 = nonce.parse()?;
        ensure!(nonce != 0, "無效的報告識別碼");
        #[cfg(not(target_os = "linux"))]
        {
            let _ = id;
            self.wire.send(PLAN_REPORT, &format!("{nonce}\te"))
        }
        #[cfg(target_os = "linux")]
        {
            let (id, brief) = id.strip_prefix("handoff\t").map_or((id, false), |id| (id, true));
            if self.plan_report.is_some() || id != self.plan_selected {
                return self.wire.send(PLAN_REPORT, &format!("{nonce}\te"));
            }
            let Some(plan) = self.store.desktop.plans.iter().find(|p| p.id == id).cloned() else {
                return self.wire.send(PLAN_REPORT, &format!("{nonce}\te"));
            };
            let callback = self.wire.report_callback(PLAN_REPORT, nonce);
            let language = self.store.desktop.language.clone();
            let stop = self.api.stop.clone();
            if std::thread::Builder::new()
                .name("plan-report".into())
                .spawn(move || callback(crate::plans::report::export(&plan, &language, brief, &stop)))
                .is_err()
            {
                return self.wire.send(PLAN_REPORT, &format!("{nonce}\te"));
            }
            self.plan_report = Some(nonce);
            Ok(())
        }
    }

    fn export_conversation(&mut self, request: &str) -> Result<()> {
        let Some((nonce, id)) = request.split_once('\t') else { return Ok(()) };
        let Ok(nonce) = nonce.parse::<u32>() else { return Ok(()) };
        if nonce == 0 { return Ok(()) }
        let failed = format!("{nonce}\te");
        #[cfg(target_os = "linux")]
        {
            let desktop = &self.store.desktop;
            if self.conversation_report.is_none() && desktop.advanced_home && desktop.current == id
                && let Some(thread) = desktop.threads.iter()
                    .find(|thread| thread.id == id && conversation_export::fits(thread))
            {
                let callback = self.wire.report_callback(CONVERSATION_EXPORT, nonce);
                let language = desktop.language.clone();
                let stop = self.api.stop.clone();
                let thread = thread.clone();
                if std::thread::Builder::new()
                    .name("conversation-export".into())
                    .spawn(move || callback(conversation_export::save(&thread, &language, &stop)))
                    .is_ok()
                {
                    self.conversation_report = Some(nonce);
                    return Ok(());
                }
            }
        }
        #[cfg(not(target_os = "linux"))]
        let _ = id;
        self.wire.send(CONVERSATION_EXPORT, &failed)
    }

    #[cfg(target_os = "linux")]
    fn start_tool_export(
        &mut self, nonce: u32, prefix: char, save: impl FnOnce(&AtomicBool) -> Result<String> + Send + 'static,
    ) -> bool {
        let callback = self.wire.report_callback(TOOL_LOG, nonce);
        let stop = self.api.stop.clone();
        if std::thread::Builder::new()
            .name("tool-result-export".into())
            .spawn(move || callback(save(&stop)))
            .is_err()
        {
            return false;
        }
        self.tool_report = Some((nonce, prefix));
        true
    }

    fn export_tool_result(&mut self, request: &str, prefix: char) -> Result<()> {
        let Some((nonce, tail)) = request.split_once('\t') else { return Ok(()) };
        let Ok(nonce) = nonce.parse::<u32>() else { return Ok(()) };
        if nonce == 0 { return Ok(()) }
        let Some((thread, reference)) = tail.split_once('\t') else { return Ok(()) };
        #[cfg(target_os = "linux")]
        if self.tool_report.is_none() {
            let started = if prefix == 'z' {
                tool_log::audit_data(&self.store.desktop, thread, reference).ok()
                    .is_some_and(|data| {
                        let thread = thread.to_owned();
                        self.start_tool_export(nonce, prefix, move |stop| {
                            use crate::plans::report::{LocalReport, export_report};
                            export_report(LocalReport::ToolAudit, &thread, &data, stop)
                        })
                    })
            } else if prefix == 'b' {
                reference.parse::<usize>().ok()
                    .and_then(|answer| tool_log::output_folder_data(&self.store.desktop, thread, answer).ok())
                    .is_some_and(|data| self.start_tool_export(nonce, prefix, move |stop| {
                        crate::plans::report::export_guest_folder(&data, stop)
                    }))
            } else if let Some(record) = tool_log::export_record(&self.store.desktop, thread, reference).cloned() {
                let reference = reference.to_owned();
                self.start_tool_export(nonce, prefix, move |stop| {
                    if prefix == 'a' {
                        tool_log::export_guest_file(&record, stop)
                    } else {
                        tool_log::export_file(&record, &reference, stop)
                    }
                })
            } else {
                false
            };
            if started {
                return Ok(());
            }
        }
        #[cfg(not(target_os = "linux"))]
        let _ = (thread, reference);
        self.wire.send(TOOL_LOG, &format!("{prefix}\t{nonce}\te"))
    }

    fn plan_tick(&mut self) -> Result<()> {
        use crate::plans::{Inspection, Product, Reading};
        if let Some(read) = &self.plan_guest_read {
            let result = if self.active_plan(&read.id, read.generation) {
                match self.wire.background_result().or_else(|| {
                    (Instant::now() >= read.until && !self.wire.background_reply_queued())
                        .then(|| Err(anyhow::anyhow!("kernel_reply_unavailable")))
                }) {
                    Some(result) => Some(result),
                    None => return Ok(()),
                }
            } else {
                None
            };
            let read = self.plan_guest_read.take().expect("背景客體讀取仍在等候");
            self.wire.clear_background_read();
            if let Some(result) = result {
                self.finish_plan(
                    &read.id,
                    read.generation,
                    result.map(|output| {
                        Product::Observed(Reading {
                            command: read.command,
                            path: read.path,
                            arguments: Default::default(),
                            output,
                        })
                    }),
                    ReplyUsage::default(),
                )?;
            }
        }
        if self.plan_worker.is_some() {
            return Ok(());
        }
        let Some(i) = self.next_plan_index(chrono::Utc::now().timestamp_millis()) else {
            return Ok(());
        };
        self.plan_cursor = i + 1;
        let p = &self.store.desktop.plans[i];
        if let Some(inspection) = p.inspection.clone() {
            let id = p.id.clone();
            let generation = p.generation;
            return match inspection {
                Inspection::Host(host) => self.start_plan_worker(id, generation, move |stop, _, _| {
                    host.read(&stop).map(|read| Some(Product::Observed(read)))
                }),
                Inspection::HostBatch { calls, readings } => {
                    self.start_plan_worker(id, generation, move |stop, report, _| {
                        crate::agent::HostInspection::read_batch(calls, readings, &stop, report)?;
                        Ok(None)
                    })
                }
                Inspection::Guest { command, path } => {
                    let allowed = Inspection::validate_guest(&command, &path).and_then(|()| {
                        ensure!(
                            self.kernel.iter().any(|t| t.name() == command),
                            "unknown_read_tool"
                        );
                        Ok(())
                    });
                    if let Err(error) = allowed {
                        return self.finish_plan(&id, generation, Err(error), ReplyUsage::default());
                    }
                    self.wire.start_background_read(&command, &path)?;
                    self.plan_guest_read = Some(PlanGuestRead {
                        id,
                        generation,
                        command,
                        path,
                        until: Instant::now() + crate::wire::KERNEL_REPLY_LIMIT,
                    });
                    Ok(())
                }
            };
        }
        let id = p.id.clone();
        let (p, notification) = self.store.update_background_plan(&id, |d| {
            let p = &mut d.plans[i];
            Ok(p.begin().then(|| {
                p.language.clone_from(&d.language);
                p.clone()
            }))
        })?;
        if notification {
            self.notification_added()?;
        }
        let Some(p) = p else { return self.plan_view() };
        let model = if let Some((_, m)) = &self.provider {
            m.background().context("模型未提供背景工作階段")
        } else {
            self.api
                .model(&mut self.store)
                .map(|m| Box::new(m) as Box<dyn Model>)
        };
        let facts = serde_json::json!({"kernel":self.device,"tools":self.kernel.iter().map(Tool::name).filter(|n|crate::plans::READ_TOOLS.contains(n)).collect::<Vec<_>>(),"apps":self.store.desktop.apps.iter().map(|(id,a)|(id,a.installed)).collect::<std::collections::BTreeMap<_,_>>(),"time":chrono::Local::now().to_rfc3339()});
        let memory = self.store.plan_memory_prompt().context(crate::Fault("memory_io"));
        self.start_plan_worker(p.id.clone(), p.generation, move |stop, _, usage| {
            let mut model = model?;
            model.set_cancel(stop);
            model.set_plan_cache_scope(&p.id);
            crate::plans::work_with_memory(model.as_mut(), &p, facts, memory?, usage).map(Some)
        })?;
        self.plan_view()
    }
    fn next_plan_index(&self, now: i64) -> Option<usize> {
        if self.device.is_null() {
            return None;
        }
        let plans = &self.store.desktop.plans;
        let start = self.plan_cursor.min(plans.len());
        (start..plans.len()).chain(0..start).find(|&i| {
            let p = &plans[i];
            // 客體會先通報裝置資訊，待工具清單抵達前仍可執行其他計畫。
            p.runnable()
                && p.retry_at(now).is_none()
                && (self.kernel_catalog_received
                    || !matches!(&p.inspection, Some(crate::plans::Inspection::Guest { .. })))
        })
    }
    fn plan_deadline(&self) -> Option<Instant> {
        if self.plan_worker.is_some() || self.plan_guest_read.is_some() || self.device.is_null() {
            return None;
        }
        let now = Instant::now();
        let wall = chrono::Utc::now().timestamp_millis();
        if self.next_plan_index(wall).is_some() {
            return Some(now);
        }
        let retry = self
            .store
            .desktop
            .plans
            .iter()
            .filter_map(|p| p.retry_at(wall))
            .min()?;
        now.checked_add(Duration::from_millis(retry.saturating_sub(wall) as u64))
    }
    fn plan_worker_ready(&mut self) -> Result<()> {
        use std::sync::mpsc::TryRecvError;

        let Some(worker) = &self.plan_worker else {
            return Ok(());
        };
        let event = match worker.result.try_recv() {
            Ok(event) => event,
            Err(TryRecvError::Empty) => return Ok(()),
            Err(TryRecvError::Disconnected) => {
                PlanWorkerEvent::Finished(Err(anyhow::anyhow!("背景工作中斷")), ReplyUsage::default())
            }
        };
        match event {
            PlanWorkerEvent::Sample(index, read) => {
                let (progress, notification) = self.store.record_background_plan_sample(
                    &worker.id, worker.generation, index, read,
                )?;
                if self.plan_selected == worker.id
                    && let Some(progress) = progress
                {
                    Self::plan_progress_frame(&mut self.wire, &worker.id, progress)?;
                }
                if notification {
                    self.notification_added()?;
                }
            }
            PlanWorkerEvent::Finished(result, usage) => {
                let worker = self.plan_worker.take().expect("背景工作已回傳結果");
                if !self.active_plan(&worker.id, worker.generation) {
                    return Ok(());
                }
                match result {
                    Ok(Some(product)) => {
                        self.finish_plan(&worker.id, worker.generation, Ok(product), usage)?
                    }
                    Err(error) => self.finish_plan(&worker.id, worker.generation, Err(error), usage)?,
                    Ok(None)
                        if self
                            .store
                            .desktop
                            .plans
                            .iter()
                            .any(|p| p.id == worker.id && p.batch_progress().is_some()) =>
                    {
                        self.finish_plan(
                            &worker.id,
                            worker.generation,
                            Err(anyhow::anyhow!("invalid_inspection_result")),
                            usage,
                        )?;
                    }
                    Ok(None) => {}
                }
            }
        }
        Ok(())
    }
    fn active_plan(&self, id: &str, generation: u32) -> bool {
        self.store
            .desktop
            .plans
            .iter()
            .any(|p| p.id == id && p.generation == generation && p.runnable())
    }
    fn finish_plan(
        &mut self,
        id: &str,
        generation: u32,
        result: Result<crate::plans::Product>,
        usage: ReplyUsage,
    ) -> Result<()> {
        let (_, notification) = self.store
            .update_background_plan(id, |d| crate::plans::apply_with_usage(d, id, generation, result, usage))?;
        if notification {
            self.notification_added()?;
        }
        self.sync_dock()?;
        self.plan_view()
    }
    fn start_plan_worker(
        &mut self,
        id: String,
        generation: u32,
        job: impl FnOnce(Arc<AtomicBool>, &mut SampleReporter<'_>, &mut ReplyUsage) -> Result<Option<PlanProduct>>
        + Send
        + 'static,
    ) -> Result<()> {
        let (tx, rx) = std::sync::mpsc::channel();
        let stop = Arc::new(AtomicBool::new(false));
        let job_stop = stop.clone();
        let wake = self.wire.plan_wake();
        std::thread::Builder::new()
            .name("plan-worker".into())
            .spawn(move || {
                // 先釋放結果的傳送端，再喚醒接收端。工作提前中斷也會有通知。
                let wake = wake.arm();
                let tx = tx;
                let mut usage = ReplyUsage::default();
                let result = job(job_stop, &mut |index, read| {
                    tx.send(PlanWorkerEvent::Sample(index, read))?;
                    wake.notify();
                    Ok(())
                }, &mut usage);
                let _ = tx.send(PlanWorkerEvent::Finished(result, usage));
            })?;
        self.plan_worker = Some(PlanWorker {
            id,
            generation,
            stop,
            result: rx,
        });
        Ok(())
    }
    fn manage_memory(&mut self, query: &str) -> Result<()> {
        let (command, arguments) = memory_command(query).ok_or_else(|| fault("memory_invalid"))?;
        let result = if command == "/remember" {
            let (key, text) = arguments.trim_start().split_once(' ')
                .ok_or_else(|| fault("memory_invalid"))?;
            self.store.remember(key, text)
        } else {
            self.store.forget(arguments.trim())
        };
        result.map_err(|error| {
            if status_code(&error) == "api_error" { error.context(crate::Fault("memory_io")) } else { error }
        })?;
        self.wire.send(b'K', "")
    }

    fn memory_panel(&mut self, request: &str) -> Result<()> {
        let Some((version @ ("v1" | "v2" | "v3"), fields)) = request.split_once('\t') else { return Ok(()) };
        let Some((serial, command)) = fields.split_once('\t') else {
            return Ok(());
        };
        let Ok(serial) = serial.parse::<u32>() else { return Ok(()) };
        if serial == 0 { return Ok(()) }
        #[cfg(target_os = "linux")]
        if version == "v3" && command == "backup" {
            if self.memory_report.is_none() && let Ok(data) = self.store.memory_backup() {
                let callback = self.wire.report_callback(MEMORY_PANEL, serial);
                let stop = self.api.stop.clone();
                if std::thread::Builder::new().name("memory-backup".into())
                    .spawn(move || callback(crate::plans::report::export_memory_backup(&data, &stop))).is_ok()
                {
                    self.memory_report = Some(serial);
                    return Ok(());
                }
            }
            return self.wire.send(MEMORY_PANEL, &format!("{serial}\te"));
        }
        let parse_filter = || {
            let Some(fields) = command.strip_prefix("filter\t") else { return Ok((None, command)) };
            ensure!(version == "v3", fault("memory_query_invalid"));
            let (query, command) = fields.split_once('\t').ok_or_else(|| fault("memory_query_invalid"))?;
            Ok((crate::store::memory_search_pattern(query)?, command))
        };
        let (pattern, command) = match parse_filter() {
            Ok(values) => values,
            Err(error) => return self.wire.send(MEMORY_PANEL, &format!("v1\t{serial}\t{}\n", status_code(&error))),
        };
        let result = (|| {
            if command == "list" {
                return Ok(());
            }
            if let Some((setting, value)) = command.split_once('\t')
                && matches!(setting, "plans" | "chats") {
                ensure!(matches!(value, "0" | "1"), fault("memory_invalid"));
                return match (version, setting) {
                    ("v2" | "v3", "plans") => self.store.set_plans_use_memory(value == "1"),
                    ("v3", "chats") => self.store.set_chats_use_memory(value == "1"),
                    _ => Err(fault("memory_invalid")),
                };
            }
            let mut fields = command.splitn(4, '\t');
            let operation = fields.next();
            let invalid = || fault("memory_invalid");
            let key = fields.next().ok_or_else(invalid)?;
            let revision = fields.next().ok_or_else(invalid)?;
            ensure!(
                revision == "-" || revision.len() == 64 && revision.bytes().all(|b| b.is_ascii_hexdigit()),
                invalid()
            );
            match (operation, fields.next()) {
                (Some("set"), Some(text)) => self.store.edit_memory(key, revision, Some(text)),
                (Some("remove"), None) if revision != "-" => self.store.edit_memory(key, revision, None),
                _ => Err(invalid()),
            }
        })();
        if let Err(error) = result {
            let code = status_code(&error);
            let code = if code == "api_error" { "memory_io" } else { code };
            return self.wire.send(MEMORY_PANEL, &format!("v1\t{serial}\t{code}\n"));
        }
        let Ok(entries) = self.store.memory_entries(pattern.as_ref()) else {
            return self.wire.send(MEMORY_PANEL, &format!("v1\t{serial}\tmemory_io\n"));
        };
        let mut reply = if version != "v1" {
            let Ok(enabled) = self.store.plans_use_memory() else {
                return self.wire.send(MEMORY_PANEL, &format!("v1\t{serial}\tmemory_io\n"));
            };
            if version == "v3" {
                let Ok(chats) = self.store.chats_use_memory() else {
                    return self.wire.send(MEMORY_PANEL, &format!("v1\t{serial}\tmemory_io\n"));
                };
                format!("v3\t{serial}\tok\t{}\t{}\n", u8::from(enabled), u8::from(chats))
            } else { format!("v2\t{serial}\tok\t{}\n", u8::from(enabled)) }
        } else { format!("v1\t{serial}\tok\n") };
        for (key, revision, text) in entries {
            // 內容按 UTF-8 位元組取出，可保留內含的換行和 Tab。
            write!(reply, "{key}\t{revision}\t{}\n{text}\n", text.len())?;
        }
        self.wire.send(MEMORY_PANEL, &reply)
    }

    fn query(&mut self, q: &str) -> Result<()> {
        if q.trim().is_empty() {
            return Ok(());
        }
        self.refresh_provider()?;
        self.require_prompt_provider(q)?;
        for (prefix, run) in [("/plan ", false), ("/task ", true)] {
            if let Some(goal) = q.strip_prefix(prefix) {
                self.plan_create(goal, run)?;
                return self.wire.send(b'K', "");
            }
        }
        let thread = self.store.desktop.active()?.id.clone();
        let pending = self.journal_prompt(thread, q)?;
        self.reply(pending, true, None)
    }

    fn journal_prompt(&mut self, thread: String, prompt: &str) -> Result<PendingReply> {
        self.store.begin_reply(
            thread,
            Message {
                role: "user".into(),
                content: prompt.into(),
            },
        )
    }

    #[cfg(any(target_os = "linux", test))]
    fn prepare_desktop_reply(
        &mut self, thread: &str, prompt: &str, new: bool, fork: Option<(&str, usize)>, native_schema: bool,
    ) -> Result<PendingReply> {
        ensure!(self.record_until.is_none(), fault("reply_busy"));
        self.refresh_provider()?;
        if native_schema {
            self.require_reply_provider()?;
            ensure!(self.provider.as_ref().is_none_or(|(_, model)| model.supports_output_schema())
                && PlanCommand::parse(prompt).is_none(), fault("reply_schema_unsupported"));
            #[cfg(target_os = "linux")]
            ensure!(!images::matches(prompt), fault("reply_schema_unsupported"));
        }
        if new {
            ensure!(thread.len() == 22 && thread.bytes().all(|byte| byte.is_ascii_digit() || matches!(byte, b'a'..=b'f')),
                fault("reply_thread_changed"));
            ensure!(self.store.desktop.threads.iter().all(|candidate| candidate.id != thread), fault("reply_thread_changed"));
            let branch = if let Some((id, message)) = fork {
                let source = self.store.desktop.sidebar_threads().find(|source| source.id == id)
                    .filter(|_| conversation_search::valid_id(id)).ok_or_else(|| fault("reply_thread_changed"))?;
                Some(source.fork(thread.into(), message, self.branch_title(&source.title), true)
                    .map_err(|_| fault("reply_fork_message"))?)
            } else { None };
            self.require_prompt_provider(prompt)?;
            let question = Message { role: "user".into(), content: prompt.into() };
            let pending = match branch {
                Some(branch) => self.store.begin_thread_reply(branch, question)?,
                None => self.store.begin_new_thread_reply(thread, question)?,
            };
            self.open_conversation_hit(&format!("{thread}\t0"), true)?;
            return Ok(pending);
        }
        ensure!(conversation_search::valid_id(thread) &&
            self.store.desktop.sidebar_threads().any(|candidate| candidate.id == thread),
            fault("reply_thread_changed"));
        self.require_prompt_provider(prompt)?;
        let pending = self.journal_prompt(thread.to_owned(), prompt)?;
        if (self.store.desktop.current != thread || self.store.desktop.home_mode() != HomeMode::Agent)
            && let Err(error) = self.open_conversation_hit(&format!("{thread}\t0"), true)
        {
            self.store.discard_reply()?;
            return Err(error);
        }
        Ok(pending)
    }

    #[cfg(any(target_os = "linux", test))]
    fn run_desktop_reply(&mut self, pending: PendingReply, schema: Option<&ReplySchema>) -> Result<()> {
        let result = self.reply(pending, false, schema);
        self.sync_dock()?;
        if !self.api.stop.load(Ordering::Acquire) {
            self.report_operation(&result, true, "ready")?;
            self.wire.send(b'&', "")?;
        }
        Ok(())
    }

    #[cfg(any(target_os = "linux", test))]
    fn can_dispatch_followup(&self) -> bool {
        self.followups_enabled && self.record_until.is_none() && self.store.desktop.home_mode() == HomeMode::Agent
            && !self.conversation_bounds.is_some_and(|bounds| bounds.newer)
            && !self.api.stop.load(Ordering::Acquire) && self.require_reply_provider().is_ok()
    }

    #[cfg(any(target_os = "linux", test))]
    fn publish_followups(&mut self, allow_dispatch: bool) -> Result<()> {
        use crate::wire::REPLY_FOLLOWUP;
        if self.followups_enabled {
            let ready = allow_dispatch && self.can_dispatch_followup();
            let summary = self.wire.with_followups(|queue| queue.summary(&self.store, ready));
            if let Ok(Some(state)) = summary {
                self.wire.send(REPLY_FOLLOWUP, &state)?;
            } else if summary.is_err() {
                self.wire.send(REPLY_FOLLOWUP, "unavailable")?;
            }
        }
        Ok(())
    }

    #[cfg(any(target_os = "linux", test))]
    fn handle_followup(&mut self, value: &str) -> Result<()> {
        if value == "enable" {
            self.followups_enabled = true;
            self.wire.send(crate::wire::REPLY_FOLLOWUP, "v1")?;
            self.wire.send(crate::wire::REPLY_FOLLOWUP, "manage-v1")?;
            return self.publish_followups(true);
        }
        if value == "refresh" {
            return self.publish_followups(true);
        }
        let mut fields = value.split('\t');
        let (Some("dispatch"), Some(deadline), Some(thread), Some(run), None) =
            (fields.next(), fields.next(), fields.next(), fields.next(), fields.next()) else { return Ok(()); };
        if !self.can_dispatch_followup() || self.store.desktop.current != thread || !valid_desktop_request_deadline(deadline)
            || !crate::store::followups::valid_run(run)
        {
            return self.publish_followups(true);
        }
        let pending = self.wire.with_followups(|queue| queue.start(&mut self.store, run));
        match pending {
            Ok(Some(Some(pending))) => {
                self.wire.send(b'&', "Q")?;
                self.publish_followups(false)?;
                self.run_desktop_reply(pending, None)
            }
            Ok(_) => self.publish_followups(true),
            Err(error) => {
                self.store.recover_reply()?;
                self.open_thread()?;
                Err(error)
            }
        }
    }

    fn require_prompt_provider(&self, _prompt: &str) -> Result<()> {
        #[cfg(target_os = "linux")]
        if images::matches(_prompt) { return Ok(()); }
        if PlanCommand::parse(_prompt).is_some() { return Ok(()); }
        self.require_reply_provider()
    }

    fn require_reply_provider(&self) -> Result<()> {
        if self.provider.is_none() && self.store.identity.tokens.access_token.is_empty() {
            return Err(fault("needs_login"));
        }
        Ok(())
    }
    fn prepare_reply_resume(&mut self, thread: &str, run: &str, open: bool) -> Result<PendingReply> {
        if self.record_until.is_some() {
            return Err(fault("reply_busy"));
        }
        ensure!(open || self.store.desktop.current == thread, fault("reply_thread_changed"));
        let question = self.store.desktop.threads.iter().find(|candidate| {
            candidate.id == thread && !candidate.archived && candidate.resumable_run() == Some(run)
        }).and_then(|t| t.messages.last()).ok_or_else(|| fault("reply_resume_stale"))?;
        if PlanCommand::parse(&question.content).is_none() {
            self.require_reply_provider()?;
        }
        let pending = self.store.begin_reply_resume(thread, run)?.ok_or_else(|| fault("reply_resume_stale"))?;
        if open && let Err(error) = self.open_conversation_hit(&format!("{thread}\t0"), true) {
            // 尚未開始模型回覆，原先的待接續紀錄仍保留在對話內。
            self.store.discard_reply()?;
            return Err(error);
        }
        Ok(pending)
    }

    fn resume_reply(&mut self, selection: &str) -> Result<()> {
        if let Some((action @ ("park" | "restore"), target)) = selection.split_once('\t') {
            if let Some((thread, run)) = target.split_once('\t')
                && thread == self.store.desktop.current
            {
                self.set_reply_parked(thread, run, action == "park")?;
            }
            return self.publish_reply_resume();
        }
        let Some((thread, run)) = selection.split_once('\t') else {
            return self.publish_reply_resume();
        };
        match self.prepare_reply_resume(thread, run, false) {
            Ok(pending) => self.reply(pending, false, None),
            Err(error) if matches!(status_code(&error), "reply_thread_changed" | "reply_resume_stale" | "reply_busy") => {
                self.publish_reply_resume()
            }
            Err(error) => Err(error),
        }
    }

    fn set_reply_parked(&mut self, thread: &str, run: &str, parked: bool) -> Result<bool> {
        ensure!(self.record_until.is_none(), fault("reply_busy"));
        ensure!(conversation_search::valid_id(thread), "對話識別碼無效");
        let run = uuid::Uuid::parse_str(run).context("執行識別碼無效")?;
        self.store.set_reply_parked(thread, &run.to_string(), parked)
    }
    fn reply(&mut self, mut pending: PendingReply, clear_draft: bool, schema: Option<&ReplySchema>) -> Result<()> {
        let notices_before = self.store.desktop.notifications.last_id();
        let resumed = pending.is_resume();
        if self.conversation_bounds.is_some_and(|bounds| bounds.newer) {
            self.open_thread()?;
        }
        self.conversation_bounds = None;
        self.wire.send(b'S', "working")?;
        if !resumed {
            self.wire.send(b'u', &pending.question.content)?;
        }
        let plans_before = self.store.desktop.plans.len();
        let (answer, usage, elapsed) = loop {
            let started = Instant::now();
            let (answer, instruction, usage) = self.answer(&pending.question, None, Some(&pending), clear_draft, schema);
            let elapsed = started.elapsed();
            let Some(instruction) = instruction else { break (answer, usage, elapsed); };
            self.wire.send(b'E', "")?;
            let (thread, run) = match self.store.steer_reply(pending,instruction.text,elapsed) {
                Ok(saved) => saved,
                Err(error) => {
                    self.open_thread()?;
                    return Err(error);
                }
            };
            let receipt = match instruction.cli_ticket {
                Some(ticket) => format!("saved-cli\t{ticket}"),
                None => format!("saved\t{}",instruction.answer_id),
            };
            self.wire.send(REPLY_INSTRUCTION,&receipt)?;
            self.open_thread()?;
            pending = self.store.begin_reply_resume(&thread,&run)?.context("找不到待接續的回覆")?;
        };
        let recovered_tools = if answer.is_err() {
            self.store.recover_reply_tools(&pending)
        } else {
            Ok(())
        };
        let waiting = if answer.is_err() {
            self.store.pending_reply_question(&pending.run).map(|question| question.is_some())
        } else {
            Ok(false)
        };
        let disconnected = answer.as_ref().err().and_then(|error| error.downcast_ref::<io::Error>())
            .is_some_and(|error| matches!(error.kind(), io::ErrorKind::BrokenPipe | io::ErrorKind::ConnectionReset | io::ErrorKind::NotConnected));
        let failed = answer.is_err() && !self.api.stop.load(Ordering::Acquire);
        #[cfg(target_os = "linux")]
        let clear_draft = clear_draft && !(answer.is_err() && images::matches(&pending.question.content));
        let preserve = recovered_tools.is_ok() && (waiting.as_ref().is_ok_and(|&found| found) ||
            (failed && (!clear_draft || self.wire.reply_instructions_enabled() ||
                self.store.desktop.observations.iter().rev()
                    .take_while(|record| record.run == pending.run)
                    .any(|record| !record.not_dispatched))));
        let ended = |error: &anyhow::Error| {
            let code = status_code(error);
            if code == "reply_stopped" {
                AttemptEnd::now(AttemptState::Interrupted, elapsed, None)
            } else {
                AttemptEnd::now(AttemptState::Failed, elapsed, Some(code))
            }
        };
        let mut retired = None;
        let saved = match answer {
            Ok(out) => self.store.finish_reply_with_usage(pending, out, usage, elapsed).map(|()| None),
            // 保存這次嘗試，初次提問才需要補入訊息。
            Err(error) if preserve => self.store.recover_reply_with_end(
                (failed && !disconnected).then(|| (pending.run.as_str(), ended(&error)))
            ).map(|()| Some(error)),
            Err(error) => {
                if failed && !disconnected && recovered_tools.is_ok() && waiting.is_ok() {
                    retired = Some((pending, ended(&error)));
                }
                Err(error)
            }
        };
        self.wire.send(b'E', "")?;
        self.open_thread()?;
        if let Some((pending, end)) = retired {
            self.store.retire_reply(&pending, end)?;
        }
        recovered_tools?;
        waiting?;
        if self.reply_notices && self.store.desktop.notifications.last_id() != notices_before {
            self.notification_added()?;
        }
        let failure = saved?;
        if failure.is_none() {
            self.publish_delivered_read_state()?;
        }
        if failure.is_none() && self.store.desktop.plans.len() > plans_before {
            self.plan_selected = self.store.desktop.plans.last().unwrap().id.clone();
            self.plan_page = 0;
            self.wire.send(b'{', "open")?;
            self.plan_view()?;
        }
        if clear_draft {
            self.wire.send(b'K', "")?;
        }
        self.threads()?;
        failure.map_or(Ok(()), Err)
    }
    fn answer(
        &mut self,
        question: &Message,
        until: Option<Instant>,
        pending: Option<&PendingReply>,
        clear_draft: bool,
        schema: Option<&ReplySchema>,
    ) -> (Result<String>, Option<ReplyInstruction>, Option<ReplyUsage>) {
        let saved = pending.map(PendingReply::identity);
        let stop = match self.wire.begin_answer(until.is_some(), saved) {
            Ok(stop) => stop,
            Err(error) => return (Err(error), None, None),
        };
        let mut usage = None;
        let result = (|| {
            #[cfg(target_os = "linux")]
            let image_request = until.is_none() && images::matches(&question.content);
            #[cfg(not(target_os = "linux"))]
            let image_request = false;
            // 生圖不接受中途指令，完成後再清空提示與附件。
            if let Some(pending) = pending && !image_request {
                self.wire.offer_reply_instruction(clear_draft && !pending.is_resume())?;
            }
            if stop.load(Ordering::Acquire) {
                return Err(fault("reply_stopped"));
            }
            if let Some((thread, _)) = saved
                && until.is_none()
                && let Some(command) = PlanCommand::parse(&question.content)
            {
                let desktop = &self.store.desktop;
                return command.reply(&desktop.plans, thread, &desktop.language);
            }
            #[cfg(target_os = "linux")]
            if pending.is_some() && image_request
                && let Some(answer) = images::answer(&question.content, self.store.desktop.active()?, self.store.followup_directory(), &stop, self.provider.as_ref().map(|(_, model)| model.as_ref()))
            {
                return answer.map_err(|error| match status_code(&error) {
                    "chat_source_access" | "chat_source_invalid" | "out_of_memory" => error,
                    _ => error.context(crate::Fault("chat_image_failed")),
                });
            }
            let mut account;
            let model: &mut dyn Model = if let Some((_, model)) = &mut self.provider {
                model.as_mut()
            } else {
                account = self
                    .api
                    .model_for_answer(&mut self.store, until, Some(stop.clone()))?;
                &mut account
            };
            if until.is_some() {
                self.mic.prepare_speech(
                    &self.store.desktop.language,
                    self.store.desktop.speech_rate.clamp(50, 150),
                );
            }
            let mut summary_usage = ReplyUsage::default();
            if pending.is_some_and(|p| !p.is_resume()) && until.is_none() && !image_request
                && self.store.desktop.active()?.auto_compact && !crate::models::provider::free_hand()
            {
                context_compaction::before_reply(&mut self.store, &mut self.wire, model, question,
                    &stop, &mut summary_usage)?;
            }
            let mut agent = Agent::new(&mut self.store, &mut self.wire, &self.device, &self.kernel)
                .with_stop(&stop);
            if let Some(pending) = pending {
                agent = agent.with_run(&pending.run).track_reply_preview();
                if pending.is_resume() {
                    agent = agent.resume_saved_question();
                }
            }
            if let Some(until) = until {
                let chat = self.temporary.as_ref().context("臨時對話已結束")?;
                agent = agent.temporary_with_history(until, &chat.messages);
            }
            model.set_deadline(until);
            model.set_cancel(stop.clone());
            model.set_cache_scope(saved.map(|(thread, _)| thread));
            #[cfg(target_os = "linux")]
            if let Some(pending) = pending {
                model.set_summary_sink(Some(public_summary::sink(&pending.run)));
            }
            model.set_output_schema(schema.map(ReplySchema::value));
            let result = agent.answer_message(model, question);
            model.set_output_schema(None);
            #[cfg(target_os = "linux")]
            model.set_summary_sink(None);
            usage = agent.reply_usage();
            if summary_usage.rounds != 0 {
                usage.get_or_insert_with(ReplyUsage::default).merge(&summary_usage);
            }
            if result.is_err() || stop.load(Ordering::Acquire) {
                agent.flush_reply_preview();
            }
            model.set_deadline(None);
            model.clear_cancel();
            model.set_cache_scope(None);
            result
        })();
        match self.wire.finish_answer() {
            Ok(end) if end.stopped => (Err(fault("reply_stopped")), end.instruction, None),
            Ok(_) => (result, None, usage),
            Err(error) => (Err(error), None, None),
        }
    }
    fn expire(&mut self, now: Instant) -> Result<()> {
        if self
            .temporary
            .as_ref()
            .is_some_and(|chat| chat.remaining(now).is_zero())
        {
            self.temporary = None;
            self.mic.silence();
            self.wire.send(b';', "")?;
        }
        Ok(())
    }
    fn temporary_query(&mut self, q: String) -> Result<()> {
        self.refresh_provider()?;
        if q.trim().is_empty() {
            return Err(fault("no_speech"));
        }
        let now = Instant::now();
        self.expire(now)?;
        if self.temporary.is_none() {
            self.temporary = Some(TemporaryChat::new(TEMP_LIFETIME)?);
        }
        let chat = self.temporary.as_ref().unwrap();
        let until = now + chat.remaining(now);
        let question = Message {
            role: "user".into(),
            content: q,
        };
        self.wire.send(
            b';',
            &until
                .saturating_duration_since(Instant::now())
                .as_millis()
                .to_string(),
        )?;
        self.wire.send(b'(', &question.content)?;
        self.wire.send(b'S', "working")?;
        let (answer, _, _) = self.answer(&question, Some(until), None, false, None);
        if self.wire.clear_requested() {
            self.mic.silence();
            self.temporary = None;
            return Ok(());
        }
        if answer.is_err() {
            self.mic.silence();
            self.wire.send(b'_', "")?;
        }
        self.expire(Instant::now())?;
        if let Some(chat) = &mut self.temporary {
            let reply = Message {
                role: "assistant".into(),
                content: answer?,
            };
            self.wire.send_text(b'_', b')', &reply.content)?;
            let speech = self.mic.speak(
                &reply.content,
                &self.store.desktop.language,
                self.store.desktop.speech_rate.clamp(50, 150),
            );
            chat.messages
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .extend([question, reply]);
            speech?;
        }
        Ok(())
    }
    fn temporary_playback(&mut self, action: &str) -> Result<()> {
        if self.store.desktop.home_mode() != HomeMode::Conversation || self.record_until.is_some() {
            return Ok(());
        }
        match action {
            "stop" => self.mic.silence(),
            "replay" if !self.mic.playback_pending() => {
                self.expire(Instant::now())?;
                let Some(chat) = &self.temporary else {
                    return Ok(());
                };
                let messages = chat.messages.lock().unwrap_or_else(|e| e.into_inner());
                if let Some(reply) = messages.last().filter(|message| message.role == "assistant") {
                    self.mic.speak(
                        &reply.content,
                        &self.store.desktop.language,
                        self.store.desktop.speech_rate.clamp(50, 150),
                    )?;
                }
            }
            _ => {}
        }
        Ok(())
    }
    fn cancel_recording(&mut self) -> Result<()> {
        self.mic.silence();
        if self.record_until.take().is_some() {
            self.mic.cancel();
            self.wire.send(b'P', "0")?;
            self.wire.send(b'S', "ready")?;
        }
        self.simple_recording = false;
        Ok(())
    }
    fn voice(&mut self, language: &str, simple: bool) -> Result<()> {
        let expected = if simple { HomeMode::Conversation } else { HomeMode::Agent };
        if self.store.desktop.home_mode() != expected {
            return Ok(());
        }
        if simple && (language == "stop") != self.record_until.is_some() {
            return Ok(());
        }
        if self.record_until.take().is_some() {
            let temporary = std::mem::take(&mut self.simple_recording);
            self.wire.send(b'P', "1")?;
            self.wire.send(b'S', "decoding")?;
            let text = self.mic.stop().map_err(|e| {
                if status_code(&e) == "no_speech" {
                    e
                } else {
                    fault("voice_error")
                }
            })?;
            if temporary {
                self.temporary_query(text)
            } else {
                self.wire.send(b'V', &text)
            }
        } else {
            if simple
                && self.provider.is_none()
                && self.store.identity.tokens.access_token.is_empty()
            {
                return Err(fault("needs_login"));
            }
            self.mic.silence();
            self.mic.start(language).map_err(|e| {
                if status_code(&e) == "mic_unavailable" {
                    e
                } else {
                    fault("voice_error")
                }
            })?;
            self.simple_recording = simple;
            self.meter_at = Instant::now();
            self.record_until = Some(Instant::now() + Duration::from_secs(60));
            self.wire.send(b'S', "recording")?;
            self.wire.send(b'P', "R")
        }
    }
    fn import_app(&mut self, raw: &str) -> Result<()> {
        let manifest = apps::parse(raw).map_err(|_| fault("app_error"))?;
        self.store
            .update(|desktop| desktop.design(manifest))
            .map_err(|_| fault("app_error"))?;
        self.catalog(self.page)?;
        self.wire.send(b'S', "app_imported")
    }

    fn handle(&mut self, Frame(k, v): &Frame) -> Result<()> {
        match *k {
            GLOBAL_MEMORY => self.manage_memory(v)?,
            MEMORY_PANEL => self.memory_panel(v)?,
            #[cfg(any(target_os = "linux", test))]
            crate::wire::DESKTOP_PLAN_CONTROL => self.desktop_control(v)?,
            #[cfg(any(target_os = "linux", test))]
            crate::wire::REPLY_FOLLOWUP => self.handle_followup(v)?,
            crate::wire::INPUT_METHOD => {
                let (locale, method) = v.split_once('\t').context("輸入法設定格式錯誤")?;
                ensure!(valid_language(locale) && valid_input_method(method), "無效的語言或輸入法");
                let mut methods = self.store.desktop.input_methods.clone();
                methods.insert(locale.to_owned(), method.to_owned());
                self.store.set_desktop_field(|desktop| &mut desktop.input_methods, methods)?;
            }
            HOME_APPEARANCE => {
                let saved = match ConversationAppearance::parse(v) {
                    Some(choice) => self.store.set_desktop_field(
                        |desktop| &mut desktop.conversation_appearance,
                        choice,
                    ),
                    None => Ok(()),
                };
                self.wire.send(
                    HOME_APPEARANCE,
                    self.store.desktop.conversation_appearance.name(),
                )?;
                saved?;
            }
            HOME_PLAYBACK => self.temporary_playback(v)?,
            CONVERSATION_EDIT if v.starts_with("desktop-ask\t") || v.starts_with("desktop-select\t") => {
                let request = if let Some(rest) = v.strip_prefix("desktop-select\t") {
                    let (name, request) = rest.split_once('\t').context("invalid_request")?;
                    ensure!(request.split_once('\t').is_some_and(|(_, text)| !text.trim().is_empty()), "invalid_request");
                    let result = self.activate_desktop_model(name);
                    self.publish_chat_model()?;
                    result.context(crate::Fault("chat_model_unavailable"))?;
                    request
                } else { &v["desktop-ask\t".len()..] };
                let (level, prompt) = request.split_once('\t').context("invalid_request")?;
                self.refresh_provider()?;
                // 送出與點選之間模型可能已切換。失效選項回到自動，保留原提問。
                let effort = self.provider.as_ref()
                    .filter(|(_, model)| model.supports_effort(level)).map(|_| level);
                if effort.is_none() && v.starts_with("desktop-ask\t") { self.publish_chat_model()?; }
                if let Some((_, model)) = &mut self.provider { model.set_effort(effort); }
                let result = self.query(prompt);
                if let Some((_, model)) = &mut self.provider { model.set_effort(None); }
                self.sync_dock()?;
                result?;
            }
            CONVERSATION_EDIT => self.edit_thread(v)?,
            CONVERSATION_EXPORT => self.export_conversation(v)?,
            NOTIFICATIONS => self.notification_command(v)?,
            TOOL_LOG if v.starts_with("x\t") => self.export_tool_result(&v[2..], 'x')?,
            TOOL_LOG if v.starts_with("a\t") => self.export_tool_result(&v[2..], 'a')?,
            TOOL_LOG if v.starts_with("b\t") => self.export_tool_result(&v[2..], 'b')?,
            #[cfg(target_os = "linux")]
            TOOL_LOG if v == "z\tprobe" => self.wire.send(TOOL_LOG, "z\tcapability")?,
            TOOL_LOG if v.starts_with("z\t") => self.export_tool_result(&v[2..], 'z')?,
            TOOL_LOG => {
                let page = if matches!(v.as_bytes(), [b'c' | b'm' | b'p' | b'k', b'\t', ..]) {
                    crate::agent::tool_catalog_frame(
                        v, &self.kernel, self.device["kernel"].as_str() == Some("Linux"),
                    )
                } else {
                    tool_log::page(&self.store.desktop, v)
                };
                if let Some(page) = page {
                    self.wire.send(TOOL_LOG, &page)?;
                }
            }
            PLAN_EVIDENCE => {
                if let Some(page) =
                    crate::plans::evidence_view_frame(&self.store.desktop, &self.plan_selected, v)
                {
                    self.wire.send(PLAN_EVIDENCE, &page)?;
                }
            }
            b'H' if self.native_provider && v == "harness-reload" => {
                self.publish_harness_mode()?;
            }
            b'H' if self.native_provider && v == "provider-reload" => {
                self.load_linux_provider()?;
                self.publish_chat_model()?;
                #[cfg(any(target_os = "linux", test))]
                self.publish_followups(true)?;
            }
            b'H' => {
                self.cancel_recording()?;
                self.refresh()?;
            }
            b'@' => {
                if let Some(mode) = HomeMode::from_wire(v) {
                    self.cancel_recording()?;
                    self.store.set_home_mode(mode)?;
                    self.wire.send(b'@', mode.wire())?;
                    #[cfg(any(target_os = "linux", test))]
                    self.publish_followups(true)?;
                }
            }
            b'M' => self.device = serde_json::from_str(v)?,
            b't' => {
                self.kernel = kernel_tools(v)?;
                self.kernel_catalog_received = true;
            }
            b'G' | b'J' if valid_language(v) || (*k == b'J' && v == "system") => {
                if *k == b'G' {
                    if self.store.desktop.language != *v {
                        self.mic.silence();
                    }
                    self.store.set_desktop_field(|desktop| &mut desktop.language, v.clone())?;
                    self.sync_dock()?;
                } else {
                    self.store.set_desktop_field(|desktop| &mut desktop.voice, v.clone())?;
                }
            }
            b'>' => {
                if let Ok(rate @ 50..=150) = v.parse::<u16>() {
                    self.store.set_desktop_field(|desktop| &mut desktop.speech_rate, rate)?;
                }
                self.wire.send(
                    b'>',
                    &self.store.desktop.speech_rate.clamp(50, 150).to_string(),
                )?;
            }
            b'<' => {
                match v.as_str() {
                    "next" => self.thread_page = self.thread_page.saturating_add(1),
                    "prev" => self.thread_page = self.thread_page.saturating_sub(1),
                    _ => {
                        if let Ok(rows @ 1..=10) = v.parse() {
                            self.thread_rows = rows;
                        }
                    }
                }
                self.threads()?;
            }
            b';' if v.is_empty() => {
                self.wire.acknowledge_clear();
                if self.store.desktop.home_mode() == HomeMode::Conversation {
                    self.cancel_recording()?;
                    self.temporary = None;
                    self.wire.send(b'S', "ready")?;
                }
                self.wire.send(b';', "")?;
            }
            b'z' => self.remove_conversation(v)?,
            b'N' | b'O' => {
                if *k == b'N' {
                    self.store.update(|d| {
                        d.new_thread();
                        Ok(())
                    })?;
                } else {
                    self.store.select_thread(v)?;
                }
                self.thread_page = self.store.desktop.sidebar_threads()
                    .position(|thread| thread.id == self.store.desktop.current).unwrap_or_default() / self.thread_rows;
                self.open_thread()?;
                self.threads()?;
                self.wire.send(b'K', "navigation")?;
            }
            b'U' => open_url("https://chatgpt.com/settings/usage")?,
            b'g' => {
                let d = &self.store.desktop;
                let replies = d
                    .threads
                    .iter()
                    .flat_map(|t| &t.messages)
                    .filter(|m| m.role == "assistant")
                    .count();
                let mut report = format!("{}\t{}\t{}", d.threads.len(), replies, d.observations.len());
                let mut measured = None;
                let mut total = None;
                let mut recalled = None;
                let mut compression = None;
                let mut performance = None;
                let mut latest_output = None;
                let mut total_output = None;
                if let Some((serial, draft)) = v.strip_prefix("v1\t").and_then(|v| v.split_once('\t'))
                    && let Ok(serial) = serial.parse::<u32>()
                    && serial != 0
                    && let Ok(thread) = d.active()
                {
                    use std::fmt::Write as _;
                    let budget = self.provider.as_ref().and_then(|(_, model)| model.dialogue_byte_budget())
                        .unwrap_or(crate::agent::DIALOGUE_WINDOW_BYTES);
                    let memory = self.store.global_memory_prompt().context(crate::Fault("memory_io"))?;
                    let context = crate::agent::conversation_context(&thread.messages, draft, budget,
                        memory.as_ref(), thread.checkpoint())?;
                    write!(report, "\tv1\t{serial}\t{}\t{}\t{}\t{}\t{}",
                           context.history_messages, context.retained_history_messages,
                           context.dialogue_bytes, context.budget_bytes, u8::from(context.draft_included))?;
                    if let Some(usage) = &thread.last_reply_usage {
                        measured = Some(usage.frame("v1", serial));
                        latest_output = usage.output_frame("output-v1", serial);
                        performance = usage.inference.as_ref().and_then(|sample| sample.frame(serial));
                    }
                    if let Some(usage) = thread.conversation_usage() {
                        total = Some(usage.frame("total-v1", serial));
                        total_output = usage.output_frame("total-output-v1", serial);
                    }
                    if thread.auto_compact || context.compacted_through.is_some() {
                        compression = Some(format!("compact-v1\t{serial}\t{}\t{}\t{}",
                            u8::from(thread.auto_compact), context.summarized_history_messages,
                            u8::from(context.compacted_through.is_some())));
                    }
                    if context.recalled_history_messages > 0 {
                        recalled = Some(format!("recall-v1\t{serial}\t{}", context.recalled_history_messages));
                    }
                }
                self.wire.send(b'g', &report)?;
                for frame in [measured, total, recalled, performance, latest_output, total_output, compression].into_iter().flatten() {
                    self.wire.send(PROMPT_USAGE, &frame)?;
                }
            }
            b'A' => {
                self.wire.send(b'S', "login")?;
                self.api
                    .login(&mut self.store, open_url)
                    .map_err(|_| fault("auth_error"))?;
                self.refresh()?;
                if !granted(&self.store.identity.tokens.scope) {
                    return Err(fault("plan_error"));
                }
            }
            b'X' => {
                self.cancel_recording()?;
                self.temporary = None;
                self.wire.send(b';', "")?;
                if self.store.desktop.plans.iter().any(|p| p.runnable()) {
                    self.store.update(|d| {
                        for p in &mut d.plans {
                            if p.runnable() {
                                p.command("pause")?
                            }
                        }
                        Ok(())
                    })?;
                    if let Some(worker) = &self.plan_worker {
                        worker.stop.store(true, Ordering::Release);
                    }
                    self.plan_view()?;
                }
                let result = self.api.logout(&mut self.store);
                self.refresh()?;
                result?;
            }
            b'{' => self.plan_command(v)?,
            b'Q' | REPLY_RESUME => {
                let result = if *k == REPLY_RESUME {
                    self.resume_reply(v)
                } else {
                    self.query(v)
                };
                self.sync_dock()?;
                result?;
            }
            b'V' | b'?' => {
                let result = self.voice(v, *k == b'?');
                self.sync_dock()?;
                result?;
            }
            b'F' => {
                self.catalog_request = match v.strip_prefix("C\t") {
                    Some(query) => Some(CatalogRequest::parse(query).context("invalid_app_catalog")?),
                    None => None,
                };
                self.catalog(v.parse().unwrap_or_default())?;
            }
            b'I' | b'Z' => {
                self.store
                    .update(|d| d.install(v, *k == b'I'))
                    .map_err(|_| fault("app_error"))?;
                self.catalog(self.page)?;
            }
            b'L' => self.render(v)?,
            crate::wire::APP_LAUNCHER => {
                if let Some(selection) = v.strip_prefix("open-chat\t") {
                    self.open_conversation_hit(selection, false)?;
                } else if let Some(request) = v.strip_prefix("chat-page\t") {
                    self.history_command(request)?;
                } else if let Some((serial, id)) = v.strip_prefix("restore-chat\t").and_then(|value| value.split_once('\t')) {
                    if let Ok(serial @ 1..) = serial.parse::<u32>() {
                        let status = self.set_thread_archived(id, false)?;
                        self.wire.send(crate::wire::APP_LAUNCHER, &format!("restore-result\t{serial}\t{status}"))?;
                    }
                } else if v == "chat-latest" {
                    self.open_thread()?;
                } else if let Some((mode, request)) = v.split_once('\t')
                    && let Some(scope) = conversation_search::Scope::from_frame(mode) {
                    if let Some(results) = conversation_search::frame(
                        &self.store.desktop.threads, request, scope,
                    )? {
                        self.wire.send(crate::wire::APP_LAUNCHER, &results)?;
                    }
                } else if let Some(results) = quick_launch::search(&self.store.desktop, v) {
                    self.wire.send(crate::wire::APP_LAUNCHER, &results)?;
                }
            }
            crate::wire::APP_DOCUMENT if self.native_provider
                && (matches!(v.as_str(), "mail-open" | "mail-settings") || v.starts_with("mailto\t")) =>
            {
                let role = if let Some(request) = v.strip_prefix("mailto\t") {
                    let Some((serial, uri)) = request.split_once('\t') else {
                        return Ok(());
                    };
                    let Ok(serial) = serial.parse::<u32>() else {
                        return Ok(());
                    };
                    let Some(draft) = crate::workspace::mailto::parse(uri) else {
                        self.wire.send(crate::wire::APP_DOCUMENT, &format!("mail-draft\t{serial}"))?;
                        return Ok(());
                    };
                    format!("mail-draft\t{serial}\t{}", serde_json::to_string(&draft)?)
                } else if v == "mail-settings" {
                    "mail-settings".into()
                } else {
                    "mail".into()
                };
                let mail = crate::workspace::workbench_apps::manifest(crate::workspace::workbench_apps::MAIL)?;
                if let Some(apps::AppView::Web { html, script }) = mail.view {
                    self.wire.send(b'o', apps::localized(&mail.name, &self.store.desktop.language))?;
                    self.wire.send(crate::wire::APP_DOCUMENT,
                                   &format!("window\t{}", crate::workspace::workbench_apps::MAIL))?;
                    self.wire.send(crate::wire::APP_DOCUMENT, &role)?;
                    self.wire.send(b'h', &script)?;
                    self.wire.send(b'b', &html)?;
                }
            }
            crate::wire::APP_DOCUMENT if matches!(v.as_str(), "open" | "archive-open" | "paint-open" | "table-open" | "spreadsheet-open" | "office-open" | "slides-open" | "office-home" | "daily-calendar" | "daily-tasks" | "daily-occasions" | "daily-habits" | "daily-lending" | "daily-inventory") => {
                let (id, trusted): (&str, fn(&apps::Package) -> bool) = match v.as_str() {
                    "archive-open" => ("utilities.archive", |p| p.installed && p.native.is_none()
                        && p.rendered_view.is_none() && crate::agent::local_tools::manifest("utilities.archive")
                            .is_ok_and(|m| m==p.manifest)),
                    "paint-open" => (crate::workspace::workbench_apps::PAINT, crate::workspace::workbench_apps::trusted),
                    "table-open" => (crate::data::table_tools::ID, crate::data::table_tools::trusted),
                    "spreadsheet-open" => (crate::workspace::workbench_apps::SPREADSHEET, crate::workspace::workbench_apps::trusted),
                    "office-open" => (crate::workspace::workbench_apps::OFFICE, crate::workspace::workbench_apps::trusted),
                    "slides-open" => (crate::workspace::workbench_apps::PRESENTATIONS, crate::workspace::workbench_apps::trusted),
                    "daily-calendar" => (crate::workspace::workbench_apps::CALENDAR, crate::workspace::workbench_apps::trusted),
                    "daily-tasks" => (crate::workspace::workbench_apps::TASKS, crate::workspace::workbench_apps::trusted),
                    "daily-occasions" => (crate::workspace::workbench_apps::OCCASIONS, crate::workspace::workbench_apps::trusted),
                    "daily-habits" => (crate::workspace::workbench_apps::HABITS, crate::workspace::workbench_apps::trusted),
                    "daily-lending" => (crate::workspace::workbench_apps::LENDING, crate::workspace::workbench_apps::trusted),
                    "daily-inventory" => (crate::workspace::workbench_apps::INVENTORY, crate::workspace::workbench_apps::trusted),
                    "office-home" => (crate::workspace::workbench_apps::OFFICE_SUITE, crate::workspace::workbench_apps::trusted),
                    _ => (crate::documents::document_editor::ID, crate::documents::document_editor::trusted),
                };
                if self.native_provider && self.store.desktop.apps.get(id)
                    .is_some_and(trusted)
                {
                    self.render(id)?;
                } else {
                    self.wire.send(crate::wire::APP_DOCUMENT,"!")?;
                }
            }
            crate::wire::APP_GAME => self.request_game_move(v)?,
            APP_DOCK => {
                let (op, id) = v.split_once('\t').ok_or_else(|| fault("app_error"))?;
                match op {
                    "pin" | "unpin" => self.store.update(|d| d.set_dock_pin(id, op == "pin"))?,
                    "before" | "after" => {
                        let (id, anchor) = id.split_once('\t').ok_or_else(|| fault("app_error"))?;
                        self.store.update(|d| d.move_dock_pin(id, anchor, op == "after"))?;
                    }
                    _ => return Err(fault("app_error")),
                }
                self.sync_dock()?;
            }
            b'W' => {
                let (key, input) = v.split_once('\t').unwrap_or((v, ""));
                let app = self.app.clone();
                let clear = self
                    .store
                    .update(|d| {
                        if d.apps.get(&app).is_some_and(|p| p.native.is_some()) {
                            ensure!(key == "run", "unknown_action");
                            crate::development::native_apps::run(d, &app, input)?;
                            return Ok(false);
                        }
                        d.apps
                            .get_mut(&app)
                            .context("unknown_package")?
                            .invoke(key, input)
                    })
                    .map_err(|_| fault("app_error"))?;
                if clear {
                    self.wire.send(b'k', "")?;
                }
                self.render(&app)?;
            }
            APP_IMPORT => {
                ensure!(self.native_provider, fault("app_error"));
                self.import_app(v)?;
            }
            b'Y' => {
                if let Some(path) = pick_app(&self.api.stop).map_err(|_| fault("app_error"))? {
                    let mut raw = String::new();
                    File::open(path)
                        .and_then(|f| {
                            f.take((apps::MANIFEST_LIMIT + 1) as u64)
                                .read_to_string(&mut raw)
                        })
                        .map_err(|_| fault("app_error"))?;
                    return self.import_app(&raw);
                }
                self.catalog(self.page)?;
            }
            _ => {}
        }
        Ok(())
    }
    fn report_operation(&mut self, result: &Result<()>, foreground: bool, ready: &str) -> Result<()> {
        if let Err(error) = result {
            let status = status_code(error);
            self.wire.send(b'S', status)?;
            if let Some(tx) = &self.observer {
                let _ = tx.send(Frame(b'!', status.into()));
            }
        } else if foreground && self.record_until.is_none() {
            self.wire.send(b'S', ready)?;
        }
        if foreground && self.record_until.is_none() {
            self.wire.send(b'P', "0")?;
        }
        Ok(())
    }

    #[cfg(target_os = "linux")]
    pub fn serve_apple_app_library(mut self) -> Result<()> {
        self.native_provider = true;
        let mut tools = apple_tools::Queue::default();
        loop {
            let frame = match tools.next(&mut self.wire) {
                Ok(frame) => frame,
                Err(error) if error.downcast_ref::<io::Error>().is_some_and(|e| matches!(
                    e.kind(), io::ErrorKind::UnexpectedEof | io::ErrorKind::ConnectionReset
                )) => return Ok(()),
                Err(error) => return Err(error),
            };
            if frame.0 == crate::agent::local_tools::APPLE_TOOL_FRAME {
                tools.enqueue(&mut self.wire, frame.1)?;
                continue;
            }
            if frame.0 == b'G' {
                if crate::valid_language(&frame.1) && self.store.desktop.language != frame.1 {
                    self.store.set_desktop_field(|desktop| &mut desktop.language, frame.1)?;
                }
                continue;
            }
            if matches!(frame.0, b'F' | b'I' | b'Z' | b'L' | b'W' | APP_DOCK | APP_IMPORT
                | crate::wire::APP_DOCUMENT | crate::wire::APP_GAME)
            {
                let result = self.handle(&frame);
                self.report_operation(&result, false, "ready")?;
            }
        }
    }

    pub fn serve(self) -> Result<()> {
        match self.serve_loop() {
            Err(e)
                if e.downcast_ref::<io::Error>().is_some_and(|e| {
                    matches!(
                        e.kind(),
                        io::ErrorKind::BrokenPipe
                            | io::ErrorKind::ConnectionReset
                            | io::ErrorKind::NotConnected
                            | io::ErrorKind::UnexpectedEof
                    )
                }) =>
            {
                Ok(())
            }
            other => other,
        }
    }
    fn serve_loop(mut self) -> Result<()> {
        let mut reported_playback = false;
        loop {
            let now = Instant::now();
            self.expire(now)?;
            if self.mic.playback_status().is_err() {
                self.wire.send(b'S', "playback_error")?;
            }
            let playing = self.mic.playback_pending();
            if playing != reported_playback {
                self.wire.send(HOME_PLAYBACK, if playing { "playing" } else { "idle" })?;
                reported_playback = playing;
            }
            self.plan_tick()?;
            self.game_tick()?;
            let metering = self.simple_recording && self.record_until.is_some();
            if metering && now >= self.meter_at {
                self.wire.send(b',', &self.mic.level().to_string())?;
                self.meter_at = now + Duration::from_millis(50);
            }
            let finish = self.record_until.is_some_and(|t| now >= t)
                || (metering && self.mic.speech_ended());
            let deadline = [
                self.record_until,
                self.temporary
                    .as_ref()
                    .map(|chat| now + chat.remaining(now).min(Duration::from_secs(1))),
                self.plan_guest_read.as_ref().map(|read| read.until),
                self.plan_deadline(),
                self.game_reply.as_ref().map(|_| now + Duration::from_millis(65)),
                playing.then_some(now + Duration::from_millis(120)),
                metering.then_some(self.meter_at),
            ]
            .into_iter()
            .flatten()
            .min();
            let frame = if finish {
                if self.simple_recording {
                    Frame(b'?', "stop".into())
                } else {
                    Frame(b'V', String::new())
                }
            } else {
                match self.wire.next_input(deadline) {
                    Ok(Input::Guest(f)) => f,
                    Ok(Input::PlanReady) => {
                        if self.api.stop.load(Ordering::Acquire) {
                            return Ok(());
                        }
                        self.plan_worker_ready()?;
                        continue;
                    }
                    #[cfg(target_os = "linux")]
                    Ok(Input::Report(kind, nonce, result)) => {
                        let prefix = if kind == TOOL_LOG {
                            let Some((_, export)) = self.tool_report.filter(|(id, _)| *id == nonce) else { continue };
                            self.tool_report = None;
                            match export {
                                'a' => "a\t",
                                'b' => "b\t",
                                'z' => "z\t",
                                _ => "x\t",
                            }
                        } else {
                            let pending = match kind {
                                PLAN_REPORT => &mut self.plan_report,
                                CONVERSATION_EXPORT => &mut self.conversation_report,
                                MEMORY_PANEL => &mut self.memory_report,
                                _ => continue,
                            };
                            if *pending != Some(nonce) { continue; }
                            *pending = None;
                            ""
                        };
                        let response = match result {
                            Ok(path) => format!("{prefix}{nonce}\ts\t{path}"),
                            Err(_) => format!("{prefix}{nonce}\te"),
                        };
                        self.wire.send(kind, &response)?;
                        continue;
                    }
                    Err(e) if e.kind() == io::ErrorKind::TimedOut => continue,
                    Err(e)
                        if matches!(
                            e.kind(),
                            io::ErrorKind::UnexpectedEof | io::ErrorKind::ConnectionReset
                        ) =>
                    {
                        return Ok(());
                    }
                    Err(e) => return Err(e.into()),
                }
            };
            if self.api.stop.load(Ordering::Acquire) {
                return Ok(());
            }
            let operation = if frame.0 == CONVERSATION_EDIT && (frame.1.starts_with("desktop-ask\t") || frame.1.starts_with("desktop-select\t")) {
                b'Q'
            } else { frame.0 };
            let op = matches!(operation, REPLY_RESUME | GLOBAL_MEMORY) || b"AQXV?".contains(&operation);
            // 主機循序處理桌面要求。用同一組開始與結束通知涵蓋所有相關視窗。
            let activity = b"FILWZY{gANO<XQUV?zGJ".contains(&operation)
                || matches!(frame.0, APP_DOCK | APP_IMPORT | REPLY_RESUME | GLOBAL_MEMORY);
            if activity {
                self.wire.send(b'&', &char::from(operation).to_string())?;
            }
            let result = self.handle(&frame);
            if self.api.stop.load(Ordering::Acquire) {
                return Ok(());
            }
            let memory = (frame.0 == GLOBAL_MEMORY).then(|| memory_command(&frame.1)).flatten();
            let ready = match memory.map(|(command, _)| command) {
                Some("/remember") => "memory_saved",
                Some("/forget") => "memory_removed",
                _ => "ready",
            };
            self.report_operation(&result, op, ready)?;
            if activity {
                self.wire.send(b'&', "")?;
            }
            if let Some(tx) = &self.observer {
                let event = if matches!(frame.0, GLOBAL_MEMORY | MEMORY_PANEL | APP_IMPORT | crate::wire::APP_LAUNCHER | CONVERSATION_EDIT) {
                    Frame(frame.0, String::new())
                } else {
                    frame
                };
                let _ = tx.send(event);
            }
        }
    }
}
fn pick_app(stop: &AtomicBool) -> Result<Option<PathBuf>> {
    let mut command;
    if cfg!(target_os = "macos") {
        command = Command::new("osascript");
        command.args(["-e", r#"POSIX path of (choose file with prompt "Import AgenticOS App / 匯入程式套件" of type {"aosapp", "public.json", "public.data"})"#]);
    } else {
        command = Command::new("zenity");
        command.args(["--file-selection", "--file-filter=AgenticOS | *.aosapp"]);
    }
    let (status, stdout) = process::output(&mut command, b"", stop)?;
    if status.code() == Some(1) {
        return Ok(None);
    }
    ensure!(status.success(), "無法開啟套件選擇器");
    let path = String::from_utf8(stdout)?;
    Ok(Some(path.trim_end_matches(['\n', '\r']).into()))
}

#[cfg(test)]
mod tests;


fn valid_input_method(method: &str) -> bool {
    crate::INPUT_METHODS.contains(&method)
}

#[cfg(any(target_os = "linux", test))]
mod public_summary;
