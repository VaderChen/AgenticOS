//! 活動監視器的逐頁輸出。每頁沿用 CLI 的讀值和程序身分核對。
use agenticos::monitor::{descriptors, sockets};
use anyhow::{Context, Result, bail};
use rustix::io::Errno;
use std::io::{self, Write};

const MAX_ROWS: usize = 256;
const MAX_PAGES: usize = 64;
const CELL_BYTES: usize = 384;

fn cell(value: &str) -> String {
    let mut end = value.len().min(CELL_BYTES);
    while !value.is_char_boundary(end) {
        end -= 1;
    }
    let mut output = value[..end].replace(char::is_control, " ");
    if end < value.len() {
        output.push('…');
    }
    output
}

fn scan(pid: &str, start: u64, files: bool, out: &mut impl Write) -> Result<()> {
    let mut cursor = "0".to_owned();
    let mut count = 0;
    let mut partial = false;
    let mut limited = false;
    for _ in 0..MAX_PAGES {
        let next = if files {
            let page = descriptors::read_page_for(pid, &cursor, Some(start))?;
            limited |= page.entries.len() > MAX_ROWS - count;
            for row in page.entries.iter().take(MAX_ROWS - count) {
                let target = cell(&row.target);
                let suffix = if row.truncated && !target.ends_with('…') {
                    "…"
                } else {
                    ""
                };
                writeln!(out, "R\t{}\t{target}{suffix}\t", row.fd)?;
                count += 1;
            }
            page.next_cursor
        } else {
            let page = sockets::read_page_for(pid, &cursor, Some(start), &|| Ok(()))?;
            partial |= page.changed_fds > 0
                || page.denied_fds > 0
                || !page.unavailable_tables.is_empty()
                || !page.limited_tables.is_empty();
            limited |= page.entries.len() > MAX_ROWS - count;
            for row in page.entries.iter().take(MAX_ROWS - count) {
                if let Some(details) = &row.details {
                    let protocol = details.protocol.to_ascii_uppercase();
                    let state = details.state.to_ascii_uppercase();
                    let endpoint = match (details.local, details.remote, details.path.as_deref()) {
                        (Some(local), Some(remote), _) if remote.port() != 0 => {
                            format!("{local} → {remote}")
                        }
                        (Some(local), _, _) => local.to_string(),
                        (_, _, Some(path)) => path.into(),
                        _ => format!("socket:[{}]", row.inode),
                    };
                    writeln!(
                        out,
                        "R\t{}\t{protocol}  {state}\t{}",
                        row.fd,
                        cell(&endpoint)
                    )?;
                } else {
                    writeln!(out, "R\t{}\tsocket:[{}]\t", row.fd, row.inode)?;
                }
                count += 1;
            }
            page.next_cursor
        };
        out.flush()?;
        match next {
            None if !limited => {
                writeln!(out, "END\t{}", if partial { "partial" } else { "ok" })?;
                return Ok(());
            }
            Some(next) if next != cursor && count < MAX_ROWS => cursor = next,
            _ => break,
        }
    }
    writeln!(out, "END\tlimit")?;
    Ok(())
}

fn failure(error: &anyhow::Error) -> &'static str {
    match error.downcast_ref::<Errno>().copied() {
        Some(Errno::STALE) => return "changed",
        Some(Errno::NOENT | Errno::SRCH) => return "gone",
        Some(Errno::ACCESS | Errno::PERM) => return "permission",
        _ => {}
    }
    match error.downcast_ref::<io::Error>().map(io::Error::kind) {
        Some(io::ErrorKind::NotFound) => "gone",
        Some(io::ErrorKind::PermissionDenied) => "permission",
        _ => "io",
    }
}

pub(super) fn print(args: &[String]) -> Result<()> {
    let [pid, start, mode, flag] = args else {
        bail!("用法：agenticos-monitor process-resources PID START_TICKS files|sockets --ui");
    };
    let files = match (mode.as_str(), flag.as_str()) {
        ("files", "--ui") => true,
        ("sockets", "--ui") => false,
        _ => bail!("無效的程序資源查詢參數"),
    };
    let start = start.parse::<u64>().context("無效的程序啟動時間")?;
    let mut out = io::BufWriter::new(io::stdout().lock());
    if let Err(error) = scan(pid, start, files, &mut out) {
        writeln!(out, "E\t{}", failure(&error))?;
    }
    out.flush()?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{
        fs,
        net::{TcpListener, UdpSocket},
        os::fd::AsRawFd,
    };

    #[test]
    fn inspects_only_the_selected_process_and_streams_multiple_pages() -> Result<()> {
        let pid = std::process::id().to_string();
        let started = agenticos::monitor::process_identity::read(&pid)?.start_ticks;
        let work = tempfile::tempdir()?;
        let path = work.path().join("report\tline\nbreak");
        fs::write(&path, "保留原始檔名")?;
        let files = (0..42)
            .map(|_| fs::File::open(&path))
            .collect::<io::Result<Vec<_>>>()?;
        let listener = TcpListener::bind(("127.0.0.1", 0))?;
        let udp = UdpSocket::bind(("127.0.0.1", 0))?;
        let mut output = Vec::new();
        scan(&pid, started, true, &mut output)?;
        let text = String::from_utf8(output)?;
        for file in &files {
            let signature = format!("R\t{}\t", file.as_raw_fd());
            assert!(
                text.lines()
                    .any(|line| line.starts_with(&signature)
                        && line.ends_with("/report line break\t"))
            );
        }
        assert!(text.ends_with("END\tok\n"));

        let mut output = Vec::new();
        scan(&pid, started, false, &mut output)?;
        let text = String::from_utf8(output)?;
        assert!(text.contains(&format!(
            "R\t{}\tTCP  LISTEN\t{}\n",
            listener.as_raw_fd(),
            listener.local_addr()?
        )));
        assert!(text.lines().any(
            |line| line.starts_with(&format!("R\t{}\tUDP ", udp.as_raw_fd()))
                && line.ends_with(&udp.local_addr().unwrap().to_string())
        ));

        for files in [true, false] {
            let mut rejected = Vec::new();
            let error = scan(&pid, started.wrapping_add(1), files, &mut rejected).unwrap_err();
            assert_eq!(failure(&error), "changed");
            assert!(rejected.is_empty());
        }
        Ok(())
    }
}
