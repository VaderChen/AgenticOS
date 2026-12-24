//! 桌面、終端機與 Agent 共用的單一目的地路由診斷。
use crate::network::host_lookup::{probe_address, probe_target};
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    process::Command,
    sync::atomic::AtomicBool,
    time::{Duration, Instant},
};

pub const MAX_HOPS: usize = 24;

#[derive(PartialEq, Eq, Serialize)]
pub struct Hop {
    pub number: usize,
    pub address: Option<String>,
    pub round_trip_us: Option<u64>,
    pub annotation: Option<String>,
}

impl Hop {
    pub fn milliseconds(&self) -> Option<String> {
        let value = self.round_trip_us?;
        Some(format!("{}.{:03}", value / 1000, value % 1000))
    }
}

#[derive(Serialize)]
pub struct Report {
    pub hostname: String,
    pub address: String,
    pub reached_destination: bool,
    pub hops: Vec<Hop>,
}

pub enum Event<'a> {
    Target(&'a str),
    Progress(&'a Hop),
    Hop(&'a Hop),
}

fn parse_hop(line: &str, expected: usize) -> Result<Hop> {
    let mut fields = line.split_ascii_whitespace();
    let number = fields.next().context("缺少路由跳數")?.parse::<usize>()?;
    ensure!(
        number == expected && number <= MAX_HOPS,
        "路由跳數不連續或超出上限"
    );
    let address = fields.next().context("缺少路由位址")?;
    if address == "*" {
        ensure!(fields.next().is_none(), "未回覆的路由格式錯誤");
        return Ok(Hop {
            number,
            address: None,
            round_trip_us: None,
            annotation: None,
        });
    }
    ensure!(probe_address(address).is_some(), "路由回傳非數字位址");
    let ms = fields.next().context("缺少往返時間")?.parse::<f64>()?;
    ensure!(
        (0.0..=60_000.0).contains(&ms) && fields.next() == Some("ms"),
        "路由往返時間格式錯誤"
    );
    let annotation = if let Some(note) = fields.next() {
        let code = note.strip_prefix('!').context("無效的路由註記")?;
        ensure!(
            (1..=12).contains(&code.len())
                && code
                    .bytes()
                    .all(|c| c.is_ascii_alphanumeric() || matches!(c, b'<' | b'>' | b'-')),
            "無效的路由註記"
        );
        Some(note.to_owned())
    } else {
        None
    };
    ensure!(fields.next().is_none(), "路由回覆欄位過多");
    Ok(Hop {
        number,
        address: Some(address.to_owned()),
        round_trip_us: Some((ms * 1000.0).round() as u64),
        annotation,
    })
}

pub fn run(
    hostname: &str,
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
    mut event: impl FnMut(Event<'_>) -> Result<()>,
) -> Result<Report> {
    let limit = Instant::now() + Duration::from_secs(30);
    let deadline = until.map_or(limit, |other| other.min(limit));
    let (hostname, address) = probe_target(hostname, deadline, stop)?;
    let ip = probe_address(&address).context("找不到可用的數字位址")?;
    let traceroute =
        crate::process::executable("traceroute").context("找不到系統 traceroute 指令")?;
    let mut command = Command::new(traceroute);
    command
        .env_clear()
        .env("PATH", "/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin")
        .env("LC_ALL", "C")
        .args([
            if ip.is_ipv4() { "-4" } else { "-6" },
            "-n",
            "-q",
            "1",
            "-m",
        ])
        .arg(MAX_HOPS.to_string())
        .args(["-w", "1"])
        .arg(&address);
    crate::process::stop_with_parent(&mut command);
    event(Event::Target(&address))?;
    let mut hops = Vec::new();
    let mut line = Vec::new();
    let mut preview = None;
    let status =
        crate::process::observe_output(&mut command, &[], stop, 8192, Some(deadline), |bytes| {
            for part in bytes.split_inclusive(|byte| *byte == b'\n') {
                ensure!(line.len() + part.len() <= 320, "路由回覆超過單列大小上限");
                line.extend_from_slice(part);
                if part.last() != Some(&b'\n') {
                    continue;
                }
                let text = std::str::from_utf8(&line)?.trim();
                if !text.is_empty() && !text.starts_with("traceroute to ") {
                    let hop = parse_hop(text, hops.len() + 1)?;
                    event(Event::Hop(&hop))?;
                    hops.push(hop);
                }
                line.clear();
                preview = None;
            }
            // 套件的 traceroute 先更新輸出，下一跳開始時才補上分隔換行。
            // 先顯示能完整解讀的欄位，最終紀錄仍等待完整一列。
            if let Ok(text) = std::str::from_utf8(&line)
                && let Ok(hop) = parse_hop(text, hops.len() + 1)
                && preview.as_ref() != Some(&hop)
            {
                event(Event::Progress(&hop))?;
                preview = Some(hop);
            }
            Ok(())
        })?;
    ensure!(
        status.success() && line.is_empty() && !hops.is_empty(),
        "路由追蹤無法完成"
    );
    let reached_destination = hops.last().is_some_and(|hop| {
        hop.annotation.is_none() && hop.address.as_deref().and_then(probe_address) == Some(ip)
    });
    Ok(Report {
        hostname,
        address,
        reached_destination,
        hops,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_hops_timeouts_scoped_ipv6_and_router_annotations() -> Result<()> {
        let first = parse_hop(" 1  192.0.2.1  0.274 ms", 1)?;
        assert_eq!(first.round_trip_us, Some(274));
        assert!(parse_hop(" 2  *", 2)?.address.is_none());
        let third = parse_hop(" 3  fe80::1%eth0  12.625 ms !X", 3)?;
        assert_eq!(third.address.as_deref(), Some("fe80::1%eth0"));
        assert_eq!(third.annotation.as_deref(), Some("!X"));
        for invalid in [
            "1 *",
            "2 * extra",
            "2 --bad 0.50 ms",
            "2 192.0.2.1 NaN ms",
            "2 192.0.2.1 2.00 ms !|",
        ] {
            assert!(parse_hop(invalid, 2).is_err(), "{invalid}");
        }
        Ok(())
    }
}
