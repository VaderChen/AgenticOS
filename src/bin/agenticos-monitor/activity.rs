#[path = "memory_changes.rs"]
pub(super) mod memory_changes;
#[path = "process_states.rs"]
pub(super) mod states;
use super::clean;
use anyhow::{Context, Result, ensure};
use rustix::fs::{Mode, OFlags, openat};
use std::{
    borrow::Cow,
    collections::BTreeMap,
    fmt::Write as _,
    fs::File,
    io::{self, Read, Write},
    path::Path,
    time::{Duration, Instant},
};

// 使用同一次 stat 取樣的第 5、6 欄，避免額外查詢期間 PID 已被重用。
fn job_ids(fields: &str) -> Option<(u32, u32)> {
    let mut values = fields.split_ascii_whitespace().skip(2);
    Some((values.next()?.parse().ok()?, values.next()?.parse().ok()?))
}

pub(super) fn split_stat(stat: &str) -> Option<(&str, &str)> {
    stat.split_once('(')?.1.rsplit_once(')')
}

#[cfg(test)]
fn read_stat<'a>(path: &Path, buf: &'a mut [u8; 1024]) -> io::Result<Cow<'a, str>> {
    read_stat_file(File::open(path)?, buf)
}

pub(super) fn read_stat_file(mut file: File, buf: &mut [u8; 1024]) -> io::Result<Cow<'_, str>> {
    let n = loop {
        match file.read(buf) {
            Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
            result => break result?,
        }
    };
    // procfs 的 stat 一次產生一筆記錄，comm 本身也可能含換行。
    // 只有短於緩衝區且讀到記錄末尾時才借用原資料，填滿時繼續讀到 EOF。
    if n == 0 || (n < buf.len() && buf[n - 1] == b'\n') {
        return Ok(String::from_utf8_lossy(&buf[..n]));
    }
    let mut full = buf[..n].to_vec();
    file.read_to_end(&mut full)?;
    Ok(Cow::Owned(match String::from_utf8(full) {
        Ok(text) => text,
        Err(e) => String::from_utf8_lossy(e.as_bytes()).into_owned(),
    }))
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

fn parse<'a>(
    pid: u32,
    (name, rest): (&'a str, &'a str),
    hz: u64,
    page_kib: u64,
) -> Option<Activity<'a>> {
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
        mem_kib: match f.next()? {
            "-1" => u64::MAX, // 相容層可提供映射容量，但沒有實體常駐頁數。
            pages => pages.parse::<u64>().ok()?.saturating_mul(page_kib),
        },
    })
}

struct Sample {
    pid: u32,
    start: u64,
    ticks: u64,
    at: Instant,
}
impl Sample {
    // 使用相同的十分之一百分點精度，並排除 PID 重用及計數器倒退。
    fn cpu_tenths(&self, current: &Activity<'_>, hz: u64, at: Instant) -> Option<i64> {
        if self.pid != current.pid || self.start != current.start_ticks {
            return None;
        }
        let delta = current.ticks.checked_sub(self.ticks)?;
        let elapsed = at.checked_duration_since(self.at)?.as_secs_f64();
        (elapsed > 0.).then(|| (1000. * delta as f64 / (hz as f64 * elapsed)).round() as i64)
    }
}
type Samples = Vec<Sample>;

#[cfg(target_os = "linux")]
pub(super) fn visit_pids(directory: &File, mut visit: impl FnMut(u32)) -> Result<()> {
    // getdents 一批可含數百個 PID；名稱只在目前這批有效，直接解析後便釋放。
    let mut storage = [std::mem::MaybeUninit::uninit(); 16384];
    let mut entries = rustix::fs::RawDir::new(directory, &mut storage);
    while let Some(entry) = entries.next() {
        let entry = match entry {
            Err(rustix::io::Errno::INTR) => continue,
            other => other?,
        };
        if let Some(pid) = entry
            .file_name()
            .to_str()
            .ok()
            .and_then(|name| name.parse().ok())
        {
            visit(pid);
        }
    }
    Ok(())
}

