use super::{activity, clean};
use anyhow::{Context, Result};
use rustix::fs::{Mode, OFlags, openat};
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
            .filter(|&n| matches!(&line[..n], b"Tgid" | b"Cpus_allowed" | b"Cpus_allowed_list"))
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
struct Scheduling<'a> {
    pid: u32,
    tid: u32,
    name: &'a str,
    nice: i32,
    start_ticks: u64,
    last_cpu: Option<u32>,
    policy_id: Option<u32>,
    policy: Option<&'static str>,
    rt_priority: Option<u32>,
    allowed_cpus: Option<String>,
    allowed_mask_hex: Option<String>,
}

fn parse<'a>(tid: u32, stat: &'a str, affinity: Affinity) -> Result<Scheduling<'a>> {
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
        name,
        nice,
        start_ticks,
        last_cpu,
        policy_id,
        policy: policy_id.map(policy),
        rt_priority,
        allowed_cpus: affinity.list,
        allowed_mask_hex: affinity.mask,
    })
}

pub(super) fn print(raw: &str, json: bool) -> Result<()> {
    let tid = activity::positive_pid(raw)?;
    // 從同一個 procfs 目錄開啟兩份檔案，避免執行緒消失後混入重用 TID 的新資料。
    let dir = File::open(format!("/proc/{tid}")).with_context(|| format!("無法開啟 TID {tid}"))?;
    let read = |name| {
        openat(&dir, name, OFlags::RDONLY | OFlags::CLOEXEC, Mode::empty())
            .map(File::from)
            .with_context(|| format!("無法讀取 TID {tid} 的 {name}"))
    };
    let mut buf = [0; 1024];
    let stat = activity::read_stat_file(read("stat")?, &mut buf)?;
    let row = parse(tid, &stat, affinity(BufReader::new(read("status")?))?)?;
    let mut out = BufWriter::new(io::stdout().lock());
    if json {
        writeln!(out, "{}", serde_json::to_string(&row)?)?;
    } else {
        writeln!(
            out,
            "PID\t{}\nTID\t{}\n名稱\t{}",
            row.pid,
            tid,
            clean(row.name)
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
            (row.pid, row.tid, row.name, row.nice, row.start_ticks),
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
