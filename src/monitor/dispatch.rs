//! 每批獨立讀取共用的調度預算。壓力資料缺漏時仍按可用 CPU 和設定上限工作。
use serde::Serialize;
mod paging;
mod burst;

#[cfg(target_os = "linux")]
mod descriptors;
#[cfg(target_os = "linux")]
mod battery;
#[cfg(target_os = "linux")]
mod throttle;
#[cfg(target_os = "linux")]
mod memory_events;
#[cfg(any(target_os = "linux", test))]
mod thermal;

#[derive(Default, Serialize)]
struct GroupWait {
    cpu: Option<f64>,
    memory: Option<f64>,
    io: Option<f64>,
}

#[derive(Default, Serialize)]
struct FullWait {
    // 全機 CPU full 沒有定義，僅群組有提供讀值時序列化。
    #[serde(skip_serializing_if = "Option::is_none")]
    cpu: Option<f64>,
    memory: Option<f64>,
    io: Option<f64>,
}

// 同一次 PSI 取樣拆成兩個範圍，full 已包含在 some 中，不能相加。
fn stalls(readings: [Option<&super::pressure::Pressure>; 3]) -> ([Option<f64>; 3], FullWait) {
    let some = readings.map(|p| p?.some.as_ref()?.avg10);
    let [cpu, memory, io] = readings.map(|p| p?.full.as_ref()?.avg10);
    (some, FullWait { cpu, memory, io })
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
enum MemoryEvent {
    Reclaim,
    Oom,
}

#[derive(Default)]
struct GroupSample {
    memory_event: Option<MemoryEvent>,
    full: FullWait,
    headroom: Option<f64>,
    remaining: Option<u64>,
    pids_left: Option<usize>,
    cpu_slots: Option<usize>,
    throttled_pct: Option<f64>,
    wait: GroupWait,
}

#[derive(Default, Serialize)]
pub(crate) struct Load {
    #[serde(skip_serializing_if = "Option::is_none")]
    recent_wait_pct: Option<burst::Recent>,
    paging: Option<paging::Rate>,
    cpu_wait_pct: Option<f64>,
    memory_wait_pct: Option<f64>,
    io_wait_pct: Option<f64>,
    available_pct: Option<f64>,
    host_available_mib: Option<u64>,
    cgroup_available_mib: Option<u64>,
    effective_available_mib: Option<u64>,
    host_active_cpus: Option<usize>,
    host_memory_pressure: Option<&'static str>,
    #[cfg(any(target_os = "linux", test))]
    #[serde(skip_serializing_if = "Option::is_none")]
    linux_thermal_trip: Option<thermal::Reading>,
    host_thermal_state: Option<&'static str>,
    host_low_power: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    discharging_pct: Option<u8>,
    #[serde(skip_serializing_if = "Option::is_none")]
    cgroup_memory_event: Option<MemoryEvent>,
    cgroup_headroom_pct: Option<f64>,
    cgroup_pids_left: Option<usize>,
    process_fds_left: Option<u64>,
    process_as_left_mib: Option<u64>,
    cgroup_cpu_slots: Option<usize>,
    cgroup_throttled_periods_pct: Option<f64>,
    affinity_cpu_slots: Option<usize>,
    cgroup_wait_pct: GroupWait,
    full_wait_pct: FullWait,
    cgroup_full_wait_pct: FullWait,
}

#[derive(Serialize)]
pub struct InferenceBudget {
    pub cache_ram_mib: usize,
    pub host_offload_blocked: bool,
    pub image_offload_limit_mib: u64,
    pub image_offload_state: &'static str,
    pub threads: Option<usize>,
}

#[derive(Serialize)]
pub struct Budget {
    cores: usize,
    ceiling: usize,
    pub workers: usize,
    pub capacity: usize,
    pub reason: &'static str,
    load: Load,
    pub inference: InferenceBudget,
}

// 小型容器即使餘額比例很高，也可能無法容納多個同時啟動的工具。
// 以小型前綴快取為調度門檻，這只是上限建議，不預留或分配記憶體。
const SMALL_CACHE_MIB: usize = 128;
const CRITICAL_MIB: u64 = 16;
const LOW_MIB: u64 = SMALL_CACHE_MIB as u64;

impl Load {
    fn critical_host_memory(&self) -> bool {
        self.paging.is_some_and(|r| r.level == paging::Level::Heavy)
            || self.host_available_mib.is_some_and(|m| m < CRITICAL_MIB)
            || self.available_pct.is_some_and(|free| free <= 5.)
            || self.memory_wait_pct.is_some_and(|wait| wait >= 10.)
            || self.cgroup_wait_pct.memory.is_some_and(|wait| wait >= 10.)
            || self.host_memory_pressure == Some("critical")
    }

    fn critical_group_memory(&self) -> bool {
        self.cgroup_available_mib.is_some_and(|m| m < CRITICAL_MIB)
            || self.cgroup_memory_event == Some(MemoryEvent::Oom)
            || self.cgroup_headroom_pct.is_some_and(|free| free <= 5.)
    }
}

// 保留至少 2 GiB 或一份等量的運算空間。無法確認容量時僅允許直接載入 GPU。
pub(crate) fn image_offload_limit(available: Option<u64>) -> u64 {
    let ram = available.unwrap_or(0);
    (ram / 2).min(ram.saturating_sub(2048))
}

// 預留四席給控制與監測，每個工具估算三組管線。
fn descriptor_slots(left: u64) -> usize {
    (left.saturating_sub(4) / 6).clamp(1, usize::MAX as u64) as usize
}

// 虛擬位址空間只限制本程序新增的工作者，不能拿來推算實體 RAM 或獨立模型的額度。
// 為控制流程保留 8 MiB，每個並行工具另估 8 MiB 的堆疊與資料緩衝。
fn address_slots(left_mib: u64) -> usize {
    (left_mib.saturating_sub(8) / 8).clamp(1, usize::MAX as u64) as usize
}

#[cfg(any(target_os = "linux", test))]
fn address_headroom(status: &str, limit: u64) -> Option<u64> {
    let mut fields = status.lines().find_map(|s| s.strip_prefix("VmSize:"))?.split_whitespace();
    let kib = fields.next()?.parse::<u64>().ok()?;
    if fields.next()? != "kB" || fields.next().is_some() {
        return None;
    }
    Some(limit.saturating_sub(kib.checked_mul(1024)?) >> 20)
}

#[cfg(target_os = "linux")]
fn process_headroom(status: &str) -> Option<u64> {
    let mut limit = libc::rlimit { rlim_cur: 0, rlim_max: 0 };
    // SAFETY: limit 在系統呼叫期間為有效且可寫的緩衝區。
    if unsafe { libc::getrlimit(libc::RLIMIT_AS, &mut limit) } != 0
        || limit.rlim_cur == libc::RLIM_INFINITY
    {
        return None;
    }
    address_headroom(status, limit.rlim_cur)
}

fn decide(cores: usize, ceiling: usize, load: Load) -> Budget {
    // Apple 客體合作式排程可在一個工作等待 I/O 時執行其他獨立取樣。
    // 只調整取樣槽位，不改動客體 CPU 數、模型執行緒或系統親和性。
    let capacity = load.host_active_cpus.unwrap_or(cores).min(ceiling).max(1);
    // 保留原有容量作為顯示分母。若有 CPU 頻寬上限，等待率降載以可用槽位為基準。
    let limit = match (load.cgroup_cpu_slots, load.affinity_cpu_slots) {
        (Some(a), Some(b)) => Some(a.min(b)),
        (a, b) => a.or(b),
    };
    let slots = limit.unwrap_or(capacity).min(capacity);
    let peak = |host: Option<f64>, local: Option<f64>| {
        host.unwrap_or_default().max(local.unwrap_or_default())
    };
    let cpu = peak(load.cpu_wait_pct, load.cgroup_wait_pct.cpu);
    // 節流週期占比不是停等時間，不和 PSI 相加。採用較嚴格的縮減幅度。
    let throttled = load.cgroup_throttled_periods_pct.unwrap_or_default();
    // 整組都無法取得 CPU 時，即使部分停等未達全機門檻也要降載。
    let group_full = load.cgroup_full_wait_pct.cpu.unwrap_or_default();
    let low_battery = load.discharging_pct.is_some_and(|pct| pct <= 15);
    let critical_battery = load.discharging_pct.is_some_and(|pct| pct <= 5);
    let cpu_severe = throttled >= 75. || group_full >= 25.;
    let cpu_busy = throttled >= 40. || group_full >= 10.;
    let ram = peak(load.memory_wait_pct, load.cgroup_wait_pct.memory);
    let io = peak(load.io_wait_pct, load.cgroup_wait_pct.io);
    let full_ram = peak(load.full_wait_pct.memory, load.cgroup_full_wait_pct.memory);
    let full_io = peak(load.full_wait_pct.io, load.cgroup_full_wait_pct.io);
    let free = load.available_pct.unwrap_or(100.);
    let group = load.cgroup_headroom_pct.unwrap_or(100.);
    let low_host = load.host_available_mib.is_some_and(|m| m < LOW_MIB)
        || load.paging.is_some_and(|r| r.level != paging::Level::Normal);
    let low_group = load.cgroup_available_mib.is_some_and(|m| m < LOW_MIB);
    let critical_memory = load.critical_host_memory() || load.critical_group_memory();
    let memory_stall = full_ram >= 2.;
    let io_stall = io >= 30. || full_io >= 10.;
    let (workers, reason) =
        if load.critical_host_memory() {
            (1, "memory")
        } else if load.critical_group_memory() {
            (1, "cgroup_memory")
        } else if load.host_thermal_state == Some("critical") {
            (1, "thermal")
        } else if memory_stall {
            (1, "memory")
        } else if io_stall {
            (1, "io")
        } else if cpu >= 60. {
            (1, "cpu")
        } else if cpu_severe {
            (1, "cgroup_cpu")
        } else if critical_battery {
            (1, "battery")
        } else if cpu_busy {
            (slots.div_ceil(2), "cgroup_cpu")
        } else if low_host || load.host_memory_pressure == Some("warning") {
            (slots.div_ceil(2), "memory")
        } else if low_group {
            (slots.div_ceil(2), "cgroup_memory")
        } else if load.host_thermal_state == Some("serious") {
            (slots.div_ceil(2), "thermal")
        } else if low_battery {
            (slots.div_ceil(2), "battery")
        } else if load.host_low_power == Some(true) {
            (slots.div_ceil(2), "low_power")
        } else if free <= 12. || ram >= 2. || io >= 10. || cpu >= 25. {
            (slots.div_ceil(2), "contention")
        } else if group <= 12. || load.cgroup_memory_event == Some(MemoryEvent::Reclaim) {
            (slots.div_ceil(2), "cgroup_memory")
        } else if slots < capacity || (limit == Some(capacity) && capacity < ceiling) {
            let reason = if load.cgroup_cpu_slots == limit { "cgroup_cpu" } else { "cpu_affinity" };
            (slots, reason)
        } else {
            (capacity, "capacity")
        };
    // 工作執行緒與工具子程序共用 pids.max。保留一席給工具，不中斷已派送的工作。
    let (workers, reason) = match load.cgroup_pids_left {
        Some(left) if left.saturating_sub(1).max(1) < workers => {
            (left.saturating_sub(1).max(1), "cgroup_pids")
        }
        _ => (workers, reason),
    };
    let (workers, reason) = match load.process_fds_left.map(descriptor_slots) {
        Some(slots) if slots < workers => (slots, "process_fds"),
        _ => (workers, reason),
    };
    let (workers, reason) = match load.process_as_left_mib.map(address_slots) {
        Some(slots) if slots < workers => (slots, "process_as"),
        _ => (workers, reason),
    };
    // 短時尖峰只收緊新取樣，避免偶發停等改變常駐模型設定或重複折半。
    let (workers, reason) = load.recent_wait_pct
        .map(|recent| recent.limit(slots))
        .filter(|(limit, _)| *limit < workers)
        .unwrap_or((workers, reason));
    // 推論執行緒不受唯讀取樣上限影響。平時沿用引擎的拓撲選擇。
    let cpu_budget = limit.unwrap_or(cores).min(cores);
    // 新引擎啟動時也可能與桌面競爭分頁和磁碟。各限制取最嚴格的一級，避免連乘。
    let threads = if critical_battery || critical_memory || cpu >= 60. || cpu_severe
        || load.host_thermal_state == Some("critical")
    {
        Some((cpu_budget / 4).max(1))
    } else if low_battery || low_host || low_group || memory_stall || io_stall || cpu >= 25. || cpu_busy
        || load.host_memory_pressure == Some("warning")
        || load.cgroup_memory_event == Some(MemoryEvent::Reclaim)
        || load.host_thermal_state == Some("serious")
        || load.host_low_power == Some(true)
    {
        Some((cpu_budget / 2).max(1))
    } else {
        // 即使 Rust 已偵測到 CPU 限制，也要明確傳給可能按主機拓撲選擇的推論引擎。
        limit.map(|_| cpu_budget)
    };
    // 推論與提示批次共用這份建議，預留兩席給服務控制及工具呼叫。
    // 有足夠名額時保留引擎預設，已有更嚴格的 CPU 限制時也不放寬。
    let threads = match load.cgroup_pids_left {
        Some(left) if left.saturating_sub(2) < cores => {
            Some(threads.unwrap_or(cores).min(left.saturating_sub(2).max(1)))
        }
        _ => threads,
    };
    let large_cache = !low_host && !low_group
        && load.effective_available_mib.is_some_and(|m| m >= 24 * 1024)
        && free > 12.
        && group > 12.
        && load.cgroup_memory_event.is_none()
        && ram < 2. && !memory_stall
        && !matches!(load.host_memory_pressure, Some("critical" | "warning"));
    let blocked = critical_memory || memory_stall;
    let limit = if blocked { 0 } else { image_offload_limit(load.effective_available_mib) };
    Budget {
        inference: InferenceBudget {
            host_offload_blocked: blocked,
            image_offload_limit_mib: limit,
            image_offload_state: match (blocked, load.effective_available_mib, limit) {
                (true, _, _) => "pressure",
                (_, None, _) => "unknown",
                (_, _, 0) => "reserve",
                _ => "available",
            },
            cache_ram_mib: if large_cache { 1536 } else { SMALL_CACHE_MIB },
            threads,
        },
        cores,
        ceiling,
        capacity,
        workers,
        reason,
        load,
    }
}

fn available(memory: &str) -> Option<(f64, u64)> {
    let kib = |field: &str| -> Option<u64> {
        memory
            .lines()
            .find_map(|line| line.strip_prefix(field))?
            .split_whitespace()
            .next()?
            .parse()
            .ok()
    };
    let total = kib("MemTotal:")?;
    let free = kib("MemAvailable:")?;
    (total > 0 && free <= total).then(|| (100. * free as f64 / total as f64, free / 1024))
}

// 必須在同一層配對用量與上限。父群組可能還有其他工作共用額度。
#[cfg(any(target_os = "linux", test))]
fn group_memory(path: &std::path::Path) -> Option<(f64, u64)> {
    let read = |name| {
        std::fs::read_to_string(path.join(name))
            .ok()?
            .trim()
            .parse::<u64>()
            .ok()
    };
    let limit = [read("memory.high"), read("memory.max")]
        .into_iter()
        .flatten()
        .min()?;
    let current = read("memory.current")?;
    let bytes = limit.saturating_sub(current);
    Some((100. * bytes as f64 / limit.max(1) as f64, bytes))
}

#[cfg(any(target_os = "linux", test))]
fn group_pids(path: &std::path::Path) -> Option<usize> {
    let read = |name: &str| {
        std::fs::read_to_string(path.join(name))
            .ok()?
            .trim()
            .parse::<usize>()
            .ok()
    };
    Some(read("pids.max")?.saturating_sub(read("pids.current")?))
}

impl Budget {
    #[cfg(target_os = "linux")]
    pub(crate) fn critical_memory(&self) -> bool {
        self.inference.host_offload_blocked
    }

    #[cfg(target_os = "linux")]
    pub(crate) fn available_mib(&self) -> Option<u64> {
        self.load.effective_available_mib
    }

    pub(crate) fn sample_slots(&self) -> (usize, usize) {
        // 接近程序上限時直接在呼叫端執行，避免為唯一的工作額外建立執行緒。
        if self.inference.host_offload_blocked
            || self.load.cgroup_pids_left.is_some_and(|n| n <= 2)
            || self.load.process_as_left_mib.map(address_slots) == Some(1)
            || self.load.process_fds_left.map(descriptor_slots) == Some(1)
            || self.load.cgroup_cpu_slots == Some(1)
            || self.load.affinity_cpu_slots == Some(1)
        {
            (1, 1)
        } else {
            (self.workers, self.capacity)
        }
    }
}

#[cfg(target_os = "linux")]
fn visible_group(root: &std::path::Path) -> Option<GroupSample> {
    use super::cgroup_scope::{Group, memory_v1_unlimited, parse_cpu_v1};
    let membership = root.join("self/cgroup");
    let raw = std::fs::read(&membership).ok()?;
    let mut sample = unified_sample(root, &raw).unwrap_or_default();
    // v1 的控制器可分屬不同掛載。僅在實際使用 v1 時才讀取額外的控制器。
    let mut found = Group::unified(&raw).is_some();
    for name in [b"cpu".as_slice(), b"pids", b"memory"] {
        let Some(group) = Group::current(&raw, name).filter(|g| g.version == 1) else {
            continue;
        };
        let Some(location) = std::fs::File::open(root.join("self/mountinfo"))
            .ok()
            .and_then(|file| group.widest(std::io::BufReader::new(file), std::process::id()).ok().flatten())
        else {
            continue;
        };
        found = true;
        let unlimited = (name == b"memory").then(memory_v1_unlimited).flatten();
        let mut inspect = |path: &std::path::Path, level: usize| {
            let read = |key: &str| std::fs::read_to_string(path.join(key)).ok();
            match name {
                b"cpu" => {
                    if let (Some(quota), Some(period)) = (read("cpu.cfs_quota_us"), read("cpu.cfs_period_us"))
                        && let Ok((Some(value), period)) = parse_cpu_v1(&quota, &period)
                        && let Ok(slots) = usize::try_from((value / period).max(1))
                    {
                        sample.cpu_slots = Some(slots.min(sample.cpu_slots.unwrap_or(slots)));
                        if let Some(pct) = throttle::sample(path, value, period) {
                            sample.throttled_pct = Some(pct.max(sample.throttled_pct.unwrap_or_default()));
                        }
                    }
                    sample.cpu_slots != Some(1)
                }
                b"pids" => {
                    if let Some(left) = group_pids(path) {
                        sample.pids_left = Some(left.min(sample.pids_left.unwrap_or(left)));
                    }
                    sample.pids_left != Some(0)
                }
                _ => {
                    // v1 可關閉階層記帳，這時父層用量不包含此工作。
                    let number = |key| read(key)?.trim().parse::<u64>().ok();
                    if level != 0 && number("memory.use_hierarchy") != Some(1) {
                        return false;
                    }
                    if let Some(limit) = number("memory.limit_in_bytes")
                        && unlimited.is_some_and(|max| limit < max)
                        && let Some(current) = number("memory.usage_in_bytes")
                    {
                        let bytes = limit.saturating_sub(current);
                        let pct = 100. * bytes as f64 / limit.max(1) as f64;
                        sample.remaining = Some(bytes.min(sample.remaining.unwrap_or(bytes)));
                        sample.headroom = Some(pct.min(sample.headroom.unwrap_or(pct)));
                    }
                    sample.remaining != Some(0)
                }
            }
        };
        if inspect(&location.path(), 0) {
            // 已確認的下層限制在較上層不可見時仍然有效。
            let _ = location.walk_ancestors(|path, level| Ok(inspect(path, level)));
        }
    }
    (found && std::fs::read(membership).ok()? == raw).then_some(sample)
}

#[cfg(target_os = "linux")]
fn unified_sample(root: &std::path::Path, raw: &[u8]) -> Option<GroupSample> {
    use super::cgroup_scope::Group;
    let group = Group::unified(raw)?;
    // 混合掛載時各控制器可能仍由 v1 管理，不採用另一個階層的同名檔案。
    let unified = |name| Group::current(raw, name).is_some_and(|g| g.version == 2);
    let cpu_v2 = unified(b"cpu");
    let mut throttled_pct = None;
    let mut cpu_limit = |path: &std::path::Path| -> Option<usize> {
        if !cpu_v2 {
            return None;
        }
        let text = std::fs::read_to_string(path.join("cpu.max")).ok()?;
        let (quota, period) = super::cgroup_scope::parse_cpu_max(&text).ok()?;
        // 只派完整額度的工作，未滿一顆 CPU 仍須保留一個執行機會。
        let quota = quota?;
        if let Some(pct) = throttle::sample(path, quota, period) {
            throttled_pct = Some(pct.max(throttled_pct.unwrap_or_default()));
        }
        usize::try_from((quota / period).max(1)).ok()
    };
    let memory_v2 = unified(b"memory");
    let pids_v2 = unified(b"pids");
    let memory_limit = |path: &std::path::Path| memory_v2.then(|| group_memory(path)).flatten();
    let task_limit = |path: &std::path::Path| pids_v2.then(|| group_pids(path)).flatten();
    let mounts = std::fs::File::open(root.join("self/mountinfo")).ok()?;
    let location = group
        .widest(std::io::BufReader::new(mounts), std::process::id())
        .ok()??;
    // 群組停等只取目前層，避免把同一父群組的其他服務當成自己的負載。
    let path = location.path();
    let readings = ["cpu.pressure", "memory.pressure", "io.pressure"].map(|file| {
        let text = super::pressure::small_file(&path.join(file))?;
        super::pressure::parse(&text, true)
    });
    let ([cpu, memory, io], full) = stalls(readings.each_ref().map(Option::as_ref));
    // walk_ancestors 會關閉目前層的目錄描述符，所有本層取樣須先完成。
    let memory_event = memory_v2.then(|| memory_events::sample(&path)).flatten();
    let (mut lowest, mut remaining) = memory_limit(&path).unzip();
    let mut pids_left = task_limit(&path);
    let mut cpu_slots = cpu_limit(&path);
    location
        .walk_ancestors(|path, _| {
            if let Some((pct, bytes)) = memory_limit(path) {
                remaining = Some(remaining.map_or(bytes, |old| old.min(bytes)));
                lowest = Some(lowest.map_or(pct, |old| old.min(pct)));
            }
            if let Some(left) = task_limit(path) {
                pids_left = Some(pids_left.map_or(left, |old| old.min(left)));
            }
            if cpu_slots != Some(1) && let Some(slots) = cpu_limit(path) {
                cpu_slots = Some(cpu_slots.map_or(slots, |old| old.min(slots)));
            }
            Ok(remaining != Some(0) || pids_left != Some(0) || cpu_slots != Some(1))
        })
        .ok()?;
    Some(GroupSample {
        memory_event,
        headroom: lowest,
        throttled_pct,
        cpu_slots,
        pids_left,
        remaining,
        wait: GroupWait { cpu, memory, io },
        full,
    })
}

// 只在執行緒可用的 CPU 少於線上 CPU 時覆寫推論引擎預設。
#[cfg(any(target_os = "linux", test))]
fn restricted_cpus(status: &str, online: &str) -> Option<usize> {
    use super::cpu_list::CpuList;
    let list = status.lines().find_map(|s| s.strip_prefix("Cpus_allowed_list:"))?;
    let allowed = CpuList::parse(list)?.len();
    let total = CpuList::parse(online)?.len();
    (allowed < total).then_some(allowed as usize)
}

#[cfg(target_os = "linux")]
fn affinity_slots(status: &str) -> Option<usize> {
    // 子程序繼承呼叫執行緒的親和性，可能與主執行緒不同。
    let online = std::fs::read_to_string("/sys/devices/system/cpu/online").ok()?;
    restricted_cpus(status, &online)
}

// 與「電源模式」相同，優先檢查各韌體驅動，沒有時才讀取 ACPI 合併值。
// CPU 調頻策略與整機電源模式不同，不用 powersave 推測主機意圖。
#[cfg(any(target_os = "linux", test))]
fn platform_low_power(sys: &std::path::Path) -> Option<bool> {
    use super::pressure::small_file;
    let mut active = None;
    match std::fs::read_dir(sys.join("class/platform-profile")) {
        Ok(entries) => {
            for entry in entries {
                let entry = entry.ok()?;
                let name = entry.file_name();
                if !name.to_str().and_then(|s| s.strip_prefix("platform-profile-"))
                    .is_some_and(|id| !id.is_empty() && id.bytes().all(|c| c.is_ascii_digit()))
                {
                    continue;
                }
                let profile = small_file(&entry.path().join("profile"))?;
                if active.as_ref().is_some_and(|old: &String| old.trim() != profile.trim()) {
                    return None;
                }
                active = Some(profile);
            }
        }
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => {}
        Err(_) => return None,
    }
    match active.or_else(|| small_file(&sys.join("firmware/acpi/platform_profile")))?.trim() {
        "low-power" => Some(true),
        "quiet" | "cool" | "balanced" | "balanced-performance" | "performance" => Some(false),
        _ => None,
    }
}

pub(super) fn from_readings(
    readings: [Option<&super::pressure::Pressure>; 3],
    root: &std::path::Path,
) -> Budget {
    let (wait, full) = stalls(readings);
    let memory = (cfg!(target_os = "linux") || cfg!(test))
        .then(|| std::fs::read_to_string(root.join("meminfo")).ok())
        .flatten();
    #[cfg(target_os = "linux")]
    let group = visible_group(root).unwrap_or_default();
    #[cfg(not(target_os = "linux"))]
    let group = GroupSample::default();
    #[cfg(target_os = "linux")]
    let status = std::fs::read_to_string(root.join("thread-self/status")).ok();
    #[cfg(target_os = "linux")]
    let affinity = status.as_deref().and_then(affinity_slots);
    #[cfg(not(target_os = "linux"))]
    let affinity = None;
    #[cfg(target_os = "linux")]
    let platform = if root == std::path::Path::new("/proc") && !memory.as_deref().is_some_and(apple_memory) {
        Platform {
            recent_wait_pct: burst::current(readings),
            paging: paging::current(memory.as_deref()),
            discharging_pct: battery::current(),
            saving: platform_low_power(std::path::Path::new("/sys")),
            thermal: thermal::current(),
            process_fds_left: descriptors::remaining(),
            process_as_left_mib: status.as_deref().and_then(process_headroom),
        }
    } else {
        Platform::default()
    };
    #[cfg(not(target_os = "linux"))]
    let platform = Platform::default();
    sample_with_affinity(wait, full, memory.as_deref(), group, affinity, platform)
}

pub(super) fn apple_memory(memory: &str) -> bool {
    memory
        .lines()
        .any(|line| line == "AgenticOSEstimated: 1 kB")
}

pub(super) fn host_pressure(memory: &str) -> Option<&'static str> {
    match memory
        .lines()
        .find_map(|line| line.strip_prefix("AgenticOSMemoryPressure: "))?
    {
        "normal" => Some("normal"),
        "warning" => Some("warning"),
        "critical" => Some("critical"),
        _ => None,
    }
}

