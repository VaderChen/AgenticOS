use super::{activity, clean};
use anyhow::{Context, Result};
use rustix::{fs::{Mode, OFlags, openat}, io::Errno};
use serde::Serialize;
use std::{
    fs::File,
    io::{self, BufRead, BufReader, BufWriter, Read, Write},
};

#[derive(Default)]
struct Affinity {
    tgid: Option<u32>,
    list: Option<String>,
    mask: Option<String>,
    voluntary: Option<u64>,
    involuntary: Option<u64>,
}

fn affinity(mut reader: impl BufRead) -> Result<Affinity> {
    let mut out = Affinity::default();
    let mut line = Vec::with_capacity(64);
    loop {
        line.clear();
        if reader.by_ref().take(32).read_until(b'\n', &mut line)? == 0 {
            break;
        }
        let complete = line.ends_with(b"\n");
        let Some(end) = line
            .iter()
            .position(|&b| b == b':')
            .filter(|&n| matches!(&line[..n], b"Tgid" | b"Cpus_allowed" | b"Cpus_allowed_list"
                | b"voluntary_ctxt_switches" | b"nonvoluntary_ctxt_switches"))
        else {
            // 補充群組可能佔很長一行，名稱也可能含非 UTF-8 位元組。
            if !complete {
                reader.skip_until(b'\n')?;
            }
            continue;
        };
        if !complete {
            reader.read_until(b'\n', &mut line)?;
        }
        let value = std::str::from_utf8(&line[end + 1..])?.trim();
        match &line[..end] {
            b"Tgid" => out.tgid = Some(value.parse()?),
            b"Cpus_allowed" => out.mask = Some(value.into()),
            b"voluntary_ctxt_switches" => out.voluntary = value.parse().ok(),
            b"nonvoluntary_ctxt_switches" => out.involuntary = value.parse().ok(),
            _ => out.list = Some(value.into()),
        }
    }
    Ok(out)
}

fn policy(id: u32) -> &'static str {
    match id {
        0 => "SCHED_OTHER",
        1 => "SCHED_FIFO",
        2 => "SCHED_RR",
        3 => "SCHED_BATCH",
        5 => "SCHED_IDLE",
        6 => "SCHED_DEADLINE",
        7 => "SCHED_EXT",
        _ => "unknown",
    }
}

#[derive(Serialize)]
pub(super) struct IoPriority {
    class_id: u16,
    pub(super) class: &'static str,
    pub(super) level: Option<u16>,
}

fn decode_io_priority(raw: u16) -> IoPriority {
    // Linux UAPI 把類別放在高三位元，RT 與 BE 的級別在低三位元。
    let class_id = raw >> 13;
    IoPriority {
        class_id,
        class: match class_id {
            0 => "none",
            1 => "realtime",
            2 => "best-effort",
            3 => "idle",
            _ => "unknown",
        },
        level: matches!(class_id, 1 | 2).then_some(raw & 7),
    }
}

fn read_io_priority(tid: u32) -> io::Result<IoPriority> {
    const IOPRIO_WHO_PROCESS: libc::c_long = 1;
    let raw = unsafe {
        libc::syscall(
            libc::SYS_ioprio_get,
            IOPRIO_WHO_PROCESS,
            libc::c_long::from(tid),
        )
    };
    if raw < 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(decode_io_priority(raw as u16))
}

#[derive(Serialize)]
pub(super) struct SchedulerStats {
    runtime_ns: u64,
    runqueue_wait_ns: u64,
    timeslices: u64,
}

// 從與 stat 相同的 TID 目錄讀取。核心可能未提供 schedstat。
fn scheduler_stats(reader: impl Read) -> Option<SchedulerStats> {
    let mut text = String::new();
    reader.take(129).read_to_string(&mut text).ok()?;
    if text.len() > 128 {
        return None;
    }
    let mut fields = text.split_ascii_whitespace();
    let stats = SchedulerStats {
        runtime_ns: fields.next()?.parse().ok()?,
        runqueue_wait_ns: fields.next()?.parse().ok()?,
        timeslices: fields.next()?.parse().ok()?,
    };
    fields.next().is_none().then_some(stats)
}

