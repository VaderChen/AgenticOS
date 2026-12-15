//! 同一程序的換頁速率。單向讀回休眠資料或只有累計使用量時不降載。
use serde::Serialize;
use std::{
    sync::Mutex,
    time::{Duration, Instant},
};

const MIN_WINDOW: Duration = Duration::from_millis(500);
const MAX_WINDOW: Duration = Duration::from_secs(10);

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub(super) enum Level {
    Normal,
    Busy,
    Heavy,
}

#[derive(Clone, Copy, Debug, Serialize)]
pub(super) struct Rate {
    pub(super) in_kib_s: u64,
    pub(super) out_kib_s: u64,
    pub(super) level: Level,
}

#[derive(Default)]
struct Sampler {
    previous: Option<(Instant, [u64; 2])>,
    rate: Option<Rate>,
}

impl Sampler {
    fn sample(&mut self, now: Instant, read: impl FnOnce() -> Option<[u64; 2]>) -> Option<Rate> {
        if let Some((last, _)) = self.previous
            && now.saturating_duration_since(last) < MIN_WINDOW
        {
            return self.rate;
        }
        let old = self.previous.take();
        let prior = self.rate.take();
        let values = read()?;
        self.previous = Some((now, values));
        let (last, before) = old?;
        let elapsed = now.duration_since(last);
        if elapsed > MAX_WINDOW {
            return None;
        }
        let speed = |i: usize| {
            let delta = values[i].checked_sub(before[i])?;
            u64::try_from(u128::from(delta) * 1_000_000_000 / elapsed.as_nanos()).ok()
        };
        let (in_kib_s, out_kib_s) = (speed(0)?, speed(1)?);
        // 兩個方向各達 1 MiB/s 才降載，連續兩個區間各達 4 MiB/s 才限制模型卸載。
        let level = match in_kib_s.min(out_kib_s) {
            0..1024 => Level::Normal,
            4096.. if prior.is_some_and(|r| r.in_kib_s.min(r.out_kib_s) >= 4096) => Level::Heavy,
            _ => Level::Busy,
        };
        self.rate = Some(Rate {
            in_kib_s,
            out_kib_s,
            level,
        });
        self.rate
    }
}

fn counters(text: &str, names: [&str; 2], scale: u64, unit: Option<&str>) -> Option<[u64; 2]> {
    let mut values = [None; 2];
    for line in text.lines() {
        let mut fields = line.split_ascii_whitespace();
        let Some(key) = fields.next() else { continue };
        let Some(index) = names.iter().position(|&k| k == key) else {
            continue;
        };
        let n = fields.next()?.parse::<u64>().ok()?.checked_mul(scale)?;
        if fields.next() != unit || fields.next().is_some() || values[index].replace(n).is_some() {
            return None;
        }
    }
    Some([values[0]?, values[1]?])
}

pub(super) fn current(memory: Option<&str>) -> Option<Rate> {
    static APPLE: Mutex<Sampler> = Mutex::new(Sampler {
        previous: None,
        rate: None,
    });
    if let Some(text) = memory.filter(|m| super::apple_memory(m)) {
        return APPLE.lock().ok()?.sample(Instant::now(), || {
            counters(
                text,
                ["AgenticOSSwapIn:", "AgenticOSSwapOut:"],
                1,
                Some("kB"),
            )
        });
    }
    #[cfg(target_os = "linux")]
    {
        static LINUX: Mutex<Sampler> = Mutex::new(Sampler {
            previous: None,
            rate: None,
        });
        LINUX.lock().ok()?.sample(Instant::now(), || {
            // SAFETY: sysconf 只讀取目前核心的頁面大小。
            let bytes = u64::try_from(unsafe { libc::sysconf(libc::_SC_PAGESIZE) }).ok()?;
            if bytes < 1024 || bytes % 1024 != 0 {
                return None;
            }
            let text = std::fs::read_to_string("/proc/vmstat").ok()?;
            counters(&text, ["pswpin", "pswpout"], bytes / 1024, None)
        })
    }
    #[cfg(not(target_os = "linux"))]
    None
}

