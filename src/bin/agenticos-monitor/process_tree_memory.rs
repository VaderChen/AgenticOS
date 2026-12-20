//! 只掃描一次父子關係，依快照順序讀取有限筆記憶體映射。
use super::{Link, Skipped, activity, child_index, push_children, short_name, stat};
use agenticos::monitor::process_memory;
use anyhow::{Context, Result, ensure};
use rustix::fs::{Mode, OFlags, openat};
use serde::Serialize;
use std::{cmp::Reverse, collections::HashSet, fs::File, path::Path};

const SAMPLE_LIMIT: usize = 256;
const TOP: usize = 12;

#[derive(Serialize)]
struct Member {
    pid: u32,
    ppid: u32,
    start_ticks: u64,
    depth: u32,
    name: String,
    name_truncated: bool,
    pss_kib: u64,
    rss_kib: u64,
    private_kib: Option<u64>,
    swap_pss_kib: Option<u64>,
}

#[derive(Serialize)]
struct Report {
    pid: u32,
    start_ticks: u64,
    visible: usize,
    sampled: usize,
    complete: bool,
    discovery: Skipped,
    skipped: Skipped,
    limited: usize,
    pss_kib: Option<u64>,
    rss_kib: Option<u64>,
    private_kib: Option<u64>,
    swap_pss_kib: Option<u64>,
    other_count: usize,
    other_pss_kib: Option<u64>,
    top: Vec<Member>,
}

fn add(total: &mut Option<u64>, value: Option<u64>) -> Result<()> {
    *total = match (*total, value) {
        (Some(a), Some(b)) => Some(a.checked_add(b).context("程序記憶體總計超出範圍")?),
        _ => None,
    };
    Ok(())
}

impl Report {
    fn include(&mut self, member: Member) -> Result<()> {
        add(&mut self.pss_kib, Some(member.pss_kib))?;
        add(&mut self.rss_kib, Some(member.rss_kib))?;
        add(&mut self.private_kib, member.private_kib)?;
        add(&mut self.swap_pss_kib, member.swap_pss_kib)?;
        self.sampled += 1;
        let key = |m: &Member| (Reverse(m.pss_kib), m.pid);
        let i = self.top.partition_point(|m| key(m) < key(&member));
        if i < TOP {
            if self.top.len() == TOP {
                self.top.pop();
            }
            self.top.insert(i, member);
        }
        Ok(())
    }
}

fn sample(
    directory: &File,
    link: Link,
    depth: u32,
    buf: &mut [u8; 1024],
    skipped: &mut Skipped,
) -> Option<Member> {
    // 先確認索引中的程序仍在原位。開啟後一律用同一個程序目錄讀取映射。
    match stat(directory, link.pid, buf, |now, _| now) {
        Ok(now) if now == link => (),
        Ok(_) => {
            skipped.changed += 1;
            return None;
        }
        Err(e) => {
            skipped.record(&e);
            return None;
        }
    }
    let dir = match openat(
        directory,
        link.pid.to_string(),
        OFlags::RDONLY | OFlags::CLOEXEC | OFlags::DIRECTORY,
        Mode::empty(),
    ) {
        Ok(fd) => File::from(fd),
        Err(e) => {
            skipped.record(&e.into());
            return None;
        }
    };
    let values = process_memory::read_mappings(&dir);
    let (name, name_truncated) = match stat(directory, link.pid, buf, |now, name| {
        (now == link).then(|| short_name(name))
    }) {
        Ok(Some(name)) => name,
        Ok(None) => {
            skipped.changed += 1;
            return None;
        }
        Err(e) => {
            skipped.record(&e);
            return None;
        }
    };
    let Ok((_, kib)) = values else {
        skipped.unreadable += 1;
        return None;
    };
    let (Some(&pss_kib), Some(&rss_kib)) = (kib.get("pss"), kib.get("mem")) else {
        skipped.unreadable += 1;
        return None;
    };
    Some(Member {
        pid: link.pid,
        ppid: link.ppid,
        start_ticks: link.start,
        depth,
        name,
        name_truncated,
        pss_kib,
        rss_kib,
        private_kib: kib.get("private_rss").copied(),
        swap_pss_kib: kib.get("swap_pss").copied(),
    })
}

