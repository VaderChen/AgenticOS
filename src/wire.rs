use anyhow::{Context, Result, bail, ensure};
use base64::{Engine, engine::general_purpose::STANDARD};
use std::{
    collections::VecDeque,
    io::{self, BufReader, Read, Write},
    net::Shutdown,
    os::unix::net::UnixStream,
    sync::{
        Arc, Mutex, Weak,
        atomic::{AtomicBool, Ordering},
        mpsc::{self, Receiver, RecvTimeoutError, SyncSender},
    },
    thread,
    time::{Duration, Instant},
};

const LIMIT: usize = 16384;
const QUEUE_CAPACITY: usize = 64;
pub(crate) const INPUT_METHOD: u8 = 0x01;
pub(crate) const HOME_APPEARANCE: u8 = 0x06;
pub(crate) const HOME_PLAYBACK: u8 = 0x07;
pub(crate) const REPLY_QUESTION: u8 = 0x08;
#[cfg(any(target_os = "linux", test))]
pub(crate) const DESKTOP_PLAN_CONTROL: u8 = 0x09;
pub(crate) const PROMPT_USAGE: u8 = 0x0b;
pub(crate) const MEMORY_PANEL: u8 = 0x0c;
pub(crate) const REPLY_INSTRUCTION: u8 = 0x0e;
pub(crate) const APP_IMPORT: u8 = 0x0f;
pub(crate) const APP_VIDEO: u8 = 0x10;
pub(crate) const APP_GAME: u8 = 0x11;
pub(crate) const KERNEL_REPLY_LIMIT: Duration = Duration::from_secs(8);
pub(crate) const PLAN_COMPARE: u8 = 0x12;
pub(crate) const PLAN_ORIGIN: u8 = 0x13;
pub(crate) const PLAN_REPORT: u8 = 0x14;
pub(crate) const PLAN_BATCH_PROGRESS: u8 = 0x15;
pub(crate) const PLAN_RETRY: u8 = 0x16;
pub(crate) const TOOL_LOG: u8 = 0x19;
pub(crate) const PLAN_EVIDENCE: u8 = 0x17;
pub(crate) const APP_DOCK: u8 = 0x18;
pub(crate) const PLAN_BUDGET: u8 = 0x1a;
pub(crate) const TOOL_ACTIVITY: u8 = 0x1c;
pub(crate) const APP_DOCUMENT: u8 = b'y';
pub(crate) const APP_MEDIA: u8 = b'Y';
pub(crate) const APP_STREAMING: u8 = 0x2e;
#[cfg(any(target_os = "linux", test))]
pub(crate) const REPLY_FOLLOWUP: u8 = 0x2f;
pub(crate) const VNC_VIEWER: u8 = 0x02;
pub(crate) const YOURDESK: u8 = 0x03;
pub(crate) const VNC_SHARE: u8 = 0x04;
pub(crate) const ANSWER_CONTROL: u8 = 0x1f;
pub(crate) const APP_LAUNCHER: u8 = 0x20;
pub(crate) const REPLY_RESUME: u8 = 0x22;
pub(crate) const CONVERSATION_EXPORT: u8 = 0x23;
pub(crate) const NOTIFICATIONS: u8 = 0x24;
pub(crate) const REPLY_PREVIEW: u8 = 0x05;
pub(crate) const PLAN_QUESTION: u8 = 0x27;
pub(crate) const GLOBAL_MEMORY: u8 = 0x7f;
pub(crate) const CONVERSATION_EDIT: u8 = b'*';
#[derive(Debug)]
pub(crate) struct KernelRejected(pub String);

impl std::fmt::Display for KernelRejected {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "kernel: {}", self.0)
    }
}
impl std::error::Error for KernelRejected {}

#[derive(Clone, Debug)]
pub struct Frame(pub u8, pub String);
pub(crate) fn payload_limit(kind: u8) -> usize {
    match kind {
        APP_IMPORT => crate::apps::MANIFEST_LIMIT,
        b'h' | b'b' => crate::apps::WEB_SCRIPT_LIMIT,
        _ => LIMIT,
    }
}

pub fn read_frame(r: &mut impl Read) -> io::Result<Frame> {
    let mut b = [0];
    let mut prefix = false;
    loop {
        r.read_exact(&mut b)?;
        if prefix && b[0] == 0x5a {
            break;
        }
        prefix = b[0] == 0xa5;
    }
    let mut header = [0; 3];
    r.read_exact(&mut header)?;
    let mut n = u16::from_le_bytes([header[1], header[2]]) as usize;
    // 大型套件、HTML 和腳本以 0xffff 標示後接的小端序 32 位元長度。
    if n == u16::MAX as usize && payload_limit(header[0]) > LIMIT {
        let mut extended = [0; 4];
        r.read_exact(&mut extended)?;
        n = u32::from_le_bytes(extended) as usize;
    }
    if n > payload_limit(header[0]) {
        return Err(io::Error::new(io::ErrorKind::InvalidData, "無效的封包長度"));
    }
    let mut data = vec![0; n];
    r.read_exact(&mut data)?;
    Ok(Frame(
        header[0],
        String::from_utf8(data)
            .map_err(|_| io::Error::new(io::ErrorKind::InvalidData, "無效 UTF-8"))?,
    ))
}
pub fn write_frame(w: &mut impl Write, kind: u8, text: &str) -> io::Result<()> {
    let limit = payload_limit(kind);
    if limit > LIMIT && text.len() > limit {
        return Err(io::Error::new(io::ErrorKind::InvalidInput, "應用程式資料過大"));
    }
    let mut end = text.len().min(limit);
    while !text.is_char_boundary(end) {
        end -= 1;
    }
    if end >= u16::MAX as usize {
        // 呼叫端持有傳送鎖，可直接寫入原始內容，避免複製整份大型套件。
        let [a, b, c, d] = (end as u32).to_le_bytes();
        w.write_all(&[0xa5, 0x5a, kind, 255, 255, a, b, c, d])?;
        return w.write_all(&text.as_bytes()[..end]);
    }
    let [lo, hi] = (end as u16).to_le_bytes();
    // 標頭與內容共用一次寫入，保留短寫、訊號中斷及非向量寫入的語意。
    let header = [0xa5, 0x5a, kind, lo, hi];
    let mut slices = [io::IoSlice::new(&header), io::IoSlice::new(&text.as_bytes()[..end])];
    let mut pending = &mut slices[..if end == 0 { 1 } else { 2 }];
    while !pending.is_empty() {
        match w.write_vectored(pending) {
            Ok(0) => return Err(io::ErrorKind::WriteZero.into()),
            Ok(n) => io::IoSlice::advance_slices(&mut pending, n),
            Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
            Err(e) => return Err(e),
        }
    }
    Ok(())
}
struct BackgroundReply {
    id: String,
    result: Option<Result<String>>,
}