#[cfg(not(target_os = "linux"))]
pub(super) fn visit_pids(directory: &File, mut visit: impl FnMut(u32)) -> Result<()> {
    for entry in rustix::fs::Dir::read_from(directory)? {
        if let Some(pid) = entry?
            .file_name()
            .to_str()
            .ok()
            .and_then(|n| n.parse().ok())
        {
            visit(pid);
        }
    }
    Ok(())
}

pub(super) fn collect_pids(directory: &File, pids: &mut Vec<u32>) -> Result<()> {
    visit_pids(directory, |pid| pids.push(pid))
}

pub(super) fn open_pid_field(
    directory: &File,
    path: &mut String,
    pid: u32,
    field: &str,
) -> io::Result<File> {
    path.clear();
    // 寫入 String 不會發生 fmt 錯誤，重用同一個短路徑緩衝區。
    write!(path, "{pid}/{field}").expect("String 可接受格式化寫入");
    openat(
        directory,
        path.as_str(),
        OFlags::RDONLY | OFlags::CLOEXEC,
        Mode::empty(),
    )
    .map(File::from)
    .map_err(io::Error::from)
}

fn effective_uid(directory: &File) -> Option<u32> {
    let fd = openat(directory, "status", OFlags::RDONLY | OFlags::CLOEXEC, Mode::empty()).ok()?;
    let mut file = File::from(fd);
    // UID 在 status 前段。略過可能含非 UTF-8 的程序名稱，僅解析完整欄位。
    let mut bytes = [0u8; 1024];
    let mut used = 0;
    while used < bytes.len() {
        let n = match file.read(&mut bytes[used..]) {
            Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
            Ok(0) | Err(_) => break,
            Ok(n) => n,
        };
        used += n;
        for line in bytes[..used].split_inclusive(|&b| b == b'\n') {
            if line.ends_with(b"\n") && let Some(ids) = line.strip_prefix(b"Uid:") {
                return std::str::from_utf8(ids).ok()?.split_ascii_whitespace().nth(1)?.parse().ok();
            }
        }
    }
    None
}

fn sample_identity<'a>(
    directory: &File,
    path: &mut String,
    pid: u32,
    bytes: &'a mut [u8; 1024],
) -> io::Result<(Cow<'a, str>, Option<u32>)> {
    path.clear();
    write!(path, "{pid}").expect("String 可接受格式化寫入");
    let process = File::from(openat(directory, path.as_str(), process_directory_flags(), Mode::empty())?);
    let stat = read_directory_stat(&process, bytes)?;
    Ok((stat, effective_uid(&process)))
}

