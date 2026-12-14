//! 系統記憶體容量、交換用量與核心回報的記憶體停等。
use super::{
    Metric,
    pressure::{self, Pressure},
};
use anyhow::{Context, Result};
use serde::Serialize;
use std::{fs, path::Path};

#[derive(Serialize)]
pub struct MemoryStatus {
    pub total_bytes: u64,
    pub used_bytes: u64,
    pub available_bytes: u64,
    pub available_estimated: bool,
    pub free_bytes: Option<u64>,
    pub file_cache_bytes: Option<u64>,
    pub shared_bytes: Option<u64>,
    pub reclaimable_slab_bytes: Option<u64>,
    pub unreclaimable_slab_bytes: Option<u64>,
    pub active_bytes: Option<u64>,
    pub active_anonymous_bytes: Option<u64>,
    pub active_file_bytes: Option<u64>,
    pub inactive_bytes: Option<u64>,
    pub inactive_anonymous_bytes: Option<u64>,
    pub inactive_file_bytes: Option<u64>,
    pub anonymous_bytes: Option<u64>,
    pub buffer_bytes: Option<u64>,
    pub file_backed_bytes: Option<u64>,
    pub wired_bytes: Option<u64>,
    pub purgeable_bytes: Option<u64>,
    pub compressed_bytes: Option<u64>,
    pub commit_limit_bytes: Option<u64>,
    pub committed_bytes: Option<u64>,
    pub kernel_stack_bytes: Option<u64>,
    pub page_tables_bytes: Option<u64>,
    pub locked_bytes: Option<u64>,
    pub dirty_bytes: Option<u64>,
    pub writeback_bytes: Option<u64>,
    pub swap_cached_bytes: Option<u64>,
    pub swap_in_bytes: Option<u64>,
    pub swap_out_bytes: Option<u64>,
    pub swap: Option<Swap>,
    pub pressure: Option<Pressure>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub agent_dispatch: Option<super::dispatch::Budget>,
}

#[derive(Serialize)]
pub struct Swap {
    pub total_bytes: u64,
    pub used_bytes: u64,
}

fn parse(meminfo: &str, psi: Option<&str>) -> Result<MemoryStatus> {
    let (total, used) = super::local::memory_fields(meminfo, true).context("無法取得記憶體容量")?;
    let to_bytes = |kib: u64| kib.checked_mul(1024);
    let bytes = |name: &str| {
        meminfo.lines().find_map(|line| {
            let (key, value) = line.split_once(':')?;
            if key != name {
                return None;
            }
            let mut fields = value.split_ascii_whitespace();
            let number = fields.next()?.parse::<u64>().ok()?;
            (fields.next()? == "kB").then(|| to_bytes(number)).flatten()
        })
    };
    let shared = bytes("Shmem");
    let pressure = psi.and_then(|raw| pressure::parse(raw, true));
    Ok(MemoryStatus {
        total_bytes: to_bytes(total).context("記憶體容量超出範圍")?,
        used_bytes: to_bytes(used).context("記憶體用量超出範圍")?,
        available_bytes: to_bytes(total - used).context("可用記憶體超出範圍")?,
        available_estimated: bytes("MemAvailable").is_none() || bytes("AgenticOSEstimated").is_some(),
        free_bytes: bytes("MemFree"),
        // Cached 包含 tmpfs 與共享記憶體。扣除 Shmem 後才顯示為檔案快取。
        file_cache_bytes: bytes("Cached")
            .zip(shared)
            .map(|(cache, shared)| cache.saturating_sub(shared)),
        shared_bytes: shared,
        reclaimable_slab_bytes: bytes("SReclaimable"),
        unreclaimable_slab_bytes: bytes("SUnreclaim"),
        active_bytes: bytes("Active"),
        active_anonymous_bytes: bytes("Active(anon)"),
        active_file_bytes: bytes("Active(file)"),
        inactive_bytes: bytes("Inactive"),
        inactive_anonymous_bytes: bytes("Inactive(anon)"),
        inactive_file_bytes: bytes("Inactive(file)"),
        anonymous_bytes: bytes("AnonPages"),
        buffer_bytes: bytes("Buffers"),
        file_backed_bytes: bytes("AgenticOSFileBacked"),
        wired_bytes: bytes("AgenticOSWired"),
        purgeable_bytes: bytes("AgenticOSPurgeable"),
        compressed_bytes: bytes("Zswap").or_else(|| bytes("AgenticOSCompressed")),
        commit_limit_bytes: bytes("CommitLimit"),
        committed_bytes: bytes("Committed_AS"),
        kernel_stack_bytes: bytes("KernelStack"),
        page_tables_bytes: bytes("PageTables"),
        locked_bytes: bytes("Mlocked"),
        dirty_bytes: bytes("Dirty"),
        writeback_bytes: bytes("Writeback"),
        swap_cached_bytes: bytes("SwapCached"),
        swap_in_bytes: bytes("AgenticOSSwapIn"),
        swap_out_bytes: bytes("AgenticOSSwapOut"),
        swap: bytes("SwapTotal")
            .zip(bytes("SwapFree"))
            .and_then(|(total, free)| {
                Some(Swap {
                    total_bytes: total,
                    used_bytes: total.checked_sub(free)?,
                })
            }),
        pressure,
        agent_dispatch: super::dispatch::apple_memory(meminfo)
            .then(|| super::dispatch::apple_budget(meminfo)),
    })
}