pub(super) fn host_energy(memory: &str) -> (Option<&'static str>, Option<bool>) {
    if !apple_memory(memory) {
        return (None, None);
    }
    let field = |prefix: &str| memory.lines().find_map(|line| line.strip_prefix(prefix));
    let thermal = field("AgenticOSThermalState: ").and_then(|value| {
        ["nominal", "fair", "serious", "critical"]
            .into_iter()
            .find(|&state| state == value)
    });
    let saving = match field("AgenticOSLowPower: ") {
        Some("0") => Some(false),
        Some("1") => Some(true),
        _ => None,
    };
    (thermal, saving)
}

// Apple 客體沒有 Linux 群組或 PSI，容量與壓力必須取自同一份宿主快照。
pub(super) fn apple_budget(memory: &str) -> Budget {
    sample([None; 3], Some(memory), GroupSample::default())
}

impl Budget {
    // 桌面與文字 CLI 使用同一份取樣，未知上限不會顯示成零。
    pub fn resource_metrics(&self) -> [super::Metric; 10] {
        let number = |key, label, n: Option<u64>, unit| match n {
            Some(value) => super::Metric::text(key, label, &value.to_string(), unit),
            None => super::Metric::text(key, label, "—", ""),
        };
        let load = &self.load;
        let threads = self.inference.threads.map_or_else(|| "auto".into(), |n| n.to_string());
        [
            number("agent_ram", "調度可用記憶體", load.effective_available_mib, "MiB"),
            number("agent_host_ram", "主機可用記憶體", load.host_available_mib, "MiB"),
            number("agent_group_ram", "群組記憶體餘額", load.cgroup_available_mib, "MiB"),
            number("agent_cpu_quota", "群組 CPU 槽位", load.cgroup_cpu_slots.map(|v| v as u64), ""),
            number("agent_affinity", "親和性 CPU 數", load.affinity_cpu_slots.map(|v| v as u64), ""),
            number("agent_tasks", "群組剩餘名額", load.cgroup_pids_left.map(|v| v as u64), ""),
            super::Metric::text("agent_threads", "建議推論執行緒", &threads, ""),
            number("agent_cache", "建議前綴快取", Some(self.inference.cache_ram_mib as u64), "MiB"),
            number("agent_fds", "取樣程序剩餘描述符", load.process_fds_left, ""),
            number("agent_as", "取樣程序可用位址空間", load.process_as_left_mib, "MiB"),
        ]
    }

