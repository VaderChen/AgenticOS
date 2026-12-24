//! CUPS 用戶端共用層。桌面會以檔案帳號執行，Agent 只取得該帳號的佇列快照。
use crate::process;
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{
    ffi::{OsStr, OsString},
    fs::{File, OpenOptions},
    io::{self, Seek, Write},
    os::{fd::FromRawFd, unix::fs::OpenOptionsExt},
    path::Path,
    process::Command,
    sync::atomic::AtomicBool,
    time::{Duration, Instant},
};

mod ipp;

const ROW_LIMIT: usize = 96;
const OUTPUT_LIMIT: u64 = 128 * 1024;
const HISTORY_OUTPUT_LIMIT: u64 = 512 * 1024;
const COMMAND_TIMEOUT: Duration = Duration::from_secs(12);
const SUBMIT_TIMEOUT: Duration = Duration::from_secs(90);

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
enum State {
    Ready,
    ClientMissing,
    Unavailable,
}

impl State {
    fn token(self) -> &'static str {
        match self {
            Self::Ready => "ready",
            Self::ClientMissing => "client_missing",
            Self::Unavailable => "unavailable",
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
enum PrinterState {
    Idle,
    Printing,
    Stopped,
    Unknown,
}

#[derive(Serialize)]
struct Printer {
    name: String,
    state: PrinterState,
    default: bool,
}

#[derive(Serialize)]
struct Job {
    id: String,
    bytes: u64,
}

#[derive(Clone, Copy, Default, Serialize)]
#[serde(rename_all = "snake_case")]
#[repr(u8)]
enum Outcome {
    #[default]
    Unknown,
    Completed,
    Warnings,
    Errors,
    Cancelled,
    Aborted,
    QueuedInDevice,
}

impl Outcome {
    fn from_alerts(alerts: &str) -> Self {
        let mut outcome = Self::Unknown;
        for reason in alerts.split_ascii_whitespace() {
            match reason {
                "aborted-by-system" | "job-aborted-by-system" => return Self::Aborted,
                "job-canceled-by-user" | "job-canceled-by-operator" | "job-canceled-at-device" => {
                    return Self::Cancelled;
                }
                "job-completed-with-errors" => outcome = Self::Errors,
                "job-completed-with-warnings" if !matches!(outcome, Self::Errors) => {
                    outcome = Self::Warnings
                }
                "queued-in-device" if matches!(outcome, Self::Unknown | Self::Completed) => {
                    outcome = Self::QueuedInDevice
                }
                "job-completed-successfully" if matches!(outcome, Self::Unknown) => {
                    outcome = Self::Completed
                }
                _ => {}
            }
        }
        outcome
    }

    fn group(self) -> &'static str {
        match self {
            Self::Completed => "completed",
            Self::Warnings | Self::Errors | Self::Aborted => "attention",
            Self::Cancelled => "cancelled",
            Self::QueuedInDevice | Self::Unknown => "other",
        }
    }

    fn label(self) -> &'static str {
        match self {
            Self::Unknown => "結果未知",
            Self::Completed => "已完成",
            Self::Warnings => "有警告",
            Self::Errors => "有錯誤",
            Self::Cancelled => "已取消",
            Self::Aborted => "已中止",
            Self::QueuedInDevice => "已交付裝置",
        }
    }
}

#[derive(Serialize)]
struct HistoryJob {
    #[serde(flatten)]
    job: Job,
    outcome: Outcome,
    completed_at: Option<String>,
    #[serde(skip)]
    owner: String,
}

#[derive(Serialize)]
struct History {
    state: State,
    jobs: Vec<HistoryJob>,
    more_jobs: bool,
}

pub(crate) const HISTORY_FILTERS: [&str; 5] =
    ["all", "completed", "attention", "cancelled", "other"];

#[derive(Serialize)]
struct FilteredHistory<'a> {
    filter: &'a str,
    counts: std::collections::BTreeMap<&'static str, usize>,
    #[serde(flatten)]
    history: History,
}

fn validate_filter(filter: &str) -> Result<()> {
    ensure!(
        HISTORY_FILTERS.contains(&filter),
        "列印紀錄篩選條件應為 {}",
        HISTORY_FILTERS.join(", ")
    );
    Ok(())
}

