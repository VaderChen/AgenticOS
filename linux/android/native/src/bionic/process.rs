//! 僅對應已實作的 Android Linux 系統呼叫編號。絕不把傳入的號碼交給主機 syscall。
use super::{files, platform};
use libc::c_char;

pub(super) extern "C" fn auxv(key: usize) -> usize {
    match key {
        6 => platform::pagesize() as usize,
        #[cfg(target_os = "linux")]
        16 | 17 | 26 => (unsafe { libc::getauxval(key as _) }) as usize,
        #[cfg(target_os = "macos")]
        16 => 3, // AArch64 的 FP、ASIMD 基本功能
        #[cfg(target_os = "macos")]
        17 => (unsafe { libc::sysconf(libc::_SC_CLK_TCK) }) as usize,
        #[cfg(target_os = "macos")]
        26 => 0,
        _ => files::error(2, 0),
    }
}
#[cfg(target_arch = "aarch64")]
const IDS: [usize; 10] = [172, 113, 63, 64, 57, 62, 80, 56, 79, 278];
#[cfg(target_arch = "x86_64")]
const IDS: [usize; 10] = [39, 228, 0, 1, 3, 8, 5, 257, 262, 318];
pub(super) extern "C" fn syscall(
    n: usize,
    a: usize,
    b: usize,
    c: usize,
    d: usize,
    _e: usize,
    f: usize,
) -> isize {
    #[cfg(target_arch = "aarch64")]
    const GETTID: usize = 178;
    #[cfg(target_arch = "x86_64")]
    const GETTID: usize = 186;
    if n == GETTID {
        return platform::gettid() as isize;
    }
    if n == super::futex::NUMBER {
        return super::futex::call(a, b as u32, c as u32, d, f as u32);
    }
    match IDS.iter().position(|&id| n == id) {
        Some(0) => unsafe { libc::getpid() as isize },
        Some(1) => unsafe { platform::clock(a as i32, b as *mut platform::Time) as isize },
        Some(2) => files::read(a as i32, b as *mut u8, c),
        Some(3) => files::write(a as i32, b as *const u8, c),
        Some(4) => files::close(a as i32) as isize,
        Some(5) => files::seek(a as i32, b as i64, c as i32) as isize,
        Some(6) => files::fstat(a as i32, b as *mut u8) as isize,
        Some(7) if a as i32 == -100 => files::open(b as *const c_char, c as i32) as isize,
        Some(8) if a as i32 == -100 && d == 0 => {
            files::stat(b as *const c_char, c as *mut u8) as isize
        }
        Some(9) => super::entropy::getrandom(a as *mut u8, b, c as u32),
        _ => files::error(38, -1),
    }
}

// 工作執行緒名稱不寫入 Darwin 或 Linux 的程序表。其餘控制操作依不支援的選項回傳 EINVAL。
thread_local! { static NAME:std::cell::Cell<[u8;16]>=const{std::cell::Cell::new([0;16])};}
pub(crate) fn reset() {
    NAME.set([0; 16]);
}

pub(super) extern "C" fn prctl(option: i32, arg: usize, _b: usize, _c: usize, _d: usize) -> i32 {
    match option {
        15 | 16 if arg == 0 => files::error(14, -1),
        15 => {
            let mut value = [0; 16];
            unsafe {
                let n = libc::strnlen(arg as *const c_char, 15);
                std::ptr::copy_nonoverlapping(arg as *const u8, value.as_mut_ptr(), n);
            }
            NAME.set(value);
            0
        }
        16 => {
            unsafe {
                (arg as *mut [u8; 16]).write(NAME.get());
            }
            0
        }
        _ => files::error(22, -1),
    }
}
pub(super) extern "C" fn pthread_setname_np(thread: usize, name: *const c_char) -> i32 {
    if thread != super::threads::current() {
        return 95;
    }
    if name.is_null() {
        return 22;
    }
    if unsafe { libc::strnlen(name, 16) } >= 16 {
        return 34;
    }
    prctl(15, name as usize, 0, 0, 0)
}
pub(super) extern "C" fn pthread_getname_np(thread: usize, name: *mut c_char, n: usize) -> i32 {
    if thread != super::threads::current() {
        return 95;
    }
    if name.is_null() {
        return 22;
    }
    if n < 16 {
        return 34;
    }
    prctl(16, name as usize, 0, 0, 0)
}
#[test]
fn session_names() {
    assert_eq!(prctl(15, c"worker".as_ptr() as usize, 0, 0, 0), 0);
    let mut buf = [0u8; 16];
    assert_eq!(prctl(16, buf.as_mut_ptr() as usize, 0, 0, 0), 0);
    assert_eq!(&buf[..7], b"worker\0");
    assert_eq!(prctl(0, 0, 0, 0, 0), -1);
    reset();
    assert_eq!(NAME.get(), [0; 16]);
}