fn sample(
    procfs: &Path,
    hz: u64,
    page_kib: u64,
    last: &[Sample],
    actions: Option<bool>,
    out: &mut impl Write,
) -> Result<Samples> {
    let mut next = Samples::with_capacity(last.len());
    let mut pids = Vec::with_capacity(last.len());
    let directory = File::open(procfs)?;
    collect_pids(&directory, &mut pids)?;
    pids.sort_unstable();
    let mut prior = last.iter().peekable();
    let mut stat_path = String::with_capacity(16);
    let mut bytes = [0; 1024];
    writeln!(out, "BEGIN")?;
    if cfg!(target_os = "linux") {
        writeln!(out, "P\toverview\t1")?;
    }
    let virtual_procfs = procfs.join(".agenticos-userland").is_file();
    if cfg!(target_os = "linux") && !virtual_procfs {
        writeln!(out, "P\tresources\t1")?;
        writeln!(out, "P\tlocations\t1")?;
        writeln!(out, "P\tthreads\t1")?;
        writeln!(out, "P\truntime\t1")?;
        writeln!(out, "P\tdeleted_files\t1")?;
        writeln!(out, "P\tgpu\t1")?;
        writeln!(out, "P\tactivity_counters\t1")?;
        writeln!(out, "P\tsocket_details\t1")?;
        writeln!(out, "P\tfile_details\t1")?;
    }
    #[cfg(target_os = "linux")]
    if agenticos::monitor::process_memory::available(procfs) {
        writeln!(out, "P\tmemory\t1")?;
        if !virtual_procfs {
            writeln!(out, "P\ttree_memory\t1")?;
        }
    }
    #[cfg(target_os = "linux")]
    if agenticos::monitor::process_maps::available(procfs) {
        writeln!(out, "P\tmaps\t1")?;
    }
    #[cfg(target_os = "linux")]
    if procfs.join("self/cgroup").is_file() {
        writeln!(out, "P\tcgroups\t1")?;
    }
    #[cfg(target_os = "linux")]
    if !virtual_procfs && procfs.join("self/status").is_file() {
        writeln!(out, "P\tidentity\t1")?;
    }
    if let Some(available) = actions {
        writeln!(out, "P\tactions\t{}", u8::from(available))?;
        if available {
            writeln!(out, "P\tsuspend\t1")?;
        }
    }
    out.flush()?;
    for (index, pid) in pids.into_iter().enumerate() {
        let (text, uid) = match sample_identity(&directory, &mut stat_path, pid, &mut bytes) {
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
        let Some((p, fields)) = split_stat(&text)
            .and_then(|stat| parse(pid, stat, hz, page_kib).map(|p| (p, stat.1))) else {
            writeln!(out, "U\t{pid}")?;
            continue;
        };
        let at = Instant::now();
        // 每輪皆依 PID 遞增輸出，與上一輪同步往前即可。啟動時間區分重用的 PID。
        while prior.peek().is_some_and(|s| s.pid < pid) {
            prior.next();
        }
        let usage = prior
            .next_if(|s| s.pid == pid)
            .and_then(|s| s.cpu_tenths(&p, hz, at))
            .unwrap_or(-1);
        next.push(Sample {
            pid,
            start: p.start_ticks,
            ticks: p.ticks,
            at,
        });
        write!(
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
        if let Some(uid) = uid {
            write!(out, "\t{uid}")?;
        }
        writeln!(out)?;
        // 獨立附加記錄，讓舊桌面仍能讀取原本程序列的有效 UID。
        if !virtual_procfs {
            if let Some((pgid, sid)) = job_ids(fields) {
                writeln!(out, "P\tjob\t{pid}\t{}\t{pgid}\t{sid}", p.start_ticks)?;
            }
            let faults = page_faults(fields);
            if let (Some(minor), Some(major)) = (faults.minor, faults.major) {
                writeln!(out, "P\tfaults\t{pid}\t{}\t{minor}\t{major}", p.start_ticks)?;
            }
        }
        if index % 32 == 0 {
            out.flush()?;
        }
    }
    writeln!(out, "END")?;
    out.flush()?;
    Ok(next)
}

// 搜尋與排行使用相同的開機時鐘，整輪只讀一次。
#[cfg(target_os = "linux")]
pub(super) fn boot_ticks(hz: u64) -> Result<u64> {
    let mut now = libc::timespec { tv_sec: 0, tv_nsec: 0 };
    if unsafe { libc::clock_gettime(libc::CLOCK_BOOTTIME, &mut now) } != 0 {
        return Err(io::Error::last_os_error()).context("無法取得開機時間");
    }
    let whole = u64::try_from(now.tv_sec)?.checked_mul(hz);
    let partial = u64::try_from(now.tv_nsec)?.checked_mul(hz);
    whole.zip(partial)
        .and_then(|(sec, ns)| sec.checked_add(ns / 1_000_000_000))
        .context("開機時鐘超出可用範圍")
}

#[cfg(not(target_os = "linux"))]
pub(super) fn boot_ticks(_: u64) -> Result<u64> {
    anyhow::bail!("程序啟動時間需要 Linux")
}

pub(super) fn units() -> Result<(u64, u64)> {
    let hz = unsafe { libc::sysconf(libc::_SC_CLK_TCK) };
    let page = unsafe { libc::sysconf(libc::_SC_PAGESIZE) };
    ensure!(
        hz > 0 && page >= 1024,
        "無法取得核心計時頻率或記憶體頁面大小"
    );
    Ok((hz as u64, page as u64 / 1024))
}

pub(super) fn positive_pid(raw: &str) -> Result<u32> {
    raw.parse::<u32>()
        .ok()
        .filter(|p| (1..=i32::MAX as u32).contains(p) && raw.bytes().all(|c| c.is_ascii_digit()))
        .context("PID 必須是正整數")
}

pub(super) fn print_process(raw: &str, json: bool) -> Result<()> {
    let pid = positive_pid(raw)?;
    let (hz, page_kib) = units()?;
    print_detail(
        &Path::new("/proc").join(pid.to_string()),
        pid,
        hz,
        page_kib,
        json,
        io::stdout().lock(),
    )
}

const IO_FIELDS: [&str; 7] = [
    "rchar",
    "wchar",
    "syscr",
    "syscw",
    "read_bytes",
    "write_bytes",
    "cancelled_write_bytes",
];

#[derive(serde::Serialize)]
struct ProcessIo {
    status: &'static str,
    #[serde(flatten)]
    counters: BTreeMap<&'static str, u64>,
}

pub(super) fn read_io(directory: &File, data: &mut String) -> io::Result<()> {
    data.clear();
    let fd = openat(
        directory,
        "io",
        OFlags::RDONLY | OFlags::CLOEXEC,
        Mode::empty(),
    )
    .map_err(io::Error::from)?;
    File::from(fd).read_to_string(data)?;
    Ok(())
}

pub(super) fn io_counters(data: &str) -> impl Iterator<Item = (&str, u64)> {
    data.lines().filter_map(|line| {
        let (key, value) = line.split_once(':')?;
        Some((key, value.trim().parse().ok()?))
    })
}

fn process_io(directory: &File) -> ProcessIo {
    let mut counters = BTreeMap::new();
    let mut data = String::with_capacity(256);
    let status = match read_io(directory, &mut data) {
        Ok(_) => {
            for (key, value) in io_counters(&data) {
                if let Some(&field) = IO_FIELDS.iter().find(|&&f| f == key) {
                    counters.insert(field, value);
                }
            }
            if counters.is_empty() {
                "unavailable"
            } else {
                "available"
            }
        }
        Err(e) if e.kind() == io::ErrorKind::PermissionDenied => "permission_denied",
        Err(e) if e.kind() == io::ErrorKind::NotFound || e.raw_os_error() == Some(libc::ESRCH) => {
            "unavailable"
        }
        Err(_) => "read_error",
    };
    ProcessIo { status, counters }
}

#[derive(serde::Serialize)]
pub(super) struct PageFaults {
    pub(super) minor: Option<u64>,
    children_minor: Option<u64>,
    pub(super) major: Option<u64>,
    children_major: Option<u64>,
}

impl PageFaults {
    fn counters(&self) -> [(&'static str, Option<u64>); 4] {
        [
            ("minflt", self.minor),
            ("majflt", self.major),
            ("cminflt", self.children_minor),
            ("cmajflt", self.children_major),
        ]
    }
}

pub(super) fn page_faults(stat_after_name: &str) -> PageFaults {
    // 第 3 欄起算；第 10 至 13 欄依序為 minflt、cminflt、majflt、cmajflt。
    let mut fields = stat_after_name.split_ascii_whitespace().skip(7);
    let mut next = || fields.next().and_then(|value| value.parse().ok());
    PageFaults {
        minor: next(),
        children_minor: next(),
        major: next(),
        children_major: next(),
    }
}

#[derive(serde::Serialize)]
struct ProcessDetail<'a> {
    #[serde(flatten)]
    activity: Activity<'a>,
    io: ProcessIo,
    page_faults: PageFaults,
}

fn process_directory_flags() -> OFlags {
    // 固定同一個 procfs 程序目錄。程序離開之後，第二次開檔不會跟到重用 PID 的新程序。
    #[cfg(target_os = "linux")]
    let access = OFlags::PATH;
    #[cfg(not(target_os = "linux"))]
    let access = OFlags::RDONLY;
    access | OFlags::DIRECTORY | OFlags::CLOEXEC
}

fn open_process_directory(path: &Path, pid: u32) -> Result<File> {
    Ok(File::from(
        rustix::fs::open(path, process_directory_flags(), Mode::empty())
        .with_context(|| format!("無法讀取 PID {pid}"))?,
    ))
}

fn read_directory_stat<'a>(directory: &File, buf: &'a mut [u8; 1024]) -> io::Result<Cow<'a, str>> {
    let fd = openat(
        directory,
        "stat",
        OFlags::RDONLY | OFlags::CLOEXEC,
        Mode::empty(),
    )?;
    read_stat_file(File::from(fd), buf)
}