    pub(super) fn paging_rates(&self) -> Option<(u64, u64)> {
        self.load.paging.map(|r| (r.in_kib_s, r.out_kib_s))
    }

    pub(super) fn memory_event(&self) -> Option<&'static str> {
        self.load.cgroup_memory_event.map(|event| match event {
            MemoryEvent::Reclaim => "reclaim",
            MemoryEvent::Oom => "oom",
        })
    }

    pub(super) fn thermal_state(&self) -> Option<&'static str> {
        self.load.host_thermal_state
    }

    pub(super) fn discharging_pct(&self) -> Option<u8> {
        self.load.discharging_pct
    }

    pub(super) fn low_power(&self) -> Option<bool> {
        self.load.host_low_power
    }

    pub(super) fn metric(&self) -> super::Metric {
        super::Metric::text(
            "agent_dispatch",
            "Agent 並行",
            &format!("{} / {}", self.workers, self.capacity),
            self.reason,
        )
    }
}

fn host_active_cpus(memory: &str) -> Option<usize> {
    let raw = memory
        .lines()
        .find_map(|line| line.strip_prefix("AgenticOSActiveCPUs: "))?;
    raw.parse().ok().filter(|&n| n > 0 && apple_memory(memory))
}

fn sample(wait: [Option<f64>; 3], memory: Option<&str>, group: GroupSample) -> Budget {
    sample_with_affinity(wait, FullWait::default(), memory, group, None, Platform::default())
}

