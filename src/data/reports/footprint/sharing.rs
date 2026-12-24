//! 只有選擇獨占或共享排序時才查詢區塊。一般掃描以 () 略過查詢和每列的額外儲存。
use super::{MountScope, fs};
use serde::Serialize;
use serde_json::Value;
use std::{ffi::CStr, os::fd::BorrowedFd};

#[derive(Default, Copy, Clone, Serialize)]
pub(super) struct Sharing {
    pub private_bytes: u64,
    pub shared_bytes: u64,
    pub unclassified_bytes: u64,
    pub unclassified_files: u64,
}

pub(super) trait Accounting: Copy + Default {
    fn measure(_: MountScope, _: BorrowedFd<'_>, _: &CStr, _: &fs::Stat, _: u64) -> Self;
    fn add(&mut self, other: Self);
    fn details(&self) -> Option<&Sharing>;
    fn attach(&self, value: &mut Value) {
        if let Some(sharing) = self.details() {
            value["sharing"] = serde_json::json!(sharing);
        }
    }
}

impl Accounting for () {
    fn measure(_: MountScope, _: BorrowedFd<'_>, _: &CStr, _: &fs::Stat, _: u64) {}
    fn add(&mut self, _: Self) {}
    fn details(&self) -> Option<&Sharing> {
        None
    }
}

impl Sharing {
    fn from_private(allocated: u64, private: Option<u64>) -> Self {
        match private {
            Some(n) if n <= allocated => Self {
                private_bytes: n,
                shared_bytes: allocated - n,
                ..Self::default()
            },
            _ => Self {
                unclassified_bytes: allocated,
                unclassified_files: 1,
                ..Self::default()
            },
        }
    }
}

impl Accounting for Sharing {
    fn measure(
        mount: MountScope,
        parent: BorrowedFd<'_>,
        name: &CStr,
        stat: &fs::Stat,
        allocated: u64,
    ) -> Self {
        if allocated == 0 {
            return Self::default();
        }
        #[cfg(target_vendor = "apple")]
        let private = apple_private(parent, Some(name), stat, allocated);
        #[cfg(target_os = "linux")]
        let private = super::fiemap::private_bytes(mount, parent, name, stat, allocated);
        #[cfg(not(any(target_vendor = "apple", target_os = "linux")))]
        let private = None;
        #[cfg(not(target_os = "linux"))]
        let _ = mount;
        Self::from_private(allocated, private)
    }

    fn add(&mut self, other: Self) {
        // 呼叫端先檢查整體配置總數。以下三項的總和不會超過已檢查的數值。
        self.private_bytes += other.private_bytes;
        self.shared_bytes += other.shared_bytes;
        self.unclassified_bytes += other.unclassified_bytes;
        self.unclassified_files += other.unclassified_files;
    }

    fn details(&self) -> Option<&Sharing> {
        Some(self)
    }
}

// 雜湊掃描已開啟並核對檔案，直接沿用相同的描述元，不再解析路徑。
pub(in crate::data::reports) fn descriptor_private(
    fd: BorrowedFd<'_>,
    stat: &fs::Stat,
    allocated: u64,
) -> Option<u64> {
    if allocated == 0 {
        return Some(0);
    }
    #[cfg(target_vendor = "apple")]
    let value = apple_private(fd, None, stat, allocated);
    #[cfg(target_os = "linux")]
    let value = super::fiemap::descriptor_private(fd, stat, allocated);
    #[cfg(not(any(target_vendor = "apple", target_os = "linux")))]
    let value: Option<u64> = None;
    value.filter(|&n| n <= allocated)
}

#[cfg(target_vendor = "apple")]
fn apple_private(
    parent: BorrowedFd<'_>,
    name: Option<&CStr>,
    stat: &fs::Stat,
    allocated: u64,
) -> Option<u64> {
    use std::os::fd::AsRawFd;
    let mut attrs = libc::attrlist {
        bitmapcount: libc::ATTR_BIT_MAP_COUNT,
        reserved: 0,
        commonattr: libc::ATTR_CMN_RETURNED_ATTRS
            | libc::ATTR_CMN_DEVID
            | libc::ATTR_CMN_FLAGS
            | libc::ATTR_CMN_FILEID,
        volattr: 0,
        dirattr: 0,
        fileattr: libc::ATTR_FILE_ALLOCSIZE,
        forkattr: libc::ATTR_CMNEXT_PRIVATESIZE,
    };
    // Darwin 的屬性按 4 位元組對齊。先核對長度與每一組實際回傳的欄位，才解讀固定位置。
    let mut words = [0u32; 14];
    let len = size_of_val(&words);
    // SAFETY: 描述元和單一檔名在呼叫期間有效。兩個緩衝區均可寫，長度是實際位元組數。
    let result = unsafe {
        if let Some(name) = name {
            libc::getattrlistat(
                parent.as_raw_fd(),
                name.as_ptr(),
                (&raw mut attrs).cast(),
                words.as_mut_ptr().cast(),
                len,
                (libc::FSOPT_NOFOLLOW | libc::FSOPT_ATTR_CMN_EXTENDED).into(),
            )
        } else {
            libc::fgetattrlist(
                parent.as_raw_fd(),
                (&raw mut attrs).cast(),
                words.as_mut_ptr().cast(),
                len,
                libc::FSOPT_ATTR_CMN_EXTENDED,
            )
        }
    };
    if result != 0
        || words[..6]
            != [
                len as u32,
                attrs.commonattr,
                0,
                0,
                attrs.fileattr,
                attrs.forkattr,
            ]
    {
        return None;
    }
    let wide = |i: usize| words[i] as u64 | ((words[i + 1] as u64) << 32);
    (words[6] == stat.st_dev as u32
        && words[7] == stat.st_flags
        && wide(8) == stat.st_ino
        && wide(10) == allocated)
        .then(|| wide(12))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn incomplete_or_inconsistent_metadata_stays_unclassified() {
        let mut s = Sharing::from_private(8192, Some(4096));
        s.add(Sharing::from_private(1024, None));
        s.add(Sharing::from_private(512, Some(1024)));
        assert_eq!((s.private_bytes, s.shared_bytes), (4096, 4096));
        assert_eq!((s.unclassified_files, s.unclassified_bytes), (2, 1536));
    }
}
