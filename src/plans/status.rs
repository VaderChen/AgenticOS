//! 從已提交的桌面快照查閱及追蹤計畫進度。
use super::{Plan, PlanQuestion, PlanSnapshot, State};
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{
    io::{self, Write},
    path::{Path, PathBuf},
};

const USAGE: &str = "用法  agenticos --plan-status [計畫識別碼] [--watch] [--json] [--data-dir 目錄]\n\
  指定識別碼可查看個別計畫。--watch 持續回報變更，直到指定計畫結束。\n\
  --watch --json 以每行一份快照的 JSONL 格式輸出。";

#[derive(Default)]
struct Options {
    id: Option<String>,
    directory: Option<PathBuf>,
    watch: bool,
    json: bool,
}

impl Options {
    fn parse(mut args: impl Iterator<Item = String>) -> Result<Option<Self>> {
        let mut options = Self::default();
        while let Some(arg) = args.next() {
            match arg.as_str() {
                "--watch" if !options.watch => options.watch = true,
                "--json" if !options.json => options.json = true,
                "--data-dir" if options.directory.is_none() => {
                    options.directory = Some(args.next().context("--data-dir 缺少路徑")?.into());
                }
                "--help" | "-h" => return Ok(None),
                id if options.id.is_none() && !id.is_empty() && !id.starts_with('-') => {
                    options.id = Some(arg);
                }
                _ => bail!("{USAGE}"),
            }
        }
        Ok(Some(options))
    }
}

#[derive(Serialize)]
struct ToolProgress {
    complete: usize,
    total: usize,
}

#[derive(Serialize)]
struct Status<'a> {
    id: &'a str,
    state: &'static str,
    goal: &'a str,
    steps_complete: usize,
    steps_total: usize,
    current_step: Option<&'a str>,
    rounds_used: u8,
    round_limit: u8,
    pending_tools: Option<ToolProgress>,
    retry_at_ms: Option<i64>,
    waiting_reason: Option<&'a str>,
    question: Option<&'a PlanQuestion>,
}

impl<'a> Status<'a> {
    fn from_plan(plan: &'a Plan, now: i64) -> Self {
        let steps_complete = plan.completed();
        Self {
            id: &plan.id,
            state: plan.key(),
            goal: &plan.goal,
            steps_complete,
            steps_total: plan.steps.len(),
            current_step: plan
                .steps
                .get(steps_complete)
                .map(|step| step.title.as_str()),
            rounds_used: plan.rounds,
            round_limit: plan.round_limit(),
            pending_tools: plan
                .batch_progress()
                .map(|(complete, total)| ToolProgress { complete, total }),
            retry_at_ms: plan.retry_at(now),
            waiting_reason: (!plan.note.is_empty()).then_some(plan.note.as_str()),
            question: plan.active_question(),
        }
    }

    fn write_text(&self, output: &mut impl Write) -> io::Result<()> {
        let tools = self
            .pending_tools
            .as_ref()
            .map(|p| format!("{}/{}", p.complete, p.total));
        let retry = self
            .retry_at_ms
            .and_then(chrono::DateTime::from_timestamp_millis)
            .map(|time| time.with_timezone(&chrono::Local).to_rfc3339());
        let reason = self
            .question
            .map(|q| q.prompt.as_str())
            .or(self.waiting_reason);
        writeln!(
            output,
            "{}\t{}\t{}/{}\t{}/{}\t{}\t{}\t{}\t{}\t{}",
            one_line(self.id),
            self.state,
            self.steps_complete,
            self.steps_total,
            self.rounds_used,
            self.round_limit,
            tools.as_deref().unwrap_or("-"),
            retry.as_deref().unwrap_or("-"),
            one_line(self.current_step.unwrap_or("-")),
            one_line(reason.unwrap_or("-")),
            one_line(self.goal)
        )
    }
}

fn one_line(input: &str) -> String {
    input.replace(char::is_control, " ")
}

pub(crate) fn for_conversation(
    plans: &[Plan],
    thread: &str,
    id: &str,
) -> Result<serde_json::Value> {
    let plan = plans
        .iter()
        .rev()
        .find(|plan| {
            !thread.is_empty() && plan.thread == thread && (id.is_empty() || plan.id == id)
        })
        .ok_or_else(|| crate::fault("plan_not_found"))?;
    Ok(serde_json::to_value(Status::from_plan(
        plan,
        chrono::Utc::now().timestamp_millis(),
    ))?)
}

