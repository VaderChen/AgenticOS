//! Linux 的運作時間，以及本次開機最近一個桌面工作階段的首幀時間。
use super::Metric;
use serde::Serialize;
use std::{
    fs::File,
    io::{self, Read},
};

const RECORD: &str = "/run/agenticos-boot-timing";

#[derive(Debug, Serialize)]
pub struct Status {
    pub uptime_ms: u64,
    pub awake_ms: u64,
    pub suspended_ms: Option<u64>,
    pub desktop: Option<DesktopTiming>,
}

#[derive(Debug, PartialEq, Eq, Serialize)]
pub struct DesktopTiming {
    pub boot_to_launch_ms: u64,
    pub launch_to_splash_ms: Option<u64>,
    pub boot_to_first_frame_ms: u64,
    pub launch_to_first_frame_ms: u64,
    pub launch_to_vulkan_frame_ms: Option<u64>,
    pub splash_frames: u32,
    pub first_frame_renderer: &'static str,
}

fn milliseconds(clock: libc::clockid_t) -> io::Result<u64> {
    let mut ts = libc::timespec {
        tv_sec: 0,
        tv_nsec: 0,
    };
    if unsafe { libc::clock_gettime(clock, &mut ts) } != 0 {
        return Err(io::Error::last_os_error());
    }
    u64::try_from(ts.tv_sec)
        .ok()
        .and_then(|sec| sec.checked_mul(1000))
        .and_then(|ms| ms.checked_add((ts.tv_nsec / 1_000_000) as u64))
        .ok_or_else(|| io::Error::other("核心時間無法換算為毫秒"))
}

fn bounded_text(path: &str) -> Option<String> {
    let mut value = String::new();
    File::open(path)
        .ok()?
        .take(257)
        .read_to_string(&mut value)
        .ok()?;
    (value.len() <= 256).then_some(value)
}

fn desktop_timing(record: &str, current_boot: &str, uptime_ms: u64) -> Option<DesktopTiming> {
    let fields: Vec<_> = record.strip_suffix('\n')?.splitn(9, '\t').collect();
    let [
        "v1",
        boot,
        launch,
        splash,
        desktop,
        vulkan,
        frames,
        renderer,
    ] = fields.as_slice()
    else {
        return None;
    };
    if boot.len() != 36 || *boot != current_boot.trim() {
        return None;
    }
    let launch = launch.parse::<u64>().ok()?;
    let splash = splash.parse::<u64>().ok()?;
    let desktop = desktop.parse::<u64>().ok()?;
    let vulkan = vulkan.parse::<u64>().ok()?;
    let splash_frames = frames.parse::<u32>().ok()?;
    let first_frame_renderer = match *renderer {
        "software" => "software",
        "vulkan" if desktop == vulkan => "vulkan",
        _ => return None,
    };
    if desktop == 0
        || launch > desktop
        || desktop > uptime_ms
        || ((splash_frames == 0) != (splash == 0))
        || (splash != 0 && !(launch..=desktop).contains(&splash))
        || (vulkan != 0 && !(desktop..=uptime_ms).contains(&vulkan))
    {
        return None;
    }
    Some(DesktopTiming {
        boot_to_launch_ms: launch,
        launch_to_splash_ms: (splash != 0).then(|| splash - launch),
        boot_to_first_frame_ms: desktop,
        launch_to_first_frame_ms: desktop - launch,
        launch_to_vulkan_frame_ms: (vulkan != 0).then(|| vulkan - launch),
        splash_frames,
        first_frame_renderer,
    })
}

pub fn read() -> io::Result<Status> {
    let snapshot = bounded_text(RECORD).and_then(|record| {
        let boot_id = bounded_text("/proc/sys/kernel/random/boot_id")?;
        Some((record, boot_id))
    });
    let awake_ms = milliseconds(libc::CLOCK_MONOTONIC)?;
    let uptime_ms = milliseconds(libc::CLOCK_BOOTTIME)?;
    let desktop =
        snapshot.and_then(|(record, boot_id)| desktop_timing(&record, &boot_id, uptime_ms));
    Ok(Status {
        uptime_ms,
        awake_ms,
        suspended_ms: uptime_ms.checked_sub(awake_ms),
        desktop,
    })
}