fn collect(
    procfs: &Path,
    pid: u32,
    expected: Option<u64>,
    observer: Option<u32>,
) -> Result<Report> {
    let dir = File::open(procfs)?;
    let mut buf = [0; 1024];
    let root = stat(&dir, pid, &mut buf, |link, _| link).context("無法取得根程序身分")?;
    if expected.is_some_and(|ticks| ticks != root.start) {
        return Err(rustix::io::Errno::STALE).context("程序啟動時間已變更");
    }
    let mut report = Report {
        pid,
        start_ticks: root.start,
        visible: 0,
        sampled: 0,
        complete: false,
        discovery: Skipped::default(),
        skipped: Skipped::default(),
        limited: 0,
        pss_kib: Some(0),
        rss_kib: Some(0),
        private_kib: Some(0),
        swap_pss_kib: Some(0),
        other_count: 0,
        other_pss_kib: None,
        top: Vec::with_capacity(TOP),
    };
    let index = child_index(&dir, root, &mut buf, &mut report.discovery)?;
    let mut pending = vec![(root, 0)];
    let mut visited = HashSet::new();
    while let Some((link, depth)) = pending.pop() {
        // 查詢桌面或呼叫端的後代時，不把本次取樣器算成應用程式的用量。
        if Some(link.pid) == observer && link.pid != pid {
            continue;
        }
        if !visited.insert(link.pid) {
            report.discovery.changed += 1;
            continue;
        }
        report.visible += 1;
        if report.visible > SAMPLE_LIMIT {
            report.limited += 1;
        } else if let Some(row) = sample(&dir, link, depth, &mut buf, &mut report.skipped) {
            report.include(row)?;
        }
        push_children(&index, link, depth, &mut pending, &mut report.discovery);
    }
    let end = stat(&dir, pid, &mut buf, |link, _| link).context("取樣期間根程序已結束")?;
    if end != root {
        return Err(rustix::io::Errno::STALE).context("取樣期間根程序身分或父 PID 已變更");
    }
    if report.sampled == 0 {
        report.pss_kib = None;
        report.rss_kib = None;
        report.private_kib = None;
        report.swap_pss_kib = None;
    }
    report.other_count = report.sampled - report.top.len();
    report.other_pss_kib = report
        .pss_kib
        .map(|sum| sum - report.top.iter().map(|m| m.pss_kib).sum::<u64>());
    let d = &report.discovery;
    report.complete =
        report.sampled == report.visible && d.vanished + d.unreadable + d.changed == 0;
    Ok(report)
}

fn read(pid: &str, expected: Option<u64>) -> Result<Report> {
    collect(
        Path::new("/proc"),
        activity::positive_pid(pid)?,
        expected,
        Some(std::process::id()),
    )
}

pub(crate) fn write_ui(pid: &str, start: u64, out: &mut impl std::io::Write) -> Result<()> {
    let report = read(pid, Some(start))?;
    let amount = |n: Option<u64>| n.map_or_else(|| "-".to_owned(), |v| v.to_string());
    let d = report.discovery;
    writeln!(
        out,
        "B\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}",
        report.sampled,
        report.visible,
        d.vanished + d.unreadable + d.changed,
        report.limited,
        amount(report.pss_kib),
        amount(report.rss_kib),
        amount(report.private_kib),
        amount(report.swap_pss_kib),
        amount(report.other_pss_kib)
    )?;
    for m in report.top {
        writeln!(
            out,
            "J\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}{}",
            m.pid,
            m.ppid,
            m.depth,
            m.start_ticks,
            m.pss_kib,
            m.rss_kib,
            amount(m.private_kib),
            amount(m.swap_pss_kib),
            m.name,
            if m.name_truncated { "…" } else { "" }
        )?;
    }
    writeln!(out, "END\tok")?;
    Ok(())
}

