//! Bionic 的長度檢查在助手內完成。遇到越界沿用既有的 FORTIFY 終止路徑。
use super::{c_char, fail, strlen_chk};

pub(super) unsafe extern "C" fn stpcpy(
    dst: *mut c_char,
    src: *const c_char,
    size: usize,
) -> *mut c_char {
    unsafe {
        let n = strlen_chk(src, size);
        libc::memcpy(dst.cast(), src.cast(), n + 1);
        dst.add(n)
    }
}
pub(super) unsafe extern "C" fn strcpy(
    dst: *mut c_char,
    src: *const c_char,
    size: usize,
) -> *mut c_char {
    unsafe {
        stpcpy(dst, src, size);
    }
    dst
}
pub(super) unsafe extern "C" fn strncpy2(
    dst: *mut c_char,
    src: *const c_char,
    n: usize,
    cap: usize,
    readable: usize,
) -> *mut c_char {
    if n > cap {
        fail();
    }
    if n != 0 {
        unsafe {
            let copied = libc::strnlen(src, n.min(readable));
            if copied == readable && copied < n {
                fail();
            }
            libc::memcpy(dst.cast(), src.cast(), copied);
            libc::memset(dst.add(copied).cast(), 0, n - copied);
        }
    }
    dst
}
pub(super) unsafe extern "C" fn strncpy(
    dst: *mut c_char,
    src: *const c_char,
    n: usize,
    cap: usize,
) -> *mut c_char {
    unsafe { strncpy2(dst, src, n, cap, usize::MAX) }
}
pub(super) unsafe extern "C" fn strchr(src: *const c_char, ch: i32, limit: usize) -> *mut c_char {
    for i in 0..limit {
        let at = unsafe { src.add(i) };
        let v = unsafe { *at };
        if v == ch as c_char {
            return at.cast_mut();
        }
        if v == 0 {
            return std::ptr::null_mut();
        }
    }
    fail()
}

// Android 的 fd_set 固定為 1024 位元。只存取呼叫端提供的集合，不會操作主機描述符。
fn fd_bit(fd: i32, size: usize) -> (usize, usize) {
    if !(0..1024).contains(&fd) || size < 128 {
        fail();
    }
    let bits = usize::BITS as usize;
    (fd as usize / bits, 1usize << (fd as usize % bits))
}
pub(super) unsafe extern "C" fn set(fd: i32, set: *mut usize, size: usize) {
    let (word, bit) = fd_bit(fd, size);
    unsafe {
        *set.add(word) |= bit;
    }
}
pub(super) unsafe extern "C" fn clear(fd: i32, set: *mut usize, size: usize) {
    let (word, bit) = fd_bit(fd, size);
    unsafe {
        *set.add(word) &= !bit;
    }
}
pub(super) unsafe extern "C" fn is_set(fd: i32, set: *const usize, size: usize) -> i32 {
    let (word, bit) = fd_bit(fd, size);
    unsafe { (*set.add(word) & bit != 0) as i32 }
}