impl History {
    fn filtered(mut self, filter: &str) -> FilteredHistory<'_> {
        let mut counts: std::collections::BTreeMap<_, _> =
            HISTORY_FILTERS.into_iter().map(|key| (key, 0)).collect();
        counts.insert("all", self.jobs.len());
        self.jobs.retain(|job| {
            let group = job.outcome.group();
            *counts.entry(group).or_default() += 1;
            filter == "all" || filter == group
        });
        FilteredHistory {
            filter,
            counts,
            history: self,
        }
    }

    fn write_ui(&self, out: &mut impl Write) -> io::Result<()> {
        writeln!(
            out,
            "h1\t{}\t{}",
            self.state.token(),
            u8::from(self.more_jobs)
        )?;
        for row in &self.jobs {
            writeln!(
                out,
                "{}\t{}\t{}\t{}",
                row.job.id,
                row.job.bytes,
                row.outcome as u8,
                row.completed_at.as_deref().unwrap_or("-"),
            )?;
        }
        Ok(())
    }
}

#[derive(Serialize)]
struct Queue {
    state: State,
    printers: Vec<Printer>,
    jobs: Vec<Job>,
    more_printers: bool,
    more_jobs: bool,
}

impl Queue {
    fn empty(state: State) -> Self {
        Self {
            state,
            printers: Vec::new(),
            jobs: Vec::new(),
            more_printers: false,
            more_jobs: false,
        }
    }

    fn write_ui(&self, out: &mut impl Write) -> io::Result<()> {
        writeln!(
            out,
            "v1\t{}\t{}",
            self.more_printers as u8, self.more_jobs as u8
        )?;
        writeln!(out, "state\t{}", self.state.token())?;
        for printer in &self.printers {
            let state = match printer.state {
                PrinterState::Idle => 1,
                PrinterState::Printing => 2,
                PrinterState::Stopped => 3,
                PrinterState::Unknown => 0,
            };
            writeln!(
                out,
                "printer\t{}\t{state}\t{}",
                printer.name, printer.default as u8
            )?;
        }
        for job in &self.jobs {
            writeln!(out, "job\t{}\t{}", job.id, job.bytes)?;
        }
        Ok(())
    }
}

struct Client<'a> {
    desktop_account: bool,
    deadline: Instant,
    stop: Option<&'a AtomicBool>,
}

impl Client<'_> {
    fn command(&self, name: &str) -> Result<Command> {
        let program = process::executable(name).context("找不到 CUPS 用戶端")?;
        let mut command = if self.desktop_account {
            crate::desktop::desktop_account::command_for(&program)?.0
        } else {
            Command::new(program)
        };
        command.env("LC_ALL", "C");
        process::stop_with_parent(&mut command);
        Ok(command)
    }

    fn invoke(&self, name: &str, args: &[&str]) -> Result<(bool, String, String)> {
        self.invoke_with_limit(name, args, OUTPUT_LIMIT)
    }

    fn invoke_with_limit(
        &self,
        name: &str,
        args: &[&str],
        limit: u64,
    ) -> Result<(bool, String, String)> {
        let (status, output, errors) = process::bounded_output_with_stderr(
            self.command(name)?.args(args),
            self.stop,
            limit,
            self.deadline,
        )?;
        Ok((
            status.success(),
            String::from_utf8_lossy(&output).into_owned(),
            String::from_utf8_lossy(&errors).into_owned(),
        ))
    }
}

fn valid_printer(name: &str) -> bool {
    !name.is_empty()
        && name.len() <= 127
        && !name
            .chars()
            .any(|c| c.is_control() || c.is_whitespace() || matches!(c, '/' | '#'))
}

fn job_number(id: &str) -> Option<u32> {
    let (queue, number) = id.rsplit_once('-')?;
    let number = number.parse::<u32>().ok()?;
    (valid_printer(queue) && (1..=i32::MAX as u32).contains(&number)).then_some(number)
}

fn parse_printers(text: &str) -> impl Iterator<Item = Printer> {
    let default = text.lines().find_map(|line| {
        line.strip_prefix("system default destination: ")
            .map(|queue| queue.split('/').next().unwrap_or(queue))
    });
    text.lines().filter_map(move |line| {
        let (name, description) = line.strip_prefix("printer ")?.split_once(' ')?;
        if !valid_printer(name) {
            return None;
        }
        let state = if description.starts_with("is idle.") {
            PrinterState::Idle
        } else if description.starts_with("now printing ")
            || description.starts_with("is printing ")
        {
            PrinterState::Printing
        } else if description.starts_with("disabled ") {
            PrinterState::Stopped
        } else {
            PrinterState::Unknown
        };
        Some(Printer {
            name: name.into(),
            state,
            default: default.is_some_and(|value| value.eq_ignore_ascii_case(name)),
        })
    })
}

fn read_job<'a>(fields: &mut impl Iterator<Item = &'a str>) -> Option<Job> {
    let id = fields.next()?;
    job_number(id)?;
    fields.next()?; // 佇列查詢由 CUPS 依帳號篩選。
    let bytes = fields.next()?.parse().ok()?;
    Some(Job {
        id: id.into(),
        bytes,
    })
}