#[derive(Default)]
struct Platform {
    recent_wait_pct: Option<burst::Recent>,
    paging: Option<paging::Rate>,
    process_fds_left: Option<u64>,
    process_as_left_mib: Option<u64>,
    saving: Option<bool>,
    discharging_pct: Option<u8>,
    #[cfg(any(target_os = "linux", test))]
    thermal: Option<thermal::Reading>,
}

fn sample_with_affinity(
    wait: [Option<f64>; 3],
    full_wait_pct: FullWait,
    memory: Option<&str>,
    group: GroupSample,
    affinity_cpu_slots: Option<usize>,
    platform: Platform,
) -> Budget {
    let cores = std::thread::available_parallelism().map_or(1, usize::from);
    let max = crate::agent::MAX_PARALLEL_SAMPLES;
    let ceiling = std::env::var("AGENTICOS_MAX_PARALLEL_SAMPLES")
        .ok()
        .and_then(|raw| raw.parse::<usize>().ok())
        .filter(|&n| n > 0)
        .unwrap_or(max)
        .min(max);
    let [cpu_wait_pct, memory_wait_pct, io_wait_pct] = wait;
    let (available_pct, host_mib) = memory.and_then(available).unzip();
    let cgroup_available_mib = group.remaining.map(|bytes| bytes / (1024 * 1024));
    // 群組餘額只代表上限。主機可用量未知時，不能據此啟用大型快取。
    let effective_available_mib = host_mib.map(|host| host.min(cgroup_available_mib.unwrap_or(host)));
    let (host_thermal_state, host_low_power) = memory.map(host_energy).unwrap_or_default();
    #[cfg(any(target_os = "linux", test))]
    let host_thermal_state = host_thermal_state.or_else(|| platform.thermal.map(thermal::Reading::state));
    decide(
        cores,
        ceiling,
        Load {
            recent_wait_pct: platform.recent_wait_pct,
            cpu_wait_pct,
            memory_wait_pct,
            io_wait_pct,
            available_pct,
            host_available_mib: host_mib,
            paging: if memory.is_some_and(apple_memory) { paging::current(memory) } else { platform.paging },
            cgroup_available_mib,
            effective_available_mib,
            host_active_cpus: memory.and_then(host_active_cpus),
            host_memory_pressure: memory.and_then(host_pressure),
            host_thermal_state,
            #[cfg(any(target_os = "linux", test))]
            linux_thermal_trip: platform.thermal,
            host_low_power: host_low_power.or(platform.saving),
            discharging_pct: platform.discharging_pct,
            cgroup_memory_event: group.memory_event,
            cgroup_headroom_pct: group.headroom,
            cgroup_pids_left: group.pids_left,
            process_fds_left: platform.process_fds_left,
            process_as_left_mib: platform.process_as_left_mib,
            cgroup_cpu_slots: group.cpu_slots,
            cgroup_throttled_periods_pct: group.throttled_pct,
            affinity_cpu_slots,
            cgroup_wait_pct: group.wait,
            full_wait_pct,
            cgroup_full_wait_pct: group.full,
        },
    )
}