fn render(
    snapshot: &PlanSnapshot,
    id: Option<&str>,
    json: bool,
    output: &mut Vec<u8>,
) -> Result<bool> {
    output.clear();
    let now = chrono::Utc::now().timestamp_millis();
    let finished = if let Some(id) = id {
        let plan = snapshot
            .plans
            .iter()
            .find(|plan| plan.id == id)
            .context("找不到計畫")?;
        let status = Status::from_plan(plan, now);
        if json {
            serde_json::to_writer(&mut *output, &status)?;
        } else {
            status.write_text(output)?;
        }
        matches!(plan.state, State::Done | State::Cancelled)
    } else {
        let statuses = snapshot
            .plans
            .iter()
            .rev()
            .map(|plan| Status::from_plan(plan, now));
        if json {
            serde_json::to_writer(&mut *output, &statuses.collect::<Vec<_>>())?;
        } else {
            for status in statuses {
                status.write_text(output)?;
            }
        }
        false
    };
    if json {
        output.push(b'\n');
    }
    Ok(finished)
}

fn run(options: Options, output: &mut impl Write) -> Result<()> {
    let directory = match options.directory {
        Some(path) => path,
        None => PlanSnapshot::default_directory()?,
    };
    // 先訂閱再讀第一份快照，讓初次輸出期間的變更也能喚醒追蹤。
    let mut watch = options
        .watch
        .then(|| watch::Changes::new(&directory))
        .transpose()?;
    let mut previous = None;
    let mut current = Vec::new();
    loop {
        let finished = render(
            &PlanSnapshot::read(&directory)?,
            options.id.as_deref(),
            options.json,
            &mut current,
        )?;
        if previous.as_ref() != Some(&current) {
            output.write_all(&current)?;
            output.flush()?;
            current = previous.replace(current).unwrap_or_default();
        }
        match &mut watch {
            Some(watch) if !finished => watch.wait()?,
            _ => return Ok(()),
        }
    }
}

pub fn cli(args: impl Iterator<Item = String>) -> Result<()> {
    let mut output = io::stdout().lock();
    let result = match Options::parse(args)? {
        Some(options) => run(options, &mut output),
        None => writeln!(output, "{USAGE}").map_err(Into::into),
    };
    if result.as_ref().is_err_and(|error| {
        error
            .downcast_ref::<io::Error>()
            .is_some_and(|error| error.kind() == io::ErrorKind::BrokenPipe)
    }) {
        return Ok(());
    }
    result
}

#[cfg(target_os = "linux")]
mod watch {
    use super::*;
    use crate::plans::SNAPSHOT_NAME;
    use std::{
        ffi::CString,
        fs::File,
        io::Read,
        os::{
            fd::{AsRawFd, FromRawFd},
            unix::ffi::OsStrExt,
        },
    };

    pub(super) struct Changes(File);

    impl Changes {
        pub(super) fn new(directory: &Path) -> Result<Self> {
            let directory =
                CString::new(directory.as_os_str().as_bytes()).context("無效的資料目錄")?;
            let raw = unsafe { libc::inotify_init1(libc::IN_CLOEXEC) };
            if raw < 0 {
                return Err(io::Error::last_os_error()).context("無法建立計畫狀態監看");
            }
            let file = unsafe { File::from_raw_fd(raw) };
            let mask = libc::IN_ONLYDIR
                | libc::IN_MOVED_TO
                | libc::IN_CLOSE_WRITE
                | libc::IN_DELETE
                | libc::IN_MOVED_FROM
                | libc::IN_DELETE_SELF
                | libc::IN_MOVE_SELF;
            if unsafe { libc::inotify_add_watch(file.as_raw_fd(), directory.as_ptr(), mask) } < 0 {
                return Err(io::Error::last_os_error()).context("無法監看計畫資料目錄");
            }
            Ok(Self(file))
        }

