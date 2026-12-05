//! 從已開啟的 procfs 程序目錄讀取資源限制。
use super::proc_entries::{parse_pid, start_ticks};
use anyhow::{Context, Result, ensure};
use rustix::fs::{Mode, OFlags, open, openat};
use rustix::io::Errno;
use serde::Serialize;
use std::{fs::File, io::Read};

pub struct RawLimits {
    pub pid: u32,
    pub start_ticks: u64,
    pub text: String,
}

#[derive(Serialize)]
#[serde(untagged)]
pub enum LimitValue {
    Amount(u64),
    Named(&'static str),
}

impl std::fmt::Display for LimitValue {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::Amount(value) => value.fmt(f),
            Self::Named(value) => value.fmt(f),
        }
    }
}

#[derive(Serialize)]
pub struct Entry {
    pub name: String,
    pub soft: LimitValue,
    pub hard: LimitValue,
    pub unit: Option<String>,
}

#[derive(Serialize)]
pub struct Limits {
    pub pid: u32,
    pub start_ticks: u64,
    pub entries: Vec<Entry>,
    pub skipped: usize,
}

pub fn read_raw(pid: &str, expected: Option<u64>) -> Result<RawLimits> {
    const MAX: u64 = 32_768;
    let pid = parse_pid(pid)?;
    let dir = open(
        format!("/proc/{pid}"),
        OFlags::PATH | OFlags::DIRECTORY | OFlags::CLOEXEC,
        Mode::empty(),
    )?;
    let started = start_ticks(&dir, c"stat")?;
    if expected.is_some_and(|ticks| ticks != started) {
        return Err(Errno::STALE).context("程序啟動時間已變更");
    }
    let file = File::from(openat(
        &dir,
        c"limits",
        OFlags::RDONLY | OFlags::CLOEXEC,
        Mode::empty(),
    )?);
    let mut text = String::new();
    file.take(MAX + 1).read_to_string(&mut text)?;
    ensure!(text.len() <= MAX as usize, "核心輸出超過可回傳的大小");
    if start_ticks(&dir, c"stat")? != started {
        return Err(Errno::STALE).context("程序啟動時間已變更");
    }
    Ok(RawLimits {
        pid,
        start_ticks: started,
        text,
    })
}

fn amount(text: &str) -> Option<LimitValue> {
    if text == "unlimited" {
        Some(LimitValue::Named("unlimited"))
    } else {
        text.parse().ok().map(LimitValue::Amount)
    }
}

fn entry(line: &str) -> Option<Entry> {
    let mut fields: Vec<_> = line.split_ascii_whitespace().collect();
    let last = fields.pop()?;
    let (hard, unit) = match amount(last) {
        Some(hard) => (hard, None),
        None => (amount(fields.pop()?)?, Some(last.to_owned())),
    };
    let soft = amount(fields.pop()?)?;
    if fields.is_empty() {
        return None;
    }
    Some(Entry {
        name: fields.join(" "),
        soft,
        hard,
        unit,
    })
}

pub fn read(pid: &str, expected: Option<u64>) -> Result<Limits> {
    let raw = read_raw(pid, expected)?;
    let mut entries = Vec::new();
    let mut skipped = 0;
    for line in raw
        .text
        .lines()
        .skip(1)
        .filter(|line| !line.trim().is_empty())
    {
        match entry(line) {
            Some(value) => entries.push(value),
            None => skipped += 1,
        }
    }
    Ok(Limits {
        pid: raw.pid,
        start_ticks: raw.start_ticks,
        entries,
        skipped,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn limits_keep_optional_units_and_full_unsigned_values() {
        let row =
            entry("Max address space 18446744073709551614 18446744073709551615 bytes").unwrap();
        assert_eq!(row.name, "Max address space");
        assert_eq!(row.soft.to_string(), "18446744073709551614");
        assert_eq!(row.hard.to_string(), "18446744073709551615");
        assert_eq!(row.unit.as_deref(), Some("bytes"));
        let row = entry("Max nice priority         0                    unlimited").unwrap();
        assert_eq!(row.hard.to_string(), "unlimited");
        assert_eq!(row.unit, None);
        assert!(entry("Max future value malformed").is_none());
    }
}
