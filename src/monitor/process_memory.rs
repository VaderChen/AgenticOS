use super::proc_entries::{parse_pid, start_ticks};
use anyhow::{Context, Result, ensure};
use rustix::fs::{Mode, OFlags, openat};
use serde::Serialize;
use std::{
    collections::BTreeMap,
    fs::File,
    io::{BufRead, BufReader, Read},
};

// 共用核心欄位、JSON 名稱與終端顯示順序。PSS 的細項只有支援的核心才會回報。
const FIELDS: &[(&str, &str, &str)] = &[
    ("Rss", "mem", "常駐記憶體（MEM）"),
    ("Pss", "pss", "按比例分攤的常駐記憶體（PSS）"),
    ("Private_Clean", "private_clean", "私有乾淨頁"),
    ("Private_Dirty", "private_dirty", "私有髒頁"),
    ("Shared_Clean", "shared_clean", "共享乾淨頁"),
    ("Shared_Dirty", "shared_dirty", "共享髒頁"),
    ("Anonymous", "anonymous", "匿名記憶體"),
    ("Pss_Anon", "pss_anon", "匿名 PSS"),
    ("Pss_File", "pss_file", "檔案 PSS"),
    ("Pss_Shmem", "pss_shmem", "共享記憶體 PSS"),
    ("Swap", "swap", "已交換"),
    ("SwapPss", "swap_pss", "按比例分攤的交換空間"),
    ("Private_Hugetlb", "private_hugetlb", "私有 HugeTLB 頁"),
    ("Shared_Hugetlb", "shared_hugetlb", "共享 HugeTLB 頁"),
];

const DERIVED: &[(&str, &str, &str)] = &[
    ("", "private_rss", "私有常駐記憶體"),
    ("", "shared_rss", "共享常駐記憶體"),
];

// status 是整個程序的計數，不能隨 smaps 中的每筆映射加總。
const STATUS_FIELDS: &[(&str, &str, &str)] = &[
    ("VmHWM", "peak_rss", "常駐記憶體峰值"),
    ("VmPeak", "peak_virtual", "虛擬記憶體峰值"),
    ("VmSize", "virtual_size", "虛擬記憶體"),
    ("VmLck", "locked", "鎖定記憶體"),
    ("VmPTE", "page_tables", "頁表用量"),
    ("VmPin", "pinned", "固定記憶體"),
    ("VmData", "virtual_data", "私有資料區（虛擬）"),
    ("VmStk", "virtual_stack", "堆疊（虛擬）"),
    ("VmExe", "virtual_code", "程式碼（虛擬）"),
    ("VmLib", "virtual_library", "共享函式庫程式碼（虛擬）"),
];

#[derive(Serialize)]
pub struct Breakdown {
    pub pid: u32,
    pub start_ticks: u64,
    pub source: &'static str,
    pub kib: BTreeMap<&'static str, u64>,
}

