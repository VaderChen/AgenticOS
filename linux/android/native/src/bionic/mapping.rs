//! 只允許助手代管的非可執行資料頁。檔案內容從工作階段的描述符複製。
//! 不接受固定地址，主機的 ELF、堆疊、程序通道與程式碼不在此表中。
use super::{files, platform};
use std::{ffi::c_void, ops::Range, ptr, sync::Mutex};
const LIMIT: usize = 64 * 1024 * 1024;
const MAX_RANGES: usize = 4096;
static MAPS: Mutex<Vec<Range<usize>>> = Mutex::new(Vec::new());
const ANON: i32 = 0x20;
const PRIVATE: i32 = 2;

fn span(start: usize, n: usize) -> Option<Range<usize>> {
    let page = platform::pagesize() as usize;
    if n == 0 || n > LIMIT || !start.is_multiple_of(page) {
        return None;
    }
    Some(start..start.checked_add(n.next_multiple_of(page))?)
}
fn contained(maps: &[Range<usize>], r: &Range<usize>) -> Option<usize> {
    maps.iter()
        .position(|entry| entry.start <= r.start && entry.end >= r.end)
}

pub(super) extern "C" fn mmap(
    _hint: *mut c_void,
    n: usize,
    prot: i32,
    flags: i32,
    fd: i32,
    offset: i64,
) -> *mut c_void {
    let Some(size) = span(0, n).map(|r| r.end) else {
        return files::error(if n == 0 { 22 } else { 12 }, libc::MAP_FAILED);
    };
    if prot & !3 != 0 {
        return files::error(13, libc::MAP_FAILED);
    }
    // Android 的 MAP_PRIVATE、ANONYMOUS、NORESERVE、STACK。其餘旗標逐項拒絕。
    if flags & 3 != PRIVATE
        || flags & !(PRIVATE | ANON | 0x4000 | 0x20000) != 0
        || offset < 0
        || !(offset as usize).is_multiple_of(platform::pagesize() as usize)
    {
        return files::error(22, libc::MAP_FAILED);
    }
    let mut maps = MAPS.lock().unwrap();
    if maps.len() >= MAX_RANGES || maps.iter().map(|r| r.len()).sum::<usize>() + size > LIMIT {
        return files::error(12, libc::MAP_FAILED);
    }
    let file = flags & ANON == 0;
    let address = unsafe {
        libc::mmap(
            ptr::null_mut(),
            size,
            if file {
                libc::PROT_READ | libc::PROT_WRITE
            } else {
                prot
            },
            libc::MAP_PRIVATE | libc::MAP_ANON,
            -1,
            0,
        )
    };
    if address == libc::MAP_FAILED {
        return files::error(12, libc::MAP_FAILED);
    }
    if file {
        let result = files::pread(fd, address.cast(), n, offset);
        if result < 0 || unsafe { libc::mprotect(address, size, prot) } != 0 {
            unsafe {
                libc::munmap(address, size);
            }
            if result < 0 {
                return libc::MAP_FAILED;
            }
            return files::error(13, libc::MAP_FAILED);
        }
    }
    maps.push(address as usize..address as usize + size);
    address
}
pub(super) extern "C" fn munmap(addr: *mut c_void, n: usize) -> i32 {
    let Some(r) = span(addr as usize, n) else {
        return files::error(22, -1);
    };
    let mut maps = MAPS.lock().unwrap();
    let Some(i) = contained(&maps, &r) else {
        return files::error(22, -1);
    };
    let old = maps[i].clone();
    if r.start > old.start && r.end < old.end && maps.len() == MAX_RANGES {
        return files::error(12, -1);
    }
    if unsafe { libc::munmap(addr, r.len()) } != 0 {
        return files::error(22, -1);
    }
    maps.swap_remove(i);
    if r.start > old.start {
        maps.push(old.start..r.start);
    }
    if r.end < old.end {
        maps.push(r.end..old.end);
    }
    0
}
pub(super) extern "C" fn mprotect(addr: *mut c_void, n: usize, prot: i32) -> i32 {
    if prot & !3 != 0 {
        return files::error(13, -1);
    }
    let Some(r) = span(addr as usize, n) else {
        return files::error(22, -1);
    };
    let maps = MAPS.lock().unwrap();
    if contained(&maps, &r).is_none() {
        return files::error(12, -1);
    }
    if unsafe { libc::mprotect(addr, r.len(), prot) } != 0 {
        return files::error(13, -1);
    }
    0
}
pub(super) extern "C" fn madvise(addr: *mut c_void, n: usize, advice: i32) -> i32 {
    let Some(r) = span(addr as usize, n) else {
        return files::error(22, -1);
    };
    let maps = MAPS.lock().unwrap();
    if contained(&maps, &r).is_none() {
        return files::error(12, -1);
    }
    let advice = match advice {
        0 => libc::MADV_NORMAL,
        1 => libc::MADV_RANDOM,
        2 => libc::MADV_SEQUENTIAL,
        3 => libc::MADV_WILLNEED,
        #[cfg(target_os = "linux")]
        4 => libc::MADV_DONTNEED,
        8 => libc::MADV_FREE,
        _ => return files::error(22, -1),
    };
    if unsafe { libc::madvise(addr, r.len(), advice) } != 0 {
        return files::error(22, -1);
    }
    0
}

#[test]
fn isolated_pages() {
    let size = platform::pagesize() as usize;
    let null = ptr::null_mut();
    assert_eq!(mmap(null, 1, 7, PRIVATE | ANON, -1, 0), libc::MAP_FAILED);
    assert_eq!(mmap(null, 1, 3, 0x32, -1, 0), libc::MAP_FAILED);
    assert_eq!(mmap(null, LIMIT + 1, 3, 0x22, -1, 0), libc::MAP_FAILED);
    let p = mmap(null, size * 3, 0, 0x22, -1, 0);
    assert_ne!(p, libc::MAP_FAILED);
    assert_eq!(mprotect(p, 3 * size, 3), 0);
    assert_eq!(unsafe { p.cast::<u32>().read() }, 0);
    unsafe {
        p.cast::<u32>().write(65);
    }
    assert_eq!(mprotect(p, 1, 5), -1);
    assert_eq!(mprotect(p, 4 * size, 1), -1);
    assert_eq!(munmap(p.wrapping_add(size), 1), 0);
    assert_eq!(mprotect(p, 3 * size, 1), -1);
    assert_eq!(munmap(p, size), 0);
    assert_eq!(munmap(p, size), -1);
    assert_eq!(munmap(p.wrapping_add(size * 2), 1), 0);
}