fn parse_jobs(text: &str) -> impl Iterator<Item = Job> {
    text.lines()
        .filter_map(|line| read_job(&mut line.split_ascii_whitespace()))
}

fn parse_history(text: &str) -> Vec<HistoryJob> {
    let mut jobs = Vec::new();
    let mut current: Option<HistoryJob> = None;
    for line in text.lines() {
        if line.starts_with('\t') {
            if let Some(job) = current.as_mut()
                && let Some(alerts) = line.strip_prefix("\tAlerts: ")
            {
                job.outcome = Outcome::from_alerts(alerts);
            }
            continue;
        }
        jobs.extend(current.take());
        let mut parts = line.split_ascii_whitespace();
        if let Some(job) = read_job(&mut parts) {
            use chrono::{Datelike, NaiveDateTime};
            let date = parts.collect::<Vec<_>>().join(" ");
            let completed_at = NaiveDateTime::parse_from_str(&date, "%a %b %e %T %Y")
                .ok()
                .filter(|value| (1971..=9999).contains(&value.year()))
                .map(|value| value.format("%Y-%m-%d %H:%M:%S").to_string());
            current = Some(HistoryJob {
                job,
                outcome: Outcome::Unknown,
                completed_at,
                owner: line
                    .split_ascii_whitespace()
                    .nth(1)
                    .unwrap_or_default()
                    .to_owned(),
            });
        }
    }
    jobs.extend(current);
    jobs.sort_unstable_by(|a, b| {
        b.completed_at
            .cmp(&a.completed_at)
            .then_with(|| job_number(&b.job.id).cmp(&job_number(&a.job.id)))
            .then_with(|| a.job.id.cmp(&b.job.id))
    });
    jobs
}

fn service_state(client: &Client) -> Result<State> {
    if process::executable("lpstat").is_none() {
        return Ok(State::ClientMissing);
    }
    let (running, status, _) = client.invoke("lpstat", &["-r"])?;
    if !running || status.trim() != "scheduler is running" {
        return Ok(State::Unavailable);
    }
    Ok(State::Ready)
}

fn history_snapshot(client: &Client) -> Result<History> {
    let state = service_state(client)?;
    if state != State::Ready {
        return Ok(History {
            state,
            jobs: Vec::new(),
            more_jobs: false,
        });
    }
    // 保留 lpstat 的目前帳號篩選，避免加入會改查所有帳號的 -o。
    let (valid, completed, _) =
        client.invoke_with_limit("lpstat", &["-W", "completed", "-l"], HISTORY_OUTPUT_LIMIT)?;
    ensure!(valid, "無法讀取列印紀錄");
    let mut jobs = parse_history(&completed);
    let more_jobs = jobs.len() > ROW_LIMIT;
    jobs.truncate(ROW_LIMIT);
    if !client.desktop_account {
        ipp::fill_missing_outcomes(client, &mut jobs);
    }
    Ok(History {
        state,
        jobs,
        more_jobs,
    })
}

fn snapshot(client: &Client) -> Result<Queue> {
    let state = service_state(client)?;
    if state != State::Ready {
        return Ok(Queue::empty(state));
    }
    let (valid, printers, error) = client.invoke("lpstat", &["-p", "-d"])?;
    ensure!(
        valid || error.trim() == "lpstat: No destinations added.",
        "無法讀取列印佇列"
    );
    // lpstat 無參數時只列出目前帳號的待處理工作。
    let (valid, jobs, _) = client.invoke("lpstat", &[])?;
    ensure!(valid, "無法讀取列印工作");
    let mut printers = parse_printers(&printers);
    let mut jobs = parse_jobs(&jobs);
    let printer_rows = printers.by_ref().take(ROW_LIMIT).collect();
    let job_rows = jobs.by_ref().take(ROW_LIMIT).collect();
    Ok(Queue {
        state: State::Ready,
        printers: printer_rows,
        jobs: job_rows,
        more_printers: printers.next().is_some(),
        more_jobs: jobs.next().is_some(),
    })
}

fn print_file(client: &Client, queue: &str, path: &Path) -> Result<String> {
    ensure!(path.is_absolute(), "請指定要列印的檔案絕對路徑");
    let mut options = OpenOptions::new();
    let file = options
        .read(true)
        .custom_flags(libc::O_NONBLOCK | libc::O_NOCTTY)
        .open(path)?;
    ensure!(file.metadata()?.is_file(), "只可列印一般檔案");
    let title = path.file_name().context("找不到檔案名稱")?;
    submit(client, queue, title, file, false)
}

