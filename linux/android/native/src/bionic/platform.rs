//! 只公開執行環境確實提供的屬性。所有函式的參數均遵循 Android NDK 的 C 宣告。
use super::*;
use std::{cell::Cell, ptr};

#[cfg(target_arch = "aarch64")]
const ABI: &CStr = c"arm64-v8a";
#[cfg(target_arch = "x86_64")]
const ABI: &CStr = c"x86_64";
#[cfg(target_arch = "arm")]
const ABI: &CStr = c"armeabi-v7a";

type Property = (&'static CStr, &'static CStr);
static PROPS: &[Property] = &[
    (c"ro.build.version.sdk", c"28"),
    (c"ro.product.cpu.abi", ABI),
    (c"ro.product.model", c"AgenticOS"),
];
pub(super) unsafe extern "C" fn property_find(key: *const c_char) -> *const c_void {
    if key.is_null() {
        return ptr::null();
    }
    let key = unsafe { CStr::from_ptr(key) };
    PROPS
        .iter()
        .find(|p| p.0 == key)
        .map_or(ptr::null(), |p| ptr::from_ref(p).cast())
}
fn info(handle: *const c_void) -> Option<&'static Property> {
    PROPS.iter().find(|&p| ptr::from_ref(p).cast() == handle)
}
pub(super) unsafe extern "C" fn property_read(
    handle: *const c_void,
    name: *mut c_char,
    dst: *mut c_char,
) -> i32 {
    let Some(&(key, value)) = info(handle) else {
        return -1;
    };
    if dst.is_null() {
        return -1;
    }
    unsafe {
        if !name.is_null() {
            ptr::copy_nonoverlapping(key.as_ptr(), name, key.to_bytes_with_nul().len());
        }
        ptr::copy_nonoverlapping(value.as_ptr(), dst, value.to_bytes_with_nul().len());
    }
    value.to_bytes().len() as i32
}
pub(super) unsafe extern "C" fn property_get(key: *const c_char, dst: *mut c_char) -> i32 {
    let handle = unsafe { property_find(key) };
    if handle.is_null() || dst.is_null() {
        if !dst.is_null() {
            unsafe {
                *dst = 0;
            }
        }
        return 0;
    }
    unsafe { property_read(handle, ptr::null_mut(), dst) }
}
pub(super) unsafe extern "C" fn property_foreach(
    callback: unsafe extern "C" fn(*const c_void, *mut c_void),
    cookie: *mut c_void,
) -> i32 {
    for p in PROPS {
        unsafe {
            callback(ptr::from_ref(p).cast(), cookie);
        }
    }
    0
}
pub(super) unsafe extern "C" fn property_callback(
    handle: *const c_void,
    callback: unsafe extern "C" fn(*mut c_void, *const c_char, *const c_char, u32),
    cookie: *mut c_void,
) {
    if let Some(&(key, value)) = info(handle) {
        unsafe {
            callback(
                cookie,
                key.as_ptr(),
                value.as_ptr(),
                (value.to_bytes().len() as u32) << 24,
            )
        }
    }
}

thread_local! {
    static LAST_ERROR:Cell<i32>=const{Cell::new(0)};
    static ERROR_TEXT:Cell<[c_char;256]>=const{Cell::new([0;256])};
}
pub(super) extern "C" fn errno() -> *mut i32 {
    #[cfg(target_os = "linux")]
    unsafe {
        return libc::__errno_location();
    }
    #[cfg(target_os = "macos")]
    LAST_ERROR.with(Cell::as_ptr)
}
pub(super) unsafe extern "C" fn error_r(code: i32, buf: *mut c_char, n: usize) -> i32 {
    if buf.is_null() || n == 0 {
        return 34;
    }
    #[cfg(target_os = "macos")]
    let code = match code {
        0..=10 | 12..=34 => code,
        11 => libc::EAGAIN,
        35 => libc::EDEADLK,
        36 => libc::ENAMETOOLONG,
        38 => libc::ENOSYS,
        39 => libc::ENOTEMPTY,
        40 => libc::ELOOP,
        75 => libc::EOVERFLOW,
        84 => libc::EILSEQ,
        95 => libc::ENOTSUP,
        110 => libc::ETIMEDOUT,
        111 => libc::ECONNREFUSED,
        _ => {
            let msg = format!("Unknown error {code}");
            let copy = (n - 1).min(msg.len());
            unsafe {
                ptr::copy_nonoverlapping(msg.as_ptr().cast(), buf, copy);
                *buf.add(copy) = 0;
            }
            return if copy < msg.len() { 34 } else { 22 };
        }
    };
    unsafe { libc::strerror_r(code, buf, n) }
}
pub(super) unsafe extern "C" fn error_string(code: i32) -> *mut c_char {
    let buf = ERROR_TEXT.with(|text| text.as_ptr().cast::<c_char>());
    unsafe {
        error_r(code, buf, 256);
    }
    buf
}