pub(crate) enum Input {
    Guest(Frame),
    PlanReady,
    #[cfg(target_os = "linux")]
    Report(u8, u32, Result<String>),
}

type InboxSender = SyncSender<io::Result<Input>>;

pub(crate) struct PlanWake {
    inbox: Weak<InboxSender>,
    armed: bool,
}

impl PlanWake {
    pub(crate) fn arm(mut self) -> Self {
        self.armed = true;
        self
    }

    pub(crate) fn notify(&self) {
        if let Some(inbox) = self.inbox.upgrade() {
            let _ = inbox.send(Ok(Input::PlanReady));
        }
    }
}

impl Drop for PlanWake {
    fn drop(&mut self) {
        if self.armed {
            self.notify();
        }
    }
}

pub struct Wire {
    writer: UnixStream,
    #[cfg(any(target_os = "linux", test))]
    send_lock: Arc<Mutex<()>>,
    inbox: Receiver<io::Result<Input>>,
    inbox_sender: Weak<InboxSender>,
    pending: VecDeque<Input>,
    sequence: u64,
    background: Option<BackgroundReply>,
    answers: Arc<Mutex<Answers>>,
    #[cfg(any(target_os = "linux", test))]
    followups: Arc<Mutex<Option<crate::store::followups::FollowUps>>>,
}

struct ActiveAnswer {
    id: String,
    live_run: Option<String>,
    #[cfg(any(target_os = "linux", test))]
    saved_thread: Option<String>,
    temporary: bool,
    stop: Arc<AtomicBool>,
    instruction: Option<ReplyInstruction>,
    accepts_instruction: bool,
    question: Option<PendingQuestion>,
}

struct PendingQuestion {
    id: String,
    options: usize,
    decision: Option<(ReplyDecision, bool)>,
}

#[derive(Debug, PartialEq, Eq)]
pub(crate) enum ReplyDecision {
    Choice(usize),
    Text(String),
    Skipped,
    Expired,
}

impl PendingQuestion {
    fn receive(&mut self, value: &str) -> bool {
        let cli = value.strip_prefix("cli\t");
        let value = cli.unwrap_or(value);
        let mut fields = value.splitn(3, '\t');
        let (Some(id), Some(kind)) = (fields.next(), fields.next()) else { return false; };
        if self.id != id || self.decision.is_some() {
            return false;
        }
        let decision = match (kind, fields.next()) {
            ("choice", Some(index)) => index.parse::<usize>().ok()
                .filter(|index| *index < self.options).map(ReplyDecision::Choice),
            ("text", Some(text)) if cli.is_none() && valid_reply_instruction(text) => {
                Some(ReplyDecision::Text(text.trim().to_owned()))
            }
            ("base64", Some(encoded)) if cli.is_some() && encoded.len() <= REPLY_TEXT_LIMIT.div_ceil(3) * 4 => {
                STANDARD.decode(encoded).ok().and_then(|bytes| String::from_utf8(bytes).ok())
                    .filter(|text| valid_reply_instruction(text))
                    .map(|text| ReplyDecision::Text(text.trim().to_owned()))
            }
            ("skip", None) => Some(ReplyDecision::Skipped),
            _ => None,
        };
        self.decision = decision.map(|decision| (decision, cli.is_some()));
        self.decision.is_some()
    }
}

pub(crate) struct ReplyInstruction {
    pub(crate) answer_id: String,
    pub(crate) cli_ticket: Option<u32>,
    pub(crate) text: String,
}

impl ActiveAnswer {
    fn receive_instruction(&mut self, value: &str) -> Option<String> {
        if !self.accepts_instruction || self.stop.load(Ordering::Acquire) {
            return None;
        }
        let (payload, cli_ticket) = if let Some(cli) = value.strip_prefix("cli\t") {
            let (ticket, payload) = cli.split_once('\t')?;
            let ticket = ticket.parse::<u32>().ok().filter(|&ticket| ticket != 0)?;
            (payload, Some(ticket))
        } else {
            (value, None)
        };
        let (id, text) = payload.split_once('\t')?;
        if id != self.id {
            return None;
        }
        let text = if cli_ticket.is_some() {
            let (run, text) = text.split_once('\t')?;
            if self.live_run.as_deref() != Some(run) {
                return None;
            }
            text
        } else {
            text
        };
        if !valid_reply_instruction(text) {
            return None;
        }
        self.instruction = Some(ReplyInstruction {
            answer_id: self.id.clone(),
            cli_ticket,
            text: text.to_owned(),
        });
        self.stop.store(true, Ordering::Release);
        Some(self.id.clone())
    }
}

pub(crate) struct AnswerEnd {
    pub(crate) stopped: bool,
    pub(crate) instruction: Option<ReplyInstruction>,
}

pub const REPLY_TEXT_LIMIT: usize = 2048;

pub fn valid_reply_instruction(text: &str) -> bool {
    text.len() <= REPLY_TEXT_LIMIT && !text.trim().is_empty()
        && !text.chars().any(|ch| ch.is_control() && !matches!(ch, '\t' | '\n' | '\r'))
}

#[derive(Default)]
struct Answers {
    active: Option<ActiveAnswer>,
    clears: usize,
    instructions_enabled: bool,
    questions_enabled: bool,
    tool_activity_version: u8,
    live_reply_enabled: bool,
}

