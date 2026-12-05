//! 系統記憶體容量、交換用量與核心回報的記憶體停等。
use super::Metric;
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
    pub swap: Option<Swap>,
    pub pressure: Option<Pressure>,
}

#[derive(Serialize)]
pub struct Swap {
    pub total_bytes: u64,
    pub used_bytes: u64,
}

#[derive(Serialize)]
pub struct Pressure {
    pub some: Option<Stall>,
    pub full: Option<Stall>,
}

#[derive(Default, Serialize)]
pub struct Stall {
    pub avg10: Option<f64>,
    pub avg60: Option<f64>,
    pub avg300: Option<f64>,
    pub total_microseconds: Option<u64>,
}

fn stall(raw: &str, name: &str) -> Option<Stall> {
    let mut fields = raw.lines().find_map(|line| {
        let mut fields = line.split_ascii_whitespace();
        (fields.next()? == name).then_some(fields)
    })?;
    let mut output = Stall::default();
    for field in &mut fields {
        let Some((key, value)) = field.split_once('=') else {
            continue;
        };
        let percent = || {
            value
                .parse::<f64>()
                .ok()
                .filter(|n| (0.0..=100.0).contains(n))
        };
        match key {
            "avg10" => output.avg10 = percent(),
            "avg60" => output.avg60 = percent(),
            "avg300" => output.avg300 = percent(),
            "total" => output.total_microseconds = value.parse().ok(),
            _ => {}
        }
    }
    (output.avg10.is_some()
        || output.avg60.is_some()
        || output.avg300.is_some()
        || output.total_microseconds.is_some())
    .then_some(output)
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
    let pressure = psi.and_then(|raw| {
        let some = stall(raw, "some");
        let full = stall(raw, "full");
        (some.is_some() || full.is_some()).then_some(Pressure { some, full })
    });
    Ok(MemoryStatus {
        total_bytes: to_bytes(total).context("記憶體容量超出範圍")?,
        used_bytes: to_bytes(used).context("記憶體用量超出範圍")?,
        available_bytes: to_bytes(total - used).context("可用記憶體超出範圍")?,
        available_estimated: bytes("MemAvailable").is_none(),
        free_bytes: bytes("MemFree"),
        // Cached 包含 tmpfs 與共享記憶體。扣除 Shmem 後才顯示為檔案快取。
        file_cache_bytes: bytes("Cached")
            .zip(shared)
            .map(|(cache, shared)| cache.saturating_sub(shared)),
        shared_bytes: shared,
        reclaimable_slab_bytes: bytes("SReclaimable"),
        unreclaimable_slab_bytes: bytes("SUnreclaim"),
        swap: bytes("SwapTotal")
            .zip(bytes("SwapFree"))
            .and_then(|(total, free)| {
                Some(Swap {
                    total_bytes: total,
                    used_bytes: total.checked_sub(free)?,
                })
            }),
        pressure,
    })
}

pub fn read() -> Result<MemoryStatus> {
    let proc = Path::new("/proc");
    let meminfo = fs::read_to_string(proc.join("meminfo")).context("讀取 /proc/meminfo")?;
    let psi = fs::read_to_string(proc.join("pressure/memory")).ok();
    parse(&meminfo, psi.as_deref())
}

impl MemoryStatus {
    pub fn metrics(&self) -> Vec<Metric> {
        let mut rows = Vec::with_capacity(15);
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