pub fn read() -> Result<MemoryStatus> {
    let proc = Path::new("/proc");
    let meminfo = fs::read_to_string(proc.join("meminfo")).context("讀取 /proc/meminfo")?;
    let psi = fs::read_to_string(proc.join("pressure/memory")).ok();
    let mut memory = parse(&meminfo, psi.as_deref())?;
    if let Ok(vmstat) = fs::read_to_string(proc.join("vmstat")) {
        let page_size = unsafe { libc::sysconf(libc::_SC_PAGESIZE) };
        if page_size > 0 {
            for line in vmstat.lines() {
                let mut fields = line.split_ascii_whitespace();
                let target = match fields.next() {
                    Some("pswpin") => &mut memory.swap_in_bytes,
                    Some("pswpout") => &mut memory.swap_out_bytes,
                    _ => continue,
                };
                *target = fields.next().and_then(|n| n.parse::<u64>().ok())
                    .and_then(|pages| pages.checked_mul(page_size as u64));
            }
        }
    }
    Ok(memory)
}

impl MemoryStatus {
    pub fn metrics(&self) -> Vec<Metric> {
        let mut rows = Vec::with_capacity(38);
        let some = self.pressure.as_ref().and_then(|p| p.some.as_ref());
        let full = self.pressure.as_ref().and_then(|p| p.full.as_ref());
        let percent = self.used_bytes as f64 / self.total_bytes as f64 * 100.0;
        for (key, label, value) in [
            ("memory", "記憶體使用率", Some(percent)),
            (
                "memory_some",
                "部分工作停等（10 秒）",
                some.and_then(|p| p.avg10),
            ),
            (
                "memory_full",
                "所有工作停等（10 秒）",
                full.and_then(|p| p.avg10),
            ),
        ] {
            rows.push(Metric::text(
                key,
                label,
                &value.map_or("—".into(), |n| format!("{n:.2}")),
                if value.is_some() { "%" } else { "" },
            ));
        }
        if let Some(budget) = &self.agent_dispatch {
            rows.push(budget.metric());
        }
        let swap = self.swap.as_ref();
        for (key, label, value) in [
            ("memory_total", "總記憶體", Some(self.total_bytes)),
            ("memory_used", "已用記憶體", Some(self.used_bytes)),
            (
                "memory_available",
                "可用記憶體",
                (!self.available_estimated).then_some(self.available_bytes),
            ),
            (
                "memory_available_estimated",
                "可用記憶體（估計）",
                self.available_estimated.then_some(self.available_bytes),
            ),
            (
                "memory_swap_used",
                "已用交換空間",
                swap.map(|s| s.used_bytes),
            ),
            (
                "memory_swap_total",
                "總交換空間",
                swap.map(|s| s.total_bytes),
            ),
            ("memory_free", "未使用記憶體", self.free_bytes),
            ("memory_cache", "檔案快取", self.file_cache_bytes),
            ("memory_shared", "共享記憶體", self.shared_bytes),
            (
                "memory_slab_reclaimable",
                "可回收核心快取",
                self.reclaimable_slab_bytes,
            ),
            (
                "memory_slab_unreclaimable",
                "不可回收核心快取",
                self.unreclaimable_slab_bytes,
            ),
            ("memory_active", "活動頁面", self.active_bytes),
            ("memory_active_anon", "活動匿名頁", self.active_anonymous_bytes),
            ("memory_active_file", "活動檔案頁", self.active_file_bytes),
            ("memory_inactive", "非活動頁面", self.inactive_bytes),
            ("memory_inactive_anon", "非活動匿名頁", self.inactive_anonymous_bytes),
            ("memory_inactive_file", "非活動檔案頁", self.inactive_file_bytes),
            ("memory_anonymous", "匿名頁面", self.anonymous_bytes),
            ("memory_buffers", "緩衝區", self.buffer_bytes),
            ("memory_file_backed", "檔案支援記憶體", self.file_backed_bytes),
            ("memory_wired", "常駐記憶體", self.wired_bytes),
            ("memory_purgeable", "可清除記憶體", self.purgeable_bytes),
            ("memory_compressed", "壓縮交換記憶體", self.compressed_bytes),
            ("memory_commit_limit", "記憶體承諾上限", self.commit_limit_bytes),
            ("memory_committed", "已承諾虛擬記憶體", self.committed_bytes),
            ("memory_kernel_stack", "核心堆疊", self.kernel_stack_bytes),
            ("memory_page_tables", "頁表", self.page_tables_bytes),
            ("memory_locked", "鎖定記憶體", self.locked_bytes),
            ("memory_dirty", "待寫回", self.dirty_bytes),
            ("memory_writeback", "寫回中", self.writeback_bytes),
            ("memory_swap_cached", "交換快取", self.swap_cached_bytes),
            ("memory_swap_in", "累計換入", self.swap_in_bytes),
            ("memory_swap_out", "累計換出", self.swap_out_bytes),
        ] {
            if let Some(bytes) = value {
                rows.push(Metric::text(key, label, &bytes.to_string(), "B"));
            }
        }
        rows
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn apple_memory_dispatch_matches_monitor_rows() -> Result<()> {
        let status = parse("MemTotal: 1000 kB\nMemAvailable: 700 kB\nActive: 280 kB\nInactive: 430 kB\nAgenticOSEstimated: 1 kB\nAgenticOSActiveCPUs: 8\nAgenticOSMemoryPressure: critical\n", None)?;
        let rows = status.metrics();
        assert_eq!(status.active_bytes, Some(280 * 1024));
        assert_eq!(status.inactive_bytes, Some(430 * 1024));
        assert_eq!(status.available_bytes, 700 * 1024);
        assert!(!rows.iter().any(|row| row.key == "memory_active_file"));
        assert_eq!(rows[3].key, "agent_dispatch");
        assert_eq!(rows[3].unit, "memory");
        assert_eq!(rows[3].value, format!("1 / {}", status.agent_dispatch.unwrap().capacity));
        Ok(())
    }

    #[test]
    fn kernel_and_writeback_metrics_keep_zero_and_skip_invalid_values() -> Result<()> {
        let report = parse(
            "MemTotal: 1000 kB\nMemAvailable: 600 kB\nKernelStack: 3 kB\nPageTables: 5 kB\nMlocked: 7 kB\nDirty: 9 kB\nWriteback: 0 kB\nSwapCached: 11 kB\nActive(anon): 13 kB\nActive(file): 0 kB\nInactive(anon): 2 kB\nInactive(file): 17 kB\nActive: 13 kB\nInactive: 19 kB\n",
            None,
        )?;
        let rows = report.metrics();
        for (key, kib) in [
            ("memory_kernel_stack", 3),
            ("memory_page_tables", 5),
            ("memory_locked", 7),
            ("memory_dirty", 9),
            ("memory_writeback", 0),
            ("memory_swap_cached", 11),
            ("memory_active", 13),
            ("memory_inactive", 19),
            ("memory_active_anon", 13),
            ("memory_inactive_anon", 2),
            ("memory_active_file", 0),
            ("memory_inactive_file", 17),
        ] {
            let row = rows.iter().find(|row| row.key == key).unwrap();
            assert_eq!(row.value, (kib * 1024).to_string());
            assert_eq!(row.unit, "B");
        }
        assert_eq!(report.used_bytes, 400 * 1024);
        let invalid = parse(
            "MemTotal: 1000 kB\nMemAvailable: 600 kB\nDirty: 5 MB\nMlocked: 18446744073709551615 kB\n",
            None,
        )?;
        assert_eq!(invalid.locked_bytes, None);
        assert_eq!(invalid.dirty_bytes, None);
        assert_eq!(invalid.writeback_bytes, None);
        assert!(!invalid.metrics().iter().any(|row| row.key == "memory_dirty"));
        Ok(())
    }

    #[test]
    fn pressure_and_memory_preserve_zero_and_the_kernels_available_estimate() -> Result<()> {
        let raw = "MemTotal: 1000 kB\nMemFree: 20 kB\nMemAvailable: 600 kB\nCached: 402 kB\nShmem: 2 kB\nSReclaimable: 300 kB\nSwapTotal: 100 kB\nSwapFree: 65 kB\n";
        let report = parse(
            raw,
            Some(
                "some avg10=0.41 avg60=1.45 avg300=0.38 total=175\nfull avg10=0.00 avg60=nan avg300=101 total=0\n",
            ),
        )?;
        assert_eq!(report.available_bytes, 600 * 1024);
        assert!(!report.available_estimated);
        assert_eq!(report.used_bytes, 400 * 1024);
        assert_eq!(report.file_cache_bytes, Some(400 * 1024));
        assert_eq!(report.swap.as_ref().unwrap().used_bytes, 35 * 1024);
        assert_eq!(report.metrics()[2].value, "0.00");
        let full = report.pressure.unwrap().full.unwrap();
        assert_eq!(
            (full.avg10, full.avg60, full.avg300, full.total_microseconds),
            (Some(0.0), None, None, Some(0))
        );
        Ok(())
    }

    #[test]
    fn legacy_kernel_distinguishes_no_swap_from_missing_pressure() -> Result<()> {
        let report = parse(
            "MemTotal: 1000 kB\nMemFree: 10 kB\nBuffers: 20 kB\nCached: 30 kB\nShmem: 4 kB\nSReclaimable: 50 kB\nSwapTotal: 0 kB\nSwapFree: 0 kB\n",
            None,
        )?;
        assert!(report.available_estimated);
        assert_eq!(report.available_bytes, 106 * 1024);
        assert_eq!(report.swap.as_ref().unwrap().total_bytes, 0);
        assert!(report.pressure.is_none());
        assert_eq!(report.metrics()[1].value, "—");
        assert!(parse("MemFree: 5 kB", None).is_err());
        Ok(())
    }
}
