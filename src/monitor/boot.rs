//! Linux 運作時間，以及本次開機最早和最近的桌面首幀量測。
use super::Metric;
use serde::Serialize;
use std::{
    fs::File,
    io::{self, Read},
};

const RECORD: &str = "/run/agenticos-boot-timing";
const INITIAL_RECORD: &str = "/run/agenticos-first-desktop";

#[derive(Debug, Serialize)]
pub struct Status {
    pub uptime_ms: u64,
    pub awake_ms: u64,
    pub suspended_ms: Option<u64>,
    pub desktop: Option<DesktopTiming>,
    pub initial_desktop: Option<DesktopTiming>,
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize)]
pub struct DesktopTiming {
    pub boot_to_launch_ms: u64,
    pub launch_to_splash_ms: Option<u64>,
    pub boot_to_first_frame_ms: u64,
    pub launch_to_first_frame_ms: u64,
    pub launch_to_vulkan_frame_ms: Option<u64>,
    pub first_frame_to_vulkan_ms: Option<u64>,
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
        first_frame_to_vulkan_ms: (vulkan != 0).then(|| vulkan - desktop),
        splash_frames,
        first_frame_renderer,
    })
}

pub fn read() -> io::Result<Status> {
    let latest = bounded_text(RECORD);
    let initial = bounded_text(INITIAL_RECORD);
    let boot_id = if latest.is_some() || initial.is_some() {
        bounded_text("/proc/sys/kernel/random/boot_id")
    } else {
        None
    };
    let awake_ms = milliseconds(libc::CLOCK_MONOTONIC)?;
    let uptime_ms = milliseconds(libc::CLOCK_BOOTTIME)?;
    let parse = |snapshot: Option<String>| {
        desktop_timing(snapshot.as_deref()?, boot_id.as_deref()?, uptime_ms)
    };
    let desktop = parse(latest);
    let initial_desktop = earliest(parse(initial), desktop.as_ref());
    Ok(Status {
        uptime_ms,
        awake_ms,
        suspended_ms: uptime_ms.checked_sub(awake_ms),
        desktop,
        initial_desktop,
    })
}

fn earliest(saved: Option<DesktopTiming>, latest: Option<&DesktopTiming>) -> Option<DesktopTiming> {
    saved
        .filter(|initial| {
            latest.is_none_or(|latest| initial.boot_to_launch_ms < latest.boot_to_launch_ms)
        })
        .or_else(|| latest.cloned())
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
    pub fn earlier_desktop(&self) -> Option<&DesktopTiming> {
        self.initial_desktop.as_ref().filter(|initial| {
            self.desktop
                .as_ref()
                .is_none_or(|latest| initial.boot_to_launch_ms < latest.boot_to_launch_ms)
        })
    }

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
        if let Some(initial) = self.earlier_desktop() {
            rows.push(time(
                "boot_initial_first",
                "開機至最早桌面首幀",
                initial.boot_to_first_frame_ms,
            ));
            rows.push(time(
                "boot_initial_desktop",
                "最早桌面程序至首幀",
                initial.launch_to_first_frame_ms,
            ));
        }
        if let Some(desktop) = &self.desktop {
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
                if self.earlier_desktop().is_some() {
                    "開機至本次桌面首幀"
                } else {
                    "開機至桌面首幀"
                },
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
            if let Some(ms) = desktop.first_frame_to_vulkan_ms {
                rows.push(time("boot_vulkan_wait", "桌面首幀至 Vulkan 首幀", ms));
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
        assert_eq!(timing.first_frame_to_vulkan_ms, Some(1200));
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
            initial_desktop: None,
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

    #[test]
    fn keeps_the_earliest_desktop_when_the_service_restarts() {
        let id = "d50f5f4f-e87d-4156-a7b7-446d7293fe00";
        let first = desktop_timing(
            &format!("v1\t{id}\t500\t0\t1200\t2400\t0\tsoftware\n"),
            id,
            10000,
        );
        let last = desktop_timing(
            &format!("v1\t{id}\t6000\t0\t6350\t6350\t0\tvulkan\n"),
            id,
            10000,
        );
        assert_eq!(earliest(first.clone(), last.as_ref()), first);
        assert_eq!(earliest(None, last.as_ref()), last);
        assert_eq!(earliest(last.clone(), first.as_ref()), first);
        assert_eq!(earliest(first.clone(), None), first);
        let status = Status {
            uptime_ms: 10000,
            awake_ms: 10000,
            suspended_ms: Some(0),
            desktop: last,
            initial_desktop: first,
        };
        assert_eq!(
            status.earlier_desktop().unwrap().launch_to_first_frame_ms,
            700
        );
        let rows = status.metrics();
        assert_eq!(
            rows.iter()
                .find(|row| row.key == "boot_initial_first")
                .unwrap()
                .value,
            "1.200"
        );
        assert_eq!(
            rows.iter()
                .find(|row| row.key == "boot_desktop")
                .unwrap()
                .value,
            "0.350"
        );
        assert_eq!(
            rows.iter()
                .find(|row| row.key == "boot_vulkan_wait")
                .unwrap()
                .value,
            "0.000"
        );
    }
}
