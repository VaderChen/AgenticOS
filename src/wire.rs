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
fn payload_limit(kind: u8) -> usize {
    if kind == APP_IMPORT {
        crate::apps::MANIFEST_LIMIT
    } else {
        LIMIT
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
    let n = u16::from_le_bytes([header[1], header[2]]) as usize;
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
    let mut end = text.len().min(payload_limit(kind));
    while !text.is_char_boundary(end) {
        end -= 1;
    }
    let [lo, hi] = (end as u16).to_le_bytes();
    let mut data = Vec::with_capacity(5 + end);
    data.extend([0xa5, 0x5a, kind, lo, hi]);
    data.extend_from_slice(&text.as_bytes()[..end]);
    w.write_all(&data)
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
    inbox: Receiver<io::Result<Input>>,
    inbox_sender: Weak<InboxSender>,
    pending: VecDeque<Input>,
    sequence: u64,
    background: Option<BackgroundReply>,
    answers: Arc<Mutex<Answers>>,
}

struct ActiveAnswer {
    id: String,
    live_run: Option<String>,
    temporary: bool,
    stop: Arc<AtomicBool>,
    instruction: Option<String>,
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
    pub(crate) text: String,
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
    tool_activity_details: bool,
    live_reply_enabled: bool,
}

impl Wire {
    pub fn new(writer: UnixStream) -> io::Result<Self> {
        let mut reader = BufReader::new(writer.try_clone()?);
        let (sender, inbox) = mpsc::sync_channel(QUEUE_CAPACITY);
        let sender = Arc::new(sender);
        let inbox_sender = Arc::downgrade(&sender);
        let answers = Arc::new(Mutex::new(Answers::default()));
        let reader_answers = answers.clone();
        thread::Builder::new()
            .name("guest-uart".into())
            .spawn(move || {
                loop {
                    let frame = read_frame(&mut reader);
                    match &frame {
                        Ok(Frame(TOOL_ACTIVITY, value)) if value == "enable" => {
                            reader_answers.lock().unwrap_or_else(|e| e.into_inner())
                                .tool_activity_details = true;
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
                            if let Some((id, text)) = value.split_once('\t')
                                && valid_reply_instruction(text)
                            {
                                let mut state = reader_answers.lock().unwrap_or_else(|e| e.into_inner());
                                if let Some(active) = &mut state.active
                                    && active.accepts_instruction && active.id == id
                                    && !active.stop.load(Ordering::Acquire)
                                {
                                    active.instruction = Some(text.to_owned());
                                    active.stop.store(true, Ordering::Release);
                                    let wake = Frame(ANSWER_CONTROL, id.to_owned());
                                    let _ = sender.try_send(Ok(Input::Guest(wake)));
                                }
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
            inbox,
            inbox_sender,
            pending: VecDeque::new(),
            sequence: 0,
            background: None,
            answers,
        })
    }
    pub(crate) fn clear_requested(&self) -> bool {
        self.answers
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clears
            != 0
    }
    pub(crate) fn tool_activity_details(&self) -> bool {
        self.answers.lock().unwrap_or_else(|e| e.into_inner()).tool_activity_details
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
            instruction: active.instruction.map(|text| ReplyInstruction { answer_id: active.id,text }),
        })
    }
    pub fn send(&mut self, kind: u8, text: &str) -> Result<()> {
        Ok(write_frame(&mut self.writer, kind, text)?)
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