#[cfg(test)]
mod tests {
    use super::super::{Load, decide};
    use super::*;

    #[test]
    fn units_and_incomplete_counters() {
        let linux = |text| counters(text, ["pswpin", "pswpout"], 4, None);
        assert_eq!(linux("other 9\npswpin 64\npswpout 7\n"), Some([256, 28]));
        assert_eq!(linux("pswpin 64\npswpout 7\npswpin 3"), None);
        assert_eq!(linux("pswpin 64\npswpout 18446744073709551615"), None);
        assert_eq!(linux("pswpin 64"), None);
        let apple = |text| {
            counters(
                text,
                ["AgenticOSSwapIn:", "AgenticOSSwapOut:"],
                1,
                Some("kB"),
            )
        };
        assert_eq!(
            apple("AgenticOSSwapIn: 256 kB\nAgenticOSSwapOut: 28 kB"),
            Some([256, 28])
        );
        assert_eq!(
            apple("AgenticOSSwapIn: 256 B\nAgenticOSSwapOut: 28 kB"),
            None
        );
    }

    #[test]
    fn pressure_reduces_parallelism_then_recovers() {
        let mut sampler = Sampler::default();
        let start = Instant::now();
        let mut budget = |ms, input, output| {
            let paging =
                sampler.sample(start + Duration::from_millis(ms), || Some([input, output]));
            decide(
                16,
                8,
                Load {
                    paging,
                    effective_available_mib: Some(32768),
                    ..Default::default()
                },
            )
        };
        assert_eq!(budget(0, 10000, 20000).paging_rates(), None);
        let busy = budget(500, 12048, 22048);
        assert_eq!(busy.paging_rates(), Some((4096, 4096)));
        assert_eq!(
            (
                busy.workers,
                busy.inference.threads,
                busy.inference.cache_ram_mib
            ),
            (4, Some(8), 128)
        );
        assert!(!busy.inference.host_offload_blocked);
        let heavy = budget(1500, 16144, 26144);
        assert_eq!(heavy.sample_slots(), (1, 1));
        assert_eq!(heavy.inference.threads, Some(4));
        assert_eq!(heavy.inference.image_offload_limit_mib, 0);
        assert_eq!(
            serde_json::to_value(&heavy).unwrap()["load"]["paging"]["level"],
            "heavy"
        );
        let recovered = budget(2500, 30000, 26144);
        assert_eq!(recovered.workers, 8);
        assert_eq!(recovered.inference.threads, None);
        assert_eq!(recovered.inference.cache_ram_mib, 1536);
        assert!(!recovered.inference.host_offload_blocked);
        assert_eq!(budget(3500, 31024, 27168).workers, 4);
        assert_eq!(budget(4500, 35120, 31264).workers, 4);
    }

    #[test]
    fn drops_stale_windows_and_reuses_recent_reads() {
        let mut s = Sampler::default();
        let start = Instant::now();
        let at = |ms| start + Duration::from_millis(ms);
        assert!(s.sample(start, || Some([0, 0])).is_none());
        assert!(s.sample(at(499), || panic!()).is_none());
        assert_eq!(
            s.sample(at(500), || Some([2048, 2048])).unwrap().level,
            Level::Busy
        );
        assert_eq!(s.sample(at(900), || panic!()).unwrap().level, Level::Busy);
        assert!(s.sample(at(1000), || Some([0, 5000])).is_none());
        assert_eq!(
            s.sample(at(1500), || Some([2048, 7048])).unwrap().level,
            Level::Busy
        );
        assert!(s.sample(at(12000), || Some([99999, 99999])).is_none());
        assert!(s.sample(at(13000), || None).is_none());
        assert!(s.sample(at(14000), || Some([200000, 200000])).is_none());
    }
}
