//! 在同一個助手的工作執行緒間進行等待，絕不轉送客體的系統呼叫或位址。
use super::{files, platform, threads};
use std::{
    sync::{
        Condvar, Mutex,
        atomic::{AtomicU32, Ordering},
    },
    time::Duration,
};

#[cfg(target_arch = "aarch64")]
pub(super) const NUMBER: usize = 98;
#[cfg(target_arch = "x86_64")]
pub(super) const NUMBER: usize = 202;
const PRIVATE: u32 = 128;
const REALTIME: u32 = 256;
const WAIT: u32 = 0;
const WAKE: u32 = 1;
const WAIT_BITSET: u32 = 9;
const WAKE_BITSET: u32 = 10;
struct Waiter {
    id: usize,
    address: usize,
    private: bool,
    bits: u32,
}
static QUEUE: Mutex<Vec<Waiter>> = Mutex::new(Vec::new());
static CHANGED: Condvar = Condvar::new();

fn now(clock: i32) -> i128 {
    let mut ts = platform::Time {
        seconds: 0,
        nanos: 0,
    };
    if unsafe { platform::clock(clock, &mut ts) } != 0 {
        super::fail()
    }
    nanos(&ts)
}
fn nanos(t: &platform::Time) -> i128 {
    t.seconds as i128 * 1_000_000_000 + t.nanos as i128
}
pub(super) fn call(address: usize, flags: u32, value: u32, timeout: usize, mask: u32) -> isize {
    let op = flags & !(PRIVATE | REALTIME);
    let private = flags & PRIVATE != 0;
    let realtime = flags & REALTIME != 0;
    if !matches!(op, WAIT | WAKE | WAIT_BITSET | WAKE_BITSET) || (realtime && op != WAIT_BITSET) {
        return files::error(38, -1);
    }
    let bits = if matches!(op, WAIT | WAKE) {
        u32::MAX
    } else {
        mask
    };
    if bits == 0 || !address.is_multiple_of(4) {
        return files::error(22, -1);
    }
    if address == 0 {
        return files::error(14, -1);
    }
    if matches!(op, WAKE | WAKE_BITSET) {
        let mut queue = QUEUE.lock().unwrap();
        let mut count = 0;
        queue.retain(|w| {
            if count < value && w.address == address && w.private == private && w.bits & bits != 0 {
                count += 1;
                false
            } else {
                true
            }
        });
        if count > 0 {
            CHANGED.notify_all()
        }
        return count as isize;
    }
    let clock = i32::from(!realtime);
    let deadline = if timeout == 0 {
        None
    } else {
        let ts = timeout as *const platform::Time;
        if !ts.is_aligned() {
            return files::error(14, -1);
        }
        let ts = unsafe { &*ts };
        if ts.seconds < 0 || !(0..1_000_000_000).contains(&ts.nanos) {
            return files::error(22, -1);
        }
        Some(nanos(ts) + if op == WAIT { now(clock) } else { 0 })
    };
    let id = threads::current();
    let mut queue = QUEUE.lock().unwrap();
    // 以同一把鎖完成比對和排隊，避免先喚醒再排隊。
    let word = unsafe { AtomicU32::from_ptr(address as *mut u32) };
    if word.load(Ordering::SeqCst) != value {
        return files::error(11, -1);
    }
    queue.push(Waiter {
        id,
        address,
        private,
        bits,
    });
    while let Some(index) = queue.iter().position(|w| w.id == id) {
        queue = if let Some(end) = deadline {
            let left = end - now(clock);
            if left <= 0 {
                queue.remove(index);
                return files::error(110, -1);
            }
            CHANGED
                .wait_timeout(queue, Duration::from_nanos(left.min(1_000_000_000) as u64))
                .unwrap()
                .0
        } else {
            CHANGED.wait(queue).unwrap()
        };
    }
    0
}
