#[path = "agenticos-monitor/activity.rs"]
mod activity;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/cgroup_pressure.rs"]
mod cgroup_pressure;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/cgroup_scope.rs"]
mod cgroup_scope;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/cpu_activity.rs"]
mod cpu_activity;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/cpu_cgroup.rs"]
mod cpu_cgroup;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/cpu_list.rs"]
mod cpu_list;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/disk_latency.rs"]
mod disk_latency;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/disk_usage.rs"]
mod disk_usage;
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
#[path = "agenticos-monitor/swap_status.rs"]
mod swap_status;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/thermal_status.rs"]
mod thermal_status;
#[path = "agenticos-monitor/system_io.rs"]
mod system_io;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/tcp_activity.rs"]
mod tcp_activity;
#[cfg(target_os = "linux")]
#[path = "agenticos-monitor/udp_activity.rs"]
mod udp_activity;
use agenticos::monitor::{self, Metric, Protocol, Target, local::Sampler};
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

#[derive(serde::Serialize)]
struct PowerSupply {
    name: String,
    #[serde(rename = "type")]
    kind: String,
    scope: Option<String>,
    status: Option<String>,
    capacity_percent: Option<u8>,
    online: Option<bool>,
    present: Option<bool>,
}

fn power_supplies(root: &Path) -> Result<Vec<PowerSupply>> {
    let mut supplies = Vec::new();
    let entries = match fs::read_dir(root) {
        Ok(entries) => entries,
        Err(e) if e.kind() == io::ErrorKind::NotFound => return Ok(supplies),
        Err(e) => return Err(e.into()),
    };
    for entry in entries {
        let entry = entry?;
        let read = |name| {
            fs::read_to_string(entry.path().join(name))
                .ok()
                .map(|s| clean(s.trim()).into_owned())
                .filter(|s| !s.is_empty())
        };
        let flag = |name| match read(name).as_deref() {
            Some("1") => Some(true),
            Some("0") => Some(false),
            _ => None,
        };
        let Some(kind) = read("type") else { continue };
        supplies.push(PowerSupply {
            name: clean(&entry.file_name().to_string_lossy()).into_owned(),
            kind,
            capacity_percent: read("capacity")
                .and_then(|s| s.parse().ok())
                .filter(|&n| n <= 100),
            online: flag("online"),
            present: flag("present"),
            scope: read("scope"),
            status: read("status"),
        });
    }
    supplies.sort_by(|a, b| a.name.cmp(&b.name));
    Ok(supplies)
}

