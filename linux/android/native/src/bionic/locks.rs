//! Android 的鎖與主機的大小、初始值都不同。只讀寫 Android 的型別標記，
//! 每個助手以物件位址索引自己的鎖。所有權與等待佇列均由助手維護。
use super::{platform, threads};
use std::{
    collections::HashMap,
    ffi::c_long,
    sync::{Arc, Condvar, LazyLock, Mutex},
    time::Duration,
};

const INVALID: i32 = 22;
const BUSY: i32 = 16;
const DEADLOCK: i32 = 35;
const TIMEOUT: i32 = 110;
const MAX_LOCKS: usize = 16384;
const DEAD: u32 = 0xdead_ffff;

enum State {
    Mutex {
        kind: u32,
        owner: usize,
        depth: usize,
    },
    Readers {
        writer: usize,
        readers: HashMap<usize, usize>,
    },
    Condition {
        queue: Arc<Condvar>,
        monotonic: bool,
    },
}
struct Entry {
    state: State,
    waiting: usize,
}
type Registry = HashMap<usize, Entry>;
static LOCKS: LazyLock<Mutex<Registry>> = LazyLock::new(|| Mutex::new(HashMap::new()));
static CHANGED: Condvar = Condvar::new();

#[derive(Clone, Copy)]
enum Kind {
    Mutex,
    Readers,
    Condition,
}
impl Kind {
    fn accepts(self, state: &State) -> bool {
        matches!(
            (self, state),
            (Self::Mutex, State::Mutex { .. })
                | (Self::Readers, State::Readers { .. })
                | (Self::Condition, State::Condition { .. })
        )
    }
    fn new_state(self, marker: u32) -> Option<State> {
        match self {
            Self::Mutex if matches!(marker, 0 | 0x4000 | 0x8000) => Some(State::Mutex {
                kind: marker >> 14,
                owner: 0,
                depth: 0,
            }),
            Self::Readers if marker == 0 => Some(State::Readers {
                writer: 0,
                readers: HashMap::new(),
            }),
            Self::Condition if matches!(marker, 0 | 2) => Some(State::Condition {
                queue: Default::default(),
                monotonic: marker == 2,
            }),
            _ => None,
        }
    }
}
// 與 Bionic 相同，接受 PTHREAD_*_INITIALIZER。拒絕程序間共享物件。
fn install(reg: &mut Registry, p: *mut u32, kind: Kind, init: Option<u32>) -> Result<(), i32> {
    if p.is_null() || !p.is_aligned() {
        return Err(INVALID);
    }
    let key = p as usize;
    if init.is_none()
        && let Some(entry) = reg.get(&key)
    {
        return if kind.accepts(&entry.state) {
            Ok(())
        } else {
            Err(INVALID)
        };
    }
    if reg.len() >= MAX_LOCKS && !reg.contains_key(&key) {
        return Err(11);
    }
    let marker = init.unwrap_or_else(|| unsafe { *p });
    let state = kind.new_state(marker).ok_or(INVALID)?;
    if init.is_some() {
        if reg.get(&key).is_some_and(busy) {
            return Err(BUSY);
        }
        unsafe { p.write(marker) };
    }
    reg.insert(key, Entry { state, waiting: 0 });
    Ok(())
}
fn busy(entry: &Entry) -> bool {
    entry.waiting != 0
        || match &entry.state {
            State::Mutex { owner, .. } => *owner != 0,
            State::Readers { writer, readers } => *writer != 0 || !readers.is_empty(),
            State::Condition { .. } => false,
        }
}
fn destroy(p: *mut u32, kind: Kind) -> i32 {
    let mut map = LOCKS.lock().unwrap();
    if let Err(e) = install(&mut map, p, kind, None) {
        return e;
    }
    let key = p as usize;
    if busy(&map[&key]) {
        return BUSY;
    }
    map.remove(&key);
    unsafe { p.write(DEAD) };
    0
}
fn init(p: *mut u32, attr: *const c_long, kind: Kind) -> i32 {
    let value = if attr.is_null() {
        0
    } else if attr.is_aligned() {
        unsafe { *attr }
    } else {
        return INVALID;
    };
    let marker = match kind {
        Kind::Mutex if (0..=2).contains(&value) => (value as u32) << 14,
        Kind::Readers if value == 0 => 0,
        Kind::Condition if matches!(value, 0 | 2) => value as u32,
        _ => return INVALID,
    };
    install(&mut LOCKS.lock().unwrap(), p, kind, Some(marker))
        .err()
        .unwrap_or(0)
}
macro_rules! lifecycle {
    ($init:ident,$destroy:ident,$kind:ident) => {
        pub(super) extern "C" fn $init(p: *mut u32, attr: *const c_long) -> i32 {
            init(p, attr, Kind::$kind)
        }
        pub(super) extern "C" fn $destroy(p: *mut u32) -> i32 {
            destroy(p, Kind::$kind)
        }
    };
}
lifecycle!(mutex_init, mutex_destroy, Mutex);
lifecycle!(rw_init, rw_destroy, Readers);
lifecycle!(cond_init, cond_destroy, Condition);

