//! 讀取 Linux 交換裝置、分頁活動及使用中的 zram 壓縮統計。
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    ffi::OsStr,
    fs::{self, File},
    io::{self, Read, Seek, Write},
    os::unix::{
        ffi::OsStrExt,
        fs::{FileTypeExt, MetadataExt},
    },
    path::Path,
    time::{Duration, Instant},
};

const PAGE_BYTES: usize = 20 * 1024;
const PAGE_ROWS: usize = 8;
const UI_ROWS: usize = 64;

#[derive(Serialize)]
struct Report {
    total_bytes: u64,
    used_bytes: u64,
    device_count: usize,
    devices: Vec<Device>,
    next_cursor: Option<usize>,
    paging: Option<Paging>,
}

#[derive(Serialize)]
struct Device {
    path: String,
    kind: &'static str,
    size_bytes: u64,
    used_bytes: u64,
    priority: i32,
    zram: Option<Zram>,
}

#[derive(Serialize)]
struct Zram {
    device: String,
    algorithm: Option<String>,
    original_bytes: Option<u64>,
    compressed_bytes: Option<u64>,
    allocated_ram_bytes: Option<u64>,
    original_to_allocated_ratio: Option<f64>,
}

impl Zram {
    fn read(device: &str, path: &Path) -> Self {
        const LEGACY: [&str; 3] = ["orig_data_size", "compr_data_size", "mem_used_total"];
        let [original_bytes, compressed_bytes, allocated_ram_bytes] =
            if let Ok(text) = fs::read_to_string(path.join("mm_stat")) {
                let mut fields = text.split_ascii_whitespace();
                std::array::from_fn(|_| fields.next().and_then(|s| s.parse().ok()))
            } else {
                LEGACY.map(|name| {
                    fs::read_to_string(path.join(name))
                        .ok()?
                        .trim()
                        .parse()
                        .ok()
                })
            };
        let algorithm = fs::read_to_string(path.join("comp_algorithm"))
            .ok()
            .and_then(|text| {
                text.split_ascii_whitespace()
                    .find_map(|name| name.strip_prefix('[')?.strip_suffix(']'))
                    .map(str::to_owned)
            });
        Self {
            device: device.into(),
            algorithm,
            original_bytes,
            compressed_bytes,
            allocated_ram_bytes,
            original_to_allocated_ratio: original_bytes
                .zip(allocated_ram_bytes)
                .filter(|&(_, ram)| ram != 0)
                .map(|(original, ram)| original as f64 / ram as f64),
        }
    }
}

fn zram_for_device(path: &Path, sys_block: &Path) -> Option<Zram> {
    // 以區塊裝置的主次編號辨識 zram，支援別名，也避免把同名交換檔當成 zram。
    let meta = fs::metadata(path).ok()?;
    if !meta.file_type().is_block_device() {
        return None;
    }
    let id = meta.rdev();
    let entry = sys_block.join(format!("{}:{}", libc::major(id), libc::minor(id)));
    let target = fs::read_link(&entry).ok()?;
    let device = target.file_name()?.to_str()?;
    let number = device.strip_prefix("zram")?;
    if number.is_empty() || !number.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    Some(Zram::read(device, &entry))
}

