//! 以相同控制群組、配額及週期的差值計算最近節流比例。取樣不等待下一個週期。
use std::{
    collections::HashMap,
    io::Read,
    os::unix::fs::MetadataExt,
    path::Path,
    sync::{LazyLock, Mutex},
    time::{Duration, Instant},
};

const MAX_AGE: Duration = Duration::from_secs(10);
const WINDOW: Duration = Duration::from_millis(500);
const MIN_PERIODS: u64 = 4;

#[derive(Clone, Copy)]
struct Counts {
    periods: u64,
    throttled: u64,
}

fn parse(text: &str) -> Option<Counts> {
    let (mut periods, mut throttled) = (None, None);
    for row in text.lines() {
        let mut fields = row.split_whitespace();
        let dest = match fields.next() {
            Some("nr_periods") => &mut periods,
            Some("nr_throttled") => &mut throttled,
            _ => continue,
        };
        if dest.is_some() {
            return None;
        }
        *dest = Some(fields.next()?.parse().ok()?);
        if fields.next().is_some() {
            return None;
        }
    }
    Some(Counts {
        periods: periods?,
        throttled: throttled?,
    })
}

struct Window {
    baseline: Counts,
    start: Instant,
    last: Instant,
    pct: Option<f64>,
    quota: (u64, u64),
}

impl Window {
    fn new(now: Instant, baseline: Counts, quota: (u64, u64)) -> Self {
        Self {
            baseline,
            start: now,
            last: now,
            pct: None,
            quota,
        }
    }

    fn observe(&mut self, now: Instant, counts: Counts, quota: (u64, u64)) -> Option<f64> {
        if now < self.last {
            return self.pct;
        }
        self.last = now;
        let age = now.duration_since(self.start);
        if age > MAX_AGE
            || self.quota != quota
            || counts.periods < self.baseline.periods
            || counts.throttled < self.baseline.throttled
        {
            *self = Self::new(now, counts, quota);
            return None;
        }
        let elapsed = counts.periods - self.baseline.periods;
        if age >= WINDOW && elapsed >= MIN_PERIODS {
            let limited = counts.throttled - self.baseline.throttled;
            self.pct = (limited <= elapsed).then(|| 100. * limited as f64 / elapsed as f64);
            self.baseline = counts;
            self.start = now;
        }
        self.pct
    }
}

type History = HashMap<(u64, u64), Window>;
static HISTORY: LazyLock<Mutex<History>> = LazyLock::new(Default::default);

pub(super) fn sample(path: &Path, quota: u64, period: u64) -> Option<f64> {
    let file = std::fs::File::open(path.join("cpu.stat")).ok()?;
    let meta = file.metadata().ok()?;
    let key = (meta.dev(), meta.ino());
    let now = Instant::now();
    let mut text = String::new();
    if file.take(4097).read_to_string(&mut text).ok()? > 4096 {
        return None;
    }
    let counts = parse(&text)?;
    let mut history = HISTORY.lock().ok()?;
    // 控制群組可動態建立及移除。限制歷史筆數，且不在鎖內讀檔。
    if history.len() >= 128 && !history.contains_key(&key) {
        history.retain(|_, w| now.saturating_duration_since(w.last) <= MAX_AGE);
        if history.len() >= 128 {
            return None;
        }
    }
    let q = (quota, period);
    let window = history
        .entry(key)
        .or_insert_with(|| Window::new(now, counts, q));
    window.observe(now, counts, q)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn deltas_recover_expire_and_reset() {
        let at = Instant::now();
        let q = (400000, 100000);
        let c = |periods, throttled| Counts { periods, throttled };
        let mut w = Window::new(at, c(500, 450), q);
        let ms = |n| at + Duration::from_millis(n);
        assert_eq!(w.observe(ms(300), c(503, 453), q), None);
        assert_eq!(w.observe(ms(500), c(505, 454), q), Some(80.));
        assert_eq!(w.observe(ms(510), c(505, 454), q), Some(80.));
        assert_eq!(w.observe(ms(1100), c(510, 454), q), Some(0.));
        assert_eq!(w.observe(ms(1200), c(510, 454), (200000, 100000)), None);
        assert_eq!(w.observe(ms(1800), c(516, 458), q), None);
        assert_eq!(w.observe(ms(2500), c(520, 460), q), Some(50.));
        assert_eq!(w.observe(ms(2600), c(1, 1), q), None);
        assert_eq!(w.observe(ms(3200), c(5, 5), q), Some(100.));
        assert_eq!(w.observe(ms(14000), c(10, 10), q), None);
        assert_eq!(w.observe(ms(15000), c(14, 15), q), None);
    }

    #[test]
    fn requires_complete_unambiguous_counters() {
        let counts =
            parse("usage_usec 4\nnr_throttled 35\nnr_periods 100\nthrottled_time 33").unwrap();
        assert_eq!((counts.periods, counts.throttled), (100, 35));
        assert!(parse("nr_periods 3").is_none());
        assert!(parse("nr_periods 3\nnr_throttled 1\nnr_periods 2").is_none());
        assert!(parse("nr_periods 3\nnr_throttled -1").is_none());
    }
}
