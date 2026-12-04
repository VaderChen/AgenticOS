use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::io;

const SNAPSHOT_LIMIT: usize = 512 * 1024;
const MESSAGE_LIMIT: usize = 768;
const SYSLOG_ACTION_READ_ALL: libc::c_int = 3;
const LEVELS: [&str; 8] = [
    "emergency",
    "alert",
    "critical",
    "error",
    "warning",
    "notice",
    "info",
    "debug",
];

#[derive(Debug, Serialize)]
pub struct Entry {
    pub level: &'static str,
    pub since_boot_us: Option<u64>,
    pub message: String,
    pub message_truncated: bool,
}

#[derive(Debug, Serialize)]
pub struct Report {
    pub source: &'static str,
    pub captured_bytes: usize,
    pub capture_limit_bytes: usize,
    pub more_matches: bool,
    pub entries: Vec<Entry>,
}

fn parse_timestamp(text: &str) -> (Option<u64>, &str) {
    let parsed = (|| {
        let (time, rest) = text.strip_prefix('[')?.split_once(']')?;
        let (seconds, micros) = time.trim().split_once('.')?;
        if seconds.is_empty()
            || !seconds.bytes().all(|b| b.is_ascii_digit())
            || micros.len() != 6
            || !micros.bytes().all(|b| b.is_ascii_digit())
        {
            return None;
        }
        let time = seconds
            .parse::<u64>()
            .ok()?
            .checked_mul(1_000_000)?
            .checked_add(micros.parse().ok()?)?;
        Some((time, rest))
    })();
    if let Some((time, rest)) = parsed {
        (Some(time), rest.strip_prefix(' ').unwrap_or(rest))
    } else {
        (None, text)
    }
}

fn parse(raw: &[u8], filter: &str, cutoff: u8, limit: usize) -> Report {
    let mut report = Report {
        source: "kernel_ring",
        captured_bytes: raw.len(),
        capture_limit_bytes: SNAPSHOT_LIMIT,
        more_matches: false,
        entries: Vec::with_capacity(limit),
    };
    let needle = filter.as_bytes();
    for line in raw.rsplit(|&b| b == b'\n') {
        // 核心 facility 的十進位前綴只有 0 到 7。其餘前綴可能來自使用者空間。
        let [b'<', level @ b'0'..=b'7', b'>', bytes @ ..] = line else {
            continue;
        };
        let level = *level - b'0';
        if level > cutoff {
            continue;
        }
        let decoded = String::from_utf8_lossy(bytes);
        let (since_boot_us, message) = parse_timestamp(&decoded);
        if !needle.is_empty()
            && !message
                .as_bytes()
                .windows(needle.len())
                .any(|word| word.eq_ignore_ascii_case(needle))
        {
            continue;
        }
        if report.entries.len() == limit {
            report.more_matches = true;
            break;
        }
        let mut end = message.len().min(MESSAGE_LIMIT);
        while !message.is_char_boundary(end) {
            end -= 1;
        }
        report.entries.push(Entry {
            level: LEVELS[usize::from(level)],
            since_boot_us,
            message: message[..end].replace(char::is_control, " "),
            message_truncated: end < message.len(),
        });
    }
    // 保留原始時間順序，方便閱讀同一個錯誤及接著出現的線索。
    report.entries.reverse();
    report
}

fn read_error() -> anyhow::Error {
    let source = io::Error::last_os_error();
    if source.kind() == io::ErrorKind::PermissionDenied {
        anyhow::Error::new(source).context("目前帳號沒有讀取 Linux 核心日誌的權限")
    } else {
        anyhow::Error::new(source).context("無法讀取 Linux 核心日誌")
    }
}

pub fn read(filter: &str, level: &str, lines: &str) -> Result<Report> {
    ensure!(
        filter.len() <= 96 && !filter.chars().any(char::is_control),
        "核心日誌篩選條件最多 96 位元組，且須為單行文字"
    );
    let cutoff = match level {
        "all" => 7,
        "warning" => 4,
        "error" => 3,
        _ => anyhow::bail!("核心日誌等級須為 all、warning 或 error"),
    };
    let limit: usize = lines.parse().context("核心日誌筆數須為整數")?;
    ensure!((1..=100).contains(&limit), "核心日誌筆數須介於 1 到 100");

    // READ_ALL 讀取快照，並保留核心訊息及其他讀取者的位置。
    let mut raw = vec![0; SNAPSHOT_LIMIT];
    let captured = unsafe {
        libc::klogctl(
            SYSLOG_ACTION_READ_ALL,
            raw.as_mut_ptr().cast(),
            raw.len() as libc::c_int,
        )
    };
    if captured < 0 {
        return Err(read_error());
    }
    raw.truncate(captured as usize);
    Ok(parse(&raw, filter.trim(), cutoff, limit))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reads_recent_kernel_messages_and_keeps_warning_context() {
        let data = b"partial\n<4>[    0.001234] PCIe early warning\n<6>[    1.500000] pcie info\n<11>[    2.000000] pcie userspace\n<3>[    3.000001] pcie error\n<2>PCIE critical\n<3>other driver\n";
        let report = parse(data, "PCIe", 4, 2);
        assert!(report.more_matches);
        assert_eq!(report.captured_bytes, data.len());
        assert_eq!(report.entries.len(), 2);
        assert_eq!(report.entries[0].level, "error");
        assert_eq!(report.entries[0].since_boot_us, Some(3_000_001));
        assert_eq!(report.entries[0].message, "pcie error");
        assert_eq!(report.entries[1].level, "critical");
        assert_eq!(report.entries[1].since_boot_us, None);
        assert_eq!(report.entries[1].message, "PCIE critical");
        let warnings = parse(data, "PCIe", 4, 100);
        assert!(!warnings.more_matches);
        assert_eq!(warnings.entries.len(), 3);
        assert_eq!(warnings.entries[0].since_boot_us, Some(1_234));
    }

    #[test]
    fn preserves_utf8_and_strips_control_characters() {
        let data = format!(
            "<7>\u{1b}讀取\t{}尾\n<0>[123.456789] \u{1b}恢復\n",
            "磁碟".repeat(140)
        );
        let report = parse(data.as_bytes(), "", 7, 2);
        let long = &report.entries[0];
        assert!(long.message_truncated && long.message.len() <= MESSAGE_LIMIT);
        assert!(long.message.starts_with(" 讀取 磁碟"));
        assert!(!long.message.chars().any(char::is_control));
        assert_eq!(report.entries[1].message, " 恢復");
        assert_eq!(report.entries[1].since_boot_us, Some(123_456_789));
        assert!(!parse(data.as_bytes(), "尾", 7, 1).entries.is_empty());
        assert!(!report.more_matches);
    }

    #[test]
    fn validates_request_before_reading_the_kernel() {
        for (filter, level, lines) in [
            ("設備\n", "all", "5"),
            ("", "debug", "5"),
            ("", "warning", "0"),
            ("", "error", "101"),
        ] {
            assert!(
                read(filter, level, lines)
                    .unwrap_err()
                    .to_string()
                    .contains("核心日誌")
            );
        }
    }
}