#[cfg(any(target_os = "linux", test))]
fn receive_followup<'a>(
    value: &'a str,
    answers: &Mutex<Answers>,
    queue: &Mutex<Option<crate::store::followups::FollowUps>>,
) -> Option<(&'a str, u32, String, Option<String>)> {
    use crate::{session::{valid_conversation_id, valid_desktop_request_deadline}, store::followups::valid_run};
    let mut fields = value.splitn(5, '\t');
    let source = fields.next()?;
    let nonce = fields.next()?.parse::<u32>().ok().filter(|&nonce| nonce != 0)?;
    let deadline = fields.next()?;
    let action = fields.next()?;
    let detail = fields.next()?;
    let reject = |code: &str| Ok((code.to_owned(), None));
    let save = || -> Result<(String, Option<String>)> {
        let queue = queue.lock().unwrap_or_else(|error| error.into_inner());
        let Some(queue) = queue.as_ref() else { return reject("e"); };
        if !valid_desktop_request_deadline(deadline) {
            return reject("x");
        }
        match action {
            "followup-add" => {
                let mut detail = detail.splitn(3, '\t');
                let (Some(thread), Some(after), Some(prompt)) = (detail.next(), detail.next(), detail.next()) else {
                    return reject("i");
                };
                if !valid_conversation_id(thread) || !valid_run(after) || !valid_reply_instruction(prompt) {
                    return reject("i");
                }
                let matches = answers.lock().unwrap_or_else(|error| error.into_inner()).active.as_ref()
                    .is_some_and(|active| active.saved_thread.as_deref() == Some(thread)
                        && active.live_run.as_deref() == Some(after) && !active.stop.load(Ordering::Acquire));
                if matches { queue.enqueue(thread, after, prompt) } else { reject("t") }
            }
            "followup-cancel" if valid_run(detail) => queue.cancel(detail),
            "followup-list" if source == "gui" && valid_conversation_id(detail) => {
                Ok((queue.listing(detail)?, None))
            }
            "followup-item" if source == "gui" => {
                match detail.split_once('\t') {
                    Some((thread, run)) if valid_conversation_id(thread) && valid_run(run) => {
                        Ok((queue.detail(thread, run)?, None))
                    }
                    _ => reject("i"),
                }
            }
            "followup-edit" => {
                let mut fields = detail.splitn(3, '\t');
                match (fields.next(), fields.next(), fields.next()) {
                    (Some(run), Some(revision), Some(prompt)) if valid_run(run)
                        && revision.len() == 64 && revision.bytes().all(|ch| ch.is_ascii_hexdigit())
                        && valid_reply_instruction(prompt) => queue.edit(run, revision, prompt),
                    _ => reject("i"),
                }
            }
            "followup-move" => {
                let mut fields = detail.splitn(3, '\t');
                match (fields.next(), fields.next(), fields.next()) {
                    (Some(run), Some(order @ ("before" | "after")), Some(anchor))
                        if valid_run(run) && valid_run(anchor) => queue.move_item(run, anchor, order == "after"),
                    _ => reject("i"),
                }
            }
            _ => reject("i"),
        }
    };
    let (receipt, summary) = save().unwrap_or_else(|_| ("e".into(), None));
    Some((source, nonce, receipt, summary))
}

impl Wire {
    pub fn new(writer: UnixStream) -> io::Result<Self> {
        let mut reader = BufReader::new(writer.try_clone()?);
        #[cfg(any(target_os = "linux", test))]
        let send_lock = Arc::new(Mutex::new(()));
        let (sender, inbox) = mpsc::sync_channel(QUEUE_CAPACITY);
        let sender = Arc::new(sender);
        let inbox_sender = Arc::downgrade(&sender);
        let answers = Arc::new(Mutex::new(Answers::default()));
        let reader_answers = answers.clone();
        #[cfg(any(target_os = "linux", test))]
        let followups = Arc::new(Mutex::new(None));
        #[cfg(any(target_os = "linux", test))]
        let (reader_followups, reader_send_lock) = (followups.clone(), send_lock.clone());
        thread::Builder::new()
            .name("guest-uart".into())
            .spawn(move || {
                loop {
                    let frame = read_frame(&mut reader);
                    match &frame {
                        #[cfg(any(target_os = "linux", test))]
                        Ok(Frame(REPLY_FOLLOWUP, value)) if value.starts_with("cli\t") || value.starts_with("gui\t") => {
                            if let Some((origin, nonce, result, summary)) = receive_followup(value, &reader_answers, &reader_followups) {
                                let (kind, receipt) = if origin == "cli" {
                                    (DESKTOP_PLAN_CONTROL, format!("{nonce}\t{result}"))
                                } else {
                                    (REPLY_FOLLOWUP, format!("receipt\t{nonce}\t{result}"))
                                };
                                {
                                    let _guard = reader_send_lock.lock().unwrap_or_else(|error| error.into_inner());
                                    if write_frame(&mut reader.get_ref(), kind, &receipt).is_err() { break; }
                                    if let Some(summary) = &summary
                                        && write_frame(&mut reader.get_ref(), REPLY_FOLLOWUP, summary).is_err() { break; }
                                }
                                if summary.is_some() {
                                    let wake = Frame(REPLY_FOLLOWUP, "refresh".into());
                                    if sender.send(Ok(Input::Guest(wake))).is_err() { break; }
                                }
                            }
                            continue;
                        }
                        Ok(Frame(TOOL_ACTIVITY, value)) if matches!(value.as_str(), "enable" | "enable-v2") => {
                            reader_answers.lock().unwrap_or_else(|e| e.into_inner())
                                .tool_activity_version = if value == "enable-v2" { 2 } else { 1 };
                            continue;
                        }
                        Ok(Frame(ANSWER_CONTROL, request)) => {
                            let mut state = reader_answers.lock().unwrap_or_else(|e| e.into_inner());
                            if request == "enable-live" {
                                state.live_reply_enabled = true;
                                continue;
                            }
                            if let Some(active) = &mut state.active
                                && (active.id == *request || request.split_once('\t').is_some_and(|(id, run)| {
                                    id == active.id && active.live_run.as_deref() == Some(run)
                                }))
                            {
                                active.instruction = None;
                                active.stop.store(true, Ordering::Release);
                                // 喚醒等候客體結果的前景工作。佇列滿時已有事件能喚醒它。
                                let _ = sender.try_send(frame.map(Input::Guest));
                            }
                            continue;
                        }
                        Ok(Frame(REPLY_INSTRUCTION, value)) if value == "enable" => {
                            reader_answers.lock().unwrap_or_else(|e| e.into_inner())
                                .instructions_enabled = true;
                            continue;
                        }
                        Ok(Frame(REPLY_INSTRUCTION, value)) => {
                            let mut state = reader_answers.lock().unwrap_or_else(|e| e.into_inner());
                            if let Some(id) = state.active.as_mut().and_then(|active| active.receive_instruction(value)) {
                                let wake = Frame(ANSWER_CONTROL, id);
                                let _ = sender.try_send(Ok(Input::Guest(wake)));
                            }
                            continue;
                        }
                        Ok(Frame(REPLY_QUESTION, value)) => {
                            let mut state = reader_answers.lock().unwrap_or_else(|e| e.into_inner());
                            if value == "enable" {
                                state.questions_enabled = true;
                            } else if let Some(active) = &mut state.active
                                && !active.stop.load(Ordering::Acquire)
                                && let Some(question) = &mut active.question
                                && question.receive(value)
                            {
                                let _ = sender.try_send(Ok(Input::Guest(Frame(ANSWER_CONTROL, String::new()))));
                            }
                            continue;
                        }
                        Ok(Frame(b';', value)) if value.is_empty() => {
                            let mut state =
                                reader_answers.lock().unwrap_or_else(|e| e.into_inner());
                            state.clears += 1;
                            if let Some(active) = &state.active
                                && active.temporary
                            {
                                active.stop.store(true, Ordering::Release);
                            }
                        }
                        Err(_) => {
                            let state = reader_answers.lock().unwrap_or_else(|e| e.into_inner());
                            if let Some(active) = &state.active {
                                active.stop.store(true, Ordering::Release);
                            }
                        }
                        _ => {}
                    }
                    let end = frame.is_err();
                    if sender.send(frame.map(Input::Guest)).is_err() || end {
                        break;
                    }
                }
            })?;
        Ok(Self {
            writer,
            #[cfg(any(target_os = "linux", test))]
            send_lock,
            inbox,
            inbox_sender,
            pending: VecDeque::new(),
            sequence: 0,
            background: None,
            answers,
            #[cfg(any(target_os = "linux", test))]
            followups,
        })
    }
    pub(crate) fn clear_requested(&self) -> bool {
        self.answers
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clears
            != 0
    }
    pub(crate) fn tool_activity_version(&self) -> u8 {
        self.answers.lock().unwrap_or_else(|e| e.into_inner()).tool_activity_version
    }
    pub(crate) fn acknowledge_clear(&self) {
        let mut state = self.answers.lock().unwrap_or_else(|e| e.into_inner());
        state.clears = state.clears.saturating_sub(1);
    }
    pub(crate) fn begin_answer(&mut self, temporary: bool, saved: Option<(&str, &str)>) -> Result<Arc<AtomicBool>> {
        self.sequence += 1;
        let id = self.sequence.to_string();
        let (stop, announced) = {
            let mut state = self.answers.lock().unwrap_or_else(|e| e.into_inner());
            ensure!(state.active.is_none(), "已有正在執行的前景回覆");
            let stop = Arc::new(AtomicBool::new(temporary && state.clears != 0));
            let live_run = state.live_reply_enabled.then(|| {
                saved.map_or_else(|| uuid::Uuid::new_v4().to_string(), |(_, run)| run.to_owned())
            });
            let announced = live_run.as_ref().map_or_else(|| id.clone(), |run| {
                let thread = saved.map_or("", |(thread, _)| thread);
                format!("{id}\t{run}\t{thread}")
            });
            state.active = Some(ActiveAnswer {
                id,
                live_run,
                #[cfg(any(target_os = "linux", test))]
                saved_thread: saved.map(|(thread, _)| thread.to_owned()),
                temporary,
                stop: stop.clone(),
                instruction: None,
                accepts_instruction: false,
                question: None,
            });
            (stop, announced)
        };
        if let Err(error) = self.send(ANSWER_CONTROL, &announced) {
            self.answers
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .active = None;
            return Err(error);
        }
        Ok(stop)
    }
    pub(crate) fn offer_reply_instruction(&mut self, first: bool) -> Result<()> {
        let payload = {
            let mut state = self.answers.lock().unwrap_or_else(|e| e.into_inner());
            if !state.instructions_enabled { return Ok(()); }
            let active = state.active.as_mut().context("找不到目前的前景回覆")?;
            ensure!(!active.temporary,"臨時對話無法補充前景回覆");
            active.accepts_instruction = true;
            format!("ready\t{}\t{}",active.id,u8::from(first))
        };
        self.send(REPLY_INSTRUCTION,&payload)
    }
    pub(crate) fn reply_instructions_enabled(&self) -> bool {
        self.answers.lock().unwrap_or_else(|e| e.into_inner()).instructions_enabled
    }

