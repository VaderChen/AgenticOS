//! 取樣 Linux 的記憶體回收事件，區分背景掃描與配置程序直接回收。
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    collections::BTreeMap,
    fs::File,
    io::{Read, Seek},
    time::{Duration, Instant},
};

const METRICS: [(&str, &str); 5] = [
    ("pgscan_kswapd", "背景掃描頁數"),
    ("pgsteal_kswapd", "背景回收頁數"),
    ("pgscan_direct", "直接掃描頁數"),
    ("pgsteal_direct", "直接回收頁數"),
    ("allocstall", "配置停滯事件數"),
];
const ZONES: [&str; 6] = ["dma", "dma32", "normal", "high", "movable", "device"];

#[derive(Default)]
struct Counter {
    total: Option<u64>,
    zones: [Option<u64>; ZONES.len()],
}

impl Counter {
    fn delta(&self, after: &Self) -> Option<u64> {
        match (self.total, after.total) {
            (Some(first), Some(last)) => last.checked_sub(first),
            (None, None) if self.zones.iter().any(Option::is_some) => self
                .zones
                .iter()
                .zip(after.zones)
                .try_fold(0u64, |sum, (first, last)| match (*first, last) {
                    (Some(a), Some(b)) => sum.checked_add(b.checked_sub(a)?),
                    (None, None) => Some(sum),
                    _ => None,
                }),
            _ => None,
        }
    }
}

type Sample = [Counter; METRICS.len()];

fn parse(text: &str) -> Result<Sample> {
    let mut result = Sample::default();
    for line in text.lines() {
        let mut cols = line.split_ascii_whitespace();
        let Some(key) = cols.next() else { continue };
        // 以核心原有的 zone 後綴識別舊格式，避免把 pgscan_direct_throttle 算進頁數。
        let (metric, zone) = key
            .rsplit_once('_')
            .and_then(|(base, suffix)| {
                ZONES
                    .iter()
                    .position(|name| *name == suffix)
                    .map(|index| (base, Some(index)))
            })
            .unwrap_or((key, None));
        if let Some(i) = METRICS.iter().position(|(name, _)| *name == metric) {
            let slot = match zone {
                None => &mut result[i].total,
                Some(z) => &mut result[i].zones[z],
            };
            let n = cols
                .next()
                .and_then(|s| s.parse::<u64>().ok())
                .with_context(|| format!("{key} 的頁面回收計數無效"))?;
            ensure!(
                cols.next().is_none() && slot.replace(n).is_none(),
                "{key} 的頁面回收欄位無效或重複"
            );
        }
    }
    Ok(result)
}

#[derive(Serialize)]
struct Change {
    delta: u64,
    per_second: f64,
}
#[derive(Serialize)]
struct Report {
    elapsed_seconds: f64,
    counters: BTreeMap<&'static str, Option<Change>>,
}
fn compare(before: &Sample, after: &Sample, elapsed: Duration) -> Result<Report> {
    let elapsed_seconds = elapsed.as_secs_f64();
    ensure!(elapsed_seconds > 0., "無法取得有效的取樣間隔");
    let counters = METRICS
        .iter()
        .zip(before.iter().zip(after))
        .map(|(&(name, _), (a, b))| {
            let change = a.delta(b).map(|delta| Change {
                delta,
                per_second: delta as f64 / elapsed_seconds,
            });
            (name, change)
        })
        .collect();
    Ok(Report {
        elapsed_seconds,
        counters,
    })
}

pub(super) fn print(json: bool) -> Result<()> {
    // 兩次使用同一個 procfs 檔案描述元，計數來自同一個執行中的核心與掛載。
    let mut file = File::open("/proc/vmstat").context("無法開啟 /proc/vmstat")?;
    let mut text = String::new();
    file.read_to_string(&mut text)?;
    let t = Instant::now();
    let before = parse(&text)?;
    std::thread::sleep(Duration::from_secs(1));
    file.rewind()?;
    text.clear();
    file.read_to_string(&mut text)?;
    let elapsed = t.elapsed();
    let report = compare(&before, &parse(&text)?, elapsed)?;
    if json {
        println!("{}", serde_json::to_string(&report)?);
    } else {
        println!("全系統頁面回收（取樣 {:.3} 秒）", report.elapsed_seconds);
        println!("項目\t次數或頁數\t每秒");
        for (name, label) in METRICS {
            if let Some(value) = &report.counters[name] {
                println!("{label}\t{}\t{:.2}", value.delta, value.per_second);
            } else {
                println!("{label}\t無可比較的核心計數");
            }
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn global_and_zone_counters_preserve_units_and_coverage() -> Result<()> {
        let a = parse(
            "pgscan_direct 10\npgscan_direct_normal 1\npgsteal_direct_high 9\npgsteal_direct_normal 2\nallocstall_movable 0\npgscan_direct_throttle 42\n",
        )?;
        let b = parse(
            "pgscan_direct 17\npgscan_direct_normal 50\npgsteal_direct_high 11\npgsteal_direct_normal 3\nallocstall_movable 0\npgscan_direct_throttle 999\n",
        )?;
        let result = compare(&a, &b, Duration::from_secs(2))?;
        let value = |key: &str| {
            result.counters[key]
                .as_ref()
                .map(|r| (r.delta, r.per_second))
        };
        assert_eq!(value("pgscan_direct"), Some((7, 3.5)));
        assert_eq!(value("pgsteal_direct"), Some((3, 1.5)));
        assert_eq!(value("allocstall"), Some((0, 0.)));
        assert_eq!(value("pgscan_kswapd"), None);
        Ok(())
    }

    #[test]
    fn changed_layout_or_one_regressing_zone_has_no_rate() -> Result<()> {
        let a = parse(
            "pgscan_direct_movable 10\npgscan_direct_normal 3\npgsteal_direct 59\nallocstall 5\n",
        )?;
        for line in [
            "pgscan_direct_movable 9\npgscan_direct_normal 100",
            "pgscan_direct_normal 8",
            "pgscan_direct 50",
        ] {
            let b = parse(&format!("{line}\npgsteal_direct 2\nallocstall_dma 9"))?;
            let report = compare(&a, &b, Duration::from_millis(900))?;
            assert!(report.counters.values().all(Option::is_none));
        }
        assert!(parse("pgscan_direct bad").is_err());
        assert!(parse("pgscan_direct 5\npgscan_direct 6").is_err());
        assert!(compare(&a, &a, Duration::ZERO).is_err());
        Ok(())
    }
}