fn main_result() -> Result<()> {
    #[cfg(target_os = "linux")]
    {
        let mut args = env::args_os().skip(1);
        let op = args.next();
        let command = op.as_deref().and_then(std::ffi::OsStr::to_str);
        if command == Some("disk-usage") {
            return disk_usage::run(args);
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
    if op == "volumes" {
        let json = args.get(1).is_some_and(|s| s == "--json");
        let ui = args.get(1).is_some_and(|s| s == "--ui");
        ensure!(
            args.len() == 1 + usize::from(ui || json),
            "用法：agenticos-monitor volumes [--json]"
        );
        return system_io::print_volumes(ui, json);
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
    if op == "thermal-status" {
        return thermal_status::print(&args[1..]);
    }
    #[cfg(target_os = "linux")]
    if op == "network-link" {
        return network_link::print(&args[1..]);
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
                println!("TID\t狀態\t使用者CPU秒\t核心CPU秒\t最後CPU\t等待位置\t名稱");
                for entry in page.entries {
                    let cpu = entry.last_cpu.map_or_else(|| "—".into(), |n| n.to_string());
                    let wait = entry.wait_channel.as_deref().unwrap_or("—").escape_debug();
                    println!(
                        "{}\t{}\t{:.3}\t{:.3}\t{cpu}\t{wait}\t{}",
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
    if matches!(
        op,
        "kvm" | "cpu-cgroup" | "memory-reclaim" | "top-io"
    ) {
        let json = args.get(1).is_some_and(|s| s == "--json");
        ensure!(
            args.len() == 1 + usize::from(json),
            "用法：agenticos-monitor {op} [--json]"
        );
        return match op {
            "cpu-cgroup" => cpu_cgroup::print(json),
            "memory-reclaim" => memory_reclaim::print(json),
            "top-io" => process_io::print(json),
            _ => kvm::print(json),
        };
    }
    #[cfg(target_os = "linux")]
    if op == "cgroups" {
        let json = args.last().is_some_and(|s| s == "--json");
        ensure!(
            args.len() == 2 + usize::from(json),
            "用法：agenticos-monitor cgroups PID [--json]"
        );
        let report = monitor::cgroups::read(&args[1])?;
        if json {
            println!("{}", serde_json::to_string(&report)?);
        } else {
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
        }
        return Ok(());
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
        let json = args.get(2).is_some_and(|s| s == "--json");
        ensure!(
            args.len() == 2 + usize::from(json),
            "用法：agenticos-monitor scheduling PID或TID [--json]"
        );
        return scheduling::print(&args[1], json);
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
        let json = args.get(2).is_some_and(|s| s == "--json");
        ensure!(
            args.len() == 2 + usize::from(json),
            "用法：agenticos-monitor process-memory PID [--json]"
        );
        let memory = monitor::process_memory::read(&args[1])?;
        if json {
            println!("{}", serde_json::to_string(&memory)?);
        } else {
            println!("PID {}（{}）\n記憶體分類\tKiB", memory.pid, memory.source);
            for (label, n) in memory.rows() {
                println!("{label}\t{n}");
            }
        }
        return Ok(());
    }
    if op == "process" {
        let json = args.get(2).is_some_and(|s| s == "--json");
        ensure!(
            args.len() == 2 + usize::from(json),
            "用法：agenticos-monitor process PID [--json]"
        );
        return activity::print_process(&args[1], json);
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
        ensure!(
            args.len() == 1 + usize::from(json),
            "用法：agenticos-monitor dns-config [--json]"
        );
        let config = monitor::dns::read()?;
        if json {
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
        let fields = &args[1..args.len() - usize::from(json)];
        ensure!(
            fields.len() <= 3,
            "用法：agenticos-monitor kernel-log [關鍵字] [all|warning|error] [筆數] [--json]"
        );
        let report = monitor::kernel_log::read(
            fields.first().map_or("", String::as_str),
            fields.get(1).map_or("warning", String::as_str),
            fields.get(2).map_or("30", String::as_str),
        )?;
        if json {
            println!("{}", serde_json::to_string(&report)?);
        } else if report.entries.is_empty() {
            println!("這次擷取的核心日誌中沒有符合條件的訊息");
        } else {
            println!("開機後秒數\t等級\t訊息");
            for entry in report.entries {
                let time = entry.since_boot_us.map_or_else(
                    || "—".into(),
                    |us| format!("{}.{:06}", us / 1_000_000, us % 1_000_000),
                );
                let tail = if entry.message_truncated { "…" } else { "" };
                println!("{time}\t{}\t{}{tail}", entry.level, entry.message);
            }
            if report.more_matches {
                println!("這次擷取的日誌中還有較早的符合項目");
            }
        }
        return Ok(());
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
        ensure!(args.len() == 1, "用法：agenticos-monitor pressure");
        print!("{}", monitor::local::system_pressure()?);
        return Ok(());
    }
    if op == "power" {
        ensure!(cfg!(target_os = "linux"), "供電查詢需要 Linux sysfs");
        ensure!(
            args.len() == 1 || (args.len() == 2 && args[1] == "--json"),
            "用法：agenticos-monitor power [--json]"
        );
        let rows = power_supplies(Path::new("/sys/class/power_supply"))?;
        if args.len() == 2 {
            println!("{}", serde_json::to_string(&rows)?);
        } else {
            println!("NAME\tTYPE\tSCOPE\tCAPACITY\tSTATUS\tONLINE\tPRESENT");
            let flag = |b| match b {
                Some(true) => "yes",
                Some(false) => "no",
                None => "-",
            };
            for r in rows {
                println!(
                    "{}\t{}\t{}\t{}\t{}\t{}\t{}",
                    r.name,
                    r.kind,
                    r.scope.as_deref().unwrap_or("-"),
                    r.capacity_percent
                        .map_or_else(|| "-".into(), |n| format!("{n}%")),
                    r.status.as_deref().unwrap_or("-"),
                    flag(r.online),
                    flag(r.present)
                );
            }
        }
        return Ok(());
    }
    if op == "processes" {
        let options = &args[1..];
        let cpu = options.iter().any(|s| s == "--cpu");
        let json = options.iter().any(|s| s == "--json");
        ensure!(
            options.len() == usize::from(cpu) + usize::from(json),
            "用法：agenticos-monitor processes [--cpu] [--json]"
        );
        if cpu {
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
        let format = args.get(1).map(String::as_str).unwrap_or("");
        ensure!(
            args.len() <= 2 && matches!(format, "" | "--json" | "--ui" | "--ui-events"),
            "用法：agenticos-monitor hardware [--json|--ui|--ui-events]"
        );
        let mut out = io::BufWriter::new(io::stdout().lock());
        let write_device = |out: &mut dyn Write, d: &agenticos::hardware::Device| {
            writeln!(
                out,
                "{}\t{}\t{}\t{}\t{}\t{}\t{}",
                d.bus,
                d.id,
                d.name,
                d.hardware_version,
                d.firmware_version,
                d.driver,
                d.driver_version
            )
        };
        if format == "--ui-events" {
            agenticos::hardware::visit(|d| {
                write_device(&mut out, d)?;
                out.flush()?;
                Ok(())
            })?;
            return Ok(());
        }
        let rows = agenticos::hardware::collect()?;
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
                "agenticos-monitor dns-config [--json]\nagenticos-monitor thermal-status [zones|trips|cooling|bindings|hwmon [CURSOR]] [--json]\nagenticos-monitor network-link [--interface IFACE | --cursor N] [--json]"
            );
            println!("agenticos-monitor storage-health [all|nvmeN|mmcblkN [CURSOR]] [--json]");
            #[cfg(target_os = "linux")]
            println!("agenticos-monitor process-signal PID START_TICKS term|kill|stop|cont");
            #[cfg(target_os = "linux")]
            println!("agenticos-monitor process-locations PID [START_TICKS] [--json]");
            #[cfg(target_os = "linux")]
            println!("agenticos-monitor mount-path MOUNT_ID\nagenticos-monitor volumes [--json]\nagenticos-monitor unmount-volume MOUNT_ID PATH");
            #[cfg(target_os = "linux")]
            println!(
                "agenticos-monitor rfkill [--json]\nagenticos-monitor disk-usage PATH [LIMIT] [--json]\nagenticos-monitor net-rx [CURSOR] [--sample] [--json]\nagenticos-monitor tcp-activity [--json]\nagenticos-monitor udp-activity [--json]\nagenticos-monitor cpu-activity [CURSOR] [--sample] [--json]\nagenticos-monitor irq-load hard|soft [FILTER] [CPU|all] [--sample] [--json]\nagenticos-monitor kernel-log [FILTER] [all|warning|error] [LINES] [--json]\nagenticos-monitor process-gpu PID [CURSOR] [--sample] [--json]\nagenticos-monitor clock-status [--json]\nagenticos-monitor swap-status [CURSOR] [--sample] [--json]"
            );
            #[cfg(target_os = "linux")]
            println!(
                "agenticos-monitor file-handles [--json]\nagenticos-monitor mount-policy PATH [--json]\nagenticos-monitor filesystem-capacity PATH [--json]\nagenticos-monitor disk-latency DEVICE [--json]\nagenticos-monitor kvm [--json]\nagenticos-monitor cpu-cgroup [--json]\nagenticos-monitor io-cgroup [PID|self] [CURSOR] [--json]\nagenticos-monitor memory-cgroup [PID|self] [--json]\nagenticos-monitor cgroup-pressure [PID|self] [--sample] [--json]\nagenticos-monitor memory-reclaim [--json]\nagenticos-monitor top-io [--json]\nagenticos-monitor open-files PID [CURSOR] [--json]\nagenticos-monitor deleted-files PID [CURSOR] [--json]\nagenticos-monitor process-sockets PID [CURSOR] [--json]\nagenticos-monitor threads PID [CURSOR] [--json]\nagenticos-monitor namespaces PID [--json]\nagenticos-monitor cgroups PID [--json]\nagenticos-monitor scheduling PID或TID [--json]\nagenticos-monitor process-memory PID [--json]\nagenticos-monitor process-tree PID ancestors|descendants [CURSOR] [--json]"
            );
            println!(
                "agenticos-monitor net-counters [--json]\nagenticos-monitor sensors [--json]\nagenticos-monitor pressure\nagenticos-monitor power [--json]\nagenticos-monitor process PID [--json]\nagenticos-monitor processes [--cpu] [--json]\nagenticos-monitor hardware [--json|--ui|--ui-events]\nagenticos-monitor read|watch [local|NAME] [--json|--ui-events]\nagenticos-monitor read|watch local --processes|--disks|--network --ui-events\nagenticos-monitor inventory NAME [--json|--ui-events]\nagenticos-monitor watch NAME --inventory [--json|--ui-events]\nagenticos-monitor list\nagenticos-monitor add redfish NAME HTTPS_ORIGIN USER [--ca PEM]\nagenticos-monitor add ipmi NAME HOST[:PORT] USER [--cipher 17|3]\nagenticos-monitor remove NAME"
            );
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
        .filter(|s| matches!(s.as_str(), "--processes" | "--disks" | "--network"))
        .collect();
    let page = pages.first().map(|s| s.as_str());
    ensure!(
        pages.len() <= 1
            && (page.is_none() || (name == "local" && !inventory && format == "--ui-events")),
        "用法：agenticos-monitor read|watch local --processes|--disks|--network --ui-events"
    );
    ensure!(
        !inventory || name != "local",
        "設備資訊需要已登錄的管理控制器名稱"
    );
    if matches!(format, "--ui" | "--ui-v2" | "--ui-events") {
        println!("S\tlocal");
        for n in monitor::targets(&dir)? {
            println!("S\t{n}");
        }
        io::stdout().flush()?;
    }
    if page == Some("--processes") {
        return activity::run(op == "watch");
    }
    if let Some(view) = page {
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
            println!("BEGIN");
            let mut callback = |index, row: &Metric| ui_metric(row, true, Some(index));
            if let Some(t) = &t {
                t.visit(inventory, &mut callback)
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
        std::thread::sleep(Duration::from_secs(if t.is_some() { 15 } else { 1 }));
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
    fn power_supply_attributes_are_optional() -> Result<()> {
        let dir = tempfile::tempdir()?;
        assert!(power_supplies(&dir.path().join("missing"))?.is_empty());
        let usb = dir.path().join("USB");
        fs::create_dir(&usb)?;
        fs::write(usb.join("type"), "USB\n")?;
        fs::write(usb.join("online"), "0\n")?;
        let bat = dir.path().join("BAT");
        fs::create_dir(&bat)?;
        fs::write(bat.join("type"), "Battery\n")?;
        fs::write(bat.join("capacity"), "0\n")?;
        let rows = power_supplies(dir.path())?;
        assert_eq!(rows.len(), 2);
        assert_eq!(rows[0].capacity_percent, Some(0));
        assert_eq!(rows[0].online, None);
        assert_eq!(rows[1].online, Some(false));
        fs::write(bat.join("capacity"), "101")?;
        assert_eq!(power_supplies(dir.path())?[0].capacity_percent, None);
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
