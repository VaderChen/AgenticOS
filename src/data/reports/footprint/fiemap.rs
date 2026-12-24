//! 僅使用 FIEMAP 的長度和共享旗標。不要求同步寫回、不讀內容、不輸出實體位址。
use super::{MountScope, fs};
use linux_raw_sys::ioctl::{
    FIEMAP_EXTENT_LAST, FIEMAP_EXTENT_SHARED, FIEMAP_EXTENT_UNWRITTEN, FS_IOC_FIEMAP,
};
use std::{
    ffi::CStr,
    os::fd::{AsRawFd, BorrowedFd},
};

#[derive(Clone, Copy, Default)]
#[repr(C)]
struct Extent {
    logical: u64,
    physical: u64,
    length: u64,
    reserved64: [u64; 2],
    flags: u32,
    reserved: [u32; 3],
}

// 對應 linux/fiemap.h。固定大小分批走訪，遇到異常或極度碎裂的檔案回報未判定。
#[repr(C)]
#[derive(Default)]
struct Map {
    start: u64,
    length: u64,
    flags: u32,
    mapped: u32,
    count: u32,
    reserved: u32,
    extents: [Extent; 32],
}

const _: () = assert!(std::mem::offset_of!(Map, extents) == 32 && size_of::<Extent>() == 56);

#[derive(Default)]
struct Coverage {
    next: u64,
    mapped: u64,
    private: u64,
}

impl Coverage {
    fn apply(&mut self, extent: &Extent) -> Option<bool> {
        // 延遲配置、壓縮、內嵌或其他無法從邏輯長度換算配置大小的區段不做推測。
        if extent.length == 0
            || extent.logical < self.next
            || extent.flags & !(FIEMAP_EXTENT_LAST | FIEMAP_EXTENT_SHARED | FIEMAP_EXTENT_UNWRITTEN)
                != 0
        {
            return None;
        }
        self.next = extent.logical.checked_add(extent.length)?;
        self.mapped = self.mapped.checked_add(extent.length)?;
        if extent.flags & FIEMAP_EXTENT_SHARED == 0 {
            self.private = self.private.checked_add(extent.length)?;
        }
        Some(extent.flags & FIEMAP_EXTENT_LAST != 0)
    }
}

pub(super) fn private_bytes(
    mount: MountScope,
    parent: BorrowedFd<'_>,
    name: &CStr,
    stat: &fs::Stat,
    allocated: u64,
) -> Option<u64> {
    // 先用 O_PATH 鎖定同一掛載點的一般檔案，避免路徑被替換為連結或裝置。
    let pinned = mount.entry(parent, name).ok()??;
    if !matches(stat, fs::fstat(&pinned).ok()?) {
        return None;
    }
    let fd = fs::open(
        format!("/proc/self/fd/{}", pinned.as_raw_fd()),
        fs::OFlags::RDONLY | fs::OFlags::NONBLOCK | fs::OFlags::NOCTTY | fs::OFlags::CLOEXEC,
        fs::Mode::empty(),
    )
    .ok()?;
    descriptor_private(std::os::fd::AsFd::as_fd(&fd), stat, allocated)
}

fn matches(stat: &fs::Stat, s: fs::Stat) -> bool {
    fs::FileType::from_raw_mode(s.st_mode) == fs::FileType::RegularFile
        && (
            s.st_dev,
            s.st_ino,
            s.st_size,
            s.st_blocks,
            s.st_ctime,
            s.st_ctime_nsec,
        ) == (
            stat.st_dev,
            stat.st_ino,
            stat.st_size,
            stat.st_blocks,
            stat.st_ctime,
            stat.st_ctime_nsec,
        )
}

pub(super) fn descriptor_private(
    fd: BorrowedFd<'_>,
    stat: &fs::Stat,
    allocated: u64,
) -> Option<u64> {
    let mut map = Map::default();
    map.count = map.extents.len() as u32;
    let mut cursor = Coverage::default();
    for _ in 0..128 {
        map.start = cursor.next;
        map.length = u64::MAX - map.start;
        map.mapped = 0;
        // SAFETY: Map 有 C 的排列且尾端陣列長度等於 count，核心限寫入這些區段。
        if unsafe { libc::ioctl(fd.as_raw_fd(), FS_IOC_FIEMAP as _, &raw mut map) } != 0
            || map.mapped == 0
        {
            return None;
        }
        let batch = map.extents.get(..map.mapped as usize)?;
        for (i, extent) in batch.iter().enumerate() {
            if cursor.apply(extent)? {
                return (i + 1 == batch.len()
                    && cursor.mapped == allocated
                    && matches(stat, fs::fstat(fd).ok()?))
                .then_some(cursor.private);
            }
        }
    }
    None
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn skip_holes_and_reject_overlapping_or_unsettled_extents() {
        let mut coverage = Coverage::default();
        let mut e = Extent {
            logical: 4096,
            length: 4096,
            flags: FIEMAP_EXTENT_SHARED,
            ..Extent::default()
        };
        assert_eq!(coverage.apply(&e), Some(false));
        assert_eq!(coverage.apply(&e), None);
        e.logical = 16384;
        e.flags = linux_raw_sys::ioctl::FIEMAP_EXTENT_DELALLOC;
        assert_eq!(coverage.apply(&e), None);
        e.flags = FIEMAP_EXTENT_LAST;
        assert_eq!(coverage.apply(&e), Some(true));
        assert_eq!((coverage.mapped, coverage.private), (8192, 4096));
    }
}
