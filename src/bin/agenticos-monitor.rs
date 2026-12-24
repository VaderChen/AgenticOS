#[path = "agenticos-monitor/activity.rs"]
mod activity;
#[path = "agenticos-monitor/thread_rank.rs"]
mod thread_rank;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/accounts_view.rs"]
mod accounts_view;
#[path = "agenticos-monitor/bmc.rs"]
mod bmc;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/listener.rs"]
mod listener;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/cgroup_pressure.rs"]
mod cgroup_pressure;
#[cfg(target_os = "linux")]
use agenticos::monitor::cgroup_scope;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/connection_view.rs"]
mod connection_view;
#[cfg(any(target_os = "linux", test))]
#[cfg_attr(not(target_os = "linux"), allow(dead_code))]
#[path = "agenticos-monitor/cpu_activity.rs"]
mod cpu_activity;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/cpu_cgroup.rs"]
mod cpu_cgroup;
#[cfg(any(target_os = "linux", test))]
use agenticos::monitor::cpu_list;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/disk_latency.rs"]
mod disk_latency;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/disk_duplicates.rs"]
mod disk_duplicates;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/disk_usage.rs"]
mod disk_usage;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/file_users.rs"]
mod file_users;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/external_volumes.rs"]
mod external_volumes;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/gpu_view.rs"]
mod gpu_view;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/io_cgroup.rs"]
mod io_cgroup;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/irq_load.rs"]
mod irq_load;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/kvm.rs"]
mod kvm;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/memory_cgroup.rs"]
mod memory_cgroup;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/memory_reclaim.rs"]
mod memory_reclaim;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/mount_policy.rs"]
mod mount_policy;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/network_link.rs"]
mod network_link;
#[cfg(any(target_os = "linux", test))]
#[path = "agenticos-monitor/wifi_diagnostics.rs"]
mod wifi_diagnostics;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/network_location.rs"]
mod network_location;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/neighbor_view.rs"]
mod neighbor_view;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/process_io.rs"]
mod process_io;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/process_resources.rs"]
mod process_resources;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/process_signal.rs"]
mod process_signal;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/process_tree.rs"]
mod process_tree;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/protocol_counters.rs"]
mod protocol_counters;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/scheduling.rs"]
mod scheduling;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/softnet.rs"]
mod softnet;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/storage_health.rs"]
mod storage_health;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/block_devices.rs"]
mod block_devices;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/swap_status.rs"]
mod swap_status;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/thermal_status.rs"]
mod thermal_status;
#[path = "agenticos-monitor/power_supply.rs"]
mod power_supply;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/power_profile.rs"]
mod power_profile;
#[path = "agenticos-monitor/system_io.rs"]
mod system_io;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/tcp_activity.rs"]
mod tcp_activity;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/udp_activity.rs"]
mod udp_activity;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/scheduled_tasks.rs"]
mod scheduled_tasks;
use agenticos::monitor::{self, Metric, Protocol, Target, local::Sampler};
use agenticos::monitor::{service_log, services::{self, Manager as ServiceManager}};
use anyhow::{Context, Result, bail, ensure};
use std::{
    borrow::Cow,
    env,
    fs::{self, File},
    io::{self, BufRead, IsTerminal, Read, Write},
    os::fd::AsRawFd,
    path::Path,
    time::Duration,
};
fn clean(s: &str) -> Cow<'_, str> {
    let end = if s.len() > 500 {
        s.char_indices().nth(500).map_or(s.len(), |(i, _)| i)
    } else {
        s.len()
    };
    let text = &s[..end];
    if text.chars().any(char::is_control) {
        Cow::Owned(text.replace(char::is_control, " "))
    } else {
        Cow::Borrowed(text)
    }
}
fn prompt(label: &str, secret: bool) -> Result<String> {
    let stdin = io::stdin();
    let tty = stdin.is_terminal();
    let fd = stdin.as_raw_fd();
    let mut old = std::mem::MaybeUninit::<libc::termios>::uninit();
    let saved = if tty && secret {
        ensure!(
            unsafe { libc::tcgetattr(fd, old.as_mut_ptr()) } == 0,
            "無法關閉密碼回顯"
        );
        let old = unsafe { old.assume_init() };
        let mut hidden = old;
        hidden.c_lflag &= !libc::ECHO;
        ensure!(
            unsafe { libc::tcsetattr(fd, libc::TCSANOW, &hidden) } == 0,
            "無法關閉密碼回顯"
        );
        Some(old)
    } else {
        None
    };
    if tty {
        eprint!("{label} ");
        let _ = io::stderr().flush();
    }
    let mut input = String::new();
    let res = stdin.lock().read_line(&mut input);
    if let Some(old) = saved {
        unsafe { libc::tcsetattr(fd, libc::TCSANOW, &old) };
        eprintln!();
    }
    ensure!(res? > 0 && input.len() <= 8192, "輸入中斷或過長");
    Ok(input.trim_end_matches(['\r', '\n']).into())
}
fn add(args: &[String], dir: &Path) -> Result<()> {
    let form = args.first().is_some_and(|s| s == "--form") || args.is_empty();
    let mut vals = if form {
        vec![
            prompt("Protocol (redfish/ipmi)", false)?,
            prompt("Name", false)?,
            prompt("Endpoint", false)?,
            prompt("User", false)?,
        ]
    } else {
        args.to_vec()
    };
    if form && args.len() > 1 {
        vals.extend_from_slice(&args[1..]);
    }
    ensure!(
        vals.len() == 4 || vals.len() == 6,
        "add redfish|ipmi NAME ENDPOINT USER [--ca PEM | --cipher 17|3]"
    );
    let proto = match vals[0].as_str() {
        "redfish" => Protocol::Redfish,
        "ipmi" => Protocol::Ipmi,
        _ => bail!("協議僅支援 redfish 或 ipmi"),
    };
    let mut cipher = monitor::default_cipher();
    let ca = match &vals[4..] {
        [] => None,
        [flag, file] if flag == "--ca" && proto == Protocol::Redfish => {
            ensure!(fs::metadata(file)?.len() <= 65536, "CA 檔案過大");
            Some(fs::read_to_string(file)?)
        }
        [flag, suite] if flag == "--cipher" && proto == Protocol::Ipmi => {
            cipher = suite.parse()?;
            None
        }
        _ => bail!("Redfish 可指定 --ca，IPMI 可指定 --cipher"),
    };
    let t = Target {
        protocol: proto,
        endpoint: vals[2].clone(),
        username: vals[3].clone(),
        password: prompt("Password", true)?,
        ca_pem: ca,
        cipher,
    };
    monitor::save(dir, &vals[1], &t)?;
    println!("OK");
    Ok(())
}
fn ui_metric(m: &Metric, detailed: bool, index: Option<usize>) {
    if let Some(i) = index {
        print!("R\t{i}\t");
    } else {
        print!("M\t");
    }
    print!(
        "{}\t{}\t{}\t{}",
        clean(&m.key),
        clean(&m.label),
        clean(&m.value),
        clean(&m.unit)
    );
    if detailed {
        let state = if m.available == Some(false)
            && m.health != Some("critical")
            && m.health != Some("warning")
        {
            "unavailable"
        } else {
            m.health.unwrap_or("")
        };
        print!("\t{state}");
        for key in monitor::LIMITS {
            print!("\t");
            if let Some(value) = m.thresholds.get(key) {
                print!("{value}");
            }
        }
    }
    println!();
}
fn ui_sources(dir: &Path) -> Result<()> {
    println!("S\tlocal");
    for name in monitor::targets(dir)? {
        println!("S\t{name}");
    }
    io::stdout().flush()?;
    Ok(())
}
fn display(rows: &[Metric], format: &str) -> Result<()> {
    match format {
        "--json" => println!("{}", serde_json::to_string(rows)?),
        "--ui" | "--ui-v2" => {
            println!("BEGIN");
            for m in rows {
                ui_metric(m, format == "--ui-v2", None);
            }
            println!("END");
        }
        _ => {
            for m in rows {
                println!("{:<28} {} {}", m.label, m.value, m.unit);
            }
        }
    }
    io::stdout().flush()?;
    Ok(())
}
#[derive(serde::Serialize)]
struct ProcessMemory {
    pid: u32,
    rss_kib: u64,
    name: String,
}

// procfs 的檔案長度無法預告資料量，循序讀到 EOF 即可。
fn read_proc_text(mut file: File, data: &mut Vec<u8>) -> io::Result<Cow<'_, str>> {
    let mut chunk = [0u8; 2048];
    data.clear();
    loop {
        match file.read(&mut chunk) {
            Ok(0) => return Ok(String::from_utf8_lossy(data)),
            Ok(n) => data.extend_from_slice(&chunk[..n]),
            Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
            Err(e) => return Err(e),
        }
    }
}

fn memory_leaders(procfs: &Path) -> Result<Vec<ProcessMemory>> {
    let page_bytes = unsafe { libc::sysconf(libc::_SC_PAGESIZE) };
    let directory = File::open(procfs)?;
    let mut path = String::with_capacity(20);
    let mut candidates = Vec::new();
    let mut buf = [0u8; 256];
    activity::visit_pids(&directory, |pid| {
        // statm 的第二欄與 VmRSS 使用相同的常駐頁計數。缺少提示時直接查 status。
        let hint = activity::open_pid_field(&directory, &mut path, pid, "statm")
            .ok()
            .and_then(|mut f| f.read(&mut buf).ok())
            .and_then(|n| std::str::from_utf8(&buf[..n]).ok())
            .and_then(|s| {
                s.rsplit_once(char::is_whitespace)?
                    .0
                    .split_ascii_whitespace()
                    .nth(1)
            })
            .and_then(|s| s.parse::<u64>().ok())
            .and_then(|pages| pages.checked_mul(u64::try_from(page_bytes).ok()?))
            .map(|bytes| bytes / 1024);
        candidates.push((std::cmp::Reverse(hint.unwrap_or(u64::MAX)), pid));
    })?;
    candidates.sort_unstable();
    let mut top: Vec<ProcessMemory> = Vec::with_capacity(11);
    let mut data = Vec::new();
    for (std::cmp::Reverse(hint), pid) in candidates {
        if top.len() == 10
            && (hint < top[9].rss_kib || (hint == top[9].rss_kib && pid >= top[9].pid))
        {
            break;
        }
        let Ok(text) = activity::open_pid_field(&directory, &mut path, pid, "status")
            .and_then(|file| read_proc_text(file, &mut data))
        else {
            continue;
        };
        let mut name = None;
        let mut rss = None;
        for line in text.lines() {
            if let Some(s) = line.strip_prefix("Name:") {
                name = Some(s.trim());
            }
            if let Some(kb) = line
                .strip_prefix("VmRSS:")
                .and_then(|v| v.trim().strip_suffix(" kB"))
            {
                rss = kb.trim().parse::<u64>().ok();
            }
            if name.is_some() && rss.is_some() {
                break;
            }
        }
        let (Some(name), Some(rss_kib)) = (name, rss) else {
            continue;
        };
        let position =
            top.partition_point(|r| r.rss_kib > rss_kib || (r.rss_kib == rss_kib && r.pid < pid));
        if position < 10 {
            top.insert(
                position,
                ProcessMemory {
                    pid,
                    rss_kib,
                    name: clean(name).into_owned(),
                },
            );
            top.truncate(10);
        }
    }
    Ok(top)
}

#[derive(serde::Serialize)]
struct ProcessCpu {
    pid: u32,
    cpu_percent: f64,
    name: String,
}