#[cfg(target_os = "linux")]
pub(super) fn write_overview_fields(raw_pid: &str, start: u64, out: &mut impl Write) -> Result<()> {
    let pid = positive_pid(raw_pid)?;
    let directory = open_process_directory(&Path::new("/proc").join(pid.to_string()), pid)?;
    let mut buf = [0; 1024];
    let stat = read_directory_stat(&directory, &mut buf)?;
    let (_, recorded, _) = super::process_ticks(&stat).context("無法核對程序啟動時間")?;
    ensure!(recorded == start, rustix::io::Errno::STALE);
    let (_, fields) = split_stat(&stat).context("無法解析程序狀態")?;
    let faults = page_faults(fields);
    if !Path::new("/proc/.agenticos-userland").is_file()
        && let Some(faults) = faults.minor.zip(faults.major).and_then(|(a, b)| a.checked_add(b))
    {
        writeln!(out, "V\tfaults\t{faults}")?;
    }
    if let Ok(path) = rustix::fs::readlinkat(&directory, "exe", Vec::new()) {
        writeln!(out, "V\texe\t{}", clean(&path.to_string_lossy()))?;
    }
    let mut status = String::new();
    if let Ok(fd) = openat(&directory, "status", OFlags::RDONLY | OFlags::CLOEXEC, Mode::empty())
        && File::from(fd).take(65_536).read_to_string(&mut status).is_ok()
    {
        for (key, label) in [("RssShmem:", "shared"), ("VmSwap:", "swap")] {
            if let Some(kib) = status.lines().find_map(|line| line.strip_prefix(key))
                .and_then(|value| value.split_ascii_whitespace().next())
                .and_then(|value| value.parse::<u64>().ok())
            {
                writeln!(out, "V\t{label}\t{kib}")?;
            }
        }
        if let Some(cpus) = status.lines().find_map(|line| line.strip_prefix("Cpus_allowed_list:")) {
            writeln!(out, "V\taffinity\t{}", clean(cpus.trim()))?;
        }
    }
    Ok(())
}

