//! 只統計目前程序的名額，不讀取描述符指向的路徑。
pub(super) fn remaining() -> Option<u64> {
    let mut limit = libc::rlimit {
        rlim_cur: 0,
        rlim_max: 0,
    };
    // SAFETY: limit 是可寫的 rlimit，呼叫期間指標有效。
    if unsafe { libc::getrlimit(libc::RLIMIT_NOFILE, &mut limit) } != 0
        || limit.rlim_cur == libc::RLIM_INFINITY
    {
        return None;
    }
    let entries = match std::fs::read_dir("/proc/self/fd") {
        Ok(entries) => entries,
        Err(e) if e.raw_os_error() == Some(libc::EMFILE) => return Some(0),
        Err(_) => return None,
    };
    let mut used = 0u64;
    for (i, entry) in entries.enumerate() {
        // 避免大型服務每輪遍歷整張表。核心若提供總數，採保守估計。
        if i >= 4096 {
            let total = std::fs::metadata("/proc/self/fd").ok()?.len();
            if total == 0 {
                return None;
            }
            used = total;
            break;
        }
        let fd = entry.ok()?.file_name().to_str()?.parse::<u64>().ok()?;
        // 降低軟上限前開啟的高編號不占用新名額。
        if fd < limit.rlim_cur {
            used += 1;
        }
    }
    // 讀取目錄本身暫用一席。
    Some(limit.rlim_cur.saturating_sub(used.saturating_sub(1)))
}
