//! Darwin 可一次取回多筆目錄項目和一般檔案屬性。保留一個固定大小的緩衝區，
//! 只加速正在排名的第一層，避免遞迴深度放大用量。其餘項目走原來的逐筆檢查。
use super::{BorrowedFd, CStr, Entry, Result, fs};
use std::os::fd::AsRawFd;

const COMMON: u32 = libc::ATTR_CMN_RETURNED_ATTRS
    | libc::ATTR_CMN_NAME
    | libc::ATTR_CMN_DEVID
    | libc::ATTR_CMN_OBJTYPE
    | libc::ATTR_CMN_MODTIME
    | libc::ATTR_CMN_FLAGS
    | libc::ATTR_CMN_FILEID;
const FILE: u32 =
    libc::ATTR_FILE_LINKCOUNT | libc::ATTR_FILE_ALLOCSIZE | libc::ATTR_FILE_DATALENGTH;

fn word(bytes: &[u8], at: usize) -> Option<u32> {
    Some(u32::from_ne_bytes(bytes.get(at..at + 4)?.try_into().ok()?))
}
fn wide(bytes: &[u8], at: usize) -> Option<u64> {
    Some(u64::from_ne_bytes(bytes.get(at..at + 8)?.try_into().ok()?))
}

// attrreference_t 的名稱位置相對於 reference 本身。檢查界限後直接借用，不逐筆配置。
fn name(data: &[u8]) -> Option<&CStr> {
    if word(data, 4)? & libc::ATTR_CMN_NAME == 0 {
        return None;
    }
    let start = 24usize.checked_add(word(data, 24)? as usize)?;
    let end = start.checked_add(word(data, 28)? as usize)?;
    let name = CStr::from_bytes_with_nul(data.get(start..end)?).ok()?;
    (start >= 32 && !name.is_empty() && !name.to_bytes().contains(&b'/')).then_some(name)
}

fn file(data: &[u8], device: fs::Dev) -> Option<Entry> {
    // sys/attr.h 以 4 位元組對齊，先核對所有回傳欄位及順序。
    // 只取相同裝置上的 VREG。目錄、連結、離線檔或壓縮檔交由 inspect 核對。
    if word(data, 4)? != COMMON
        || word(data, 8)? != 0
        || word(data, 12)? != 0
        || word(data, 16)? != FILE
        || word(data, 20)? != 0
        || word(data, 24)? < 64
        || word(data, 32)? != device as u32
        || word(data, 36)? != 1
        || word(data, 56)? != 0
    {
        return None;
    }
    let alloc = wide(data, 72)?;
    if !alloc.is_multiple_of(512) {
        return None;
    }
    // SAFETY: Darwin stat 是由整數及時間欄位組成的 C 結構。補入本掃描所使用的欄位。
    let mut stat: fs::Stat = unsafe { std::mem::zeroed() };
    stat.st_dev = device;
    stat.st_mode = libc::S_IFREG;
    stat.st_mtime = wide(data, 40)? as i64;
    stat.st_mtime_nsec = wide(data, 48)? as i64;
    stat.st_ino = wide(data, 60)?;
    stat.st_nlink = word(data, 68)?.try_into().ok()?;
    stat.st_blocks = (alloc / 512).try_into().ok()?;
    if stat.st_nlink == 0 {
        return None;
    }
    stat.st_size = wide(data, 80)?.try_into().ok()?;
    Some(Entry::File(stat))
}

pub(super) fn scan(
    parent: BorrowedFd<'_>,
    visit: &mut impl FnMut(&CStr, Option<Entry>) -> Result<()>,
) -> Result<bool> {
    let device = fs::fstat(parent)?.st_dev;
    let mut attrs = libc::attrlist {
        bitmapcount: libc::ATTR_BIT_MAP_COUNT,
        reserved: 0,
        commonattr: COMMON,
        volattr: 0,
        dirattr: 0,
        fileattr: FILE,
        forkattr: 0,
    };
    let mut bytes = vec![0u8; 16 * 1024];
    let mut started = false;
    loop {
        // SAFETY: parent 在整個列舉期間有效，系統只可寫入指定長度的暫存區。
        let count = unsafe {
            libc::getattrlistbulk(
                parent.as_raw_fd(),
                (&raw mut attrs).cast(),
                bytes.as_mut_ptr().cast(),
                bytes.len(),
                libc::FSOPT_PACK_INVAL_ATTRS.into(),
            )
        };
        if count < 0 {
            // 只在第一批尚未交給掃描器時回退，以免重複計入前面的項目。
            if !started {
                return Ok(false);
            }
            return Err(std::io::Error::last_os_error().into());
        }
        if count == 0 {
            return Ok(true);
        }
        started = true;
        let mut rest = bytes.as_slice();
        for _ in 0..count {
            let length = word(rest, 0).unwrap_or(0) as usize;
            anyhow::ensure!(length >= 32 && length <= rest.len(), "目錄屬性長度無效");
            let data = &rest[..length];
            let key = name(data).ok_or_else(|| anyhow::anyhow!("目錄檔名格式無效"))?;
            visit(key, file(data, device))?;
            rest = &rest[length..];
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reject_unsafe_names_and_incomplete_records() {
        let mut entry = [0u8; 40];
        entry[4..8].copy_from_slice(&libc::ATTR_CMN_NAME.to_ne_bytes());
        entry[24..28].copy_from_slice(&8u32.to_ne_bytes());
        entry[28..32].copy_from_slice(&4u32.to_ne_bytes());
        entry[32..36].copy_from_slice(b"abc\0");
        assert_eq!(name(&entry), Some(c"abc"));
        assert!(file(&entry, 1).is_none());
        assert!(name(&entry[..35]).is_none());
        entry[33] = b'/';
        assert!(name(&entry).is_none());
        entry[24..28].copy_from_slice(&u32::MAX.to_ne_bytes());
        assert!(name(&entry).is_none());
    }
}
