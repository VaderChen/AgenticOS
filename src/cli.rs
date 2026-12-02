use super::Tool;
use anyhow::{Context, Result, ensure};
use serde_json::{Value, json};
use sha2::{Digest, Sha256};
use std::{
    collections::BTreeMap,
    net::{IpAddr, ToSocketAddrs},
    os::unix::fs::PermissionsExt,
    path::PathBuf,
    process::Command,
    time::{Duration, Instant},
};

const BUILTINS: &[(&str, &str, &[&str])] = &[
    (
        "system_pressure",
        "Read system-wide Linux PSI for CPU, memory and I/O. avg10, avg60 and avg300 are stall percentages; total is in microseconds. System CPU full is undefined.",
        &[],
    ),
    (
        "head",
        "Return the first 1 to 200 lines of input text.",
        &["text", "lines"],
    ),
    (
        "tail",
        "Return the last 1 to 200 lines of input text.",
        &["text", "lines"],
    ),
    (
        "cut",
        "Extract fields from delimited text. Pass one ASCII delimiter (e.g. a tab) and a 1-based field list such as 2,4-6. The largest field number is 32769. Delimiters are literal, including inside quotes.",
        &["text", "delimiter", "fields"],
    ),
    (
        "sha256sum",
        "Calculate the SHA-256 checksum of the exact UTF-8 input.",
        &["text"],
    ),
];
const COMMANDS: &[(&str, &str, &[&str])] = &[
    (
        "hardware_sensors",
        "Read this Linux device's available thermal zones, CPU/GPU clocks and GPU utilization. A raw value has unknown units. A virtual machine may expose no sensors.",
        &[],
    ),
    (
        "sensors",
        "Read Linux hwmon chip temperatures, fan RPM, voltages and alarms through lm-sensors. Chip support varies by host. For legacy thermal zones use hardware_sensors.",
        &[],
    ),
    (
        "curl",
        "Fetch a public HTTPS URL with GET. Return the HTTP status and up to 32 KiB of text. Use this to read a public API or page.",
        &["url"],
    ),
    (
        "grep",
        "Return input lines containing a literal pattern.",
        &["text", "pattern"],
    ),
    (
        "wc",
        "Count lines, words and bytes in input text, in that order.",
        &["text"],
    ),
    ("sort", "Sort input lines using the C locale.", &["text"]),
    (
        "lsmod",
        "List currently loaded Linux kernel modules, their sizes in bytes, and use counts.",
        &[],
    ),
    (
        "lsusb",
        "List attached USB host devices with their bus, device number, vendor ID and product ID. The list can be empty.",
        &[],
    ),
    (
        "lspci",
        "List PCI devices from Linux sysfs, including numeric vendor and device IDs and the kernel driver when bound.",
        &[],
    ),
    (
        "nproc",
        "Report the number of processing units available to this process.",
        &[],
    ),
    (
        "getconf",
        "Read a system configuration value. Use PAGESIZE (bytes), CLK_TCK (ticks per second), OPEN_MAX (file descriptor limit), ARG_MAX (argument bytes), or LONG_BIT (bits per C long).",
        &["variable"],
    ),
    (
        "network_counters",
        "List cumulative RX and TX bytes, packets, errors and drops by Linux interface, including loopback. Counters are since interface initialization.",
        &[],
    ),
    (
        "power_status",
        "Read the Linux power supply list, including battery percentage, charging state and external power when reported.",
        &[],
    ),
    (
        "process_status",
        "Read one Linux PID's name, parent PID, state, thread count, nice value, resident and virtual memory in KiB, cumulative CPU seconds and start time in clock ticks since boot. Supply a positive decimal PID.",
        &["pid"],
    ),
    (
        "top_cpu_processes",
        "Sample Linux processes for one second and list up to ten active processes by CPU usage. A fully busy logical CPU is 100%.",
        &[],
    ),
    (
        "top_memory_processes",
        "List up to ten visible Linux processes by resident memory (RSS in KiB), with PID and executable name.",
        &[],
    ),
    (
        "filesystem_usage",
        "Report mounted filesystem capacity, available space and usage percentage from df in 1024-byte blocks.",
        &[],
    ),
    (
        "filesystem_inodes",
        "Report total, used and available inodes for mounted Linux filesystems (df -Pi). Use to diagnose file creation failures when disk space remains.",
        &[],
    ),
    (
        "system_load",
        "Read host uptime and the 1, 5, and 15 minute load averages.",
        &[],
    ),
    (
        "findmnt",
        "List mounted storage filesystems with their sources, mount points, and types.",
        &[],
    ),
    (
        "lscpu",
        "Show CPU architecture, topology, caches and virtualization capabilities.",
        &[],
    ),
    (
        "list_block_devices",
        "List block devices, sizes, types and mount points.",
        &[],
    ),
    ("jq", "Validate and pretty-print JSON input.", &["text"]),
    (
        "vmstat",
        "Read Linux run queues, memory, swap, disk I/O and CPU counters. The final row covers a one-second interval.",
        &[],
    ),
    (
        "iostat",
        "Read Linux per-device disk I/O rates in KiB/s. The second report covers a one-second interval.",
        &[],
    ),
    (
        "mpstat",
        "Sample utilization of each online Linux CPU over one second.",
        &[],
    ),
    (
        "uniq",
        "Remove adjacent duplicate lines in input text.",
        &["text"],
    ),
    (
        "ip",
        "Show this Linux host's local network interface addresses (ip -brief address).",
        &[],
    ),
    (
        "ip_route",
        "Read this Linux host's routing tables for one address family. Use scope default to list only default gateways and their interfaces, or all to include other destinations.",
        &["family", "scope"],
    ),
    (
        "ip_rule",
        "List this Linux host's policy routing rules in priority order for one address family.",
        &["family"],
    ),
    (
        "ip_neigh",
        "Read this Linux host's existing IPv4 ARP or IPv6 neighbor cache, including link-layer addresses and reachability states. The cache can be empty.",
        &["family"],
    ),
    (
        "ss",
        "Show this Linux host's socket statistics (ss -s).",
        &[],
    ),
];
fn program(name: &str) -> Option<&str> {
    if name == "lspci" && !std::path::Path::new("/sys/bus/pci/devices").is_dir() {
        return None;
    }
    if name == "lsmod"
        && !(cfg!(target_os = "linux") && std::path::Path::new("/proc/modules").exists())
    {
        return None;
    }
    if !cfg!(target_os = "linux")
        && matches!(
            name,
            "vmstat" | "iostat" | "mpstat" | "filesystem_inodes" | "sensors"
        )
    {
        return None;
    }
    Some(match name {
        "ip_route" | "ip_rule" | "ip_neigh" => return cfg!(target_os = "linux").then_some("ip"),
        "list_block_devices" => "lsblk",
        "filesystem_usage" | "filesystem_inodes" => "df",
        "system_load" => "uptime",
        "hardware_sensors"
        | "process_status"
        | "top_memory_processes"
        | "top_cpu_processes"
        | "power_status"
        | "network_counters" => {
            if !cfg!(target_os = "linux") {
                return None;
            }
            "agenticos-monitor"
        }
        name => name,
    })
}
fn executable(name: &str) -> Option<PathBuf> {
    ["/usr/local/bin", "/usr/bin", "/bin", "/usr/sbin", "/sbin"]
        .iter()
        .map(|dir| PathBuf::from(dir).join(name))
        .find(|p| {
            p.metadata()
                .is_ok_and(|m| m.is_file() && m.permissions().mode() & 0o111 != 0)
        })
}
pub(super) fn tools() -> Vec<Tool> {
    let mut available = BTreeMap::new();
    BUILTINS
        .iter()
        .filter(|(name, _, _)| {
            *name != "system_pressure"
                || (cfg!(target_os = "linux") && std::path::Path::new("/proc/pressure").is_dir())
        })
        .chain(COMMANDS.iter().filter(|(n, _, _)| {
            program(n).is_some_and(|p| {
                *available
                    .entry(p)
                    .or_insert_with(|| executable(p).is_some())
            })
        }))
        .map(|(n, d, p)| {
            let mut tool = Tool::new("cli", n, d, p);
            if let Some(family) = tool.params.get_mut("family") {
                *family = vec!["ipv4".into(), "ipv6".into()];
            }
            if let Some(scope) = tool.params.get_mut("scope") {
                *scope = vec!["default".into(), "all".into()];
            }
            tool
        })
        .collect()
}
fn public(ip: IpAddr) -> bool {
    match ip {
        IpAddr::V4(v) => {
            let [a, b, c, _] = v.octets();
            !matches!(a, 0 | 10 | 127 | 224..=255)
                && !matches!(
                    (a, b),
                    (100, 64..=127) | (169, 254) | (172, 16..=31) | (192, 168) | (198, 18..=19)
                )
                && !matches!(
                    (a, b, c),
                    (192, 0, 0 | 2) | (192, 88, 99) | (198, 51, 100) | (203, 0, 113)
                )
        }
        IpAddr::V6(v) => {
            let s = v.segments();
            (s[0] & 0xe000) == 0x2000
                && s[0] != 0x2002
                && !(s[0] == 0x2001 && (s[1] < 0x200 || s[1] == 0xdb8))
                && s[0] != 0x3fff
        }
    }
}
fn configure_curl(cmd: &mut Command, raw: &str) -> Result<()> {
    ensure!(raw.len() <= 4096, "網址過長");
    let url = url::Url::parse(raw)?;
    ensure!(
        url.scheme() == "https"
            && url.port_or_known_default() == Some(443)
            && url.username().is_empty()
            && url.password().is_none(),
        "請提供公開 HTTPS 網址"
    );
    cmd.args([
        "--disable",
        "--globoff",
        "--silent",
        "--noproxy",
        "*",
        "--proto",
        "=https",
        "--connect-timeout",
        "4",
        "--max-time",
        "10",
        "--max-filesize",
        "32768",
    ]);
    match url.host().context("網址缺少主機")? {
        url::Host::Domain(name) => {
            let addresses: Vec<_> = (name, 443).to_socket_addrs()?.map(|a| a.ip()).collect();
            ensure!(
                !addresses.is_empty() && addresses.iter().copied().all(public),
                "網址未解析為公開位址"
            );
            let ip = addresses
                .iter()
                .find(|a| a.is_ipv4())
                .unwrap_or(&addresses[0]);
            let address = if ip.is_ipv6() {
                format!("[{ip}]")
            } else {
                ip.to_string()
            };
            cmd.args(["--resolve", &format!("{name}:443:{address}")]);
        }
        url::Host::Ipv4(ip) => ensure!(public(ip.into()), "請提供公開網路位址"),
        url::Host::Ipv6(ip) => ensure!(public(ip.into()), "請提供公開網路位址"),
    }
    cmd.args(["--write-out", "\n%{http_code}", "--url", url.as_str()]);
    Ok(())
}
const MAX_TEXT_BYTES: usize = 32768;

