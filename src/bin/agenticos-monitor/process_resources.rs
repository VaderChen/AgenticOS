//! 活動監視器的逐頁輸出。每頁沿用 CLI 的讀值和程序身分核對。
use super::{
    activity::{positive_pid, write_activity_counters},
    scheduling,
};
use agenticos::monitor::{
    descriptors, process_gpu, process_limits, process_location, process_memory, sockets, threads,
    unlinked_files,
};
use anyhow::{Context, Result, bail, ensure};
use rustix::io::Errno;
use std::{
    io::{self, Write},
    path::Path,
};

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

enum ResourceList {
    Files,
    DeletedFiles,
    Sockets,
    Threads { stamped: bool },
}

fn target_cell(target: &str, truncated: bool) -> String {
    let mut target = cell(target);
    if truncated && !target.ends_with('…') {
        target.push('…');
    }
    target
}

fn scan(pid: &str, start: u64, list: ResourceList, out: &mut impl Write) -> Result<()> {
    let mut cursor = "0".to_owned();
    let mut count = 0;
    let mut partial = false;
    let mut limited = false;
    for _ in 0..MAX_PAGES {
        let next = match list {
            ResourceList::Files => {
                let page = descriptors::read_page_for(pid, &cursor, Some(start))?;
                limited |= page.entries.len() > MAX_ROWS - count;
                for row in page.entries.iter().take(MAX_ROWS - count) {
                    let target = target_cell(&row.target, row.truncated);
                    writeln!(out, "R\t{}\t{target}\t", row.fd)?;
                    count += 1;
                }
                page.next_cursor
            }
            ResourceList::DeletedFiles => {
                let page = unlinked_files::read_page_for(pid, &cursor, Some(start))?;
                partial |= page.vanished_fds > 0 || page.denied_fds > 0;
                limited |= page.entries.len() > MAX_ROWS - count;
                for row in page.entries.iter().take(MAX_ROWS - count) {
                    let target = target_cell(row.target.as_deref().unwrap_or("—"), row.truncated);
                    write!(out, "D\t{}\t{}\t{}\t{}\t", row.fd, row.device, row.inode, row.size_bytes)?;
                    if let Some(bytes) = row.allocated_bytes {
                        write!(out, "{bytes}")?;
                    }
                    writeln!(out, "\t{target}")?;
                    count += 1;
                }
                page.next_cursor
            }
            ResourceList::Sockets => {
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
                        let endpoint =
                            match (details.local, details.remote, details.path.as_deref()) {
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
            }
            ResourceList::Threads { stamped } => {
                let page = threads::read_page_for(pid, &cursor, Some(start))?;
                limited |= page.entries.len() > MAX_ROWS - count;
                for row in page.entries.iter().take(MAX_ROWS - count) {
                    let last_cpu = row.last_cpu.map(|n| n.to_string()).unwrap_or_default();
                    let name = if row.name.is_empty() {
                        "—"
                    } else {
                        &row.name
                    };
                    write!(
                        out,
                        "T\t{}\t{}\t{}\t{:.2}\t{}\t{}",
                        row.tid,
                        row.state,
                        last_cpu,
                        row.user_seconds + row.system_seconds,
                        cell(name),
                        cell(row.wait_channel.as_deref().unwrap_or_default())
                    )?;
                    if stamped {
                        write!(out, "\t{}", row.start_ticks)?;
                    }
                    writeln!(out)?;
                    count += 1;
                }
                page.next_cursor
            }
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

fn write_locations(pid: &str, start: u64, out: &mut impl Write) -> Result<()> {
    let report = process_location::read(pid, Some(start))?;
    for (entry, place) in [
        ("exe", report.executable),
        ("cwd", report.working_directory),
    ] {
        let encoded = place
            .path
            .as_deref()
            .map(process_location::hex_path)
            .unwrap_or_default();
        writeln!(out, "L\t{entry}\t{}\t{encoded}", place.status)?;
    }
    writeln!(out, "END\tok")?;
    Ok(())
}

pub(super) fn print_locations(args: &[String]) -> Result<()> {
    let json = args.last().is_some_and(|flag| flag == "--json");
    let fields = &args[..args.len() - usize::from(json)];
    ensure!(
        (1..=2).contains(&fields.len()),
        "用法：agenticos-monitor process-locations PID [START_TICKS] [--json]"
    );
    let expected = fields
        .get(1)
        .map(|ticks| ticks.parse::<u64>())
        .transpose()
        .context("無效的程序啟動時間")?;
    let report = process_location::read(&fields[0], expected)?;
    if json {
        println!("{}", report.json());
    } else {
        println!("PID {}，啟動計數 {}", report.pid, report.start_ticks);
        for (label, place) in [
            ("執行檔", report.executable),
            ("工作目錄", report.working_directory),
        ] {
            let shown = place
                .path
                .as_deref()
                .map(Path::to_string_lossy)
                .unwrap_or_default();
            println!("{label}\t{}\t{}", place.status, super::clean(&shown));
        }
    }
    Ok(())
}

pub(super) fn print_limits(args: &[String]) -> Result<()> {
    let json = args.last().is_some_and(|flag| flag == "--json");
    let fields = &args[..args.len()-usize::from(json)];
    ensure!((1..=2).contains(&fields.len()), "用法：agenticos-monitor process-limits PID [START_TICKS] [--json]");
    let expected = fields.get(1).map(|ticks| ticks.parse::<u64>()).transpose()?;
    if json {
        println!("{}", serde_json::to_string(&process_limits::read(&fields[0], expected)?)?);
    } else {
        print!("{}", process_limits::read_raw(&fields[0], expected)?.text);
    }
    Ok(())
}

pub(super) fn print_memory(args: &[String]) -> Result<()> {
    let json = args.last().is_some_and(|flag| flag == "--json");
    let fields = &args[..args.len() - usize::from(json)];
    ensure!(
        (1..=2).contains(&fields.len()),
        "用法：agenticos-monitor process-memory PID [START_TICKS] [--json]"
    );
    let expected = fields.get(1).map(|ticks| ticks.parse::<u64>()).transpose()?;
    let memory = process_memory::read_for(&fields[0], expected)?;
    if json {
        println!("{}", serde_json::to_string(&memory)?);
    } else {
        println!("PID {}（{}）\n記憶體分類\tKiB", memory.pid, memory.source);
        for (label, amount) in memory.rows() {
            println!("{label}\t{amount}");
        }
    }
    Ok(())
}

fn write_memory(pid: &str, start: u64, out: &mut impl Write) -> Result<()> {
    let report = process_memory::read_for(pid, Some(start))?;
    writeln!(out, "S\t{}", report.source)?;
    for (field, amount) in report.metrics() {
        writeln!(out, "M\t{field}\t{amount}")?;
    }
    writeln!(out, "END\tok")?;
    Ok(())
}

fn write_schedule(row: &scheduling::Scheduling, out: &mut impl Write) -> Result<()> {
    writeln!(out, "G\tscheduling")?;
    let last_cpu = row.last_cpu.map_or_else(String::new, |value| value.to_string());
    let rt = row.rt_priority.map_or_else(String::new, |value| value.to_string());
    let nice = row.nice.to_string();
    let (allowed, cpuset) = if let Some(cpus) = row.allowed_cpus.as_deref().filter(|value| !value.is_empty()) {
        ("cpuset", cpus)
    } else {
        ("cpu_mask", row.allowed_mask_hex.as_deref().unwrap_or_default())
    };
    let io = row.io_priority.as_ref();
    let class = io.map(|value| value.class).or(row.io_priority_error).unwrap_or_default();
    let level = io.and_then(|value| value.level).map(|value| value.to_string());
    for (key, value) in [
        ("policy",row.policy.unwrap_or_default()), ("nice",&nice), ("last_cpu",&last_cpu),
        (allowed,cpuset), ("rt_priority",&rt), ("io_class",class),
    ] {
        writeln!(out, "K\t{key}\t{}", cell(value))?;
    }
    if let Some(value) = level {
        writeln!(out, "K\tio_level\t{value}")?;
    }
    Ok(())
}

fn write_runtime(pid: &str, start: u64, thread: Option<(u32, u64)>, out: &mut impl Write) -> Result<()> {
    let leader = positive_pid(pid)?;
    if let Some((tid, ticks)) = thread {
        let row = scheduling::read(tid, Some((leader, start)), Some(ticks))?;
        write_schedule(&row, out)?;
        writeln!(out, "END\tok")?;
        return Ok(());
    }
    let scheduled = scheduling::read(leader, Some((leader, start)), Some(start));
    let limits = process_limits::read(pid, Some(start));
    // 任一查詢辨識出 PID 變更，就捨棄同一輪可能已取得的另一半。
    let fatal = |error: &anyhow::Error| matches!(failure(error), "changed" | "gone");
    let scheduled = scheduled.map(Some).or_else(|error| if fatal(&error) { Err(error) } else { Ok(None) })?;
    let limits = match limits {
        Ok(limits) => Some(limits),
        Err(error) if scheduled.is_none() || fatal(&error) => return Err(error),
        Err(_) => None,
    };
    let partial = scheduled.is_none() || limits.as_ref().is_none_or(|limits| limits.skipped != 0);
    if let Some(row) = scheduled {
        write_schedule(&row, out)?;
    }
    if let Some(limits) = limits {
        writeln!(out, "G\tlimits")?;
        for entry in limits.entries {
            writeln!(out, "Q\t{}\t{}\t{}\t{}", cell(&entry.name), entry.soft, entry.hard,
                     entry.unit.as_deref().map(cell).unwrap_or_default())?;
        }
    }
    writeln!(out, "END\t{}", if partial { "partial" } else { "ok" })?;
    Ok(())
}

pub(super) fn print(args: &[String]) -> Result<()> {
    let [pid, start, mode, flag, rest @ ..] = args else {
        bail!(
            "用法：agenticos-monitor process-resources PID START_TICKS files|deleted-files|sockets|locations|threads|runtime|memory|gpu|activity-counters --ui"
        );
    };
    ensure!(flag == "--ui", "無效的程序資源查詢參數");
    let start = start.parse::<u64>().context("無效的程序啟動時間")?;
    let thread = match rest {
        [] => None,
        [tid, ticks] if mode == "runtime" => Some((positive_pid(tid)?, ticks.parse::<u64>()?)),
        _ => bail!("無效的執行緒資源查詢參數"),
    };
    let mut out = io::BufWriter::new(io::stdout().lock());
    let result = match mode.as_str() {
        "files" => scan(pid, start, ResourceList::Files, &mut out),
        "deleted-files" => scan(pid, start, ResourceList::DeletedFiles, &mut out),
        "sockets" => scan(pid, start, ResourceList::Sockets, &mut out),
        "threads" | "threads-stamped" => scan(pid, start, ResourceList::Threads {
            stamped: mode == "threads-stamped",
        }, &mut out),
        "runtime" => write_runtime(pid, start, thread, &mut out),
        "locations" => write_locations(pid, start, &mut out),
        "memory" => write_memory(pid, start, &mut out),
        "gpu" => process_gpu::write_ui(pid, start, MAX_ROWS, &mut out),
        "activity-counters" => write_activity_counters(pid, start, &mut out),
        _ => bail!("無效的程序資源查詢參數"),
    };
    if let Err(error) = result {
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
    fn runtime_reads_both_groups_and_checks_process_and_thread_timestamps() -> Result<()> {
        let pid = std::process::id().to_string();
        let started = agenticos::monitor::process_identity::read(&pid)?.start_ticks;
        let mut output = Vec::new();
        write_runtime(&pid, started, None, &mut output)?;
        let lines = std::str::from_utf8(&output)?;
        assert!(lines.starts_with("G\tscheduling\n"));
        assert!(lines.contains("\nG\tlimits\nQ\t") && lines.contains("Q\tMax open files\t"));
        output.clear();
        let tid = unsafe { libc::syscall(libc::SYS_gettid) } as u32;
        let threads = threads::read_page(&pid, "0")?;
        let ticks = threads.entries.iter().find(|thread| thread.tid == tid).unwrap().start_ticks;
        write_runtime(&pid, started, Some((tid, ticks)), &mut output)?;
        let lines = std::str::from_utf8(&output)?;
        assert!(lines.contains("\nK\tpolicy\t") && !lines.contains("\nQ\t"));
        output.clear();
        let stale_thread = write_runtime(&pid, started, Some((tid, ticks+1)), &mut output);
        assert_eq!(failure(&stale_thread.unwrap_err()), "changed");
        let stale_group = write_runtime(&pid, started+1, None, &mut output);
        assert_eq!(failure(&stale_group.unwrap_err()), "changed");
        assert!(output.is_empty());
        Ok(())
    }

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
        scan(&pid, started, ResourceList::Files, &mut output)?;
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
        scan(&pid, started, ResourceList::Sockets, &mut output)?;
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

        for list in [
            ResourceList::Files,
            ResourceList::DeletedFiles,
            ResourceList::Sockets,
            ResourceList::Threads { stamped: false },
        ] {
            let mut rejected = Vec::new();
            let error = scan(&pid, started.wrapping_add(1), list, &mut rejected).unwrap_err();
            assert_eq!(failure(&error), "changed");
            assert!(rejected.is_empty());
        }
        Ok(())
    }
}