fn print_draft(client: &Client, queue: &str, title: &OsStr) -> Result<String> {
    ensure!(!title.is_empty() && title.len() < 768, "文件標題無效");
    // 桌面只傳入封存好的記憶體檔案，複製描述元後由 File 管理這份引用。
    let required = libc::F_SEAL_WRITE | libc::F_SEAL_GROW | libc::F_SEAL_SHRINK;
    let seals = unsafe { libc::fcntl(libc::STDIN_FILENO, libc::F_GET_SEALS) };
    ensure!(
        seals >= 0 && seals & required == required,
        "缺少已封存的文字內容"
    );
    let fd = unsafe { libc::fcntl(libc::STDIN_FILENO, libc::F_DUPFD_CLOEXEC, 3) };
    if fd < 0 {
        return Err(io::Error::last_os_error().into());
    }
    // SAFETY: F_DUPFD_CLOEXEC 成功時傳回新的檔案描述元。
    let mut file = unsafe { File::from_raw_fd(fd) };
    ensure!(
        (1..=64 * 1024).contains(&file.metadata()?.len()),
        "文字內容大小超出範圍"
    );
    file.rewind()?;
    submit(client, queue, title, file, true)
}

fn submit(client: &Client, queue: &str, title: &OsStr, file: File, text: bool) -> Result<String> {
    ensure!(valid_printer(queue), "列印佇列名稱無效");
    // 令 lp 從已開啟的同一檔案讀取，避免送印時再次循名稱尋找檔案。
    let mut command = client.command("lp")?;
    command.args([OsStr::new("-d"), OsStr::new(queue), OsStr::new("-t"), title]);
    if text {
        command.args(["-o", "document-format=text/plain"]);
    }
    let (status, output, _) = process::bounded_file_output(
        &mut command,
        file,
        OUTPUT_LIMIT,
        Instant::now() + SUBMIT_TIMEOUT,
    )?;
    ensure!(status.success(), "無法確認列印是否送出，請檢查佇列");
    let reply = String::from_utf8(output)?;
    let id = reply
        .strip_prefix("request id is ")
        .and_then(|line| line.split_ascii_whitespace().next())
        .filter(|id| job_number(id).is_some())
        .context("無法確認列印工作編號，請檢查佇列")?;
    Ok(id.into())
}

fn cancel_job(client: &Client, id: &str) -> Result<()> {
    let number = job_number(id).context("列印工作編號無效")?;
    let (valid, jobs, _) = client.invoke("lpstat", &[])?;
    ensure!(valid, "無法讀取列印工作");
    ensure!(
        parse_jobs(&jobs).any(|job| job.id == id),
        "工作已離開目前帳號的列印佇列"
    );
    let (cancelled, _, _) = client.invoke("cancel", &[&number.to_string()])?;
    ensure!(cancelled, "無法確認取消結果，請檢查佇列");
    Ok(())
}

pub fn command(args: &[OsString]) -> Result<()> {
    const USAGE: &str = "用法 agenticos --print [open [路徑] | list [--json] | history [--filter all|completed|attention|cancelled|other] [--json] | submit 印表機 絕對路徑 | cancel 工作編號]";
    let args = args.iter().map(OsString::as_os_str).collect::<Vec<_>>();
    let client = Client {
        desktop_account: false,
        deadline: Instant::now() + COMMAND_TIMEOUT,
        stop: None,
    };
    match args.as_slice() {
        [mode] if *mode == "--help" => println!("{USAGE}"),
        [mode] if *mode == "--list-ui" => snapshot(&client)?.write_ui(&mut io::stdout().lock())?,
        [mode] if *mode == "--history-ui" => {
            history_snapshot(&client)?.write_ui(&mut io::stdout().lock())?
        }
        [mode, flag, raw, rest @ ..] if *mode == "history" && *flag == "--filter" => {
            let filter = raw.to_str().context("列印篩選條件無效")?;
            validate_filter(filter)?;
            ensure!(
                rest.is_empty() || (rest.len() == 1 && rest[0] == "--json"),
                "{USAGE}"
            );
            let report = history_snapshot(&client)?.filtered(filter);
            if rest.is_empty() {
                require_ready(report.history.state)?;
                println!(
                    "符合 {} 筆，共查詢 {} 筆",
                    report.history.jobs.len(),
                    report.counts["all"]
                );
                write_history(&report.history)?;
            } else {
                println!("{}", serde_json::to_string(&report)?);
            }
        }
        [mode] if *mode == "history" => write_history(&history_snapshot(&client)?)?,
        [mode, format] if *mode == "history" && *format == "--json" => {
            println!("{}", serde_json::to_string(&history_snapshot(&client)?)?);
        }
        [] => write_text(&snapshot(&client)?)?,
        [mode] if *mode == "list" => write_text(&snapshot(&client)?)?,
        [mode, format] if *mode == "list" && *format == "--json" => {
            println!("{}", serde_json::to_string(&snapshot(&client)?)?);
        }
        [mode, queue, path] if *mode == "submit" => {
            let queue = queue.to_str().context("印表機名稱無效")?;
            println!("{}", print_file(&client, queue, Path::new(path))?);
        }
        [mode, queue, title] if *mode == "--submit-draft" => {
            let queue = queue.to_str().context("印表機名稱無效")?;
            println!("{}", print_draft(&client, queue, title)?);
        }
        [mode, id] if *mode == "cancel" => {
            cancel_job(&client, id.to_str().context("列印工作編號無效")?)?
        }
        _ => bail!("{USAGE}"),
    }
    Ok(())
}

