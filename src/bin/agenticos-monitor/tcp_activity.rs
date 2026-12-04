//! 取樣目前網路命名空間的 TCP 協定計數。
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    collections::BTreeMap,
    fs,
    time::{Duration, Instant},
};

const TCP: &[&str] = &[
    "ActiveOpens",
    "PassiveOpens",
    "AttemptFails",
    "EstabResets",
    "CurrEstab",
    "InSegs",
    "OutSegs",
    "RetransSegs",
    "InErrs",
    "OutRsts",
];
const TCP_EXT: &[&str] = &[
    "ListenOverflows",
    "ListenDrops",
    "TCPSynRetrans",
    "TCPTimeouts",
    "TCPAbortOnTimeout",
    "TCPBacklogDrop",
    "TCPRcvQDrop",
];
type Counts = BTreeMap<&'static str, Option<u64>>;

fn parse(text: &str, group: &str, fields: &[&'static str]) -> Result<Counts> {
    let mut rows = text
        .lines()
        .filter_map(|line| line.strip_prefix(group)?.strip_prefix(':'));
    let names = rows.next().context("核心未提供指定的 TCP 表格")?;
    let values = rows.next().context("TCP 表格缺少數值列")?;
    let names = names.split_ascii_whitespace();
    let values = values.split_ascii_whitespace();
    ensure!(
        rows.next().is_none() && names.clone().count() == values.clone().count(),
        "TCP 表格的欄名與數值列無法配對"
    );
    let mut result: Counts = fields.iter().map(|&name| (name, None)).collect();
    for (key, value) in names.zip(values) {
        if let Some(count) = result.get_mut(key) {
            ensure!(count.is_none(), "TCP 欄位 {key} 重複");
            *count = Some(
                value
                    .parse()
                    .with_context(|| format!("TCP 欄位 {key} 格式無效"))?,
            );
        }
    }
    ensure!(
        result.values().any(Option::is_some),
        "TCP 表格缺少可辨識的欄位"
    );
    Ok(result)
}

fn read_table(path: &str, group: &str, fields: &[&'static str]) -> Result<Counts> {
    let text = fs::read_to_string(path).with_context(|| format!("無法讀取 {path}"))?;
    parse(&text, group, fields).with_context(|| format!("無法解讀 {path} 的 {group} 統計"))
}

struct Snapshot {
    tcp: Counts,
    tcp_ext: Result<Counts>,
}

fn snapshot() -> Result<Snapshot> {
    Ok(Snapshot {
        tcp: read_table("/proc/net/snmp", "Tcp", TCP)?,
        tcp_ext: read_table("/proc/net/netstat", "TcpExt", TCP_EXT),
    })
}

#[derive(Serialize)]
struct Counter {
    total: Option<u64>,
    increase: Option<u64>,
}
type Activity = BTreeMap<&'static str, Counter>;

fn compare(current: &Counts, previous: Option<&Counts>) -> Activity {
    current
        .iter()
        .filter(|(name, _)| **name != "CurrEstab")
        .map(|(&name, &total)| {
            // 計數回落時無法分辨核心重置與舊核心回捲，僅保留本次總數。
            let earlier = previous.and_then(|counts| counts.get(name).copied().flatten());
            let increase = total
                .zip(earlier)
                .and_then(|(new, old)| new.checked_sub(old));
            (name, Counter { total, increase })
        })
        .collect()
}

#[derive(Serialize)]
struct Report {
    scope: &'static str,
    sample_ms: u128,
    current_established: Option<u64>,
    tcp: Activity,
    tcp_ext: Option<Activity>,
    tcp_ext_error: Option<String>,
}

fn measure() -> Result<Report> {
    let before = snapshot()?;
    let started = Instant::now();
    std::thread::sleep(Duration::from_secs(1));
    let after = snapshot()?;
    Ok(Report {
        scope: "current_network_namespace",
        sample_ms: started.elapsed().as_millis(),
        current_established: after.tcp["CurrEstab"],
        tcp: compare(&after.tcp, Some(&before.tcp)),
        tcp_ext: after
            .tcp_ext
            .as_ref()
            .ok()
            .map(|current| compare(current, before.tcp_ext.as_ref().ok())),
        tcp_ext_error: after
            .tcp_ext
            .as_ref()
            .err()
            .or_else(|| before.tcp_ext.as_ref().err())
            .map(|e| format!("{e:#}")),
    })
}

pub(super) fn print(json: bool) -> Result<()> {
    let report = measure()?;
    if json {
        println!("{}", serde_json::to_string(&report)?);
    } else {
        let number = |v: Option<u64>| v.map_or_else(|| "—".into(), |n| n.to_string());
        println!("目前網路命名空間，取樣 {} 毫秒", report.sample_ms);
        println!(
            "目前已建立的連線（TcpCurrEstab）\t{}",
            number(report.current_established)
        );
        println!("計數\t累計\t區間增加");
        for (prefix, counters) in [("Tcp", Some(report.tcp)), ("TcpExt", report.tcp_ext)] {
            if let Some(counters) = counters {
                for (name, value) in counters {
                    println!(
                        "{prefix}{name}\t{}\t{}",
                        number(value.total),
                        number(value.increase)
                    );
                }
            }
        }
        if let Some(error) = report.tcp_ext_error {
            println!("延伸統計\t{error}");
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn samples_by_name_and_distinguishes_missing_gauge_and_reset() -> Result<()> {
        let before = parse(
            "Ip: InReceives\nIp: 9\nTcp: MaxConn InSegs RetransSegs CurrEstab\nTcp: -1 120 8 6\n",
            "Tcp",
            TCP,
        )?;
        let after = parse(
            "Tcp: RetransSegs NewField CurrEstab InSegs OutRsts\nTcp: 2 9 7 120 0\n",
            "Tcp",
            TCP,
        )?;
        let report = compare(&after, Some(&before));
        assert_eq!(report["InSegs"].increase, Some(0));
        assert_eq!(report["RetransSegs"].total, Some(2));
        assert_eq!(report["RetransSegs"].increase, None);
        assert_eq!(report["OutRsts"].total, Some(0));
        assert_eq!(report["OutRsts"].increase, None);
        assert_eq!(report["InErrs"].total, None);
        assert_eq!(after["CurrEstab"], Some(7));
        assert!(!report.contains_key("CurrEstab"));
        assert!(parse("Tcp: InSegs OutSegs\nTcp: 20\n", "Tcp", TCP).is_err());
        assert!(parse("Tcp: InSegs InSegs\nTcp: 20 20\n", "Tcp", TCP).is_err());

        let old = parse(
            "TcpExt: ListenOverflows ListenDrops\nTcpExt: 3 10\n",
            "TcpExt",
            TCP_EXT,
        )?;
        let new = parse(
            "TcpExt: ListenDrops ListenOverflows\nTcpExt: 15 5\n",
            "TcpExt",
            TCP_EXT,
        )?;
        let activity = compare(&new, Some(&old));
        assert_eq!(activity["ListenDrops"].increase, Some(5));
        assert_eq!(activity["ListenOverflows"].increase, Some(2));
        assert_eq!(activity["TCPRcvQDrop"].total, None);
        assert_eq!(compare(&new, None)["ListenOverflows"].increase, None);
        Ok(())
    }
}