fn process_ticks(stat: &str) -> Option<(&str, u64, u64)> {
    // comm 可能包含空白、括號與換行。數字欄從最後一個右括號之後開始。
    let (name, rest) = activity::split_stat(stat)?;
    let mut fields = rest.split_ascii_whitespace();
    let user = fields.nth(11)?.parse::<u64>().ok()?; // 第 14 欄 utime
    let system = fields.next()?.parse::<u64>().ok()?;
    let start = fields.nth(6)?.parse::<u64>().ok()?; // 第 22 欄 starttime
    Some((name, start, user.checked_add(system)?))
}

fn visit_cpu_times(procfs: &Path, mut visit: impl FnMut(u32, &str, u64, u64)) -> Result<()> {
    let directory = File::open(procfs)?;
    let mut path = String::with_capacity(20);
    let mut data = [0; 1024];
    activity::visit_pids(&directory, |pid| {
        if let Ok(text) = activity::open_pid_field(&directory, &mut path, pid, "stat")
            .and_then(|file| activity::read_stat_file(file, &mut data))
            && let Some((name, start, ticks)) = process_ticks(&text)
        {
            visit(pid, name, start, ticks);
        }
    })
}

fn cpu_leaders(procfs: &Path, between_samples: impl FnOnce()) -> Result<Vec<ProcessCpu>> {
    use std::time::Instant;
    let hz = unsafe { libc::sysconf(libc::_SC_CLK_TCK) };
    ensure!(hz > 0, "無法取得 CPU 計時頻率");
    let mut baseline = std::collections::HashMap::new();
    visit_cpu_times(procfs, |pid, _, start, ticks| {
        baseline.insert((pid, start), (ticks, Instant::now()));
    })?;
    between_samples();
    let mut top: Vec<ProcessCpu> = Vec::with_capacity(11);
    visit_cpu_times(procfs, |pid, name, start, ticks| {
        let Some(&(first, at)) = baseline.get(&(pid, start)) else {
            return;
        };
        let elapsed = at.elapsed().as_secs_f64();
        let Some(delta) = ticks.checked_sub(first).filter(|&n| n > 0) else {
            return;
        };
        if elapsed == 0.0 {
            return;
        }
        let cpu_percent = 100.0 * delta as f64 / (hz as f64 * elapsed);
        let pos = top.partition_point(|r| {
            r.cpu_percent > cpu_percent || (r.cpu_percent == cpu_percent && r.pid < pid)
        });
        if pos < 10 {
            top.insert(
                pos,
                ProcessCpu {
                    pid,
                    cpu_percent,
                    name: clean(name).into_owned(),
                },
            );
            top.truncate(10);
        }
    })?;
    Ok(top)
}

fn list_services(args: &[String]) -> Result<()> {
    let mut filter = None;
    let mut json = false;
    for arg in args {
        match arg.as_str() {
            "--json" if !json => json = true,
            value if !value.starts_with('-') && filter.is_none() => filter = Some(value),
            _ => bail!("用法：agenticos-monitor services [服務名稱] [--json]"),
        }
    }
    let manager = ServiceManager::detect().context("未偵測到支援的系統服務管理器")?;
    let mut rows = services::snapshot(manager)?;
    if let Some(filter) = filter {
        rows.retain(|s| s.name == filter || s.name.strip_suffix(".service") == Some(filter));
        ensure!(!rows.is_empty(), "找不到指定的服務");
    }
    if json {
        println!("{}", serde_json::json!({"manager":manager,"services":rows}));
    } else {
        for row in rows {
            let config = row.configuration.map_or_else(|| "?".into(), |scopes| scopes.join(", "));
            println!("{}\t{}\t{}\t{}", clean(&row.name), row.state.as_str(), clean(&config), clean(&row.detail));
        }
    }
    Ok(())
}

fn service_events(watch: bool) -> Result<()> {
    loop {
        println!("BEGIN");
        io::stdout().flush()?;
        if let Some(manager) = ServiceManager::detect() {
            match services::snapshot(manager) {
                Ok(rows) => {
                    for row in rows {
                        // 避免清單更新、名稱超出顯示欄位時把詳細資料指向其他服務。
                        let name = clean(&row.name);
                        let service_id = services::view_id(&row.name);
                        let config = row.configuration.map_or_else(|| "?".into(), |scopes| scopes.join(", "));
                        let startup = match row.startup_enabled {
                            Some(true) => "on",
                            Some(false) => "off",
                            None => "",
                        };
                        println!("M\tservice\t{name}\t{}\t{}\t{}\t{}\t{}\t{}\t{startup}",
                                 clean(&config), service_id, row.state.as_str(), manager.label(),
                                 clean(&row.detail), if services::controllable(manager, &row.name) { "manage" } else { "" });
                    }
                    println!("END");
                }
                Err(error) => println!("ERR\t{}",clean(&error.to_string())),
            }
        } else {
            println!("ERR\tservice_manager_unavailable");
        }
        io::stdout().flush()?;
        if !watch { return Ok(()); }
        std::thread::sleep(Duration::from_secs(5));
    }
}

fn service_dependencies(args: &[String]) -> Result<()> {
    use services::dependencies;

    match args {
        [id, flag] if flag == "--ui-events" => {
            let report = (|| {
                let manager = ServiceManager::detect().context("未偵測到支援的系統服務管理器")?;
                let service = services::service_for_id(manager, id)?;
                dependencies::inspect(manager, &service.name, None, None)
            })();
            match report {
                Ok(report) => {
                    for group in report.groups {
                        println!("G\t{}", group.kind);
                        for unit in group.units {
                            println!("L\t  {}\nN", clean(&unit));
                        }
                    }
                    println!("END\t{}", u8::from(report.limited));
                }
                Err(error) => println!("ERR\t{}", clean(&format!("{error:#}"))),
            }
        }
        [name] | [name, _] if args.len() == 1 || args[1] == "--json" => {
            let report = dependencies::read(name, None, None)?;
            if args.len() == 2 {
                println!("{}", serde_json::to_string(&report)?);
            } else {
                for group in report.groups {
                    for unit in group.units {
                        println!("{}\t{}", group.kind, clean(&unit));
                    }
                }
                if report.limited {
                    eprintln!("已達相依項目的顯示上限");
                }
            }
        }
        _ => bail!("用法：agenticos-monitor service-dependencies 服務名稱 [--json]"),
    }
    Ok(())
}

fn service_log_name(id: &str) -> Result<String> {
    // 以清單內的識別碼取得原始服務名稱，長名稱不受畫面欄位寬度影響。
    let manager = ServiceManager::detect().context("未偵測到支援的系統服務管理器")?;
    Ok(services::service_for_id(manager, id)?.name)
}

fn service_log_events(id: &str, lines: usize) -> Result<()> {
    match service_log_name(id).and_then(|name| service_log::read(&name, lines, None, None)) {
        Ok(report) => write_log_events(io::stdout().lock(), &report.stdout, report.scan_limited)?,
        Err(error) => println!("ERR\t{}", clean(&error.to_string())),
    }
    Ok(())
}

fn write_log_events(mut out: impl Write, log: &str, source_limited: bool) -> io::Result<()> {
    const CLIPBOARD_LIMIT: usize = 16 * 1024;
    // 保留尾端供完整複製，另留位置給沒有換行結尾的最後一列。
    let bytes = log.len() + usize::from(!log.is_empty() && !log.ends_with('\n'));
    let limited = bytes > CLIPBOARD_LIMIT;
    let mut start = bytes.saturating_sub(CLIPBOARD_LIMIT);
    while !log.is_char_boundary(start) {
        start += 1;
    }
    let mut recent = &log[start..];
    if limited && log.as_bytes()[start - 1] != b'\n'
        && let Some((_, rest)) = recent.split_once('\n')
        && !rest.is_empty()
    {
        recent = rest;
    }
    for line in recent.lines() {
        // 每一段皆有資料前綴，日誌內容無法被當成控制訊框。
        let clean = line.replace(char::is_control, " ");
        let mut text = clean.as_str();
        while !text.is_empty() {
            let mut end = text.len().min(1024);
            while !text.is_char_boundary(end) {
                end -= 1;
            }
            writeln!(out, "L\t{}", &text[..end])?;
            text = &text[end..];
        }
        writeln!(out, "N")?;
    }
    writeln!(out, "END\t{}", u8::from(source_limited || limited))?;
    out.flush()
}

#[cfg(target_os = "linux")]
fn kernel_log_line(entry: &monitor::kernel_log::Entry) -> String {
    let time = entry.since_boot_us.map_or_else(
        || "—".into(),
        |us| format!("{}.{:06}", us / 1_000_000, us % 1_000_000),
    );
    let tail = if entry.message_truncated { "…" } else { "" };
    format!("{time}\t{}\t{}{tail}", entry.level, entry.message)
}

#[cfg(target_os = "linux")]
fn kernel_log_events(report: Result<monitor::kernel_log::Report>) -> Result<()> {
    match report {
        Ok(report) => {
            use std::fmt::Write as _;
            let mut text = String::new();
            for entry in &report.entries {
                writeln!(text, "{}", kernel_log_line(entry))?;
            }
            write_log_events(io::stdout().lock(), &text, report.more_matches)?;
        }
        Err(error) => {
            let code = match error.downcast_ref::<io::Error>().map(io::Error::kind) {
                Some(io::ErrorKind::PermissionDenied) => "permission",
                Some(_) => "unavailable",
                None => "invalid_filter",
            };
            println!("ERR\t{code}");
        }
    }
    Ok(())
}

fn read_service_log(args: &[String]) -> Result<()> {
    const USAGE: &str = "用法：agenticos-monitor service-log 服務名稱 [行數 | --follow] [--json]";
    if matches!(args, [flag] if flag == "--help" || flag == "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    let service = args.first().filter(|service| !service.starts_with('-')).context(USAGE)?;
    let (json, ui, rest) = match args.last().map(String::as_str) {
        Some("--json") => (true, false, &args[1..args.len()-1]),
        Some("--ui-events") => (false, true, &args[1..args.len()-1]),
        _ => (false, false, &args[1..]),
    };
    if matches!(rest,[mode] if mode == "--follow") {
        #[cfg(target_os = "linux")]
        return follow_log(LogFollow::Service(service),json,ui);
        #[cfg(not(target_os = "linux"))]
        bail!("即時服務日誌需要 Linux");
    }
    let lines = match rest {
        [] => service_log::MAX_LINES,
        [count] => count.parse().context(USAGE)?,
        _ => bail!("{USAGE}"),
    };
    if ui { return service_log_events(service, lines); }
    let report = service_log::read(service, lines, None, None)?;
    print_log_report(&report, json)
}

fn print_log_report(report: &service_log::Report, json: bool) -> Result<()> {
    if json {
        println!("{}", serde_json::to_string(report)?);
    } else {
        let printable = report.stdout.replace(|c: char| c.is_control() && c != '\n' && c != '\t', " ");
        print!("{printable}");
    }
    Ok(())
}

fn system_log_error(error: &anyhow::Error) -> &'static str {
    match error.downcast_ref::<io::Error>().map(io::Error::kind) {
        Some(io::ErrorKind::PermissionDenied) => "permission",
        Some(io::ErrorKind::InvalidInput) => "invalid_filter",
        _ => "unavailable",
    }
}

