use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    fs::{File, OpenOptions},
    io::{self, Read, Seek, SeekFrom},
    os::unix::fs::OpenOptionsExt,
    path::Path,
    process::Command,
    sync::atomic::{AtomicBool, Ordering},
    time::{Duration, Instant},
};

#[cfg(target_os = "linux")]
mod follow;
#[cfg(target_os = "linux")]
pub use follow::{FollowEvent, follow_service, follow_system};

pub const MAX_LINES: usize = 100;
const MAX_REPORT_BYTES: usize = 32 * 1024;
const SCAN_BYTES: u64 = 256 * 1024;
const JOURNAL_FILTER_WINDOW: usize = 256;
const FILTER_BYTES: usize = 96;

#[derive(Serialize)]
pub struct Report {
    pub stdout: String,
    pub source: String,
    pub scan_limited: bool,
    pub exit_code: u8,
}

enum Source {
    Journal(&'static str),
    File(&'static str),
    Logread(&'static str),
}

#[derive(Clone, Copy)]
struct Query<'a> {
    tag: Option<&'a str>,
    keyword: &'a str,
    lines: usize,
}

fn source() -> Option<Source> {
    if !cfg!(target_os = "linux") {
        return None;
    }
    let exists = |path: &&str| Path::new(path).is_file();
    if Path::new("/run/systemd/system").is_dir()
        && let Some(path) = ["/usr/bin/journalctl", "/bin/journalctl"]
            .into_iter()
            .find(exists)
    {
        return Some(Source::Journal(path));
    }
    if let Some(path) = ["/run/agenticos-messages", "/var/log/messages", "/var/log/syslog"]
        .into_iter()
        .find(exists)
    {
        return Some(Source::File(path));
    }
    [
        "/sbin/logread",
        "/bin/logread",
        "/usr/sbin/logread",
        "/usr/bin/logread",
    ]
    .into_iter()
    .find(exists)
    .map(Source::Logread)
}

pub(crate) fn available() -> bool {
    source().is_some()
}

fn valid_service(service: &str) -> bool {
    service.len() <= 255
        && service
            .as_bytes()
            .first()
            .is_some_and(u8::is_ascii_alphanumeric)
        && service
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b"._@-:\\".contains(&b))
}

pub fn read(
    service: &str,
    lines: usize,
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
) -> Result<Report> {
    let tag = service_tag(service)?;
    read_query(Query { tag: Some(tag), keyword: "", lines }, until, stop)
}

fn service_tag(service: &str) -> Result<&str> {
    ensure!(
        valid_service(service),
        "請指定一個服務名稱，例如 sshd 或 systemd-journald.service"
    );
    Ok(service.strip_suffix(".service").unwrap_or(service))
}

pub fn system(
    filter: &str,
    lines: usize,
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
) -> Result<Report> {
    let keyword = system_keyword(filter)?;
    read_query(Query { tag: None, keyword: &keyword, lines }, until, stop)
}

fn system_keyword(filter: &str) -> Result<String> {
    if filter.len() > FILTER_BYTES || filter.chars().any(char::is_control) {
        return Err(io::Error::new(io::ErrorKind::InvalidInput,
            format!("請輸入單行關鍵字，最多 {FILTER_BYTES} 個 UTF-8 位元組")).into());
    }
    Ok(filter.trim().to_lowercase())
}

fn read_query(query: Query<'_>, until: Option<Instant>, stop: Option<&AtomicBool>) -> Result<Report> {
    ensure!(
        (1..=MAX_LINES).contains(&query.lines),
        "行數須介於 1 到 {MAX_LINES}"
    );
    ensure!(
        !stop.is_some_and(|s| s.load(Ordering::Acquire)),
        crate::fault("interrupted")
    );
    let deadline = Instant::now() + Duration::from_secs(8);
    let deadline = until.map_or(deadline, |end| deadline.min(end));
    ensure!(Instant::now() < deadline, "工具執行逾時");
    match source().context("找不到可讀取的系統日誌來源")? {
        Source::File(path) => read_file(Path::new(path), query),
        Source::Journal(path) => {
            let mut cmd = journal_command(path);
            if let Some(tag) = query.tag {
                cmd.arg(format!("--unit={tag}.service"));
            }
            let filtering = !query.keyword.is_empty();
            let window = if filtering { JOURNAL_FILTER_WINDOW } else { query.lines };
            cmd.arg(format!("--lines={window}"));
            let data =
                command_output(&mut cmd, deadline, stop).context("無法讀取 systemd journal")?;
            let limited = filtering && data.iter().filter(|&&byte| byte == b'\n').count() >= window;
            // journalctl 已選好服務，輸出格式可能包含獨立的續行。
            Ok(report(&data, Query { tag: None, ..query }, "journal".into(), limited))
        }
        Source::Logread(path) => {
            let data = command_output(&mut Command::new(path), deadline, stop)
                .context("無法讀取 BusyBox 系統日誌")?;
            Ok(report(&data, query, "logread".into(), false))
        }
    }
}

fn journal_command(path: &str) -> Command {
    let mut cmd = Command::new(path);
    cmd.args(["--no-pager", "--quiet", "--system", "--output=short-iso"]);
    cmd
}

fn prepare_command(cmd: &mut Command) {
    cmd.env_clear()
        .env("PATH", "/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin")
        .env("LC_ALL", "C");
    #[cfg(target_os = "linux")]
    crate::process::stop_with_parent(cmd);
}

fn command_output(
    cmd: &mut Command,
    deadline: Instant,
    stop: Option<&AtomicBool>,
) -> Result<Vec<u8>> {
    prepare_command(cmd);
    let (status, data) =
        crate::process::bounded_output(cmd, b"", stop, SCAN_BYTES, Some(deadline))?;
    ensure!(status.success(), "日誌工具結束碼 {status}");
    Ok(data)
}

fn syslog_tag(line: &str) -> Option<&str> {
    let mut words = line.split_ascii_whitespace();
    let date = words.next()?;
    match date {
        "Jan" | "Feb" | "Mar" | "Apr" | "May" | "Jun" | "Jul" | "Aug" | "Sep" | "Oct" | "Nov"
        | "Dec" => {
            words.nth(1)?;
        }
        _ if date.as_bytes().get(4) == Some(&b'-') && date.len() == 10 => {
            words.next()?;
        }
        _ if date.as_bytes().get(10) == Some(&b'T') => {}
        _ => return None,
    }
    let mut field = words.next()?;
    // syslogd 可省略主機名稱，也可在主機名稱後列出 facility.priority。
    if !field.ends_with(':') {
        field = words.next()?;
    }
    if !field.ends_with(':') && field.contains('.') {
        field = words.next()?;
    }
    let tag = field.strip_suffix(':')?;
    match tag.strip_suffix(']').and_then(|text| text.rsplit_once('[')) {
        Some((name, pid)) if !pid.is_empty() && pid.bytes().all(|b| b.is_ascii_digit()) => {
            Some(name)
        }
        _ => Some(tag),
    }
}

fn matches_line(line: &str, tag: Option<&str>, keyword: &str) -> bool {
    tag.is_none_or(|tag| syslog_tag(line) == Some(tag))
        && (keyword.is_empty() || line.to_lowercase().contains(keyword))
}

fn open_log_file(path: &Path) -> Result<File> {
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NONBLOCK | libc::O_NOCTTY)
        .open(path)
        .map_err(|error| {
            let description = format!("無法讀取 {}：{error}", path.display());
            anyhow::Error::new(error).context(description)
        })?;
    ensure!(file.metadata()?.is_file(), "系統日誌須為一般檔案");
    Ok(file)
}

