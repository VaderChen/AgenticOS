use super::system_io::{BlockActivity, BlockCounters};
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{
    fs::{self, File},
    io::{self, BufRead, BufReader},
    os::unix::fs::{MetadataExt, OpenOptionsExt},
    path::{Path, PathBuf},
    time::{Duration, Instant},
};

struct Snapshot {
    device: String,
    major_minor: String,
    counters: BlockCounters,
}

fn snapshot(mut table: impl BufRead, device: &str) -> Result<Snapshot> {
    let id = device.split_once(':');
    let mut line = String::new();
    while table.read_line(&mut line)? > 0 {
        let mut fields = line.split_ascii_whitespace();
        if let (Some(major), Some(minor), Some(name)) =
            (fields.next(), fields.next(), fields.next())
            && (name == device || id == Some((major, minor)))
        {
            return Ok(Snapshot {
                device: name.into(),
                major_minor: format!("{major}:{minor}"),
                counters: BlockCounters::parse(fields)?,
            });
        }
        line.clear();
    }
    bail!("目前核心無此區塊裝置，請以 lsblk 查看名稱或主次編號")
}

struct SysfsDevice {
    path: PathBuf,
    directory: File,
    sequence: Option<u64>,
}

fn disk_sequence(path: &Path) -> Result<Option<u64>> {
    // diskseq 屬於整個磁碟。分割區由其父磁碟提供相同序號。
    let attr = if path.join("partition").is_file() {
        "../diskseq"
    } else {
        "diskseq"
    };
    match fs::read_to_string(path.join(attr)) {
        Ok(value) => Ok(Some(value.trim().parse().context("核心裝置序號無法解析")?)),
        Err(e)
            if matches!(
                e.kind(),
                io::ErrorKind::NotFound | io::ErrorKind::PermissionDenied
            ) =>
        {
            Ok(None)
        }
        Err(e) => Err(e.into()),
    }
}

impl SysfsDevice {
    fn open(sys: &Path, device: &str) -> Result<Option<Self>> {
        let root = if device.contains(':') {
            "dev/block"
        } else {
            "class/block"
        };
        let path = sys.join(root).join(device);
        let directory = match File::options()
            .read(true)
            .custom_flags(libc::O_PATH | libc::O_DIRECTORY)
            .open(&path)
        {
            Ok(dir) => dir,
            Err(e)
                if matches!(
                    e.kind(),
                    io::ErrorKind::NotFound | io::ErrorKind::PermissionDenied
                ) =>
            {
                return Ok(None);
            }
            Err(e) => return Err(e.into()),
        };
        let sequence = disk_sequence(&path)?;
        Ok(Some(Self {
            path,
            directory,
            sequence,
        }))
    }
    fn verify(&self) -> Result<&'static str> {
        let old = self.directory.metadata()?;
        let now = fs::metadata(&self.path).context("取樣期間裝置已消失或無法存取")?;
        ensure!(
            (old.dev(), old.ino()) == (now.dev(), now.ino()),
            "取樣期間裝置已被替換，請重新取樣"
        );
        if let Some(seq) = self.sequence {
            ensure!(
                disk_sequence(&self.path)? == Some(seq),
                "取樣期間磁碟序號已變更，請重新取樣"
            );
            Ok("sysfs_diskseq")
        } else {
            Ok("sysfs_directory")
        }
    }
}

#[derive(Serialize)]
struct Report {
    device: String,
    major_minor: String,
    interval_ms: f64,
    #[serde(flatten)]
    activity: BlockActivity,
    identity_check: &'static str,
}

fn interval(before: Snapshot, after: Snapshot, elapsed: Duration) -> Result<Report> {
    ensure!(
        before.device == after.device && before.major_minor == after.major_minor,
        "取樣期間裝置已變更，請重新查詢"
    );
    Ok(Report {
        device: after.device,
        major_minor: after.major_minor,
        interval_ms: elapsed.as_secs_f64() * 1000.,
        activity: before.counters.activity(after.counters, elapsed)?,
        identity_check: "name_and_number",
    })
}