#[cfg(target_os = "linux")]
enum LogFollow<'a> { System(&'a str), Service(&'a str) }

#[cfg(target_os = "linux")]
fn follow_log(target: LogFollow<'_>, json: bool, ui: bool) -> Result<()> {
    use service_log::FollowEvent;
    let mut out = io::stdout().lock();
    let mut emit = |event: FollowEvent<'_>| {
        match event {
            FollowEvent::Ready(source) => {
                if ui { writeln!(out,"READY")?; }
                else if json { writeln!(out,"{}",serde_json::json!({"event":"ready","source":source}))?; }
            }
            FollowEvent::Entry { source, text, truncated } => {
                if json {
                    writeln!(out,"{}",serde_json::json!({
                        "event":"entry","source":source,"message":text,"truncated":truncated
                    }))?;
                } else {
                    let mut end = if ui { text.len().min(1024) } else { text.len() };
                    while !text.is_char_boundary(end) { end -= 1; }
                    let printable = text[..end].replace(|c: char| c.is_control() ||
                        matches!(c, '\u{202a}'..='\u{202e}' | '\u{2066}'..='\u{2069}'), " ");
                    let tail = if truncated || end < text.len() { "…" } else { "" };
                    if ui { writeln!(out,"A\t{printable}{tail}")?; }
                    else { writeln!(out,"{printable}{tail}")?; }
                }
            }
        }
        out.flush()?;
        Ok(())
    };
    let result = match target {
        LogFollow::System(filter) => service_log::follow_system(filter, &mut emit),
        LogFollow::Service(id) if ui => service_log_name(id)
            .and_then(|service| service_log::follow_service(&service, &mut emit)),
        LogFollow::Service(name) => service_log::follow_service(name, &mut emit),
    };
    match result {
        Err(error) if error.downcast_ref::<io::Error>().is_some_and(|e| e.kind() == io::ErrorKind::BrokenPipe) => Ok(()),
        Err(error) if ui => {
            writeln!(out,"ERR\t{}",system_log_error(&error))?;
            out.flush()?;
            Ok(())
        }
        result => result,
    }
}

fn read_system_log(args: &[String]) -> Result<()> {
    const USAGE: &str = "用法  agenticos-monitor system-log [--filter 關鍵字] [行數] [--json]\n      agenticos-monitor system-log --follow [--filter 關鍵字] [--json]";
    if matches!(args,[flag] if flag == "--help" || flag == "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    let (rest, json, ui) = match args.split_last() {
        Some((flag, rest)) if flag == "--json" => (rest, true, false),
        Some((flag, rest)) if flag == "--ui-events" => (rest, false, true),
        _ => (args, false, false),
    };
    let (leading_follow, rest) = match rest {
        [flag, rest @ ..] if flag == "--follow" => (true, rest),
        _ => (false, rest),
    };
    let (filter, rest) = match rest {
        [flag, filter, rest @ ..] if flag == "--filter" => (filter.as_str(), rest),
        _ => ("", rest),
    };
    if leading_follow || matches!(rest,[flag] if flag == "--follow") {
        ensure!(!leading_follow || rest.is_empty(), "{USAGE}");
        #[cfg(target_os = "linux")]
        return follow_log(LogFollow::System(filter),json,ui);
        #[cfg(not(target_os = "linux"))]
        bail!("即時系統日誌需要 Linux");
    }
    let lines = match rest {
        [] => service_log::MAX_LINES,
        [lines] => lines.parse().context(USAGE)?,
        _ => bail!("{USAGE}"),
    };
    let result = service_log::system(filter, lines, None, None);
    if ui {
        match result {
            Ok(report) => write_log_events(io::stdout().lock(), &report.stdout, report.scan_limited)?,
            Err(error) => {
                println!("ERR\t{}",system_log_error(&error));
            }
        }
        Ok(())
    } else {
        print_log_report(&result?, json)
    }
}

fn resolve_host(args: &[String]) -> Result<()> {
    use agenticos::network::host_lookup::{LookupError, lookup};
    let (hostname, mode) = match args {
        [hostname] if !hostname.starts_with("--") => (hostname, ""),
        [hostname, mode] if matches!(mode.as_str(), "--json" | "--ui-events") => {
            (hostname, mode.as_str())
        }
        _ => bail!("用法：agenticos-monitor resolve-host 主機名稱 [--json]"),
    };
    let result = lookup(hostname, None, None);
    if mode == "--ui-events" {
        let mut out = io::stdout().lock();
        match result {
            Ok(report) => {
                for address in report.addresses.iter().take(64) {
                    writeln!(out, "ADDR\t{address}")?;
                }
                writeln!(out, "END\t{}", u8::from(report.addresses.len() > 64))?;
            }
            Err(error) => {
                let code = match error.downcast_ref::<LookupError>() {
                    Some(LookupError::InvalidHost) => "invalid",
                    Some(LookupError::NoAddresses) => "empty",
                    None => "failed",
                };
                writeln!(out, "ERR\t{code}")?;
            }
        }
        return Ok(());
    }
    let report = result?;
    if mode == "--json" {
        println!("{}", serde_json::to_string(&report)?);
    } else {
        print!("{}", report.text());
    }
    Ok(())
}

#[cfg(target_os = "linux")]
fn ping_host(args: &[String]) -> Result<()> {
    use agenticos::{network::host_lookup::LookupError, network::network_ping::{Event, run}};
    let (host, mode) = match args {
        [host] if !host.starts_with("--") => (host, ""),
        [host, mode] if matches!(mode.as_str(), "--json" | "--ui-events") => (host, mode.as_str()),
        _ => bail!("用法  agenticos-monitor ping HOST [--json]"),
    };
    let mut out = io::stdout().lock();
    let report = run(host, None, None, |event| {
        if mode == "--json" { return Ok(()); }
        match event {
            Event::Address(addr) if mode == "--ui-events" => writeln!(out, "TARGET\t{addr}")?,
            Event::Probe(probe) if mode == "--ui-events" => {
                writeln!(out, "PING\t{}", probe.milliseconds().as_deref().unwrap_or("-"))?;
            }
            Event::Address(addr) => writeln!(out, "Ping {addr}")?,
            Event::Probe(probe) => {
                if let Some(ms) = probe.milliseconds() {
                    writeln!(out, "{ms} ms")?;
                } else {
                    writeln!(out, "未回覆")?;
                }
            }
        }
        out.flush()?;
        Ok(())
    });
    match (mode, report) {
        ("--ui-events", Ok(_)) => writeln!(out, "END\t0")?,
        ("--ui-events", Err(error)) => {
            let code = match error.downcast_ref::<LookupError>() {
                Some(LookupError::InvalidHost) => "invalid",
                Some(LookupError::NoAddresses) => "empty",
                None => "failed",
            };
            writeln!(out, "ERR\t{code}")?;
        }
        ("--json", report) => writeln!(out, "{}", serde_json::to_string(&report?)?)?,
        (_, report) => {
            let report = report?;
            writeln!(out, "已傳送 {} 份，收到 {} 份回覆", report.sent, report.received)?;
        }
    }
    Ok(())
}

#[cfg(target_os = "linux")]
fn tcp_connect(args: &[String]) -> Result<()> {
    use agenticos::{network::host_lookup::LookupError, network::network_tcp::{InvalidEndpoint, run}};
    const USAGE: &str = "用法  agenticos-monitor tcp-connect HOST:PORT | '[IPv6]:PORT' [--json]";
    let (endpoint, mode) = match args {
        [option] if option == "--help" || option == "-h" => { println!("{USAGE}"); return Ok(()); }
        [endpoint] => (endpoint, ""),
        [endpoint, mode] if matches!(mode.as_str(), "--json" | "--ui-events") => (endpoint, mode.as_str()),
        _ => bail!("{USAGE}"),
    };
    let mut out = io::stdout().lock();
    let report = run(endpoint, None, None, |attempt| {
        if mode == "--json" {
            return Ok(());
        }
        let source = attempt.source.map(|address| address.to_string());
        let time = attempt.milliseconds();
        if mode == "--ui-events" {
            writeln!(out, "TCP\t{}\t{}\t{time}\t{}", attempt.address, attempt.state.key(),
                     source.as_deref().unwrap_or("-"))?;
        } else {
            let result = attempt.state.label();
            write!(out, "{}\t{result}\t{time} ms", attempt.address)?;
            if let Some(source) = source {
                write!(out, "\t來源 {source}")?;
            }
            writeln!(out)?;
        }
        out.flush()?;
        Ok(())
    });
    match (mode, report) {
        ("--ui-events", Ok(report)) => writeln!(out, "END\t{}", u8::from(report.incomplete))?,
        ("--ui-events", Err(error)) => {
            let code = if error.is::<InvalidEndpoint>() {
                "invalid"
            } else if matches!(error.downcast_ref::<LookupError>(), Some(LookupError::NoAddresses)) {
                "empty"
            } else {
                "failed"
            };
            writeln!(out, "ERR\t{code}")?;
        }
        ("--json", report) => writeln!(out, "{}", serde_json::to_string(&report?)?)?,
        (_, report) => {
            let report = report?;
            if report.incomplete {
                writeln!(out, "已測試 {} 個位址，尚有 {} 個位址未測試。",
                         report.attempts.len(), report.resolved_addresses - report.attempts.len())?;
            }
        }
    }
    Ok(())
}

