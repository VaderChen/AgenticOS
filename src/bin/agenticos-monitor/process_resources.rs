//! 活動監視器的逐頁輸出。每頁沿用 CLI 的讀值和程序身分核對。
use super::{
    activity::{positive_pid, write_activity_counters, write_overview_fields},
    cpu_cgroup, memory_cgroup, scheduling,
};
use agenticos::monitor::{
    cgroups, descriptors, namespaces, process_gpu, process_identity, process_limits, process_location,
    process_maps, process_memory, sockets, threads, unlinked_files,
};
use anyhow::{Context, Result, bail, ensure};
use rustix::io::Errno;
use serde::Serialize;
use std::{
    fs::File,
    io::{self, BufReader, Write},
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
    Files { stamped: bool },
    DeletedFiles,
    Sockets { extended: bool },
    Threads { stamped: bool, ranking: Option<&'static str> },
}

fn target_cell(target: &str, truncated: bool) -> String {
    let mut target = cell(target);
    if truncated && !target.ends_with('…') {
        target.push('…');
    }
    target
}

fn socket_detail(
    out: &mut impl Write,
    row: &sockets::Entry,
    namespace: Option<u64>,
) -> io::Result<()> {
    write!(out, "S\t{}\t{}\t", row.fd, row.inode)?;
    if let Some(namespace) = namespace {
        write!(out, "{namespace}")?;
    }
    let Some(details) = &row.details else {
        return writeln!(out, "\t\t\t\t\t\t");
    };
    for queue in [details.rx_queue, details.tx_queue] {
        write!(out, "\t")?;
        if let Some(queue) = queue {
            write!(out, "{queue}")?;
        }
    }
    let local = details
        .local
        .map(|address| address.to_string())
        .or_else(|| details.path.as_deref().map(cell))
        .unwrap_or_default();
    let remote = details
        .remote
        .filter(|address| address.port() != 0)
        .map(|address| address.to_string())
        .unwrap_or_default();
    writeln!(
        out,
        "\t{}\t{}  {}\t{local}\t{remote}",
        details.socket_type.unwrap_or_default(),
        details.protocol.to_ascii_uppercase(),
        details.state.to_ascii_uppercase()
    )
}

fn scan(pid: &str, start: u64, list: ResourceList, out: &mut impl Write) -> Result<()> {
    let mut cursor = "0".to_owned();
    let mut count = 0;
    let mut partial = false;
    let mut limited = false;
    for _ in 0..MAX_PAGES {
        let next = match list {
            ResourceList::Files { stamped } => {
                let page = descriptors::read_page_with_ids(pid, &cursor, Some(start), stamped)?;
                limited |= page.entries.len() > MAX_ROWS - count;
                for row in page.entries.iter().take(MAX_ROWS - count) {
                    let target = target_cell(&row.target, row.truncated);
                    writeln!(out, "R\t{}\t{target}\t{}", row.fd, row.target_id.as_deref().unwrap_or_default())?;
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
            ResourceList::Sockets { extended } => {
                let page = sockets::read_page_for(pid, &cursor, Some(start), &|| Ok(()))?;
                partial |= page.changed_fds > 0
                    || page.denied_fds > 0
                    || !page.unavailable_tables.is_empty()
                    || !page.limited_tables.is_empty();
                limited |= page.entries.len() > MAX_ROWS - count;
                for row in page.entries.iter().take(MAX_ROWS - count) {
                    if extended {
                        socket_detail(out, row, page.network_namespace)?;
                    } else if let Some(details) = &row.details {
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
            ResourceList::Threads { stamped, ranking } => {
                let cursor = ranking.unwrap_or(&cursor);
                let page = threads::read_page_for(pid, cursor, Some(start))?;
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
                        row.cpu_percent.unwrap_or(row.user_seconds + row.system_seconds),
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

fn write_identity(pid: &str, start: u64, out: &mut impl Write) -> Result<()> {
    let pid = positive_pid(pid)?;
    let dir = File::open(format!("/proc/{pid}"))?;
    let report = process_identity::read_at(pid, &dir)?;
    if start != report.start_ticks {
        return Err(Errno::STALE).context("程序啟動時間已變更");
    }
    let spaces = namespaces::read_at(pid, &dir);
    let uid = report.uid.context("缺少 UID")?;
    let gid = report.gid.context("缺少 GID")?;
    writeln!(out, "G\tids")?;
    for (key, user, group) in [
        ("effective", uid.effective, gid.effective),
        ("real", uid.real, gid.real),
        ("saved", uid.saved, gid.saved),
        ("filesystem", uid.filesystem, gid.filesystem),
    ] {
        writeln!(out, "K\t{key}\t{user} / {group}")?;
    }
    write!(out, "K\tgroups\t")?;
    if let Some(groups) = report.supplementary_groups {
        let mut written = 0;
        if groups.is_empty() {
            write!(out, "none")?;
        }
        for group in groups {
            let group = group.to_string();
            let separator = if written == 0 { "" } else { ", " };
            let width = separator.len() + group.len();
            if written + width > CELL_BYTES {
                write!(out, "…")?;
                break;
            }
            write!(out, "{separator}{group}")?;
            written += width;
        }
    }
    writeln!(out, "\nG\tsandbox")?;
    let flag = report
        .no_new_privs
        .map(|enabled| if enabled { "1" } else { "0" });
    let number = |number: Option<u32>| number.map(|n| n.to_string()).unwrap_or_default();
    writeln!(out, "K\tno_new_privs\t{}", flag.unwrap_or_default())?;
    writeln!(out, "K\tseccomp\t{}", number(report.seccomp_mode))?;
    writeln!(out, "K\tfilters\t{}", number(report.seccomp_filters))?;
    writeln!(out, "G\tcapabilities")?;
    let caps = report.capabilities;
    for (key, value) in [
        ("cap_eff", caps.effective),
        ("cap_prm", caps.permitted),
        ("cap_inh", caps.inheritable),
        ("cap_bnd", caps.bounding),
        ("cap_amb", caps.ambient),
    ] {
        writeln!(out, "K\t{key}\t{}", value.as_deref().unwrap_or_default())?;
    }
    writeln!(out, "G\tnamespaces")?;
    match spaces {
        Ok(spaces) if !spaces.is_empty() => {
            for space in spaces {
                let value = space
                    .inode
                    .map(|inode| inode.to_string())
                    .unwrap_or_else(|| space.unavailable.unwrap_or_default().into());
                writeln!(out, "N\t{}\t{value}", cell(&space.name))?;
            }
        }
        result => {
            let status = result.err().filter(|error| failure(error) == "permission");
            writeln!(
                out,
                "K\tnamespace_status\t{}",
                if status.is_some() {
                    "permission_denied"
                } else {
                    ""
                }
            )?;
        }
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

pub(super) fn print_descriptor(args: &[String]) -> Result<()> {
    let json = args.last().is_some_and(|flag| flag == "--json");
    let fields = &args[..args.len() - usize::from(json)];
    let [pid, fd, rest @ ..] = fields else {
        bail!("用法：agenticos-monitor file-descriptor PID FD [START_TICKS] [--json]");
    };
    ensure!(rest.len() <= 1, "用法：agenticos-monitor file-descriptor PID FD [START_TICKS] [--json]");
    let expected = rest.first().map(|s| s.parse()).transpose().context("無效的程序啟動時間")?;
    let row = descriptors::read_detail(pid, fd, expected)?;
    let text = if json {
        serde_json::to_string(&row)? + "\n"
    } else {
        let info = &row.metadata;
        let mode = match info.access {
            Some("read_only") => "唯讀",
            Some("write_only") => "唯寫",
            Some("read_write") => "讀寫",
            Some("path") => "路徑參照",
            Some("special") => "特殊模式",
            _ => "—",
        };
        format!(
            "PID {}，啟動計數 {}，FD {}\n目標\t{}\n存取模式\t{mode}\n檔案位移（B）\t{}\n旗標（八進位）\t{}\n掛載 ID\t{}\n索引節點\t{}\n",
            row.pid, row.start_ticks, row.fd, row.target.escape_debug(),
            info.position_bytes.map(|n| n.to_string()).as_deref().unwrap_or("—"),
            info.flags_octal.as_deref().unwrap_or("—"),
            info.mount_id.map(|n| n.to_string()).as_deref().unwrap_or("—"),
            info.inode.map(|n| n.to_string()).as_deref().unwrap_or("—")
        )
    };
    match io::stdout().lock().write_all(text.as_bytes()) {
        Ok(()) => Ok(()),
        Err(error) if error.kind() == io::ErrorKind::BrokenPipe => Ok(()),
        Err(error) => Err(error.into()),
    }
}

fn write_descriptor(pid: &str, start: u64, rest: &[String], out: &mut impl Write) -> Result<()> {
    let [fd, target_id, inode, mount] = rest else { bail!("無效的描述元查詢參數"); };
    let row = descriptors::read_detail(pid, fd, Some(start))?;
    let info = &row.metadata;
    let identity_matches = |expected: &str, current: Option<u64>| {
        expected.is_empty() || expected.parse().ok().is_some_and(|n| Some(n) == current)
    };
    if row.target_id != *target_id ||
        !identity_matches(inode, info.inode) || !identity_matches(mount, info.mount_id)
    {
        return Err(Errno::STALE).context("檔案描述元已變更");
    }
    writeln!(out, "F\t{}\t{}\t{}\t{}\t{}\t{}",
        row.fd, info.access.unwrap_or_default(), info.position_bytes.map(|n| n.to_string()).unwrap_or_default(),
        info.flags_octal.as_deref().unwrap_or_default(),
        info.inode.map(|n| n.to_string()).unwrap_or_default(),
        info.mount_id.map(|n| n.to_string()).unwrap_or_default())?;
    writeln!(out, "END\tok")?;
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

pub(super) fn print_maps(args: &[String]) -> Result<()> {
    let json = args.last().is_some_and(|flag| flag == "--json");
    let fields = &args[..args.len() - usize::from(json)];
    ensure!(
        (1..=2).contains(&fields.len()),
        "用法  agenticos-monitor process-maps PID [CURSOR] [--json]"
    );
    let position = fields.get(1).map_or("0", String::as_str);
    let report = process_maps::read(&fields[0], position, None, process_maps::CLI_ROWS)?;
    if json {
        println!("{}", serde_json::to_string(&report)?);
    } else {
        println!("起點\t終點（不含）\t權限\t大小（B）\t位移（B）\t裝置\t索引節點\t來源");
        for row in report.mappings {
            let path = row.path.as_deref().map(|path| path.escape_debug().to_string());
            println!("{}\t{}\t{}\t{}\t{}\t{}:{}\t{}\t{}{}",
                row.address_start, row.address_end, row.permissions, row.size_bytes, row.offset_bytes,
                row.device_major, row.device_minor, row.inode,
                path.as_deref().unwrap_or("—"), if row.path_truncated { "…" } else { "" });
        }
        if let Some(next) = report.next_cursor {
            println!("下一頁位置 {next}");
        }
        if report.partial {
            println!("部分映射無法列出。");
        }
    }
    Ok(())
}

fn write_maps(pid: &str, start: u64, out: &mut impl Write) -> Result<()> {
    let report = process_maps::read(pid, "0", Some(start), MAX_ROWS)?;
    for batch in report.mappings.chunks(16) {
        for row in batch {
            let path = target_cell(row.path.as_deref().unwrap_or_default(), row.path_truncated);
            writeln!(out, "V\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{path}",
                row.address_start, row.address_end, row.permissions, row.size_bytes, row.offset_bytes,
                row.device_major, row.device_minor, row.inode)?;
        }
        out.flush()?;
    }
    let state = if report.next_cursor.is_some() { "limit" } else if report.partial { "partial" } else { "ok" };
    writeln!(out, "END\t{state}")?;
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
    for (key, _, value) in row.counters() {
        writeln!(out, "K\t{key}\t{value}")?;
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

#[derive(Serialize)]
struct CgroupLimits {
    cpu_quota: Option<cpu_cgroup::Bandwidth>,
    cpu_throttled_periods: Option<u64>,
    memory_current_bytes: Option<u64>,
    memory_limit_bytes: Option<u64>,
    partial: bool,
}

fn cgroup_limits(pid: &str, start: Option<u64>) -> Result<(cgroups::Report, CgroupLimits)> {
    let process = cgroups::ProcessMembership::open(pid)?;
    if start.is_some_and(|start| start != process.start_ticks) {
        return Err(Errno::STALE).context("程序啟動計數已變更");
    }
    let report = process.report()?;
    let mounts = || File::open("/proc/self/mountinfo").map(BufReader::new);
    let cpu = mounts()
        .map_err(anyhow::Error::from)
        .and_then(|mounts| cpu_cgroup::snapshot(&process.raw, mounts, process.pid));
    let memory = mounts()
        .map_err(anyhow::Error::from)
        .and_then(|mounts| memory_cgroup::snapshot(&process.raw, mounts, process.pid));
    let (cpu_quota, cpu_throttled_periods, cpu_partial) =
        cpu.map_or((None, None, true), |report| report.process_limits());
    let (memory_current_bytes, memory_limit_bytes, memory_partial) =
        memory.map_or((None, None, true), |report| report.process_limits());
    process.verify()?;
    Ok((
        report,
        CgroupLimits {
            cpu_quota,
            cpu_throttled_periods,
            memory_current_bytes,
            memory_limit_bytes,
            partial: cpu_partial || memory_partial,
        },
    ))
}

impl CgroupLimits {
    fn display(&self) -> [String; 4] {
        let bytes = |n: Option<u64>| n.map_or_else(|| "—".to_owned(), |n| format!("{n} B"));
        [
            self.cpu_quota.map_or_else(
                || "—".to_owned(),
                |quota| {
                    let percent = 100.0 * quota.quota_usec as f64 / quota.period_usec as f64;
                    format!(
                        "{percent:.1}% · {} / {} µs",
                        quota.quota_usec, quota.period_usec
                    )
                },
            ),
            self.cpu_throttled_periods
                .map_or_else(|| "—".to_owned(), |n| n.to_string()),
            bytes(self.memory_current_bytes),
            bytes(self.memory_limit_bytes),
        ]
    }
}

fn write_cgroups(pid: &str, start: u64, out: &mut impl Write) -> Result<()> {
    let (report, limits) = cgroup_limits(pid, Some(start))?;
    let values = limits.display();
    let capacity = MAX_ROWS - values.len();
    for group in report.memberships.iter().take(capacity) {
        let controllers = if group.version == 1 {
            format!("#{} {}", group.hierarchy_id, group.controllers.join(","))
        } else {
            String::new()
        };
        writeln!(
            out,
            "R\t{}\t{}\t{}",
            group.version,
            cell(&group.path),
            cell(&controllers)
        )?;
    }
    for (index, value) in values.iter().enumerate() {
        writeln!(out, "R\t{}\t{value}\t", index + 3)?;
    }
    let state = if report.memberships.len() > capacity {
        "limit"
    } else if limits.partial {
        "partial"
    } else {
        "ok"
    };
    writeln!(out, "END\t{state}")?;
    Ok(())
}

pub(super) fn print_cgroups(args: &[String]) -> Result<()> {
    let [pid, options @ ..] = args else {
        bail!("用法：agenticos-monitor cgroups PID [--limits] [--json]");
    };
    let mut json = false;
    let mut extended = false;
    for option in options {
        match option.as_str() {
            "--json" if !json => json = true,
            "--limits" if !extended => extended = true,
            _ => bail!("用法：agenticos-monitor cgroups PID [--limits] [--json]"),
        }
    }
    let (report, limits) = if extended {
        let (report, limits) = cgroup_limits(pid, None)?;
        (report, Some(limits))
    } else {
        (cgroups::read(pid)?, None)
    };
    if json {
        #[derive(Serialize)]
        struct CgroupReport {
            #[serde(flatten)]
            report: cgroups::Report,
            #[serde(skip_serializing_if = "Option::is_none")]
            limits: Option<CgroupLimits>,
        }
        println!(
            "{}",
            serde_json::to_string(&CgroupReport { report, limits })?
        );
        return Ok(());
    }
    println!("PID {}，啟動計數 {}", report.pid, report.start_ticks);
    println!("版本\t階層編號\t控制器\t路徑");
    for group in report.memberships {
        println!(
            "v{}\t{}\t{}\t{}",
            group.version,
            group.hierarchy_id,
            group.controllers.join(","),
            group.path.escape_debug()
        );
    }
    if let Some(limits) = limits {
        for (name, value) in [
            "最緊的可見 CPU 額度",
            "本群組 CPU 節流週期數",
            "群組記憶體用量",
            "可見記憶體上限",
        ]
        .into_iter()
        .zip(limits.display())
        {
            println!("{name}\t{value}");
        }
        if limits.partial {
            println!("部分控制群組限制無法讀取。");
        }
    }
    Ok(())
}

pub(super) fn print(args: &[String]) -> Result<()> {
    let [pid, start, mode, flag, rest @ ..] = args else {
        bail!(
            "用法：agenticos-monitor process-resources PID START_TICKS overview|files|deleted-files|sockets|sockets-detail|locations|threads|threads-cpu|threads-live|runtime|memory|tree-memory|maps|gpu|activity-counters|identity|cgroups --ui"
        );
    };
    ensure!(flag == "--ui", "無效的程序資源查詢參數");
    let start = start.parse::<u64>().context("無效的程序啟動時間")?;
    let thread = match rest {
        [] => None,
        [_, _, _, _] if mode == "file-detail" => None,
        [tid, ticks] if mode == "runtime" => Some((positive_pid(tid)?, ticks.parse::<u64>()?)),
        _ => bail!("無效的執行緒資源查詢參數"),
    };
    let mut out = io::BufWriter::new(io::stdout().lock());
    let result = match mode.as_str() {
        "overview" => write_overview(pid, start, &mut out),
        "files" | "files-stamped" => scan(pid, start, ResourceList::Files {
            stamped: mode == "files-stamped",
        }, &mut out),
        "file-detail" => write_descriptor(pid, start, rest, &mut out),
        "deleted-files" => scan(pid, start, ResourceList::DeletedFiles, &mut out),
        "sockets" | "sockets-detail" => scan(pid, start, ResourceList::Sockets {
            extended: mode == "sockets-detail",
        }, &mut out),
        "threads" | "threads-stamped" | "threads-cpu" | "threads-live" => scan(pid, start, ResourceList::Threads {
            stamped: mode != "threads",
            ranking: match mode.as_str() {
                "threads-live" => Some("live"),
                "threads-cpu" => Some("cpu"),
                _ => None,
            },
        }, &mut out),
        "runtime" => write_runtime(pid, start, thread, &mut out),
        "locations" => write_locations(pid, start, &mut out),
        "memory" => write_memory(pid, start, &mut out),
        "tree-memory" => super::process_tree::memory::write_ui(pid, start, &mut out),
        "maps" => write_maps(pid, start, &mut out),
        "gpu" => process_gpu::write_ui(pid, start, MAX_ROWS, &mut out),
        "activity-counters" => write_activity_counters(pid, start, &mut out),
        "identity" => write_identity(pid, start, &mut out),
        "cgroups" => write_cgroups(pid, start, &mut out),
        _ => bail!("無效的程序資源查詢參數"),
    };
    if let Err(error) = result {
        writeln!(out, "E\t{}", failure(&error))?;
    }
    out.flush()?;
    Ok(())
}

fn write_overview(pid: &str, start: u64, out: &mut impl Write) -> Result<()> {
    write_overview_fields(pid, start, out)?;
    if let Ok(page) = threads::read_page_for(pid, "0", Some(start)) {
        for thread in page.entries.iter().take(3) {
            writeln!(out, "T\t{}\t{}\t{}\t{:.2}\t{}\t{}", thread.tid, thread.state,
                thread.last_cpu.map(|cpu| cpu.to_string()).unwrap_or_default(),
                thread.user_seconds + thread.system_seconds,
                cell(if thread.name.is_empty() { "—" } else { &thread.name }),
                cell(thread.wait_channel.as_deref().unwrap_or_default()))?;
        }
    }
    if let Ok(page) = descriptors::read_page_for(pid, "0", Some(start))
        && let Some(entry) = page.entries.iter().find(|entry| entry.target.starts_with('/'))
    {
        writeln!(out, "V\tfile\t{}", target_cell(&entry.target, entry.truncated))?;
    }
    writeln!(out, "END\tok")?;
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
        for key in ["runtime", "runqueue_wait", "timeslices", "voluntary", "involuntary"] {
            assert!(lines.contains(&format!("\nK\t{key}\t")));
        }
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
        scan(&pid, started, ResourceList::Files { stamped: false }, &mut output)?;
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
        scan(&pid, started, ResourceList::Sockets { extended: false }, &mut output)?;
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

        let mut extended = Vec::new();
        scan(&pid, started, ResourceList::Sockets { extended: true }, &mut extended)?;
        let extended = String::from_utf8(extended)?;
        let signature = format!("S\t{}\t", listener.as_raw_fd());
        let record = extended.lines().find(|line| line.starts_with(&signature))
            .context("缺少監聽通訊端的詳細資料")?;
        let fields: Vec<_> = record.split('\t').collect();
        assert_eq!(fields.len(), 10);
        assert!(fields[2].parse::<u64>()? > 0 && fields[3].parse::<u64>()? > 0);
        assert_eq!(&fields[4..8], &["0", "0", "", "TCP  LISTEN"]);
        assert_eq!(fields[8], listener.local_addr()?.to_string());
        assert_eq!(fields[9], "");

        for list in [
            ResourceList::Files { stamped: false },
            ResourceList::DeletedFiles,
            ResourceList::Sockets { extended: true },
            ResourceList::Threads { stamped: false, ranking: None },
        ] {
            let mut rejected = Vec::new();
            let error = scan(&pid, started.wrapping_add(1), list, &mut rejected).unwrap_err();
            assert_eq!(failure(&error), "changed");
            assert!(rejected.is_empty());
        }
        Ok(())
    }
}