fn read_file(path: &Path, query: Query<'_>) -> Result<Report> {
    read_tail(open_log_file(path)?, path, query)
}

/// 只讀取指定檔案末尾的完整行。重新開啟以跟上輪替，拒絕以符號連結替換的檔案。
pub fn file_tail(path: &Path, lines: usize) -> Result<Report> {
    ensure!(path.is_absolute() && (1..=MAX_LINES).contains(&lines), "請指定檔案絕對路徑與 1 至 {MAX_LINES} 行");
    let file = OpenOptions::new().read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK | libc::O_NOCTTY)
        .open(path).context("無法開啟日誌檔")?;
    ensure!(file.metadata()?.is_file(), "日誌須為一般檔案");
    read_tail(file, path, Query { tag: None, keyword: "", lines })
}

fn read_tail(mut file: File, path: &Path, query: Query<'_>) -> Result<Report> {
    let metadata = file.metadata()?;
    let start = metadata.len().saturating_sub(SCAN_BYTES);
    let offset = start.saturating_sub(1);
    file.seek(SeekFrom::Start(offset))?;
    let mut data = Vec::new();
    file.take(metadata.len() - offset).read_to_end(&mut data)?;
    // 中途開始的記錄和仍在寫入的最後一行都不是完整記錄。
    let data = if start > 0 {
        data.iter()
            .position(|&b| b == b'\n')
            .map_or(&[][..], |i| &data[i + 1..])
    } else {
        &data
    };
    Ok(report(data, query, path.display().to_string(), start > 0))
}