#[cfg(target_os = "linux")]
fn tls_check(args: &[String]) -> Result<()> {
    use agenticos::{network::host_lookup::LookupError, network::network_tcp::InvalidEndpoint, network::network_tls::run};
    const USAGE: &str = "用法  agenticos-monitor tls-check HOST[:PORT] [--json]\nIPv6 請加方括號，預設連接埠 443。";
    let (target, mode) = match args {
        [option] if option == "--help" || option == "-h" => {
            println!("{USAGE}");
            return Ok(());
        }
        [target] => (target, ""),
        [target, mode] if matches!(mode.as_str(), "--json" | "--ui-events") => (target, mode.as_str()),
        _ => bail!("{USAGE}"),
    };
    let mut out = io::stdout().lock();
    let report = match run(target, None, None) {
        Ok(report) => report,
        Err(error) if mode == "--ui-events" => {
            let code = if error.is::<InvalidEndpoint>() {
                "invalid"
            } else if matches!(error.downcast_ref::<LookupError>(), Some(LookupError::NoAddresses)) {
                "empty"
            } else {
                "failed"
            };
            writeln!(out, "ERR\t{code}")?;
            return Ok(());
        }
        Err(error) => return Err(error),
    };
    if mode == "--json" {
        writeln!(out, "{}", serde_json::to_string(&report)?)?;
        return Ok(());
    }
    let events = mode == "--ui-events";
    if events {
        writeln!(out, "TLS\tstate\t{}", report.state.key())?;
    } else {
        writeln!(out, "{}", report.state.label())?;
    }
    let mut field = |key: &str, label: &str, value: &str| -> io::Result<()> {
        if events { writeln!(out, "TLS\t{key}\t{value}") }
        else { writeln!(out, "{label}\t{value}") }
    };
    if let Some(last) = report.tcp.attempts.last() {
        field("address", "實際目標位址", &last.address.to_string())?;
        if !report.tcp.connected {
            field("transport", "TCP 結果", if events { last.state.key() } else { last.state.label() })?;
        }
    }
    if let Some(protocol) = report.protocol {
        field("protocol", "TLS 版本", protocol)?;
    }
    if let Some(cipher) = report.cipher.as_deref() {
        field("cipher", "密碼套件", cipher)?;
    }
    if let Some(alpn) = report.alpn.as_deref() {
        field("alpn", "ALPN", alpn)?;
    }
    if let Some(cert) = report.leaf_certificate.as_ref() {
        if let Some(before) = cert.not_before.as_deref() {
            field("not_before", "憑證生效時間", before)?;
        }
        if let Some(after) = cert.not_after.as_deref() {
            field("not_after", "憑證到期時間", after)?;
        }
        field("sha256", "憑證 SHA-256", &cert.sha256)?;
    }
    if events {
        writeln!(out, "END\t{}", u8::from(report.tcp.incomplete))?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
fn route_get(args: &[String]) -> Result<()> {
    use agenticos::monitor::route::{RouteError, lookup};
    const USAGE: &str = "用法  agenticos-monitor route-get IPv4|IPv6 [--json]";
    let (address, mode) = match args {
        [option] if option == "--help" || option == "-h" => {
            println!("{USAGE}");
            return Ok(());
        }
        [address] if !address.starts_with("--") => (address, ""),
        [address, mode] if matches!(mode.as_str(), "--json" | "--ui-events") => {
            (address, mode.as_str())
        }
        _ => bail!("{USAGE}"),
    };
    let result = lookup(address, None, None);
    if mode == "--ui-events" {
        let mut out = io::stdout().lock();
        match result {
            Ok(report) => {
                let route = report.route;
                writeln!(out, "TARGET\t{}", route.destination)?;
                let fields = [
                    ("interface", route.interface),
                    ("source", route.source.map(|ip| ip.to_string()).unwrap_or_default()),
                    ("gateway", route.gateway.map(|ip| ip.to_string()).unwrap_or_default()),
                    ("table", route.table.unwrap_or_default()),
                    ("metric", route.metric.map(|metric| metric.to_string()).unwrap_or_default()),
                ];
                for (name, value) in fields {
                    writeln!(out, "ROUTE\t{name}\t{value}")?;
                }
                writeln!(out, "END\t0")?;
            }
            Err(error) => {
                let code = match error.downcast_ref::<RouteError>() {
                    Some(RouteError::InvalidDestination) => "invalid",
                    Some(RouteError::NoRoute) => "no_route",
                    None => "failed",
                };
                writeln!(out, "ERR\t{code}")?;
            }
        }
        return Ok(());
    }
    let report = result?;
    if mode == "--json" {
        println!("{}", serde_json::to_string(&report.route)?);
    } else {
        print!("{}", report.stdout);
    }
    Ok(())
}

#[cfg(target_os = "linux")]
fn route_table(args: &[String]) -> Result<()> {
    use agenticos::monitor::route::{TableFormat, write_table};
    const USAGE: &str = "用法  agenticos-monitor routes ipv4|ipv6 [--json]";
    let (family, format) = match args {
        [flag] if flag == "--help" || flag == "-h" => {
            println!("{USAGE}");
            return Ok(());
        }
        [family] => (family, TableFormat::Text),
        [family, flag] if flag == "--json" => (family, TableFormat::Json),
        [family, flag] if flag == "--ui-events" => (family, TableFormat::UiEvents),
        _ => bail!("{USAGE}"),
    };
    let mut out = io::stdout().lock();
    match write_table(family, format, &mut out) {
        Err(_) if args.last().is_some_and(|arg| arg == "--ui-events") => {
            writeln!(out, "ERR\tfailed")?;
            Ok(())
        }
        result => result,
    }
}

#[cfg(target_os = "linux")]
fn trace_host(args: &[String]) -> Result<()> {
    use agenticos::{network::host_lookup::LookupError, network::network_trace::{Event, run}};
    const USAGE: &str = "用法  agenticos-monitor trace-route HOST [--json]";
    let (host, mode) = match args {
        [option] if option == "--help" || option == "-h" => { println!("{USAGE}"); return Ok(()); }
        [host] if !host.starts_with("--") => (host, ""),
        [host, mode] if matches!(mode.as_str(), "--json" | "--ui-events") => (host, mode.as_str()),
        _ => bail!("{USAGE}"),
    };
    let mut out = io::stdout().lock();
    let report = run(host,None,None,|event| {
        if mode == "--json" { return Ok(()); }
        match event {
            Event::Target(address) if mode == "--ui-events" => writeln!(out,"TARGET\t{address}")?,
            Event::Target(address) => writeln!(out,"追蹤至 {address}")?,
            Event::Progress(_) if mode != "--ui-events" => return Ok(()),
            Event::Hop(hop) | Event::Progress(hop) => {
                let address = hop.address.as_deref().unwrap_or("-");
                let latency = hop.milliseconds();
                let note = hop.annotation.as_deref().unwrap_or("-");
                if mode == "--ui-events" {
                    writeln!(out,"HOP\t{}\t{address}\t{}\t{note}",hop.number,latency.as_deref().unwrap_or("-"))?;
                } else if let Some(latency) = latency {
                    write!(out,"{:>2}  {address}\t{latency} ms",hop.number)?;
                    if let Some(note) = hop.annotation.as_deref() { write!(out,"  {note}")?; }
                    writeln!(out)?;
                } else {
                    writeln!(out,"{:>2}  未回覆",hop.number)?;
                }
            }
        }
        out.flush()?;
        Ok(())
    });
    match (mode,report) {
        ("--ui-events",Ok(report)) => writeln!(out,"END\t{}",u8::from(report.reached_destination))?,
        ("--ui-events",Err(error)) => {
            let code = match error.downcast_ref::<LookupError>() {
                Some(LookupError::InvalidHost) => "invalid",
                Some(LookupError::NoAddresses) => "empty",
                None => "failed",
            };
            writeln!(out,"ERR\t{code}")?;
        }
        ("--json",report) => writeln!(out,"{}",serde_json::to_string(&report?)?)?,
        (_,report) => writeln!(out,"{}",if report?.reached_destination {
            "已到達目的位址"
        } else {
            "未確認到達目的位址"
        })?,
    }
    Ok(())
}

fn main_result() -> Result<()> {
    #[cfg(target_os = "linux")]
    {
        let mut args = env::args_os().skip(1);
        let op = args.next();
        let command = op.as_deref().and_then(std::ffi::OsStr::to_str);
        if command == Some("listener") {
            let args: Vec<_> = env::args().skip(2).collect();
            return listener::run(&args);
        }
        if command == Some("disk-usage") {
            return disk_usage::run(args);
        }
        if command == Some("disk-footprint") {
            let mut options = vec!["--footprint".to_owned()];
            options.extend(env::args().skip(2));
            return agenticos::data::reports::cli("--storage-report", &options);
        }
        if command == Some("disk-duplicates") {
            return disk_duplicates::run(args);
        }
        if matches!(command, Some("file-users" | "volume-users")) {
            return file_users::run(args, command == Some("volume-users"));
        }
        if command == Some("network-location") {
            return network_location::run(args);
        }
        if command == Some("audio-devices") {
            let args = args
                .map(|arg| arg.into_string().map_err(|_| anyhow::anyhow!("音訊參數不是有效的 UTF-8")))
                .collect::<Result<Vec<_>>>()?;
            return agenticos::device::audio_devices::command(&args);
        }
        if command == Some("mount-volume") {
            let usage = external_volumes::MOUNT_USAGE;
            let path = args
                .next()
                .and_then(|s| s.into_string().ok())
                .context(usage)?;
            let token = args
                .next()
                .and_then(|s| s.into_string().ok())
                .context(usage)?;
            let (mut ui, mut read_only) = (false, false);
            for flag in args {
                match flag.to_str() {
                    Some("--ui") if !ui => ui = true,
                    Some("--read-only") if !read_only => read_only = true,
                    _ => bail!("{usage}"),
                }
            }
            return external_volumes::print_mount(&path, &token, ui, read_only);
        }
        if let Some(name @ ("mount-path" | "unmount-volume")) = command {
            let usage = if name == "mount-path" {
                "用法：agenticos-monitor mount-path 掛載ID [--ui [預期掛載路徑]]"
            } else {
                "用法：agenticos-monitor unmount-volume 掛載ID 絕對路徑"
            };
            let id = args
                .next()
                .and_then(|arg| arg.to_str()?.parse::<u64>().ok())
                .filter(|&id| id > 0)
                .context(usage)?;
            if name == "unmount-volume" {
                let path = args.next().context(usage)?;
                let path = Path::new(&path);
                let flag = args.next();
                let ui = flag.as_deref() == Some(std::ffi::OsStr::new("--ui"));
                ensure!(
                    path.is_absolute() && (flag.is_none() || ui) && args.next().is_none(),
                    usage
                );
                return system_io::print_volume_unmount(id, path, ui);
            }
            let flag = args.next();
            let ui = flag.as_deref() == Some(std::ffi::OsStr::new("--ui"));
            let expected = args.next();
            let expected = expected.as_deref().map(Path::new);
            ensure!(
                (flag.is_none() || ui)
                    && expected.is_none_or(Path::is_absolute)
                    && args.next().is_none(),
                usage
            );
            return system_io::print_mount_path(id, ui, expected);
        }
        if let Some(name @ ("filesystem-capacity" | "mount-policy")) = command {
            let usage = if name == "mount-policy" {
                "用法：agenticos-monitor mount-policy 絕對路徑 [--json]"
            } else {
                "用法：agenticos-monitor filesystem-capacity 絕對路徑 [--json]"
            };
            let path = args.next().context(usage)?;
            let flag = args.next();
            let json = flag.as_deref() == Some(std::ffi::OsStr::new("--json"));
            let path = Path::new(&path);
            ensure!(
                path.is_absolute() && (flag.is_none() || json) && args.next().is_none(),
                usage
            );
            return if name == "mount-policy" {
                mount_policy::print(path, json)
            } else {
                system_io::print_filesystem_capacity(path, json)
            };
        }
    }
    let args: Vec<_> = env::args().skip(1).collect();
    let op = args.first().map(String::as_str).unwrap_or("read");
    #[cfg(target_os = "linux")]
    if op == "scheduled-tasks" {
        return scheduled_tasks::print(&args[1..]);
    }
    if op == "services" {
        return list_services(&args[1..]);
    }
    if op == "service-dependencies" {
        return service_dependencies(&args[1..]);
    }
    if op == "service-log" {
        return read_service_log(&args[1..]);
    }
    if op == "system-log" {
        return read_system_log(&args[1..]);
    }
    if op == "resolve-host" {
        return resolve_host(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "ping" {
        return ping_host(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "trace-route" {
        return trace_host(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "tcp-connect" {
        return tcp_connect(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "tls-check" {
        return tls_check(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "route-get" {
        return route_get(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "routes" {
        return route_table(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "service-control" {
        let (action, target, by_id) = match &args[1..] {
            [action, name] => (action, name, false),
            [action, id, flag] if flag == "--id" => (action, id, true),
            _ => bail!("用法：agenticos-monitor service-control start|stop|restart|enable|disable 服務名稱"),
        };
        return services::control(action, target, by_id);
    }
    #[cfg(target_os = "linux")]
    if op == "external-volumes" {
        let json = args.get(1).is_some_and(|s| s == "--json");
        ensure!(
            args.len() == 1 + usize::from(json),
            "用法：agenticos-monitor external-volumes [--json]"
        );
        return external_volumes::print_list(json);
    }
    #[cfg(target_os = "linux")]
    if op == "volumes" {
        let json = args.get(1).is_some_and(|s| s == "--json");
        let external = args.get(1).is_some_and(|s| s == "--ui-external");
        let ui = external || args.get(1).is_some_and(|s| s == "--ui");
        ensure!(
            args.len() == 1 + usize::from(ui || json),
            "用法：agenticos-monitor volumes [--json]"
        );
        return system_io::print_volumes(ui, json, external);
    }
    #[cfg(target_os = "linux")]
    if op == "disk-latency" {
        let json = args.get(2).is_some_and(|s| s == "--json");
        ensure!(
            args.len() == 2 + usize::from(json),
            "用法：agenticos-monitor disk-latency 裝置名稱或主:次編號 [--json]"
        );
        return disk_latency::print(&args[1], json);
    }
    #[cfg(target_os = "linux")]
    if op == "storage-health" {
        return storage_health::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "block-devices" {
        return block_devices::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "block-layout" {
        return block_devices::print_layout(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "thermal-status" {
        return thermal_status::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "gpu-status" {
        return gpu_view::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "wifi-diagnostics" {
        return wifi_diagnostics::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "network-link" {
        return network_link::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "connections" {
        return connection_view::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "neighbors" {
        return neighbor_view::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "accounts" {
        return accounts_view::print(&args[1..]);
    }
    if op == "sensors" {
        ensure!(
            args.len() == 1 || (args.len() == 2 && args[1] == "--json"),
            "用法：agenticos-monitor sensors [--json]"
        );
        let rows = Sampler::default().sensors();
        if args.len() == 2 {
            println!("{}", serde_json::to_string(&rows)?);
        } else {
            println!("METRIC\tSENSOR\tVALUE\tUNIT");
            if rows.is_empty() {
                println!("目前沒有可讀取的裝置溫度、時脈或 GPU 使用率");
            }
            for row in rows {
                println!(
                    "{}\t{}\t{}\t{}",
                    row.key,
                    clean(&row.label),
                    row.value,
                    row.unit
                );
            }
        }
        return Ok(());
    }
    #[cfg(target_os = "linux")]
    if op == "process-resources" {
        return process_resources::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "process-locations" {
        return process_resources::print_locations(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "file-descriptor" {
        return process_resources::print_descriptor(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "process-limits" {
        return process_resources::print_limits(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "process-sockets" {
        let json = args.last().is_some_and(|s| s == "--json");
        let fields = &args[1..args.len() - usize::from(json)];
        ensure!(
            (1..=2).contains(&fields.len()) && fields.iter().all(|s| !s.starts_with('-')),
            "用法：agenticos-monitor process-sockets PID [CURSOR] [--json]"
        );
        let cursor = fields.get(1).map_or("0", String::as_str);
        let page = monitor::sockets::read_page(&fields[0], cursor, &|| Ok(()))?;
        if json {
            println!("{}", serde_json::to_string(&page)?);
        } else {
            println!("PID {}，啟動計數 {}", page.pid, page.start_ticks);
            println!("FD\tINODE\t協定\t狀態\t本機端點／路徑\t遠端端點\t接收佇列\t傳送佇列");
            for entry in page.entries {
                let Some(details) = entry.details else {
                    println!("{}\t{}\t未解析", entry.fd, entry.inode);
                    continue;
                };
                let state = match details.socket_type {
                    Some(kind) => format!("{kind} {}", details.state),
                    None => details.state.into(),
                };
                let local = details
                    .local
                    .map(|a| a.to_string())
                    .or(details.path)
                    .unwrap_or_else(|| "—".into());
                let remote = details.remote.map_or_else(|| "—".into(), |a| a.to_string());
                let rx = details
                    .rx_queue
                    .map_or_else(|| "—".into(), |n| n.to_string());
                let tx = details
                    .tx_queue
                    .map_or_else(|| "—".into(), |n| n.to_string());
                println!(
                    "{}\t{}\t{}\t{state}\t{}\t{remote}\t{rx}\t{tx}",
                    entry.fd,
                    entry.inode,
                    details.protocol,
                    local.escape_debug()
                );
            }
            println!(
                "已檢查 {} 個描述元，已變更 {}，權限不足 {}",
                page.scanned_fds, page.changed_fds, page.denied_fds
            );
            if !page.unavailable_tables.is_empty() {
                println!("無法讀取的核心表格  {}", page.unavailable_tables.join(", "));
            }
            if !page.limited_tables.is_empty() {
                println!("已達查詢上限的核心表格  {}", page.limited_tables.join(", "));
            }
            if let Some(cursor) = page.next_cursor {
                println!(
                    "下一頁  agenticos-monitor process-sockets {} {cursor}",
                    page.pid
                );
            }
        }
        return Ok(());
    }
    #[cfg(target_os = "linux")]
    if matches!(op, "open-files" | "deleted-files" | "threads") {
        let json = args.last().is_some_and(|s| s == "--json");
        let fields = &args[1..args.len() - usize::from(json)];
        ensure!(
            (1..=2).contains(&fields.len()) && fields.iter().all(|s| !s.starts_with('-')),
            "用法：agenticos-monitor {op} PID [CURSOR] [--json]"
        );
        let cursor = fields.get(1).map_or("0", String::as_str);
        let (pid, next_cursor) = if op == "threads" {
            let page = monitor::threads::read_page(&fields[0], cursor)?;
            if json {
                println!("{}", serde_json::to_string(&page)?);
            } else {
                let usage = if cursor == "live" { "CPU%\t" } else { "" };
                println!("TID\t狀態\t{usage}使用者CPU秒\t核心CPU秒\t最後CPU\t等待位置\t名稱");
                for entry in page.entries {
                    let cpu = entry.last_cpu.map_or_else(|| "—".into(), |n| n.to_string());
                    let wait = entry.wait_channel.as_deref().unwrap_or("—").escape_debug();
                    let usage = entry.cpu_percent.map(|n| format!("{n:.2}\t")).unwrap_or_default();
                    println!(
                        "{}\t{}\t{usage}{:.3}\t{:.3}\t{cpu}\t{wait}\t{}",
                        entry.tid,
                        entry.state,
                        entry.user_seconds,
                        entry.system_seconds,
                        entry.name.escape_debug()
                    );
                }
            }
            (page.pid, page.next_cursor)
        } else if op == "deleted-files" {
            let page = monitor::unlinked_files::read_page(&fields[0], cursor)?;
            if json {
                println!("{}", serde_json::to_string(&page)?);
            } else {
                println!("FD\t裝置\tINODE\t檔案大小（B）\t配置空間（B）\t目標");
                for row in page.entries {
                    let allocated = row
                        .allocated_bytes
                        .map_or_else(|| "—".into(), |n| n.to_string());
                    let target = row.target.as_deref().unwrap_or("—").escape_debug();
                    let end = if row.truncated { "…" } else { "" };
                    println!(
                        "{}\t{}\t{}\t{}\t{allocated}\t{target}{end}",
                        row.fd, row.device, row.inode, row.size_bytes
                    );
                }
                println!(
                    "已檢查 {} 個描述元，已消失 {}，權限不足 {}",
                    page.scanned_fds, page.vanished_fds, page.denied_fds
                );
            }
            (page.pid, page.next_cursor)
        } else {
            let page = monitor::descriptors::read_page(&fields[0], cursor)?;
            if json {
                println!("{}", serde_json::to_string(&page)?);
            } else {
                println!("FD\t目標");
                for entry in page.entries {
                    let omitted = if entry.truncated {
                        "（目標已截短）"
                    } else {
                        ""
                    };
                    println!("{}\t{}{omitted}", entry.fd, entry.target.escape_debug());
                }
            }
            (page.pid, page.next_cursor)
        };
        if !json {
            match next_cursor {
                Some(cursor) => println!("下一頁  agenticos-monitor {op} {pid} {cursor}"),
                None => println!("最後一頁"),
            }
        }
        return Ok(());
    }
    #[cfg(target_os = "linux")]
    if op == "process-tree-memory" {
        return process_tree::memory::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "process-tree" {
        return process_tree::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "process-gpu" {
        let json = args.last().is_some_and(|arg| arg == "--json");
        let fields = &args[1..args.len() - usize::from(json)];
        let sample = fields.last().is_some_and(|arg| arg == "--sample");
        let (pid, cursor) = match &fields[..fields.len() - usize::from(sample)] {
            [pid] => (pid.as_str(), "0"),
            [pid, cursor] => (pid.as_str(), cursor.as_str()),
            _ => bail!("用法：agenticos-monitor process-gpu PID [CURSOR] [--sample] [--json]"),
        };
        let report = monitor::process_gpu::read(pid, cursor, sample)?;
        if json {
            println!("{}", serde_json::to_string(&report)?);
        } else {
            monitor::process_gpu::print_table(&report);
            if let Some(cursor) = report.next_cursor {
                let flag = if sample { " --sample" } else { "" };
                println!("下一頁  agenticos-monitor process-gpu {pid} {cursor}{flag}");
            }
        }
        return Ok(());
    }
    #[cfg(target_os = "linux")]
    if op == "io-cgroup" {
        return io_cgroup::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "cgroup-pressure" {
        return cgroup_pressure::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "memory-cgroup" {
        return memory_cgroup::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "top-io" {
        return process_io::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if matches!(
        op,
        "kvm" | "cpu-cgroup" | "memory-reclaim"
    ) {
        let json = args.get(1).is_some_and(|s| s == "--json");
        ensure!(
            args.len() == 1 + usize::from(json),
            "用法：agenticos-monitor {op} [--json]"
        );
        return match op {
            "cpu-cgroup" => cpu_cgroup::print(json),
            "memory-reclaim" => memory_reclaim::print(json),
            _ => kvm::print(json),
        };
    }
    #[cfg(target_os = "linux")]
    if op == "cgroups" {
        return process_resources::print_cgroups(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "namespaces" {
        let json = args.last().is_some_and(|s| s == "--json");
        ensure!(
            args.len() == 2 + usize::from(json),
            "用法：agenticos-monitor namespaces PID [--json]"
        );
        let report = monitor::namespaces::read(&args[1])?;
        if json {
            println!("{}", serde_json::to_string(&report)?);
        } else {
            println!("PID {}，啟動計數 {}", report.pid, report.start_ticks);
            println!("命名空間\t編號");
            for ns in report.namespaces {
                let id = ns.inode.map_or_else(
                    || match ns.unavailable {
                        Some("permission_denied") => "權限不足".into(),
                        _ => "系統未提供".into(),
                    },
                    |n| n.to_string(),
                );
                println!("{}\t{id}", ns.name.escape_debug());
            }
        }
        return Ok(());
    }
    #[cfg(target_os = "linux")]
    if op == "scheduling" {
        let json = args.last().is_some_and(|s| s == "--json");
        let fields = &args[1..args.len()-usize::from(json)];
        ensure!(
            (1..=2).contains(&fields.len()),
            "用法：agenticos-monitor scheduling PID或TID [START_TICKS] [--json]"
        );
        let expected = fields.get(1).map(|ticks| ticks.parse::<u64>()).transpose()?;
        return scheduling::print(&fields[0], expected, json);
    }
    #[cfg(target_os = "linux")]
    if op == "process-signal" {
        return process_signal::run(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "process-identity" {
        let json = args.last().is_some_and(|s| s == "--json");
        ensure!(
            args.len() == 2 + usize::from(json),
            "用法：agenticos-monitor process-identity PID [--json]"
        );
        let report = monitor::process_identity::read(&args[1])?;
        if json {
            println!("{}", serde_json::to_string(&report)?);
        } else {
            println!("PID {}，啟動計數 {}", report.pid, report.start_ticks);
            println!("身分類別\t實際\t有效\t保存\t檔案系統");
            for (name, ids) in [("UID", report.uid), ("GID", report.gid)] {
                if let Some(ids) = ids {
                    println!(
                        "{name}\t{}\t{}\t{}\t{}",
                        ids.real, ids.effective, ids.saved, ids.filesystem
                    );
                }
            }
            let groups = match report.supplementary_groups {
                Some(groups) if groups.is_empty() => "無".into(),
                Some(groups) => groups
                    .iter()
                    .map(u32::to_string)
                    .collect::<Vec<_>>()
                    .join(", "),
                None => "系統未提供".into(),
            };
            println!("補充群組\t{groups}");
            let caps = report.capabilities;
            for (name, mask) in [
                ("可繼承能力", caps.inheritable),
                ("許可能力", caps.permitted),
                ("有效能力", caps.effective),
                ("能力上限", caps.bounding),
                ("環境能力", caps.ambient),
            ] {
                println!("{name}\t{}", mask.as_deref().unwrap_or("系統未提供"));
            }
            let restrictions = match report.no_new_privs {
                Some(true) => "開啟",
                Some(false) => "關閉",
                None => "系統未提供",
            };
            println!("禁止取得新權限（NoNewPrivs）\t{restrictions}");
            let seccomp = match report.seccomp_mode {
                Some(0) => "停用（0）".into(),
                Some(1) => "嚴格（1）".into(),
                Some(2) => "過濾器（2）".into(),
                Some(n) => n.to_string(),
                None => "系統未提供".into(),
            };
            println!("Seccomp 模式\t{seccomp}");
            println!(
                "Seccomp 過濾器數\t{}",
                report
                    .seccomp_filters
                    .map_or_else(|| "系統未提供".into(), |n| n.to_string())
            );
        }
        return Ok(());
    }
    #[cfg(target_os = "linux")]
    if op == "process-memory" {
        return process_resources::print_memory(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "process-maps" {
        return process_resources::print_maps(&args[1..]);
    }
    if op == "process" {
        let json = args.get(2).is_some_and(|s| s == "--json");
        ensure!(
            args.len() == 2 + usize::from(json),
            "用法：agenticos-monitor process PID [--json]"
        );
        return activity::print_process(&args[1], json);
    }
    if op == "net-rates" {
        let json = args.get(1).is_some_and(|s| s == "--json");
        ensure!(args.len() == 1 + usize::from(json), "用法：agenticos-monitor net-rates [--json]");
        return system_io::print_net_rates(json);
    }
    if op == "net-counters" {
        let json = args.get(1).is_some_and(|s| s == "--json");
        ensure!(
            args.len() == 1 + usize::from(json),
            "用法：agenticos-monitor net-counters [--json]"
        );
        return system_io::print_net_counters(json);
    }
    #[cfg(target_os = "linux")]
    if op == "dns-config" {
        let json = args.get(1).is_some_and(|s| s == "--json");
        let events = args.get(1).is_some_and(|s| s == "--ui-events");
        ensure!(
            args.len() == 1 + usize::from(json || events),
            "用法：agenticos-monitor dns-config [--json]"
        );
        let config = monitor::dns::read()?;
        if events {
            config.write_ui_events(&mut std::io::stdout().lock())?;
        } else if json {
            println!("{}", serde_json::to_string(&config)?);
        } else {
            println!("DNS 設定（/etc/resolv.conf）");
            if !config.file_present {
                println!("找不到設定檔");
            } else if config.nameservers.is_empty() {
                println!("設定檔沒有有效的 DNS 伺服器");
            }
            for server in &config.nameservers {
                let local = if server.loopback { "（本機）" } else { "" };
                println!("DNS 伺服器\t{}{local}", server.address);
            }
            if !config.search_domains.is_empty() {
                println!("搜尋網域\t{}", config.search_domains.join(" "));
            }
            if !config.options.is_empty() {
                println!("設定選項\t{}", config.options.join(" "));
            }
            if config.invalid_nameserver_lines != 0 {
                println!("無法解讀的伺服器設定\t{}", config.invalid_nameserver_lines);
            }
        }
        return Ok(());
    }
    #[cfg(target_os = "linux")]
    if op == "tcp-activity" {
        let json = args.get(1).is_some_and(|s| s == "--json");
        ensure!(
            args.len() == 1 + usize::from(json),
            "用法：agenticos-monitor tcp-activity [--json]"
        );
        return tcp_activity::print(json);
    }
    #[cfg(target_os = "linux")]
    if op == "udp-activity" {
        let json = args.get(1).is_some_and(|s| s == "--json");
        ensure!(
            args.len() == 1 + usize::from(json),
            "用法：agenticos-monitor udp-activity [--json]"
        );
        return udp_activity::print(json);
    }
    #[cfg(target_os = "linux")]
    if op == "net-rx" {
        return softnet::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "cpu-activity" {
        return cpu_activity::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "irq-load" {
        return irq_load::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "kernel-log" {
        let json = args.last().is_some_and(|s| s == "--json");
        let ui = args.last().is_some_and(|s| s == "--ui-events");
        let fields = &args[1..args.len() - usize::from(json || ui)];
        ensure!(
            fields.len() <= 3,
            "用法：agenticos-monitor kernel-log [關鍵字] [all|warning|error] [筆數] [--json]"
        );
        let report = monitor::kernel_log::read(
            fields.first().map_or("", String::as_str),
            fields.get(1).map_or("warning", String::as_str),
            fields.get(2).map_or("30", String::as_str),
        );
        if ui {
            return kernel_log_events(report);
        }
        let report = report?;
        if json {
            println!("{}", serde_json::to_string(&report)?);
        } else if report.entries.is_empty() {
            println!("這次擷取的核心日誌中沒有符合條件的訊息");
        } else {
            println!("開機後秒數\t等級\t訊息");
            for entry in report.entries {
                println!("{}", kernel_log_line(&entry));
            }
            if report.more_matches {
                println!("這次擷取的日誌中還有較早的符合項目");
            }
        }
        return Ok(());
    }
    #[cfg(target_os = "linux")]
    if op == "memory-status" {
        let json = match &args[1..] {
            [] => false,
            [flag] if flag == "--json" => true,
            _ => bail!("用法  agenticos-monitor memory-status [--json]"),
        };
        let status = monitor::memory::read()?;
        if json {
            println!("{}", serde_json::to_string(&status)?);
            return Ok(());
        }
        return display(&status.metrics(), "");
    }
    #[cfg(target_os = "linux")]
    if op == "swap-status" {
        return swap_status::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "rfkill" {
        let json = args.get(1).is_some_and(|s| s == "--json");
        ensure!(
            args.len() == 1 + usize::from(json),
            "用法：agenticos-monitor rfkill [--json]"
        );
        let radios = monitor::local::radio_blocks()?;
        if json {
            println!("{}", serde_json::to_string(&radios)?);
        } else {
            println!("ID\tTYPE\tNAME\tSOFT_BLOCKED\tHARD_BLOCKED");
            let flag = |blocked| match blocked {
                Some(true) => "yes",
                Some(false) => "no",
                None => "unknown",
            };
            for radio in radios {
                println!(
                    "{}\t{}\t{}\t{}\t{}",
                    radio.id,
                    clean(radio.kind.as_deref().unwrap_or("unknown")),
                    clean(radio.name.as_deref().unwrap_or("unknown")),
                    flag(radio.soft_blocked),
                    flag(radio.hard_blocked)
                );
            }
        }
        return Ok(());
    }
    #[cfg(target_os = "linux")]
    if op == "file-handles" {
        let json = args.get(1).is_some_and(|s| s == "--json");
        ensure!(
            args.len() == 1 + usize::from(json),
            "用法：agenticos-monitor file-handles [--json]"
        );
        let handles = monitor::local::system_file_handles()?;
        if json {
            println!("{}", serde_json::to_string(&handles)?);
        } else {
            println!(
                "ALLOCATED\tUNUSED\tIN_USE\tMAXIMUM\n{}\t{}\t{}\t{}",
                handles.allocated, handles.unused, handles.in_use, handles.maximum
            );
        }
        return Ok(());
    }
    #[cfg(target_os = "linux")]
    if op == "boot-status" {
        let json = args.get(1).is_some_and(|flag| flag == "--json");
        ensure!(args.len() == 1 + usize::from(json), "用法：agenticos-monitor boot-status [--json]");
        let status = monitor::boot::read()?;
        if json {
            println!("{}", serde_json::to_string(&status)?);
            return Ok(());
        }
        return display(&status.metrics(), "");
    }
    #[cfg(target_os = "linux")]
    if op == "clock-status" {
        let json = args.get(1).is_some_and(|s| s == "--json");
        ensure!(
            args.len() == 1 + usize::from(json),
            "用法：agenticos-monitor clock-status [--json]"
        );
        let report = monitor::clock::read();
        if json {
            println!("{}", serde_json::to_string(&report)?);
        } else {
            println!("本機時間\t{}", report.local_time);
            println!("UTC\t{}", report.utc_time);
            println!(
                "時鐘來源\t{}",
                clean(report.clocksource.as_deref().unwrap_or("未知"))
            );
            if let Some(kernel) = report.kernel {
                let sync = match kernel.synchronized {
                    Some(true) => "已同步",
                    Some(false) => "未同步",
                    None => "未知",
                };
                println!("核心同步\t{sync} ({})", kernel.state.unwrap_or("未知狀態"));
                if !kernel.flags.is_empty() {
                    println!("核心旗標\t{}", kernel.flags.join(", "));
                }
                println!("時間偏移\t{} ns", kernel.offset_ns);
                println!("頻率修正\t{:.6} ppm", kernel.frequency_ppm);
                println!("最大誤差\t{} µs", kernel.max_error_us);
                println!("估計誤差\t{} µs", kernel.estimated_error_us);
            } else {
                println!(
                    "核心同步\t未知 ({})",
                    clean(report.kernel_error.as_deref().unwrap_or("無法讀取"))
                );
            }
        }
        return Ok(());
    }
    if op == "pressure" {
        match &args[1..] {
            [] => {
                let (report, text) = monitor::pressure::read_with_text()?;
                let budget = report.agent_dispatch;
                print!("{text}");
                println!("agent_dispatch workers={} capacity={} reason={}", budget.workers, budget.capacity, budget.reason);
                for row in budget.resource_metrics() {
                    println!("{} {}{}", row.key, row.value, row.unit);
                }
            }
            [flag] if flag == "--json" => println!("{}", serde_json::to_string(&monitor::pressure::read()?)?),
            _ => bail!("用法 agenticos-monitor pressure [--json]"),
        }
        return Ok(());
    }
    if op == "power" {
        ensure!(cfg!(target_os = "linux"), "供電查詢需要 Linux sysfs");
        return power_supply::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "power-profile" {
        return power_profile::print(&args[1..]);
    }
    if op == "processes" {
        if args.get(1).is_some_and(|s| s == "--state") {
            return activity::states::print(&args[2..]);
        }
        use thread_rank::{Metric, TimeOrder};
        let options = &args[1..];
        let json = options.iter().any(|s| s == "--json");
        let mut flags = options.iter().filter(|s| s.as_str() != "--json");
        let option = flags.next().map(String::as_str);
        const USAGE: &str = "用法  agenticos-monitor processes [--cpu | --cpu-time | --oldest | --newest | --memory-change | --threads | --virtual | --major-faults | --minor-faults | --state GROUP [CURSOR] [--uid UID] [--search QUERY]] [--json]";
        ensure!(options.len() == usize::from(option.is_some()) + usize::from(json), USAGE);
        match option {
            Some("--memory-change") => return activity::memory_changes::print(json),
            Some("--major-faults") => return thread_rank::print(Metric::MajorFaults, json),
            Some("--minor-faults") => return thread_rank::print(Metric::MinorFaults, json),
            Some("--threads") => return thread_rank::print(Metric::Threads, json),
            Some("--virtual") => return thread_rank::print(Metric::Virtual, json),
            Some("--cpu-time") => return thread_rank::print_times(TimeOrder::Cpu, json),
            Some("--oldest") => return thread_rank::print_times(TimeOrder::Oldest, json),
            Some("--newest") => return thread_rank::print_times(TimeOrder::Newest, json),
            Some("--cpu") | None => (),
            _ => anyhow::bail!(USAGE),
        }
        if option == Some("--cpu") {
            let top = cpu_leaders(Path::new("/proc"), || {
                std::thread::sleep(Duration::from_secs(1))
            })
            .context("無法讀取 Linux 程序資料")?;
            if json {
                println!("{}", serde_json::to_string(&top)?);
            } else {
                println!("PID\tCPU_%\tCOMMAND");
                for row in top {
                    println!("{}\t{:.1}\t{}", row.pid, row.cpu_percent, row.name);
                }
            }
            return Ok(());
        }
        let top = memory_leaders(Path::new("/proc")).context("無法讀取 Linux 程序資料")?;
        if json {
            println!("{}", serde_json::to_string(&top)?);
        } else {
            println!("PID\tRSS_KiB\tCOMMAND");
            for row in top {
                println!("{}\t{}\t{}", row.pid, row.rss_kib, row.name);
            }
        }
        return Ok(());
    }
    if op == "hardware" {
        const USAGE: &str = "用法  agenticos-monitor hardware [--filter 文字] [--json]\n       agenticos-monitor hardware --markdown|--save-report [語言]";
        let (format, filter) = match &args[1..] {
            [option, query] if option == "--filter" => ("", Some(query)),
            [option, query, json]
                if option == "--filter" && json == "--json" => ("--json", Some(query)),
            [json, option, query]
                if option == "--filter" && json == "--json" => ("--json", Some(query)),
            _ => (args.get(1).map(String::as_str).unwrap_or(""), None),
        };
        let report = matches!(format, "--markdown" | "--save-report");
        let max_args = if report { 3 } else { 2 };
        ensure!(
            filter.is_some() || (args.len() <= max_args
                && (report || matches!(format, "" | "--json" | "--ui" | "--ui-events" | "--ui-categories"))),
            "{USAGE}"
        );
        if report {
            let language = args.get(2).map(String::as_str).unwrap_or("zh-TW");
            ensure!(agenticos::LANGUAGES.contains(&language), "硬體報告語言不符");
            let rows = agenticos::device::hardware::collect()?;
            let now = chrono::Utc::now();
            if format == "--markdown" {
                let mut out = io::BufWriter::new(io::stdout().lock());
                agenticos::device::hardware::write_report(&mut out, &rows, language, now)?;
                out.flush()?;
            } else {
                #[cfg(target_os = "linux")]
                {
                    let mut data = Vec::new();
                    agenticos::device::hardware::write_report(&mut data, &rows, language, now)?;
                    let path = agenticos::plans::report::save_hardware_report(&data)?;
                    println!("{}", path.display());
                }
                #[cfg(not(target_os = "linux"))]
                bail!("硬體報告儲存需要 Linux");
            }
            return Ok(());
        }
        let mut out = io::BufWriter::new(io::stdout().lock());
        let write_device = |out: &mut dyn Write, d: &agenticos::device::hardware::Device| {
            let category = if format == "--ui-categories" && d.graphics_adapter {
                "\tgpu"
            } else {
                ""
            };
            writeln!(
                out,
                "{}\t{}\t{}\t{}\t{}\t{}\t{}{category}",
                d.bus,
                d.id,
                d.name,
                d.hardware_version,
                d.firmware_version,
                d.driver,
                d.driver_version
            )
        };
        if matches!(format, "--ui-events" | "--ui-categories") {
            agenticos::device::hardware::visit(|d| {
                write_device(&mut out, d)?;
                out.flush()?;
                Ok(())
            })?;
            return Ok(());
        }
        let mut rows = agenticos::device::hardware::collect()?;
        if let Some(filter) = filter {
            let filter = filter.trim().to_lowercase();
            rows.retain(|device| device.matches_filter(&filter));
        }
        if format == "--json" {
            serde_json::to_writer(&mut out, &rows)?;
            writeln!(out)?;
        } else {
            if format.is_empty() {
                writeln!(
                    out,
                    "匯流排\t位置\t裝置名稱\t硬體版本\t韌體版本\t驅動程式\t驅動版本"
                )?;
            }
            for d in rows {
                write_device(&mut out, &d)?;
            }
        }
        out.flush()?;
        return Ok(());
    }
    let dir = monitor::directory()?;
    match op {
        "add" => return add(&args[1..], &dir),
        "bmc" => return bmc::run(&args[1..], &dir),
        "list" => {
            println!("local");
            for t in monitor::targets(&dir)? {
                println!("{t}");
            }
            return Ok(());
        }
        "remove" => {
            let id = args.get(1).context("請指定控制器名稱")?;
            ensure!(monitor::valid_name(id), "名稱無效");
            fs::remove_file(dir.join(format!("{id}.json")))?;
            return Ok(());
        }
        "read" | "watch" | "inventory" => {}
        "--help" | "-h" => {
            #[cfg(target_os = "linux")]
            println!(
                "agenticos-monitor dns-config [--json]\nagenticos-monitor thermal-status [zones|trips|cooling|bindings|hwmon|fans [CURSOR]] [--json]\nagenticos-monitor gpu-status [CURSOR | --adapter ID] [--json]\nagenticos-monitor wifi-diagnostics [--json]\nagenticos-monitor network-link [--interface IFACE | --cursor N] [--json]\nagenticos-monitor connections [all|tcp|udp|listeners] [CURSOR] [--json]"
            );
            #[cfg(target_os = "linux")]
            println!("{}", neighbor_view::USAGE.trim_start_matches("用法  "));
            println!("agenticos-monitor storage-health [all|nvmeN|mmcblkN|sda [CURSOR]] [--json]");
            #[cfg(target_os = "linux")]
            println!("{}", block_devices::USAGE.trim_start_matches("用法  "));
            #[cfg(target_os = "linux")]
            println!("{}", block_devices::LAYOUT_USAGE);
            #[cfg(target_os = "linux")]
            println!("agenticos-monitor process-signal PID START_TICKS term|kill|stop|cont");
            #[cfg(target_os = "linux")]
            println!("agenticos-monitor process-locations PID [START_TICKS] [--json]\nagenticos-monitor process-limits PID [START_TICKS] [--json]\nagenticos-monitor file-descriptor PID FD [START_TICKS] [--json]\nagenticos-monitor process-maps PID [CURSOR] [--json]");
            #[cfg(target_os = "linux")]
            println!(
                "agenticos-monitor mount-path MOUNT_ID\nagenticos-monitor volumes [--json]\nagenticos-monitor unmount-volume MOUNT_ID PATH"
            );
            #[cfg(target_os = "linux")]
            println!(
                "agenticos-monitor external-volumes [--json]\nagenticos-monitor mount-volume /dev/DEVICE TOKEN [--read-only]"
            );
            #[cfg(target_os = "linux")]
            println!(
                "agenticos-monitor rfkill [--json]\nagenticos-monitor disk-footprint PATH [--scope SUBDIR] [--size SIZE] [--allocated SIZE] [--modified DATES] [--sort allocated|logical|difference|private|shared] [--offset N] [--limit N]\nagenticos-monitor disk-usage PATH [LIMIT] [--files] [--empty-dirs] [--empty-files] [--types] [--ages] [--json] [--progress]\nagenticos-monitor disk-duplicates PATH [--size RANGE] [--summary | --offset N --limit N] [--json] [--progress]\nagenticos-monitor net-rx [CURSOR] [--sample] [--json]\nagenticos-monitor tcp-activity [--json]\nagenticos-monitor udp-activity [--json]\nagenticos-monitor cpu-activity [CURSOR] [--sample] [--json]\nagenticos-monitor irq-load hard|soft [FILTER] [CPU|all] [--sample] [--json]\nagenticos-monitor kernel-log [FILTER] [all|warning|error] [LINES] [--json]\nagenticos-monitor process-gpu PID [CURSOR] [--sample] [--json]\nagenticos-monitor clock-status [--json]\nagenticos-monitor swap-status [CURSOR] [--sample] [--json]"
            );
            #[cfg(target_os = "linux")]
            println!(
                "agenticos-monitor file-handles [--json]\nagenticos-monitor mount-policy PATH [--json]\nagenticos-monitor filesystem-capacity PATH [--json]\nagenticos-monitor disk-latency DEVICE [--json]\nagenticos-monitor kvm [--json]\nagenticos-monitor cpu-cgroup [--json]\nagenticos-monitor io-cgroup [PID|self] [CURSOR] [--json]\nagenticos-monitor memory-cgroup [PID|self] [--json]\nagenticos-monitor cgroup-pressure [PID|self] [--sample] [--json]\nagenticos-monitor memory-reclaim [--json]\nagenticos-monitor top-io [--sort read|write|total|read_calls|write_calls|calls|logical_read|logical_write|logical_total] [--json]\nagenticos-monitor open-files PID [CURSOR] [--json]\nagenticos-monitor deleted-files PID [CURSOR] [--json]\nagenticos-monitor process-sockets PID [CURSOR] [--json]\nagenticos-monitor threads PID [CURSOR|cpu|live] [--json]\nagenticos-monitor namespaces PID [--json]\nagenticos-monitor cgroups PID [--limits] [--json]\nagenticos-monitor scheduling PID或TID [START_TICKS] [--json]\nagenticos-monitor process-memory PID [START_TICKS] [--json]\nagenticos-monitor process-tree-memory PID [START_TICKS] [--json]\nagenticos-monitor process-tree PID ancestors|descendants [CURSOR] [--json]"
            );
            println!(
                "agenticos-monitor net-rates [--json]\nagenticos-monitor net-counters [--json]\nagenticos-monitor sensors [--json]\nagenticos-monitor pressure [--json]\nagenticos-monitor power [--health] [--json]\nagenticos-monitor process PID [--json]\nagenticos-monitor processes [--cpu | --cpu-time | --oldest | --newest | --memory-change | --threads | --virtual | --major-faults | --minor-faults | --state GROUP [CURSOR] [--uid UID] [--search QUERY]] [--json]\nagenticos-monitor hardware [--filter 文字] [--json]\nagenticos-monitor hardware --markdown|--save-report [語言]\nagenticos-monitor read|watch [local|NAME] [--json|--ui-events]\nagenticos-monitor read|watch local --processes|--disks|--network|--pressure --ui-events\nagenticos-monitor inventory NAME [--json|--ui-events]\nagenticos-monitor watch NAME --inventory [--json|--ui-events]\nagenticos-monitor list\nagenticos-monitor add redfish NAME HTTPS_ORIGIN USER [--ca PEM]\nagenticos-monitor add ipmi NAME HOST[:PORT] USER [--cipher 17|3]\nagenticos-monitor remove NAME"
            );
            println!("{}", bmc::USAGE);
            #[cfg(target_os = "linux")]
            println!("{}", listener::USAGE);
            #[cfg(target_os = "linux")]
            println!("agenticos-monitor file-users PATH [--json]");
            println!("agenticos-monitor volume-users ABSOLUTE_DIRECTORY [--json]");
            println!("agenticos-monitor network-location SMB_OR_NFS_ADDRESS [--json]");
            #[cfg(target_os = "linux")]
            println!("agenticos-monitor power-profile [--json]\nagenticos-monitor power-profile set <platform|cpu> MODE [--json]");
            println!("agenticos-monitor audio-devices [--json]\nagenticos-monitor audio-devices set <output|input> <auto|CARD:DEV>\nagenticos-monitor audio-devices set spatial <off|standard|large>");
            println!("agenticos-monitor resolve-host HOST [--json]\nagenticos-monitor ping HOST [--json]\nagenticos-monitor trace-route HOST [--json]\nagenticos-monitor tcp-connect HOST:PORT [--json]\nagenticos-monitor tls-check HOST[:PORT] [--json]\nagenticos-monitor route-get IP [--json]\nagenticos-monitor routes ipv4|ipv6 [--json]\nagenticos-monitor services [SERVICE] [--json]\nagenticos-monitor service-dependencies SERVICE [--json]\nagenticos-monitor service-log SERVICE [LINES | --follow] [--json]\nagenticos-monitor system-log [--filter TEXT] [LINES | --follow] [--json]\nagenticos-monitor read|watch local --services --ui-events");
            #[cfg(target_os = "linux")]
            println!("agenticos-monitor service-control start|stop|restart|enable|disable SERVICE");
            #[cfg(target_os = "linux")]
            println!("{}", scheduled_tasks::USAGE);
            #[cfg(target_os = "linux")]
            println!("agenticos-monitor memory-status [--json]\nagenticos-monitor boot-status [--json]\nagenticos-monitor read|watch local --memory|--swap|--boot --ui-events");
            return Ok(());
        }
        _ => bail!("未知指令，請使用 --help"),
    }
    let name = args
        .iter()
        .skip(1)
        .find(|s| !s.starts_with("--"))
        .map(String::as_str)
        .unwrap_or("local");
    let format = args
        .iter()
        .find(|s| matches!(s.as_str(), "--json" | "--ui" | "--ui-v2" | "--ui-events"))
        .map(String::as_str)
        .unwrap_or("");
    let inventory = op == "inventory" || args.iter().any(|v| v == "--inventory");
    let pages: Vec<_> = args
        .iter()
        .filter(|s| matches!(s.as_str(), "--processes" | "--disks" | "--network" | "--services" | "--memory" | "--swap" | "--boot" | "--pressure"))
        .collect();
    let page = pages.first().map(|s| s.as_str());
    ensure!(
        pages.len() <= 1
            && (page.is_none() || (name == "local" && !inventory && format == "--ui-events")),
        "用法  agenticos-monitor read|watch local --processes|--disks|--network|--services|--memory|--swap|--boot|--pressure --ui-events"
    );
    ensure!(
        !inventory || name != "local",
        "設備資訊需要已登錄的管理控制器名稱"
    );
    if matches!(format, "--ui" | "--ui-v2" | "--ui-events") {
        ui_sources(&dir)?;
    }
    if page == Some("--processes") {
        return activity::run(op == "watch");
    }
    if page == Some("--services") {
        return service_events(op == "watch");
    }
    if page == Some("--swap") {
        #[cfg(target_os = "linux")]
        return swap_status::run_ui(op == "watch");
        #[cfg(not(target_os = "linux"))]
        bail!("交換空間頁需要 Linux");
    }
    if let Some(view @ ("--disks" | "--network")) = page {
        return system_io::run(view == "--disks", op == "watch");
    }
    let t = if name == "local" {
        None
    } else {
        Some(monitor::load(&dir, name)?)
    };
    let mut sampler = Sampler::default();
    let mut first = true;
    loop {
        let streaming = format == "--ui-events";
        let rows = if streaming {
            println!("{}", match page {
                Some("--memory") => "BEGIN\tmemory",
                Some("--boot") => "BEGIN\tboot",
                Some("--pressure") => "BEGIN\tpressure",
                _ => "BEGIN",
            });
            let mut callback = |index, row: &Metric| ui_metric(row, true, Some(index));
            if let Some(t) = &t {
                t.visit(inventory, &mut callback)
            } else if page == Some("--boot") {
                #[cfg(target_os = "linux")]
                {
                    monitor::boot::read().map(|status| {
                        if let Some(latest) = &status.desktop {
                            let optional = |ms: Option<u64>| ms.map_or_else(|| "-".into(), |ms| ms.to_string());
                            let initial = status.earlier_desktop();
                            println!("B\t{}\t{}\t{}\t{}",
                                optional(initial.map(|first| first.launch_to_first_frame_ms)),
                                optional(initial.and_then(|first| first.launch_to_vulkan_frame_ms)),
                                latest.launch_to_first_frame_ms,
                                optional(latest.launch_to_vulkan_frame_ms));
                        }
                        for (index, row) in status.metrics().iter().enumerate() {
                            callback(index, row);
                        }
                        Vec::new()
                    }).map_err(anyhow::Error::from)
                }
                #[cfg(not(target_os = "linux"))]
                bail!("開機診斷需要 Linux");
            } else if page == Some("--pressure") {
                monitor::pressure::read().map(|report| {
                    for (index, row) in report.metrics().iter().enumerate() {
                        callback(index, row);
                    }
                    Vec::new()
                })
            } else if page == Some("--memory") {
                #[cfg(target_os = "linux")]
                {
                    monitor::memory::read().map(|report| {
                        for (index, row) in report.metrics().iter().enumerate() {
                            callback(index, row);
                        }
                        Vec::new()
                    })
                }
                #[cfg(not(target_os = "linux"))]
                bail!("記憶體頁需要 Linux");
            } else if first {
                sampler.initial_visit(&mut callback)
            } else {
                sampler.visit(&mut callback)
            }
        } else if let Some(t) = &t {
            if inventory { t.inventory() } else { t.read() }
        } else if first {
            sampler.initial()
        } else {
            sampler.sample()
        };
        match rows {
            Ok(_) if streaming => {
                println!("END");
                io::stdout().flush()?;
            }
            Ok(rows) => display(&rows, format)?,
            Err(e) if op == "watch" && matches!(format, "--ui" | "--ui-v2" | "--ui-events") => {
                println!("ERR\t{}", clean(&e.to_string()));
                io::stdout().flush()?
            }
            Err(e) => return Err(e),
        }
        first = false;
        if op != "watch" {
            return Ok(());
        }
        std::thread::sleep(Duration::from_secs(if t.is_some() { 15 } else if page == Some("--boot") { 5 } else { 1 }));
    }
}
fn main() {
    if let Err(e) = main_result() {
        eprintln!("{e}");
        std::process::exit(1);
    }
}

#[cfg(test)]
mod process_tests {
    use super::*;
    #[test]
    fn log_events_fit_clipboard_and_keep_control_frames_distinct() -> Result<()> {
        let mut wire = Vec::new();
        let text = format!("{}\nERR\tpermission\n{}", "磁碟".repeat(3000), "韌體".repeat(2000));
        write_log_events(&mut wire, &text, false)?;
        let wire = String::from_utf8(wire)?;
        let mut body = String::new();
        for line in wire.lines() {
            match line {
                "END\t1" => break,
                "N" => body.push('\n'),
                _ => body.push_str(line.strip_prefix("L\t").context("日誌資料缺少前綴")?),
            }
        }
        assert!(wire.ends_with("END\t1\n"));
        assert_eq!(body, format!("ERR permission\n{}\n", "韌體".repeat(2000)));
        assert!(body.len() <= 16 * 1024);
        Ok(())
    }
    #[test]
    fn proc_text_reads_to_eof_and_reuses_buffer() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("status");
        let mut source = vec![b'x'; 5000];
        source.extend_from_slice(b"\xff\n");
        fs::write(&path, &source)?;
        let mut buf = Vec::new();
        assert_eq!(
            read_proc_text(File::open(&path)?, &mut buf)?,
            String::from_utf8_lossy(&source)
        );
        fs::write(&path, b"ok")?;
        assert_eq!(read_proc_text(File::open(&path)?, &mut buf)?, "ok");
        assert!(matches!(clean("短名稱"), Cow::Borrowed(_)));
        assert_eq!(
            clean(&format!("{}\t尾", "名".repeat(499))),
            format!("{} ", "名".repeat(499))
        );
        Ok(())
    }
    #[test]
    fn cpu_fields_follow_entire_command_name() {
        let stat = "102 (a ) worker\n(1)) R 1 2 3 4 5 6 7 8 9 10 17 23 80 90 0 0 0 0 431 8192 2\n";
        assert_eq!(process_ticks(stat), Some(("a ) worker\n(1)", 431, 40)));
        assert!(process_ticks("12 (kernel) S 1 2").is_none());
    }
    #[test]
    fn cpu_sample_ignores_reused_and_new_pids() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let write_stat = |pid, start, ticks| -> Result<()> {
            let path = dir.path().join(format!("{pid}"));
            fs::create_dir_all(&path)?;
            fs::write(
                path.join("stat"),
                format!(
                    "{pid} (worker) R 1 2 3 4 5 6 7 8 9 10 {ticks} 0 0 0 0 0 0 0 {start} 8192 2\n"
                ),
            )?;
            Ok(())
        };
        write_stat(10, 400, 1)?;
        write_stat(20, 100, 1)?;
        // 在實際完成第一輪讀取後才換 PID，避免依賴執行緒排程速度。
        let rows = cpu_leaders(dir.path(), || {
            write_stat(10, 400, 101).unwrap();
            write_stat(20, 800, 900).unwrap();
            write_stat(30, 900, 800).unwrap();
        })?;
        assert_eq!(rows.len(), 1);
        assert_eq!(rows[0].pid, 10);
        assert!(rows[0].cpu_percent > 0.0);
        Ok(())
    }
    #[test]
    fn rank_living_processes_by_rss_and_pid() -> Result<()> {
        let dir = tempfile::tempdir()?;
        for pid in 1..=16 {
            let p = dir.path().join(pid.to_string());
            fs::create_dir(&p)?;
            let text = match pid {
                16 => continue,
                15 => "Name: kernel-thread".into(),
                _ => format!("Name:\tworker{pid}\nVmRSS:\t{} kB\n", pid / 2),
            };
            fs::write(p.join("status"), text)?;
        }
        let rows = memory_leaders(dir.path())?;
        assert_eq!(
            rows.iter().map(|r| r.pid).collect::<Vec<_>>(),
            [14, 12, 13, 10, 11, 8, 9, 6, 7, 4]
        );
        assert_eq!((rows[0].rss_kib, rows[0].name.as_str()), (7, "worker14"));
        let page_kib = unsafe { libc::sysconf(libc::_SC_PAGESIZE) } as u64 / 1024;
        for pid in 1..=16 {
            let path = dir.path().join(pid.to_string());
            // 排名最高的一筆消失、另一筆無法讀取 statm，其餘包含同分程序。
            if pid != 14 {
                fs::write(path.join("statm"), format!("2048 {} 0 0 0 0 0\n", pid / 2))?;
            }
            if pid < 15 {
                fs::write(
                    path.join("status"),
                    format!("Name:\tworker{pid}\nVmRSS:\t{} kB\n", pid / 2 * page_kib),
                )?;
            }
        }
        let ranked = memory_leaders(dir.path())?;
        assert_eq!(
            ranked.iter().map(|r| r.pid).collect::<Vec<_>>(),
            rows.iter().map(|r| r.pid).collect::<Vec<_>>()
        );
        Ok(())
    }
}
