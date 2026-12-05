use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    fs::OpenOptions,
    io::{Read, Seek, SeekFrom},
    os::unix::fs::OpenOptionsExt,
    path::Path,
    process::Command,
    sync::atomic::{AtomicBool, Ordering},
    time::{Duration, Instant},
};

pub const MAX_LINES: usize = 100;
const MAX_REPORT_BYTES: usize = 32 * 1024;
const SCAN_BYTES: u64 = 256 * 1024;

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
    if let Some(path) = ["/var/log/messages", "/var/log/syslog"]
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
    ensure!(
        valid_service(service),
        "請指定一個服務名稱，例如 sshd 或 systemd-journald.service"
    );
    ensure!(
        (1..=MAX_LINES).contains(&lines),
        "行數須介於 1 到 {MAX_LINES}"
    );
    ensure!(
        !stop.is_some_and(|s| s.load(Ordering::Acquire)),
        crate::fault("interrupted")
    );
    let deadline = Instant::now() + Duration::from_secs(8);
    let deadline = until.map_or(deadline, |end| deadline.min(end));
    ensure!(Instant::now() < deadline, "工具執行逾時");
    let tag = service.strip_suffix(".service").unwrap_or(service);
    match source().context("找不到可讀取的系統日誌來源")? {
        Source::File(path) => read_file(Path::new(path), tag, lines),
        Source::Journal(path) => {
            let mut cmd = Command::new(path);
            cmd.args(["--no-pager", "--quiet", "--system", "--output=short-iso"])
                .arg(format!("--unit={tag}.service"))
                .arg(format!("--lines={lines}"));
            let data =
                command_output(&mut cmd, deadline, stop).context("無法讀取 systemd journal")?;
            Ok(report(&data, None, lines, "journal".into(), false))
        }
        Source::Logread(path) => {
            let data = command_output(&mut Command::new(path), deadline, stop)
                .context("無法讀取 BusyBox 系統日誌")?;
            Ok(report(&data, Some(tag), lines, "logread".into(), false))
        }
    }
}

fn command_output(
    cmd: &mut Command,
    deadline: Instant,
    stop: Option<&AtomicBool>,
) -> Result<Vec<u8>> {
    cmd.env_clear()
        .env("PATH", "/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin")
        .env("LC_ALL", "C");
    #[cfg(target_os = "linux")]
    {
        use std::os::unix::process::CommandExt;
        let parent = std::process::id() as i32;
        // 桌面關閉查詢時一併結束日誌讀取程序。
        unsafe {
            cmd.pre_exec(move || {
                if libc::prctl(libc::PR_SET_PDEATHSIG, libc::SIGKILL as libc::c_ulong) != 0 {
                    return Err(std::io::Error::last_os_error());
                }
                if libc::getppid() != parent {
                    return Err(std::io::Error::from_raw_os_error(libc::ESRCH));
                }
                Ok(())
            });
        }
    }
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

fn read_file(path: &Path, tag: &str, lines: usize) -> Result<Report> {
    let mut file = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NONBLOCK | libc::O_NOCTTY)
        .open(path)
        .map_err(|error| anyhow::anyhow!("無法讀取 {}：{error}", path.display()))?;
    let metadata = file.metadata()?;
    ensure!(metadata.is_file(), "系統日誌須為一般檔案");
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
    Ok(report(
        data,
        Some(tag),
        lines,
        path.display().to_string(),
        start > 0,
    ))
}

fn report(
    data: &[u8],
    tag: Option<&str>,
    lines: usize,
    source: String,
    mut scan_limited: bool,
) -> Report {
    let end = data.iter().rposition(|&b| b == b'\n').map_or(0, |n| n + 1);
    let text = String::from_utf8_lossy(&data[..end]);
    let mut selected = Vec::with_capacity(lines);
    let mut bytes = 0;
    for line in text
        .lines()
        .rev()
        .filter(|line| tag.is_none_or(|tag| syslog_tag(line) == Some(tag)))
        .take(lines)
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
        assert_eq!(
            read_file(&path, "sshd", 2)?.stdout,
            format!("{old}\n{newest}\n")
        );
        assert_eq!(read_file(&path, "sshd", 1)?.stdout, format!("{newest}\n"));
        Ok(())
    }

    #[test]
    fn console_output_preserves_unicode_and_rejects_globs() {
        let data = format!("{}\n03:21 字元\n", "α".repeat(MAX_REPORT_BYTES));
        let result = report(data.as_bytes(), None, 9, "journal".into(), false);
        assert_eq!(result.stdout, "03:21 字元\n");
        assert!(result.scan_limited);
        assert!(valid_service("watch@a\\x2db.service"));
        assert!(!valid_service("ssh*.service"));
        assert!(!valid_service("/etc/ssh"));
        assert!(!valid_service("--system"));
    }
}