fn report(
    data: &[u8],
    query: Query<'_>,
    source: String,
    mut scan_limited: bool,
) -> Report {
    let end = data.iter().rposition(|&b| b == b'\n').map_or(0, |n| n + 1);
    let text = String::from_utf8_lossy(&data[..end]);
    let mut selected = Vec::with_capacity(query.lines);
    let mut bytes = 0;
    for line in text
        .lines()
        .rev()
        .filter(|line| matches_line(line, query.tag, query.keyword))
        .take(query.lines)
    {
        if bytes + line.len() + 1 > MAX_REPORT_BYTES {
            scan_limited = true;
            break;
        }
        bytes += line.len() + 1;
        selected.push(line);
    }
    let mut stdout = String::with_capacity(bytes);
    for line in selected.into_iter().rev() {
        stdout.push_str(line);
        stdout.push('\n');
    }
    Report {
        stdout,
        source,
        scan_limited,
        exit_code: 0,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn service_log_filters_exact_tags_and_omits_unfinished_lines() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("messages");
        let old = "Dec  3 16:15:00 dev sshd[1]: old";
        let newest = "2026-12-03T16:15:04+08:00 dev auth.info sshd[2]: newest";
        let entries = [
            old,
            "Dec  3 16:15:01 dev sshd-helper[5]: sshd: keep this out",
            "Dec  3 16:15:02 dev cron[5]: sshd[2]: keep this out too",
            newest,
            "Dec  3 16:15:05 dev sshd[3]: unfinished",
        ];
        std::fs::write(&path, entries.join("\n"))?;
        let query = Query { tag: Some("sshd"), keyword: "", lines: 2 };
        assert_eq!(
            read_file(&path, query)?.stdout,
            format!("{old}\n{newest}\n")
        );
        assert_eq!(read_file(&path, Query { lines: 1, ..query })?.stdout, format!("{newest}\n"));
        Ok(())
    }

    #[test]
    fn console_output_preserves_unicode_and_rejects_globs() {
        let data = format!("{}\n03:21 字元\n", "α".repeat(MAX_REPORT_BYTES));
        let query = Query { tag: None, keyword: "", lines: 9 };
        let result = report(data.as_bytes(), query, "journal".into(), false);
        assert_eq!(result.stdout, "03:21 字元\n");
        assert!(result.scan_limited);
        assert!(valid_service("watch@a\\x2db.service"));
        assert!(!valid_service("ssh*.service"));
        assert!(!valid_service("/etc/ssh"));
        assert!(!valid_service("--system"));
    }

    #[test]
    fn system_log_finds_latest_literal_matches_across_services() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("messages");
        let first = "Dec 3 16:15:01 host sshd[2]: 連線 [READY]";
        let second = "Dec 3 16:15:03 host dnsmasq: resolved [ready]";
        let events = [first, "Dec 3 16:15:02 host cron: Ready", second,
                      "Dec 3 16:15:04 host sshd[4]: unfinished [ready]"];
        std::fs::write(&path, events.join("\n"))?;
        let query = Query { tag: None, keyword: "[ready]", lines: 2 };
        assert_eq!(read_file(&path, query)?.stdout, format!("{first}\n{second}\n"));
        let recent = read_file(&path, Query { lines: 1, ..query })?;
        assert_eq!(recent.stdout, format!("{second}\n"));
        assert_eq!(recent.source, path.to_str().unwrap());
        assert!(!recent.scan_limited);
        let invalid = system("multi\nline", 10, None, None).err().context("應拒絕多行關鍵字")?;
        assert!(invalid.to_string().contains("單行"));
        Ok(())
    }
}