fn clock_duration(milliseconds: u64) -> String {
    let seconds = milliseconds / 1000;
    let clock = format!(
        "{:02}:{:02}:{:02}",
        seconds / 3600 % 24,
        seconds / 60 % 60,
        seconds % 60
    );
    if seconds >= 86400 {
        format!("{}d {clock}", seconds / 86400)
    } else {
        clock
    }
}

impl Status {
    pub fn metrics(&self) -> Vec<Metric> {
        let mut rows = vec![
            Metric::text(
                "boot_uptime",
                "系統運作時間",
                &clock_duration(self.uptime_ms),
                "",
            ),
            Metric::text(
                "boot_awake",
                "核心清醒時間",
                &clock_duration(self.awake_ms),
                "",
            ),
        ];
        if let Some(ms) = self.suspended_ms {
            rows.push(Metric::text(
                "boot_suspended",
                "核心休眠時間",
                &clock_duration(ms),
                "",
            ));
        }
        if let Some(desktop) = &self.desktop {
            let time = |key, title, ms: u64| -> Metric {
                if ms < 60_000 {
                    Metric::text(key, title, &format!("{}.{:03}", ms / 1000, ms % 1000), "s")
                } else {
                    Metric::text(
                        key,
                        title,
                        &format!("{}.{:03}", clock_duration(ms), ms % 1000),
                        "",
                    )
                }
            };
            rows.push(time(
                "boot_launch",
                "開機至桌面程序",
                desktop.boot_to_launch_ms,
            ));
            if let Some(ms) = desktop.launch_to_splash_ms {
                rows.push(time("boot_splash", "桌面啟動至動畫", ms));
            }
            rows.push(time(
                "boot_first",
                "開機至桌面首幀",
                desktop.boot_to_first_frame_ms,
            ));
            rows.push(time(
                "boot_desktop",
                "桌面程序至首幀",
                desktop.launch_to_first_frame_ms,
            ));
            if let Some(ms) = desktop.launch_to_vulkan_frame_ms {
                rows.push(time("boot_vulkan", "桌面啟動至 Vulkan 首幀", ms));
            }
            rows.push(Metric::text(
                "boot_renderer",
                "首幀合成器",
                desktop.first_frame_renderer,
                "",
            ));
        } else {
            rows.push(Metric::text("boot_desktop", "桌面程序至首幀", "—", ""));
        }
        rows
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rejects_stale_or_unordered_desktop_records() {
        let id = "d50f5f4f-e87d-4156-a7b7-446d7293fe00";
        let record = format!("v1\t{id}\t500\t550\t1200\t2400\t8\tsoftware\n");
        let timing = desktop_timing(&record, id, 2600).unwrap();
        assert_eq!(timing.launch_to_first_frame_ms, 700);
        assert_eq!(timing.launch_to_splash_ms, Some(50));
        assert_eq!(timing.launch_to_vulkan_frame_ms, Some(1900));
        assert!(desktop_timing(&record, "OTHER BOOT", 3000).is_none());
        assert!(desktop_timing(&record, id, 2200).is_none());
        assert!(desktop_timing(&record.replace("2400", "1000"), id, 3000).is_none());
        assert!(desktop_timing(&record.replace("software", "vulkan"), id, 3000).is_none());
        assert!(
            desktop_timing(
                &format!("v1\t{id}\t500\t0\t1000\t1000\t0\tvulkan\n"),
                id,
                3000
            )
            .is_some()
        );
        assert_eq!(clock_duration(90061000), "1d 01:01:01");
        let record = format!("v1\t{id}\t90061234\t0\t90062000\t0\t0\tsoftware\n");
        let status = Status {
            uptime_ms: 90_063_000,
            awake_ms: 90_063_000,
            suspended_ms: Some(0),
            desktop: desktop_timing(&record, id, 90_063_000),
        };
        let rows = status.metrics();
        assert_eq!(
            rows.iter()
                .find(|row| row.key == "boot_launch")
                .unwrap()
                .value,
            "1d 01:01:01.234"
        );
    }
}