    pub(crate) fn reply_questions_available(&self) -> bool {
        let state = self.answers.lock().unwrap_or_else(|e| e.into_inner());
        state.questions_enabled && state.active.as_ref().is_some_and(|active| !active.temporary)
    }

    pub(crate) fn ask_reply_question(
        &mut self,
        prompt: &str,
        options: &[String],
        timeout: Duration,
    ) -> Result<(ReplyDecision, Option<String>)> {
        ensure!(self.reply_questions_available(), "reply_question_unavailable");
        // 重新連線後也使用新的識別碼，避免舊對話框的答覆套到復原的問題。
        let id = (uuid::Uuid::new_v4().as_u128() as u64).to_string();
        {
            let mut state = self.answers.lock().unwrap_or_else(|e| e.into_inner());
            let active = state.active.as_mut().context("reply_question_unavailable")?;
            if active.stop.load(Ordering::Acquire) {
                return Err(crate::fault("reply_stopped"));
            }
            ensure!(active.question.is_none(), "reply_question_pending");
            active.question = Some(PendingQuestion { id: id.clone(), options: options.len(), decision: None });
        }
        let mut payload = format!("show\t{id}\t{prompt}");
        for option in options {
            payload.push('\t');
            payload.push_str(option);
        }
        let status = self.send(REPLY_QUESTION, &payload)
            .and_then(|()| self.wait_reply_question(Instant::now() + timeout));
        let decision = self.answers.lock().unwrap_or_else(|e| e.into_inner())
            .active.as_mut().and_then(|active| active.question.take())
            .and_then(|question| question.decision);
        // 已收到的使用者決定仍須交還 Harness 存檔，即使這時關閉訊息已無法送達。
        let _ = self.send(REPLY_QUESTION, &format!("close\t{id}"));
        match decision {
            Some((decision, from_cli)) => Ok((decision, from_cli.then_some(id))),
            None => status.map(|()| (ReplyDecision::Expired, None)),
        }
    }