fn parse_devices(raw: &[u8], page: Option<usize>, sys_block: &Path) -> Result<Report> {
    let mut lines = raw.split(|b| *b == b'\n');
    ensure!(
        lines
            .next()
            .is_some_and(|line| line.starts_with(b"Filename\t")),
        "交換裝置清單缺少欄名"
    );
    let mut report = Report {
        total_bytes: 0,
        used_bytes: 0,
        device_count: 0,
        devices: Vec::new(),
        next_cursor: None,
        paging: None,
    };
    let cursor = page.unwrap_or(0);
    let limit = if page.is_some() { PAGE_ROWS } else { UI_ROWS };
    let mut bytes = 0;
    let kib = |s| -> Result<u64> {
        str::from_utf8(s)?
            .parse::<u64>()?
            .checked_mul(1024)
            .context("交換容量超出範圍")
    };
    for line in lines.filter(|line| !line.is_empty()) {
        let cols: Vec<_> = line
            .split(|b| matches!(b, b' ' | b'\t'))
            .filter(|c| !c.is_empty())
            .collect();
        let [path, kind, size, used, priority] = *cols.as_slice() else {
            anyhow::bail!("第 {} 筆交換裝置欄位無效", report.device_count + 1);
        };
        let size_bytes = kib(size)?;
        let used_bytes = kib(used)?;
        report.total_bytes = report
            .total_bytes
            .checked_add(size_bytes)
            .context("交換總容量超出範圍")?;
        report.used_bytes = report
            .used_bytes
            .checked_add(used_bytes)
            .context("交換用量超出範圍")?;
        let index = report.device_count;
        report.device_count += 1;
        if index < cursor || report.next_cursor.is_some() {
            continue;
        }
        if report.devices.len() == limit {
            report.next_cursor = Some(index);
            continue;
        }
        let kind = match kind {
            b"partition" => "partition",
            b"file" => "file",
            _ => anyhow::bail!("核心回傳未知的交換裝置類型"),
        };
        let raw_path = super::system_io::unescape(path);
        let path = Path::new(OsStr::from_bytes(&raw_path));
        let device = Device {
            path: path.to_string_lossy().into_owned(),
            kind,
            size_bytes,
            used_bytes,
            priority: str::from_utf8(priority)?.parse()?,
            zram: if kind == "partition" {
                zram_for_device(path, sys_block)
            } else {
                None
            },
        };
        if page.is_some() {
            bytes += serde_json::to_vec(&device)?.len() + 1;
        }
        if bytes > PAGE_BYTES && !report.devices.is_empty() {
            report.next_cursor = Some(index);
        } else {
            report.devices.push(device);
        }
    }
    ensure!(
        cursor <= report.device_count,
        "交換裝置分頁位置已失效，請由 0 重新查詢"
    );
    Ok(report)
}

#[derive(Default, Copy, Clone)]
struct Counters {
    in_pages: Option<u64>,
    out_pages: Option<u64>,
}

fn counters(file: &mut File) -> Result<Counters> {
    let mut text = String::new();
    file.read_to_string(&mut text)?;
    let mut counts = Counters::default();
    for line in text.lines() {
        let mut fields = line.split_ascii_whitespace();
        let field = match fields.next() {
            Some("pswpin") => &mut counts.in_pages,
            Some("pswpout") => &mut counts.out_pages,
            _ => continue,
        };
        let value = fields.next().context("交換頁面計數缺少數值")?.parse()?;
        ensure!(
            field.replace(value).is_none() && fields.next().is_none(),
            "交換頁面計數欄位無效"
        );
    }
    Ok(counts)
}

#[derive(Clone, Copy, Serialize)]
struct Paging {
    page_bytes: u64,
    in_pages: Option<u64>,
    out_pages: Option<u64>,
    interval: Option<Interval>,
}

#[derive(Clone, Copy, Serialize)]
struct Interval {
    elapsed_seconds: f64,
    in_bytes_per_second: Option<f64>,
    out_bytes_per_second: Option<f64>,
}

fn rate(before: Option<u64>, after: Option<u64>, page_bytes: u64, seconds: f64) -> Option<f64> {
    Some(after?.checked_sub(before?)? as f64 * page_bytes as f64 / seconds)
}

fn paging(sample: bool) -> Result<Option<Paging>> {
    let Ok(mut file) = File::open("/proc/vmstat") else {
        return Ok(None);
    };
    let page_bytes = unsafe { libc::sysconf(libc::_SC_PAGESIZE) };
    ensure!(page_bytes > 0, "無法取得系統分頁大小");
    let page_bytes = page_bytes as u64;
    let before = counters(&mut file)?;
    if before.in_pages.is_none() && before.out_pages.is_none() {
        return Ok(None);
    }
    let (current, interval) = if sample {
        let start = Instant::now();
        std::thread::sleep(Duration::from_secs(1));
        file.rewind()?;
        let after = counters(&mut file)?;
        let elapsed_seconds = start.elapsed().as_secs_f64();
        (
            after,
            Some(Interval {
                elapsed_seconds,
                in_bytes_per_second: rate(
                    before.in_pages,
                    after.in_pages,
                    page_bytes,
                    elapsed_seconds,
                ),
                out_bytes_per_second: rate(
                    before.out_pages,
                    after.out_pages,
                    page_bytes,
                    elapsed_seconds,
                ),
            }),
        )
    } else {
        (before, None)
    };
    Ok(Some(Paging {
        page_bytes,
        in_pages: current.in_pages,
        out_pages: current.out_pages,
        interval,
    }))
}