fn print_detail(
    path: &Path,
    pid: u32,
    hz: u64,
    page_kib: u64,
    json: bool,
    mut out: impl Write,
) -> Result<()> {
    let directory = open_process_directory(path, pid)?;
    let mut buf = [0; 1024];
    let text = read_directory_stat(&directory, &mut buf)
        .with_context(|| format!("無法讀取 PID {pid}"))?;
    let stat = split_stat(&text).context("無法解析程序名稱")?;
    let p = parse(pid, stat, hz, page_kib).context("無法解析程序狀態")?;
    let page_faults = page_faults(stat.1);
    let io = process_io(&directory);
    if json {
        serde_json::to_writer(
            &mut out,
            &ProcessDetail {
                activity: p,
                io,
                page_faults,
            },
        )?;
        writeln!(out)?;
    } else {
        writeln!(
            out,
            "PID\tPPID\tSTATE\tTHREADS\tNICE\tMEM_KiB\tVIRT_KiB\tCPU_SECONDS\tSTART_TICKS\tNAME"
        )?;
        writeln!(
            out,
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
        )?;
        writeln!(out, "I/O\t{}", io.status)?;
        for field in IO_FIELDS {
            if let Some(count) = io.counters.get(field) {
                writeln!(out, "{field}:\t{count}")?;
            }
        }
        writeln!(out, "累積缺頁次數（程序本身及已回收子程序）")?;
        for (key, count) in page_faults.counters() {
            match count {
                Some(n) => writeln!(out, "{key}:\t{n}")?,
                None => writeln!(out, "{key}:\t—")?,
            }
        }
    }
    Ok(())
}