fn require_ready(state: State) -> Result<()> {
    match state {
        State::ClientMissing => bail!("尚未安裝 CUPS 用戶端"),
        State::Unavailable => bail!("目前無法連線至 CUPS 列印服務"),
        State::Ready => Ok(()),
    }
}

fn write_history(history: &History) -> Result<()> {
    require_ready(history.state)?;
    let mut output = io::stdout().lock();
    if history.jobs.is_empty() {
        writeln!(output, "目前沒有符合條件的列印紀錄")?;
    }
    for row in &history.jobs {
        writeln!(
            output,
            "{}\t{}\t{} B\t{}",
            row.job.id,
            row.outcome.label(),
            row.job.bytes,
            row.completed_at.as_deref().unwrap_or("—"),
        )?;
    }
    if history.more_jobs {
        writeln!(output, "僅查詢最近的 {ROW_LIMIT} 筆列印紀錄")?;
    }
    Ok(())
}

fn write_text(queue: &Queue) -> Result<()> {
    require_ready(queue.state)?;
    let mut output = io::stdout().lock();
    if queue.printers.is_empty() {
        writeln!(output, "沒有已設定的印表機")?;
    }
    for printer in &queue.printers {
        let state = match printer.state {
            PrinterState::Idle => "待命",
            PrinterState::Printing => "列印中",
            PrinterState::Stopped => "已暫停",
            PrinterState::Unknown => "未知",
        };
        writeln!(
            output,
            "{}\t{state}{}",
            printer.name,
            if printer.default { " · 預設" } else { "" }
        )?;
    }
    if queue.jobs.is_empty() {
        writeln!(output, "目前沒有待處理的列印工作")?;
    }
    for job in &queue.jobs {
        writeln!(output, "{}\t{} B", job.id, job.bytes)?;
    }
    if queue.more_printers || queue.more_jobs {
        writeln!(output, "只顯示最前面的 {ROW_LIMIT} 筆資料")?;
    }
    Ok(())
}

pub(crate) fn inspect_as_desktop(
    history: bool,
    filter: Option<&str>,
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
) -> Result<serde_json::Value> {
    let deadline = Instant::now() + COMMAND_TIMEOUT;
    let client = Client {
        desktop_account: true,
        deadline: until.map_or(deadline, |until| until.min(deadline)),
        stop,
    };
    if history {
        if let Some(key) = filter {
            validate_filter(key)?;
        }
        // 直接查詢本機 IPP socket 時，子程序必須持有實際桌面帳號的身分。
        let program = std::env::current_exe()
            .ok()
            .filter(|path| path.file_name().is_some_and(|name| name == "agenticos"))
            .or_else(|| process::executable("agenticos"));
        if let Some(program) = program {
            let mut command = crate::desktop::desktop_account::command_for(&program)?.0;
            process::stop_with_parent(&mut command);
            command.args(["--print", "history"]);
            if let Some(key) = filter {
                command.args(["--filter", key]);
            }
            let (status, output, _) = process::bounded_output_with_stderr(
                command.arg("--json"),
                stop,
                HISTORY_OUTPUT_LIMIT,
                client.deadline,
            )?;
            ensure!(status.success(), "無法讀取列印紀錄");
            return Ok(serde_json::from_slice(&output)?);
        }
        let snapshot = history_snapshot(&client)?;
        if let Some(key) = filter {
            return Ok(serde_json::to_value(snapshot.filtered(key))?);
        }
        Ok(serde_json::to_value(snapshot)?)
    } else {
        Ok(serde_json::to_value(snapshot(&client)?)?)
    }
}
