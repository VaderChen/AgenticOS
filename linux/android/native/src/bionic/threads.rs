//! 每個工作程序有自己的執行緒編號、資料鍵和同步表。APK 看不到主機 pthread_t。
//! Linux 在讀取 APK 前就建好原生執行緒，同步套用 seccomp，禁止 APK 自行建立程序。
use super::*;
use std::{
    cell::Cell,
    sync::{Condvar, Mutex},
};

thread_local! {
    static CURRENT:Cell<usize>=const{Cell::new(1)};
    static VALUES:RefCell<[(u32,usize);128]>=const{RefCell::new([(0,0);128])};
}
pub(crate) extern "C" fn current() -> usize {
    CURRENT.get()
}
pub(super) extern "C" fn equal(a: usize, b: usize) -> i32 {
    (a == b).into()
}

#[derive(Clone, Copy, Default)]
struct Key {
    used: bool,
    generation: u32,
    destructor: Option<Finalizer>,
}
static KEYS: Mutex<[Key; 128]> = Mutex::new(
    [Key {
        used: false,
        generation: 0,
        destructor: None,
    }; 128],
);
pub(super) extern "C" fn key_create(out: *mut i32, destructor: Option<Finalizer>) -> i32 {
    if out.is_null() || !out.is_aligned() {
        return 22;
    }
    let mut keys = KEYS.lock().unwrap();
    let Some((i, key)) = keys.iter_mut().enumerate().find(|(_, k)| !k.used) else {
        return 11;
    };
    key.generation = key.generation.wrapping_add(1).max(1);
    key.used = true;
    key.destructor = destructor;
    unsafe {
        *out = i as i32;
    }
    0
}
pub(super) extern "C" fn key_delete(index: i32) -> i32 {
    let mut keys = KEYS.lock().unwrap();
    let Some(key) = keys.get_mut(index as usize).filter(|k| k.used) else {
        return 22;
    };
    key.used = false;
    key.destructor = None;
    0
}
pub(super) extern "C" fn setspecific(index: i32, value: *const c_void) -> i32 {
    let keys = KEYS.lock().unwrap();
    let Some(key) = keys.get(index as usize).filter(|k| k.used) else {
        return 22;
    };
    VALUES.with_borrow_mut(|values| values[index as usize] = (key.generation, value as usize));
    0
}
pub(super) extern "C" fn getspecific(index: i32) -> *const c_void {
    let keys = KEYS.lock().unwrap();
    let Some(key) = keys.get(index as usize).filter(|k| k.used) else {
        return std::ptr::null();
    };
    let (generation, value) = VALUES.with_borrow(|values| values[index as usize]);
    if generation == key.generation {
        value as *const c_void
    } else {
        std::ptr::null()
    }
}

static ONCE: Mutex<()> = Mutex::new(());
static INITIALIZED: Condvar = Condvar::new();
pub(super) extern "C" fn once(state: *mut i32, init: unsafe extern "C" fn()) -> i32 {
    if state.is_null() || !state.is_aligned() {
        return 22;
    }
    let mut guard = ONCE.lock().unwrap();
    loop {
        match unsafe { *state } {
            0 => {
                unsafe {
                    *state = 1;
                }
                drop(guard);
                unsafe { init() }
                let _guard = ONCE.lock().unwrap();
                unsafe {
                    *state = 2;
                }
                INITIALIZED.notify_all();
                return 0;
            }
            1 => guard = INITIALIZED.wait(guard).unwrap(),
            2 => return 0,
            _ => return 22,
        }
    }
}

#[cfg(target_pointer_width = "64")]
pub(crate) mod pool {
    use super::*;
    use std::{
        collections::{HashMap, VecDeque},
        ops::Range,
        sync::{LazyLock, OnceLock},
    };

    pub(crate) const LIMIT: usize = 4;
    static CODE: OnceLock<Vec<Range<usize>>> = OnceLock::new();
    static CHANGED: Condvar = Condvar::new();
    static POOL: LazyLock<Mutex<Pool>> = LazyLock::new(|| {
        Mutex::new(Pool {
            next: 2,
            ..Default::default()
        })
    });
    #[derive(Default)]
    struct Pool {
        next: usize,
        ready: usize,
        running: std::collections::HashSet<usize>,
        requests: VecDeque<(usize, usize, usize)>,
        handles: HashMap<usize, Handle>,
    }
    #[derive(Default)]
    struct Handle {
        joined: bool,
        result: Option<usize>,
    }

