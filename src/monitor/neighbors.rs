//! 逐筆讀取 Linux 已建立的 ARP 與 IPv6 鄰居快取。
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{
    net::IpAddr,
    process::Command,
    time::{Duration, Instant},
};

#[derive(Clone, Copy)]
pub enum Family {
    All,
    Ipv4,
    Ipv6,
}

impl Family {
    pub fn parse(value: &str) -> Result<Self> {
        Ok(match value {
            "all" => Self::All,
            "ipv4" => Self::Ipv4,
            "ipv6" => Self::Ipv6,
            _ => bail!("請指定 all、ipv4 或 ipv6"),
        })
    }
}

#[derive(Debug, PartialEq, Eq, Serialize)]
pub struct Entry {
    pub address: IpAddr,
    pub interface: String,
    pub link_address: Option<String>,
    pub state: Option<&'static str>,
}

fn parse(line: &str) -> Result<Entry> {
    let mut fields = line.split_ascii_whitespace();
    let address = fields.next().context("鄰居快取缺少位址")?.parse()?;
    ensure!(fields.next() == Some("dev"), "鄰居快取缺少網路介面");
    let interface = fields.next().context("鄰居快取缺少網路介面名稱")?;
    ensure!(
        interface.len() < libc::IFNAMSIZ && !interface.chars().any(char::is_control),
        "鄰居快取的網路介面名稱不符"
    );
    let mut entry = Entry {
        address,
        interface: interface.into(),
        link_address: None,
        state: None,
    };
    while let Some(field) = fields.next() {
        match field {
            "lladdr" => {
                let address = fields.next().context("鄰居快取缺少鏈路層位址")?;
                ensure!(
                    address.len() < 120
                        && address.split(':').all(|byte| {
                            byte.len() == 2 && byte.bytes().all(|b| b.is_ascii_hexdigit())
                        }),
                    "鄰居快取的鏈路層位址不符"
                );
                entry.link_address = Some(address.into());
            }
            _ => {
                const STATES: [&str; 9] = [
                    "NONE",
                    "INCOMPLETE",
                    "REACHABLE",
                    "STALE",
                    "DELAY",
                    "PROBE",
                    "FAILED",
                    "NOARP",
                    "PERMANENT",
                ];
                if let Some(state) = STATES.into_iter().find(|state| *state == field) {
                    entry.state = Some(state);
                }
            }
        }
    }
    Ok(entry)
}

pub fn read(family: Family, mut emit: impl FnMut(Entry) -> Result<()>) -> Result<()> {
    let executable = crate::process::executable("ip").context("找不到系統的 ip 指令")?;
    let mut command = Command::new(executable);
    command.env("LC_ALL", "C").arg("-o");
    match family {
        Family::All => {}
        Family::Ipv4 => {
            command.arg("-4");
        }
        Family::Ipv6 => {
            command.arg("-6");
        }
    }
    command.args(["neigh", "show"]);
    crate::process::stop_with_parent(&mut command);
    let mut line = Vec::new();
    let status = crate::process::observe_output(
        &mut command,
        &[],
        None,
        1024 * 1024,
        Some(Instant::now() + Duration::from_secs(3)),
        |chunk| {
            for part in chunk.split_inclusive(|byte| *byte == b'\n') {
                ensure!(line.len() + part.len() <= 512, "鄰居快取超過單列大小上限");
                line.extend_from_slice(part);
                if part.ends_with(b"\n") {
                    let text = std::str::from_utf8(&line)?.trim();
                    if !text.is_empty() {
                        emit(parse(text)?)?;
                    }
                    line.clear();
                }
            }
            Ok(())
        },
    )?;
    ensure!(status.success(), "ip neigh show 執行失敗（{status}）");
    ensure!(line.is_empty(), "鄰居快取查詢中斷");
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::parse;

    #[test]
    fn parses_ipv4_and_ipv6_without_requiring_a_link_address() {
        let reachable = parse("192.0.2.3 dev eth0 lladdr 02:00:00:00:00:03 REACHABLE").unwrap();
        assert!(reachable.address.is_ipv4());
        assert_eq!(reachable.interface, "eth0");
        assert_eq!(reachable.link_address.as_deref(), Some("02:00:00:00:00:03"));
        assert_eq!(reachable.state, Some("REACHABLE"));

        let unresolved = parse("fe80::4 dev wlan0 router INCOMPLETE").unwrap();
        assert!(unresolved.address.is_ipv6());
        assert_eq!(unresolved.interface, "wlan0");
        assert_eq!(unresolved.link_address, None);
        assert_eq!(unresolved.state, Some("INCOMPLETE"));
        assert!(parse("fe80::5 dev wlan0 lladdr zz:01").is_err());
    }
}