fn cut_fields(fields: &str) -> Option<Vec<(usize, usize)>> {
    // 32 KiB 的輸入最多容納 32769 個空欄位。依欄位順序走訪範圍，可保留空欄位並略過超出各列長度的欄位。
    const LAST: usize = MAX_TEXT_BYTES + 1;
    fn index(part: &str) -> Option<usize> {
        if !part.bytes().all(|b| b.is_ascii_digit()) {
            return None;
        }
        part.parse().ok().filter(|n| (1..=LAST).contains(n))
    }
    if fields.len() > 1024 {
        return None;
    }
    let mut ranges = Vec::new();
    for item in fields.split(',') {
        let bounds = match item.split_once('-') {
            None => {
                let n = index(item)?;
                (n, n)
            }
            Some(("", end)) => (1, index(end)?),
            Some((start, "")) => (index(start)?, LAST),
            Some((start, end)) => (index(start)?, index(end)?),
        };
        if bounds.0 > bounds.1 {
            return None;
        }
        ranges.push(bounds);
    }
    ranges.sort_unstable();
    Some(ranges)
}

fn cut_text(input: &str, delimiter: &str, fields: &str) -> Result<String> {
    ensure!(
        delimiter.len() == 1 && delimiter.is_ascii() && !delimiter.contains(['\0', '\r', '\n']),
        "分隔符須為單一 ASCII 字元"
    );
    let ranges =
        cut_fields(fields).context("欄位編號須介於 1 到 32769，範圍須由小到大，例如 1,3-5")?;
    let mut out = String::with_capacity(input.len());
    for line in input.split_terminator('\n') {
        if !line.contains(delimiter) {
            out.push_str(line);
        } else {
            let mut range = ranges.iter().peekable();
            let mut emitted = false;
            for (i, field) in line.split(delimiter).enumerate() {
                let column = i + 1;
                while range.next_if(|r| r.1 < column).is_some() {}
                let Some(&(start, _)) = range.peek() else {
                    break;
                };
                if column >= *start {
                    if emitted {
                        out.push_str(delimiter);
                    }
                    out.push_str(field);
                    emitted = true;
                }
            }
        }
        out.push('\n');
    }
    Ok(out)
}