pub(crate) fn current() -> Budget {
    let root = std::path::Path::new("/proc");
    #[cfg(not(target_os = "linux"))]
    let wait = [None; 3];
    #[cfg(target_os = "linux")]
    let readings = ["cpu", "memory", "io"].map(|name| {
        let text = std::fs::read_to_string(root.join("pressure").join(name)).ok()?;
        super::pressure::parse(&text, name != "cpu")
    });
    #[cfg(target_os = "linux")]
    let wait = readings.each_ref().map(Option::as_ref);
    from_readings(wait, root)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[cfg(target_os = "linux")]
    #[test]
    fn critical_memory_tracks_pressure_even_if_other_limits_mask_it() {
        let check = |load| decide(16, 8, load).critical_memory();
        assert!(!check(Load { cpu_wait_pct: Some(90.), ..Default::default() }));
        assert!(check(Load { memory_wait_pct: Some(10.), ..Default::default() }));
        assert!(check(Load { cgroup_headroom_pct: Some(5.), ..Default::default() }));
        assert!(check(Load {
            cgroup_wait_pct: GroupWait { memory: Some(11.), ..Default::default() },
            ..Default::default()
        }));
        assert!(check(Load { available_pct: Some(4.), ..Default::default() }));
    }

    #[test]
    fn absolute_memory_limits_apply_and_recover_without_psi() {
        let choose = |host, group, quota| decide(16, 4, Load {
            host_available_mib: host,
            cgroup_available_mib: group,
            available_pct: host.map(|_| 70.),
            cgroup_headroom_pct: group.map(|_| 80.),
            cgroup_cpu_slots: quota,
            ..Default::default()
        });
        for (host, group, reason) in [
            (Some(15), None, "memory"),
            (None, Some(0), "cgroup_memory"),
            (Some(32768), Some(15), "cgroup_memory"),
            (Some(10), Some(512), "memory"),
        ] {
            let b = choose(host, group, None);
            assert_eq!((b.sample_slots(), b.reason), ((1, 1), reason));
            assert_eq!(b.inference.threads, Some(4));
            assert!(b.inference.host_offload_blocked);
        }
        for (host, group, reason) in [
            (Some(16), None, "memory"),
            (Some(32000), Some(127), "cgroup_memory"),
            (None, Some(16), "cgroup_memory"),
        ] {
            let b = choose(host, group, None);
            assert_eq!((b.workers, b.reason), (2, reason));
            assert_eq!(b.inference.threads, Some(8));
            assert!(!b.inference.host_offload_blocked);
        }
        let limited = choose(Some(100), Some(100), Some(3));
        assert_eq!((limited.workers, limited.inference.threads), (2, Some(1)));
        for value in [None, Some(128), Some(256)] {
            let b = choose(value, value, None);
            assert_eq!((b.sample_slots(), b.inference.threads), ((4, 4), None));
        }
    }

    #[test]
    fn affinity_restricts_inference_even_when_rust_already_reduced_cores() {
        let slots = |s| restricted_cpus(&format!("Name: task\nCpus_allowed_list:\t{s}\n"), "0-3,6-9");
        assert_eq!(slots("0-3,6-9"), None);
        assert_eq!(slots("1-2,7"), Some(3));
        assert_eq!(slots("3-1"), None);
        assert_eq!(slots(""), None);
        let budget = |cores, allowed, quota, wait| decide(cores, 4, Load {
            affinity_cpu_slots: allowed,
            cgroup_cpu_slots: quota,
            cpu_wait_pct: Some(wait),
            ..Default::default()
        });
        let pinned = budget(1, slots("7"), None, 0.);
        assert_eq!(pinned.reason, "cpu_affinity");
        assert_eq!(pinned.sample_slots(), (1, 1));
        assert_eq!(pinned.inference.threads, Some(1));
        let capped = budget(8, slots("1-2,7"), Some(2), 0.);
        assert_eq!((capped.workers, capped.reason, capped.inference.threads), (2, "cgroup_cpu", Some(2)));
        let busy = budget(8, slots("1-2,7"), Some(5), 30.);
        assert_eq!((busy.workers, busy.inference.threads), (2, Some(1)));
        let free = budget(8, None, None, 0.);
        assert_eq!((free.workers, free.inference.threads), (4, None));
    }

    #[test]
    fn throttled_periods_shrink_tools_and_inference_independently_of_psi() {
        let budget = |pct, cpu, tasks| decide(16, 8, Load {
            cgroup_cpu_slots: Some(8),
            cgroup_throttled_periods_pct: pct,
            cpu_wait_pct: Some(cpu),
            cgroup_pids_left: tasks,
            ..Default::default()
        });
        for (pct, workers, threads) in [
            (None, 8, 8), (Some(39.), 8, 8), (Some(40.), 4, 4),
            (Some(75.), 1, 2), (Some(0.), 8, 8),
        ] {
            let b = budget(pct, 0., None);
            assert_eq!((b.workers, b.inference.threads), (workers, Some(threads)));
            if workers < 8 { assert_eq!(b.reason, "cgroup_cpu"); }
        }
        assert_eq!(budget(Some(50.), 65., None).workers, 1);
        let tight = budget(Some(50.), 0., Some(3));
        assert_eq!((tight.workers, tight.inference.threads), (2, Some(1)));
    }

    #[test]
    fn address_space_limits_sample_workers_and_recovers() {
        let status = "Name: test\nVmSize:\t 32768 kB\nVmRSS: 4096 kB";
        assert_eq!(address_headroom(status, 1), Some(0));
        for bad in ["", "VmSize: 1024 B", "VmSize: -1 kB", "VmSize: 18446744073709551615 kB"] {
            assert_eq!(address_headroom(bad, 1 << 30), None);
        }
        for (remaining, workers) in [(40, 4), (39, 3), (24, 2), (23, 1), (0, 1), (64, 4)] {
            let b = decide(16, 4, Load {
                process_as_left_mib: address_headroom(status, ((32 + remaining) << 20) + 512),
                effective_available_mib: Some(32768),
                ..Default::default()
            });
            assert_eq!(b.workers, workers);
            assert_eq!(b.reason, if workers == 4 { "capacity" } else { "process_as" });
            assert_eq!(b.sample_slots(), (workers, if workers == 1 { 1 } else { 4 }));
            assert_eq!(b.resource_metrics()[9].value, remaining.to_string());
            assert_eq!(b.inference.cache_ram_mib, 1536);
            assert_eq!(b.inference.threads, None);
            assert!(!b.inference.host_offload_blocked);
        }
    }

    #[test]
    fn descriptor_budget_limits_only_tools() {
        let budget = |left, tasks| decide(8, 4, Load {
            process_fds_left: left, cgroup_pids_left: tasks, ..Default::default()
        });
        for (n, workers) in [(0, 1), (15, 1), (16, 2), (21, 2), (22, 3), (27, 3), (28, 4)] {
            let b = budget(Some(n), None);
            assert_eq!(b.sample_slots(), (workers, if workers == 1 { 1 } else { 4 }));
            assert_eq!(b.reason, if workers < 4 { "process_fds" } else { "capacity" });
            assert_eq!(b.inference.threads, None);
            assert_eq!(b.resource_metrics()[8].value, n.to_string());
        }
        assert_eq!(budget(Some(22), Some(3)).reason, "cgroup_pids");
        assert_eq!(budget(None, None).sample_slots(), (4, 4));
    }

    #[test]
    fn quota_limits_both_sampling_and_inference_before_pressure() {
        let budget = |slots, cpu, pids| decide(12, 4, Load {
            cgroup_cpu_slots: slots,
            cpu_wait_pct: Some(cpu),
            cgroup_pids_left: pids,
            ..Default::default()
        });
        let limited = budget(Some(2), 0., None);
        assert_eq!(limited.sample_slots(), (2, 4));
        assert_eq!(limited.reason, "cgroup_cpu");
        assert_eq!(limited.inference.threads, Some(2));
        assert_eq!(budget(Some(1), 0., None).sample_slots(), (1, 1));
        let busy = budget(Some(2), 30., None);
        assert_eq!((busy.workers, busy.inference.threads), (1, Some(1)));
        let crowded = budget(Some(6), 0., Some(3));
        assert_eq!((crowded.workers, crowded.inference.threads), (2, Some(1)));
        assert_eq!(budget(Some(6), 0., None).inference.threads, Some(6));
        let free = budget(None, 0., None);
        assert_eq!((free.workers, free.inference.threads), (4, None));
    }

    #[test]
    fn inference_respects_memory_and_cpu_without_sampling_ceiling() {
        let choose = |mib, cpu, ram| {
            decide(
                16,
                1,
                Load {
                    effective_available_mib: mib,
                    cpu_wait_pct: Some(cpu),
                    cgroup_wait_pct: GroupWait {
                        memory: Some(ram),
                        ..Default::default()
                    },
                    ..Default::default()
                },
            )
            .inference
        };
        let idle = choose(Some(24576), 0., 0.);
        assert_eq!((idle.threads, idle.cache_ram_mib), (None, 1536));
        assert_eq!(choose(None, 0., 0.).cache_ram_mib, 128);
        assert_eq!(choose(Some(24575), 25., 0.).threads, Some(8));
        assert_eq!(choose(Some(24575), 0., 0.).cache_ram_mib, 128);
        let busy = choose(Some(32768), 60., 2.);
        assert_eq!((busy.threads, busy.cache_ram_mib), (Some(4), 128));
        let host = "MemTotal: 67108864 kB\nMemAvailable: 33554432 kB\n";
        let small = sample(
            [None; 3],
            Some(host),
            GroupSample {
                remaining: Some(2 << 30),
                headroom: Some(95.),
                ..Default::default()
            },
        );
        assert_eq!(small.load.host_available_mib, Some(32768));
        assert_eq!(small.load.cgroup_available_mib, Some(2048));
        assert_eq!(small.load.effective_available_mib, Some(2048));
        let missing = sample([None; 3], None, GroupSample {
            remaining: Some(32 << 30), ..Default::default()
        });
        assert_eq!(missing.load.effective_available_mib, None);
        assert_eq!(missing.inference.cache_ram_mib, 128);
        let rows = missing.resource_metrics();
        assert_eq!(rows[0].value, "—");
        assert_eq!(rows[2].value, "32768");
        assert_eq!(rows[6].value, "auto");
        let tight = sample([None; 3], Some(host), GroupSample {
            remaining: Some(123), pids_left: Some(0), ..Default::default()
        });
        let rows = tight.resource_metrics();
        assert_eq!(rows[0].value, "0");
        assert_eq!(rows[5].value, "0");
        assert_eq!(rows[6].value, "1");
        assert_eq!(small.inference.cache_ram_mib, 128);
    }

    #[test]
    fn inference_respects_shared_task_slots_and_cpu_pressure() {
        let threads = |left, cpu| {
            decide(
                12,
                1,
                Load {
                    cgroup_pids_left: left,
                    cpu_wait_pct: Some(cpu),
                    ..Load::default()
                },
            )
            .inference
            .threads
        };
        assert_eq!(threads(None, 0.), None);
        assert_eq!(threads(Some(14), 0.), None);
        assert_eq!(threads(Some(13), 0.), Some(11));
        assert_eq!(threads(Some(10), 60.), Some(3));
        assert_eq!(threads(Some(4), 60.), Some(2));
        for left in 0..=3 {
            assert_eq!(threads(Some(left), 0.), Some(1));
        }
        assert_eq!(threads(Some(14), 25.), Some(6));
    }

    #[test]
    fn apple_slots_respect_host_capacity_and_user_limit() {
        let budget = |raw, ceiling| {
            decide(
                1,
                ceiling,
                Load {
                    host_active_cpus: host_active_cpus(raw),
                    ..Load::default()
                },
            )
        };
        let memory = "AgenticOSEstimated: 1 kB\nAgenticOSActiveCPUs: 3\n";
        assert_eq!(budget(memory, 4).workers, 3);
        assert_eq!(budget(memory, 2).workers, 2);
        assert_eq!(budget(memory, 1).workers, 1);
        assert_eq!(budget("AgenticOSActiveCPUs: 3", 4).workers, 1);
        assert_eq!(
            budget("AgenticOSEstimated: 1 kB\nAgenticOSActiveCPUs: 0", 4).workers,
            1
        );
    }

    #[test]
    fn platform_profiles_follow_power_changes_and_ignore_mixed_sources() -> std::io::Result<()> {
        use std::fs::{create_dir_all, write};
        let root = tempfile::tempdir()?;
        let sys = root.path();
        let acpi = sys.join("firmware/acpi/platform_profile");
        let class = sys.join("class/platform-profile");
        let first = class.join("platform-profile-0/profile");
        let second = class.join("platform-profile-12/profile");
        let read = || platform_low_power(sys);
        assert_eq!(read(), None);
        create_dir_all(acpi.parent().unwrap())?;
        write(&acpi, "low-power\n")?;
        assert_eq!(read(), Some(true));
        create_dir_all(class.join("platform-profile-extra"))?;
        assert_eq!(read(), Some(true));
        create_dir_all(first.parent().unwrap())?;
        assert_eq!(read(), None);
        write(&first, "balanced")?;
        assert_eq!(read(), Some(false));
        create_dir_all(second.parent().unwrap())?;
        write(&second, "low-power")?;
        assert_eq!(read(), None);
        write(&first, "low-power\n")?;
        assert_eq!(read(), Some(true));
        let budget = |cpu| decide(12, 4, Load {
            host_low_power: read(),
            cgroup_cpu_slots: Some(5),
            cpu_wait_pct: Some(cpu),
            ..Load::default()
        });
        let low = budget(0.);
        assert_eq!((low.workers, low.reason, low.inference.threads), (2, "low_power", Some(2)));
        let busy = budget(70.);
        assert_eq!((busy.workers, busy.reason, busy.inference.threads), (1, "cpu", Some(1)));
        for mode in ["custom", "unknown", "", "performance", "quiet", "cool"] {
            write(&first, mode)?;
            write(&second, mode)?;
            assert_eq!(read(), matches!(mode, "performance" | "quiet" | "cool").then_some(false));
        }
        let recovered = budget(0.);
        assert_eq!((recovered.workers, recovered.inference.threads), (4, Some(5)));
        Ok(())
    }

    #[test]
    fn energy_limits_recover_and_respect_stronger_pressure() {
        let budget = |state, saving, available| {
            let text = format!(
                "AgenticOSEstimated: 1 kB\nAgenticOSThermalState: {state}\nAgenticOSLowPower: {saving}\n"
            );
            let (host_thermal_state, host_low_power) = host_energy(&text);
            decide(
                8,
                3,
                Load {
                    host_thermal_state,
                    host_low_power,
                    available_pct: Some(available),
                    ..Load::default()
                },
            )
        };
        assert_eq!(budget("nominal", 0, 60.).workers, 3);
        assert_eq!(budget("fair", 1, 60.).reason, "low_power");
        assert_eq!(budget("serious", 1, 60.).workers, 2);
        assert_eq!(budget("serious", 1, 4.).workers, 1);
        assert_eq!(budget("critical", 0, 60.).workers, 1);
        assert_eq!(budget("fair", 0, 60.).workers, 3);
        assert_eq!(budget("unknown", 2, 60.).workers, 3);
        assert_eq!(host_energy("AgenticOSLowPower: 1"), (None, None));
    }

    #[test]
    fn host_warning_reduces_parallel_work_and_recovers() {
        let budget = |level, free| {
            let memory = format!("AgenticOSMemoryPressure: {level}\n");
            decide(
                8,
                4,
                Load {
                    host_memory_pressure: host_pressure(&memory),
                    available_pct: Some(free),
                    ..Load::default()
                },
            )
        };
        assert_eq!(budget("warning", 55.).workers, 2);
        assert_eq!(budget("critical", 55.).workers, 1);
        assert_eq!(budget("normal", 55.).workers, 4);
        assert_eq!(budget("normal", 4.).workers, 1);
        assert_eq!(budget("warning", 4.).workers, 1);
        assert_eq!(budget("invalid", 55.).load.host_memory_pressure, None);
    }

    #[test]
    fn budget_shrinks_and_recovers_without_starvation() {
        let workers = |load| decide(8, 4, load).workers;
        assert_eq!(workers(Load::default()), 4);
        assert_eq!(
            workers(Load {
                cpu_wait_pct: Some(30.),
                ..Load::default()
            }),
            2
        );
        assert_eq!(
            workers(Load {
                memory_wait_pct: Some(11.),
                ..Load::default()
            }),
            1
        );
        assert_eq!(
            workers(Load {
                io_wait_pct: Some(31.),
                ..Load::default()
            }),
            1
        );
        assert_eq!(
            workers(Load {
                available_pct: Some(3.),
                ..Load::default()
            }),
            1
        );
        assert_eq!(workers(Load::default()), 4);
        assert_eq!(decide(1, 4, Load::default()).workers, 1);
        assert_eq!(decide(6, 2, Load::default()).workers, 2);
    }

    #[test]
    fn group_cpu_full_is_independent_of_host_and_recovers() {
        for (pct, workers, threads) in [
            (Some(9.99), 4, None),
            (Some(10.), 2, Some(6)),
            (Some(24.99), 2, Some(6)),
            (Some(25.), 1, Some(3)),
            (Some(0.), 4, None),
            (None, 4, None),
        ] {
            let budget = decide(12, 4, Load {
                cgroup_full_wait_pct: FullWait { cpu: pct, ..Default::default() },
                cgroup_wait_pct: GroupWait { cpu: pct, ..Default::default() },
                effective_available_mib: Some(32768),
                ..Default::default()
            });
            assert_eq!((budget.workers, budget.inference.threads), (workers, threads));
            assert_eq!(budget.reason, if workers == 4 { "capacity" } else { "cgroup_cpu" });
            assert!(!budget.inference.host_offload_blocked);
            assert_eq!(budget.inference.cache_ram_mib, 1536);
        }
        let budget = decide(16, 4, Load {
            cgroup_full_wait_pct: FullWait { cpu: Some(12.), ..Default::default() },
            cgroup_throttled_periods_pct: Some(50.),
            cgroup_cpu_slots: Some(6),
            ..Default::default()
        });
        assert_eq!((budget.workers, budget.inference.threads), (2, Some(3)));
    }

    #[test]
    fn full_stalls_reduce_dispatch_without_double_counting() {
        let budget = |mem, io, local_mem, local_io| decide(8, 4, Load {
            memory_wait_pct: Some(3.),
            io_wait_pct: Some(11.),
            full_wait_pct: FullWait { cpu: None, memory: Some(mem), io: Some(io) },
            cgroup_full_wait_pct: FullWait { cpu: None, memory: Some(local_mem), io: Some(local_io) },
            ..Default::default()
        });
        for b in [budget(2., 0., 0., 0.), budget(0., 0., 2., 0.)] {
            assert_eq!((b.workers, b.reason), (1, "memory"));
            assert!(!b.load.critical_host_memory() && !b.load.critical_group_memory());
        }
        for b in [budget(0., 10., 0., 0.), budget(0., 0., 0., 10.)] {
            assert_eq!((b.workers, b.reason), (1, "io"));
        }
        assert_eq!(budget(1.99, 9.99, 1.99, 9.99).workers, 2);
        assert_eq!(decide(8, 4, Load::default()).workers, 4);
    }

    #[test]
    fn inference_image_offload_capacity() {
        for (ram, limit) in [
            (None, 0), (Some(2048), 0), (Some(3072), 1024),
            (Some(4096), 2048), (Some(16383), 8191), (Some(16384), 8192),
        ] {
            let load = Load { effective_available_mib: ram, ..Default::default() };
            let advice = decide(16, 4, load).inference;
            assert_eq!(advice.image_offload_limit_mib, limit);
            let expected = if ram.is_none() { "unknown" } else if limit == 0 { "reserve" } else { "available" };
            assert_eq!(advice.image_offload_state, expected);
        }
    }

    #[test]
    fn inference_stalls_protect_host_offload_and_recover() {
        let check = |load| decide(16, 4, load).inference;
        let full = |memory, io| FullWait { cpu: None, memory: Some(memory), io: Some(io) };
        for state in [
            Load { full_wait_pct: full(2., 0.), ..Default::default() },
            Load { cgroup_full_wait_pct: full(2., 0.), ..Default::default() },
        ] {
            let advice = check(Load { effective_available_mib: Some(32768), ..state });
            assert!(advice.host_offload_blocked);
            assert_eq!(advice.image_offload_limit_mib, 0);
            assert_eq!(advice.image_offload_state, "pressure");
            assert_eq!((advice.threads, advice.cache_ram_mib), (Some(8), 128));
        }
        for state in [
            Load { full_wait_pct: full(0., 10.), ..Default::default() },
            Load { cgroup_full_wait_pct: full(0., 10.), ..Default::default() },
            Load { io_wait_pct: Some(30.), ..Default::default() },
            Load { host_memory_pressure: Some("warning"), ..Default::default() },
            Load { cgroup_memory_event: Some(MemoryEvent::Reclaim), ..Default::default() },
        ] {
            let advice = check(state);
            assert!(!advice.host_offload_blocked);
            assert_eq!(advice.threads, Some(8));
        }
        let mixed = check(Load {
            full_wait_pct: full(2., 10.), affinity_cpu_slots: Some(12),
            cgroup_cpu_slots: Some(8), host_memory_pressure: Some("critical"),
            ..Default::default()
        });
        assert_eq!(mixed.threads, Some(2));
        assert!(mixed.host_offload_blocked);
        let tight = check(Load {
            cgroup_memory_event: Some(MemoryEvent::Oom), cgroup_pids_left: Some(3),
            ..Default::default()
        });
        assert_eq!(tight.threads, Some(1));
        assert!(tight.host_offload_blocked);
        let recovered = check(Load {
            full_wait_pct: full(1.99, 9.99), effective_available_mib: Some(32768),
            ..Default::default()
        });
        assert_eq!((recovered.threads, recovered.cache_ram_mib), (None, 1536));
        assert!(!recovered.host_offload_blocked);
    }

    #[test]
    fn group_stalls_limit_each_resource_independently() {
        let sample = |cpu, memory, io, host| {
            decide(
                8,
                4,
                Load {
                    cpu_wait_pct: Some(host),
                    cgroup_wait_pct: GroupWait {
                        cpu: Some(cpu),
                        memory: Some(memory),
                        io: Some(io),
                    },
                    ..Load::default()
                },
            )
            .workers
        };
        assert_eq!(sample(25., 0., 0., 0.), 2);
        assert_eq!(sample(0., 2., 0., 0.), 2);
        assert_eq!(sample(0., 0., 10., 0.), 2);
        assert_eq!(sample(60., 0., 0., 0.), 1);
        assert_eq!(sample(0., 10., 0., 0.), 1);
        assert_eq!(sample(0., 0., 30., 0.), 1);
        assert_eq!(sample(20., 0., 0., 60.), 1);
        assert_eq!(sample(20., 0., 0., 20.), 4);
    }

    #[test]
    fn task_limits_reserve_room_for_tools_and_recover() -> anyhow::Result<()> {
        let tmp = tempfile::tempdir()?;
        let path = tmp.path();
        let budget = |cpu| {
            decide(
                8,
                4,
                Load {
                    cgroup_pids_left: group_pids(path),
                    cpu_wait_pct: Some(cpu),
                    ..Default::default()
                },
            )
        };
        std::fs::write(path.join("pids.max"), "20\n")?;
        assert_eq!(budget(0.).sample_slots(), (4, 4));
        for (used, slots) in [
            (21, (1, 1)),
            (20, (1, 1)),
            (19, (1, 1)),
            (18, (1, 1)),
            (17, (2, 4)),
            (16, (3, 4)),
            (15, (4, 4)),
        ] {
            std::fs::write(path.join("pids.current"), used.to_string())?;
            let b = budget(0.);
            assert_eq!(b.sample_slots(), slots);
            assert_eq!(b.reason, if used > 15 { "cgroup_pids" } else { "capacity" });
            assert_eq!(budget(70.).reason, "cpu");
            assert_eq!(budget(70.).workers, 1);
            assert!(budget(30.).workers <= 2);
        }
        for value in ["max", "invalid", "-1"] {
            std::fs::write(path.join("pids.max"), value)?;
            assert_eq!(group_pids(path), None);
        }
        Ok(())
    }

    #[test]
    fn group_limits_reduce_work_and_recover() -> anyhow::Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path();
        let write = |name: &str, value: &str| std::fs::write(path.join(name), value);
        let budget = || {
            decide(
                8,
                4,
                Load {
                    cgroup_headroom_pct: group_memory(path).map(|v| v.0),
                    ..Load::default()
                },
            )
        };
        write("memory.max", "max\n")?;
        write("memory.current", "950")?;
        assert_eq!(group_memory(path).map(|v| v.0), None);
        write("memory.max", "1000")?;
        assert_eq!(budget().workers, 1);
        assert_eq!(budget().reason, "cgroup_memory");
        write("memory.current", "880")?;
        assert_eq!(budget().workers, 2);
        write("memory.high", "800")?;
        assert_eq!(group_memory(path).map(|v| v.0), Some(0.));
        assert_eq!(budget().workers, 1);
        write("memory.current", "400")?;
        assert_eq!(budget().workers, 4);
        write("memory.high", "0")?;
        assert_eq!(budget().workers, 1);
        write("memory.current", "missing")?;
        assert_eq!(group_memory(path).map(|v| v.0), None);
        Ok(())
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn separate_v1_controllers_limit_and_recover() -> anyhow::Result<()> {
        use std::fs::{File, create_dir_all, write};
        let tmp = tempfile::tempdir()?;
        let root = tmp.path();
        create_dir_all(root.join("self"))?;
        let mut mounts = String::new();
        for controller in ["cpu", "memory", "pids"] {
            let parent = root.join(controller);
            let leaf = parent.join("job");
            create_dir_all(&leaf)?;
            let id = crate::monitor::mount_info::fd_mount_id(&File::open(&leaf)?)?.unwrap();
            mounts += &format!("{id} 1 0:1 /team {} rw - cgroup cgroup rw,{controller}\n", parent.display());
        }
        write(root.join("self/mountinfo"), &mounts)?;
        let groups = "3:cpu,cpuacct:/team/job\n4:pids:/team/job\n5:memory:/team/job\n";
        write(root.join("self/cgroup"), groups)?;
        write(root.join("cpu/cpu.cfs_quota_us"), "275000")?;
        write(root.join("cpu/cpu.cfs_period_us"), "100000")?;
        write(root.join("cpu/job/cpu.cfs_quota_us"), "-1")?;
        write(root.join("cpu/job/cpu.cfs_period_us"), "100000")?;
        write(root.join("pids/pids.max"), "30")?;
        write(root.join("pids/pids.current"), "28")?;
        write(root.join("memory/memory.use_hierarchy"), "1")?;
        write(root.join("memory/memory.limit_in_bytes"), "2000")?;
        write(root.join("memory/memory.usage_in_bytes"), "1960")?;
        write(root.join("memory/job/memory.limit_in_bytes"), "1000")?;
        write(root.join("memory/job/memory.usage_in_bytes"), "10")?;
        let sample = visible_group(root).unwrap();
        assert_eq!((sample.cpu_slots, sample.pids_left), (Some(2), Some(2)));
        assert_eq!((sample.headroom, sample.remaining), (Some(2.), Some(40)));
        let busy = from_readings([None; 3], root);
        assert_eq!(busy.sample_slots(), (1, 1));
        assert_eq!(busy.inference.threads, Some(1));
        write(root.join("self/cgroup"), format!("{groups}0::/unmounted\n"))?;
        write(root.join("memory/memory.use_hierarchy"), "0")?;
        write(root.join("pids/pids.max"), "max")?;
        write(root.join("cpu/job/cpu.cfs_quota_us"), "75000")?;
        let mixed = visible_group(root).unwrap();
        assert_eq!((mixed.cpu_slots, mixed.pids_left), (Some(1), None));
        assert_eq!(mixed.remaining, Some(990));
        write(root.join("cpu/job/cpu.cfs_period_us"), "0")?;
        write(root.join("cpu/cpu.cfs_quota_us"), "-1")?;
        write(root.join("memory/job/memory.limit_in_bytes"),
              crate::monitor::cgroup_scope::memory_v1_unlimited().unwrap().to_string())?;
        let free = visible_group(root).unwrap();
        assert_eq!((free.cpu_slots, free.remaining, free.headroom), (None, None, None));
        // v1 CPU 與 v2 記憶體同時存在時，不可套用 v2 的同名 CPU 限額。
        let unified = root.join("unified");
        create_dir_all(unified.join("job"))?;
        let id = crate::monitor::mount_info::fd_mount_id(&File::open(&unified)?)?.unwrap();
        mounts += &format!("{id} 1 0:1 /team {} rw - cgroup2 cgroup rw\n", unified.display());
        write(root.join("self/mountinfo"), mounts)?;
        write(root.join("self/cgroup"), "3:cpu,cpuacct:/team/job\n0::/team/job\n")?;
        write(root.join("cpu/cpu.cfs_quota_us"), "275000")?;
        write(unified.join("cpu.max"), "50000 100000")?;
        write(unified.join("memory.high"), "1000")?;
        write(unified.join("memory.current"), "980")?;
        let shared = visible_group(root).unwrap();
        assert_eq!((shared.cpu_slots, shared.remaining), (Some(2), Some(20)));
        assert_eq!(from_readings([None; 3], root).reason, "cgroup_memory");
        Ok(())
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn siblings_can_exhaust_parent_without_filling_leaf() -> anyhow::Result<()> {
        use std::fs::{File, create_dir_all, write};
        let tmp = tempfile::tempdir()?;
        let root = tmp.path();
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
        write(parent.join("cpu.max"), "550000 200000")?;
        write(leaf.join("cpu.max"), "300000 100000")?;
        assert_eq!(visible_group(root).unwrap().cpu_slots, Some(2));
        write(leaf.join("cpu.max"), "50000 100000")?;
        assert_eq!(visible_group(root).unwrap().cpu_slots, Some(1));
        write(leaf.join("cpu.max"), "max 100000")?;
        assert_eq!(visible_group(root).unwrap().cpu_slots, Some(2));
        write(parent.join("cpu.max"), "200000 0")?;
        assert_eq!(visible_group(root).unwrap().cpu_slots, None);
        write(parent.join("cpu.max"), "100000 100000")?;
        write(root.join("self/cgroup"), "2:cpu,cpuacct:/v1\n0::/service/worker\n")?;
        assert_eq!(visible_group(root).unwrap().cpu_slots, None);
        write(root.join("self/cgroup"), "0::/service/worker\n")?;
        write(parent.join("cpu.max"), "max 100000")?;
        assert_eq!(visible_group(root).unwrap().cpu_slots, None);
        write(root.join("memory.max"), "0")?;
        write(root.join("memory.current"), "0")?;
        write(leaf.join("memory.max"), (1000u64 << 20).to_string())?;
        write(leaf.join("memory.current"), (100u64 << 20).to_string())?;
        write(parent.join("memory.max"), (2000u64 << 20).to_string())?;
        write(parent.join("memory.current"), (1960u64 << 20).to_string())?;
        assert_eq!(visible_group(root).and_then(|g| g.headroom), Some(2.));
        assert_eq!(visible_group(root).and_then(|g| g.remaining), Some(40 << 20));
        assert_eq!(from_readings([None; 3], root).reason, "cgroup_memory");
        write(leaf.join("pids.max"), "50")?;
        write(leaf.join("pids.current"), "10")?;
        write(parent.join("pids.max"), "100")?;
        write(parent.join("pids.current"), "98")?;
        assert_eq!(visible_group(root).unwrap().pids_left, Some(2));
        assert_eq!(from_readings([None; 3], root).sample_slots(), (1, 1));
        write(parent.join("pids.current"), "12")?;
        assert_eq!(visible_group(root).unwrap().pids_left, Some(40));
        write(parent.join("memory.current"), (100u64 << 20).to_string())?;
        write(parent.join("io.pressure"), "some avg10=90.00")?;
        write(leaf.join("memory.pressure"), "some avg10=NaN")?;
        write(leaf.join("cpu.pressure"), "some avg10=63.75")?;
        let sample = visible_group(root).unwrap();
        assert_eq!(sample.remaining, Some(900 << 20));
        assert_eq!(sample.wait.cpu, Some(63.75));
        assert_eq!(sample.wait.memory, None);
        assert_eq!(sample.wait.io, None);
        assert_eq!(from_readings([None; 3], root).reason, "cpu");
        write(leaf.join("cpu.pressure"), "some avg10=26\nfull avg10=25")?;
        let limited = from_readings([None; 3], root);
        assert_eq!(limited.load.cgroup_full_wait_pct.cpu, Some(25.));
        assert_eq!((limited.workers, limited.reason), (1, "cgroup_cpu"));
        write(leaf.join("cpu.pressure"), "some avg10=0\nfull avg10=NaN")?;
        assert_eq!(visible_group(root).unwrap().full.cpu, None);
        write(leaf.join("io.pressure"), "some avg10=31")?;
        assert_eq!(from_readings([None; 3], root).reason, "io");
        write(leaf.join("io.pressure"), "some avg10=12.0\nfull avg10=10.0")?;
        let throttled = from_readings([None; 3], root);
        assert_eq!((throttled.workers, throttled.reason), (1, "io"));
        assert_eq!(throttled.load.cgroup_full_wait_pct.io, Some(10.));
        write(leaf.join("io.pressure"), "some avg10=0\nfull avg10=NaN")?;
        assert_eq!(visible_group(root).unwrap().full.io, None);
        assert_eq!(visible_group(root).and_then(|g| g.headroom), Some(90.));
        write(
            root.join("self/cgroup"),
            "3:memory:/v1\n0::/service/worker\n",
        )?;
        assert_eq!(visible_group(root).and_then(|g| g.headroom), None);
        assert_eq!(visible_group(root).and_then(|g| g.pids_left), Some(40));
        write(root.join("self/cgroup"), "4:pids:/v1\n0::/service/worker\n")?;
        let mixed = visible_group(root).unwrap();
        assert_eq!(mixed.headroom, Some(90.));
        assert_eq!(mixed.pids_left, None);
        Ok(())
    }
}