#[derive(Serialize)]
pub(super) struct Scheduling {
    pid: u32,
    tid: u32,
    pub(super) name: String,
    pub(super) nice: i32,
    start_ticks: u64,
    pub(super) last_cpu: Option<u32>,
    policy_id: Option<u32>,
    pub(super) policy: Option<&'static str>,
    pub(super) rt_priority: Option<u32>,
    pub(super) allowed_cpus: Option<String>,
    pub(super) allowed_mask_hex: Option<String>,
    pub(super) io_priority: Option<IoPriority>,
    voluntary_switches: Option<u64>,
    involuntary_switches: Option<u64>,
    schedstat: Option<SchedulerStats>,
    pub(super) io_priority_error: Option<&'static str>,
}

impl Scheduling {
    pub(super) fn counters(&self) -> [(&'static str, &'static str, String); 5] {
        let stats = self.schedstat.as_ref();
        let number = |n: Option<u64>| n.map(|v| v.to_string()).unwrap_or_default();
        let duration = |n: Option<u64>| n.map(|v| {
            format!("{}.{:06} ms", v / 1_000_000, v % 1_000_000)
        }).unwrap_or_default();
        [
            ("runtime", "累計執行時間", duration(stats.map(|s| s.runtime_ns))),
            ("runqueue_wait", "累計等待 CPU", duration(stats.map(|s| s.runqueue_wait_ns))),
            ("timeslices", "時間片數", number(stats.map(|s| s.timeslices))),
            ("voluntary", "自願切換次數", number(self.voluntary_switches)),
            ("involuntary", "非自願切換次數", number(self.involuntary_switches)),
        ]
    }
}

fn parse(tid: u32, stat: &str, affinity: Affinity) -> Result<Scheduling> {
    let (name, rest) = activity::split_stat(stat).context("無法解析執行緒名稱")?;
    let mut fields = rest.split_ascii_whitespace();
    let nice = fields.nth(16).context("缺少 nice 值")?.parse()?; // 第 19 欄
    let start_ticks = fields.nth(2).context("缺少啟動時間")?.parse()?; // 第 22 欄
    let last_cpu = fields.nth(16).map(str::parse).transpose()?; // 第 39 欄起在舊核心上可能不存在
    let rt_priority = fields.next().map(str::parse).transpose()?;
    let policy_id = fields.next().map(str::parse).transpose()?;
    Ok(Scheduling {
        pid: affinity.tgid.context("無法辨識執行緒所屬的程序")?,
        tid,
        name: name.to_owned(),
        nice,
        start_ticks,
        last_cpu,
        policy_id,
        policy: policy_id.map(policy),
        rt_priority,
        allowed_cpus: affinity.list,
        allowed_mask_hex: affinity.mask,
        voluntary_switches: affinity.voluntary,
        involuntary_switches: affinity.involuntary,
        schedstat: None,
        io_priority: None,
        io_priority_error: None,
    })
}

fn open_field(dir: &File, name: &str) -> Result<File> {
    Ok(File::from(openat(dir, name, OFlags::RDONLY | OFlags::CLOEXEC, Mode::empty())?))
}

fn observed_start(dir: &File, buf: &mut [u8; 1024]) -> Result<u64> {
    let stat = activity::read_stat_file(open_field(dir, "stat")?, buf)?;
    activity::split_stat(&stat)
        .and_then(|(_, fields)| fields.split_ascii_whitespace().nth(19))
        .and_then(|ticks| ticks.parse().ok())
        .context("無法辨識執行緒啟動時間")
}

fn verify_start(dir: &File, expected: u64, buf: &mut [u8; 1024]) -> Result<()> {
    if observed_start(dir, buf)? != expected {
        return Err(Errno::STALE).context("執行緒啟動時間已變更");
    }
    Ok(())
}

