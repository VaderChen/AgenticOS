use super::{clean, read_proc_text, visit_pids};
use anyhow::{Context, Result, ensure};
use std::{
    borrow::Cow,
    collections::HashMap,
    io::{self, Write},
    path::Path,
    time::{Duration, Instant},
};

pub(super) fn split_stat(stat: &str) -> Option<(&str, &str)> {
    stat.split_once('(')?.1.rsplit_once(')')
}

#[derive(serde::Serialize)]
struct Activity<'a> {
    pid: u32,
    name: Cow<'a, str>,
    state: &'a str,
    ppid: u32,
    #[serde(skip)]
    ticks: u64,
    cpu_seconds: u64,
    nice: i32,
    threads: u32,
    start_ticks: u64,
    virtual_kib: u64,
    mem_kib: u64,
}

fn parse(pid: u32, stat: &str, hz: u64, page_kib: u64) -> Option<Activity<'_>> {
    let (name, rest) = split_stat(stat)?;
    let mut f = rest.split_ascii_whitespace();
    let state = f.next()?;
    let parent = f.next()?.parse().ok()?;
    let user: u64 = f.nth(9)?.parse().ok()?; // 第 14 欄 utime
    let system = f.next()?.parse().ok()?;
    let nice = f.nth(3)?.parse().ok()?;
    let threads = f.next()?.parse().ok()?;
    let start_ticks = f.nth(1)?.parse().ok()?;
    let ticks = user.checked_add(system)?;
    Some(Activity {
        pid,
        name: clean(name),
        state,
        ppid: parent,
        ticks,
        cpu_seconds: ticks / hz,
        nice,
        threads,
        start_ticks,
        virtual_kib: f.next()?.parse::<u64>().ok()? / 1024,
        mem_kib: f.next()?.parse::<u64>().ok()?.saturating_mul(page_kib),
    })
}

type Samples = HashMap<(u32, u64), (u64, Instant)>;

fn sample(
    procfs: &Path,
    hz: u64,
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
        let text = match read_proc_text(&procfs.join(pid.to_string()).join("stat"), &mut bytes) {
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
            Ok(text) => text,
        };
        let Some(p) = parse(pid, &text, hz, page_kib) else {
            writeln!(out, "U\t{pid}")?;
            continue;
        };
        let id = (pid, p.start_ticks);
        let at = Instant::now();
        let usage = last
            .get(&id)
            .and_then(|&(ticks, when)| {
                let delta = p.ticks.checked_sub(ticks)?;
                let elapsed = at.duration_since(when).as_secs_f64();
                (elapsed > 0.)
                    .then(|| (1000. * delta as f64 / (hz as f64 * elapsed)).round() as i64)
            })
            .unwrap_or(-1);
        next.insert(id, (p.ticks, at));
        writeln!(
            out,
            "P\t{pid}\t{}\t{}\t{}\t{}\t{}\t{usage}\t{}\t{}\t{}\t{}",
            p.start_ticks,
            p.ppid,
            p.state,
            p.threads,
            p.nice,
            p.mem_kib,
            p.virtual_kib,
            p.cpu_seconds,
            p.name
        )?;
        if index % 32 == 0 {
            out.flush()?;
        }
    }
    writeln!(out, "END")?;
    out.flush()?;
    Ok(next)
}

fn units() -> Result<(u64, u64)> {
    let hz = unsafe { libc::sysconf(libc::_SC_CLK_TCK) };
    let page = unsafe { libc::sysconf(libc::_SC_PAGESIZE) };
    ensure!(
        hz > 0 && page >= 1024,
        "無法取得核心計時頻率或記憶體頁面大小"
    );
    Ok((hz as u64, page as u64 / 1024))
}

pub(super) fn print_process(raw: &str, json: bool) -> Result<()> {
    let pid = raw
        .parse::<u32>()
        .ok()
        .filter(|p| (1..=i32::MAX as u32).contains(p) && raw.bytes().all(|c| c.is_ascii_digit()))
        .context("PID 必須是正整數")?;
    let (hz, page_kib) = units()?;
    let mut buf = Vec::new();
    let text = read_proc_text(
        &Path::new("/proc").join(pid.to_string()).join("stat"),
        &mut buf,
    )
    .with_context(|| format!("無法讀取 PID {pid}"))?;
    let p = parse(pid, &text, hz, page_kib).context("無法解析程序狀態")?;
    if json {
        println!("{}", serde_json::to_string(&p)?);
    } else {
        println!(
            "PID\tPPID\tSTATE\tTHREADS\tNICE\tMEM_KiB\tVIRT_KiB\tCPU_SECONDS\tSTART_TICKS\tNAME"
        );
        println!(
            "{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}",
            p.pid,
            p.ppid,
            p.state,
            p.threads,
            p.nice,
            p.mem_kib,
            p.virtual_kib,
            p.cpu_seconds,
            p.start_ticks,
            p.name
        );
    }
    Ok(())
}

pub(super) fn run(watch: bool) -> Result<()> {
    let (hz, page_kib) = units()?;
    let mut out = io::BufWriter::new(io::stdout().lock());
    let mut last = Samples::new();
    loop {
        last = sample(Path::new("/proc"), hz, page_kib, &last, &mut out)?;
        if !watch {
            return Ok(());
        }
        std::thread::sleep(Duration::from_secs(2));
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;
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
        let last = sample(dir.path(), 100, 4, &last, &mut buf)?;
        assert_eq!(
            String::from_utf8(buf)?,
            "BEGIN\nP\t431\t56\t2\tS\t3\t-2\t-1\t0\t8\t3\ta) b\nEND\n"
        );
        let mut buf = Vec::new();
        sample(dir.path(), 100, 4, &last, &mut buf)?;
        assert!(String::from_utf8(buf)?.contains("\t-2\t0\t0\t8\t3\t"));
        Ok(())
    }
}
