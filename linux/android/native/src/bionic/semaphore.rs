//! 程序內的未命名信號量。Android sem_t 只有首個 32 位元欄位儲存計數。
//! 固定數目的等待佇列可重用，避免由客體提供的位址造成無上限的登記表。
use super::platform;
use std::sync::{
    Condvar, Mutex,
    atomic::{AtomicU32, Ordering::SeqCst},
};
use std::time::Duration;
const MAX: u32 = 0x3fff_ffff;
const INVALID: i32 = 22;
const OVERFLOW: i32 = 75;
const TIMEOUT: i32 = 110;
const AGAIN: i32 = 11;
const UNSUPPORTED: i32 = 38;
static QUEUES: [(Mutex<()>, Condvar); 64] = [const { (Mutex::new(()), Condvar::new()) }; 64];

fn fail(code: i32) -> i32 {
    unsafe { *platform::errno() = code };
    -1
}
fn queue(sem: *mut u32) -> &'static (Mutex<()>, Condvar) {
    &QUEUES[(sem as usize >> 2) % QUEUES.len()]
}
pub(super) extern "C" fn init(sem: *mut u32, shared: i32, value: u32) -> i32 {
    if sem.is_null() || !sem.is_aligned() || value > MAX {
        return fail(INVALID);
    }
    if shared != 0 {
        return fail(UNSUPPORTED);
    }
    unsafe { sem.write(value << 1) };
    0
}
pub(super) extern "C" fn destroy(sem: *mut u32) -> i32 {
    if sem.is_null() || !sem.is_aligned() {
        return fail(INVALID);
    }
    // 佇列並非個別配置，銷毀時沒有客體外資源要釋放。
    0
}
pub(super) extern "C" fn value(sem: *mut u32, out: *mut i32) -> i32 {
    if sem.is_null() || !sem.is_aligned() || out.is_null() || !out.is_aligned() {
        return fail(INVALID);
    }
    let n = unsafe { AtomicU32::from_ptr(sem) }.load(SeqCst);
    if n & 1 != 0 || n >> 1 > MAX {
        return fail(INVALID);
    }
    unsafe { out.write((n >> 1) as i32) };
    0
}
pub(super) extern "C" fn post(sem: *mut u32) -> i32 {
    if sem.is_null() || !sem.is_aligned() {
        return fail(INVALID);
    }
    let (guard, waiting) = queue(sem);
    let _lock = guard.lock().unwrap();
    let count = unsafe { AtomicU32::from_ptr(sem) };
    let raw = count.load(SeqCst);
    if raw & 1 != 0 || raw >> 1 > MAX {
        return fail(INVALID);
    }
    if raw >> 1 == MAX {
        return fail(OVERFLOW);
    }
    count.store(raw + 2, SeqCst);
    // 同一佇列可能有不同的信號量，每個等待者必須重新檢查自己的計數。
    waiting.notify_all();
    0
}

enum Wait {
    Try,
    Forever,
    Until(i32, *const platform::Time),
}
fn take(sem: *mut u32, mode: Wait) -> i32 {
    if sem.is_null() || !sem.is_aligned() {
        return fail(INVALID);
    }
    let (guard, waiting) = queue(sem);
    let mut lock = guard.lock().unwrap();
    let count = unsafe { AtomicU32::from_ptr(sem) };
    loop {
        let raw = count.load(SeqCst);
        if raw & 1 != 0 || raw >> 1 > MAX {
            return fail(INVALID);
        }
        if raw > 0 {
            count.store(raw - 2, SeqCst);
            return 0;
        }
        lock = match mode {
            Wait::Try => return fail(AGAIN),
            Wait::Forever => waiting.wait(lock).unwrap(),
            Wait::Until(clock, ts) => {
                if ts.is_null() || !ts.is_aligned() {
                    return fail(INVALID);
                }
                let end = unsafe { &*ts };
                let mut now = platform::Time {
                    seconds: 0,
                    nanos: 0,
                };
                if !(0..1_000_000_000).contains(&end.nanos)
                    || unsafe { platform::clock(clock, &mut now) } != 0
                {
                    return fail(INVALID);
                }
                let ns = (end.seconds as i128 - now.seconds as i128) * 1_000_000_000
                    + end.nanos as i128
                    - now.nanos as i128;
                if ns <= 0 {
                    return fail(TIMEOUT);
                }
                waiting
                    .wait_timeout(lock, Duration::from_nanos(ns.min(1_000_000_000) as u64))
                    .unwrap()
                    .0
            }
        };
    }
}
pub(super) extern "C" fn wait(sem: *mut u32) -> i32 {
    take(sem, Wait::Forever)
}
pub(super) extern "C" fn trywait(sem: *mut u32) -> i32 {
    take(sem, Wait::Try)
}
pub(super) extern "C" fn timedwait(sem: *mut u32, ts: *const platform::Time) -> i32 {
    take(sem, Wait::Until(0, ts))
}
pub(super) extern "C" fn monotonic(sem: *mut u32, ts: *const platform::Time) -> i32 {
    take(sem, Wait::Until(1, ts))
}
pub(super) extern "C" fn clockwait(sem: *mut u32, clock: i32, ts: *const platform::Time) -> i32 {
    if !matches!(clock, 0 | 1) {
        return fail(INVALID);
    }
    take(sem, Wait::Until(clock, ts))
}