pub(crate) fn print(args: &[String]) -> Result<()> {
    let json = args.last().is_some_and(|s| s == "--json");
    let args = &args[..args.len() - usize::from(json)];
    ensure!(
        (1..=2).contains(&args.len()),
        "用法 agenticos-monitor process-tree-memory PID [START_TICKS] [--json]"
    );
    let expected = args
        .get(1)
        .map(|v| v.parse::<u64>())
        .transpose()
        .context("無效的程序啟動時間")?;
    let report = read(&args[0], expected)?;
    if json {
        println!("{}", serde_json::to_string(&report)?);
        return Ok(());
    }
    let amount = |v: Option<u64>| v.map_or_else(|| "—".to_string(), |n| n.to_string());
    println!(
        "根 PID {}  啟動刻度 {}  取樣 {}/{}  {}（KiB）",
        report.pid,
        report.start_ticks,
        report.sampled,
        report.visible,
        if report.complete {
            "合計"
        } else {
            "部分資料小計"
        }
    );
    println!(
        "PSS {}  RSS {}  私有常駐 {}  SwapPss {}",
        amount(report.pss_kib),
        amount(report.rss_kib),
        amount(report.private_kib),
        amount(report.swap_pss_kib)
    );
    if !report.complete {
        let d = report.discovery;
        let s = report.skipped;
        println!(
            "索引缺漏 {}（範圍未知）  取樣時退出 {}  無法讀取 {}  身分變更 {}  超出上限 {}",
            d.vanished + d.unreadable + d.changed,
            s.vanished,
            s.unreadable,
            s.changed,
            report.limited
        );
    }
    if report.other_count != 0 {
        println!(
            "排行之外另有 {} 個程序，合計 PSS {} KiB",
            report.other_count,
            amount(report.other_pss_kib)
        );
    }
    println!("PID\tPPID\t深度\tPSS\tRSS\t私有\t名稱");
    for row in report.top {
        println!(
            "{}\t{}\t{}\t{}\t{}\t{}\t{}{}",
            row.pid,
            row.ppid,
            row.depth,
            row.pss_kib,
            row.rss_kib,
            amount(row.private_kib),
            row.name,
            if row.name_truncated { "…" } else { "" }
        );
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    fn task(root: &Path, pid: u32, parent: u32, start: u64) -> Result<()> {
        let path = root.join(pid.to_string());
        fs::create_dir_all(&path)?;
        fs::write(
            path.join("stat"),
            format!("{pid} (主程序) S {parent} {}{start} 0 0\n", "0 ".repeat(17)),
        )?;
        Ok(())
    }

    #[test]
    fn rank_and_missing_fields_are_independent() -> Result<()> {
        let tmp = tempfile::tempdir()?;
        let path = tmp.path();
        for pid in 1..=21 {
            task(path, pid, if pid == 21 { 0 } else { pid / 2 }, pid as u64)?;
            fs::write(
                path.join(format!("{pid}/smaps_rollup")),
                format!(
                    "Rss: 100 kB\nPss: {} kB\nPrivate_Clean: 8 kB\nPrivate_Dirty: 2 kB\nSwapPss: 0 kB\n",
                    pid / 2
                ),
            )?;
        }
        let r = collect(path, 1, None, None)?;
        assert!(r.complete);
        assert!(collect(path, 1, Some(2), None).is_err());
        assert_eq!(collect(path, 1, Some(1), Some(20))?.sampled, 19);
        assert_eq!(r.other_count, 8);
        assert_eq!(r.other_pss_kib, Some(16));
        assert_eq!((r.sampled, r.visible, r.top.len()), (20, 20, 12));
        assert_eq!((r.top[0].pid, r.top[1].pid, r.top[2].pid), (20, 18, 19));
        assert_eq!(
            (r.pss_kib, r.rss_kib, r.private_kib, r.swap_pss_kib),
            (Some(100), Some(2000), Some(200), Some(0))
        );
        fs::remove_file(path.join("2/smaps_rollup"))?;
        fs::write(
            path.join("2/smaps"),
            "Rss: 70 kB\nPss: 2 kB\nRss: 31 kB\nPss: 4 kB\n",
        )?;
        fs::write(path.join("3/smaps_rollup"), "Rss: 100 kB\n")?;
        task(path, 22, 10, 1)?;
        let r = collect(path, 1, None, None)?;
        assert!(!r.complete);
        assert_eq!(
            (
                r.visible,
                r.sampled,
                r.skipped.unreadable,
                r.discovery.changed
            ),
            (20, 19, 1, 1)
        );
        assert_eq!(
            (r.pss_kib, r.rss_kib, r.private_kib, r.swap_pss_kib),
            (Some(104), Some(1901), None, None)
        );
        Ok(())
    }

    #[test]
    fn unknown_is_not_zero_and_budget_limits_mapping_reads() -> Result<()> {
        let tmp = tempfile::tempdir()?;
        let path = tmp.path();
        for pid in 1..=260 {
            task(path, pid, if pid == 1 { 0 } else { 1 }, 1)?;
        }
        let r = collect(path, 1, None, None)?;
        assert_eq!(
            (r.visible, r.limited, r.skipped.unreadable, r.sampled),
            (260, 4, 256, 0)
        );
        assert_eq!(
            (r.pss_kib, r.rss_kib, r.private_kib, r.swap_pss_kib),
            (None, None, None, None)
        );
        assert!(r.top.is_empty() && !r.complete);
        assert_eq!((r.other_count, r.other_pss_kib), (0, None));
        Ok(())
    }

    #[test]
    fn reused_moved_or_exited_members_are_not_counted() -> Result<()> {
        let tmp = tempfile::tempdir()?;
        let path = tmp.path();
        let dir = File::open(path)?;
        let mut s = Skipped::default();
        let mut buf = [0; 1024];
        let old = Link {
            pid: 2,
            ppid: 1,
            start: 12,
        };
        assert!(sample(&dir, old, 1, &mut buf, &mut s).is_none());
        for (parent, start) in [(1, 13), (3, 12)] {
            task(path, 2, parent, start)?;
            fs::write(path.join("2/smaps_rollup"), "Rss: 1 kB\nPss: 1 kB\n")?;
            assert!(sample(&dir, old, 1, &mut buf, &mut s).is_none());
        }
        assert_eq!((s.vanished, s.changed, s.unreadable), (1, 2, 0));
        assert!(add(&mut Some(u64::MAX), Some(1)).is_err());
        Ok(())
    }
}