    const MAX_GUARD: usize = 1024 * 1024;
    unsafe extern "C" {
        fn pthread_attr_setguardsize(attr: *mut libc::pthread_attr_t, bytes: usize) -> i32;
    }
    extern "C" fn worker_entry(arg: *mut c_void) -> *mut c_void {
        worker(arg as usize)
    }
    fn check(rc: i32) -> std::io::Result<()> {
        if rc == 0 {
            Ok(())
        } else {
            Err(std::io::Error::from_raw_os_error(rc))
        }
    }
    pub(crate) fn prepare() -> std::io::Result<()> {
        crate::tls::register(0);
        // 保護區由主機 pthread 配置，不能以縮小或忽略客體要求取代。
        unsafe {
            let mut config = std::mem::MaybeUninit::<libc::pthread_attr_t>::uninit();
            let attr = config.as_mut_ptr();
            check(libc::pthread_attr_init(attr))?;
            let result = (|| -> std::io::Result<()> {
                check(libc::pthread_attr_setstacksize(attr, MAX_STACK))?;
                check(pthread_attr_setguardsize(attr, MAX_GUARD))?;
                check(libc::pthread_attr_setdetachstate(
                    attr,
                    libc::PTHREAD_CREATE_DETACHED,
                ))?;
                for slot in 1..=LIMIT {
                    let mut id = std::mem::MaybeUninit::<libc::pthread_t>::uninit();
                    check(libc::pthread_create(
                        id.as_mut_ptr(),
                        attr,
                        worker_entry,
                        slot as *mut c_void,
                    ))?;
                }
                Ok(())
            })();
            check(libc::pthread_attr_destroy(attr))?;
            result?;
        }
        let mut pool = POOL.lock().unwrap();
        while pool.ready < LIMIT {
            pool = CHANGED.wait(pool).unwrap();
        }
        Ok(())
    }
    pub(crate) fn enable(executable: Vec<Range<usize>>) -> anyhow::Result<()> {
        anyhow::ensure!(CODE.set(executable).is_ok(), "助手不可重設原生執行範圍");
        Ok(())
    }
    // 客體的清理節點屬於呼叫端堆疊，不能把它交給主機 pthread。
    #[repr(C)]
    #[derive(Clone, Copy)]
    pub(crate) struct Cleanup {
        previous: *mut Cleanup,
        function: usize,
        argument: *mut c_void,
    }
    thread_local! {
        static CLEANUPS:RefCell<Vec<(*mut Cleanup,Cleanup)>>=const{RefCell::new(Vec::new())};
    }
    pub(crate) extern "C" fn cleanup_push(
        node: *mut Cleanup,
        function: usize,
        argument: *mut c_void,
    ) {
        if node.is_null() || !node.is_aligned() {
            fail()
        }
        CLEANUPS.with_borrow_mut(|stack| {
            if stack.len() >= 1024 {
                fail()
            }
            let previous = stack.last().map_or(std::ptr::null_mut(), |entry| entry.0);
            let record = Cleanup {
                previous,
                function,
                argument,
            };
            unsafe { node.write(record) };
            stack.push((node, record));
        });
    }
    pub(crate) extern "C" fn cleanup_pop(node: *mut Cleanup, execute: i32) {
        let Some((expected, record)) = CLEANUPS.with_borrow_mut(Vec::pop) else {
            fail()
        };
        if node != expected {
            fail()
        }
        if execute != 0 && record.function != 0 {
            if !valid_entry(record.function) {
                fail()
            }
            let callback: Finalizer = unsafe { std::mem::transmute(record.function) };
            unsafe { callback(record.argument) };
        }
    }
    fn valid_entry(entry: usize) -> bool {
        CODE.get()
            .is_some_and(|code| code.iter().any(|r| r.contains(&entry)))
            && (!cfg!(target_arch = "aarch64") || entry.is_multiple_of(4))
    }
    fn cleanup() {
        for _ in 0..4 {
            let mut called = false;
            for i in 0..128 {
                let (generation, value) =
                    VALUES.with_borrow_mut(|values| std::mem::take(&mut values[i]));
                if value == 0 {
                    continue;
                }
                let key = KEYS.lock().unwrap()[i];
                if key.used
                    && generation == key.generation
                    && let Some(callback) = key.destructor
                {
                    unsafe {
                        callback(value as *mut c_void);
                    }
                    called = true;
                }
            }
            if !called {
                break;
            }
        }
        CLEANUPS.with_borrow_mut(Vec::clear);
        VALUES.with_borrow_mut(|v| v.fill((0, 0)));
    }
    fn worker(slot: usize) -> ! {
        crate::tls::register(slot);
        let mut pool = POOL.lock().unwrap();
        pool.ready += 1;
        CHANGED.notify_all();
        loop {
            while pool.requests.is_empty() {
                pool = CHANGED.wait(pool).unwrap();
            }
            let (id, entry, data) = pool.requests.pop_front().unwrap();
            drop(pool);
            CURRENT.set(id);
            crate::tls::reset(slot);
            super::super::linker::reset();
            super::super::process::reset();
            super::super::locale::uselocale(usize::MAX);
            unsafe {
                *platform::errno() = 0;
            }
            dynasmrt::cache_control::prepare_for_execution(&[]);
            let func: unsafe extern "C" fn(*mut c_void) -> *mut c_void =
                unsafe { std::mem::transmute(entry) };
            let result = unsafe { func(data as *mut c_void) } as usize;
            cleanup();
            pool = POOL.lock().unwrap();
            pool.running.remove(&id);
            if let Some(handle) = pool.handles.get_mut(&id) {
                handle.result = Some(result);
            }
            CHANGED.notify_all();
        }
    }