pub(super) fn print(device: &str, json: bool) -> Result<()> {
    ensure!(
        !device.is_empty()
            && device.len() <= 255
            && !device.starts_with('-')
            && !matches!(device, "." | "..")
            && !device
                .chars()
                .any(|c| c.is_whitespace() || c.is_control() || c == '/'),
        "請提供核心裝置名稱或主:次編號，例如 mmcblk0 或 179:0"
    );
    let read = || snapshot(BufReader::new(File::open("/proc/diskstats")?), device);
    let identity = SysfsDevice::open(Path::new("/sys"), device)?;
    let before = read()?;
    let start = Instant::now();
    std::thread::sleep(Duration::from_secs(1));
    let after = read()?;
    let mut r = interval(before, after, start.elapsed())?;
    if let Some(identity) = identity {
        r.identity_check = identity.verify()?;
    }
    if json {
        println!("{}", serde_json::to_string(&r)?);
    } else {
        let a = &r.activity;
        println!(
            "裝置\t{} ({})\n取樣區間\t{:.1} ms",
            r.device, r.major_minor, r.interval_ms
        );
        println!(
            "每秒讀取／寫入次數\t{:.2} / {:.2}\n每秒讀取／寫入位元組\t{:.1} / {:.1}",
            a.read_iops, a.write_iops, a.read_bytes_per_sec, a.write_bytes_per_sec
        );
        for (label, value, unit) in [
            ("每次讀取平均大小", a.avg_read_bytes, " B"),
            ("每次寫入平均大小", a.avg_write_bytes, " B"),
            ("讀取平均等待", a.read_await_ms, " ms"),
            ("寫入平均等待", a.write_await_ms, " ms"),
            ("平均佇列深度", a.avg_queue_depth, ""),
            ("忙碌時間", a.busy_percent, "%"),
        ] {
            if let Some(v) = value {
                println!("{label}\t{v:.2}{unit}");
            } else {
                println!("{label}\t—");
            }
        }
        println!(
            "取樣結束時在途請求\t{}",
            a.in_flight.map_or_else(|| "—".into(), |v| v.to_string())
        );
        if !a.timing_available {
            println!("此核心提供四欄分割區統計，沒有等待或佇列計時。");
        }
        if r.identity_check == "name_and_number" {
            println!("只有程序檔案系統可供核對，取樣期間同名、同編號的裝置更換可能無從辨識。");
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Cursor;
    fn row(id: &str, values: &str, device: &str) -> Result<Snapshot> {
        let table = format!("7 0 loop0 0 0 0 0\n{id} {values}\n");
        snapshot(Cursor::new(table), device)
    }
    #[test]
    fn disk_interval_kernel_fields_and_millisecond_units() -> Result<()> {
        let id = "179 0 mmcblk0";
        let a = row(id, "100 2 300 10 250 6 700 70 5 1000 2000", "179:0")?;
        let b = row(
            id,
            "104 4 320 30 252 8 740 94 1 2500 7000 7 8 9 10 11 12",
            "mmcblk0",
        )?;
        let r = interval(a, b, Duration::from_secs(2))?;
        let json = serde_json::to_value(&r)?;
        assert_eq!(json["read_await_ms"], 5.);
        assert_eq!(json["write_iops"], 1.);
        assert_eq!(json["avg_read_bytes"], 2560.);
        assert_eq!(json["avg_write_bytes"], 10240.);
        assert_eq!((r.activity.read_iops, r.activity.write_iops), (2., 1.));
        assert_eq!(
            (
                r.activity.read_bytes_per_sec,
                r.activity.write_bytes_per_sec
            ),
            (5120., 10240.)
        );
        assert_eq!(
            (r.activity.read_await_ms, r.activity.write_await_ms),
            (Some(5.), Some(12.))
        );
        assert_eq!(
            (
                r.activity.avg_queue_depth,
                r.activity.busy_percent,
                r.activity.in_flight
            ),
            (Some(2.5), Some(75.), Some(1))
        );
        assert!(r.activity.timing_available);
        let idle = || row(id, "0 0 0 0 0 0 0 0 0 0 0", "179:0");
        let r = interval(idle()?, idle()?, Duration::from_secs(1))?;
        assert_eq!((r.activity.avg_read_bytes, r.activity.avg_write_bytes), (None, None));
        assert!(r.activity.read_await_ms.is_none() && r.activity.write_await_ms.is_none());
        assert_eq!(
            (r.activity.avg_queue_depth, r.activity.busy_percent),
            (Some(0.), Some(0.))
        );
        Ok(())
    }
    #[test]
    fn disk_interval_legacy_reset_identity_and_malformed_rows() -> Result<()> {
        let id = "179 3 mmcblk0p3";
        let old = || row(id, "10 40 50 70", "179:3");
        let b = row(id, "12 42 54 76", "mmcblk0p3")?;
        let r = interval(old()?, b, Duration::from_secs(2))?;
        assert_eq!((r.activity.avg_read_bytes, r.activity.avg_write_bytes), (Some(512.), Some(768.)));
        assert_eq!(
            (
                r.activity.read_iops,
                r.activity.write_iops,
                r.activity.read_bytes_per_sec,
                r.activity.write_bytes_per_sec
            ),
            (1., 2., 512., 1536.)
        );
        assert!(
            !r.activity.timing_available
                && r.activity.avg_queue_depth.is_none()
                && r.activity.in_flight.is_none()
                && r.activity.busy_percent.is_none()
                && r.activity.read_await_ms.is_none()
                && r.activity.write_await_ms.is_none()
        );
        assert!(interval(old()?, old()?, Duration::ZERO).is_err());
        for (id2, values) in [
            ("179 4 mmcblk0p3", "12 42 54 76"),
            (id, "9 42 54 76"),
            (id, "12 0 42 0 54 0 76 0 0 0 0"),
        ] {
            assert!(
                interval(
                    old()?,
                    row(id2, values, "mmcblk0p3")?,
                    Duration::from_secs(1)
                )
                .is_err()
            );
        }
        for value in [
            "1 2 3",
            "1 2 3 4 5 6 7",
            "1 xyz 3 4",
            "1 18446744073709551616 3 4",
        ] {
            assert!(row(id, value, "179:3").is_err());
        }
        assert!(row(id, "1 2 3 4", "missing").is_err());
        let huge = interval(
            row(id, "1 18446744073709551614 0 0", "179:3")?,
            row(id, "2 18446744073709551615 0 0", "179:3")?,
            Duration::from_secs(1),
        )?;
        assert_eq!(huge.activity.read_bytes_per_sec, 512.);
        assert_eq!(huge.identity_check, "name_and_number");
        Ok(())
    }
    #[test]
    fn disk_interval_rejects_reused_device_and_media_change() -> Result<()> {
        use std::os::unix::fs::symlink;
        let root = tempfile::tempdir()?;
        let sys = root.path();
        assert!(SysfsDevice::open(sys, "8:1")?.is_none());
        let by_num = sys.join("dev/block");
        let by_name = sys.join("class/block");
        let disk = sys.join("devices/sda");
        let part = disk.join("sda1");
        for dir in [&by_name, &by_num, &part] {
            fs::create_dir_all(dir)?;
        }
        symlink(&part, by_num.join("8:1"))?;
        symlink(&part, by_name.join("sda1"))?;
        fs::write(part.join("partition"), "1\n")?;
        let old_kernel = SysfsDevice::open(sys, "sda1")?.unwrap();
        assert_eq!(old_kernel.verify()?, "sysfs_directory");
        fs::write(disk.join("diskseq"), "7\n")?;
        let media = SysfsDevice::open(sys, "8:1")?.unwrap();
        assert_eq!(media.verify()?, "sysfs_diskseq");
        fs::write(disk.join("diskseq"), "8\n")?;
        assert!(media.verify().is_err());
        fs::rename(&part, disk.join("removed"))?;
        assert!(old_kernel.verify().is_err());
        fs::create_dir(&part)?;
        assert!(old_kernel.verify().is_err());
        Ok(())
    }
}