pub(super) extern "C" fn attr_reset(p: *mut c_long) -> i32 {
    if p.is_null() || !p.is_aligned() {
        return INVALID;
    }
    unsafe {
        *p = 0;
    }
    0
}
pub(super) extern "C" fn attr_type(p: *mut c_long, ty: i32) -> i32 {
    if p.is_null() || !p.is_aligned() || !(0..=2).contains(&ty) {
        return INVALID;
    }
    unsafe {
        *p = ty as c_long;
    }
    0
}
pub(super) extern "C" fn attr_clock(p: *mut c_long, id: i32) -> i32 {
    if !matches!(id, 0 | 1) {
        return INVALID;
    }
    attr_type(p, id * 2)
}

fn acquire(p: *mut u32, kind: Kind, write: bool, nonblock: bool) -> i32 {
    let id = threads::current();
    let key = p as usize;
    let mut map = LOCKS.lock().unwrap();
    if let Err(e) = install(&mut map, p, kind, None) {
        return e;
    }
    loop {
        let entry = map.get_mut(&key).unwrap();
        match &mut entry.state {
            State::Mutex { owner, kind, depth } => {
                if *owner == 0 || (*owner == id && *kind == 1) {
                    if *depth >= 65536 {
                        return 11;
                    }
                    *owner = id;
                    *depth += 1;
                    return 0;
                }
                if *owner == id && !nonblock {
                    return DEADLOCK;
                }
            }
            State::Readers { writer, readers } => {
                if *writer == 0 {
                    if !write {
                        *readers.entry(id).or_default() += 1;
                        return 0;
                    }
                    if readers.is_empty() {
                        *writer = id;
                        return 0;
                    }
                }
                if (*writer == id || readers.contains_key(&id)) && !nonblock {
                    return DEADLOCK;
                }
            }
            _ => return INVALID,
        }
        if nonblock {
            return BUSY;
        }
        entry.waiting += 1;
        map = CHANGED.wait(map).unwrap();
        map.get_mut(&key).unwrap().waiting -= 1;
    }
}
fn release(p: *mut u32, kind: Kind) -> i32 {
    let mut map = LOCKS.lock().unwrap();
    if let Err(e) = install(&mut map, p, kind, None) {
        return e;
    }
    let id = threads::current();
    match &mut map.get_mut(&(p as usize)).unwrap().state {
        State::Mutex { owner, depth, .. } if *owner == id => {
            *depth -= 1;
            if *depth != 0 {
                return 0;
            }
            *owner = 0;
        }
        State::Readers { writer, readers } => {
            if *writer == id {
                *writer = 0;
            } else if let Some(depth) = readers.get_mut(&id) {
                *depth -= 1;
                if *depth == 0 {
                    readers.remove(&id);
                }
                if !readers.is_empty() {
                    return 0;
                }
            } else {
                return 1;
            }
        }
        _ => return 1,
    }
    CHANGED.notify_all();
    0
}
pub(super) extern "C" fn lock(p: *mut u32) -> i32 {
    acquire(p, Kind::Mutex, true, false)
}
pub(super) extern "C" fn trylock(p: *mut u32) -> i32 {
    acquire(p, Kind::Mutex, true, true)
}
pub(super) extern "C" fn unlock(p: *mut u32) -> i32 {
    release(p, Kind::Mutex)
}
pub(super) extern "C" fn rdlock(p: *mut u32) -> i32 {
    acquire(p, Kind::Readers, false, false)
}
pub(super) extern "C" fn wrlock(p: *mut u32) -> i32 {
    acquire(p, Kind::Readers, true, false)
}
pub(super) extern "C" fn tryrdlock(p: *mut u32) -> i32 {
    acquire(p, Kind::Readers, false, true)
}
pub(super) extern "C" fn trywrlock(p: *mut u32) -> i32 {
    acquire(p, Kind::Readers, true, true)
}
pub(super) extern "C" fn rw_unlock(p: *mut u32) -> i32 {
    release(p, Kind::Readers)
}

