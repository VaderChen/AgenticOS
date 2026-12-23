//! Bionic 的 C 與 C.UTF-8 兩種語系。名稱與遮罩使用 Android 定義，與主機語系分開。
use super::*;
use std::{
    cell::Cell,
    sync::atomic::{AtomicBool, Ordering},
};

static UTF8: AtomicBool = AtomicBool::new(true);
static ASCII: usize = 1;
static MULTI: usize = 4;
const GLOBAL: usize = usize::MAX;
thread_local! { static CHOICE: Cell<usize>=const{Cell::new(GLOBAL)}; }

fn handle(utf8: bool) -> usize {
    std::ptr::from_ref(if utf8 { &MULTI } else { &ASCII }) as usize
}
fn error(n: i32) -> usize {
    unsafe {
        *platform::errno() = n;
    }
    0
}
fn parse(name: *const c_char) -> Option<bool> {
    match unsafe { CStr::from_ptr(name) }.to_bytes() {
        b"C" | b"POSIX" => Some(false),
        b"" | b"C.UTF-8" | b"en_US.UTF-8" => Some(true),
        _ => None,
    }
}
pub(super) extern "C" fn newlocale(mask: i32, name: *const c_char, _base: usize) -> usize {
    if mask & !0x1fbf != 0 || name.is_null() {
        return error(22);
    }
    parse(name).map(handle).unwrap_or_else(|| error(2))
}
pub(super) extern "C" fn setlocale(category: i32, name: *const c_char) -> *const c_char {
    if !(0..=12).contains(&category) {
        return error(22) as _;
    }
    if !name.is_null() {
        let Some(value) = parse(name) else {
            return error(2) as _;
        };
        UTF8.store(value, Ordering::Relaxed);
    }
    if UTF8.load(Ordering::Relaxed) {
        c"C.UTF-8".as_ptr()
    } else {
        c"C".as_ptr()
    }
}
pub(super) extern "C" fn uselocale(value: usize) -> usize {
    if value == 0 {
        return CHOICE.get();
    }
    if value != GLOBAL && value != handle(true) && value != handle(false) {
        return error(22);
    }
    CHOICE.replace(value)
}
pub(super) extern "C" fn duplocale(value: usize) -> usize {
    if value == GLOBAL {
        handle(UTF8.load(Ordering::Relaxed))
    } else if value == handle(true) || value == handle(false) {
        value
    } else {
        error(22)
    }
}
// 控制代碼指向不變的共用值，釋放時沒有個別分配的儲存空間。
pub(super) extern "C" fn freelocale(_: usize) {}
pub(super) extern "C" fn mb_max() -> usize {
    if duplocale(CHOICE.get()) == handle(true) {
        4
    } else {
        1
    }
}

// 兩種語系的數字格式相同。助手不呼叫主機的 setlocale。
pub(super) unsafe extern "C" fn strtod_l(
    p: *const c_char,
    end: *mut *mut c_char,
    _loc: usize,
) -> f64 {
    unsafe { libc::strtod(p, end) }
}
pub(super) unsafe extern "C" fn strtoll_l(
    p: *const c_char,
    end: *mut *mut c_char,
    radix: i32,
    _loc: usize,
) -> i64 {
    unsafe { libc::strtoll(p, end, radix) }
}
pub(super) unsafe extern "C" fn strtoull_l(
    p: *const c_char,
    end: *mut *mut c_char,
    radix: i32,
    _loc: usize,
) -> u64 {
    unsafe { libc::strtoull(p, end, radix) }
}
#[repr(C)]
pub(super) struct Convention {
    strings: [*const c_char; 10],
    digits: [u8; 14],
}
// 僅指向唯讀 C 字串。
unsafe impl Sync for Convention {}
static CONVENTION: Convention = {
    let mut strings = [c"".as_ptr(); 10];
    strings[0] = c".".as_ptr();
    Convention {
        strings,
        digits: [if cfg!(target_arch = "x86_64") {
            127
        } else {
            255
        }; 14],
    }
};
pub(super) extern "C" fn localeconv() -> *const Convention {
    &CONVENTION
}

#[test]
fn thread_local_encoding() {
    let c = newlocale(0x1fbf, c"POSIX".as_ptr(), 0);
    assert_eq!(uselocale(c), GLOBAL);
    assert_eq!(mb_max(), 1);
    let u = newlocale(0, c"en_US.UTF-8".as_ptr(), 0);
    assert_eq!(uselocale(u), c);
    assert_eq!(mb_max(), 4);
    assert_eq!(uselocale(GLOBAL), u);
    assert_eq!(newlocale(0, c"unknown".as_ptr(), 0), 0);
    assert_eq!(unsafe { *platform::errno() }, 2);
    assert_eq!(newlocale(64, c"C".as_ptr(), 0), 0);
    assert_eq!(unsafe { *platform::errno() }, 22);
}
