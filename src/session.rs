use crate::{
    agent::{Agent, Tool, kernel_tools},
    apps,
    auth::{Api, granted, open_url},
    fault,
    plans::{Product as PlanProduct, Reading as PlanReading},
    process,
    responses::Model,
    status_code,
    store::{ConversationAppearance, Message, PendingReply, Store},
    valid_language,
    voice::Microphone,
    wire::{
        APP_DOCK, APP_IMPORT, CONVERSATION_EDIT, CONVERSATION_EXPORT, Frame, HOME_APPEARANCE,
        HOME_PLAYBACK, Input, NOTIFICATIONS, PLAN_BATCH_PROGRESS, PLAN_BUDGET, PLAN_COMPARE,
        PLAN_EVIDENCE, PLAN_ORIGIN, PLAN_QUESTION, PLAN_REPORT, PLAN_RETRY, REPLY_INSTRUCTION,
        REPLY_PREVIEW, REPLY_RESUME, ReplyInstruction, TOOL_LOG, Wire,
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

mod quick_launch;
mod tool_log;
mod conversation_export;
mod conversation_search;
pub(crate) mod notifications;
pub use conversation_export::cli as export_conversation_cli;
pub use conversation_export::context_cli as conversation_context_cli;
pub use conversation_search::cli as conversation_search_cli;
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
    Finished(Result<Option<PlanProduct>>),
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
#[derive(Clone, Copy)]
struct CatalogRequest {
    serial: u32,
    category: usize,
    offset: usize,
    visible: usize,
}

impl CatalogRequest {
    fn parse(value: &str) -> Option<Self> {
        let mut args = value.split('\t');
        let serial = args.next()?.parse().ok().filter(|serial| *serial != 0)?;
        let category = args.next()?.parse().ok().filter(|category| *category <= apps::Category::ALL.len())?;
        let offset = args.next()?.parse().ok()?;
        let visible = args.next()?.parse().ok().filter(|n| (1..=apps::CATALOG_WINDOW).contains(n))?;
        if args.next().is_some() {
            return None;
        }
        Some(Self { serial, category, offset, visible })
    }
}

const TEMP_LIFETIME: Duration = Duration::from_secs(30 * 60);
struct TemporaryChat {
    until: Instant,
    elapsed_limit: Duration,
    messages: std::sync::Arc<std::sync::Mutex<Vec<Message>>>,
    _lifetime: std::sync::mpsc::Sender<()>,
}
// Linux 的開機計時包含平板休眠，系統校時也不會延長保留期限。
fn retention_clock() -> Duration {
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
pub struct Session {
    plan_worker: Option<PlanWorker>,
    plan_guest_read: Option<PlanGuestRead>,
    #[cfg(target_os = "linux")]
    plan_report: Option<u32>,
    #[cfg(target_os = "linux")]
    conversation_report: Option<u32>,
    plan_cursor: usize,
    plan_selected: String,
    plan_page: usize,
    pub store: Store,
    thread_page: usize,
    thread_rows: usize,
    conversation_revision: u32,
    conversation_messages: Vec<usize>,
    pub api: Api,
    wire: Wire,
    mic: Box<dyn Microphone>,
    pub provider: Option<(String, Box<dyn Model>)>,
    native_provider: bool,
    notifications_open: bool,
    provider_model: String,
    pub observer: Option<Sender<Frame>>,
    device: Value,
    kernel: Vec<Tool>,
    kernel_catalog_received: bool,
    app: String,
    app_generation: u64,
    game_reply: Option<(u64, u32, std::sync::mpsc::Receiver<Option<i16>>)>,
    dock_snapshot: String,
    page: usize,
    catalog_request: Option<CatalogRequest>,
    record_until: Option<Instant>,
    simple_recording: bool,
    temporary: Option<TemporaryChat>,
    meter_at: Instant,
}
impl Session {
    pub fn new(store: Store, api: Api, wire: Wire, mic: Box<dyn Microphone>) -> Self {
        Self {
            plan_worker: None,
            plan_guest_read: None,
            #[cfg(target_os = "linux")]
            plan_report: None,
            #[cfg(target_os = "linux")]
            conversation_report: None,
            plan_cursor: 0,
            plan_selected: String::new(),
            plan_page: 0,
            store,
            thread_page: 0,
            thread_rows: 10,
            conversation_revision: 0,
            conversation_messages: Vec::new(),
            api,
            wire,
            mic,
            provider: None,
            native_provider: false,
            notifications_open: false,
            provider_model: String::new(),
            observer: None,
            device: Value::Null,
            kernel: vec![],
            kernel_catalog_received: false,
            app: String::new(),
            app_generation: 0,
            game_reply: None,
            dock_snapshot: String::new(),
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
        let path = crate::provider::path();
        if let Some(p) = crate::provider::Provider::load(&path)? {
            let base = url::Url::parse(&p.base)?;
            self.provider_model = p.model.clone();
            self.provider = Some((
                base.host_str().unwrap_or("API").into(),
                p.into_model(self.api.client.clone())?,
            ));
        } else {
            self.provider = None;
            self.provider_model.clear();
        }
        Ok(())
    }
    fn threads(&mut self) -> Result<()> {
        let pages = self.store.desktop.threads.len().div_ceil(self.thread_rows);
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
        for t in self.store.desktop.sidebar_threads()
            .skip(self.thread_page * self.thread_rows)
            .take(self.thread_rows)
        {
            let title = conversation_search::display(&t.title, 128);
            self.wire.send(b'I', &format!("{}\t{title}", t.id))?;
            if t.pinned {
                pinned.push('\t');
                pinned.push_str(&t.id);
            }
        }
        if pinned != "pins" {
            self.wire.send(CONVERSATION_EDIT, &pinned)?;
        }
        Ok(())
    }
    fn edit_thread(&mut self, request: &str) -> Result<()> {
        let mut fields = request.splitn(4, '\t');
        let (Some(nonce), Some(id), Some(action), Some(value)) =
            (fields.next(), fields.next(), fields.next(), fields.next()) else { return Ok(()); };
        let Ok(nonce @ 1..) = nonce.parse::<u32>() else { return Ok(()); };
        let value = value.trim();
        if matches!(action, "branch" | "origin") {
            let status = self.branch_command(id, action, value)?;
            return self.wire.send(CONVERSATION_EDIT, &format!("done\t{nonce}\t{status}"));
        }
        let status = if !conversation_search::valid_id(id) {
            "missing"
        } else if let Some(index) = self.store.desktop.threads.iter().position(|t| t.id == id) {
            let thread = &self.store.desktop.threads[index];
            let changed = match action {
                "rename" if !value.is_empty() && value.len() <= 128 && !value.chars().any(char::is_control) =>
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
    fn open_thread(&mut self) -> Result<()> {
        self.open_thread_through(None)
    }

    fn branch_command(&mut self, id: &str, action: &str, value: &str) -> Result<&'static str> {
        let (revision, message) = if action == "branch" && let Some((revision, message)) = value.split_once(':') {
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
            if origin.thread_id == id || !conversation_search::valid_id(&origin.thread_id)
                || !self.store.desktop.threads.iter().any(|thread| {
                thread.id == origin.thread_id && origin.message_index.checked_sub(1)
                    .and_then(|index| thread.messages.get(index)).is_some_and(Message::visible)
            }) {
                return Ok("missing");
            }
            self.open_conversation_hit(&format!("{}\t{}",origin.thread_id,origin.message_index), true)?;
            return Ok("ok");
        }
        let Some(message) = message.filter(|message| self.conversation_messages.contains(message)) else {
            return Ok("stale");
        };
        let prefix = match self.store.desktop.language.as_str() {
            "zh-TW" => "分支",
            "ja" => "分岐",
            "ko" => "분기",
            _ => "Branch",
        };
        let separator = " · ";
        let source = self.store.desktop.active()?.title.trim();
        let title = if source.is_empty() {
            prefix.to_owned()
        } else {
            format!("{prefix}{separator}{}",conversation_search::display(source,128-prefix.len()-separator.len()))
        };
        let saved = self.store.update(|desktop| desktop.branch_thread(id, message, title)).is_ok();
        // 若更名已提交但同步失敗，仍重新同步目前視圖，避免重送同一操作建立第二份。
        if saved || self.store.desktop.current != id {
            self.thread_page = self.store.desktop.sidebar_threads()
                .position(|thread| thread.id == self.store.desktop.current).unwrap_or_default() / self.thread_rows;
            self.open_thread()?;
            self.threads()?;
        }
        Ok(if saved { "ok" } else { "error" })
    }

    fn open_thread_through(&mut self, message: Option<usize>) -> Result<()> {
        let t = self.store.desktop.active()?;
        let total = t.messages.len();
        let end = message.unwrap_or(total).min(total);
        self.wire.send(b'C', &t.id)?;
        let visible: Vec<_> = t.messages[..end].iter().enumerate().rev()
            .filter(|(_, message)| message.visible()).take(24).collect();
        self.conversation_messages.clear();
        for &(index, msg) in visible.iter().rev() {
            self.wire.send_text(
                if msg.role == "user" { b'u' } else { b'a' },
                0x1e,
                &msg.content,
            )?;
            self.conversation_messages.push(index + 1);
        }
        if self.native_provider {
            use std::fmt::Write as _;
            self.conversation_revision = self.conversation_revision.wrapping_add(1).max(1);
            let mut page = format!("branch-page\t{}\t{}\t{}",t.id,self.conversation_revision,u8::from(t.origin.is_some()));
            for index in &self.conversation_messages { write!(page, "\t{index}")?; }
            self.wire.send(CONVERSATION_EDIT, &page)?;
            let traced: String = self.conversation_messages.iter()
                .map(|index| if t.question_runs(*index).is_some() { '1' } else { '0' })
                .collect();
            if traced.contains('1') {
                self.wire.send(CONVERSATION_EDIT, &format!(
                    "trace-page\t{}\t{}\t{traced}", t.id, self.conversation_revision
                ))?;
            }
        }
        if end < total {
            self.wire.send(REPLY_RESUME, "")?;
            self.wire.send(crate::wire::APP_LAUNCHER, &format!("chat-history\t{end}\t{total}"))
        } else {
            self.publish_reply_resume()?;
            let t = self.store.desktop.active()?;
            if let Some((run, preview)) = t.resumable_run().zip(t.incomplete_reply()) {
                self.wire.send(REPLY_PREVIEW, &format!(
                    "{run}\t{}\t{}", u8::from(preview.truncated), preview.text
                ))?;
            }
            Ok(())
        }
    }

    fn open_conversation_hit(&mut self, request: &str, preserve_draft: bool) -> Result<()> {
        let Some((id, message)) = request.split_once('\t') else { return Ok(()); };
        let Ok(message) = message.parse::<usize>() else { return Ok(()); };
        if !conversation_search::valid_id(id) { return Ok(()); }
        let Some(position) = self.store.desktop.sidebar_threads().position(|thread| {
            thread.id == id && (message == 0 || thread.messages.get(message-1)
                .is_some_and(Message::visible))
        }) else {
            return self.wire.send(b'S', "chat_search_missing");
        };
        let switched = self.store.desktop.current != id;
        self.cancel_recording()?;
        if switched || !self.store.desktop.advanced_home {
            self.store.update(|desktop| {
                desktop.advanced_home = true;
                desktop.current = id.into();
                Ok(())
            })?;
        }
        self.wire.send(b'@', "advanced")?;
        self.thread_page = position / self.thread_rows;
        self.open_thread_through((message > 0).then_some(message))?;
        self.threads()?;
        if switched && !preserve_draft { self.wire.send(b'K', "")?; }
        Ok(())
    }
    fn publish_reply_resume(&mut self) -> Result<()> {
        let thread = self.store.desktop.active()?;
        let payload = thread
            .resumable_run()
            .map(|run| format!("{}\t{run}", thread.id))
            .unwrap_or_default();
        self.wire.send(REPLY_RESUME, &payload)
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
        self.wire.send(
            b'>',
            &self.store.desktop.speech_rate.clamp(50, 150).to_string(),
        )?;
        self.wire.send(b'm', &self.provider_model)?;
        self.wire.send(
            HOME_APPEARANCE,
            self.store.desktop.conversation_appearance.name(),
        )?;
        self.wire.send(
            b'@',
            if self.store.desktop.advanced_home {
                "advanced"
            } else {
                "simple"
            },
        )?;
        self.dock_snapshot.clear();
        self.sync_dock()?;
        self.open_thread()?;
        self.notifications_view()?;
        self.wire.send(CONVERSATION_EDIT, "ready")?;
        self.threads()
    }
    fn sync_dock(&mut self) -> Result<()> {
        use std::fmt::Write as _;
        let d = &self.store.desktop;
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
        let Some(game) = self
            .store
            .desktop
            .apps
            .get(&self.app)
            .and_then(crate::games::Game::trusted)
        else {
            return Ok(());
        };
        let Some(request) = crate::games::MoveRequest::parse(game, input) else {
            return Ok(());
        };
        let id = request.id;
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
        let send = *generation == self.app_generation && !self.app.is_empty();
        let id = *id;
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
        if let Some(request) = self.catalog_request {
            use std::fmt::Write as _;
            let category = request.category.checked_sub(1).map(|i| apps::Category::ALL[i]);
            let visible = d.apps.iter().filter(|(_, app)| category.is_none_or(|kind| app.manifest.category() == kind));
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
    fn render(&mut self, id: &str) -> Result<()> {
        let d = &self.store.desktop;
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
                    apps::SystemPanel::Video => crate::wire::APP_VIDEO,
                    apps::SystemPanel::Player => crate::wire::APP_MEDIA,
                };
                self.wire.send(frame, "")?;
                return self.wire.send(APP_DOCK, &format!("view\ts\t{id}"));
            }
        }
        let label = |labels: &std::collections::BTreeMap<String, String>| {
            apps::localized(labels, &d.language).to_owned()
        };
        self.wire.send(b'o', &label(&p.manifest.name))?;
        if crate::games::Game::trusted(p).is_some() {
            self.wire.send(crate::wire::APP_GAME, "+")?;
        }
        if crate::document_editor::trusted(p) {
            self.wire.send(crate::wire::APP_DOCUMENT, "+")?;
        }
        if crate::workbench_apps::trusted(p) {
            self.wire.send(crate::wire::APP_DOCUMENT,
                if id == crate::workbench_apps::PAINT { "paint" } else { "mail" })?;
        }
        if let Some(view) = view {
            view.validate()?;
            match view {
                apps::AppView::Web { html, script } => {
                    self.wire.send(b'h', script)?;
                    self.wire.send(b'b', html)?;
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
        self.wire.send(
            b'[',
            &format!(
                "{}\t{}\t{}\t{}",
                self.plan_page + 1,
                pages,
                u8::from(
                    all.iter()
                        .any(|p| p.runnable() && p.retry_at(now).is_none())
                ),
                all.len(),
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

    fn plan_range(&mut self, arg: &str) -> Result<()> {
        const ROWS: usize = 48;
        const GOAL_BYTES: usize = 224;
        let Some((nonce, offset)) = arg.split_once('\t') else { return Ok(()) };
        let (Ok(nonce @ 1..=u32::MAX), Ok(offset)) = (nonce.parse::<u32>(), offset.parse::<usize>()) else {
            return Ok(());
        };
        let plans = &self.store.desktop.plans;
        let first = offset.min(plans.len().saturating_sub(ROWS));
        let now = chrono::Utc::now().timestamp_millis();
        // 以單一訊框提交，避免桌面的可捲動清單讀到混合了不同快照的列。
        let mut payload = format!("r\t{nonce}\t{first}\t{}\n", plans.len());
        for plan in plans.iter().rev().skip(first).take(ROWS) {
            let retry = plan.retry_at(now)
                .and_then(chrono::DateTime::from_timestamp_millis)
                .map(|time| time.with_timezone(&chrono::Local).format("%H:%M:%S").to_string());
            let copied = plan.origin.as_ref().and_then(|origin| origin.copied_at())
                .map(|time| time.format("%Y-%m-%d %H:%M").to_string());
            let goal = plan.goal.replace(char::is_control, " ");
            let mut end = goal.len().min(GOAL_BYTES);
            while !goal.is_char_boundary(end) {
                end -= 1;
            }
            let ellipsis = if end < goal.len() { "…" } else { "" };
            writeln!(payload, "{}\t{}\t{}\t{}\t{}\t{}\t{}{ellipsis}",
                plan.id, plan.key(), plan.completed(), plan.steps.len(), retry.as_deref().unwrap_or(""),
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

    #[cfg(target_os = "linux")]
    fn desktop_plan_control(&mut self, value: &str) -> Result<()> {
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
        let Ok(parsed_id) = uuid::Uuid::parse_str(id) else {
            return reply(&mut self.wire, "e");
        };
        let canonical_id = parsed_id.to_string();
        let id = canonical_id.as_str();
        // 本機桌面的開機時鐘包含休眠。逾期要求可能滯留在前景回覆的佇列中。
        let now = retention_clock().as_millis();
        if !deadline.parse::<u128>().is_ok_and(|end| end > now && end - now <= 2500) {
            return reply(&mut self.wire, "x");
        }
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
            "range" => return self.plan_range(arg),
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
                .spawn(move || callback(crate::plans::report::export(&plan, &language, &stop)))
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
                Inspection::Host(host) => self.start_plan_worker(id, generation, move |stop, _| {
                    host.read(&stop).map(|read| Some(Product::Observed(read)))
                }),
                Inspection::HostBatch { calls, readings } => {
                    self.start_plan_worker(id, generation, move |stop, report| {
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
                        return self.finish_plan(&id, generation, Err(error));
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
        self.start_plan_worker(p.id.clone(), p.generation, move |stop, _| {
            let mut model = model?;
            model.set_cancel(stop);
            crate::plans::work(model.as_mut(), &p, facts).map(Some)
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
                PlanWorkerEvent::Finished(Err(anyhow::anyhow!("背景工作中斷")))
            }
        };
        match event {
            PlanWorkerEvent::Sample(index, read) => {
                if self.active_plan(&worker.id, worker.generation) {
                    let (progress, notification) = self.store.update_background_plan(&worker.id, |d| {
                        crate::plans::record_host_sample(
                            d,
                            &worker.id,
                            worker.generation,
                            index,
                            read,
                        )
                    })?;
                    if self.plan_selected == worker.id
                        && let Some(progress) = progress
                    {
                        Self::plan_progress_frame(&mut self.wire, &worker.id, progress)?;
                    }
                    if notification {
                        self.notification_added()?;
                    }
                }
            }
            PlanWorkerEvent::Finished(result) => {
                let worker = self.plan_worker.take().expect("背景工作已回傳結果");
                if !self.active_plan(&worker.id, worker.generation) {
                    return Ok(());
                }
                match result {
                    Ok(Some(product)) => {
                        self.finish_plan(&worker.id, worker.generation, Ok(product))?
                    }
                    Err(error) => self.finish_plan(&worker.id, worker.generation, Err(error))?,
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
    ) -> Result<()> {
        let (_, notification) = self.store
            .update_background_plan(id, |d| crate::plans::apply(d, id, generation, result))?;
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
        job: impl FnOnce(Arc<AtomicBool>, &mut SampleReporter<'_>) -> Result<Option<PlanProduct>>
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
                let result = job(job_stop, &mut |index, read| {
                    tx.send(PlanWorkerEvent::Sample(index, read))?;
                    wake.notify();
                    Ok(())
                });
                let _ = tx.send(PlanWorkerEvent::Finished(result));
            })?;
        self.plan_worker = Some(PlanWorker {
            id,
            generation,
            stop,
            result: rx,
        });
        Ok(())
    }
    fn query(&mut self, q: &str) -> Result<()> {
        if q.trim().is_empty() {
            return Ok(());
        }
        self.require_reply_provider()?;
        for (prefix, run) in [("/plan ", false), ("/task ", true)] {
            if let Some(goal) = q.strip_prefix(prefix) {
                self.plan_create(goal, run)?;
                return self.wire.send(b'K', "");
            }
        }
        let t = self.store.desktop.active()?;
        let thread = t.id.clone();
        let pending = self.store.begin_reply(
            thread,
            Message {
                role: "user".into(),
                content: q.into(),
            },
        )?;
        self.reply(pending)
    }
    fn require_reply_provider(&self) -> Result<()> {
        if self.provider.is_none() && self.store.identity.tokens.access_token.is_empty() {
            return Err(fault("needs_login"));
        }
        Ok(())
    }
    fn resume_reply(&mut self, selection: &str) -> Result<()> {
        let current = self.store.desktop.active()?;
        let Some((thread, run)) = selection.split_once('\t').filter(|&(thread, run)| {
            self.record_until.is_none()
                && current.id == thread
                && current.resumable_run() == Some(run)
        }) else {
            return self.publish_reply_resume();
        };
        self.require_reply_provider()?;
        let Some(pending) = self.store.begin_reply_resume(thread, run)? else {
            return self.publish_reply_resume();
        };
        self.reply(pending)
    }
    fn reply(&mut self, mut pending: PendingReply) -> Result<()> {
        let resumed = pending.is_resume();
        self.wire.send(b'S', "working")?;
        if !resumed {
            self.wire.send(b'u', &pending.question.content)?;
        }
        let plans_before = self.store.desktop.plans.len();
        let answer = loop {
            let (answer, instruction) = self.answer(&pending.question, None, Some(&pending));
            let Some(instruction) = instruction else { break answer; };
            self.wire.send(b'E', "")?;
            let (thread, run) = match self.store.steer_reply(pending,instruction.text) {
                Ok(saved) => saved,
                Err(error) => {
                    self.open_thread()?;
                    return Err(error);
                }
            };
            self.wire.send(REPLY_INSTRUCTION,&format!("saved\t{}",instruction.answer_id))?;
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
        let failed = answer.is_err() && !self.api.stop.load(Ordering::Acquire);
        let preserve = recovered_tools.is_ok() && (waiting.as_ref().is_ok_and(|&found| found) ||
            (failed && (resumed || self.wire.reply_instructions_enabled() ||
                self.store.desktop.observations.iter().rev()
                    .take_while(|record| record.run == pending.run)
                    .any(|record| !record.not_dispatched))));
        let saved = match answer {
            Ok(out) => self.store.finish_reply(pending, out).map(|()| None),
            // 保存這次嘗試，初次提問才需要補入訊息。
            Err(error) if preserve => self.store.recover_reply().map(|()| Some(error)),
            Err(error) => Err(error),
        };
        self.wire.send(b'E', "")?;
        self.open_thread()?;
        if failed && !preserve && recovered_tools.is_ok() && waiting.is_ok() {
            self.store.discard_reply()?;
        }
        recovered_tools?;
        waiting?;
        let failure = saved?;
        if failure.is_none() && self.store.desktop.plans.len() > plans_before {
            self.plan_selected = self.store.desktop.plans.last().unwrap().id.clone();
            self.plan_page = 0;
            self.wire.send(b'{', "open")?;
            self.plan_view()?;
        }
        if !resumed {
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
    ) -> (Result<String>,Option<ReplyInstruction>) {
        let stop = match self.wire.begin_answer(until.is_some()) {
            Ok(stop) => stop,
            Err(error) => return (Err(error),None),
        };
        let result = (|| {
            if let Some(pending) = pending {
                self.wire.offer_reply_instruction(!pending.is_resume())?;
            }
            if stop.load(Ordering::Acquire) {
                return Err(fault("reply_stopped"));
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
            let result = agent.answer_message(model, question);
            if result.is_err() || stop.load(Ordering::Acquire) {
                agent.flush_reply_preview();
            }
            model.set_deadline(None);
            model.clear_cancel();
            result
        })();
        match self.wire.finish_answer() {
            Ok(end) if end.stopped => (Err(fault("reply_stopped")),end.instruction),
            Ok(_) => (result,None),
            Err(error) => (Err(error),None),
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
        let (answer, _) = self.answer(&question, Some(until), None);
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
        if self.store.desktop.advanced_home || self.record_until.is_some() {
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
        if simple == self.store.desktop.advanced_home {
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
            #[cfg(target_os = "linux")]
            crate::wire::DESKTOP_PLAN_CONTROL => self.desktop_plan_control(v)?,
            HOME_APPEARANCE => {
                let saved = match ConversationAppearance::parse(v) {
                    Some(choice) if choice != self.store.desktop.conversation_appearance => {
                        self.store.update(|desktop| {
                            desktop.conversation_appearance = choice;
                            Ok(())
                        })
                    }
                    _ => Ok(()),
                };
                self.wire.send(
                    HOME_APPEARANCE,
                    self.store.desktop.conversation_appearance.name(),
                )?;
                saved?;
            }
            HOME_PLAYBACK => self.temporary_playback(v)?,
            CONVERSATION_EDIT => self.edit_thread(v)?,
            CONVERSATION_EXPORT => self.export_conversation(v)?,
            NOTIFICATIONS => self.notification_command(v)?,
            TOOL_LOG => {
                if let Some(page) = tool_log::page(&self.store.desktop, v) {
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
            b'H' if self.native_provider && v == "provider-reload" => {
                self.load_linux_provider()?;
                self.wire.send(b'm', &self.provider_model)?;
            }
            b'H' => {
                self.cancel_recording()?;
                self.refresh()?;
            }
            b'@' if matches!(v.as_str(), "simple" | "advanced") => {
                self.cancel_recording()?;
                let advanced = v == "advanced";
                self.store.update(|d| {
                    d.advanced_home = advanced;
                    Ok(())
                })?;
                self.wire.send(b'@', v)?;
            }
            b'M' => self.device = serde_json::from_str(v)?,
            b't' => {
                self.kernel = kernel_tools(v)?;
                self.kernel_catalog_received = true;
            }
            b'G' | b'J' if valid_language(v) || (*k == b'J' && v == "system") => {
                if *k == b'G' && self.store.desktop.language != *v {
                    self.mic.silence();
                }
                self.store.update(|d| {
                    if *k == b'G' {
                        d.language = v.clone();
                    } else {
                        d.voice = v.clone();
                    }
                    Ok(())
                })?;
                if *k == b'G' {
                    self.sync_dock()?;
                }
            }
            b'>' => {
                if let Ok(rate @ 50..=150) = v.parse::<u16>() {
                    if self.store.desktop.speech_rate != rate {
                        self.store.update(|d| {
                            d.speech_rate = rate;
                            Ok(())
                        })?;
                    }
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
                if !self.store.desktop.advanced_home {
                    self.cancel_recording()?;
                    self.temporary = None;
                    self.wire.send(b'S', "ready")?;
                }
                self.wire.send(b';', "")?;
            }
            b'z' => {
                let previous = self.store.desktop.current.clone();
                self.store.update(|d| {
                    d.delete_thread(v);
                    Ok(())
                })?;
                if previous != self.store.desktop.current {
                    self.open_thread()?;
                    self.wire.send(b'K', "")?;
                }
                self.threads()?;
            }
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
                self.wire.send(b'K', "")?;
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
                if let Some((serial, draft)) = v.strip_prefix("v1\t").and_then(|v| v.split_once('\t'))
                    && let Ok(serial) = serial.parse::<u32>()
                    && serial != 0
                    && let Ok(thread) = d.active()
                {
                    use std::fmt::Write as _;
                    let budget = self.provider.as_ref().and_then(|(_, model)| model.dialogue_byte_budget())
                        .unwrap_or(crate::agent::DIALOGUE_WINDOW_BYTES);
                    let context = crate::agent::conversation_context(&thread.messages, draft, budget)?;
                    write!(report, "\tv1\t{serial}\t{}\t{}\t{}\t{}\t{}",
                           context.history_messages, context.retained_history_messages,
                           context.dialogue_bytes, context.budget_bytes, u8::from(context.draft_included))?;
                }
                self.wire.send(b'g', &report)?;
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
                } else if v == "chat-latest" {
                    self.open_thread()?;
                } else if let Some(request) = v.strip_prefix("chats\t") {
                    if let Some(results) = conversation_search::frame(&self.store.desktop.threads, request)? {
                        self.wire.send(crate::wire::APP_LAUNCHER, &results)?;
                    }
                } else if let Some(results) = quick_launch::search(&self.store.desktop, v) {
                    self.wire.send(crate::wire::APP_LAUNCHER, &results)?;
                }
            }
            crate::wire::APP_DOCUMENT if v == "mail-settings" && self.native_provider => {
                let mail = crate::workbench_apps::manifest(crate::workbench_apps::MAIL)?;
                if let Some(apps::AppView::Web { html, script }) = mail.view {
                    self.wire.send(b'o',apps::localized(&mail.name,&self.store.desktop.language))?;
                    self.wire.send(crate::wire::APP_DOCUMENT,"mail-settings")?;
                    self.wire.send(b'h',&script)?;
                    self.wire.send(b'b',&html)?;
                }
            }
            crate::wire::APP_DOCUMENT if v == "open" => {
                let id = crate::document_editor::ID;
                if self.native_provider && self.store.desktop.apps.get(id)
                    .is_some_and(crate::document_editor::trusted)
                {
                    self.render(id)?;
                } else {
                    self.wire.send(crate::wire::APP_DOCUMENT,"!")?;
                }
            }
            crate::wire::APP_GAME => self.request_game_move(v)?,
            APP_DOCK => {
                let (op, id) = v.split_once('\t').ok_or_else(|| fault("app_error"))?;
                ensure!(matches!(op, "pin" | "unpin"), fault("app_error"));
                self.store.update(|d| d.set_dock_pin(id, op == "pin"))?;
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
                            crate::native_apps::run(d, &app, input)?;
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
                        let pending = match kind {
                            PLAN_REPORT => &mut self.plan_report,
                            CONVERSATION_EXPORT => &mut self.conversation_report,
                            _ => continue,
                        };
                        if *pending == Some(nonce) {
                            *pending = None;
                            let response = match result {
                                Ok(path) => format!("{nonce}\ts\t{path}"),
                                Err(_) => format!("{nonce}\te"),
                            };
                            self.wire.send(kind, &response)?;
                        }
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
            let op = frame.0 == REPLY_RESUME || b"AQXV?".contains(&frame.0);
            // 主機循序處理桌面要求。用同一組開始與結束通知涵蓋所有相關視窗。
            let activity = b"FILWZY{gANO<XQUV?zGJ".contains(&frame.0)
                || matches!(frame.0, APP_DOCK | APP_IMPORT | REPLY_RESUME);
            if activity {
                self.wire.send(b'&', &char::from(frame.0).to_string())?;
            }
            let result = self.handle(&frame);
            if self.api.stop.load(Ordering::Acquire) {
                return Ok(());
            }
            if let Err(e) = result {
                let status = status_code(&e);
                self.wire.send(b'S', status)?;
                if let Some(tx) = &self.observer {
                    let _ = tx.send(Frame(b'!', status.into()));
                }
            } else if op && self.record_until.is_none() {
                self.wire.send(b'S', "ready")?;
            }
            if op && self.record_until.is_none() {
                self.wire.send(b'P', "0")?;
            }
            if activity {
                self.wire.send(b'&', "")?;
            }
            if let Some(tx) = &self.observer {
                let event = if matches!(frame.0, APP_IMPORT | crate::wire::APP_LAUNCHER | CONVERSATION_EDIT) {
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