    fn wait_reply_question(&mut self, deadline: Instant) -> Result<()> {
        loop {
            {
                let state = self.answers.lock().unwrap_or_else(|e| e.into_inner());
                let active = state.active.as_ref().context("reply_question_unavailable")?;
                if active.stop.load(Ordering::Acquire) {
                    return Err(crate::fault("reply_stopped"));
                }
                let question = active.question.as_ref().context("reply_question_unavailable")?;
                if question.decision.is_some() {
                    return Ok(());
                }
            }
            match self.receive(Some(deadline)) {
                Ok(Input::Guest(Frame(ANSWER_CONTROL, _))) => (),
                Ok(input) => {
                    ensure!(self.pending.len() < QUEUE_CAPACITY, "reply_question_queue_full");
                    self.pending.push_back(input);
                }
                Err(error) if error.kind() == io::ErrorKind::TimedOut => return Ok(()),
                Err(error) => return Err(error.into()),
            }
        }
    }
    pub(crate) fn finish_answer(&mut self) -> Result<AnswerEnd> {
        let active = self
            .answers
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .active
            .take()
            .context("找不到目前的前景回覆")?;
        self.send(ANSWER_CONTROL, "")?;
        Ok(AnswerEnd {
            stopped: active.stop.load(Ordering::Acquire),
            instruction: active.instruction,
        })
    }
    pub fn send(&mut self, kind: u8, text: &str) -> Result<()> {
        #[cfg(any(target_os = "linux", test))]
        let _guard = self.send_lock.lock().unwrap_or_else(|error| error.into_inner());
        Ok(write_frame(&mut self.writer, kind, text)?)
    }

    #[cfg(any(target_os = "linux", test))]
    pub(crate) fn bind_followups(&mut self, directory: &std::path::Path) {
        *self.followups.lock().unwrap_or_else(|error| error.into_inner()) =
            Some(crate::store::followups::FollowUps::new(directory));
    }

    #[cfg(any(target_os = "linux", test))]
    pub(crate) fn with_followups<T>(
        &self, read: impl FnOnce(&crate::store::followups::FollowUps) -> Result<T>,
    ) -> Result<Option<T>> {
        self.followups.lock().unwrap_or_else(|error| error.into_inner()).as_ref().map(read).transpose()
    }
    pub fn send_text(&mut self, first: u8, continuation: u8, mut text: &str) -> Result<()> {
        let mut kind = first;
        loop {
            let mut end = text.len().min(LIMIT);
            while !text.is_char_boundary(end) {
                end -= 1;
            }
            self.send(kind, &text[..end])?;
            text = &text[end..];
            if text.is_empty() {
                return Ok(());
            }
            kind = continuation;
        }
    }
    pub(crate) fn plan_wake(&self) -> PlanWake {
        // 建立執行緒失敗時，呼叫端不會送出完成通知。
        PlanWake {
            inbox: self.inbox_sender.clone(),
            armed: false,
        }
    }

    #[cfg(target_os = "linux")]
    pub(crate) fn report_callback(&self, kind: u8, nonce: u32) -> impl FnOnce(Result<String>) + Send + 'static {
        let inbox = self.inbox_sender.clone();
        move |report| {
            if let Some(inbox) = inbox.upgrade() {
                let _ = inbox.send(Ok(Input::Report(kind, nonce, report)));
            }
        }
    }

    fn receive(&self, deadline: Option<Instant>) -> io::Result<Input> {
        let eof = || io::Error::new(io::ErrorKind::UnexpectedEof, "客體連線已結束");
        if let Some(until) = deadline {
            self.inbox
                .recv_timeout(until.saturating_duration_since(Instant::now()))
                .map_err(|e| match e {
                    RecvTimeoutError::Disconnected => eof(),
                    RecvTimeoutError::Timeout => io::ErrorKind::TimedOut.into(),
                })?
        } else {
            self.inbox.recv().map_err(|_| eof())?
        }
    }
    pub(crate) fn next_input(&mut self, deadline: Option<Instant>) -> io::Result<Input> {
        let input = match self.pending.pop_front() {
            Some(input) => input,
            None => self.receive(deadline)?,
        };
        if let Input::Guest(frame) = &input {
            self.observe_background(frame);
        }
        Ok(input)
    }

    pub fn next_frame(&mut self, deadline: Option<Instant>) -> io::Result<Frame> {
        loop {
            if let Input::Guest(frame) = self.next_input(deadline)? {
                return Ok(frame);
            }
        }
    }

    pub(crate) fn validate_kernel_call(path: &str, content: &str) -> Result<()> {
        ensure!(
            path.len() < 96
                && content.len() <= 4096
                && !path.contains(['\0', '\r', '\n', '\t'])
                && !content.contains('\0'),
            "invalid_kernel_arguments"
        );
        Ok(())
    }

    fn send_kernel_call(&mut self, name: &str, path: &str, content: &str) -> Result<String> {
        Self::validate_kernel_call(path, content)?;
        self.sequence += 1;
        let id = self.sequence.to_string();
        self.send(b'R', &format!("{id}\t{name}\t{path}\t{content}"))?;
        Ok(id)
    }

    pub(crate) fn start_background_read(&mut self, name: &str, path: &str) -> Result<()> {
        ensure!(self.background.is_none(), "background_read_pending");
        let id = self.send_kernel_call(name, path, "")?;
        self.background = Some(BackgroundReply { id, result: None });
        Ok(())
    }

    pub(crate) fn background_result(&mut self) -> Option<Result<String>> {
        self.background.as_mut()?.result.take()
    }

    pub(crate) fn clear_background_read(&mut self) {
        self.background = None;
    }

    fn is_background_reply(&self, frame: &Frame) -> bool {
        frame.0 == b'r'
            && self.background.as_ref().is_some_and(|background| {
                frame.1.split('\t').next() == Some(background.id.as_str())
            })
    }

    pub(crate) fn background_reply_queued(&self) -> bool {
        self.pending
            .iter()
            .any(|input| matches!(input, Input::Guest(frame) if self.is_background_reply(frame)))
    }

    fn kernel_reply(frame: &Frame, id: &str) -> Option<Result<String>> {
        if frame.0 != b'r' {
            return None;
        }
        let mut parts = frame.1.splitn(3, '\t');
        if parts.next()? != id {
            return None;
        }
        Some((|| {
            let status = parts.next();
            let value = parts.next().context("invalid_kernel_reply")?;
            match status {
                Some("ok") => Ok(value.into()),
                Some("error") if !value.is_empty() => Err(KernelRejected(value.into()).into()),
                _ => bail!("invalid_kernel_reply"),
            }
        })())
    }

    fn observe_background(&mut self, frame: &Frame) {
        if let Some(background) = &mut self.background
            && background.result.is_none()
            && let Some(result) = Self::kernel_reply(frame, &background.id)
        {
            background.result = Some(result);
        }
    }

    pub fn kernel_call(&mut self, name: &str, path: &str, content: &str) -> Result<String> {
        let stop = self
            .answers
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .active
            .as_ref()
            .map(|active| active.stop.clone());
        let stopped = || {
            stop.as_ref()
                .is_some_and(|stop| stop.load(Ordering::Acquire))
        };
        if stopped() {
            return Err(crate::fault("stopped_before_dispatch"));
        }
        let id = self.send_kernel_call(name, path, content)?;
        let until = Instant::now() + KERNEL_REPLY_LIMIT;
        loop {
            if stopped() {
                return Err(crate::fault("reply_stopped"));
            }
            let input = self
                .receive(Some(until))
                .context("kernel_reply_unavailable")?;
            if let Input::Guest(frame) = &input {
                if let Some(result) = Self::kernel_reply(frame, &id) {
                    return result;
                }
                if frame.0 == ANSWER_CONTROL
                    || (frame.0 == b'r' && !self.is_background_reply(frame))
                {
                    continue;
                }
                ensure!(
                    self.pending.len() < QUEUE_CAPACITY
                        || self
                            .pending
                            .iter()
                            .filter(|item| matches!(item, Input::Guest(_)))
                            .count()
                            < QUEUE_CAPACITY,
                    "kernel_queue_full"
                );
            }
            // 主機工作完成通知與暫停等桌面封包沿用接收順序。
            self.pending.push_back(input);
        }
    }
}
impl Drop for Wire {
    fn drop(&mut self) {
        let _ = self.writer.shutdown(Shutdown::Both);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn frame_short_writes() -> io::Result<()> {
        #[derive(Default)]
        struct Short(Vec<u8>, bool);
        impl Write for Short {
            fn flush(&mut self) -> io::Result<()> { Ok(()) }
            fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
                self.1 = !self.1;
                if self.1 { return Err(io::ErrorKind::Interrupted.into()); }
                let n = bytes.len().min(3);
                self.0.extend_from_slice(&bytes[..n]);
                Ok(n)
            }
        }
        let mut out = Short::default();
        for text in ["", "桌面", &"圖".repeat(6000)] {
            write_frame(&mut out, b'S', text)?;
        }
        let mut input = out.0.as_slice();
        for expected in ["", "桌面", &"圖".repeat(LIMIT / 3)] {
            let Frame(kind, text) = read_frame(&mut input)?;
            assert_eq!(kind, b'S');
            assert_eq!(text, expected);
        }
        assert!(input.is_empty());
        assert_eq!(write_frame(&mut &mut [][..], b'S', "").unwrap_err().kind(), io::ErrorKind::WriteZero);
        Ok(())
    }

