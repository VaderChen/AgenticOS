//! 終端機、Agent 與網路面板共用的單一主機連通測試。
use crate::host_lookup::{self, LookupError};
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    net::IpAddr,
    process::Command,
    sync::atomic::{AtomicBool, Ordering},
    time::{Duration, Instant},
};

const PROBES: usize = 4;
const INTERVAL: Duration = Duration::from_secs(1);

#[derive(Serialize)]
pub struct Probe {
    pub round_trip_us: Option<u64>,
    pub less_than: bool,
}

impl Probe {
    pub fn milliseconds(&self) -> Option<String> {
        let us = self.round_trip_us?;
        let prefix = if self.less_than { "<" } else { "" };
        Some(format!("{prefix}{}.{:03}", us / 1000, us % 1000))
    }
}

#[derive(Serialize)]
pub struct Report {
    pub hostname: String,
    pub address: String,
    pub sent: usize,
    pub received: usize,
    pub probes: Vec<Probe>,
}

pub enum Event<'a> {
    Address(&'a str),
    Probe(&'a Probe),
}

fn parse_probe(success: bool, output: &[u8]) -> Result<Probe> {
    let output = std::str::from_utf8(output)?;
    if success {
        for line in output.lines().filter(|line| line.contains("bytes from ")) {
            for item in line.split_ascii_whitespace() {
                let Some((number, less_than)) = item
                    .strip_prefix("time=")
                    .map(|s| (s, false))
                    .or_else(|| item.strip_prefix("time<").map(|s| (s, true)))
                else {
                    continue;
                };
                let ms = number.parse::<f64>().context("無法讀取 Ping 延遲")?;
                ensure!((0.0..=2_000.0).contains(&ms), "Ping 延遲超出測試範圍");
                return Ok(Probe {
                    round_trip_us: Some((ms * 1000.0).round() as u64),
                    less_than,
                });
            }
        }
    } else if output.lines().any(|line| {
        line.starts_with("1 packets transmitted, 0 received,")
            || line.starts_with("1 packets transmitted, 0 packets received,")
    }) {
        return Ok(Probe {
            round_trip_us: None,
            less_than: false,
        });
    }
    anyhow::bail!("Ping 無法完成。請檢查路由、系統工具及目前帳號的 ICMP 權限");
}

fn check(deadline: Instant, stop: Option<&AtomicBool>) -> Result<()> {
    ensure!(
        !stop.is_some_and(|flag| flag.load(Ordering::Acquire)),
        crate::fault("interrupted")
    );
    ensure!(Instant::now() < deadline, "連通測試逾時");
    Ok(())
}

pub fn run(
    host: &str,
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
    mut event: impl FnMut(Event<'_>) -> Result<()>,
) -> Result<Report> {
    let host = host_lookup::resolver_hostname(host).map_err(|_| LookupError::InvalidHost)?;
    let now = Instant::now();
    let limit = now + Duration::from_secs(11);
    let deadline = until.map_or(limit, |other| limit.min(other));
    check(deadline, stop)?;
    let ping = crate::process::executable("ping").context("找不到系統 Ping 指令")?;
    let address = if host.parse::<IpAddr>().is_ok() {
        host.clone()
    } else {
        let lookup_deadline = deadline.min(now + Duration::from_secs(4));
        host_lookup::lookup(&host, Some(lookup_deadline), stop)?
            .addresses
            .into_iter()
            .find(|address| {
                address.parse::<IpAddr>().is_ok()
                    || address.split_once('%').is_some_and(|(ip, zone)| {
                        ip.parse::<std::net::Ipv6Addr>().is_ok()
                            && !zone.is_empty()
                            && zone.bytes().all(|c| {
                                c.is_ascii_alphanumeric() || matches!(c, b'_' | b'.' | b'-')
                            })
                    })
            })
            .ok_or(LookupError::NoAddresses)?
    };
    event(Event::Address(&address))?;
    let mut command = Command::new(ping);
    command
        .env_clear()
        .env("PATH", "/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin")
        .env("LC_ALL", "C")
        .args(["-n", "-c", "1", "-W", "1", "-w", "2"])
        .arg(&address);
    crate::process::stop_with_parent(&mut command);

    let mut probes = Vec::with_capacity(PROBES);
    let mut received = 0;
    for index in 0..PROBES {
        check(deadline, stop)?;
        let start = Instant::now();
        let (status, output) = crate::process::bounded_output(
            &mut command,
            &[],
            stop,
            4096,
            Some(deadline.min(start + Duration::from_secs(3))),
        )?;
        let probe = parse_probe(status.success(), &output)?;
        received += usize::from(probe.round_trip_us.is_some());
        event(Event::Probe(&probe))?;
        probes.push(probe);
        if index + 1 < PROBES {
            let resume = (start + INTERVAL).min(deadline);
            let quantum = if stop.is_some() {
                Duration::from_millis(25)
            } else {
                INTERVAL
            };
            while Instant::now() < resume {
                check(deadline, stop)?;
                std::thread::sleep(
                    resume
                        .saturating_duration_since(Instant::now())
                        .min(quantum),
                );
            }
        }
    }
    Ok(Report {
        hostname: host,
        address,
        sent: probes.len(),
        received,
        probes,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn distinguishes_echo_replies_timeouts_and_command_errors() -> Result<()> {
        let busybox = b"64 bytes from 127.0.0.1: seq=0 ttl=64 time=0.052 ms\n";
        assert_eq!(parse_probe(true, busybox)?.round_trip_us, Some(52));
        let iputils = b"64 bytes from ::1: icmp_seq=1 ttl=64 time<1 ms\n";
        assert_eq!(
            parse_probe(true, iputils)?.milliseconds().as_deref(),
            Some("<1.000")
        );
        for lost in [
            "1 packets transmitted, 0 packets received, 100% packet loss\n",
            "1 packets transmitted, 0 received, 100% packet loss, time 0ms\n",
        ] {
            assert!(parse_probe(false, lost.as_bytes())?.round_trip_us.is_none());
        }
        assert!(parse_probe(false, b"ping: operation not permitted\n").is_err());
        Ok(())
    }
}