pub(super) extern "C" fn pagesize() -> i32 {
    unsafe { libc::sysconf(libc::_SC_PAGESIZE) as i32 }
}
#[repr(C)]
pub(super) struct Time {
    pub(super) seconds: libc::c_long,
    pub(super) nanos: libc::c_long,
}
// Linux 助手已允許條件變數所需的 futex。以單調時鐘重算剩餘時間，避免提早喚醒。
fn wait_delay(delay: std::time::Duration) -> i32 {
    use std::{
        sync::{Condvar, Mutex},
        time::{Duration, Instant},
    };
    let start = Instant::now();
    let event = Condvar::new();
    let lock = Mutex::new(());
    let mut guard = lock.lock().unwrap();
    while let Some(left) = delay.checked_sub(start.elapsed()) {
        if left.is_zero() {
            break;
        }
        guard = event
            .wait_timeout(guard, left.min(Duration::from_secs(1)))
            .unwrap()
            .0;
    }
    0
}
pub(super) unsafe extern "C" fn nanosleep(req: *const Time, _rem: *mut Time) -> i32 {
    if req.is_null() || !req.is_aligned() {
        unsafe { *errno() = 14 };
        return -1;
    }
    let req = unsafe { &*req };
    if req.seconds < 0 || !(0..1_000_000_000).contains(&req.nanos) {
        unsafe { *errno() = 22 };
        return -1;
    }
    wait_delay(std::time::Duration::new(
        req.seconds as u64,
        req.nanos as u32,
    ))
}
pub(super) extern "C" fn usleep(usec: u32) -> i32 {
    wait_delay(std::time::Duration::from_micros(u64::from(usec)))
}
pub(super) unsafe extern "C" fn clock(id: i32, dst: *mut Time) -> i32 {
    let fail = |code| {
        unsafe { *errno() = code };
        -1
    };
    if dst.is_null() || !dst.is_aligned() {
        return fail(14);
    }
    let clock = match id {
        0 => libc::CLOCK_REALTIME,
        #[cfg(target_os = "linux")]
        1 => libc::CLOCK_MONOTONIC,
        #[cfg(target_os = "macos")]
        1 => libc::CLOCK_UPTIME_RAW,
        2 => libc::CLOCK_PROCESS_CPUTIME_ID,
        3 => libc::CLOCK_THREAD_CPUTIME_ID,
        #[cfg(target_os = "linux")]
        7 => libc::CLOCK_BOOTTIME,
        #[cfg(target_os = "macos")]
        7 => libc::CLOCK_MONOTONIC,
        _ => return fail(22),
    };
    let mut ts = libc::timespec {
        tv_sec: 0,
        tv_nsec: 0,
    };
    if unsafe { libc::clock_gettime(clock, &mut ts) } != 0 {
        return fail(22);
    }
    if ts.tv_sec as i128 > libc::c_long::MAX as i128 {
        return fail(75);
    }
    unsafe {
        dst.write(Time {
            seconds: ts.tv_sec as libc::c_long,
            nanos: ts.tv_nsec as libc::c_long,
        });
    }
    0
}

#[path = "../sysconf.rs"]
mod system_config;
pub(super) extern "C" fn sysconf(key: i32) -> libc::c_long {
    system_config::query(key, available_cpus()).unwrap_or_else(|| {
        unsafe { *errno() = 22 };
        -1
    })
}
static CPUS: std::sync::OnceLock<usize> = std::sync::OnceLock::new();
pub(super) fn available_cpus() -> usize {
    *CPUS.get_or_init(|| std::thread::available_parallelism().map_or(1, usize::from))
}
pub(super) extern "C" fn uid() -> u32 {
    10000
}
pub(super) extern "C" fn gettid() -> i32 {
    if super::threads::current() == 1 {
        unsafe { libc::getpid() }
    } else {
        super::threads::current() as i32
    }
}
pub(super) extern "C" fn time(out: *mut libc::c_long) -> libc::c_long {
    let mut t = Time {
        seconds: 0,
        nanos: 0,
    };
    if unsafe { clock(0, &mut t) } != 0 {
        return -1;
    }
    if !out.is_null() {
        unsafe { out.write_unaligned(t.seconds) }
    }
    t.seconds
}
pub(super) extern "C" fn gettimeofday(out: *mut [libc::c_long; 2], zone: *mut [i32; 2]) -> i32 {
    let mut t = Time {
        seconds: 0,
        nanos: 0,
    };
    if unsafe { clock(0, &mut t) } != 0 {
        return -1;
    }
    if !out.is_null() {
        unsafe { out.write_unaligned([t.seconds, t.nanos / 1000]) }
    }
    if !zone.is_null() {
        unsafe { zone.write_unaligned([0; 2]) }
    }
    0
}