    #[test]
    fn app_frame_length_boundaries() -> io::Result<()> {
        for kind in [APP_IMPORT, b'h', b'b'] {
            for n in [65534, 65535, 65536] {
                let text = "x".repeat(n);
                let mut data = Vec::new();
                write_frame(&mut data, kind, &text)?;
                assert_eq!(data.len(), n + if n < 65535 { 5 } else { 9 });
                assert_eq!(read_frame(&mut data.as_slice())?.1, text);
            }
            let header = [0xa5, 0x5a, kind, 255, 255, 1, 0, 0, 4];
            assert!(matches!(read_frame(&mut header.as_slice()), Err(e) if e.kind() == io::ErrorKind::InvalidData));
        }
        assert_eq!(payload_limit(b'S'), 16384);
        Ok(())
    }

    #[test]
    fn web_script_frame_preserves_the_entire_program() -> io::Result<()> {
        let limit = crate::apps::WEB_SCRIPT_LIMIT;
        let text = "頁".repeat(limit / 3) + &"x".repeat(limit % 3);
        assert_eq!(text.len(), limit);
        let mut data = Vec::new();
        write_frame(&mut data, b'h', &text)?;
        assert_eq!(read_frame(&mut data.as_slice())?.1, text);
        data.clear();
        assert!(write_frame(&mut data, b'h', &(text + "!")).is_err());
        assert!(data.is_empty());
        Ok(())
    }

    #[test]
    fn live_stop_checks_the_attempt_and_keeps_the_legacy_control_path() -> Result<()> {
        let (host, mut peer) = UnixStream::pair()?;
        let mut wire = Wire::new(host)?;
        peer.set_read_timeout(Some(Duration::from_secs(2)))?;
        let deadline = || Some(Instant::now() + Duration::from_secs(2));
        let run = "11111111-2222-4333-8444-555555555555";
        let expired = "11111111-2222-4333-8444-555555555556";
        write_frame(&mut peer, ANSWER_CONTROL, "enable-live")?;
        write_frame(&mut peer, b'G', "zh-TW")?;
        assert_eq!(wire.next_frame(deadline())?.0, b'G');

        let stop = wire.begin_answer(false, Some(("conversation-one", run)))?;
        assert_eq!(read_frame(&mut peer)?.1, format!("1\t{run}\tconversation-one"));
        write_frame(&mut peer, ANSWER_CONTROL, &format!("1\t{expired}"))?;
        write_frame(&mut peer, b'G', "zh-TW")?;
        assert_eq!(wire.next_frame(deadline())?.0, b'G');
        assert!(!stop.load(Ordering::Acquire));
        write_frame(&mut peer, ANSWER_CONTROL, &format!("1\t{run}"))?;
        assert_eq!(wire.next_frame(deadline())?.0, ANSWER_CONTROL);
        assert!(wire.finish_answer()?.stopped && read_frame(&mut peer)?.1.is_empty());

        let stop = wire.begin_answer(true, None)?;
        let announced = read_frame(&mut peer)?.1;
        let (id, scope) = announced.split_once('\t').unwrap();
        let (temporary, thread) = scope.split_once('\t').unwrap();
        assert!(uuid::Uuid::parse_str(temporary).is_ok() && temporary != run && thread.is_empty());
        write_frame(&mut peer, ANSWER_CONTROL, id)?;
        assert_eq!(wire.next_frame(deadline())?.0, ANSWER_CONTROL);
        assert!(stop.load(Ordering::Acquire) && wire.finish_answer()?.stopped);
        Ok(())
    }

