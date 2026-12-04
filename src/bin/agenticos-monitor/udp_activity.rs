//! 取樣目前網路命名空間的 IPv4、IPv6 UDP 傳輸與丟棄。
use super::protocol_counters::{
    Activity, Counts, compare, parse_paired, parse_prefixed, read_counts,
};
use anyhow::{Result, ensure};
use serde::Serialize;
use std::time::{Duration, Instant};

const UDP: &[&str] = &[
    "InDatagrams",
    "OutDatagrams",
    "NoPorts",
    "InErrors",
    "RcvbufErrors",
    "SndbufErrors",
    "InCsumErrors",
    "IgnoredMulti",
    "MemErrors",
];

struct Snapshot {
    ipv4: Result<Counts>,
    ipv6: Result<Counts>,
}

fn snapshot() -> Snapshot {
    Snapshot {
        ipv4: read_counts("/proc/net/snmp", "Udp", UDP, parse_paired),
        ipv6: read_counts("/proc/net/snmp6", "Udp6", UDP, parse_prefixed),
    }
}

#[derive(Serialize)]
struct Family {
    counters: Option<Activity>,
    error: Option<String>,
}

impl Family {
    fn from_samples(before: Result<Counts>, after: Result<Counts>) -> Self {
        Self {
            counters: after
                .as_ref()
                .ok()
                .map(|current| compare(current, before.as_ref().ok())),
            error: after
                .err()
                .or_else(|| before.err())
                .map(|error| format!("{error:#}")),
        }
    }
}

#[derive(Serialize)]
struct Report {
    scope: &'static str,
    sample_ms: u128,
    ipv4: Family,
    ipv6: Family,
}

fn measure() -> Result<Report> {
    let before = snapshot();
    ensure!(
        before.ipv4.is_ok() || before.ipv6.is_ok(),
        "無法取樣 UDP 計數（IPv4: {:#}；IPv6: {:#}）",
        before.ipv4.as_ref().unwrap_err(),
        before.ipv6.as_ref().unwrap_err()
    );
    let started = Instant::now();
    std::thread::sleep(Duration::from_secs(1));
    let after = snapshot();
    Ok(Report {
        scope: "current_network_namespace",
        sample_ms: started.elapsed().as_millis(),
        ipv4: Family::from_samples(before.ipv4, after.ipv4),
        ipv6: Family::from_samples(before.ipv6, after.ipv6),
    })
}

pub(super) fn print(json: bool) -> Result<()> {
    let report = measure()?;
    if json {
        println!("{}", serde_json::to_string(&report)?);
        return Ok(());
    }
    let number = |value: Option<u64>| value.map_or_else(|| "—".into(), |n| n.to_string());
    println!("目前網路命名空間，取樣 {} 毫秒", report.sample_ms);
    for (label, prefix, family) in [("IPv4", "Udp", report.ipv4), ("IPv6", "Udp6", report.ipv6)] {
        println!("{label} UDP");
        if let Some(counters) = family.counters {
            println!("計數\t累計\t區間增加");
            for (name, counter) in counters {
                println!(
                    "{prefix}{name}\t{}\t{}",
                    number(counter.total),
                    number(counter.increase)
                );
            }
        }
        if let Some(error) = family.error {
            println!("讀取狀態\t{error}");
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_ipv4_and_ipv6_without_merging_protocols_or_inventing_deltas() -> Result<()> {
        let v4 = parse_paired(
            "UdpLite: InDatagrams\nUdpLite: 500\nUdp: NoPorts InDatagrams\nUdp: 2 40\n",
            "Udp",
            UDP,
        )?;
        let v6 = parse_prefixed(
            "UdpLite6InDatagrams 51\nUdp6InDatagrams 7\nUdp6NoPorts 0\n",
            "Udp6",
            UDP,
        )?;
        assert_eq!(v4["InDatagrams"], Some(40));
        assert_eq!(v6["InDatagrams"], Some(7));
        assert_eq!(v6["RcvbufErrors"], None);
        assert!(parse_prefixed("Udp6NoPorts 1\nUdp6NoPorts 1\n", "Udp6", UDP).is_err());
        assert!(parse_prefixed("Udp6NoPorts\n", "Udp6", UDP).is_err());

        let later = parse_prefixed(
            "Udp6NoPorts 0\nUdp6InDatagrams 1\nUdp6RcvbufErrors 2\n",
            "Udp6",
            UDP,
        )?;
        let family = Family::from_samples(Ok(v6), Ok(later.clone()));
        let counters = family.counters.unwrap();
        assert_eq!(counters["NoPorts"].increase, Some(0));
        assert_eq!(counters["InDatagrams"].increase, None);
        assert_eq!(counters["RcvbufErrors"].increase, None);
        let partial = Family::from_samples(Err(anyhow::anyhow!("IPv6 尚未提供")), Ok(later));
        assert!(partial.error.is_some());
        assert_eq!(partial.counters.unwrap()["RcvbufErrors"].total, Some(2));
        let absent = Family::from_samples(Ok(v4), Err(anyhow::anyhow!("無法讀取")));
        assert!(absent.counters.is_none() && absent.error.is_some());
        Ok(())
    }
}
