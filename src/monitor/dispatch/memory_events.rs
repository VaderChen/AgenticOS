//! 只追蹤目前控制群組本層的增量，避免將其他服務或啟動前的事件算入本次調度。
use super::MemoryEvent;
use std::{
    collections::HashMap,
    io::Read,
    os::unix::fs::MetadataExt,
    path::Path,
    sync::{LazyLock, Mutex},
    time::{Duration, Instant},
};

const MAX_GAP: Duration = Duration::from_secs(10);
const RECLAIM_HOLD: Duration = Duration::from_secs(2);
const OOM_HOLD: Duration = Duration::from_secs(5);

#[derive(Clone, Copy)]
struct Counts {
    high: u64,
    max: u64,
    oom: u64,
    kills: u64,
}

fn parse(text: &str) -> Option<Counts> {
    let mut counters = [None; 4];
    for line in text.lines() {
        let mut words = line.split_whitespace();
        let index = match words.next() {
            Some("high") => 0,
            Some("max") => 1,
            Some("oom") => 2,
            Some("oom_kill") => 3,
            _ => continue,
        };
        let number = words.next()?.parse::<u64>().ok()?;
        if words.next().is_some() || counters[index].replace(number).is_some() {
            return None;
        }
    }
    let [high, max, oom, kills] = counters;
    Some(Counts {
        high: high?,
        max: max?,
        oom: oom?,
        kills: kills?,
    })
}

struct History {
    last: Instant,
    counts: Counts,
    reclaim: Option<Instant>,
    oom: Option<Instant>,
}

impl History {
    fn new(last: Instant, counts: Counts) -> Self {
        Self {
            last,
            counts,
            reclaim: None,
            oom: None,
        }
    }

    fn observe(&mut self, now: Instant, counts: Counts) -> Option<MemoryEvent> {
        let old = self.counts;
        if now > self.last {
            if now.duration_since(self.last) > MAX_GAP
                || counts.high < old.high
                || counts.max < old.max
                || counts.oom < old.oom
                || counts.kills < old.kills
            {
                *self = Self::new(now, counts);
                return None;
            }
            if counts.oom > old.oom || counts.kills > old.kills {
                self.oom = Some(now);
            }
            if counts.high > old.high || counts.max > old.max {
                self.reclaim = Some(now);
            }
            self.last = now;
            self.counts = counts;
        }
        // 取樣可能並行完成。較早的讀值不覆寫新基準，也不延長降載。
        if self
            .oom
            .is_some_and(|at| self.last.duration_since(at) < OOM_HOLD)
        {
            Some(MemoryEvent::Oom)
        } else if self
            .reclaim
            .is_some_and(|at| self.last.duration_since(at) < RECLAIM_HOLD)
        {
            Some(MemoryEvent::Reclaim)
        } else {
            None
        }
    }
}

pub(super) fn sample(path: &Path) -> Option<MemoryEvent> {
    static GROUPS: LazyLock<Mutex<HashMap<(u64, u64), History>>> = LazyLock::new(Default::default);
    let file = std::fs::File::open(path.join("memory.events.local")).ok()?;
    let metadata = file.metadata().ok()?;
    let key = (metadata.dev(), metadata.ino());
    let now = Instant::now();
    let mut text = String::new();
    if file.take(4097).read_to_string(&mut text).ok()? > 4096 {
        return None;
    }
    let counts = parse(&text)?;
    let mut groups = GROUPS.lock().ok()?;
    if groups.len() >= 128 && !groups.contains_key(&key) {
        groups.retain(|_, value| now.saturating_duration_since(value.last) <= MAX_GAP);
        if groups.len() >= 128 {
            return None;
        }
    }
    groups
        .entry(key)
        .or_insert_with(|| History::new(now, counts))
        .observe(now, counts)
}

#[cfg(test)]
mod tests {
    use super::super::{Load, decide, from_readings};
    use super::*;

