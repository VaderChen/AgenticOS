#[cfg(target_os = "linux")]
use {
    anyhow::Result,
    std::{fs, os::fd::AsRawFd},
};

// mountinfo 以八進位表示路徑中的空白、反斜線與控制字元。
pub fn unescape(raw: &[u8]) -> Vec<u8> {
    let mut result = Vec::with_capacity(raw.len());
    let mut i = 0;
    while i < raw.len() {
        if raw[i] == b'\\'
            && i + 3 < raw.len()
            && (b'0'..=b'3').contains(&raw[i + 1])
            && raw[i + 2..i + 4].iter().all(|v| (b'0'..=b'7').contains(v))
        {
            result.push((raw[i + 1] - b'0') * 64 + (raw[i + 2] - b'0') * 8 + (raw[i + 3] - b'0'));
            i += 4;
        } else {
            result.push(raw[i]);
            i += 1;
        }
    }
    result
}
#[cfg(target_os = "linux")]
pub fn fd_mount_id(fd: &impl AsRawFd) -> Result<Option<u64>> {
    use anyhow::Context;
    let info = fs::read_to_string(format!("/proc/self/fdinfo/{}", fd.as_raw_fd()))
        .context("無法讀取核心 fdinfo")?;
    info.lines()
        .find_map(|line| line.strip_prefix("mnt_id:"))
        .map(|value| value.trim().parse())
        .transpose()
        .context("核心 fdinfo 掛載 ID 無效")
}
