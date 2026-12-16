//! 重用同一份全機 PSI 的 some 累計時間，捕捉尚未反映在 avg10 的短時停等。
use serde::Serialize;
#[cfg(any(target_os = "linux", test))]
use std::time::{Duration, Instant};

#[derive(Clone, Copy, Serialize)]
pub(super) struct Recent {
    window_ms: u64,
    cpu: Option<f64>,
    memory: Option<f64>,
    io: Option<f64>,
}

impl Recent {
    pub(super) fn limit(self, slots: usize) -> (usize, &'static str) {
        let cpu = self.cpu.unwrap_or_default();
        let memory = self.memory.unwrap_or_default();
        let io = self.io.unwrap_or_default();
        if memory >= 20. {
            (1, "memory")
        } else if io >= 60. {
            (1, "io")
        } else if cpu >= 80. {
            (1, "cpu")
        } else if memory >= 10. || io >= 30. || cpu >= 50. {
            (slots.div_ceil(2), "contention")
        } else {
            (slots, "capacity")
        }
    }
}

#[cfg(any(target_os = "linux", test))]
#[derive(Default)]
struct Window {
    base: Option<(Instant, [Option<u64>; 3])>,
    recent: Option<Recent>,
}

#[cfg(any(target_os = "linux", test))]
impl Window {
    fn sample(&mut self, now: Instant, totals: [Option<u64>; 3]) -> Option<Recent> {
        if let Some((last, before)) = self.base {
            let elapsed = now.saturating_duration_since(last);
            if elapsed < Duration::from_millis(500) {
                return self.recent;
            }
            if elapsed <= Duration::from_secs(2) {
                let rate = |i: usize| {
                    let delta = totals[i]?.checked_sub(before[i]?)?;
                    // 核心分批更新累計時間，邊界附近的結果可能略高於 100%。
                    Some((100. * delta as f64 / elapsed.as_micros() as f64).min(100.))
                };
                let [cpu, memory, io] = [0, 1, 2].map(rate);
                self.base = Some((now, totals));
                self.recent =
                    (cpu.is_some() || memory.is_some() || io.is_some()).then_some(Recent {
                        window_ms: elapsed.as_millis() as u64,
                        cpu,
                        memory,
                        io,
                    });
                return self.recent;
            }
        }
        self.base = Some((now, totals));
        self.recent = None;
        None
    }
}

#[cfg(target_os = "linux")]
pub(super) fn current(readings: [Option<&super::super::pressure::Pressure>; 3]) -> Option<Recent> {
    use std::sync::{LazyLock, Mutex};
    static WINDOW: LazyLock<Mutex<Window>> = LazyLock::new(Default::default);
    let totals = readings.map(|r| r?.some.as_ref()?.total_microseconds);
    let mut window = WINDOW.lock().ok()?;
    window.sample(Instant::now(), totals)
}

#[cfg(test)]
mod tests {
    use super::super::{Load, decide};
    use super::*;

    #[test]
    fn transient_wait_recovers_and_does_not_resize_inference() {
        let mut sampler = Window::default();
        let start = Instant::now();
        let mut sample =
            |ms, cpu| sampler.sample(start + Duration::from_millis(ms), [Some(cpu), None, None]);
        let budget = |recent_wait_pct| {
            decide(
                8,
                4,
                Load {
                    recent_wait_pct,
                    ..Load::default()
                },
            )
        };
        assert!(sample(0, 100).is_none());
        assert!(sample(499, 230100).is_none());
        let busy = budget(sample(500, 250100));
        assert_eq!((busy.workers, busy.reason), (2, "contention"));
        assert_eq!(budget(sample(700, 310100)).workers, 2);
        let spike = budget(sample(1000, 650100));
        assert_eq!((spike.workers, spike.reason), (1, "cpu"));
        let clear = budget(sample(1500, 650100));
        assert_eq!(clear.workers, 4);
        assert_eq!(
            serde_json::to_value(spike.inference).unwrap(),
            serde_json::to_value(clear.inference).unwrap()
        );
        assert!(sample(2000, 10).is_none());
        assert!(sample(4001, 2000000).is_none());
        assert_eq!(sample(4501, 2600000).unwrap().cpu, Some(100.));
    }

    #[test]
    fn separate_counters_respect_tighter_limits() {
        let start = Instant::now();
        let mut sampler = Window::default();
        sampler.sample(start, [Some(1), Some(0), Some(0)]);
        let io = sampler
            .sample(
                start + Duration::from_secs(1),
                [None, Some(50000), Some(600000)],
            )
            .unwrap();
        assert_eq!(io.cpu, None);
        assert_eq!(io.limit(4), (1, "io"));
        let ram = sampler
            .sample(
                start + Duration::from_secs(2),
                [Some(1), Some(250000), Some(5)],
            )
            .unwrap();
        assert_eq!(ram.io, None);
        assert_eq!(ram.limit(4), (1, "memory"));
        let constrained = decide(
            8,
            4,
            Load {
                recent_wait_pct: Some(ram),
                host_memory_pressure: Some("critical"),
                ..Load::default()
            },
        );
        assert_eq!(constrained.workers, 1);
        assert!(constrained.inference.host_offload_blocked);
        let moderate = Recent {
            memory: Some(10.),
            ..ram
        };
        let limited = decide(
            8,
            4,
            Load {
                recent_wait_pct: Some(moderate),
                cgroup_cpu_slots: Some(3),
                ..Load::default()
            },
        );
        assert_eq!(limited.workers, 2);
        assert_eq!(limited.inference.threads, Some(3));
    }
}