fn write_ui(out: &mut impl Write, report: &Report) -> io::Result<()> {
    writeln!(out, "BEGIN\tswap")?;
    writeln!(
        out,
        "R\t0\tswap_capacity\t{}\t{}\t{}",
        report.device_count, report.used_bytes, report.total_bytes
    )?;
    let current = report.paging.as_ref();
    let interval = current.and_then(|sample| sample.interval);
    let number = |value: Option<u64>| value.map_or_else(String::new, |n| n.to_string());
    let speed = |value: Option<f64>| value.map_or_else(String::new, |n| format!("{n:.0}"));
    writeln!(
        out,
        "R\t1\tswap_paging\t\t{}\t{}\t\t{}\t{}",
        speed(interval.and_then(|sample| sample.in_bytes_per_second)),
        speed(interval.and_then(|sample| sample.out_bytes_per_second)),
        number(current.and_then(|sample| sample.in_pages)),
        number(current.and_then(|sample| sample.out_pages)),
    )?;
    for (index, device) in report.devices.iter().enumerate() {
        let kind = if device.zram.is_some() {
            "zram"
        } else {
            device.kind
        };
        write!(
            out,
            "R\t{}\tswap_device\t{}\t{}\t{}\t{kind}\t{}",
            index + 2,
            super::clean(&device.path),
            device.used_bytes,
            device.size_bytes,
            device.priority,
        )?;
        if let Some(zram) = &device.zram {
            let ratio = zram
                .original_to_allocated_ratio
                .map_or_else(String::new, |v| format!("{v:.2}"));
            write!(
                out,
                "\t{}\t{}\t{}\t{}\t{ratio}",
                super::clean(zram.algorithm.as_deref().unwrap_or_default()),
                number(zram.original_bytes),
                number(zram.compressed_bytes),
                number(zram.allocated_ram_bytes),
            )?;
        }
        writeln!(out)?;
    }
    writeln!(out, "END")
}

pub(super) fn run_ui(watch: bool) -> Result<()> {
    let mut out = io::BufWriter::new(io::stdout().lock());
    let mut previous: Option<(Instant, Paging)> = None;
    loop {
        match fs::read("/proc/swaps")
            .map_err(anyhow::Error::from)
            .and_then(|raw| parse_devices(&raw, None, Path::new("/sys/dev/block")))
        {
            Ok(mut report) => {
                let now = Instant::now();
                report.paging = paging(false).ok().flatten().map(|mut current| {
                    if let Some((last, before)) = previous {
                        let elapsed_seconds = now.duration_since(last).as_secs_f64();
                        current.interval = Some(Interval {
                            elapsed_seconds,
                            in_bytes_per_second: rate(
                                before.in_pages,
                                current.in_pages,
                                current.page_bytes,
                                elapsed_seconds,
                            ),
                            out_bytes_per_second: rate(
                                before.out_pages,
                                current.out_pages,
                                current.page_bytes,
                                elapsed_seconds,
                            ),
                        });
                    }
                    current
                });
                previous = report.paging.map(|current| (now, current));
                write_ui(&mut out, &report)?;
            }
            Err(error) if watch => {
                previous = None;
                writeln!(out, "ERR\t{}", super::clean(&error.to_string()))?;
            }
            Err(error) => return Err(error),
        }
        out.flush()?;
        if !watch {
            return Ok(());
        }
        std::thread::sleep(Duration::from_secs(1));
    }
}