        pub(super) fn wait(&mut self) -> Result<()> {
            const HEADER: usize = std::mem::size_of::<libc::inotify_event>();
            let mut buffer = [0u8; 4096];
            loop {
                let count = match self.0.read(&mut buffer) {
                    Err(error) if error.kind() == io::ErrorKind::Interrupted => continue,
                    result => result?,
                };
                ensure!(count > 0, "計畫狀態監看已關閉");
                let mut bytes = &buffer[..count];
                let mut changed = false;
                while !bytes.is_empty() {
                    ensure!(bytes.len() >= HEADER, "計畫狀態通知格式無效");
                    let event = unsafe {
                        bytes
                            .as_ptr()
                            .cast::<libc::inotify_event>()
                            .read_unaligned()
                    };
                    let names_len = event.len as usize;
                    ensure!(names_len <= bytes.len() - HEADER, "計畫狀態通知長度無效");
                    let (name, rest) = bytes[HEADER..].split_at(names_len);
                    let name = name.split(|&byte| byte == 0).next().unwrap_or_default();
                    bytes = rest;
                    ensure!(
                        event.mask & (libc::IN_IGNORED | libc::IN_DELETE_SELF | libc::IN_MOVE_SELF)
                            == 0,
                        "計畫資料目錄已移動或移除",
                    );
                    changed |=
                        event.mask & libc::IN_Q_OVERFLOW != 0 || name == SNAPSHOT_NAME.as_bytes();
                }
                if changed {
                    return Ok(());
                }
            }
        }
    }
}

#[cfg(target_os = "macos")]
mod watch {
    use super::*;
    use std::{
        fs::{File, OpenOptions},
        os::{
            fd::{AsRawFd, FromRawFd},
            unix::fs::OpenOptionsExt,
        },
        ptr,
    };

    pub(super) struct Changes {
        queue: File,
        _directory: File,
    }

    impl Changes {
        pub(super) fn new(directory: &Path) -> Result<Self> {
            let directory = OpenOptions::new()
                .read(true)
                .custom_flags(libc::O_DIRECTORY | libc::O_EVTONLY)
                .open(directory)?;
            let raw = unsafe { libc::kqueue() };
            if raw < 0 {
                return Err(io::Error::last_os_error()).context("無法建立計畫狀態監看");
            }
            let queue = unsafe { File::from_raw_fd(raw) };
            let change = libc::kevent {
                ident: directory.as_raw_fd() as _,
                filter: libc::EVFILT_VNODE,
                flags: libc::EV_ADD | libc::EV_CLEAR,
                fflags: libc::NOTE_WRITE
                    | libc::NOTE_RENAME
                    | libc::NOTE_DELETE
                    | libc::NOTE_REVOKE,
                data: 0,
                udata: ptr::null_mut(),
            };
            if unsafe { libc::fcntl(raw, libc::F_SETFD, libc::FD_CLOEXEC) } < 0
                || unsafe { libc::kevent(raw, &change, 1, ptr::null_mut(), 0, ptr::null()) } < 0
            {
                return Err(io::Error::last_os_error()).context("無法監看計畫資料目錄");
            }
            Ok(Self {
                queue,
                _directory: directory,
            })
        }

        pub(super) fn wait(&mut self) -> Result<()> {
            loop {
                let mut event = std::mem::MaybeUninit::<libc::kevent>::uninit();
                let ready = unsafe {
                    libc::kevent(
                        self.queue.as_raw_fd(),
                        ptr::null(),
                        0,
                        event.as_mut_ptr(),
                        1,
                        ptr::null(),
                    )
                };
                if ready < 0 {
                    let error = io::Error::last_os_error();
                    if error.kind() == io::ErrorKind::Interrupted {
                        continue;
                    }
                    return Err(error.into());
                }
                ensure!(ready == 1, "計畫狀態監看已關閉");
                let event = unsafe { event.assume_init() };
                if event.flags & libc::EV_ERROR != 0 {
                    return Err(io::Error::from_raw_os_error(event.data as i32).into());
                }
                ensure!(
                    event.fflags & (libc::NOTE_RENAME | libc::NOTE_DELETE | libc::NOTE_REVOKE) == 0,
                    "計畫資料目錄已移動或移除",
                );
                return Ok(());
            }
        }
    }
}