    #[test]
    fn followups_commit_while_the_active_answer_is_still_running() -> Result<()> {
        let directory = tempfile::tempdir()?;
        let (host, mut guest) = UnixStream::pair()?;
        let mut wire = Wire::new(host)?;
        wire.bind_followups(directory.path());
        guest.set_read_timeout(Some(Duration::from_secs(2)))?;
        write_frame(&mut guest, ANSWER_CONTROL, "enable-live")?;
        write_frame(&mut guest, b'G', "zh-TW")?;
        wire.next_frame(Some(Instant::now() + Duration::from_secs(2)))?;
        let thread = "target-thread";
        let after = uuid::Uuid::new_v4().to_string();
        let stop = wire.begin_answer(false, Some((thread, &after)))?;
        assert_eq!(read_frame(&mut guest)?.0, ANSWER_CONTROL);

        let deadline = || crate::session::retention_clock().as_millis() + 2000;
        for (id, end, target, code) in [(1, 0, thread, "x"), (2, deadline(), "other", "t")] {
            write_frame(&mut guest, REPLY_FOLLOWUP, &format!("cli\t{id}\t{end}\tfollowup-add\t{target}\t{after}\t後續問題"))?;
            let Frame(kind, value) = read_frame(&mut guest)?;
            assert_eq!((kind, value), (DESKTOP_PLAN_CONTROL, format!("{id}\t{code}")));
        }
        write_frame(&mut guest, REPLY_FOLLOWUP,
            &format!("gui\t3\t{}\tfollowup-add\t{thread}\t{after}\t後續問題\n\t第二行", deadline()))?;
        let Frame(kind, receipt) = read_frame(&mut guest)?;
        let run = receipt.strip_prefix("receipt\t3\ts\t").unwrap();
        assert_eq!(kind, REPLY_FOLLOWUP);
        assert_eq!(read_frame(&mut guest)?.1, format!("state\t{thread}\t1\t{run}\t0\t後續問題"));
        let pending = serde_json::to_value(crate::store::followups::read(directory.path())?)?;
        assert_eq!(pending[0]["prompt"], "後續問題\n\t第二行");
        assert!(!stop.load(Ordering::Acquire));

        write_frame(&mut guest, REPLY_FOLLOWUP, &format!("gui\t4\t{}\tfollowup-list\t{thread}", deadline()))?;
        assert_eq!(read_frame(&mut guest)?.1, format!("receipt\t4\ts\t{thread}\n{run}\t後續問題"));
        write_frame(&mut guest, REPLY_FOLLOWUP, &format!("gui\t5\t{}\tfollowup-item\t{thread}\t{run}", deadline()))?;
        let detail = read_frame(&mut guest)?.1;
        let (revision, original) = detail.strip_prefix(&format!("receipt\t5\ts\t{run}\t"))
            .unwrap().split_once('\t').unwrap();
        assert_eq!(original, "後續問題\n\t第二行");
        write_frame(&mut guest, REPLY_FOLLOWUP,
            &format!("cli\t6\t{}\tfollowup-edit\t{run}\t{revision}\t修訂\n\t第二行", deadline()))?;
        assert_eq!(read_frame(&mut guest)?.1, "6\ts");
        assert_eq!(read_frame(&mut guest)?.1, format!("state\t{thread}\t1\t{run}\t0\t修訂"));
        write_frame(&mut guest, REPLY_FOLLOWUP,
            &format!("gui\t7\t{}\tfollowup-edit\t{run}\t{revision}\t衝突", deadline()))?;
        assert_eq!(read_frame(&mut guest)?.1, "receipt\t7\tr");

        write_frame(&mut guest, REPLY_FOLLOWUP, &format!("cli\t8\t{}\tfollowup-cancel\t{run}", deadline()))?;
        assert_eq!(read_frame(&mut guest)?.1, "8\ts");
        assert_eq!(read_frame(&mut guest)?.1, format!("state\t{thread}\t0\t\t0\t"));
        assert!(crate::store::followups::read(directory.path())?.is_empty());
        assert!(!stop.load(Ordering::Acquire));
        Ok(())
    }

    #[test]
    fn reply_question_rejects_stale_answers_and_preserves_queued_commands() -> Result<()> {
        let (host, mut guest) = UnixStream::pair()?;
        let mut wire = Wire::new(host)?;
        guest.set_read_timeout(Some(Duration::from_secs(2)))?;
        write_frame(&mut guest, REPLY_QUESTION, "enable")?;
        write_frame(&mut guest, b'G', "zh-TW")?;
        assert_eq!(wire.next_frame(Some(Instant::now() + Duration::from_secs(2)))?.0, b'G');
        wire.begin_answer(false, None)?;
        let peer = thread::spawn(move || -> Result<()> {
            assert_eq!(read_frame(&mut guest)?.0, ANSWER_CONTROL);
            let Frame(kind, payload) = read_frame(&mut guest)?;
            assert_eq!(kind, REPLY_QUESTION);
            let id = payload.split('\t').nth(1).unwrap();
            assert!(payload.ends_with("\t選格式\tPDF\tMarkdown"));
            write_frame(&mut guest, REPLY_QUESTION, "cli\t91\tskip")?;
            write_frame(&mut guest, REPLY_QUESTION, &format!("cli\t{id}\tbase64\t/w=="))?;
            write_frame(&mut guest, REPLY_QUESTION, &format!("cli\t{id}\tchoice\t4"))?;
            write_frame(&mut guest, b'G', "ja")?;
            write_frame(&mut guest, REPLY_QUESTION, &format!("{id}\tchoice\t1"))?;
            write_frame(&mut guest, REPLY_QUESTION, &format!("cli\t{id}\tskip"))?;
            assert_eq!(read_frame(&mut guest)?.1, format!("close\t{id}"));
            Ok(())
        });
        let result = wire.ask_reply_question("選格式", &["PDF".into(), "Markdown".into()], Duration::from_secs(2))?;
        assert_eq!(result, (ReplyDecision::Choice(1), None));
        let Frame(kind, value) = wire.next_frame(Some(Instant::now() + Duration::from_secs(2)))?;
        assert_eq!((kind, value.as_str()), (b'G', "ja"));
        peer.join().unwrap()?;
        Ok(())
    }