    #[test]
    fn recent_events_expire_independently_without_counting_history() {
        let t = Instant::now();
        let at = |ms| t + Duration::from_millis(ms);
        let mut c = Counts {
            high: 20,
            max: 4,
            oom: 2,
            kills: 1,
        };
        let mut history = History::new(t, c);
        assert_eq!(history.observe(at(10), c), None);
        c.high += 1;
        assert_eq!(history.observe(at(30), c), Some(MemoryEvent::Reclaim));
        assert_eq!(history.observe(at(2030), c), None);
        c.kills += 1;
        assert_eq!(history.observe(at(2040), c), Some(MemoryEvent::Oom));
        c.max += 1;
        assert_eq!(history.observe(at(6500), c), Some(MemoryEvent::Oom));
        assert_eq!(history.observe(at(7040), c), Some(MemoryEvent::Reclaim));
        assert_eq!(history.observe(at(8500), c), None);
        c.oom += 1;
        assert_eq!(history.observe(at(19000), c), None);
        c.oom += 1;
        assert_eq!(history.observe(at(19001), c), Some(MemoryEvent::Oom));
        c.oom = 0;
        assert_eq!(history.observe(at(18900), c), Some(MemoryEvent::Oom));
        assert_eq!(history.observe(at(19002), c), None);
    }

    #[test]
    fn respects_tighter_limits_and_reduces_cache() {
        let budget = |event, pids| {
            decide(
                8,
                4,
                Load {
                    effective_available_mib: Some(32768),
                    cgroup_memory_event: event,
                    cgroup_pids_left: pids,
                    ..Default::default()
                },
            )
        };
        let normal = budget(None, None);
        assert_eq!((normal.workers, normal.inference.cache_ram_mib), (4, 1536));
        let mild = budget(Some(MemoryEvent::Reclaim), None);
        assert_eq!((mild.workers, mild.inference.cache_ram_mib), (2, 128));
        assert!(!mild.critical_memory());
        let critical = budget(Some(MemoryEvent::Oom), None);
        assert_eq!(
            (critical.workers, critical.inference.cache_ram_mib),
            (1, 128)
        );
        assert!(critical.critical_memory());
        assert_eq!(budget(Some(MemoryEvent::Reclaim), Some(2)).workers, 1);
    }

    #[test]
    fn local_events_follow_membership_and_ignore_bad_samples() -> anyhow::Result<()> {
        use std::fs::{File, create_dir_all, write};
        let dir = tempfile::tempdir()?;
        let root = dir.path();
        let parent = root.join("mount");
        let leaf = parent.join("worker");
        create_dir_all(&leaf)?;
        create_dir_all(root.join("self"))?;
        let id = crate::monitor::mount_info::fd_mount_id(&File::open(&leaf)?)?.unwrap();
        write(
            root.join("self/mountinfo"),
            format!(
                "{id} 1 0:1 /service {} rw - cgroup2 cgroup rw\n",
                parent.display()
            ),
        )?;
        write(root.join("self/cgroup"), "0::/service/worker\n")?;
        let read = || from_readings([None; 3], root);
        let path = leaf.join("memory.events.local");
        let counts = |high, oom| {
            format!("low 0\nhigh {high}\nmax 0\noom {oom}\noom_kill 0\noom_group_kill 0\n")
        };
        write(&path, counts(9, 4))?;
        assert_eq!(read().load.cgroup_memory_event, None);
        write(parent.join("memory.events.local"), counts(22, 8))?;
        write(leaf.join("memory.events"), counts(45, 11))?;
        assert_eq!(read().load.cgroup_memory_event, None);
        write(&path, counts(10, 4))?;
        assert_eq!(read().load.cgroup_memory_event, Some(MemoryEvent::Reclaim));
        write(&path, counts(10, 5))?;
        let b = read();
        assert_eq!(b.workers, 1);
        assert_eq!(
            serde_json::to_value(b)?["load"]["cgroup_memory_event"],
            "oom"
        );
        write(&path, counts(11, 5) + "high 0\n")?;
        assert_eq!(read().load.cgroup_memory_event, None);
        write(&path, counts(11, 5))?;
        write(
            root.join("self/cgroup"),
            "4:memory:/legacy\n0::/service/worker\n",
        )?;
        assert_eq!(read().load.cgroup_memory_event, None);
        Ok(())
    }
}