#[cfg(target_os = "linux")]
pub(super) fn write_activity_counters(raw_pid: &str, start: u64, out: &mut impl Write) -> Result<()> {
    let pid = positive_pid(raw_pid)?;
    let directory = open_process_directory(&Path::new("/proc").join(pid.to_string()), pid)?;
    write_activity_counters_at(&directory, start, out)
}

#[cfg(any(target_os = "linux", test))]
fn write_activity_counters_at(directory: &File, start: u64, out: &mut impl Write) -> Result<()> {
    fn checked_stat<'a>(
        directory: &File,
        start: u64,
        buf: &'a mut [u8; 1024],
    ) -> Result<Cow<'a, str>> {
        let text = read_directory_stat(directory, buf)?;
        let (_, recorded, _) = super::process_ticks(&text).context("無法核對程序啟動時間")?;
        ensure!(recorded == start, rustix::io::Errno::STALE);
        Ok(text)
    }

    let mut buf = [0; 1024];
    let text = checked_stat(directory, start, &mut buf)?;
    let (_, fields) = split_stat(&text).context("無法解析程序狀態")?;
    let faults = page_faults(fields);
    let io = process_io(directory);
    // 程序結束可能讓同一個描述元下的 io 失敗。完成身分驗證後才輸出這批數值。
    checked_stat(directory, start, &mut buf)?;

    writeln!(out, "O\t{}", io.status)?;
    for (name, value) in io.counters {
        writeln!(out, "C\t{name}\t{value}")?;
    }
    for (name, value) in faults.counters() {
        if let Some(value) = value {
            writeln!(out, "C\t{name}\t{value}")?;
        }
    }
    writeln!(out, "END\tok")?;
    Ok(())
}