pub(super) fn read(tid: u32, group: Option<(u32, u64)>, expected: Option<u64>) -> Result<Scheduling> {
    let mut buf = [0; 1024];
    let leader = group.map(|(pid, ticks)| {
        let dir = File::open(format!("/proc/{pid}"))?;
        verify_start(&dir, ticks, &mut buf)?;
        Ok::<_, anyhow::Error>((dir, pid, ticks))
    }).transpose()?;
    let dir = if let Some((leader, _, _)) = &leader {
        File::from(openat(
            leader, format!("task/{tid}"), OFlags::RDONLY | OFlags::DIRECTORY | OFlags::CLOEXEC,
            Mode::empty(),
        )?)
    } else {
        File::open(format!("/proc/{tid}")).with_context(|| format!("無法開啟 TID {tid}"))?
    };
    let affinity = affinity(BufReader::new(open_field(&dir, "status")?))?;
    let stat = activity::read_stat_file(open_field(&dir, "stat")?, &mut buf)?;
    let mut row = parse(tid, &stat, affinity)?;
    if expected.is_some_and(|ticks| ticks != row.start_ticks)
        || leader.as_ref().is_some_and(|(_, pid, _)| *pid != row.pid)
    {
        return Err(Errno::STALE).context("執行緒身分已變更");
    }
    // 數字 TID 的系統呼叫回來後，從同一描述元確認原執行緒仍在。
    row.schedstat = open_field(&dir, "schedstat").ok().and_then(scheduler_stats);
    let io_priority = read_io_priority(tid);
    verify_start(&dir, row.start_ticks, &mut buf)?;
    if let Some((leader, _, ticks)) = &leader {
        verify_start(leader, *ticks, &mut buf)?;
    }
    match io_priority {
        Ok(value) => row.io_priority = Some(value),
        Err(error) => {
            row.io_priority_error = Some(match error.raw_os_error() {
                Some(libc::EPERM | libc::EACCES) => "permission_denied",
                Some(libc::ENOSYS | libc::EOPNOTSUPP) => "unsupported",
                Some(libc::ESRCH) => "not_found",
                _ => "unavailable",
            });
        }
    }
    Ok(row)
}

