use super::system_io::io_sectors;
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{
    fs::{self, File},
    io::{self, BufRead, BufReader},
    os::unix::fs::{MetadataExt, OpenOptionsExt},
    path::{Path, PathBuf},
    time::{Duration, Instant},
};

struct Timing {
    read_ms: u64,
    write_ms: u64,
    busy_ms: u64,
    weighted_ms: u64,
    in_flight: u64,
}

struct Snapshot {
    device: String,
    major_minor: String,
    reads: u64,
    writes: u64,
    sectors: (u64, u64),
    timing: Option<Timing>,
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
            let sectors = io_sectors(fields.clone()).context("無法解析該裝置的扇區計數")?;
            let mut values = [0u64; 11];
            let mut count = 0;
            for (slot, value) in values.iter_mut().zip(fields) {
                *slot = value.parse().context("裝置 I/O 計數不是有效的整數")?;
                count += 1;
            }
            ensure!(count == 4 || count == 11, "裝置統計欄位不完整");
            let timing = (count == 11).then(|| Timing {
                read_ms: values[3],
                write_ms: values[7],
                in_flight: values[8],
                busy_ms: values[9],
                weighted_ms: values[10],
            });
            return Ok(Snapshot {
                device: name.into(),
                major_minor: format!("{major}:{minor}"),
                reads: values[0],
                writes: values[if count == 4 { 2 } else { 4 }],
                sectors,
                timing,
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
    read_iops: f64,
    write_iops: f64,
    read_bytes_per_sec: f64,
    write_bytes_per_sec: f64,
    read_await_ms: Option<f64>,
    write_await_ms: Option<f64>,
    avg_queue_depth: Option<f64>,
    busy_percent: Option<f64>,
    in_flight: Option<u64>,
    timing_available: bool,
    identity_check: &'static str,
}

fn interval(before: Snapshot, after: Snapshot, elapsed: Duration) -> Result<Report> {
    ensure!(
        before.device == after.device && before.major_minor == after.major_minor,
        "取樣期間裝置已變更，請重新查詢"
    );
    ensure!(!elapsed.is_zero(), "取樣時間必須大於零");
    let seconds = elapsed.as_secs_f64();
    let millis = seconds * 1000.;
    let delta = |a: u64, b: u64| b.checked_sub(a).context("裝置 I/O 計數已重設，請重新取樣");
    let reads = delta(before.reads, after.reads)?;
    let writes = delta(before.writes, after.writes)?;
    let mut report = Report {
        device: after.device,
        major_minor: after.major_minor,
        interval_ms: millis,
        read_iops: reads as f64 / seconds,
        write_iops: writes as f64 / seconds,
        read_bytes_per_sec: delta(before.sectors.0, after.sectors.0)? as f64 * 512. / seconds,
        write_bytes_per_sec: delta(before.sectors.1, after.sectors.1)? as f64 * 512. / seconds,
        read_await_ms: None,
        write_await_ms: None,
        avg_queue_depth: None,
        busy_percent: None,
        in_flight: None,
        timing_available: after.timing.is_some(),
        identity_check: "name_and_number",
    };
    match (before.timing, after.timing) {
        (Some(a), Some(b)) => {
            let read_ms = delta(a.read_ms, b.read_ms)?;
            let write_ms = delta(a.write_ms, b.write_ms)?;
            report.read_await_ms = (reads > 0).then(|| read_ms as f64 / reads as f64);
            report.write_await_ms = (writes > 0).then(|| write_ms as f64 / writes as f64);
            report.avg_queue_depth = Some(delta(a.weighted_ms, b.weighted_ms)? as f64 / millis);
            report.busy_percent = Some(delta(a.busy_ms, b.busy_ms)? as f64 / millis * 100.);
            report.in_flight = Some(b.in_flight);
        }
        (None, None) => {}
        _ => bail!("取樣期間裝置統計格式已變更，請重新查詢"),
    }
    Ok(report)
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
        println!(
            "裝置\t{} ({})\n取樣區間\t{:.1} ms",
            r.device, r.major_minor, r.interval_ms
        );
        println!(
            "每秒讀取／寫入次數\t{:.2} / {:.2}\n每秒讀取／寫入位元組\t{:.1} / {:.1}",
            r.read_iops, r.write_iops, r.read_bytes_per_sec, r.write_bytes_per_sec
        );
        for (label, value, unit) in [
            ("讀取平均等待", r.read_await_ms, " ms"),
            ("寫入平均等待", r.write_await_ms, " ms"),
            ("平均佇列深度", r.avg_queue_depth, ""),
            ("忙碌時間", r.busy_percent, "%"),
        ] {
            if let Some(v) = value {
                println!("{label}\t{v:.2}{unit}");
            } else {
                println!("{label}\t—");
            }
        }
        println!(
            "取樣結束時在途請求\t{}",
            r.in_flight.map_or_else(|| "—".into(), |v| v.to_string())
        );
        if !r.timing_available {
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
        assert_eq!((r.read_iops, r.write_iops), (2., 1.));
        assert_eq!(
            (r.read_bytes_per_sec, r.write_bytes_per_sec),
            (5120., 10240.)
        );
        assert_eq!((r.read_await_ms, r.write_await_ms), (Some(5.), Some(12.)));
        assert_eq!(
            (r.avg_queue_depth, r.busy_percent, r.in_flight),
            (Some(2.5), Some(75.), Some(1))
        );
        assert!(r.timing_available);
        let idle = || row(id, "0 0 0 0 0 0 0 0 0 0 0", "179:0");
        let r = interval(idle()?, idle()?, Duration::from_secs(1))?;
        assert!(r.read_await_ms.is_none() && r.write_await_ms.is_none());
        assert_eq!((r.avg_queue_depth, r.busy_percent), (Some(0.), Some(0.)));
        Ok(())
    }
    #[test]
    fn disk_interval_legacy_reset_identity_and_malformed_rows() -> Result<()> {
        let id = "179 3 mmcblk0p3";
        let old = || row(id, "10 40 50 70", "179:3");
        let b = row(id, "12 42 54 76", "mmcblk0p3")?;
        let r = interval(old()?, b, Duration::from_secs(2))?;
        assert_eq!(
            (
                r.read_iops,
                r.write_iops,
                r.read_bytes_per_sec,
                r.write_bytes_per_sec
            ),
            (1., 2., 512., 1536.)
        );
        assert!(
            !r.timing_available
                && r.avg_queue_depth.is_none()
                && r.in_flight.is_none()
                && r.busy_percent.is_none()
                && r.read_await_ms.is_none()
                && r.write_await_ms.is_none()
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
        assert_eq!(huge.read_bytes_per_sec, 512.);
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