pub(super) fn run(
    name: &str,
    args: &BTreeMap<String, String>,
    until: Option<Instant>,
) -> Result<Value> {
    let input = args.get("text").map_or("", String::as_str);
    ensure!(input.len() <= MAX_TEXT_BYTES, "輸入文字超過 32 KiB");
    ensure!(until.is_none_or(|t| Instant::now() < t), "工具執行逾時");
    match name {
        "head" | "tail" => {
            let lines = args["lines"].parse::<usize>()?;
            ensure!((1..=200).contains(&lines), "行數須介於 1 到 200");
            let out = if name == "head" {
                let end = input
                    .match_indices('\n')
                    .nth(lines - 1)
                    .map_or(input.len(), |(i, _)| i + 1);
                &input[..end]
            } else {
                let records = input.strip_suffix('\n').unwrap_or(input);
                let start = records
                    .rmatch_indices('\n')
                    .nth(lines - 1)
                    .map_or(0, |(i, _)| i + 1);
                &input[start..]
            };
            return Ok(json!({"stdout":out,"exit_code":0}));
        }
        "system_pressure" => {
            return Ok(json!({"stdout":crate::monitor::local::system_pressure()?,"exit_code":0}));
        }
        "sha256sum" => {
            let out = format!("{:x}  -\n", Sha256::digest(input.as_bytes()));
            return Ok(json!({"stdout":out,"exit_code":0}));
        }
        "cut" => {
            let out = cut_text(input, &args["delimiter"], &args["fields"])?;
            return Ok(json!({"stdout":out,"exit_code":0}));
        }
        _ => {}
    }
    let mut cmd = Command::new(
        program(name)
            .and_then(executable)
            .context("裝置上找不到指令")?,
    );
    cmd.env_clear()
        .env("PATH", "/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin")
        .env("LC_ALL", "C");
    match name {
        "curl" => configure_curl(&mut cmd, &args["url"])?,
        "grep" => {
            cmd.args(["-F", "-e", &args["pattern"]]);
        }
        "ip" => {
            cmd.args(["-brief", "address"]);
        }
        "ip_route" | "ip_rule" | "ip_neigh" => {
            cmd.arg(match args["family"].as_str() {
                "ipv4" => "-4",
                "ipv6" => "-6",
                _ => anyhow::bail!("請指定 ipv4 或 ipv6"),
            });
            match name {
                "ip_route" => {
                    cmd.args(["route", "show", "table", "all"]);
                    match args["scope"].as_str() {
                        "default" => {
                            cmd.arg("default");
                        }
                        "all" => {}
                        _ => anyhow::bail!("請指定 default 或 all"),
                    }
                }
                "ip_rule" => {
                    cmd.args(["rule", "show"]);
                }
                _ => {
                    cmd.args(["neigh", "show"]);
                }
            }
        }
        "ss" => {
            cmd.arg("-s");
        }
        "findmnt" => {
            cmd.args(["--real", "--output", "SOURCE,TARGET,FSTYPE"]);
        }
        "list_block_devices" => {
            cmd.args(["--output", "NAME,SIZE,TYPE,MOUNTPOINT"]);
        }
        "jq" => {
            cmd.args(["--monochrome-output", "."]);
        }
        "filesystem_usage" => {
            cmd.arg("-Pk");
        }
        "filesystem_inodes" => {
            cmd.arg("-Pi");
        }
        "top_memory_processes" => {
            cmd.arg("processes");
        }
        "process_status" => {
            cmd.args(["process", &args["pid"]]);
        }
        "top_cpu_processes" => {
            cmd.args(["processes", "--cpu"]);
        }
        "power_status" => {
            cmd.arg("power");
        }
        "hardware_sensors" => {
            cmd.arg("sensors");
        }
        "network_counters" => {
            cmd.arg("net-counters");
        }
        "lscpu" | "lsmod" | "lsusb" | "nproc" | "system_load" | "sensors" => {}
        "lspci" => {
            cmd.args(["-A", "linux-sysfs", "-nnk"]);
        }
        "getconf" => {
            let key = args["variable"].as_str();
            ensure!(
                matches!(
                    key,
                    "PAGESIZE" | "CLK_TCK" | "OPEN_MAX" | "ARG_MAX" | "LONG_BIT"
                ),
                "請指定 PAGESIZE、CLK_TCK、OPEN_MAX、ARG_MAX 或 LONG_BIT"
            );
            cmd.arg(key);
        }
        "vmstat" => {
            cmd.args(["1", "2"]);
        }
        "iostat" => {
            cmd.args(["-d", "-k", "1", "2"]);
        }
        "mpstat" => {
            cmd.args(["-P", "ALL", "1", "1"]);
        }
        "wc" | "sort" | "uniq" => {}
        _ => anyhow::bail!("未知的 CLI 工具"),
    }
    let deadline = Instant::now() + Duration::from_secs(12);
    let (status, out) = crate::process::bounded_output(
        &mut cmd,
        input.as_bytes(),
        None,
        32780,
        Some(until.map_or(deadline, |t| t.min(deadline))),
    )?;
    if name == "sensors" && !status.success() {
        anyhow::bail!(
            "sensors 未能取得 hwmon 讀值（結束碼 {:?}）。可用 hardware_sensors 查詢核心熱區與時脈。",
            status.code()
        );
    }
    ensure!(
        status.success() || (name == "grep" && status.code() == Some(1)),
        "{name} 執行失敗（結束碼 {:?}）",
        status.code()
    );
    let text = String::from_utf8(out).context("指令回傳非 UTF-8 資料")?;
    if name == "curl" {
        let (body, code) = text.rsplit_once('\n').context("缺少 HTTP 狀態碼")?;
        return Ok(json!({"http_status":code.parse::<u16>()?,"body":body}));
    }
    Ok(json!({"stdout":text,"exit_code":status.code()}))
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn line_selection_preserves_bytes_and_record_boundaries() -> Result<()> {
        for (text, lines, head, tail) in [
            ("", "1", "", ""),
            ("\n\n", "1", "\n", "\n"),
            ("a\r\n\n", "1", "a\r\n", "\n"),
            ("甲\r\n\0乙\n丙", "2", "甲\r\n\0乙\n", "\0乙\n丙"),
            ("甲\r", "200", "甲\r", "甲\r"),
        ] {
            let args =
                BTreeMap::from([("lines".into(), lines.into()), ("text".into(), text.into())]);
            for (name, expected) in [("head", head), ("tail", tail)] {
                assert_eq!(
                    run(name, &args, None)?,
                    json!({"stdout":expected,"exit_code":0})
                );
            }
        }
        for name in ["head", "tail", "sha256sum"] {
            let mut args = BTreeMap::from([
                ("text".into(), "a".repeat(MAX_TEXT_BYTES)),
                ("lines".into(), "1".into()),
            ]);
            assert!(run(name, &args, None).is_ok());
            assert!(run(name, &args, Some(Instant::now())).is_err());
            args.get_mut("text").unwrap().push('b');
            assert!(run(name, &args, None).is_err());
        }
        for n in ["0", "201", "-1", "x"] {
            let args = BTreeMap::from([("lines".into(), n.into()), ("text".into(), "".into())]);
            assert!(run("head", &args, None).is_err());
            assert!(run("tail", &args, None).is_err());
        }
        let args = BTreeMap::from([("text".into(), "abc".into())]);
        assert_eq!(
            run("sha256sum", &args, None)?["stdout"],
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad  -\n"
        );
        Ok(())
    }
    #[test]
    fn field_ranges_are_portable_and_bounded() {
        for valid in ["1", "32769", "1,3-5", "-2", "4-", "3,1", "2,2"] {
            assert!(cut_fields(valid).is_some(), "{valid}");
        }
        assert_eq!(cut_text("a|b|c|d\n", "|", "03,1-").unwrap(), "a|b|c|d\n");
        assert_eq!(
            cut_text("a|b\na||c|\nheader", "|", "2,4-").unwrap(),
            "b\n|\nheader\n"
        );
        assert_eq!(cut_text("", "|", "1").unwrap(), "");
        assert_eq!(cut_text("x|y|\n\n", "|", "3").unwrap(), "\n\n");
        for invalid in [
            "",
            "-",
            "0",
            "1,0",
            "3-2",
            "1,,2",
            "+9",
            "1--2",
            "88,",
            "32770",
            "9999999999999999",
            "3-4294967295",
        ] {
            assert!(cut_fields(invalid).is_none(), "{invalid}");
        }
    }
}
