use super::{clean, visit_pids};
use anyhow::{Result, ensure};
use std::{
    collections::HashMap,
    fs,
    io::{self, Read, Write},
    path::Path,
    time::{Duration, Instant},
};

pub(super) fn split_stat(stat: &str) -> Option<(&str, &str)> {
    stat.split_once('(')?.1.rsplit_once(')')
}

struct Activity<'a> {
    name: &'a str,
    state: &'a str,
    parent: u32,
    ticks: u64,
    nice: i32,
    threads: u32,
    start: u64,
    virtual_bytes: u64,
    rss_pages: u64,
}

fn parse(stat: &str) -> Option<Activity<'_>> {
    let (name, rest) = split_stat(stat)?;
    let mut f = rest.split_ascii_whitespace();
    let state = f.next()?;
    let parent = f.next()?.parse().ok()?;
    let user: u64 = f.nth(9)?.parse().ok()?; // 第 14 欄 utime
    let system = f.next()?.parse().ok()?;
    let nice = f.nth(3)?.parse().ok()?;
    let threads = f.next()?.parse().ok()?;
    let start = f.nth(1)?.parse().ok()?;
    Some(Activity {
        name,
        state,
        parent,
        ticks: user.checked_add(system)?,
        nice,
        threads,
        start,
        virtual_bytes: f.next()?.parse().ok()?,
        rss_pages: f.next()?.parse().ok()?,
    })
}

type Samples = HashMap<(u32, u64), (u64, Instant)>;

fn sample(
    procfs: &Path,
    hz: f64,
    page_kib: u64,
    last: &Samples,
    out: &mut impl Write,
) -> Result<Samples> {
    let mut next = Samples::with_capacity(last.len());
    let mut pids = Vec::with_capacity(last.len());
    visit_pids(procfs, |pid, _| pids.push(pid))?;
    pids.sort_unstable();
    let mut bytes = Vec::new();
    writeln!(out, "BEGIN")?;
    out.flush()?;
    for (index, pid) in pids.into_iter().enumerate() {
        bytes.clear();
        match fs::File::open(procfs.join(pid.to_string()).join("stat"))
            .and_then(|mut file| file.read_to_end(&mut bytes))
        {
            Err(e)
                if matches!(e.kind(), io::ErrorKind::NotFound)
                    || e.raw_os_error() == Some(libc::ESRCH) =>
            {
                continue;
            }
            Err(_) => {
                writeln!(out, "U\t{pid}")?;
                continue;
            }
            Ok(_) => {}
        }
        let text = String::from_utf8_lossy(&bytes);
        let Some(p) = parse(&text) else {
            writeln!(out, "U\t{pid}")?;
            continue;
        };
        let id = (pid, p.start);
        let at = Instant::now();
        let usage = last
            .get(&id)
            .and_then(|&(ticks, when)| {
                let delta = p.ticks.checked_sub(ticks)?;
                let elapsed = at.duration_since(when).as_secs_f64();
                (elapsed > 0.).then(|| (1000. * delta as f64 / (hz * elapsed)).round() as i64)
            })
            .unwrap_or(-1);
        next.insert(id, (p.ticks, at));
        writeln!(
            out,
            "P\t{pid}\t{}\t{}\t{}\t{}\t{}\t{usage}\t{}\t{}\t{}\t{}",
            p.start,
            p.parent,
            p.state,
            p.threads,
            p.nice,
            p.rss_pages.saturating_mul(page_kib),
            p.virtual_bytes / 1024,
            p.ticks / hz as u64,
            clean(p.name)
        )?;
        if index % 32 == 0 {
            out.flush()?;
        }
    }
    writeln!(out, "END")?;
    out.flush()?;
    Ok(next)
}

pub(super) fn run(watch: bool) -> Result<()> {
    let hz = unsafe { libc::sysconf(libc::_SC_CLK_TCK) };
    let page = unsafe { libc::sysconf(libc::_SC_PAGESIZE) };
    ensure!(
        hz > 0 && page >= 1024,
        "無法取得核心計時頻率或記憶體頁面大小"
    );
    let mut out = io::BufWriter::new(io::stdout().lock());
    let mut last = Samples::new();
    loop {
        last = sample(
            Path::new("/proc"),
            hz as f64,
            page as u64 / 1024,
            &last,
            &mut out,
        )?;
        if !watch {
            return Ok(());
        }
        std::thread::sleep(Duration::from_secs(2));
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn includes_idle_kernel_tasks_and_separates_pid_reuse() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let task = dir.path().join("431");
        fs::create_dir(&task)?;
        let update = |start| {
            fs::write(
                task.join("stat"),
                format!("431 (a)\tb) S 2 1 1 0 0 0 0 0 0 0 200 100 0 0 20 -2 3 0 {start} 8192 0\n"),
            )
        };
        update(56)?;
        let mut last = Samples::new();
        last.insert((431, 55), (200, Instant::now() - Duration::from_secs(2)));
        let mut buf = Vec::new();
        let last = sample(dir.path(), 100., 4, &last, &mut buf)?;
        assert_eq!(
            String::from_utf8(buf)?,
            "BEGIN\nP\t431\t56\t2\tS\t3\t-2\t-1\t0\t8\t3\ta) b\nEND\n"
        );
        let mut buf = Vec::new();
        sample(dir.path(), 100., 4, &last, &mut buf)?;
        assert!(String::from_utf8(buf)?.contains("\t-2\t0\t0\t8\t3\t"));
        Ok(())
    }
}