pub(super) fn print(raw: &str, expected: Option<u64>, json: bool) -> Result<()> {
    let tid = activity::positive_pid(raw)?;
    let row = read(tid, None, expected)?;
    let mut out = BufWriter::new(io::stdout().lock());
    if json {
        writeln!(out, "{}", serde_json::to_string(&row)?)?;
    } else {
        writeln!(
            out,
            "PID\t{}\nTID\t{}\n名稱\t{}",
            row.pid,
            tid,
            clean(&row.name)
        )?;
        if let Some(list) = &row.allowed_cpus {
            writeln!(out, "允許的 CPU\t{list}")?;
        } else if let Some(mask) = &row.allowed_mask_hex {
            writeln!(out, "允許的 CPU（十六進位遮罩）\t{mask}")?;
        } else {
            writeln!(out, "允許的 CPU\t—")?;
        }
        if let Some(cpu) = row.last_cpu {
            writeln!(out, "最後執行的 CPU\t{cpu}")?;
        }
        if let Some(id) = row.policy_id {
            writeln!(out, "排程策略\t{} ({id})", policy(id))?;
        }
        writeln!(out, "Nice\t{}", row.nice)?;
        if let Some(rt) = row.rt_priority {
            writeln!(out, "即時優先序\t{rt}")?;
        }
        if let Some(priority) = &row.io_priority {
            write!(
                out,
                "I/O 排程類別\t{} ({})",
                priority.class, priority.class_id
            )?;
            if let Some(level) = priority.level {
                write!(out, "，級別 {level}")?;
            }
            writeln!(out)?;
        } else if let Some(reason) = row.io_priority_error {
            let reason = match reason {
                "permission_denied" => "權限不足",
                "unsupported" => "核心不支援",
                "not_found" => "找不到執行緒",
                _ => "無法讀取",
            };
            writeln!(out, "I/O 排程類別\t{reason}")?;
        }
        for (_, label, value) in row.counters() {
            writeln!(out, "{label}\t{}", if value.is_empty() { "—" } else { &value })?;
        }
    }
    if let Err(e) = out.flush()
        && e.kind() != io::ErrorKind::BrokenPipe
    {
        return Err(e.into());
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn counters_preserve_zero_and_reject_partial_statistics() {
        let info = affinity(&b"Tgid:\t71\nvoluntary_ctxt_switches:\t0\nnonvoluntary_ctxt_switches:\t18446744073709551615\n"[..]).unwrap();
        assert_eq!((info.voluntary, info.involuntary), (Some(0), Some(u64::MAX)));
        let columns: Vec<String> = (3..=22).map(|n| n.to_string()).collect();
        let mut row = parse(71, &format!("71 (worker) {}", columns.join(" ")), info).unwrap();
        assert_eq!(row.counters()[0].2, "");
        row.schedstat = scheduler_stats(&b"12345678 1 20\n"[..]);
        assert_eq!(row.counters()[0].2, "12.345678 ms");
        assert_eq!(row.counters()[1].2, "0.000001 ms");
        assert_eq!(row.counters()[2].2, "20");
        for invalid in ["", "1 2", "1 2 3 4", "1 -2 3", "1 x 0"] {
            assert!(scheduler_stats(invalid.as_bytes()).is_none());
        }
    }

    #[test]
    fn io_priority_decodes_levels_independently_of_device_hints() {
        let best_effort = decode_io_priority((2 << 13) | (6 << 3) | 5);
        assert_eq!(
            (best_effort.class_id, best_effort.class, best_effort.level),
            (2, "best-effort", Some(5))
        );
        let realtime = decode_io_priority(1 << 13);
        assert_eq!((realtime.class, realtime.level), ("realtime", Some(0)));
        assert_eq!(decode_io_priority(0).class, "none");
        assert_eq!(decode_io_priority(3 << 13).level, None);
        assert_eq!(decode_io_priority(7 << 13).class, "unknown");
    }

    #[test]
    fn affinity_and_schedule_keep_tid_scope_and_optional_fields() {
        let mut status = b"Name:\tbad\xff\nTgid:\t42\nGroups:\t".to_vec();
        status.extend(std::iter::repeat_n(b'9', 65_536));
        status
            .extend_from_slice(b"\nCpus_allowed:\t00000080,00000012\nCpus_allowed_list:\t1,4,39\n");
        let old = affinity(&b"Tgid:\t42\nCpus_allowed:\t00000012\n"[..]).unwrap();
        let columns: Vec<String> = (3..=41).map(|n| n.to_string()).collect();
        let short = format!("79 (old) {}", columns[..20].join(" "));
        let row = parse(79, &short, old).unwrap();
        assert_eq!(
            (row.last_cpu, row.policy_id, row.rt_priority),
            (None, None, None)
        );
        assert_eq!(row.allowed_cpus, None);
        assert_eq!(row.allowed_mask_hex.as_deref(), Some("00000012"));
        let stat = format!("79 (a)b) {}", columns.join(" "));
        let row = parse(79, &stat, affinity(&status[..]).unwrap()).unwrap();
        assert_eq!(
            (row.pid, row.tid, row.name.as_str(), row.nice, row.start_ticks),
            (42, 79, "a)b", 19, 22)
        );
        assert_eq!(
            (row.last_cpu, row.rt_priority, row.policy_id),
            (Some(39), Some(40), Some(41))
        );
        assert_eq!(row.policy, Some("unknown"));
        assert_eq!(row.allowed_cpus.as_deref(), Some("1,4,39"));
        assert_eq!(policy(3), "SCHED_BATCH");
    }
}