    #[test]
    fn reply_question_expires_or_stops_without_leaving_a_waiter() -> Result<()> {
        let (host, mut guest) = UnixStream::pair()?;
        guest.set_read_timeout(Some(Duration::from_secs(2)))?;
        let mut wire = Wire::new(host)?;
        write_frame(&mut guest, REPLY_QUESTION, "enable")?;
        write_frame(&mut guest, b'G', "zh-TW")?;
        wire.next_frame(Some(Instant::now() + Duration::from_secs(2)))?;
        wire.begin_answer(false, None)?;
        let peer = thread::spawn(move || -> Result<()> {
            let Frame(kind, turn) = read_frame(&mut guest)?;
            assert_eq!(kind, ANSWER_CONTROL);
            let Frame(_, first) = read_frame(&mut guest)?;
            let old_id = first.split('\t').nth(1).unwrap();
            assert_eq!(read_frame(&mut guest)?.1, format!("close\t{old_id}"));
            let Frame(_, second) = read_frame(&mut guest)?;
            let id = second.split('\t').nth(1).unwrap();
            assert_ne!(old_id, id);
            write_frame(&mut guest, REPLY_QUESTION, &format!("{old_id}\ttext\t已過期"))?;
            write_frame(&mut guest, ANSWER_CONTROL, &turn)?;
            assert_eq!(read_frame(&mut guest)?.1, format!("close\t{id}"));
            Ok(())
        });
        assert_eq!(wire.ask_reply_question("未回答", &[], Duration::from_millis(30))?, (ReplyDecision::Expired, None));
        let error = wire.ask_reply_question("等待時停止", &[], Duration::from_secs(2)).unwrap_err();
        assert_eq!(crate::status_code(&error), "reply_stopped");
        peer.join().unwrap()?;
        Ok(())
    }

    #[test]
    fn reply_question_keeps_an_accepted_answer_when_the_guest_disconnects() -> Result<()> {
        let (host, mut guest) = UnixStream::pair()?;
        let mut wire = Wire::new(host)?;
        guest.set_read_timeout(Some(Duration::from_secs(3)))?;
        write_frame(&mut guest, REPLY_QUESTION, "enable")?;
        write_frame(&mut guest, b'G', "zh-TW")?;
        wire.next_frame(Some(Instant::now() + Duration::from_secs(2)))?;
        wire.begin_answer(false, None)?;
        let peer = thread::spawn(move || -> Result<()> {
            assert_eq!(read_frame(&mut guest)?.0, ANSWER_CONTROL);
            let Frame(kind, prompt) = read_frame(&mut guest)?;
            assert_eq!(kind, REPLY_QUESTION);
            let id = prompt.split('\t').nth(1).context("缺少問題識別碼")?;
            guest.shutdown(Shutdown::Read)?;
            write_frame(&mut guest, REPLY_QUESTION, &format!("{id}\ttext\t保留這個答覆"))?;
            guest.shutdown(Shutdown::Write)?;
            Ok(())
        });
        assert_eq!(
            wire.ask_reply_question("選擇格式", &[], Duration::from_secs(2))?,
            (ReplyDecision::Text("保留這個答覆".into()), None),
        );
        peer.join().unwrap()?;
        Ok(())
    }

    #[test]
    fn reply_instruction_can_interrupt_a_waiting_question() -> Result<()> {
        let (host, mut guest) = UnixStream::pair()?;
        guest.set_read_timeout(Some(Duration::from_secs(3)))?;
        let mut wire = Wire::new(host)?;
        write_frame(&mut guest, REPLY_QUESTION, "enable")?;
        write_frame(&mut guest, REPLY_INSTRUCTION, "enable")?;
        write_frame(&mut guest, b'G', "zh-TW")?;
        wire.next_frame(Some(Instant::now() + Duration::from_secs(2)))?;
        wire.begin_answer(false, None)?;
        wire.offer_reply_instruction(true)?;
        let peer = thread::spawn(move || -> Result<()> {
            let Frame(kind, turn) = read_frame(&mut guest)?;
            assert_eq!(kind, ANSWER_CONTROL);
            assert_eq!(read_frame(&mut guest)?.0, REPLY_INSTRUCTION);
            assert_eq!(read_frame(&mut guest)?.0, REPLY_QUESTION);
            write_frame(&mut guest, REPLY_INSTRUCTION, &format!("{turn}\t請直接使用 Markdown"))?;
            assert!(read_frame(&mut guest)?.1.starts_with("close\t"));
            assert_eq!(read_frame(&mut guest)?.0, ANSWER_CONTROL);
            Ok(())
        });
        let error = wire.ask_reply_question("選擇格式", &[], Duration::from_secs(2)).unwrap_err();
        assert_eq!(crate::status_code(&error), "reply_stopped");
        let end = wire.finish_answer()?;
        assert!(end.stopped);
        assert_eq!(end.instruction.unwrap().text, "請直接使用 Markdown");
        peer.join().unwrap()?;
        Ok(())
    }

    #[test]
    fn foreground_call_preserves_a_background_reply() -> Result<()> {
        let (host, mut guest) = UnixStream::pair()?;
        let mut wire = Wire::new(host)?;
        wire.start_background_read("metrics", "")?;
        let worker = thread::spawn(move || -> io::Result<()> {
            let Frame(kind, read) = read_frame(&mut guest)?;
            assert_eq!(kind, b'R');
            let (background, command) = read.split_once('\t').unwrap();
            assert_eq!(command, "metrics\t\t");
            let Frame(kind, read) = read_frame(&mut guest)?;
            assert_eq!(kind, b'R');
            let (foreground, command) = read.split_once('\t').unwrap();
            assert_eq!(command, "uname\t\t");
            write_frame(&mut guest, b'{', "pause\tplan")?;
            write_frame(&mut guest, b'r', &format!("{background}\tok\tGPU 4 %"))?;
            write_frame(&mut guest, b'r', &format!("{foreground}\tok\tARM64"))?;
            Ok(())
        });
        assert_eq!(wire.kernel_call("uname", "", "")?, "ARM64");
        assert!(wire.background_reply_queued());
        assert!(matches!(wire.next_frame(None)?, Frame(b'{', _)));
        assert!(wire.background_result().is_none());
        assert!(matches!(wire.next_frame(None)?, Frame(b'r', _)));
        assert_eq!(wire.background_result().unwrap()?, "GPU 4 %");
        worker.join().unwrap()?;
        Ok(())
    }

    #[test]
    fn foreground_call_buffers_worker_notification_after_queued_controls() -> Result<()> {
        let (host, _guest) = UnixStream::pair()?;
        let mut wire = Wire::new(host)?;
        let sender = wire.inbox_sender.upgrade().unwrap();
        assert!(
            sender
                .send(Ok(Input::Guest(Frame(b'{', "pause\tplan".into()))))
                .is_ok()
        );
        drop(wire.plan_wake().arm());
        assert!(
            sender
                .send(Ok(Input::Guest(Frame(b'r', "1\tok\tARM64".into()))))
                .is_ok()
        );

        assert_eq!(wire.kernel_call("uname", "", "")?, "ARM64");
        assert!(
            matches!(wire.next_input(None)?, Input::Guest(Frame(b'{', value)) if value == "pause\tplan")
        );
        assert!(matches!(wire.next_input(None)?, Input::PlanReady));
        Ok(())
    }
}