impl Breakdown {
    pub fn rows(&self) -> impl Iterator<Item = (&'static str, u64)> + '_ {
        FIELDS
            .iter()
            .chain(DERIVED)
            .chain(STATUS_FIELDS)
            .filter_map(|&(_, key, label)| self.kib.get(key).map(|&n| (label, n)))
    }

    pub fn metrics(&self) -> impl Iterator<Item = (&'static str, u64)> + '_ {
        FIELDS
            .iter()
            .chain(DERIVED)
            .chain(STATUS_FIELDS)
            .filter_map(|&(_, key, _)| self.kib.get(key).map(|&n| (key, n)))
    }
}

pub fn available(procfs: &std::path::Path) -> bool {
    procfs.join("self/smaps_rollup").is_file() || procfs.join("self/smaps").is_file()
}

fn totals(mut reader: impl BufRead) -> Result<BTreeMap<&'static str, u64>> {
    let mut values = BTreeMap::new();
    // 只保留辨識計量所需的行首；路徑可帶任意位元組且長度不受統計欄位限制。
    let mut line = Vec::with_capacity(96);
    loop {
        line.clear();
        if reader.by_ref().take(96).read_until(b'\n', &mut line)? == 0 {
            break;
        }
        if line.len() == 96 && line.last() != Some(&b'\n') {
            reader.skip_until(b'\n')?;
            continue;
        }
        let Some((field, value)) = std::str::from_utf8(&line)
            .ok()
            .and_then(|s| s.split_once(':'))
        else {
            continue;
        };
        let Some(&(_, key, _)) = FIELDS.iter().find(|&&(name, _, _)| name == field) else {
            continue;
        };
        let mut parts = value.split_ascii_whitespace();
        let n: u64 = parts.next().context("記憶體計數缺少數值")?.parse()?;
        ensure!(
            parts.next() == Some("kB") && parts.next().is_none(),
            "核心記憶體計數 {field} 的單位無法辨識"
        );
        let total = values.entry(key).or_insert(0u64);
        *total = total.checked_add(n).context("記憶體計數超出範圍")?;
    }
    ensure!(
        values.contains_key("mem"),
        "程序沒有可讀取的使用者空間記憶體映射"
    );
    // 常駐頁只合計同類的乾淨頁和髒頁，缺項不當成零。
    for (key, clean, dirty) in [
        ("private_rss", "private_clean", "private_dirty"),
        ("shared_rss", "shared_clean", "shared_dirty"),
    ] {
        if let (Some(clean), Some(dirty)) = (values.get(clean), values.get(dirty)) {
            let resident = clean.checked_add(*dirty).context("常駐記憶體超出範圍")?;
            values.insert(key, resident);
        }
    }
    Ok(values)
}

fn read_status(dir: &File, kib: &mut BTreeMap<&'static str, u64>) -> std::io::Result<()> {
    let file = openat(
        dir,
        c"status",
        OFlags::RDONLY | OFlags::CLOEXEC,
        Mode::empty(),
    )?;
    let mut bytes = Vec::new();
    File::from(file).take(65536).read_to_end(&mut bytes)?;
    for line in bytes.split_inclusive(|&b| b == b'\n') {
        let Some((name, value)) = line
            .strip_suffix(b"\n")
            .and_then(|line| std::str::from_utf8(line).ok())
            .and_then(|line| line.split_once(':'))
        else {
            continue;
        };
        let Some(&(_, key, _)) = STATUS_FIELDS.iter().find(|&&(field, _, _)| field == name) else {
            continue;
        };
        let mut parts = value.split_ascii_whitespace();
        if let Some(n) = parts.next().and_then(|v| v.parse::<u64>().ok())
            && parts.next() == Some("kB")
            && parts.next().is_none()
        {
            kib.insert(key, n);
        }
    }
    Ok(())
}

/// 從已開啟的程序目錄讀取映射。大量取樣時省去與常駐量無關的 status。
pub fn read_mappings(dir: &File) -> Result<(&'static str, BTreeMap<&'static str, u64>)> {
    let flags = OFlags::RDONLY | OFlags::CLOEXEC;
    let (source, file) = match openat(dir, c"smaps_rollup", flags, Mode::empty()) {
        Ok(file) => ("smaps_rollup", file),
        Err(rustix::io::Errno::NOENT) => ("smaps", openat(dir, c"smaps", flags, Mode::empty())?),
        Err(e) => return Err(e.into()),
    };
    Ok((source, totals(BufReader::new(File::from(file)))?))
}

fn read_directory(pid: u32, start_ticks: u64, dir: &File) -> Result<Breakdown> {
    let (source, mut kib) = read_mappings(dir)?;
    // 缺少額外計數時仍保留可用的映射統計。
    let _ = read_status(dir, &mut kib);
    Ok(Breakdown {
        pid,
        start_ticks,
        source,
        kib,
    })
}

pub fn read_for(raw: &str, expected: Option<u64>) -> Result<Breakdown> {
    let pid = parse_pid(raw)?;
    let dir = File::open(format!("/proc/{pid}"))
        .with_context(|| format!("無法開啟 PID {pid} 的程序目錄"))?;
    let started = start_ticks(&dir, c"stat")?;
    if expected.is_some_and(|expected| expected != started) {
        return Err(rustix::io::Errno::STALE).context("程序啟動時間已變更");
    }
    let report = read_directory(pid, started, &dir);
    if start_ticks(&dir, c"stat")? != started {
        return Err(rustix::io::Errno::STALE).context("程序啟動時間已變更");
    }
    report.with_context(|| format!("無法讀取 PID {pid} 的記憶體分類"))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    #[test]
    fn rollup_or_streamed_mapping_totals() -> Result<()> {
        let temp = tempfile::tempdir()?;
        let dir = File::open(temp.path())?;
        let mut maps = b"1000-2000 rw-p 0 00:00 0 ".to_vec();
        maps.extend(std::iter::repeat_n(0xff, 20000));
        maps.extend_from_slice(
            b"\nRss: 9 kB\nPss: 7 kB\nPrivate_Clean: 2 kB\nPrivate_Dirty: 3 kB\nSwap: 0 kB\n",
        );
        maps.extend_from_slice(b"2000-3000 rw-p 0 00:00 0\nRss: 14 kB\nPss: 10 kB\nPrivate_Clean: 3 kB\nPrivate_Dirty: 6 kB\nSwap: 3 kB\n");
        fs::write(temp.path().join("smaps"), maps)?;
        let older = read_directory(91, 42, &dir)?;
        assert_eq!(older.source, "smaps");
        assert_eq!(older.kib["mem"], 23);
        assert_eq!(older.kib["pss"], 17);
        assert_eq!(older.kib["private_clean"], 5);
        assert_eq!(older.kib["private_dirty"], 9);
        assert_eq!(older.kib["private_rss"], 14);
        assert_eq!(older.kib["swap"], 3);
        assert!(!older.kib.contains_key("pss_anon"));
        fs::write(
            temp.path().join("smaps_rollup"),
            b"Rss: 11 kB\nPss: 8 kB\nPss_Shmen: 5 kB\nPss_Shmem: 0 kB\n",
        )?;
        let modern = read_directory(91, 42, &dir)?;
        assert_eq!(modern.source, "smaps_rollup");
        assert_eq!(modern.kib.len(), 3);
        assert_eq!(modern.kib["pss_shmem"], 0);
        assert_eq!(modern.kib["mem"], 11);
        fs::write(temp.path().join("smaps_rollup"), b"Rss: 6 pages\n")?;
        assert!(read_directory(91, 42, &dir).is_err());
        fs::remove_file(temp.path().join("smaps_rollup"))?;
        fs::write(temp.path().join("smaps"), b"")?;
        assert!(read_directory(91, 42, &dir).is_err());
        Ok(())
    }

    #[test]
    fn resident_requires_both_counts_and_preserves_zero() -> Result<()> {
        let missing = totals(&b"Rss: 9 kB\nPrivate_Clean: 3 kB\n"[..])?;
        assert!(!missing.contains_key("private_rss"));
        let zero = totals(
            &b"Rss: 9 kB\nPrivate_Clean: 0 kB\nPrivate_Dirty: 0 kB\nPrivate_Hugetlb: 20 kB\n"[..],
        )?;
        assert_eq!(zero["private_rss"], 0);
        assert!(!zero.contains_key("shared_rss"));
        let shared = totals(
            &b"Rss: 9 kB\nShared_Clean: 4 kB\nShared_Dirty: 2 kB\nShared_Hugetlb: 8 kB\n"[..],
        )?;
        assert_eq!(shared["shared_rss"], 6);
        let large = format!(
            "Rss: 1 kB\nPrivate_Clean: {} kB\nPrivate_Dirty: 1 kB\n",
            u64::MAX
        );
        assert!(totals(large.as_bytes()).is_err());
        Ok(())
    }

    #[test]
    fn peaks_are_optional_and_separate_from_mapping_totals() -> Result<()> {
        let temp = tempfile::tempdir()?;
        let dir = File::open(temp.path())?;
        fs::write(
            temp.path().join("smaps"),
            b"Rss: 12 kB\nVmHWM: 100 kB\nRss: 18 kB\n",
        )?;
        fs::write(
            temp.path().join("status"),
            b"Name: \xff\nVmPeak: 900 kB\nVmSize: 800 kB\nVmLck: 0 kB\nVmPTE: 24 kB\nVmHWM:\t40 kB\n",
        )?;
        let report = read_directory(1, 2, &dir)?;
        assert_eq!(report.kib["mem"], 30);
        assert_eq!(report.kib["virtual_size"], 800);
        assert_eq!(report.kib["locked"], 0);
        assert_eq!(report.kib["page_tables"], 24);
        assert!(report.metrics().any(|row| row == ("peak_rss", 40)));
        assert!(report.rows().any(|row| row == ("虛擬記憶體峰值", 900)));
        fs::write(temp.path().join("status"), b"VmHWM: 9 pages\nVmPeak: 99 kB")?;
        assert_eq!(read_directory(1, 2, &dir)?.kib.len(), 1);
        Ok(())
    }

    #[test]
    fn live_process_includes_touched_private_pages() -> Result<()> {
        let mut pages = vec![0u8; 4 * 1024 * 1024];
        for at in (0..pages.len()).step_by(4096) {
            pages[at] = 1;
        }
        let pid = std::process::id().to_string();
        let mem = read_for(&pid, None)?;
        assert!(mem.kib["mem"] >= 4096 && mem.kib["private_dirty"] >= 4096);
        assert!(mem.kib["pss"] > 0 && mem.kib["pss"] <= mem.kib["mem"]);
        assert_eq!(
            mem.source,
            if std::path::Path::new("/proc/self/smaps_rollup").is_file() {
                "smaps_rollup"
            } else {
                "smaps"
            }
        );
        std::hint::black_box(pages);
        for pid in ["0", "../1", "-1", "+1", "2147483648"] {
            assert!(read_for(pid, None).is_err());
        }
        assert_eq!(
            read_for(&pid, Some(mem.start_ticks))?.start_ticks,
            mem.start_ticks
        );
        let stale = match read_for(&pid, Some(mem.start_ticks + 1)) {
            Ok(_) => panic!("接受了舊的程序啟動時間"),
            Err(error) => error,
        };
        assert_eq!(
            stale.downcast_ref::<rustix::io::Errno>(),
            Some(&rustix::io::Errno::STALE)
        );
        Ok(())
    }
}