    #[repr(C)]
    pub(crate) struct Attributes {
        flags: u32,
        base: usize,
        stack: usize,
        guard: usize,
        policy: i32,
        priority: i32,
        reserved: [u8; 16],
    }
    const DETACHED: u32 = 1;
    const INHERIT: u32 = 4;
    const EXPLICIT: u32 = 8;
    const MAX_STACK: usize = 2 * 1024 * 1024;

    pub(crate) extern "C" fn init(p: *mut Attributes) -> i32 {
        if p.is_null() || !p.is_aligned() {
            return 22;
        }
        unsafe {
            p.write(Attributes {
                flags: 0,
                base: 0,
                stack: 1024 * 1024,
                guard: platform::pagesize() as usize,
                policy: 0,
                priority: 0,
                reserved: [0; 16],
            })
        };
        0
    }
    pub(crate) extern "C" fn destroy(p: *mut Attributes) -> i32 {
        if p.is_null() || !p.is_aligned() {
            return 22;
        }
        unsafe { p.write_bytes(0x42, 1) };
        0
    }
    fn update(p: *mut Attributes, f: impl FnOnce(&mut Attributes) -> i32) -> i32 {
        if p.is_null() || !p.is_aligned() {
            return 22;
        }
        f(unsafe { &mut *p })
    }
    fn query<T>(p: *const Attributes, out: *mut T, f: impl FnOnce(&Attributes) -> T) -> i32 {
        if p.is_null() || !p.is_aligned() || out.is_null() || !out.is_aligned() {
            return 22;
        }
        unsafe { out.write(f(&*p)) };
        0
    }
    pub(crate) extern "C" fn setdetachstate(p: *mut Attributes, x: i32) -> i32 {
        if !matches!(x, 0 | 1) {
            return 22;
        }
        update(p, |a| {
            a.flags = a.flags & !DETACHED | x as u32;
            0
        })
    }
    pub(crate) extern "C" fn getdetachstate(p: *const Attributes, x: *mut i32) -> i32 {
        query(p, x, |a| (a.flags & DETACHED) as i32)
    }
    pub(crate) extern "C" fn setinheritsched(p: *mut Attributes, x: i32) -> i32 {
        let flag = match x {
            0 => EXPLICIT,
            1 => INHERIT,
            _ => return 22,
        };
        update(p, |a| {
            a.flags = a.flags & !(INHERIT | EXPLICIT) | flag;
            0
        })
    }
    pub(crate) extern "C" fn getinheritsched(p: *const Attributes, x: *mut i32) -> i32 {
        query(p, x, |a| {
            i32::from(a.flags & INHERIT != 0 || (a.flags & EXPLICIT == 0 && a.policy == 0))
        })
    }
    pub(crate) extern "C" fn setscope(p: *mut Attributes, x: i32) -> i32 {
        update(p, |_| match x {
            0 => 0,
            1 => 95,
            _ => 22,
        })
    }
    pub(crate) extern "C" fn getscope(p: *const Attributes, x: *mut i32) -> i32 {
        query(p, x, |_| 0)
    }
    pub(crate) extern "C" fn setschedparam(p: *mut Attributes, x: *const i32) -> i32 {
        if x.is_null() || !x.is_aligned() {
            return 22;
        }
        let priority = unsafe { *x };
        update(p, |a| {
            a.priority = priority;
            0
        })
    }
    pub(crate) extern "C" fn getschedparam(p: *const Attributes, x: *mut i32) -> i32 {
        query(p, x, |a| a.priority)
    }
    pub(crate) extern "C" fn getstack(
        p: *const Attributes,
        base: *mut usize,
        size: *mut usize,
    ) -> i32 {
        if size.is_null() || !size.is_aligned() {
            return 22;
        }
        query(p, base, |a| {
            unsafe { size.write(a.stack) };
            a.base
        })
    }
    pub(crate) extern "C" fn setstacksize(p: *mut Attributes, x: usize) -> i32 {
        if x < 16384 {
            return 22;
        }
        update(p, |a| {
            a.stack = x;
            0
        })
    }
    pub(crate) extern "C" fn getstacksize(p: *const Attributes, x: *mut usize) -> i32 {
        query(p, x, |a| a.stack)
    }
    pub(crate) extern "C" fn setguardsize(p: *mut Attributes, x: usize) -> i32 {
        update(p, |a| {
            a.guard = x;
            0
        })
    }
    pub(crate) extern "C" fn getguardsize(p: *const Attributes, x: *mut usize) -> i32 {
        query(p, x, |a| a.guard)
    }
    pub(crate) extern "C" fn setschedpolicy(p: *mut Attributes, x: i32) -> i32 {
        update(p, |a| {
            a.policy = x;
            0
        })
    }
    pub(crate) extern "C" fn getschedpolicy(p: *const Attributes, x: *mut i32) -> i32 {
        query(p, x, |a| a.policy)
    }
    pub(crate) extern "C" fn create(
        out: *mut usize,
        attr: *const Attributes,
        entry: usize,
        data: usize,
    ) -> i32 {
        if out.is_null() || !out.is_aligned() {
            return 22;
        }
        if !valid_entry(entry) {
            return 22;
        }
        let detached = if attr.is_null() {
            false
        } else {
            if !attr.is_aligned() {
                return 22;
            }
            let attr = unsafe { &*attr };
            if attr.base != 0
                || !(16384..=MAX_STACK).contains(&attr.stack)
                || attr.guard > MAX_GUARD
                || attr.policy != 0
                || attr.priority != 0
                || attr.flags & !(DETACHED | INHERIT | EXPLICIT) != 0
                || attr.flags & (INHERIT | EXPLICIT) == (INHERIT | EXPLICIT)
            {
                return 95;
            }
            attr.flags & DETACHED != 0
        };
        let mut pool = POOL.lock().unwrap();
        if pool.running.len() >= LIMIT || pool.handles.len() >= 128 || pool.next == usize::MAX {
            return 11;
        }
        let id = pool.next;
        pool.next += 1;
        if !detached {
            pool.handles.insert(id, Handle::default());
        }
        pool.running.insert(id);
        unsafe {
            *out = id;
        }
        pool.requests.push_back((id, entry, data));
        CHANGED.notify_all();
        0
    }
    // 助手的客體排程僅提供一般策略，不能修改主機的優先序。
    fn live(id: usize) -> bool {
        id == 1 || POOL.lock().unwrap().running.contains(&id)
    }
    pub(crate) extern "C" fn sched_get(id: usize, policy: *mut i32, param: *mut i32) -> i32 {
        if !live(id) {
            return 3;
        }
        if policy.is_null() || !policy.is_aligned() || param.is_null() || !param.is_aligned() {
            return 22;
        }
        unsafe {
            policy.write(0);
            param.write(0)
        };
        0
    }
    pub(crate) extern "C" fn sched_set(id: usize, policy: i32, param: *const i32) -> i32 {
        if !live(id) {
            return 3;
        }
        if param.is_null() || !param.is_aligned() {
            return 22;
        }
        match (policy, unsafe { param.read() }) {
            (0, 0) => 0,
            (1 | 2, 1..=99) | (3 | 5, 0) => 1,
            _ => 22,
        }
    }
    pub(crate) extern "C" fn probe(id: usize, signal: i32) -> i32 {
        if !(0..=64).contains(&signal) {
            return 22;
        }
        if !live(id) {
            return 3;
        }
        if signal != 0 {
            return 95;
        }
        0
    }
    pub(crate) extern "C" fn join(id: usize, result: *mut usize) -> i32 {
        if !result.is_null() && !result.is_aligned() {
            return 22;
        }
        if id == current() {
            return 35;
        }
        let mut pool = POOL.lock().unwrap();
        let Some(handle) = pool.handles.get_mut(&id) else {
            return 3;
        };
        if handle.joined {
            return 22;
        }
        handle.joined = true;
        loop {
            if let Some(value) = pool.handles[&id].result {
                pool.handles.remove(&id);
                if !result.is_null() {
                    unsafe {
                        *result = value;
                    }
                }
                return 0;
            }
            pool = CHANGED.wait(pool).unwrap();
        }
    }
    pub(crate) extern "C" fn detach(id: usize) -> i32 {
        let mut pool = POOL.lock().unwrap();
        let Some(handle) = pool.handles.get(&id) else {
            return 3;
        };
        if handle.joined {
            return 22;
        }
        pool.handles.remove(&id);
        0
    }
}