fn wake(p: *mut u32, all: bool) -> i32 {
    let mut map = LOCKS.lock().unwrap();
    if let Err(e) = install(&mut map, p, Kind::Condition, None) {
        return e;
    }
    let State::Condition { queue, .. } = &map[&(p as usize)].state else {
        return INVALID;
    };
    if all {
        queue.notify_all()
    } else {
        queue.notify_one()
    }
    0
}
pub(super) extern "C" fn signal(p: *mut u32) -> i32 {
    wake(p, false)
}
pub(super) extern "C" fn broadcast(p: *mut u32) -> i32 {
    wake(p, true)
}
pub(super) extern "C" fn wait(p: *mut u32, m: *mut u32) -> i32 {
    wait_inner(p, m, std::ptr::null())
}
pub(super) extern "C" fn timedwait(p: *mut u32, m: *mut u32, ts: *const platform::Time) -> i32 {
    if ts.is_null() || !ts.is_aligned() {
        return INVALID;
    }
    wait_inner(p, m, ts)
}
fn wait_inner(p: *mut u32, m: *mut u32, ts: *const platform::Time) -> i32 {
    let id = threads::current();
    let key = p as usize;
    let lock = m as usize;
    let mut map = LOCKS.lock().unwrap();
    if let Err(e) = install(&mut map, p, Kind::Condition, None) {
        return e;
    }
    let State::Condition { queue, monotonic } = &map[&key].state else {
        return INVALID;
    };
    let queue = queue.clone();
    let timeout = if ts.is_null() {
        None
    } else {
        let mut now = platform::Time {
            seconds: 0,
            nanos: 0,
        };
        let deadline = unsafe { &*ts };
        if !(0..1_000_000_000).contains(&deadline.nanos)
            || unsafe { platform::clock(i32::from(*monotonic), &mut now) } != 0
        {
            return INVALID;
        }
        let ns = (deadline.seconds as i128 - now.seconds as i128) * 1_000_000_000
            + deadline.nanos as i128
            - now.nanos as i128;
        Some(Duration::from_nanos(ns.clamp(0, u64::MAX as i128) as u64))
    };
    let Some(entry) = map.get_mut(&lock) else {
        return 1;
    };
    let State::Mutex { owner, depth, .. } = &mut entry.state else {
        return INVALID;
    };
    if *owner != id || *depth != 1 {
        return 1;
    }
    *owner = 0;
    *depth = 0;
    entry.waiting += 1;
    map.get_mut(&key).unwrap().waiting += 1;
    CHANGED.notify_all();
    // 釋放使用者鎖與加入條件佇列共用同一把登記鎖，避免遺失喚醒。
    let result = if let Some(duration) = timeout {
        let (guard, deadline) = queue.wait_timeout(map, duration).unwrap();
        map = guard;
        if deadline.timed_out() { TIMEOUT } else { 0 }
    } else {
        map = queue.wait(map).unwrap();
        0
    };
    map.get_mut(&key).unwrap().waiting -= 1;
    loop {
        let entry = map.get_mut(&lock).unwrap();
        let State::Mutex { owner, depth, .. } = &mut entry.state else {
            return INVALID;
        };
        if *owner == 0 {
            *owner = id;
            *depth = 1;
            entry.waiting -= 1;
            return result;
        }
        map = CHANGED.wait(map).unwrap();
    }
}