pub(super) fn run(watch: bool) -> Result<()> {
    let (hz, page_kib) = units()?;
    let mut out = io::BufWriter::new(io::stdout().lock());
    let mut last = Samples::new();
    #[cfg(target_os = "linux")]
    let mut actions = Some(super::process_signal::supported());
    #[cfg(not(target_os = "linux"))]
    let mut actions = None;
    loop {
        last = sample(Path::new("/proc"), hz, page_kib, &last, actions.take(), &mut out)?;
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
    fn detail_preserves_process_fields_with_partial_missing_or_denied_io() -> Result<()> {
        let directory = tempfile::tempdir()?;
        let path = directory.path();
        fs::write(
            path.join("stat"),
            "431 (worker) S 2 1 1 0 0 0 0 4294967297 7 18446744073709551615 200 100 0 0 20 -2 3 0 56 8192 0\n",
        )?;
        let read = || -> Result<serde_json::Value> {
            let mut bytes = Vec::new();
            print_detail(path, 431, 100, 4, true, &mut bytes)?;
            Ok(serde_json::from_slice(&bytes)?)
        };
        let mut expected = serde_json::json!({"pid":431,"ppid":2,"state":"S","threads":3,"nice":-2,"mem_kib":0,"virtual_kib":8,"cpu_seconds":3,"start_ticks":56,"name":"worker","io":{"status":"unavailable"}});
        expected["page_faults"] = serde_json::json!({"minor":0,"children_minor":4294967297u64,"major":7,"children_major":u64::MAX});
        assert_eq!(read()?, expected);
        let io_path = path.join("io");
        fs::write(
            &io_path,
            "wchar: 0\nsyscw: 4294967297\nread_bytes: 18446744073709551615\nrchar: malformed\nunknown: 124\n",
        )?;
        expected["io"] = serde_json::json!({"status":"available","wchar":0,"syscw":4294967297u64,"read_bytes":u64::MAX});
        assert_eq!(read()?, expected);
        let mut plain = Vec::new();
        print_detail(path, 431, 100, 4, false, &mut plain)?;
        let plain = std::str::from_utf8(&plain)?;
        assert!(plain.starts_with("PID\tPPID\tSTATE\tTHREADS\tNICE\tMEM_KiB\tVIRT_KiB\tCPU_SECONDS\tSTART_TICKS\tNAME\n431\t2\tS\t3\t-2\t0\t8\t3\t56\tworker\n"));
        assert!(plain.contains("syscw:\t4294967297\n"));
        assert!(plain.contains(
            "minflt:\t0\nmajflt:\t7\ncminflt:\t4294967297\ncmajflt:\t18446744073709551615\n"
        ));
        let opened = open_process_directory(path, 431)?;
        let mut desktop = Vec::new();
        write_activity_counters_at(&opened, 56, &mut desktop)?;
        let desktop = std::str::from_utf8(&desktop)?;
        assert!(desktop.starts_with("O\tavailable\n"));
        assert!(desktop.contains("C\tread_bytes\t18446744073709551615\n"));
        assert!(desktop.contains("C\twchar\t0\n") && !desktop.contains("C\trchar\t"));
        assert!(desktop.ends_with("C\tcmajflt\t18446744073709551615\nEND\tok\n"));
        let mut stale = Vec::new();
        let error = write_activity_counters_at(&opened, 57, &mut stale).unwrap_err();
        assert_eq!(
            error.downcast_ref::<rustix::io::Errno>(),
            Some(&rustix::io::Errno::STALE)
        );
        assert!(stale.is_empty());
        if unsafe { libc::geteuid() } != 0 {
            use std::os::unix::fs::PermissionsExt;
            fs::set_permissions(&io_path, fs::Permissions::from_mode(0))?;
            expected["io"] = serde_json::json!({"status":"permission_denied"});
            assert_eq!(read()?, expected);
            let mut desktop = Vec::new();
            write_activity_counters_at(&opened, 56, &mut desktop)?;
            let desktop = std::str::from_utf8(&desktop)?;
            assert!(desktop.starts_with("O\tpermission_denied\nC\tminflt\t0\n"));
            assert!(!desktop.contains("C\tread_bytes\t"));
        }
        fs::remove_file(path.join("stat"))?;
        assert!(read().is_err());
        Ok(())
    }
    #[test]
    fn page_faults_preserve_partial_counters_and_complex_names() {
        let (_, fields) = split_stat("42 (a )\nb) R 1 2 3 4 5 6 123 unknown -1 9").unwrap();
        let faults = page_faults(fields);
        assert_eq!(
            (
                faults.minor,
                faults.children_minor,
                faults.major,
                faults.children_major
            ),
            (Some(123), None, None, Some(9))
        );
    }
    #[test]
    fn io_uses_the_original_process_directory() -> Result<()> {
        let temp = tempfile::tempdir()?;
        let path = temp.path().join("431");
        fs::create_dir(&path)?;
        fs::write(path.join("io"), "rchar: 12\n")?;
        fs::write(path.join("status"), b"Name:\t\xff\nUid:\t42 1000 0 0\n")?;
        let original = File::open(&path)?;
        fs::rename(&path, temp.path().join("departed"))?;
        fs::create_dir(&path)?;
        fs::write(path.join("io"), "rchar: 999\n")?;
        fs::write(path.join("status"), "Uid:\t42 0 0 0\n")?;
        assert_eq!(effective_uid(&original), Some(1000));
        assert_eq!(effective_uid(&File::open(&path)?), Some(0));
        assert_eq!(process_io(&original).counters["rchar"], 12);
        assert_eq!(process_io(&File::open(path)?).counters["rchar"], 999);
        Ok(())
    }
    #[test]
    fn reads_stat_across_buffer_boundaries_and_embedded_newlines() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("stat");
        let mut buf = [0; 1024];
        let short = b"41 (worker)\nname) S 1 2\n";
        for value in [
            short.to_vec(),
            Vec::new(),
            [b"41 (".as_slice(), &vec![b'x'; 1019], b"\n) S 1 2\n"].concat(),
            [b"41 (".as_slice(), &vec![b'x'; 2500], b"\xff) S 1 2"].concat(),
        ] {
            fs::write(&path, &value)?;
            assert_eq!(read_stat(&path, &mut buf)?, String::from_utf8_lossy(&value));
        }
        Ok(())
    }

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
        last.push(Sample {
            pid: 431,
            start: 55,
            ticks: 200,
            at: Instant::now() - Duration::from_secs(2),
        });
        let mut buf = Vec::new();
        let last = sample(dir.path(), 100, 4, &last, Some(true), &mut buf)?;
        let resources = if cfg!(target_os = "linux") {
            "P\toverview\t1\nP\tresources\t1\nP\tlocations\t1\nP\tthreads\t1\nP\truntime\t1\nP\tdeleted_files\t1\nP\tgpu\t1\nP\tactivity_counters\t1\nP\tsocket_details\t1\nP\tfile_details\t1\n"
        } else {
            ""
        };
        assert_eq!(
            String::from_utf8(buf)?,
            format!(
                "BEGIN\n{resources}P\tactions\t1\nP\tsuspend\t1\nP\t431\t56\t2\tS\t3\t-2\t-1\t0\t8\t3\ta) b\nP\tjob\t431\t56\t1\t1\nP\tfaults\t431\t56\t0\t0\nEND\n"
            )
        );
        let mut buf = Vec::new();
        sample(dir.path(), 100, 4, &last, None, &mut buf)?;
        assert!(String::from_utf8(buf)?.contains("\t-2\t0\t0\t8\t3\t"));
        Ok(())
    }

    #[test]
    fn matches_sorted_samples_after_tasks_exit_or_restart() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let root = dir.path();
        for pid in [80, 60, 52, 50, 40, 30, 20] {
            let path = root.join(pid.to_string());
            fs::create_dir(&path)?;
            match pid {
                50 => continue,                           // 取得 PID 之後程序已退出。
                52 => fs::create_dir(path.join("stat"))?, // 存在但無法讀取。
                _ => fs::write(
                    path.join("stat"),
                    format!("{pid} (task) S 1 1 1 0 0 0 0 0 0 0 200 0 0 0 20 0 1 0 {pid} 8192 4\n"),
                )?,
            }
        }
        let at = Instant::now() - Duration::from_secs(1);
        let prior = [
            (10, 10, 2),
            (20, 20, 200),
            (40, 39, 100),
            (60, 60, 300),
            (80, 80, 150),
        ]
        .map(|(pid, start, ticks)| Sample {
            pid,
            start,
            ticks,
            at,
        });
        let mut out = Vec::new();
        let next = sample(root, 100, 4, &prior, None, &mut out)?;
        assert_eq!(
            next.iter().map(|s| s.pid).collect::<Vec<_>>(),
            [20, 30, 40, 60, 80]
        );
        let output = std::str::from_utf8(&out)?;
        assert!(output.contains("\nU\t52\n"));
        let rows: Vec<_> = output
            .lines()
            .filter_map(|line| {
                let mut fields = line.strip_prefix("P\t")?.split('\t');
                let pid = fields.next()?.parse::<u32>().ok()?;
                Some((pid, fields.nth(5).unwrap().parse::<i64>().unwrap()))
            })
            .collect();
        assert_eq!(&rows[..4], &[(20, 0), (30, -1), (40, -1), (60, -1)]);
        assert_eq!(rows[4].0, 80);
        assert!(rows[4].1 > 0);
        Ok(())
    }
}
