//! 由 Linux 查詢指定目的位址的輸出路由。
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    fmt,
    io::Write,
    net::IpAddr,
    process::Command,
    sync::atomic::AtomicBool,
    time::{Duration, Instant},
};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum RouteError {
    InvalidDestination,
    NoRoute,
}

impl fmt::Display for RouteError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(match self {
            Self::InvalidDestination => "請提供單一 IPv4 或 IPv6 位址",
            Self::NoRoute => "核心找不到前往這個位址的路由",
        })
    }
}

impl std::error::Error for RouteError {}

#[derive(Debug, Serialize)]
pub struct RouteDecision {
    pub destination: IpAddr,
    pub interface: String,
    pub source: Option<IpAddr>,
    pub gateway: Option<IpAddr>,
    pub table: Option<String>,
    pub metric: Option<u32>,
    pub route_type: String,
}

pub struct Report {
    pub stdout: String,
    pub route: RouteDecision,
}

fn parse(destination: IpAddr, stdout: &str) -> Result<RouteDecision> {
    let line = stdout
        .lines()
        .find(|line| !line.trim().is_empty())
        .unwrap_or("");
    let mut words = line.split_ascii_whitespace();
    let first = words.next().unwrap_or("");
    let (kind, address) = if first.parse::<IpAddr>().is_ok() {
        ("unicast", first)
    } else {
        (first, words.next().unwrap_or(""))
    };
    ensure!(
        address.parse::<IpAddr>().ok() == Some(destination),
        "ip 回傳的目的位址不符"
    );
    let (mut interface, mut source, mut gateway, mut table, mut metric) =
        (None, None, None, None, None);
    while let Some(key) = words.next() {
        match key {
            "dev" => interface = words.next(),
            "src" | "prefsrc" => source = Some(words.next().context("ip 缺少來源位址")?.parse()?),
            "via" => {
                let address = match words.next() {
                    Some("inet" | "inet6") => words.next(),
                    value => value,
                };
                gateway = Some(address.context("ip 缺少閘道位址")?.parse()?);
            }
            "table" => table = words.next(),
            "metric" => metric = Some(words.next().context("ip 缺少路由度量")?.parse()?),
            "from" | "uid" | "proto" | "pref" | "mark" | "nhid" | "scope" | "tos" => {
                words.next();
            }
            _ => {}
        }
    }
    fn wire_field(s: &str) -> bool {
        s.len() < 80 && !s.bytes().any(|byte| byte.is_ascii_control())
    }
    let interface = interface
        .filter(|s| wire_field(s))
        .context("ip 缺少可用的網路介面")?;
    Ok(RouteDecision {
        destination,
        interface: interface.into(),
        source,
        gateway,
        table: table.filter(|s| wire_field(s)).map(str::to_owned),
        metric,
        route_type: kind.into(),
    })
}

pub fn lookup(input: &str, until: Option<Instant>, stop: Option<&AtomicBool>) -> Result<Report> {
    let destination: IpAddr = input.parse().map_err(|_| RouteError::InvalidDestination)?;
    let executable = crate::process::executable("ip").context("找不到系統的 ip 指令")?;
    let family = if destination.is_ipv4() { "-4" } else { "-6" };
    let mut command = Command::new(executable);
    command
        .env("LC_ALL", "C")
        .args([family, "route", "get"])
        .arg(destination.to_string());
    crate::process::stop_with_parent(&mut command);
    let deadline = Instant::now() + Duration::from_secs(3);
    let (status, stdout, stderr) = crate::process::bounded_output_with_stderr(
        &mut command,
        stop,
        4096,
        until.map_or(deadline, |end| end.min(deadline)),
    )?;
    if !status.success() {
        let error = String::from_utf8_lossy(&stderr);
        if [
            "Network is unreachable",
            "Network unreachable",
            "No route to host",
            "Host is unreachable",
            "Host unreachable",
        ]
        .iter()
        .any(|message| error.contains(message))
        {
            return Err(RouteError::NoRoute.into());
        }
        anyhow::bail!("ip route get 執行失敗（結束碼 {:?}）", status.code());
    }
    let stdout = String::from_utf8(stdout)?;
    let route = parse(destination, &stdout)?;
    Ok(Report { route, stdout })
}

pub enum TableFormat {
    Text,
    Json,
    UiEvents,
}