pub(super) fn print(args: &[String]) -> Result<()> {
    let json = args.last().is_some_and(|s| s == "--json");
    let args = &args[..args.len() - usize::from(json)];
    let sample = args.last().is_some_and(|s| s == "--sample");
    let args = &args[..args.len() - usize::from(sample)];
    ensure!(
        args.len() <= 1,
        "用法：agenticos-monitor swap-status [CURSOR] [--sample] [--json]"
    );
    let cursor = args
        .first()
        .map_or(Ok(0), |arg| arg.parse())
        .context("分頁位置必須為非負整數")?;
    let swap = paging(sample)?;
    let mut report = parse_devices(
        &fs::read("/proc/swaps")?,
        Some(cursor),
        Path::new("/sys/dev/block"),
    )?;
    report.paging = swap;
    if json {
        println!("{}", serde_json::to_string(&report)?);
        return Ok(());
    }
    println!(
        "交換裝置 {} 個，已用 {} / {} KiB",
        report.device_count,
        report.used_bytes / 1024,
        report.total_bytes / 1024
    );
    let pages = |n: Option<u64>| n.map_or_else(|| "未知".into(), |n| n.to_string());
    if let Some(p) = report.paging {
        println!(
            "核心交換頁面（每頁 {} B）\t讀入 {}\t寫出 {}",
            p.page_bytes,
            pages(p.in_pages),
            pages(p.out_pages)
        );
        if let Some(interval) = p.interval {
            let show = |n: Option<f64>| {
                n.map_or_else(|| "未知".into(), |n| format!("{:.2} KiB/s", n / 1024.))
            };
            println!(
                "取樣 {:.3} 秒\t讀入 {}\t寫出 {}",
                interval.elapsed_seconds,
                show(interval.in_bytes_per_second),
                show(interval.out_bytes_per_second)
            );
        }
    }
    for dev in report.devices {
        println!(
            "{}\t{}\t{} / {} KiB\t優先序 {}",
            super::clean(&dev.path),
            dev.kind,
            dev.used_bytes / 1024,
            dev.size_bytes / 1024,
            dev.priority
        );
        if let Some(zram) = dev.zram {
            println!(
                "  {} ({})\t原始 {} B\t壓縮 {} B\t占用 RAM {} B",
                zram.device,
                zram.algorithm.as_deref().unwrap_or("未知"),
                pages(zram.original_bytes),
                pages(zram.compressed_bytes),
                pages(zram.allocated_ram_bytes)
            );
        }
    }
    if let Some(next) = report.next_cursor {
        println!("下一頁 agenticos-monitor swap-status {next}");
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    const HEADER: &[u8] = b"Filename\tType\tSize\tUsed\tPriority\n";

    #[test]
    fn escaped_paths_and_paged_usage_keep_system_totals() -> Result<()> {
        let mut input = HEADER.to_vec();
        input.extend_from_slice(br"/var/a\040b\134swap file 128 17 -2");
        input.push(b'\n');
        for n in 0..8 {
            input.extend_from_slice(format!("/dev/test{n}\tpartition 64 3 55\n").as_bytes());
        }
        let sys = tempfile::tempdir()?;
        let first = parse_devices(&input, Some(0), sys.path())?;
        assert_eq!((first.device_count, first.next_cursor), (9, Some(8)));
        assert_eq!(first.devices[0].path, "/var/a b\\swap");
        assert_eq!(first.devices[0].priority, -2);
        let last = parse_devices(&input, Some(8), sys.path())?;
        assert_eq!(last.devices[0].used_bytes, 3 * 1024);
        assert_eq!(last.total_bytes, 640 * 1024);
        assert_eq!(last.used_bytes, 41 * 1024);
        assert_eq!(last.next_cursor, None);
        assert!(parse_devices(&input, Some(10), sys.path()).is_err());
        assert_eq!(parse_devices(HEADER, Some(0), sys.path())?.device_count, 0);
        let overview = parse_devices(&input, None, sys.path())?;
        assert_eq!((overview.devices.len(), overview.next_cursor), (9, None));
        Ok(())
    }

    #[test]
    fn zram_statistics_use_allocator_footprint_and_read_legacy_fields() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let p = dir.path();
        fs::write(p.join("mm_stat"), "65536 1400 16384 0 16384 2 0 1 1\n")?;
        fs::write(p.join("comp_algorithm"), "lzo [lz4] zstd\n")?;
        let sample = Zram::read("zram0", p);
        assert_eq!(sample.algorithm.as_deref(), Some("lz4"));
        assert_eq!(sample.compressed_bytes, Some(1400));
        assert_eq!(sample.original_to_allocated_ratio, Some(4.));
        fs::remove_file(p.join("mm_stat"))?;
        fs::write(p.join("orig_data_size"), "8192\n")?;
        fs::write(p.join("mem_used_total"), "4096\n")?;
        let legacy = Zram::read("zram1", p);
        assert_eq!(legacy.compressed_bytes, None);
        assert_eq!(legacy.original_to_allocated_ratio, Some(2.));
        fs::write(p.join("mm_stat"), "0 0 0\n")?;
        assert_eq!(Zram::read("zram0", p).original_to_allocated_ratio, None);
        Ok(())
    }

    #[test]
    fn rates_use_the_running_kernels_page_size_and_preserve_unknowns() -> Result<()> {
        use std::io::Write;
        let mut source = tempfile::tempfile()?;
        source.write_all(b"nr_free_pages 300\npswpin 20\npswpout 100\n")?;
        source.rewind()?;
        let before = counters(&mut source)?;
        assert_eq!(rate(before.in_pages, Some(24), 16384, 2.), Some(32768.));
        assert_eq!(rate(before.out_pages, Some(100), 16384, 2.), Some(0.));
        assert_eq!(rate(before.out_pages, Some(3), 16384, 2.), None);
        assert_eq!(rate(None, Some(10), 16384, 2.), None);
        Ok(())
    }
}