pub fn write_table(family: &str, format: TableFormat, out: &mut impl Write) -> Result<()> {
    let family = match family {
        "ipv4" => "-4",
        "ipv6" => "-6",
        _ => anyhow::bail!("請指定 ipv4 或 ipv6"),
    };
    let executable = crate::process::executable("ip").context("找不到系統的 ip 指令")?;
    let mut command = Command::new(executable);
    command.env("LC_ALL", "C").arg(family);
    command.arg(match format {
        TableFormat::Json => "-json",
        TableFormat::Text | TableFormat::UiEvents => "-oneline",
    });
    command.args(["route", "show", "table", "all"]);
    crate::process::stop_with_parent(&mut command);
    let deadline = Some(Instant::now() + Duration::from_secs(3));
    let limit = 4 * 1024 * 1024;
    if !matches!(format, TableFormat::UiEvents) {
        let (status, output) =
            crate::process::bounded_output(&mut command, &[], None, limit, deadline)?;
        ensure!(status.success(), "ip route show 執行失敗（結束碼 {:?}）", status.code());
        out.write_all(&output)?;
        return Ok(());
    }

    let mut events = TableEvents::default();
    let status = crate::process::observe_output(&mut command, &[], None, limit, deadline, |bytes| {
        events.receive(bytes, out)
    })?;
    ensure!(status.success(), "ip route show 執行失敗（結束碼 {:?}）", status.code());
    events.row(out)?;
    writeln!(out, "END\t{}", u8::from(events.limited))?;
    Ok(())
}

#[derive(Default)]
struct TableEvents {
    line: Vec<u8>,
    count: usize,
    limited: bool,
}

impl TableEvents {
    // 桌面診斷清單與剪貼簿可容納的項目數及欄寬。
    const ROWS: usize = 64;
    const BYTES: usize = 255;

    fn receive(&mut self, bytes: &[u8], out: &mut impl Write) -> Result<()> {
        for &byte in bytes {
            if byte == b'\n' {
                self.row(out)?;
            } else if self.line.len() < Self::BYTES {
                self.line.push(byte);
            } else {
                self.limited = true;
            }
        }
        Ok(())
    }

    fn row(&mut self, out: &mut impl Write) -> Result<()> {
        let line = String::from_utf8_lossy(&self.line);
        if !line.trim().is_empty() {
            if self.count == Self::ROWS {
                self.limited = true;
            } else {
                let mut text = String::with_capacity(line.len());
                for ch in line.trim().chars() {
                    let ch = if ch.is_control() { ' ' } else { ch };
                    if text.len() + ch.len_utf8() > Self::BYTES {
                        self.limited = true;
                        break;
                    }
                    text.push(ch);
                }
                writeln!(out, "ENTRY\t{text}")?;
                out.flush()?;
                self.count += 1;
            }
        }
        self.line.clear();
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn routing_events_keep_complete_fields_and_bound_the_display() -> Result<()> {
        let mut events = TableEvents::default();
        let mut bytes = Vec::new();
        events.receive(b"default via 192.0.2.1\tdev eth0", &mut bytes)?;
        assert!(bytes.is_empty());
        events.receive(b"\nlocal ::1 dev lo table local\n", &mut bytes)?;
        assert_eq!(
            bytes,
            b"ENTRY\tdefault via 192.0.2.1 dev eth0\nENTRY\tlocal ::1 dev lo table local\n"
        );
        let long = format!("2001:db8::1 {}\n", "網".repeat(260));
        events.receive(long.as_bytes(), &mut bytes)?;
        assert!(events.limited);
        for _ in 0..TableEvents::ROWS {
            events.receive(b"192.0.2.1 dev lo\n", &mut bytes)?;
        }
        let entries = std::str::from_utf8(&bytes)?;
        assert_eq!(entries.lines().count(), TableEvents::ROWS);
        assert!(entries.lines().all(|entry| entry.len() <= TableEvents::BYTES + 6));
        Ok(())
    }

    #[test]
    fn parses_dual_stack_gateway_and_keeps_keyword_interface_names() -> Result<()> {
        let v4 = parse(
            "192.0.2.1".parse()?,
            "192.0.2.1 via inet6 fe80::1 dev src table 42 src 10.0.0.2 uid 1000\n    cache\n",
        )?;
        assert_eq!(v4.gateway, Some("fe80::1".parse()?));
        assert_eq!(v4.interface, "src");
        assert_eq!(v4.source, Some("10.0.0.2".parse()?));
        assert_eq!(v4.table.as_deref(), Some("42"));
        let v6 = parse(
            "::1".parse()?,
            "local ::1 from :: dev lo table local proto kernel src ::1 metric 0 pref medium\n",
        )?;
        assert_eq!(v6.route_type, "local");
        assert_eq!(v6.source, Some("::1".parse()?));
        assert_eq!(v6.metric, Some(0));
        assert_eq!(v6.gateway, None);
        Ok(())
    }
}
