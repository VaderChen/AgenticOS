//! 依 RustyDroid 的 jlocks 與 intrinsics 改寫。所有工作共用一條 UI 執行緒。
//! 背景工作可在 DEX 呼叫點暫停，主迴圈依期限、許可或中斷恢復。
use super::*;
use std::time::{Duration, Instant};
const WAIT_LIMIT: usize = 128;
pub(super) const MARKABLE: &str = "Ljava/util/concurrent/atomic/AtomicMarkableReference;";
pub(super) const STAMPED: &str = "Ljava/util/concurrent/atomic/AtomicStampedReference;";
const REFERENCES: &str = "Ljava/util/concurrent/atomic/AtomicReferenceArray;";
const OWNABLE: &str = "Ljava/util/concurrent/locks/AbstractOwnableSynchronizer;";
const LOCK_CONDITION: &str = "Ljava/util/concurrent/locks/Condition;";
const LOCK: &str = "Ljava/util/concurrent/locks/ReentrantLock;";
const RW: &str = "Ljava/util/concurrent/locks/ReentrantReadWriteLock;";
const READ: &str = "Ljava/util/concurrent/locks/ReentrantReadWriteLock$ReadLock;";
const WRITE: &str = "Ljava/util/concurrent/locks/ReentrantReadWriteLock$WriteLock;";
pub(super) const DEQUE: &str = "Ljava/util/concurrent/ConcurrentLinkedDeque;";
pub(super) const BLOCKING_DEQUE: &str = "Ljava/util/concurrent/LinkedBlockingDeque;";
pub(super) const LINKED: &str = "Ljava/util/concurrent/ConcurrentLinkedQueue;";
pub(super) const SYNC_QUEUE: &str = "Ljava/util/concurrent/SynchronousQueue;";
pub(super) const ARRAY_QUEUE: &str = "Ljava/util/concurrent/ArrayBlockingQueue;";
pub(super) const PRIORITY_BLOCKING: &str = "Ljava/util/concurrent/PriorityBlockingQueue;";
pub(super) const BLOCKING: &str = "Ljava/util/concurrent/LinkedBlockingQueue;";
pub(super) const ADAPTER: &str = "Ljava/util/concurrent/Executors$RunnableAdapter;";
pub(super) const ABSTRACT_EXEC: &str = "Ljava/util/concurrent/AbstractExecutorService;";
pub(super) const SERVICE: &str = "Ljava/util/concurrent/ExecutorService;";
pub(super) const TIMED_SERVICE: &str = "Ljava/util/concurrent/ScheduledExecutorService;";
const EXEC: &str = "Ljava/util/concurrent/Executors;";
pub(super) const SCHEDULER: &str = "Ljava/util/concurrent/ScheduledThreadPoolExecutor;";
pub(super) const DELAYED: &str =
    "Ljava/util/concurrent/ScheduledThreadPoolExecutor$ScheduledFutureTask;";
pub(super) const ABORT: &str = "Ljava/util/concurrent/ThreadPoolExecutor$AbortPolicy;";
pub(super) const DISCARD: &str = "Ljava/util/concurrent/ThreadPoolExecutor$DiscardPolicy;";
pub(super) const OLDEST: &str = "Ljava/util/concurrent/ThreadPoolExecutor$DiscardOldestPolicy;";
pub(super) const CALLER: &str = "Ljava/util/concurrent/ThreadPoolExecutor$CallerRunsPolicy;";
const REJECT: &str = "Ljava/util/concurrent/RejectedExecutionHandler;";
const REJECT_SIG: &str = "(Ljava/lang/Runnable;Ljava/util/concurrent/ThreadPoolExecutor;)V";
const POOL: &str = "Ljava/util/concurrent/ThreadPoolExecutor;";
pub(super) const FUTURE: &str = "Ljava/util/concurrent/FutureTask;";
const THREAD: &str = "Ljava/lang/Thread;";
pub(super) const SEMAPHORE: &str = "Ljava/util/concurrent/Semaphore;";
pub(super) const LATCH: &str = "Ljava/util/concurrent/CountDownLatch;";
pub(super) const CONDITION: &str = "Landroid/os/ConditionVariable;";
const SUPPORT: &str = "Ljava/util/concurrent/locks/LockSupport;";

#[derive(Clone, Copy, Debug)]
enum WaitFor {
    Park(u32),
    Sleep,
    ClockSleep,
    Condition(u32),
    Latch(u32),
    Future(u32),
    Batch(u32),
    Reference(u32),
    Queue(u32, u32),
    Monitor(u32),
    Object(u32, usize, u32, bool),
    Acquire(u32, bool),
    Looper(u32),
    Join(u32),
    Permits(u32, i32),
}
impl WaitFor {
    fn blocker(self) -> u32 {
        if let Self::Park(id) = self { id } else { 0 }
    }
}

// 僅供編譯器沿呼叫鏈送回排程器，不會被 Java catch 攔截。
#[derive(Debug)]
pub(super) struct Waiting {
    until: Option<Instant>,
    reason: WaitFor,
    stack: Vec<native::SavedCall>,
}
impl std::fmt::Display for Waiting {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str("等待背景工作喚醒")
    }
}
impl std::error::Error for Waiting {}
#[derive(Debug)]
pub(super) enum Completion {
    Async(u32),
    Future(u32),
    Fixed(u32),
}
impl Waiting {
    pub(super) fn completion(&mut self, next: Completion) -> Result<()> {
        let frame = self.stack.last_mut().context("背景工作缺少返回點")?;
        ensure!(frame.completions.len() < 64, "背景工作返回點過多");
        frame.completions.push(next);
        Ok(())
    }
    pub(super) fn save(&mut self, frame: &native::Frame, site: usize) -> Result<()> {
        let key = frame.app.call_stack.last().context("缺少暫停中的方法")?;
        ensure!(self.stack.len() < MAX_CALL_DEPTH, "等待堆疊太深");
        self.stack.push(native::SavedCall {
            completions: Vec::new(),
            key: key.clone(),
            site,
            registers: Box::new(frame.r),
        });
        Ok(())
    }
    fn size(&self) -> usize {
        self.stack
            .iter()
            .map(|f| {
                std::mem::size_of::<native::SavedCall>()
                    + std::mem::size_of_val(&*f.registers)
                    + std::mem::size_of_val(f.completions.as_slice())
                    + f.key.name.len()
                    + f.key.owner.len()
                    + f.key.sig.len()
            })
            .sum()
    }
    fn wake(&self, app: &App, id: u32, now: Instant) -> Option<Instant> {
        let state = &app.threads[&id];
        let ready = match self.reason {
            WaitFor::Park(_) => state.interrupted || state.permit,
            WaitFor::Sleep => state.interrupted,
            WaitFor::ClockSleep => false,
            WaitFor::Looper(key) => return app.loops.get(&key)?.wake(now),
            WaitFor::Permits(key, count) => state.interrupted || app.can_acquire(key, id, count),
            WaitFor::Join(key) => state.interrupted || app.threads.get(&key)?.done,
            WaitFor::Monitor(object) => !app.monitors.contains_key(&object),
            WaitFor::Acquire(key, catch) => {
                (catch && state.interrupted) || app.objects[key as usize].items[0] == 0
            }
            WaitFor::Object(key, _, lock, _) => {
                if app.wait_lock_busy(key, lock) {
                    return None;
                }
                state.interrupted || state.wait_object.is_none()
            }
            WaitFor::Queue(key, value) => state.interrupted || app.queue_ready(key, value),
            WaitFor::Reference(key) => {
                state.interrupted || !app.objects[key as usize].items.is_empty()
            }
            WaitFor::Condition(key) => app.objects[key as usize].scalar != 0,
            WaitFor::Batch(key) => state.interrupted || app.all_finished(key),
            WaitFor::Future(key) => state.interrupted || app.objects[key as usize].scalar >= 2,
            WaitFor::Latch(key) => state.interrupted || app.objects[key as usize].scalar == 0,
        };
        if ready { Some(now) } else { self.until }
    }
}

#[derive(Clone, Copy)]
pub(super) struct Pool {
    core: u32,
    max: u32,
    active: u32,
    queue: u32,
    factory: u32,
    keep_alive: u64,
    timeout: bool,
    remove_cancelled: bool,
}

pub(super) struct Periodic {
    pool: u32,
    interval: Duration,
    // 固定頻率由上一次計畫時間推算，固定延遲則從工作結束時起算。
    planned: Option<Instant>,
}

pub(super) enum Task {
    Async(u32, u32, bool),
    Alarm(u32, i64),
    Service(u32),
    FileEvent(u32, u32, u32),
    FrameAvailable(u32, u32, u32),
    Codec(u32, u32, u32),
    PixelsCopied(u32, u32, u32),
    Network(u32, u32, u32),
    ResultReceived(u32, u32, u32, u32),
    Accounts(u32, u32, u32),
    AccountResult(u32, u32, u32),
    Importance(u32, u32, u32),
    AudioAdded(u32, u32, u32),
    AudioFocus(u32, u32, i32),
    Media(u32, super::media_session::Event),
    Broadcast(u32, u32, u32),
    Ordered(u32, u32),
    Suggestion(u32, u32, u32),
    Preference(u32, u32, u32),
    Post(u32, u32),
    Message {
        handler: u32,
        what: u32,
        id: u32,
        token: u32,
        callback: u32,
    },
    Content {
        handler: u32,
        observer: u32,
        own: u32,
        uri: u32,
    },
    Start(u32),
    // 沒有綁定 UI Looper 的傳輸工作，可在消費端同步等候資料時推進。
    Transport(u32),
}
impl Task {
    // Handler 將 Runnable 視為 what=0 的訊息。token 和回呼都按物件身分比對。
    pub(super) fn matches_message(
        &self,
        handler: u32,
        code: Option<u32>,
        object: u32,
        runnable: Option<u32>,
    ) -> bool {
        let (target, what, token, callback) = match *self {
            Self::Message {
                handler,
                what,
                token,
                callback,
                ..
            } => (handler, what, token, callback),
            Self::Post(target, id) => (target, 0, 0, id),
            Self::FrameAvailable(target, _, _)
            | Self::ResultReceived(target, _, _, _)
            | Self::Codec(target, _, _)
            | Self::PixelsCopied(target, _, _)
            | Self::Media(target, _)
            | Self::AudioFocus(target, _, _)
            | Self::AudioAdded(target, _, _)
            | Self::Broadcast(target, _, _)
            | Self::Content {
                handler: target, ..
            } => (target, 0, 0, 0),
            _ => return false,
        };
        target == handler
            && code.is_none_or(|c| c == what)
            && (object == 0 || token == object)
            && runnable.is_none_or(|cb| cb != 0 && callback == cb)
    }
}
#[derive(Default)]
pub(super) struct ThreadState {
    group: u32,
    started: bool,
    done: bool,
    daemon: bool,
    interrupted: bool,
    wait_object: Option<(u32, u32, Option<Instant>)>,
    permit: bool,
    handler: u32,
    priority: u32,
    nice: i32,
    handler_loop: u32,
    outer_loop: Option<Waiting>,
    pool: u32,
    pool_task: u32,
    loader: u32,
    pub(super) traffic_tag: Option<u32>,
    pub(super) egl_error: Option<u32>,
    // 僅為當前工作執行緒的流量歸屬標記，不變更程序、Binder 或主機身分。
    pub(super) traffic_uid: Option<u32>,
    locals: HashMap<u32, u32>,
}
impl App {
    // 兩個欄位在同一次 API 派送中讀寫，中間不會切換 DEX 工作。只比對參照身分。
    pub(super) fn atomic_pair(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少原子參照")?;
        let marked = m.owner == MARKABLE;
        let obj = self.obj(id)?;
        let (reference, tag) = (obj.listener, obj.scalar as u32);
        let (next, value, result) = match (m.name.as_str(), m.sig.as_str(), rest) {
            ("getReference", "()Ljava/lang/Object;", []) => return Ok(reference),
            ("isMarked", "()Z", []) if marked => return Ok(tag),
            ("getStamp", "()I", []) if !marked => return Ok(tag),
            ("get", sig, [holder])
                if sig
                    == if marked {
                        "([Z)Ljava/lang/Object;"
                    } else {
                        "([I)Ljava/lang/Object;"
                    } =>
            {
                if *holder == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少原子參照標記陣列");
                }
                let arr = self.obj_mut(*holder)?;
                ensure!(
                    arr.ty == if marked { "[Z" } else { "[I" },
                    "原子參照標記陣列型別錯誤"
                );
                let Some(first) = arr.items.first_mut() else {
                    return self.exception(
                        "Ljava/lang/ArrayIndexOutOfBoundsException;",
                        "標記陣列是空的",
                    );
                };
                *first = tag;
                return Ok(reference);
            }
            ("<init>" | "set", sig, [next, value])
                if sig
                    == if marked {
                        "(Ljava/lang/Object;Z)V"
                    } else {
                        "(Ljava/lang/Object;I)V"
                    } =>
            {
                (*next, *value, 0)
            }
            ("compareAndSet" | "weakCompareAndSet", sig, [expected, next, old, value])
                if sig
                    == if marked {
                        "(Ljava/lang/Object;Ljava/lang/Object;ZZ)Z"
                    } else {
                        "(Ljava/lang/Object;Ljava/lang/Object;II)Z"
                    } =>
            {
                if *expected != reference || *old != tag {
                    return Ok(0);
                }
                (*next, *value, 1)
            }
            (op, sig, [expected, value])
                if (op, sig)
                    == if marked {
                        ("attemptMark", "(Ljava/lang/Object;Z)Z")
                    } else {
                        ("attemptStamp", "(Ljava/lang/Object;I)Z")
                    } =>
            {
                if *expected != reference {
                    return Ok(0);
                }
                (reference, *value, 1)
            }
            _ => bail!("不支援的原子參照操作 {}{}", m.name, m.sig),
        };
        let obj = self.obj_mut(id)?;
        obj.listener = next;
        obj.scalar = u64::from(if marked { u32::from(value != 0) } else { value });
        Ok(result)
    }
    fn schedule_ns(at: Instant) -> u64 {
        static BASE: std::sync::OnceLock<Instant> = std::sync::OnceLock::new();
        let base = *BASE.get_or_init(Instant::now);
        if at >= base {
            (at - base).as_nanos() as u64
        } else {
            0u64.wrapping_sub((base - at).as_nanos() as u64)
        }
    }
    pub(super) fn remaining_delay(&mut self, args: &[u32]) -> Result<u64> {
        let [id, unit] = *args else {
            bail!("缺少排程時間單位")
        };
        if unit == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少時間單位");
        }
        let due = self
            .obj(id)?
            .fields
            .get(&Member::new(DELAYED, "time", "J"))
            .context("排程缺少期限")?;
        let ns = due.wrapping_sub(Self::schedule_ns(Instant::now())) as i64;
        Ok((ns / self.time_unit_ns(unit)? as i64) as u64)
    }
    pub(super) fn keep_alive_time(&mut self, args: &[u32]) -> Result<u64> {
        let [pool, unit] = args else {
            bail!("缺少閒置時間參數")
        };
        if *unit == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少時間單位");
        }
        Ok(self.pools.get(pool).context("缺少執行緒池")?.keep_alive / self.time_unit_ns(*unit)?)
    }
    pub(super) fn time_unit_ns(&self, unit: u32) -> Result<u64> {
        let obj = self.obj(unit)?;
        ensure!(obj.ty == "Ljava/util/concurrent/TimeUnit;", "需要時間單位");
        [
            1,
            1_000,
            1_000_000,
            1_000_000_000,
            60_000_000_000,
            3_600_000_000_000,
            86_400_000_000_000,
        ]
        .get(obj.scalar as usize)
        .copied()
        .context("時間單位無效")
    }
    // APK 的工作由單一佇列驅動。查詢與條件更新間不會派送另一個工作。
    pub(super) fn concurrent_map(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少 ConcurrentHashMap")?;
        let name = m.name.as_str();
        if matches!(
            name,
            "get" | "put" | "remove" | "containsKey" | "putIfAbsent" | "replace" | "getOrDefault"
        ) && (params.first() == Some(&0)
            || matches!(name, "put" | "putIfAbsent" | "replace") && params.contains(&0))
        {
            return self.exception(
                "Ljava/lang/NullPointerException;",
                "ConcurrentHashMap 不接受空鍵或空值",
            );
        }
        if name == "<init>" && !matches!(m.sig.as_str(), "()V" | "(I)V" | "(IF)V") {
            bail!("尚未支援此並行集合建構子")
        }
        let map = "Ljava/util/HashMap;";
        match (name, m.sig.as_str(), params) {
            (
                "putIfAbsent" | "replace" | "getOrDefault",
                "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;",
                [key, value],
            ) => {
                let prev = self.api(
                    &Member::new(map, "get", "(Ljava/lang/Object;)Ljava/lang/Object;"),
                    &[id, *key],
                )?;
                if name == "getOrDefault" {
                    return Ok(if prev == 0 { *value } else { prev });
                }
                if (name == "putIfAbsent") == (prev == 0) {
                    self.api(&Member::new(map, "put", &m.sig), args)?;
                }
                Ok(prev)
            }
            (
                "replace",
                "(Ljava/lang/Object;Ljava/lang/Object;Ljava/lang/Object;)Z",
                [key, old, new],
            ) => {
                let prev = self.api(
                    &Member::new(map, "get", "(Ljava/lang/Object;)Ljava/lang/Object;"),
                    &[id, *key],
                )?;
                if !self.equal(prev, *old) {
                    return Ok(0);
                }
                self.api(
                    &Member::new(
                        map,
                        "put",
                        "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;",
                    ),
                    &[id, *key, *new],
                )?;
                Ok(1)
            }
            (
                "get" | "put" | "remove" | "containsKey" | "size" | "isEmpty" | "clear"
                | "entrySet" | "values" | "equals" | "<init>",
                _,
                _,
            ) => self.api(&Member::new(map, name, &m.sig), args),
            _ => bail!("尚未支援此並行集合操作"),
        }
    }
    pub(super) fn main_thread(&mut self) -> Result<u32> {
        if self.thread == 0 {
            self.package_loader()?;
            let system = self.named("Ljava/lang/ThreadGroup;", "system")?;
            self.thread_group = self.named("Ljava/lang/ThreadGroup;", "main")?;
            self.obj_mut(self.thread_group)?.base_context = system;
            let main = self.thread_group;
            self.obj_mut(system)?.items.push(main);
            self.thread = self.named(THREAD, "main")?;
            self.threads.insert(
                self.thread,
                ThreadState {
                    group: self.thread_group,
                    started: true,
                    priority: 5,
                    loader: self.class_loader,
                    ..Default::default()
                },
            );
        }
        Ok(self.thread)
    }
    // Android 的 nice 值只套用到工作階段的邏輯執行緒，不能直接調整主機。
    pub(super) fn android_priority(&mut self, tid: u32, priority: Option<i32>) -> Result<u32> {
        let main = self.main_thread()?;
        let pid = std::process::id();
        let id = if tid == 0 {
            self.current_thread()?
        } else if tid == pid {
            main
        } else {
            tid.checked_sub(pid).filter(|id| *id != main).unwrap_or(0)
        };
        let Some(state) = self.threads.get_mut(&id).filter(|s| s.started && !s.done) else {
            return self.exception("Ljava/lang/IllegalArgumentException;", "執行緒不存在");
        };
        if let Some(value) = priority {
            state.nice = value.clamp(-20, 19);
            return Ok(0);
        }
        Ok(state.nice as u32)
    }
    pub fn current_thread(&mut self) -> Result<u32> {
        if self.running_thread != 0 {
            Ok(self.running_thread)
        } else {
            self.main_thread()
        }
    }
    pub(super) fn thread_local(&mut self, name: &str, args: &[u32]) -> Result<u32> {
        let key = *args.first().context("缺少 ThreadLocal")?;
        self.obj(key)?;
        let id = self.current_thread()?;
        let locals = &mut self
            .threads
            .get_mut(&id)
            .context("目前執行緒不存在")?
            .locals;
        match name {
            "get" => {
                if let Some(&value) = locals.get(&key) {
                    return Ok(value);
                }
                // 第一次讀取及 remove 後重新呼叫 DEX 覆寫。明確 set(null) 也算已初始化。
                let method = Member::new(
                    "Ljava/lang/ThreadLocal;",
                    "initialValue",
                    "()Ljava/lang/Object;",
                );
                let value = self.invoke(&method, &[key], 0x6e)? as u32;
                self.threads
                    .get_mut(&id)
                    .context("目前執行緒不存在")?
                    .locals
                    .insert(key, value);
                return Ok(value);
            }
            "set" => {
                locals.insert(key, *args.get(1).context("缺少 ThreadLocal 值")?);
            }
            _ => {
                locals.remove(&key);
            }
        }
        Ok(0)
    }
    // 主執行緒以 0 表示，背景工作以 Thread 物件編號表示。等待不會轉移鎖。
    pub(super) fn holds_monitor(&self, object: u32) -> bool {
        self.monitors
            .get(&object)
            .is_some_and(|&(owner, depth)| owner == self.running_thread && depth != 0)
    }
    pub(super) fn monitor(&mut self, object: u32, enter: bool) -> Result<()> {
        if object == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "物件鎖不可為空");
        }
        self.obj(object)?;
        if enter {
            if self.monitors.contains_key(&object) && !self.holds_monitor(object) {
                if self.running_thread == 0 {
                    self.park_main(WaitFor::Monitor(object), None)?;
                } else {
                    return self.suspend(WaitFor::Monitor(object), None).map(|_| ());
                }
            }
            let (owner, depth) = self
                .monitors
                .entry(object)
                .or_insert((self.running_thread, 0));
            ensure!(*owner == self.running_thread, "物件鎖仍由其他執行緒持有");
            *depth += 1;
        } else {
            if !self.holds_monitor(object) {
                return self.exception(
                    "Ljava/lang/IllegalMonitorStateException;",
                    "目前執行緒未持有物件鎖",
                );
            }
            let (_, depth) = self.monitors.get_mut(&object).context("缺少物件鎖")?;
            *depth -= 1;
            if *depth == 0 {
                self.monitors.remove(&object);
            }
        }
        Ok(())
    }

    pub(super) fn monitor_signal(&mut self, key: u32, all: bool) -> Result<u32> {
        self.obj(key)?;
        if !self.holds_monitor(key) {
            return self.exception("Ljava/lang/IllegalMonitorStateException;", "未持有物件鎖");
        }
        self.signal_waiters(key, 0, all)
    }
    fn signal_waiters(&mut self, key: u32, lock: u32, all: bool) -> Result<u32> {
        let now = Instant::now();
        for state in self.threads.values_mut() {
            if let Some((object, source, deadline)) = state.wait_object
                && object == key
                && source == lock
                && !state.interrupted
                && deadline.is_none_or(|t| t > now)
            {
                state.wait_object = None;
                if !all {
                    break;
                }
            }
        }
        Ok(0)
    }
    pub(super) fn monitor_wait(&mut self, a: &[u32]) -> Result<u32> {
        let key = a[0];
        self.obj(key)?;
        let millis = if a.len() >= 3 {
            api::pair(a, 1)? as i64
        } else {
            0
        };
        let nanos = a.get(3).copied().unwrap_or(0);
        if millis < 0 || nanos >= 1000000 {
            return self.exception("Ljava/lang/IllegalArgumentException;", "等待時間無效");
        }
        if !self.holds_monitor(key) {
            return self.exception("Ljava/lang/IllegalMonitorStateException;", "未持有物件鎖");
        }
        let id = self.current_thread()?;
        if std::mem::take(&mut self.threads.get_mut(&id).context("缺少執行緒")?.interrupted) {
            return self.exception("Ljava/lang/InterruptedException;", "等待物件前遭中斷");
        }
        let until = if millis == 0 && nanos == 0 {
            None
        } else {
            Instant::now().checked_add(
                Duration::from_millis(millis as u64) + Duration::from_nanos(nanos as u64),
            )
        };
        self.release_for_wait(id, key, 0, until, false)
    }
    fn wait_lock_busy(&self, key: u32, lock: u32) -> bool {
        if lock == 0 {
            self.monitors.contains_key(&key)
        } else {
            self.objects[lock as usize].items[0] != 0
        }
    }
    fn regain_lock(&mut self, key: u32, depth: usize, lock: u32) -> Result<()> {
        ensure!(!self.wait_lock_busy(key, lock), "尚未重新取得等待中的鎖");
        if lock == 0 {
            self.monitors.insert(key, (self.running_thread, depth));
        } else {
            self.obj_mut(lock)?.items[0] = depth as u32;
            self.lock_holds
                .insert((lock, self.running_thread, 0), depth as u32);
        }
        Ok(())
    }
    // wait 與 Condition.await 共用喚醒邏輯，兩種等待佇列及其所有權各自獨立。
    fn release_for_wait(
        &mut self,
        id: u32,
        key: u32,
        lock: u32,
        until: Option<Instant>,
        nanos: bool,
    ) -> Result<u32> {
        let depth = if lock == 0 {
            self.monitors[&key].1
        } else {
            self.lock_holds[&(lock, self.running_thread, 0)] as usize
        };
        let reason = WaitFor::Object(key, depth, lock, nanos);
        self.check_wait(reason)?;
        if self.running_thread != 0 {
            ensure!(self.waits.len() < WAIT_LIMIT, "等待中的背景工作過多");
        }
        if lock == 0 {
            self.monitors.remove(&key);
        } else {
            self.lock_holds.remove(&(lock, self.running_thread, 0));
            self.obj_mut(lock)?.items[0] = 0;
        }
        self.threads.get_mut(&id).unwrap().wait_object = Some((key, lock, until));
        if self.running_thread != 0 && self.platform_depth == 1 {
            return self.suspend(reason, until);
        }
        let result = self.park_main(reason, until);
        let notified = self
            .threads
            .get_mut(&id)
            .unwrap()
            .wait_object
            .take()
            .is_none();
        self.regain_lock(key, depth, lock)?;
        result.map(|_| u32::from(lock != 0 && notified))
    }
    fn nanos_remaining(deadline: Instant) -> u64 {
        let now = Instant::now();
        if deadline > now {
            (deadline - now).as_nanos() as u64
        } else {
            0u64.wrapping_sub((now - deadline).as_nanos() as u64)
        }
    }
    pub(super) fn await_nanos(&mut self, args: &[u32]) -> Result<u64> {
        let id = *args.first().context("缺少鎖條件")?;
        let lock = self.obj(id)?.listener;
        if !self
            .lock_holds
            .contains_key(&(lock, self.running_thread, 0))
        {
            return self.exception(
                "Ljava/lang/IllegalMonitorStateException;",
                "未持有條件所屬的鎖",
            );
        }
        let current = self.current_thread()?;
        if std::mem::take(
            &mut self
                .threads
                .get_mut(&current)
                .context("缺少執行緒")?
                .interrupted,
        ) {
            return self.exception("Ljava/lang/InterruptedException;", "等候條件時遭中斷");
        }
        let ns = api::pair(args, 1)? as i64;
        if ns <= 0 {
            return Ok(ns as u64);
        }
        let end = Instant::now()
            .checked_add(Duration::from_nanos(ns as u64))
            .context("等待期限超出範圍")?;
        self.release_for_wait(current, id, lock, Some(end), true)?;
        Ok(Self::nanos_remaining(end))
    }
    fn lock_deadline(&mut self, args: &[u32]) -> Result<Instant> {
        let unit = args[2];
        if unit == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少時間單位");
        }
        let ns = ((api::pair(args, 0)? as i64).max(0) as u64)
            .saturating_mul(self.time_unit_ns(unit)?)
            .min(i64::MAX as u64);
        Instant::now()
            .checked_add(Duration::from_nanos(ns))
            .context("等待期限溢位")
    }
    fn check_wait(&self, reason: WaitFor) -> Result<()> {
        // 主執行緒 park 以同步方式執行可喚醒它的工作，保留外層平台回呼。
        // 背景工作則必須能完整保存 DEX 續行位置，不可跨過尚未完成的平台操作。
        let main_park = self.platform_depth > 0
            && (self.running_thread == 0 && matches!(reason, WaitFor::Park(_))
                || matches!(reason, WaitFor::Queue(..) | WaitFor::Object(..)));
        ensure!(
            (main_park
                || self.platform_depth == usize::from(!matches!(reason, WaitFor::Monitor(_))))
                && !self.call_stack.is_empty()
                && self.call_stack.iter().all(|k| k.name != "<clinit>"),
            "尚未支援在平台回呼或類別初始化內暫停"
        );
        Ok(())
    }

    // 保留主執行緒的原生堆疊，等待期間只派送背景工作，畫面回呼留在佇列中。
    fn park_main(&mut self, reason: WaitFor, until: Option<Instant>) -> Result<u32> {
        self.check_wait(reason)?;
        // 平台回呼中不能展開 Rust 堆疊。保留等待者，限深派送其他就緒工作，
        // 回到原來的 DEX 執行緒後再繼續讀取佇列。
        ensure!(self.nested_waits < 4, "同步等待層數過多");
        self.nested_waits += 1;
        let worker = std::mem::take(&mut self.running_thread);
        let waiter = if worker == 0 { self.thread } else { worker };
        let saved_blocker = self.main_blocker;
        let stack = std::mem::take(&mut self.call_stack);
        let depth = std::mem::take(&mut self.depth);
        let platform = std::mem::take(&mut self.platform_depth);
        if worker == 0 {
            self.main_blocker = reason.blocker();
        }
        // Binder 呼叫身分及巢狀的提供者呼叫紀錄都屬於等待中的執行緒。
        let providers = &mut self.services.providers;
        let caller = providers.caller_uid.take();
        let transaction = providers.transaction_uid.take();
        let callers = std::mem::take(&mut providers.callers);
        let result = self.drive_workers(reason, until, waiter);
        let providers = &mut self.services.providers;
        providers.callers = callers;
        providers.caller_uid = caller;
        providers.transaction_uid = transaction;
        self.main_blocker = saved_blocker;
        self.running_thread = worker;
        self.nested_waits -= 1;
        self.call_stack = stack;
        self.depth = depth;
        self.platform_depth = platform;
        result
    }

    fn drive_workers(
        &mut self,
        reason: WaitFor,
        until: Option<Instant>,
        waiter: u32,
    ) -> Result<u32> {
        loop {
            self.tick()?;
            let now = Instant::now();
            let mut until = until;
            if let WaitFor::Acquire(key, catch) = reason {
                let main = self.threads.get_mut(&self.thread).context("缺少主執行緒")?;
                if catch && std::mem::take(&mut main.interrupted) {
                    return self.exception("Ljava/lang/InterruptedException;", "取得鎖遭中斷");
                }
                if self.obj(key)?.items[0] == 0 {
                    return Ok(1);
                }
            } else if let WaitFor::Object(key, _, lock, _) = reason {
                let busy = self.wait_lock_busy(key, lock);
                let main = self.threads.get_mut(&waiter).context("缺少等待執行緒")?;
                if busy {
                    until = None;
                } else if std::mem::take(&mut main.interrupted) {
                    return self.exception("Ljava/lang/InterruptedException;", "等待物件遭中斷");
                } else if main.wait_object.is_none() {
                    return Ok(0);
                }
            } else if let WaitFor::Monitor(key) = reason {
                if !self.monitors.contains_key(&key) {
                    return Ok(0);
                }
            } else if let WaitFor::Permits(key, n) = reason {
                let main = self.threads.get_mut(&self.thread).context("缺少主執行緒")?;
                if std::mem::take(&mut main.interrupted) {
                    return self.exception("Ljava/lang/InterruptedException;", "等待許可遭中斷");
                }
                if self.can_acquire(key, self.thread, n) {
                    return Ok(1);
                }
            } else if let WaitFor::Join(key) = reason {
                let main = self.threads.get_mut(&self.thread).context("缺少主執行緒")?;
                if std::mem::take(&mut main.interrupted) {
                    return self.exception("Ljava/lang/InterruptedException;", "等待工作遭中斷");
                }
                if self.threads.get(&key).is_some_and(|s| s.done) {
                    return Ok(0);
                }
            } else if let WaitFor::Queue(key, value) = reason {
                let main = self.threads.get_mut(&waiter).context("缺少等待執行緒")?;
                if std::mem::take(&mut main.interrupted) {
                    return self.exception("Ljava/lang/InterruptedException;", "佇列等待遭中斷");
                }
                if self.queue_ready(key, value) {
                    return self.queue_transfer(key, value);
                }
            } else if let WaitFor::Reference(key) = reason {
                let main = self.threads.get_mut(&self.thread).context("缺少主執行緒")?;
                if std::mem::take(&mut main.interrupted) {
                    return self
                        .exception("Ljava/lang/InterruptedException;", "參照佇列等待遭中斷");
                }
                if !self.obj(key)?.items.is_empty() {
                    return self.poll_reference(key);
                }
            } else if let WaitFor::Batch(key) = reason {
                let interrupt = std::mem::take(
                    &mut self
                        .threads
                        .get_mut(&self.thread)
                        .context("缺少主執行緒")?
                        .interrupted,
                );
                if interrupt || self.all_finished(key) || until.is_some_and(|t| t <= now) {
                    return self.finish_batch(key, interrupt);
                }
            } else if let WaitFor::Future(key) = reason {
                let main = self.threads.get_mut(&self.thread).context("缺少主執行緒")?;
                if std::mem::take(&mut main.interrupted) {
                    return self.exception("Ljava/lang/InterruptedException;", "等待工作遭中斷");
                }
                if self.obj(key)?.scalar >= 2 {
                    return Ok(1);
                }
            } else if let WaitFor::Latch(key) = reason {
                let main = self.threads.get_mut(&self.thread).context("缺少主執行緒")?;
                if std::mem::take(&mut main.interrupted) {
                    return self.exception("Ljava/lang/InterruptedException;", "等待遭中斷");
                }
                if self.obj(key)?.scalar == 0 {
                    return Ok(1);
                }
            } else if let WaitFor::Condition(key) = reason {
                if self.obj(key)?.scalar != 0 {
                    return Ok(1);
                }
            } else {
                let main = self.threads.get_mut(&self.thread).context("缺少主執行緒")?;
                if std::mem::take(&mut main.permit) || main.interrupted {
                    return Ok(0);
                }
            }
            if until.is_some_and(|t| t <= now) {
                return Ok(0);
            }
            if let Some(i) = self
                .pending
                .iter()
                .position(|t| matches!(t, Task::Start(_) | Task::Transport(_)))
            {
                let task = self.pending.remove(i).context("工作佇列不一致")?;
                self.run_task(task)?;
                continue;
            }
            if self.start_due_tasks(now)? {
                continue;
            }
            let next = self
                .waits
                .iter()
                .filter_map(|(&id, w)| w.wake(self, id, now).map(|due| (due, id)))
                .min();
            if let Some((due, id)) = next
                && due <= now
            {
                self.run_worker(id)?;
                continue;
            }
            let due = until
                .into_iter()
                .chain(next.map(|(t, _)| t))
                .chain(self.scheduled.keys().next().map(|p| p.0))
                .min()
                .context("沒有可喚醒主執行緒的背景工作")?;
            let delay = due.saturating_duration_since(now);
            ensure!(
                delay <= Duration::from_millis(100)
                    && self.started.elapsed().saturating_add(delay) < self.event_timeout,
                "主執行緒等待時間過長"
            );
            std::thread::sleep(delay);
        }
    }

    pub(super) fn suspend_loop(&self, looper: u32) -> Result<u32> {
        self.suspend(WaitFor::Looper(looper), None)
    }
    fn suspend(&self, reason: WaitFor, until: Option<Instant>) -> Result<u32> {
        self.check_wait(reason)?;
        ensure!(self.waits.len() < WAIT_LIMIT, "等待中的背景工作過多");
        Err(Waiting {
            until,
            reason,
            stack: Vec::new(),
        }
        .into())
    }

    pub(super) fn next_worker_wake(&self) -> Option<Instant> {
        let now = Instant::now();
        self.waits
            .iter()
            .filter_map(|(id, w)| w.wake(self, *id, now))
            .chain(self.scheduled.keys().next().map(|p| p.0))
            .min()
    }
    fn cancel_scheduled(&mut self, id: u32) -> Result<u32> {
        if self.obj(id)?.scalar >= 2 {
            return Ok(0);
        }
        self.periodic.remove(&id);
        // 預設讓已取消的工作留到期限或關閉。開啟政策後立即移除。
        self.scheduled.retain(|(_, key), pool| {
            *key != id
                || self.pools.get(pool).is_some_and(|p| !p.remove_cancelled)
                    && self.objects[*pool as usize].scalar == 0
        });
        self.obj_mut(id)?.scalar = 3;
        Ok(1)
    }
    fn start_due_tasks(&mut self, now: Instant) -> Result<bool> {
        let mut started = false;
        while let Some((&(due, id), &pool)) = self.scheduled.first_key_value() {
            if due > now {
                break;
            }
            self.scheduled.pop_first();
            if self.obj(id)?.scalar == 0 {
                self.pool_execute(pool, id)?;
                started = true;
            }
        }
        Ok(started)
    }
    pub(super) fn resume_ready(&mut self) -> Result<()> {
        let now = Instant::now();
        self.start_due_tasks(now)?;
        let ready: Vec<u32> = self
            .waits
            .iter()
            .filter_map(|(&id, w)| {
                w.wake(self, id, now)
                    .is_some_and(|due| due <= now)
                    .then_some(id)
            })
            .collect();
        for id in ready {
            // 前一個醒來的工作可能又關閉條件，恢復前須再次確認。
            if self
                .waits
                .get(&id)
                .and_then(|w| w.wake(self, id, now))
                .is_some_and(|t| t <= now)
            {
                self.run_worker(id)?;
            }
        }
        Ok(())
    }

    // 內層先取得等待結果，再逐層回到原生碼。若再次暫停，保留尚未返回的外層。
    fn resume_calls(&mut self, id: u32, wait: Waiting) -> Result<u64> {
        self.allocated -= wait.size();
        let mut notified = false;
        if let WaitFor::Object(key, depth, lock, _) = wait.reason {
            self.regain_lock(key, depth, lock)?;
            notified = self
                .threads
                .get_mut(&id)
                .context("缺少等待執行緒")?
                .wait_object
                .take()
                .is_none();
        }
        let thread = self.threads.get_mut(&id).context("找不到執行緒")?;
        if matches!(wait.reason, WaitFor::Park(_)) {
            thread.permit = false;
        }
        let interrupted = matches!(
            wait.reason,
            WaitFor::Sleep
                | WaitFor::Object(_, _, _, _)
                | WaitFor::Acquire(_, true)
                | WaitFor::Latch(_)
                | WaitFor::Future(_)
                | WaitFor::Batch(_)
                | WaitFor::Reference(_)
                | WaitFor::Queue(_, _)
                | WaitFor::Join(_)
                | WaitFor::Permits(_, _)
        ) && std::mem::take(&mut thread.interrupted);
        self.call_stack
            .extend(wait.stack.iter().rev().map(|f| f.key.clone()));
        self.depth = self.call_stack.len();
        let mut result = if let WaitFor::Permits(key, n) = wait.reason {
            self.finish_acquire(key, id, n, interrupted).map(u64::from)
        } else if let WaitFor::Batch(key) = wait.reason {
            self.finish_batch(key, interrupted).map(u64::from)
        } else if interrupted {
            self.exception("Ljava/lang/InterruptedException;", "睡眠遭中斷")
        } else if let WaitFor::Acquire(lock, _) = wait.reason {
            if self.obj(lock)?.items[0] == 0 {
                self.regain_lock(0, 1, lock)?;
                Ok(u64::from(wait.until.is_some()))
            } else {
                Ok(0)
            }
        } else if let WaitFor::Object(_, _, _, true) = wait.reason {
            Ok(Self::nanos_remaining(wait.until.context("條件缺少期限")?))
        } else if let WaitFor::Object(_, _, lock, false) = wait.reason {
            Ok(u64::from(lock != 0 && notified && wait.until.is_some()))
        } else if let WaitFor::Queue(key, value) = wait.reason {
            self.queue_transfer(key, value).map(u64::from)
        } else if let WaitFor::Reference(key) = wait.reason {
            self.poll_reference(key).map(u64::from)
        } else if let WaitFor::Future(key) = wait.reason {
            self.future_result(key).map(u64::from)
        } else if let WaitFor::Latch(key) = wait.reason {
            Ok(u64::from(self.obj(key)?.scalar == 0))
        } else if let WaitFor::Condition(key) = wait.reason {
            Ok(self.obj(key)?.scalar)
        } else {
            Ok(0)
        };
        let mut frames = wait.stack.into_iter();
        while let Some(frame) = frames.next() {
            let key = self.call_stack.pop().context("等待堆疊不一致")?;
            self.depth -= 1;
            let mut frame = frame;
            let completions = std::mem::take(&mut frame.completions);
            result = self.execute_method(key, &[], Some((frame, result)));
            for next in completions {
                if let Err(e) = &mut result
                    && let Some(wait) = e.downcast_mut::<Waiting>()
                {
                    wait.completion(next)?;
                    continue;
                }
                result = match next {
                    Completion::Async(id) => self.complete_async(id, result),
                    Completion::Future(id) => self.complete_future(id, result),
                    Completion::Fixed(value) => result.map(|_| value.into()),
                };
            }
            if let Err(ref mut err) = result
                && let Some(next) = err.downcast_mut::<Waiting>()
            {
                next.stack.extend(frames);
                self.call_stack.clear();
                self.depth = 0;
                break;
            }
        }
        result
    }
    fn run_worker(&mut self, id: u32) -> Result<()> {
        ensure!(
            self.running_thread == 0 && self.call_stack.is_empty() && self.depth == 0,
            "背景工作必須由主迴圈派送"
        );
        self.running_thread = id;
        let mut result = if let Some(wait) = self.waits.remove(&id) {
            if let WaitFor::Looper(key) = wait.reason {
                match self.dispatch_loop(key) {
                    Ok(true) => self.resume_calls(id, wait),
                    Ok(false) => {
                        self.waits.insert(id, wait);
                        self.running_thread = 0;
                        return Ok(());
                    }
                    Err(error) => {
                        if error.downcast_ref::<Waiting>().is_some() {
                            let suspended = self.threads.get_mut(&id).context("缺少訊息執行緒")?;
                            ensure!(suspended.outer_loop.is_none(), "不支援遞迴派送 Looper");
                            suspended.outer_loop = Some(wait);
                        } else {
                            self.allocated -= wait.size();
                        }
                        Err(error)
                    }
                }
            } else {
                self.resume_calls(id, wait)
            }
        } else {
            self.invoke(&Member::new(THREAD, "run", "()V"), &[id], 0x6e)
        };
        let state = self.threads.get_mut(&id).context("找不到執行緒")?;
        if let Some(parent) = state.outer_loop.take() {
            if result.is_ok() {
                self.waits.insert(id, parent);
                self.running_thread = 0;
                return Ok(());
            } else if let Some(wait) = result
                .as_ref()
                .err()
                .and_then(|e| e.downcast_ref::<Waiting>())
            {
                ensure!(
                    !matches!(wait.reason, WaitFor::Looper(_)),
                    "不支援遞迴派送 Looper"
                );
                state.outer_loop = Some(parent);
            } else {
                self.allocated -= parent.size();
            }
        }
        // 只派送未捕捉的 Java 例外，暫停訊號與不支援的主機操作仍交給呼叫端。
        if let Err(err) = &result
            && let Some(error) = exceptions::thrown_id(err)
        {
            let handler = self.threads[&id].handler;
            let target = if handler == 0 { self.uncaught } else { handler };
            if target != 0 {
                let original = self.exception_detail(error)?;
                result = self
                    .invoke(
                        &Member::new(
                            "Ljava/lang/Thread$UncaughtExceptionHandler;",
                            "uncaughtException",
                            "(Ljava/lang/Thread;Ljava/lang/Throwable;)V",
                        ),
                        &[target, id, error],
                        0x72,
                    )
                    .with_context(|| format!("處理原始例外 {original} 時發生錯誤"));
            }
        }
        self.running_thread = 0;
        if let Err(err) = result {
            let wait = err.downcast::<Waiting>()?;
            ensure!(
                (!wait.stack.is_empty()
                    || matches!(wait.reason, WaitFor::Looper(key) if key==self.threads[&id].handler_loop))
                    && wait.stack.len() <= MAX_CALL_DEPTH,
                "背景工作恢復點無效"
            );
            self.charge(wait.size())?;
            self.waits.insert(id, wait);
        } else {
            let state = self.threads.get_mut(&id).context("工作狀態不存在")?;
            state.done = true;
            state.locals.clear();
            state.handler = 0;
            let id = state.pool;
            if id != 0 {
                let pool = self.pools.get_mut(&id).context("缺少執行緒池")?;
                pool.active -= 1;
                let queue = pool.queue;
                let task = self.api(
                    &Member::new(BLOCKING, "poll", "()Ljava/lang/Object;"),
                    &[queue],
                )?;
                if task != 0 {
                    self.pool_worker(id, task)?;
                } else {
                    self.notify_terminated(id)?;
                }
            }
        }
        Ok(())
    }
    fn pool_worker(&mut self, id: u32, task: u32) -> Result<()> {
        let factory = self.pools[&id].factory;
        let thread = self.invoke(
            &Member::new(
                "Ljava/util/concurrent/ThreadFactory;",
                "newThread",
                "(Ljava/lang/Runnable;)Ljava/lang/Thread;",
            ),
            &[factory, task],
            0x72,
        )? as u32;
        if thread == 0 {
            return self.exception(
                "Ljava/util/concurrent/RejectedExecutionException;",
                "工廠未建立執行緒",
            );
        }
        self.invoke(&Member::new(THREAD, "start", "()V"), &[thread], 0x6e)?;
        let state = self.threads.get_mut(&thread).context("無效的執行緒")?;
        ensure!(
            state.started && !state.done && state.pool == 0,
            "執行緒未正常啟動"
        );
        state.pool = id;
        state.pool_task = task;
        self.pools.get_mut(&id).context("缺少執行緒池")?.active += 1;
        Ok(())
    }
    fn notify_terminated(&mut self, id: u32) -> Result<()> {
        if self.obj(id)?.scalar == 1
            && self.pools.get(&id).is_none_or(|p| p.active == 0)
            && !self.scheduled.values().any(|v| *v == id)
        {
            self.obj_mut(id)?.scalar = 2;
            self.lifecycle(id, "terminated", "()V", &[id])?;
        }
        Ok(())
    }
    fn stop_pool(&mut self, id: u32) -> Result<u32> {
        if self.obj(id)?.scalar == 0 {
            self.obj_mut(id)?.scalar = 1;
        }
        let mut tasks = Vec::new();
        if let Some(pool) = self.pools.get_mut(&id) {
            // 尚未派送的工作可直接取回。執行中的工作只設定中斷旗標。
            self.pending.retain(|task| {
                if let Task::Start(worker) = task
                    && let Some(state) = self.threads.get_mut(worker)
                    && state.pool == id
                {
                    tasks.push(state.pool_task);
                    state.done = true;
                    pool.active -= 1;
                    return false;
                }
                true
            });
            let queue = pool.queue;
            tasks.append(&mut self.obj_mut(queue)?.items);
            for state in self
                .threads
                .values_mut()
                .filter(|t| t.pool == id && !t.done)
            {
                state.interrupted = true;
            }
            self.scheduled.retain(|(_, future), owner| {
                if *owner != id {
                    return true;
                }
                tasks.push(*future);
                false
            });
            self.periodic.retain(|key, p| {
                if p.pool != id {
                    return true;
                }
                if self.objects[*key as usize].scalar == 1 {
                    self.objects[*key as usize].scalar = 3;
                }
                false
            });
        }
        self.charge(tasks.len() * 4)?;
        let result = self.named("Ljava/util/ArrayList;", "")?;
        self.obj_mut(result)?.items = tasks;
        self.notify_terminated(id)?;
        Ok(result)
    }
    fn rejection_handler(&mut self, id: u32, handler: Option<u32>) -> Result<u32> {
        let key = Member::new(POOL, "handler", REJECT);
        let value = if let Some(h) = handler {
            if h == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少拒絕處理器");
            }
            ensure!(self.is_type(h, REJECT)?, "拒絕處理器型別不符");
            h
        } else if let Some(v) = self.obj(id)?.fields.get(&key) {
            return Ok(*v as u32);
        } else {
            self.named(ABORT, "")?
        };
        self.put_instance_field(id, &key, value.into())?;
        Ok(value)
    }
    fn reject_pool_task(&mut self, id: u32, task: u32) -> Result<u32> {
        let handler = self.rejection_handler(id, None)?;
        let ty = self.obj(handler)?.ty.clone();
        if matches!(ty.as_str(), ABORT | CALLER | DISCARD | OLDEST) {
            return self.concurrent(
                &Member::new(&ty, "rejectedExecution", REJECT_SIG),
                &[handler, task, id],
            );
        }
        self.invoke(
            &Member::new(REJECT, "rejectedExecution", REJECT_SIG),
            &[handler, task, id],
            0x72,
        )?;
        Ok(0)
    }
    fn pool_execute(&mut self, id: u32, task: u32) -> Result<u32> {
        if task == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少工作");
        }
        let pool = self.pools[&id];
        if pool.active >= pool.core && pool.active > 0 {
            let offered = self.api(
                &Member::new(
                    if self.obj(pool.queue)?.ty == PRIORITY_BLOCKING {
                        PRIORITY_BLOCKING
                    } else {
                        BLOCKING
                    },
                    "offer",
                    "(Ljava/lang/Object;)Z",
                ),
                &[pool.queue, task],
            )?;
            if offered != 0 {
                return Ok(0);
            }
            if pool.active >= pool.max {
                return self.reject_pool_task(id, task);
            }
        }
        self.pool_worker(id, task)?;
        Ok(0)
    }
    pub(super) fn enqueue_main(&mut self, task: Task, millis: i64, front: bool) -> Result<u32> {
        if let Task::FrameAvailable(handler, _, _)
        | Task::ResultReceived(handler, _, _, _)
        | Task::Codec(handler, _, _)
        | Task::PixelsCopied(handler, _, _)
        | Task::Network(handler, _, _)
        | Task::Accounts(handler, _, _)
        | Task::AccountResult(handler, _, _)
        | Task::Media(handler, _)
        | Task::AudioFocus(handler, _, _)
        | Task::AudioAdded(handler, _, _)
        | Task::Ordered(handler, _)
        | Task::Broadcast(handler, _, _)
        | Task::Message { handler, .. }
        | Task::Post(handler, _)
        | Task::Content { handler, .. } = &task
            && *handler != 0
            && let Some(queue) = self.handler_queue(*handler)?
        {
            return queue.push(task, millis, front);
        }
        ensure!(
            self.pending.len() + self.delayed.len() < 4096,
            "主執行緒佇列過長"
        );
        if millis > 0 {
            let due = std::time::Instant::now()
                .checked_add(std::time::Duration::from_millis(millis as u64))
                .context("延遲時間過長")?;
            self.delayed.push((due, task));
        } else if front {
            self.pending.push_front(task);
        } else {
            self.pending.push_back(task);
        }
        Ok(1)
    }
    // 工作在事件邊界依序執行。使用獨立的身分、名稱及 ThreadLocal。
    pub(super) fn run_task(&mut self, task: Task) -> Result<()> {
        match task {
            Task::Message { handler, id, .. } => {
                self.invoke(
                    &Member::new(
                        "Landroid/os/Handler;",
                        "dispatchMessage",
                        "(Landroid/os/Message;)V",
                    ),
                    &[handler, id],
                    0x6e,
                )?;
            }
            Task::FileEvent(id, mask, path) => {
                self.invoke(
                    &Member::new(files::OBSERVER, "onEvent", "(ILjava/lang/String;)V"),
                    &[id, mask, path],
                    0x6e,
                )?;
            }
            Task::Post(_, id) | Task::Transport(id) => {
                self.invoke(
                    &Member::new("Ljava/lang/Runnable;", "run", "()V"),
                    &[id],
                    0x72,
                )?;
            }
            Task::Content {
                observer, own, uri, ..
            } => {
                self.invoke(
                    &Member::new(settings::OBSERVER, "onChange", "(ZLandroid/net/Uri;)V"),
                    &[observer, own, uri],
                    0x6e,
                )?;
            }
            Task::Preference(listener, preferences, key) => {
                self.invoke(
                    &Member::new(
                        "Landroid/content/SharedPreferences$OnSharedPreferenceChangeListener;",
                        "onSharedPreferenceChanged",
                        "(Landroid/content/SharedPreferences;Ljava/lang/String;)V",
                    ),
                    &[listener, preferences, key],
                    0x72,
                )?;
            }
            Task::Codec(_, id, generation) => self.codec_callback(id, generation)?,
            Task::FrameAvailable(_, texture, generation) => {
                self.frame_available(texture, generation)?
            }
            Task::PixelsCopied(_, callback, result) => {
                self.invoke(
                    &Member::new(
                        "Landroid/view/PixelCopy$OnPixelCopyFinishedListener;",
                        "onPixelCopyFinished",
                        "(I)V",
                    ),
                    &[callback, result],
                    0x72,
                )?;
            }
            Task::Importance(listener, uid, importance) => {
                if self.services.importance_listeners.contains_key(&listener) {
                    self.invoke(
                        &Member::new(
                            "Landroid/app/ActivityManager$OnUidImportanceListener;",
                            "onUidImportance",
                            "(II)V",
                        ),
                        &[listener, uid, importance],
                        0x72,
                    )?;
                }
            }
            Task::ResultReceived(_, receiver, code, data) => {
                self.invoke(
                    &Member::new(
                        "Landroid/os/ResultReceiver;",
                        "onReceiveResult",
                        "(ILandroid/os/Bundle;)V",
                    ),
                    &[receiver, code, data],
                    0x6e,
                )?;
            }
            Task::AccountResult(_, cb, future) => {
                self.invoke(
                    &Member::new(
                        "Landroid/accounts/AccountManagerCallback;",
                        "run",
                        "(Landroid/accounts/AccountManagerFuture;)V",
                    ),
                    &[cb, future],
                    0x72,
                )?;
            }
            Task::Accounts(_, listener, snapshot) => {
                self.invoke(
                    &Member::new(
                        "Landroid/accounts/OnAccountsUpdateListener;",
                        "onAccountsUpdated",
                        "([Landroid/accounts/Account;)V",
                    ),
                    &[listener, snapshot],
                    0x72,
                )?;
            }
            Task::Network(handler, cb, req) => self.network_available(handler, cb, req)?,
            Task::Suggestion(id, query, line) => self.write_suggestion(id, query, line)?,
            Task::Media(_, event) => self.deliver_media(event)?,
            Task::AudioFocus(_, listener, change) => self.send_audio_focus(listener, change)?,
            Task::AudioAdded(_, listener, devices) => self.audio_added(listener, devices)?,
            Task::Ordered(_, ticket) => self.deliver_ordered(ticket)?,
            Task::Broadcast(_, token, intent) => self.receive_broadcast(token, intent)?,
            Task::Async(job, value, done) => self.async_callback(job, value, done)?,
            Task::Alarm(id, interval) => {
                if self.services.tokens.contains_key(&id) {
                    // 先排下一次，發送時取消或覆寫同一個 PendingIntent 就能一併移除。
                    if interval > 0 {
                        self.enqueue_main(Task::Alarm(id, interval), interval, false)?;
                    }
                    self.send_token(id)?;
                }
            }
            Task::Service(token) => self.connect_service(token)?,
            Task::Start(id) => self.run_worker(id)?,
        }
        Ok(())
    }
    // 佇列拒絕 null，故 value=0 可代表從首端取出。
    fn queue_ready(&self, id: u32, value: u32) -> bool {
        let q = &self.objects[id as usize];
        if value == 0 {
            !q.items.is_empty()
        } else {
            q.items.len() < q.scalar as usize
        }
    }
    fn queue_transfer(&mut self, id: u32, value: u32) -> Result<u32> {
        if !self.queue_ready(id, value) {
            return Ok(0);
        }
        if value == 0 {
            return Ok(self.obj_mut(id)?.items.remove(0));
        }
        self.charge(4)?;
        self.obj_mut(id)?.items.push(value);
        Ok(1)
    }
    pub(super) fn queue_wait(&mut self, id: u32, op: &str, args: &[u32]) -> Result<u32> {
        let (value, timeout) = if matches!(op, "put" | "offer") {
            let (&value, rest) = args.split_first().context("缺少排入值")?;
            if value == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "不能排入空物件");
            }
            (value, rest)
        } else {
            (0, args)
        };
        let until = if timeout.is_empty() {
            None
        } else {
            let [_, _, unit] = timeout else {
                bail!("等待參數無效")
            };
            if *unit == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少時間單位");
            }
            let n = (api::pair(timeout, 0)? as i64).max(0) as u64;
            let ns = n
                .saturating_mul(self.time_unit_ns(*unit)?)
                .min(i64::MAX as u64);
            Some(
                Instant::now()
                    .checked_add(Duration::from_nanos(ns))
                    .context("等待期限溢位")?,
            )
        };
        let thread = self.current_thread()?;
        if std::mem::take(
            &mut self
                .threads
                .get_mut(&thread)
                .context("缺少執行緒")?
                .interrupted,
        ) {
            return self.exception("Ljava/lang/InterruptedException;", "佇列操作遭中斷");
        }
        if self.queue_ready(id, value) {
            return self.queue_transfer(id, value);
        }
        if until.is_some_and(|t| t <= Instant::now()) {
            return Ok(0);
        }
        let reason = WaitFor::Queue(id, value);
        if self.running_thread == 0 || self.platform_depth > 1 {
            self.park_main(reason, until)
        } else {
            self.suspend(reason, until)
        }
    }
    pub(super) fn poll_reference(&mut self, queue: u32) -> Result<u32> {
        let Some(id) = self.obj_mut(queue)?.items.pop() else {
            return Ok(0);
        };
        self.obj_mut(id)?.scalar = 0;
        Ok(id)
    }
    pub(super) fn remove_reference(&mut self, queue: u32, ms: i64) -> Result<u32> {
        if ms < 0 {
            return self.exception("Ljava/lang/IllegalArgumentException;", "無效的參照等待時間");
        }
        if !self.obj(queue)?.items.is_empty() {
            return self.poll_reference(queue);
        }
        let current = self.current_thread()?;
        if std::mem::take(
            &mut self
                .threads
                .get_mut(&current)
                .context("缺少執行緒")?
                .interrupted,
        ) {
            return self.exception("Ljava/lang/InterruptedException;", "參照佇列等待遭中斷");
        }
        let until = if ms == 0 {
            None
        } else {
            Some(
                Instant::now()
                    .checked_add(Duration::from_millis(ms as u64))
                    .context("參照等待期限溢位")?,
            )
        };
        if self.running_thread == 0 {
            return self.park_main(WaitFor::Reference(queue), until);
        }
        self.suspend(WaitFor::Reference(queue), until)
    }
    fn all_finished(&self, list: u32) -> bool {
        self.objects[list as usize]
            .items
            .iter()
            .all(|&id| self.objects[id as usize].scalar >= 2)
    }
    fn finish_batch(&mut self, list: u32, interrupted: bool) -> Result<u32> {
        let cancel = Member::new("Ljava/util/concurrent/Future;", "cancel", "(Z)Z");
        for future in self.obj(list)?.items.clone() {
            if self.obj(future)?.scalar < 2 {
                self.invoke(&cancel, &[future, 1], 0x72)?;
            }
        }
        if interrupted {
            return self.exception("Ljava/lang/InterruptedException;", "批次工作遭中斷");
        }
        Ok(list)
    }
    fn invoke_all(&mut self, id: u32, tasks: u32, time: &[u32]) -> Result<u32> {
        if tasks == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "未提供工作清單");
        }
        let until = if let [_, _, unit] = time {
            if *unit == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "未提供時間單位");
            }
            let n = (api::pair(time, 0)? as i64).max(0) as u64;
            let ns = n
                .saturating_mul(self.time_unit_ns(*unit)?)
                .min(i64::MAX as u64);
            Some(
                Instant::now()
                    .checked_add(Duration::from_nanos(ns))
                    .context("等待期限溢位")?,
            )
        } else {
            None
        };
        let entries = self.invoke(
            &Member::new("Ljava/util/Collection;", "toArray", "()[Ljava/lang/Object;"),
            &[tasks],
            0x72,
        )? as u32;
        let items = self.obj(entries)?.items.clone();
        ensure!(items.len() <= 1024, "批次工作數量過多");
        self.charge(items.len() * 4)?;
        let list = self.named("Ljava/util/ArrayList;", "")?;
        let factory = Member::new(
            ABSTRACT_EXEC,
            "newTaskFor",
            "(Ljava/util/concurrent/Callable;)Ljava/util/concurrent/RunnableFuture;",
        );
        let execute = Member::new(
            "Ljava/util/concurrent/Executor;",
            "execute",
            "(Ljava/lang/Runnable;)V",
        );
        // 依集合的原始順序保留結果。所有工作共用一個截止時間。
        for call in items {
            if call == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "清單含有空工作");
            }
            let future = self.invoke(&factory, &[id, call], 0x6e)? as u32;
            ensure!(
                self.is_type(future, FUTURE)?,
                "尚未支援非 FutureTask 的批次工作"
            );
            self.obj_mut(list)?.items.push(future);
        }
        for future in self.obj(list)?.items.clone() {
            if until.is_some_and(|t| t <= Instant::now()) {
                return self.finish_batch(list, false);
            }
            if let Err(error) = self.invoke(&execute, &[id, future], 0x72) {
                self.finish_batch(list, false)?;
                return Err(error);
            }
        }
        if self.all_finished(list) {
            return Ok(list);
        }
        if self.running_thread == 0 {
            self.park_main(WaitFor::Batch(list), until)
        } else {
            self.suspend(WaitFor::Batch(list), until)
        }
    }
    fn future_result(&mut self, id: u32) -> Result<u32> {
        let obj = self.obj(id)?;
        match obj.scalar {
            2 => Ok(obj.listener),
            3 => self.exception("Ljava/util/concurrent/CancellationException;", "工作已取消"),
            4 => {
                let cause = obj.listener;
                let error = self.named("Ljava/util/concurrent/ExecutionException;", "")?;
                self.obj_mut(error)?.listener = cause;
                self.capture_stack(error)?;
                self.throw(error)
            }
            _ => self.exception("Ljava/util/concurrent/TimeoutException;", "等待工作逾時"),
        }
    }
    fn complete_future(&mut self, id: u32, mut result: Result<u64>) -> Result<u64> {
        if let Err(e) = &mut result
            && let Some(wait) = e.downcast_mut::<Waiting>()
        {
            wait.completion(Completion::Future(id))?;
            return result;
        }
        let f = self.obj(id)?;
        let value = result.map(|v| {
            if f.text == "call" {
                v as u32
            } else {
                f.listener
            }
        });
        if self.obj(id)?.scalar >= 2 {
            if let Err(e) = value
                && exceptions::thrown_id(&e).is_none()
            {
                return Err(e);
            }
            return Ok(0);
        }
        let (op, proto, value) = match value {
            Ok(v) => ("set", "(Ljava/lang/Object;)V", v),
            Err(err) => {
                let Some(cause) = exceptions::thrown_id(&err) else {
                    return Err(err);
                };
                ("setException", "(Ljava/lang/Throwable;)V", cause)
            }
        };
        self.invoke(&Member::new(FUTURE, op, proto), &[id, value], 0x6e)?;
        Ok(0)
    }
    fn future_finish(&mut self, id: u32, state: u64, value: u32) -> Result<()> {
        let f = self.obj_mut(id)?;
        if f.scalar >= 2 {
            return Ok(());
        }
        f.scalar = state;
        f.listener = value;
        f.id = 0;
        f.base_context = 0;
        self.invoke(&Member::new(FUTURE, "done", "()V"), &[id], 0x6e)?;
        Ok(())
    }
    fn future_init(&mut self, id: u32, task: u32, result: Option<u32>) -> Result<u32> {
        if task == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少要執行的工作");
        }
        let f = self.obj_mut(id)?;
        f.id = task;
        f.listener = result.unwrap_or(0);
        f.scalar = 0;
        if result.is_none() {
            f.text = "call".to_owned();
        }
        Ok(0)
    }
    pub(super) fn handler_thread(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少 HandlerThread")?;
        let name = m.name.as_str();
        let sig = m.sig.as_str();
        if name == "<init>" && matches!(sig, "(Ljava/lang/String;)V" | "(Ljava/lang/String;I)V") {
            self.concurrent(
                &Member::new(THREAD, "<init>", "(Ljava/lang/String;)V"),
                args.get(..2).context("缺少執行緒名稱")?,
            )?;
            self.threads.get_mut(&id).context("未初始化執行緒")?.nice =
                (rest.get(1).copied().unwrap_or(0) as i32).clamp(-20, 19);
            return Ok(0);
        }
        let state = self.threads.get(&id).context("尚未建立 HandlerThread")?;
        let queue = if state.done { 0 } else { state.handler_loop };
        match (name, sig) {
            ("start", "()V") => {
                self.concurrent(&Member::new(THREAD, name, sig), args)?;
                // 工作由事件邊界啟動。先配置專屬佇列，讓 getLooper 的呼叫端能直接排入第一個訊息。
                let key = self.create_looper(id)?;
                self.threads
                    .get_mut(&id)
                    .context("缺少執行緒")?
                    .handler_loop = key;
                Ok(0)
            }
            ("getLooper", "()Landroid/os/Looper;") => Ok(queue),
            ("getThreadId", "()I") => Ok(if queue == 0 {
                u32::MAX
            } else {
                std::process::id().wrapping_add(id)
            }),
            ("run", "()V") => {
                ensure!(
                    queue != 0 && self.running_thread == id,
                    "HandlerThread.run 需要自己的執行緒"
                );
                self.lifecycle(id, "onLooperPrepared", "()V", &[id])?;
                if !self.call_stack.is_empty() {
                    return self.suspend_loop(queue);
                }
                ensure!(self.waits.len() < WAIT_LIMIT, "等待中的背景工作過多");
                Err(Waiting {
                    until: None,
                    reason: WaitFor::Looper(queue),
                    stack: Vec::new(),
                }
                .into())
            }
            ("onLooperPrepared", "()V") => Ok(0),
            ("quit" | "quitSafely", "()Z") => {
                if queue == 0 {
                    return Ok(0);
                }
                self.looper_api(&Member::new(looper::LOOPER, name, "()V"), &[queue])?;
                Ok(1)
            }
            _ => self.concurrent(&Member::new(THREAD, name, sig), args),
        }
    }
    // scalar 的低 32 位保留有號許可數，高位記錄公平模式。只在工作真正恢復時扣除許可。
    fn can_acquire(&self, key: u32, thread: u32, n: i32) -> bool {
        let semaphore = &self.objects[key as usize];
        (semaphore.scalar as i32) >= n
            && (semaphore.scalar >> 32 == 0
                || semaphore.items.first().is_none_or(|&first| first == thread))
    }
    fn finish_acquire(&mut self, key: u32, thread: u32, n: i32, interrupted: bool) -> Result<u32> {
        let ready = self.can_acquire(key, thread, n);
        let sem = self.obj_mut(key)?;
        sem.items.retain(|&t| t != thread);
        if interrupted {
            return self.exception("Ljava/lang/InterruptedException;", "等待許可遭中斷");
        }
        if ready {
            sem.scalar -= n as u64;
        }
        Ok(ready.into())
    }
    fn permits(&mut self, m: &Member, id: u32, rest: &[u32]) -> Result<u32> {
        let name = m.name.as_str();
        let sig = m.sig.as_str();
        let value = self.obj(id)?.scalar;
        let available = value as i32;
        let n = match (name, sig, rest) {
            ("<init>", "(I)V", [count]) => {
                self.obj_mut(id)?.scalar = u64::from(*count);
                return Ok(0);
            }
            ("<init>", "(IZ)V", [count, fair]) => {
                self.obj_mut(id)?.scalar = u64::from(*count) | (u64::from(*fair != 0) << 32);
                return Ok(0);
            }
            ("availablePermits", "()I", []) => return Ok(value as u32),
            ("isFair", "()Z", []) => return Ok((value >> 32) as u32),
            ("getQueueLength", "()I", []) => return Ok(self.obj(id)?.items.len() as u32),
            ("hasQueuedThreads", "()Z", []) => {
                return Ok((!self.obj(id)?.items.is_empty()).into());
            }
            ("drainPermits", "()I", []) => {
                self.obj_mut(id)?.scalar = value & !0xffff_ffff;
                return Ok(value as u32);
            }
            ("acquire" | "release", "()V", [])
            | ("tryAcquire", "()Z", [])
            | ("tryAcquire", "(JLjava/util/concurrent/TimeUnit;)Z", [_, _, _]) => 1,
            ("acquire" | "release", "(I)V", [n])
            | ("tryAcquire", "(I)Z", [n])
            | ("tryAcquire", "(IJLjava/util/concurrent/TimeUnit;)Z", [n, _, _, _]) => *n as i32,
            _ => bail!("未支援的 Semaphore 操作 {name}{sig}"),
        };
        if n < 0 {
            return self.exception("Ljava/lang/IllegalArgumentException;", "負許可數");
        }
        if name == "release" {
            let Some(total) = available.checked_add(n) else {
                return self.exception("Ljava/lang/Error;", "許可數溢位");
            };
            self.obj_mut(id)?.scalar = (value & !0xffff_ffff) | u64::from(total as u32);
            return Ok(0);
        }
        let immediate = name == "tryAcquire" && rest.len() < 2;
        let current = self.current_thread()?;
        let until = if rest.len() >= 3 {
            let unit = *rest.last().context("缺少時間單位")?;
            if unit == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少時間單位");
            }
            let count = api::pair(rest, rest.len() - 3)? as i64;
            let nanos = (count.max(0) as u64)
                .saturating_mul(self.time_unit_ns(unit)?)
                .min(i64::MAX as u64);
            Some(
                Instant::now()
                    .checked_add(Duration::from_nanos(nanos))
                    .context("等待期限溢位")?,
            )
        } else {
            None
        };
        if !immediate
            && std::mem::take(
                &mut self
                    .threads
                    .get_mut(&current)
                    .context("缺少執行緒")?
                    .interrupted,
            )
        {
            return self.exception("Ljava/lang/InterruptedException;", "等待許可遭中斷");
        }
        if (immediate && available >= n) || self.can_acquire(id, current, n) {
            self.obj_mut(id)?.scalar -= n as u64;
            return Ok(u32::from(name == "tryAcquire"));
        }
        if immediate || until.is_some_and(|t| t <= Instant::now()) {
            return Ok(0);
        }
        let reason = WaitFor::Permits(id, n);
        self.check_wait(reason)?;
        self.obj_mut(id)?.items.push(current);
        if self.running_thread == 0 {
            let outcome = self.park_main(reason, until);
            if outcome.is_err() {
                self.obj_mut(id)?.items.retain(|&t| t != current);
                return outcome;
            }
            return self.finish_acquire(id, current, n, false);
        }
        self.suspend(reason, until)
    }
    pub fn concurrent(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (owner, name, sig) = (m.owner.as_str(), m.name.as_str(), m.sig.as_str());
        let arg = |i: usize| args.get(i).copied().context("參數不足");
        let id = args.first().copied().unwrap_or_default();
        match (owner, name, sig) {
            (ABORT | CALLER | DISCARD | OLDEST, "<init>", "()V") => return Ok(0),
            (ABORT | CALLER | DISCARD | OLDEST, "rejectedExecution", REJECT_SIG) => {
                let (task, pool) = (arg(1)?, arg(2)?);
                if owner == ABORT {
                    return self.exception(
                        "Ljava/util/concurrent/RejectedExecutionException;",
                        "執行緒池已關閉或佇列已滿",
                    );
                }
                if owner == DISCARD || self.obj(pool)?.scalar != 0 {
                    return Ok(0);
                }
                if owner == CALLER {
                    self.invoke(
                        &Member::new("Ljava/lang/Runnable;", "run", "()V"),
                        &[task],
                        0x72,
                    )?;
                } else {
                    let q = self.pools.get(&pool).context("缺少執行緒池")?.queue;
                    let removed =
                        self.api(&Member::new(BLOCKING, "poll", "()Ljava/lang/Object;"), &[q])?;
                    if removed != 0 {
                        self.invoke(
                            &Member::new(POOL, "execute", "(Ljava/lang/Runnable;)V"),
                            &[pool, task],
                            0x6e,
                        )?;
                    }
                }
                return Ok(0);
            }
            (
                POOL,
                "setRejectedExecutionHandler",
                "(Ljava/util/concurrent/RejectedExecutionHandler;)V",
            ) => {
                self.rejection_handler(id, Some(arg(1)?))?;
                return Ok(0);
            }
            (
                POOL,
                "getRejectedExecutionHandler",
                "()Ljava/util/concurrent/RejectedExecutionHandler;",
            ) => return self.rejection_handler(id, None),
            (SEMAPHORE, _, _) => {
                return self.permits(m, id, args.get(1..).context("缺少 Semaphore")?);
            }
            (LATCH, "<init>", "(I)V") => {
                let n = arg(1)? as i32;
                if n < 0 {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "計數不能為負");
                }
                self.obj_mut(id)?.scalar = n as u64;
            }
            (LATCH, "countDown", "()V") => {
                self.obj_mut(id)?.scalar = self.obj(id)?.scalar.saturating_sub(1);
            }
            (LATCH, "await", "()V" | "(JLjava/util/concurrent/TimeUnit;)Z") => {
                let current = self.current_thread()?;
                let state = self.threads.get_mut(&current).context("缺少執行緒")?;
                if std::mem::take(&mut state.interrupted) {
                    return self.exception("Ljava/lang/InterruptedException;", "等待遭中斷");
                }
                let until = if sig == "()V" {
                    None
                } else {
                    let unit = arg(3)?;
                    if unit == 0 {
                        return self.exception("Ljava/lang/NullPointerException;", "缺少時間單位");
                    }
                    let count = api::pair(args, 1)? as i64;
                    let ns = (count.max(0) as u64)
                        .saturating_mul(self.time_unit_ns(unit)?)
                        .min(i64::MAX as u64);
                    Some(
                        Instant::now()
                            .checked_add(Duration::from_nanos(ns))
                            .context("等待期限溢位")?,
                    )
                };
                if self.obj(id)?.scalar == 0 {
                    return Ok(u32::from(sig.ends_with('Z')));
                }
                if until.is_some_and(|t| Instant::now() >= t) {
                    return Ok(0);
                }
                if self.running_thread == 0 {
                    return self.park_main(WaitFor::Latch(id), until);
                }
                return self.suspend(WaitFor::Latch(id), until);
            }
            (CONDITION, "<init>" | "close", "()V") => self.obj_mut(id)?.scalar = 0,
            (CONDITION, "<init>", "(Z)V") => self.obj_mut(id)?.scalar = u64::from(arg(1)? != 0),
            (CONDITION, "open", "()V") => self.obj_mut(id)?.scalar = 1,
            (CONDITION, "block", "()V" | "(J)Z") => {
                if self.obj(id)?.scalar != 0 {
                    return Ok(u32::from(sig == "(J)Z"));
                }
                let ms = if sig == "(J)Z" {
                    api::pair(args, 1)? as i64
                } else {
                    0
                };
                if ms < 0 {
                    return Ok(0);
                }
                // 零表示無期限。條件開啟後所有等待者都可繼續，不消耗 unpark 許可。
                let until = if ms == 0 {
                    None
                } else {
                    Some(
                        Instant::now()
                            .checked_add(Duration::from_millis(ms as u64))
                            .context("等待期限溢位")?,
                    )
                };
                if self.running_thread == 0 {
                    return self.park_main(WaitFor::Condition(id), until);
                }
                return self.suspend(WaitFor::Condition(id), until);
            }
            (REFERENCES, "<init>", "(I)V") => {
                let n = arg(1)? as i32;
                if n < 0 {
                    return self
                        .exception("Ljava/lang/NegativeArraySizeException;", "長度不能為負數");
                }
                ensure!(n <= 65536, "原子陣列過長");
                self.charge(n as usize * 4)?;
                self.obj_mut(id)?.items = vec![0; n as usize];
            }
            (REFERENCES, "length", "()I") => return Ok(self.obj(id)?.items.len() as u32),
            (REFERENCES, "get", "(I)Ljava/lang/Object;")
            | (REFERENCES, "set" | "lazySet", "(ILjava/lang/Object;)V")
            | (REFERENCES, "getAndSet", "(ILjava/lang/Object;)Ljava/lang/Object;")
            | (
                REFERENCES,
                "compareAndSet" | "weakCompareAndSet",
                "(ILjava/lang/Object;Ljava/lang/Object;)Z",
            ) => {
                let index = arg(1)? as usize;
                let Some(&prev) = self.obj(id)?.items.get(index) else {
                    return self
                        .exception("Ljava/lang/IndexOutOfBoundsException;", "原子陣列索引越界");
                };
                if name == "get" {
                    return Ok(prev);
                }
                let cmp = matches!(name, "compareAndSet" | "weakCompareAndSet");
                if cmp && arg(2)? != prev {
                    return Ok(0);
                }
                let value = arg(if cmp { 3 } else { 2 })?;
                if value != 0 {
                    self.obj(value)?;
                }
                self.obj_mut(id)?.items[index] = value;
                return Ok(if name == "getAndSet" {
                    prev
                } else {
                    cmp.into()
                });
            }
            (
                THREAD,
                "getDefaultUncaughtExceptionHandler",
                "()Ljava/lang/Thread$UncaughtExceptionHandler;",
            ) => return Ok(self.uncaught),
            (
                THREAD,
                "setDefaultUncaughtExceptionHandler",
                "(Ljava/lang/Thread$UncaughtExceptionHandler;)V",
            ) => self.uncaught = arg(0)?,
            (
                THREAD,
                "setUncaughtExceptionHandler",
                "(Ljava/lang/Thread$UncaughtExceptionHandler;)V",
            ) => {
                let value = arg(1)?;
                ensure!(
                    value == 0
                        || self.is_type(value, "Ljava/lang/Thread$UncaughtExceptionHandler;")?,
                    "未捕捉例外處理器型別不符"
                );
                self.threads.get_mut(&id).context("找不到執行緒")?.handler = value;
            }
            (
                THREAD,
                "getUncaughtExceptionHandler",
                "()Ljava/lang/Thread$UncaughtExceptionHandler;",
            )
            | (THREAD, "getThreadGroup", "()Ljava/lang/ThreadGroup;") => {
                let state = self.threads.get(&id).context("找不到執行緒")?;
                if name == "getUncaughtExceptionHandler" && state.handler != 0 {
                    return Ok(state.handler);
                }
                if state.done {
                    return Ok(0);
                }
                return Ok(state.group);
            }
            (
                "Ljava/lang/ThreadGroup;",
                "<init>",
                "(Ljava/lang/String;)V" | "(Ljava/lang/ThreadGroup;Ljava/lang/String;)V",
            ) => {
                let parent = if args.len() == 2 {
                    let current = self.current_thread()?;
                    self.threads[&current].group
                } else {
                    arg(1)?
                };
                let label = *args.last().context("缺少群組名稱")?;
                if parent == 0 || label == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少群組父層或名稱");
                }
                ensure!(
                    parent != id
                        && self.obj(id)?.base_context == 0
                        && self.is_type(parent, "Ljava/lang/ThreadGroup;")?,
                    "無效的執行緒群組"
                );
                self.charge(4)?;
                self.obj_mut(id)?.text = self.obj(label)?.text.clone();
                self.obj_mut(id)?.base_context = parent;
                self.obj_mut(parent)?.items.push(id);
            }
            ("Ljava/lang/ThreadGroup;", "getParent", "()Ljava/lang/ThreadGroup;") => {
                return Ok(self.obj(id)?.base_context);
            }
            ("Ljava/lang/ThreadGroup;", "activeCount" | "activeGroupCount", "()I")
            | (THREAD, "activeCount", "()I")
            | (THREAD, "enumerate", "([Ljava/lang/Thread;)I")
            | (
                "Ljava/lang/ThreadGroup;",
                "enumerate",
                "([Ljava/lang/Thread;)I"
                | "([Ljava/lang/Thread;Z)I"
                | "([Ljava/lang/ThreadGroup;)I"
                | "([Ljava/lang/ThreadGroup;Z)I",
            ) => {
                let root = if owner == THREAD {
                    let current = self.current_thread()?;
                    self.threads[&current].group
                } else {
                    id
                };
                let groups = name == "activeGroupCount" || sig.contains("[Ljava/lang/ThreadGroup;");
                let recursive = args.get(2).copied().unwrap_or(1) != 0;
                let mut seen = std::collections::HashSet::from([root]);
                let mut pending = vec![root];
                let mut pos = 0;
                while pos < pending.len() && (recursive || (pos == 0 && groups)) {
                    for child in &self.obj(pending[pos])?.items {
                        ensure!(seen.insert(*child), "重複的執行緒群組");
                        pending.push(*child);
                    }
                    pos += 1;
                }
                let values = if groups {
                    pending.into_iter().skip(1).collect::<Vec<_>>()
                } else {
                    let mut threads: Vec<_> = self
                        .threads
                        .iter()
                        .filter(|(_, state)| {
                            state.started && !state.done && seen.contains(&state.group)
                        })
                        .map(|(k, _)| *k)
                        .collect();
                    threads.sort_unstable();
                    threads
                };
                if name != "enumerate" {
                    return Ok(values.len() as u32);
                }
                let target = arg(usize::from(owner != THREAD))?;
                if target == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少列舉陣列");
                }
                let arr = self.obj(target)?;
                let component = arr.ty.strip_prefix('[').context("列舉需要陣列")?.to_owned();
                let n = arr.items.len().min(values.len());
                for (index, &entry) in values.iter().take(n).enumerate() {
                    if !self.is_type(entry, &component)? {
                        return self
                            .exception("Ljava/lang/ArrayStoreException;", "群組元素型別不合");
                    }
                    self.obj_mut(target)?.items[index] = entry;
                }
                return Ok(n as u32);
            }
            ("Ljava/lang/ThreadGroup;", "getName", "()Ljava/lang/String;") => {
                return self.string(&self.obj(id)?.text.clone());
            }
            (
                "Ljava/lang/ThreadGroup;",
                "uncaughtException",
                "(Ljava/lang/Thread;Ljava/lang/Throwable;)V",
            ) => {
                let error = arg(2)?;
                if self.uncaught == 0 || self.uncaught == id {
                    return self.throw(error);
                }
                let original = self.exception_detail(error)?;
                self.invoke(
                    &Member::new("Ljava/lang/Thread$UncaughtExceptionHandler;", name, sig),
                    &[self.uncaught, arg(1)?, error],
                    0x72,
                )
                .with_context(|| format!("處理原始例外 {original} 時發生錯誤"))?;
            }
            (SUPPORT, "unpark", "(Ljava/lang/Thread;)V") => {
                if let Some(state) = self.threads.get_mut(&id)
                    && state.started
                    && !state.done
                {
                    state.permit = true;
                }
            }
            (SUPPORT, "park", "()V" | "(Ljava/lang/Object;)V")
            | (SUPPORT, "parkNanos", "(J)V" | "(Ljava/lang/Object;J)V") => {
                let with_blocker = sig.starts_with("(L");
                let until = if name == "parkNanos" {
                    let ns = api::pair(args, usize::from(with_blocker))? as i64;
                    if ns <= 0 {
                        return Ok(0);
                    }
                    Some(
                        Instant::now()
                            .checked_add(Duration::from_nanos(ns as u64))
                            .context("等待期限溢位")?,
                    )
                } else {
                    None
                };
                let current = self.current_thread()?;
                let state = self.threads.get_mut(&current).context("缺少執行緒")?;
                if std::mem::take(&mut state.permit) || state.interrupted {
                    return Ok(0);
                }
                let blocker = if with_blocker { id } else { 0 };
                if blocker != 0 {
                    self.obj(blocker)?;
                }
                if self.running_thread == 0 {
                    return self.park_main(WaitFor::Park(blocker), until);
                }
                return self.suspend(WaitFor::Park(blocker), until);
            }
            (SUPPORT, "getBlocker", "(Ljava/lang/Thread;)Ljava/lang/Object;") => {
                if id == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少執行緒");
                }
                if id == self.thread {
                    return Ok(self.main_blocker);
                }
                return Ok(self.waits.get(&id).map_or(0, |w| w.reason.blocker()));
            }
            (THREAD, "sleep", "(J)V" | "(JI)V") | ("Landroid/os/SystemClock;", "sleep", "(J)V") => {
                let clock = owner != THREAD;
                let millis = api::pair(args, 0)? as i64;
                if clock && millis <= 0 {
                    return Ok(0);
                }
                let nanos = args.get(2).copied().unwrap_or(0);
                if millis < 0 || nanos >= 1_000_000 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "無效的睡眠期限");
                }
                let current = self.current_thread()?;
                // SystemClock.sleep 等到期限並保留中斷旗標，Thread.sleep 則拋出例外。
                if !clock
                    && std::mem::take(
                        &mut self
                            .threads
                            .get_mut(&current)
                            .context("缺少執行緒")?
                            .interrupted,
                    )
                {
                    return self.exception("Ljava/lang/InterruptedException;", "睡眠遭中斷");
                }
                if millis == 0 && nanos == 0 {
                    return Ok(0);
                }
                let duration =
                    Duration::from_millis(millis as u64) + Duration::from_nanos(u64::from(nanos));
                // 短暫的主執行緒 sleep 保留原生呼叫堆疊，不啟動另一套訊息迴圈。
                if self.running_thread == 0 {
                    ensure!(
                        duration <= Duration::from_millis(100)
                            && self.started.elapsed().saturating_add(duration) < self.event_timeout,
                        "主執行緒睡眠時間過長"
                    );
                    std::thread::sleep(duration);
                    return self.tick().map(|_| 0);
                }
                return self.suspend(
                    if clock {
                        WaitFor::ClockSleep
                    } else {
                        WaitFor::Sleep
                    },
                    Some(
                        Instant::now()
                            .checked_add(duration)
                            .context("睡眠期限溢位")?,
                    ),
                );
            }
            (THREAD, "holdsLock", "(Ljava/lang/Object;)Z") => {
                if id == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "未指定物件");
                }
                return Ok(u32::from(self.holds_monitor(id)));
            }
            (THREAD, "currentThread", "()Ljava/lang/Thread;") => return self.current_thread(),
            (THREAD, "getStackTrace", "()[Ljava/lang/StackTraceElement;") => {
                if self.current_thread()? != id {
                    return self.array("[Ljava/lang/StackTraceElement;", 0);
                }
                let frames = self.call_stack.iter().rev().cloned().collect::<Vec<_>>();
                return self.trace_elements(&frames);
            }
            (THREAD, "setName", "(Ljava/lang/String;)V") => {
                self.obj_mut(id)?.text = self.obj(arg(1)?)?.text.clone()
            }
            (THREAD, "getName", "()Ljava/lang/String;") => {
                return self.string(&self.obj(id)?.text.clone());
            }
            (
                THREAD,
                "<init>",
                "()V"
                | "(Ljava/lang/String;)V"
                | "(Ljava/lang/Runnable;)V"
                | "(Ljava/lang/Runnable;Ljava/lang/String;)V"
                | "(Ljava/lang/ThreadGroup;Ljava/lang/Runnable;)V"
                | "(Ljava/lang/ThreadGroup;Ljava/lang/String;)V"
                | "(Ljava/lang/ThreadGroup;Ljava/lang/Runnable;Ljava/lang/String;)V"
                | "(Ljava/lang/ThreadGroup;Ljava/lang/Runnable;Ljava/lang/String;J)V",
            ) => {
                let grouped = sig.starts_with("(Ljava/lang/ThreadGroup;");
                let group = if grouped { arg(1)? } else { 0 };
                if group != 0 {
                    ensure!(
                        self.is_type(group, "Ljava/lang/ThreadGroup;")?,
                        "執行緒群組型別不符"
                    )
                }
                let task = if sig.contains("Ljava/lang/Runnable;") {
                    arg(if grouped { 2 } else { 1 })?
                } else {
                    0
                };
                if task != 0 {
                    self.obj(task)?;
                }
                let name = if sig.contains("Ljava/lang/String;") {
                    let value = arg(1
                        + usize::from(grouped)
                        + usize::from(sig.contains("Ljava/lang/Runnable;")))?;
                    if value == 0 {
                        return self.exception("Ljava/lang/NullPointerException;", "Thread.name");
                    }
                    self.obj(value)?.text.clone()
                } else {
                    format!("Thread-{id}")
                };
                ensure!(!self.threads.contains_key(&id), "重複初始化執行緒");
                let parent = self.current_thread()?;
                let state = &self.threads[&parent];
                self.threads.insert(
                    id,
                    ThreadState {
                        group: if group == 0 { state.group } else { group },
                        daemon: state.daemon,
                        priority: state.priority,
                        nice: state.nice,
                        loader: state.loader,
                        ..Default::default()
                    },
                );
                let obj = self.obj_mut(id)?;
                obj.text = name;
                obj.listener = task;
            }
            (THREAD, "join", "()V" | "(J)V" | "(JI)V") => {
                if !self.threads.get(&id).is_some_and(|s| s.started && !s.done) {
                    return Ok(0);
                }
                let ms = if sig == "()V" {
                    0
                } else {
                    u64::from(arg(1)?) | (u64::from(arg(2)?) << 32)
                };
                let ns = if sig == "(JI)V" { arg(3)? } else { 0 };
                if ms > i64::MAX as u64 || ns >= 1_000_000 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "等待時間不合法");
                }
                let ms = ms + u64::from(ns != 0);
                let until = if ms == 0 {
                    None
                } else {
                    Instant::now().checked_add(Duration::from_millis(ms))
                };
                let reason = WaitFor::Join(id);
                return if self.running_thread == 0 {
                    self.park_main(reason, until)
                } else {
                    self.suspend(reason, until)
                };
            }
            (THREAD, "start", "()V") => {
                ensure!(self.pending.len() < 4096, "工作佇列過長");
                let state = self.threads.get_mut(&id).context("尚未建立執行緒")?;
                if state.started {
                    return self.exception("Ljava/lang/IllegalThreadStateException;", "已啟動");
                }
                state.started = true;
                self.pending.push_back(Task::Start(id));
            }
            (THREAD, "run", "()V") => {
                let task = self.obj(id)?.listener;
                if task != 0 {
                    ensure!(self.depth < 48, "Runnable 呼叫過深");
                    self.depth += 1;
                    let result = self.run_task(Task::Post(0, task));
                    self.depth -= 1;
                    result?;
                }
            }
            (THREAD, "isAlive", "()Z") => {
                return Ok(self
                    .threads
                    .get(&id)
                    .is_some_and(|s| s.started && !s.done)
                    .into());
            }
            (THREAD, "getContextClassLoader", "()Ljava/lang/ClassLoader;") => {
                return Ok(self.threads.get(&id).context("缺少執行緒")?.loader);
            }
            (THREAD, "setContextClassLoader", "(Ljava/lang/ClassLoader;)V") => {
                let loader = arg(1)?;
                // 僅切換已在本 App 載入的受控 DEX，不從物件名稱或主機路徑取得新程式碼。
                if !self.known_loader(loader) {
                    return self.exception("Ljava/lang/SecurityException;", "未登記的類別載入器");
                }
                self.threads.get_mut(&id).context("缺少執行緒")?.loader = loader;
            }
            (THREAD, "getPriority", "()I") => {
                return Ok(self.threads.get(&id).context("缺少執行緒")?.priority);
            }
            (THREAD, "setPriority", "(I)V") => {
                let n = arg(1)?;
                if !(1..=10).contains(&n) {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "priority");
                }
                self.threads.get_mut(&id).context("缺少執行緒")?.priority = n;
            }
            (THREAD, "isDaemon", "()Z") => {
                return Ok(self.threads.get(&id).context("缺少執行緒")?.daemon.into());
            }
            (THREAD, "setDaemon", "(Z)V") => {
                let state = self.threads.get_mut(&id).context("缺少執行緒")?;
                if state.started && !state.done {
                    return self.exception("Ljava/lang/IllegalThreadStateException;", "正在執行");
                }
                state.daemon = arg(1)? != 0;
            }
            (THREAD, "interrupt", "()V") => {
                let state = self.threads.get_mut(&id).context("缺少執行緒")?;
                if state.started && !state.done {
                    state.interrupted = true;
                }
            }
            (THREAD, "interrupted", "()Z") => {
                let thread = self.current_thread()?;
                return Ok(std::mem::take(
                    &mut self
                        .threads
                        .get_mut(&thread)
                        .context("缺少執行緒")?
                        .interrupted,
                )
                .into());
            }
            (THREAD, "isInterrupted", "()Z") => {
                return Ok(self
                    .threads
                    .get(&id)
                    .context("缺少執行緒")?
                    .interrupted
                    .into());
            }
            (
                "Ljava/util/concurrent/Executors$DefaultThreadFactory;",
                "newThread",
                "(Ljava/lang/Runnable;)Ljava/lang/Thread;",
            ) => {
                let thread = self.named(THREAD, "")?;
                self.concurrent(
                    &Member::new(THREAD, "<init>", "(Ljava/lang/Runnable;)V"),
                    &[thread, arg(1)?],
                )?;
                return Ok(thread);
            }
            (
                POOL,
                "<init>",
                "(IIJLjava/util/concurrent/TimeUnit;Ljava/util/concurrent/BlockingQueue;)V"
                | "(IIJLjava/util/concurrent/TimeUnit;Ljava/util/concurrent/BlockingQueue;Ljava/util/concurrent/ThreadFactory;)V"
                | "(IIJLjava/util/concurrent/TimeUnit;Ljava/util/concurrent/BlockingQueue;Ljava/util/concurrent/RejectedExecutionHandler;)V"
                | "(IIJLjava/util/concurrent/TimeUnit;Ljava/util/concurrent/BlockingQueue;Ljava/util/concurrent/ThreadFactory;Ljava/util/concurrent/RejectedExecutionHandler;)V",
            ) => {
                let (core, max, keep) = (arg(1)?, arg(2)?, api::pair(args, 3)?);
                if core > max || max as i32 <= 0 || (keep as i64) < 0 {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "無效的執行緒池容量或等待時間",
                    );
                }
                let unit = arg(5)?;
                let queue = arg(6)?;
                if unit == 0 || queue == 0 || args.get(7) == Some(&0) {
                    return self.exception(
                        "Ljava/lang/NullPointerException;",
                        "缺少時間單位、工作佇列或執行緒工廠",
                    );
                }
                if sig.ends_with("Ljava/util/concurrent/RejectedExecutionHandler;)V") {
                    self.rejection_handler(id, args.last().copied())?;
                }
                let factory = if sig.contains("Ljava/util/concurrent/ThreadFactory;") {
                    arg(7)?
                } else {
                    self.named("Ljava/util/concurrent/Executors$DefaultThreadFactory;", "")?
                };
                ensure!(
                    matches!(
                        self.obj(queue)?.ty.as_str(),
                        BLOCKING | BLOCKING_DEQUE | SYNC_QUEUE | ARRAY_QUEUE | PRIORITY_BLOCKING
                    ),
                    "尚未支援此執行緒池佇列"
                );
                let keep_alive = keep
                    .saturating_mul(self.time_unit_ns(unit)?)
                    .min(i64::MAX as u64);
                self.charge(80)?;
                self.pools.insert(
                    id,
                    Pool {
                        core,
                        max,
                        queue,
                        factory,
                        keep_alive,
                        remove_cancelled: false,
                        active: 0,
                        timeout: false,
                    },
                );
            }
            (POOL, "getQueue", "()Ljava/util/concurrent/BlockingQueue;")
                if self.pools.contains_key(&id) =>
            {
                return Ok(self.pools[&id].queue);
            }
            (POOL, "getThreadFactory", "()Ljava/util/concurrent/ThreadFactory;")
                if self.pools.contains_key(&id) =>
            {
                return Ok(self.pools[&id].factory);
            }
            (POOL, "getCorePoolSize" | "getMaximumPoolSize" | "getActiveCount", "()I")
                if self.pools.contains_key(&id) =>
            {
                let pool = self.pools[&id];
                return Ok(match name {
                    "getCorePoolSize" => pool.core,
                    "getMaximumPoolSize" => pool.max,
                    _ => pool.active,
                });
            }
            (POOL, "setKeepAliveTime", "(JLjava/util/concurrent/TimeUnit;)V") => {
                let n = api::pair(args, 1)? as i64;
                let unit = arg(3)?;
                if unit == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少時間單位");
                }
                let scale = self.time_unit_ns(unit)?;
                let pool = self.pools.get_mut(&id).context("缺少執行緒池")?;
                if n < 0 || n == 0 && pool.timeout {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "閒置期限無效");
                }
                pool.keep_alive = (n as u64).saturating_mul(scale).min(i64::MAX as u64);
            }
            (POOL, "setCorePoolSize" | "setMaximumPoolSize", "(I)V") => {
                let count = arg(1)?;
                let is_scheduled = self.is_type(id, SCHEDULER)?;
                let pool = self.pools.get_mut(&id).context("缺少執行緒池")?;
                if (count as i32) < 0
                    || name == "setCorePoolSize" && count > pool.max && !is_scheduled
                    || name == "setMaximumPoolSize" && (count == 0 || count < pool.core)
                {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "執行緒數無效");
                }
                if name == "setCorePoolSize" {
                    pool.core = count;
                    if is_scheduled {
                        pool.max = pool.max.max(count);
                    }
                } else {
                    pool.max = count;
                }
            }
            (POOL, "remove", "(Ljava/lang/Runnable;)Z") => {
                let queue = self.pools.get(&id).context("缺少執行緒池")?.queue;
                let target = arg(1)?;
                let before = self.scheduled.len();
                self.scheduled
                    .retain(|(_, task), pool| *pool != id || *task != target);
                if self.scheduled.len() != before {
                    return Ok(1);
                }
                return self.api(
                    &Member::new(BLOCKING, "remove", "(Ljava/lang/Object;)Z"),
                    &[queue, target],
                );
            }
            (POOL, "allowCoreThreadTimeOut", "(Z)V") if self.pools.contains_key(&id) => {
                let timeout = arg(1)? != 0;
                let pool = self.pools.get_mut(&id).context("缺少執行緒池")?;
                if timeout && pool.keep_alive == 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "閒置期限必須為正");
                }
                pool.timeout = timeout;
            }
            (POOL, "allowsCoreThreadTimeOut", "()Z") if self.pools.contains_key(&id) => {
                return Ok(self.pools[&id].timeout.into());
            }
            (
                EXEC,
                "newScheduledThreadPool",
                "(I)Ljava/util/concurrent/ScheduledExecutorService;"
                | "(ILjava/util/concurrent/ThreadFactory;)Ljava/util/concurrent/ScheduledExecutorService;",
            )
            | (
                EXEC,
                "newSingleThreadScheduledExecutor",
                "()Ljava/util/concurrent/ScheduledExecutorService;"
                | "(Ljava/util/concurrent/ThreadFactory;)Ljava/util/concurrent/ScheduledExecutorService;",
            )
            | (
                SCHEDULER,
                "<init>",
                "(I)V"
                | "(ILjava/util/concurrent/ThreadFactory;)V"
                | "(ILjava/util/concurrent/RejectedExecutionHandler;)V"
                | "(ILjava/util/concurrent/ThreadFactory;Ljava/util/concurrent/RejectedExecutionHandler;)V",
            ) => {
                let single = name == "newSingleThreadScheduledExecutor";
                let constructor = name == "<init>";
                let count = if single {
                    1
                } else {
                    arg(usize::from(constructor))?
                };
                if (count as i32) < 0 {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "執行緒池容量不可為負",
                    );
                }
                let factory = if sig.contains("ThreadFactory;") {
                    let f = arg(usize::from(!single) + usize::from(constructor))?;
                    if f == 0 {
                        return self
                            .exception("Ljava/lang/NullPointerException;", "缺少執行緒工廠");
                    }
                    f
                } else {
                    self.named("Ljava/util/concurrent/Executors$DefaultThreadFactory;", "")?
                };
                let queue = self.named(BLOCKING, "")?;
                self.obj_mut(queue)?.scalar = i32::MAX as u64;
                let pool = if constructor {
                    if sig.ends_with("Ljava/util/concurrent/RejectedExecutionHandler;)V") {
                        self.rejection_handler(id, args.last().copied())?;
                    }
                    id
                } else {
                    self.named(SCHEDULER, "")?
                };
                self.charge(80)?;
                self.pools.insert(
                    pool,
                    Pool {
                        core: count,
                        max: count.max(1),
                        active: 0,
                        queue,
                        factory,
                        keep_alive: 0,
                        remove_cancelled: false,
                        timeout: false,
                    },
                );
                return Ok(if constructor { 0 } else { pool });
            }
            (
                SCHEDULER,
                "schedule",
                "(Ljava/lang/Runnable;JLjava/util/concurrent/TimeUnit;)Ljava/util/concurrent/ScheduledFuture;"
                | "(Ljava/util/concurrent/Callable;JLjava/util/concurrent/TimeUnit;)Ljava/util/concurrent/ScheduledFuture;",
            )
            | (
                SCHEDULER,
                "scheduleAtFixedRate" | "scheduleWithFixedDelay",
                "(Ljava/lang/Runnable;JJLjava/util/concurrent/TimeUnit;)Ljava/util/concurrent/ScheduledFuture;",
            ) => {
                if self.obj(id)?.scalar != 0 {
                    return self.exception(
                        "Ljava/util/concurrent/RejectedExecutionException;",
                        "執行緒池已關閉",
                    );
                }
                let task = arg(1)?;
                let repeat = name != "schedule";
                let unit = arg(if repeat { 6 } else { 4 })?;
                if task == 0 || unit == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少工作或時間單位");
                }
                ensure!(self.scheduled.len() < 4096, "排程工作過多");
                let scale = self.time_unit_ns(unit)?;
                let span =
                    |n: u64| Duration::from_nanos(n.saturating_mul(scale).min(i64::MAX as u64));
                let delay = (api::pair(args, 2)? as i64).max(0) as u64;
                let due = Instant::now()
                    .checked_add(span(delay))
                    .context("排程時間過長")?;
                let period = if repeat {
                    let n = api::pair(args, 4)? as i64;
                    if n <= 0 {
                        return self
                            .exception("Ljava/lang/IllegalArgumentException;", "週期須大於零");
                    }
                    Some(Periodic {
                        pool: id,
                        interval: span(n as u64),
                        planned: (name == "scheduleAtFixedRate").then_some(due),
                    })
                } else {
                    None
                };
                let future = self.named(DELAYED, "")?;
                if let Some(p) = period {
                    self.charge(std::mem::size_of::<Periodic>() + 16)?;
                    self.obj_mut(future)?.text = "periodic".into();
                    self.obj_mut(future)?.listener = task;
                    self.periodic.insert(future, p);
                } else {
                    self.future_init(
                        future,
                        task,
                        sig.starts_with("(Ljava/lang/Runnable;").then_some(0),
                    )?;
                }
                self.charge(48)?;
                self.put_instance_field(
                    future,
                    &Member::new(DELAYED, "time", "J"),
                    Self::schedule_ns(due),
                )?;
                self.scheduled.insert((due, future), id);
                return Ok(future);
            }
            (SCHEDULER, "setRemoveOnCancelPolicy", "(Z)V") => {
                self.pools
                    .get_mut(&id)
                    .context("缺少排程池")?
                    .remove_cancelled = arg(1)? != 0;
            }
            (SCHEDULER, "getRemoveOnCancelPolicy", "()Z") => {
                return Ok(self
                    .pools
                    .get(&id)
                    .context("缺少排程池")?
                    .remove_cancelled
                    .into());
            }
            (POOL, "purge", "()V") => {
                self.scheduled.retain(|(_, key), owner| {
                    *owner != id || self.objects[*key as usize].scalar != 3
                });
            }
            (SCHEDULER, "isTerminated", "()Z") if self.scheduled.values().any(|v| *v == id) => {
                return Ok(0);
            }
            (SCHEDULER, "shutdown", "()V") => {
                self.obj_mut(id)?.scalar = 1;
                // 預設保留已接受的一次性工作，停止週期性工作（含已派送、尚未開始者）。
                self.periodic.retain(|key, p| {
                    if p.pool != id {
                        return true;
                    }
                    self.objects[*key as usize].scalar = 3;
                    false
                });
                self.scheduled.retain(|(_, key), pool| {
                    *pool != id || self.objects[*key as usize].scalar != 3
                });
            }
            (SCHEDULER, _, _) => return self.concurrent(&Member::new(POOL, name, sig), args),
            (DELAYED, "isDone", "()Z") => return Ok((self.obj(id)?.scalar >= 2).into()),
            (DELAYED, "isCancelled", "()Z") => return Ok((self.obj(id)?.scalar == 3).into()),
            (DELAYED, "cancel", "(Z)Z") => return self.cancel_scheduled(id),
            (DELAYED, "isPeriodic", "()Z") => return Ok((self.obj(id)?.text == "periodic").into()),
            (DELAYED, "get" | "set" | "setException" | "done", _) => {
                return self.concurrent(&Member::new(FUTURE, name, sig), args);
            }
            (DELAYED, "run", "()V") if self.obj(id)?.text != "periodic" => {
                return self.concurrent(&Member::new(FUTURE, name, sig), args);
            }
            (DELAYED, "run", "()V") => {
                let future = self.obj_mut(id)?;
                if future.scalar != 0 {
                    return Ok(0);
                }
                future.scalar = 1;
                let task = future.listener;
                if let Err(err) = self.run_task(Task::Post(0, task)) {
                    // Java 例外結束這份 Future。未支援的操作仍必須讓外層知道。
                    let Some(error) = exceptions::thrown_id(&err) else {
                        return Err(err);
                    };
                    self.periodic.remove(&id);
                    if self.obj(id)?.scalar != 3 {
                        self.obj_mut(id)?.scalar = 4;
                        self.obj_mut(id)?.listener = error;
                    }
                } else if self.obj(id)?.scalar != 3 {
                    if let Some(p) = self.periodic.get_mut(&id) {
                        ensure!(self.scheduled.len() < 4096, "排程工作過多");
                        let next = p
                            .planned
                            .unwrap_or_else(Instant::now)
                            .checked_add(p.interval)
                            .context("排程時間過長")?;
                        if p.planned.is_some() {
                            p.planned = Some(next);
                        }
                        let pool = p.pool;
                        self.put_instance_field(
                            id,
                            &Member::new(DELAYED, "time", "J"),
                            Self::schedule_ns(next),
                        )?;
                        self.scheduled.insert((next, id), pool);
                        self.obj_mut(id)?.scalar = 0;
                    } else {
                        self.obj_mut(id)?.scalar = 2;
                    }
                }
            }
            (
                EXEC,
                "callable",
                "(Ljava/lang/Runnable;)Ljava/util/concurrent/Callable;"
                | "(Ljava/lang/Runnable;Ljava/lang/Object;)Ljava/util/concurrent/Callable;",
            ) => {
                if id == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少工作");
                }
                let adapter = self.named(ADAPTER, "")?;
                let f = self.obj_mut(adapter)?;
                f.id = id;
                f.listener = args.get(1).copied().unwrap_or(0);
                return Ok(adapter);
            }
            (ADAPTER, "call", "()Ljava/lang/Object;") => {
                let task = self.obj(id)?.id;
                let mut result = self.invoke(
                    &Member::new("Ljava/lang/Runnable;", "run", "()V"),
                    &[task],
                    0x72,
                );
                let value = self.obj(id)?.listener;
                if let Err(e) = &mut result
                    && let Some(wait) = e.downcast_mut::<Waiting>()
                {
                    wait.completion(Completion::Fixed(value))?;
                }
                return result.map(|_| value);
            }
            (
                EXEC,
                "unconfigurableExecutorService",
                "(Ljava/util/concurrent/ExecutorService;)Ljava/util/concurrent/ExecutorService;",
            )
            | (
                EXEC,
                "unconfigurableScheduledExecutorService",
                "(Ljava/util/concurrent/ScheduledExecutorService;)Ljava/util/concurrent/ScheduledExecutorService;",
            ) => {
                let ty = if name == "unconfigurableExecutorService" {
                    SERVICE
                } else {
                    TIMED_SERVICE
                };
                if id == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少執行服務");
                }
                ensure!(self.is_type(id, ty)?, "執行服務型別不符");
                let obj = self.obj(id)?;
                let target = if matches!(obj.ty.as_str(), SERVICE | TIMED_SERVICE) {
                    obj.listener
                } else {
                    id
                };
                let wrapper = self.named(ty, "")?;
                self.obj_mut(wrapper)?.listener = target;
                return Ok(wrapper);
            }
            (SERVICE | TIMED_SERVICE, _, _) => {
                let valid =
                    |ty| types::methods(ty).any(|(n, s, f)| n == name && s == sig && f & 9 == 1);
                ensure!(
                    valid("Ljava/util/concurrent/Executor;")
                        || valid(SERVICE)
                        || owner == TIMED_SERVICE && valid(TIMED_SERVICE),
                    "非公開執行服務方法"
                );
                let mut forwarded = args.to_vec();
                forwarded[0] = self.obj(id)?.listener;
                return Ok(self.invoke(m, &forwarded, 0x72)? as u32);
            }
            (EXEC, "defaultThreadFactory", "()Ljava/util/concurrent/ThreadFactory;") => {
                return self.named("Ljava/util/concurrent/Executors$DefaultThreadFactory;", "");
            }
            (
                EXEC,
                "newFixedThreadPool",
                "(I)Ljava/util/concurrent/ExecutorService;"
                | "(ILjava/util/concurrent/ThreadFactory;)Ljava/util/concurrent/ExecutorService;",
            )
            | (
                EXEC,
                "newSingleThreadExecutor" | "newCachedThreadPool",
                "()Ljava/util/concurrent/ExecutorService;"
                | "(Ljava/util/concurrent/ThreadFactory;)Ljava/util/concurrent/ExecutorService;",
            ) => {
                if name == "newFixedThreadPool" && arg(0)? as i32 <= 0 {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "執行緒數量必須大於零",
                    );
                }
                if sig.contains("ThreadFactory;") && args.last() == Some(&0) {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少執行緒工廠");
                }
                let cached = name == "newCachedThreadPool";
                let core = if name == "newFixedThreadPool" {
                    arg(0)?
                } else {
                    u32::from(!cached)
                };
                let queue = self.named(if cached { SYNC_QUEUE } else { BLOCKING }, "")?;
                if !cached {
                    self.obj_mut(queue)?.scalar = i32::MAX as u64;
                }
                let factory = if sig.contains("ThreadFactory;") {
                    *args.last().context("缺少執行緒工廠")?
                } else {
                    self.named("Ljava/util/concurrent/Executors$DefaultThreadFactory;", "")?
                };
                let pool = self.named(POOL, "")?;
                self.charge(80)?;
                self.pools.insert(
                    pool,
                    Pool {
                        core,
                        max: if cached { i32::MAX as u32 } else { core },
                        active: 0,
                        queue,
                        factory,
                        keep_alive: if cached { 60_000_000_000 } else { 0 },
                        remove_cancelled: false,
                        timeout: false,
                    },
                );
                return Ok(pool);
            }
            (
                POOL | ABSTRACT_EXEC,
                "newTaskFor",
                "(Ljava/util/concurrent/Callable;)Ljava/util/concurrent/RunnableFuture;"
                | "(Ljava/lang/Runnable;Ljava/lang/Object;)Ljava/util/concurrent/RunnableFuture;",
            ) => {
                let future = self.named(FUTURE, "")?;
                self.future_init(future, arg(1)?, args.get(2).copied())?;
                return Ok(future);
            }
            (
                POOL | ABSTRACT_EXEC,
                "invokeAll",
                "(Ljava/util/Collection;)Ljava/util/List;"
                | "(Ljava/util/Collection;JLjava/util/concurrent/TimeUnit;)Ljava/util/List;",
            ) => return self.invoke_all(id, arg(1)?, &args[2..]),
            (
                POOL | ABSTRACT_EXEC,
                "submit",
                "(Ljava/lang/Runnable;)Ljava/util/concurrent/Future;"
                | "(Ljava/lang/Runnable;Ljava/lang/Object;)Ljava/util/concurrent/Future;"
                | "(Ljava/util/concurrent/Callable;)Ljava/util/concurrent/Future;",
            ) => {
                if arg(1)? == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少要執行的工作");
                }
                let values = [id, arg(1)?, args.get(2).copied().unwrap_or(0)];
                let (parameters, count) = if sig.starts_with("(Ljava/util/concurrent/Callable;") {
                    (
                        "(Ljava/util/concurrent/Callable;)Ljava/util/concurrent/RunnableFuture;",
                        2,
                    )
                } else {
                    (
                        "(Ljava/lang/Runnable;Ljava/lang/Object;)Ljava/util/concurrent/RunnableFuture;",
                        3,
                    )
                };
                // 子類別可以覆寫工作包裝與排程。submit 本身不應搶先呼叫工作。
                let factory = Member::new(ABSTRACT_EXEC, "newTaskFor", parameters);
                let future = self.invoke(&factory, &values[..count], 0x6e)? as u32;
                self.invoke(
                    &Member::new(
                        "Ljava/util/concurrent/Executor;",
                        "execute",
                        "(Ljava/lang/Runnable;)V",
                    ),
                    &[id, future],
                    0x72,
                )?;
                return Ok(future);
            }
            (POOL, "execute", "(Ljava/lang/Runnable;)V") => {
                let task = arg(1)?;
                if task == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少工作");
                }
                if self.obj(id)?.scalar != 0 {
                    return self.reject_pool_task(id, task);
                }
                if self.pools.contains_key(&id) {
                    self.pool_execute(id, task)?;
                } else {
                    self.invoke(
                        &Member::new("Ljava/lang/Runnable;", "run", "()V"),
                        &[task],
                        0x72,
                    )?;
                }
                return Ok(0);
            }
            (POOL, "shutdownNow", "()Ljava/util/List;") => return self.stop_pool(id),
            (POOL, "shutdown", "()V") => {
                if self.obj(id)?.scalar == 0 {
                    self.obj_mut(id)?.scalar = 1;
                }
                self.notify_terminated(id)?;
            }
            // ThreadPoolExecutor 的預設受保護回呼沒有副作用，子類別可覆寫。
            (POOL, "terminated", "()V")
            | (POOL, "beforeExecute", "(Ljava/lang/Thread;Ljava/lang/Runnable;)V")
            | (POOL, "afterExecute", "(Ljava/lang/Runnable;Ljava/lang/Throwable;)V") => {
                return Ok(0);
            }
            (POOL, "isShutdown" | "isTerminated", "()Z") => {
                let idle =
                    name == "isShutdown" || self.pools.get(&id).is_none_or(|p| p.active == 0);
                return Ok((self.obj(id)?.scalar != 0 && idle).into());
            }
            (FUTURE, "<init>", "(Ljava/lang/Runnable;Ljava/lang/Object;)V") => {
                return self.future_init(id, arg(1)?, Some(arg(2)?));
            }
            (FUTURE, "<init>", "(Ljava/util/concurrent/Callable;)V") => {
                return self.future_init(id, arg(1)?, None);
            }
            (FUTURE, "done", "()V") => return Ok(0),
            (FUTURE, "run", "()V") => {
                let f = self.obj(id)?;
                if f.scalar != 0 {
                    return Ok(0);
                }
                let (task, call) = (f.id, f.text == "call");
                let current = self.current_thread()?;
                self.obj_mut(id)?.base_context = current;
                self.obj_mut(id)?.scalar = 1;
                let value = if call {
                    self.invoke(
                        &Member::new(
                            "Ljava/util/concurrent/Callable;",
                            "call",
                            "()Ljava/lang/Object;",
                        ),
                        &[task],
                        0x72,
                    )
                } else {
                    self.invoke(
                        &Member::new("Ljava/lang/Runnable;", "run", "()V"),
                        &[task],
                        0x72,
                    )
                };
                self.complete_future(id, value)?;
            }
            (FUTURE, "set", "(Ljava/lang/Object;)V") => self.future_finish(id, 2, arg(1)?)?,
            (FUTURE, "setException", "(Ljava/lang/Throwable;)V") => {
                self.future_finish(id, 4, arg(1)?)?
            }
            (FUTURE, "cancel", "(Z)Z") => {
                if self.obj(id)?.scalar >= 2 {
                    return Ok(0);
                }
                let runner = self.obj(id)?.base_context;
                if arg(1)? != 0 && runner != 0 {
                    self.threads
                        .get_mut(&runner)
                        .context("缺少工作執行緒")?
                        .interrupted = true;
                }
                self.future_finish(id, 3, 0)?;
                return Ok(1);
            }
            (
                FUTURE,
                "get",
                "()Ljava/lang/Object;" | "(JLjava/util/concurrent/TimeUnit;)Ljava/lang/Object;",
            ) => {
                let until = if sig.starts_with("(J") {
                    let unit = arg(3)?;
                    if unit == 0 {
                        return self.exception("Ljava/lang/NullPointerException;", "缺少時間單位");
                    }
                    let count = api::pair(args, 1)? as i64;
                    let ns = (count.max(0) as u64)
                        .saturating_mul(self.time_unit_ns(unit)?)
                        .min(i64::MAX as u64);
                    Some(
                        Instant::now()
                            .checked_add(Duration::from_nanos(ns))
                            .context("等待期限溢位")?,
                    )
                } else {
                    None
                };
                if self.obj(id)?.scalar < 2 {
                    let current = self.current_thread()?;
                    if std::mem::take(
                        &mut self
                            .threads
                            .get_mut(&current)
                            .context("缺少執行緒")?
                            .interrupted,
                    ) {
                        return self
                            .exception("Ljava/lang/InterruptedException;", "等待工作遭中斷");
                    }
                    if until.is_none_or(|t| Instant::now() < t) {
                        if self.running_thread != 0 {
                            return self.suspend(WaitFor::Future(id), until);
                        }
                        self.park_main(WaitFor::Future(id), until)?;
                    }
                }
                return self.future_result(id);
            }
            (FUTURE, "isDone", "()Z") => return Ok((self.obj(id)?.scalar >= 2).into()),
            (FUTURE, "isCancelled", "()Z") => return Ok((self.obj(id)?.scalar == 3).into()),
            (OWNABLE, "<init>", "()V") => self.obj_mut(id)?.listener = 0,
            (OWNABLE, "setExclusiveOwnerThread", "(Ljava/lang/Thread;)V") => {
                self.obj_mut(id)?.listener = arg(1)?
            }
            (OWNABLE, "getExclusiveOwnerThread", "()Ljava/lang/Thread;") => {
                return Ok(self.obj(id)?.listener);
            }
            (LOCK, "newCondition", "()Ljava/util/concurrent/locks/Condition;") => {
                let cond = self.named(LOCK_CONDITION, "")?;
                self.obj_mut(cond)?.listener = id;
                return Ok(cond);
            }
            (LOCK_CONDITION, _, _) => {
                let lock = self.obj(id)?.listener;
                if !self
                    .lock_holds
                    .contains_key(&(lock, self.running_thread, 0))
                {
                    return self.exception(
                        "Ljava/lang/IllegalMonitorStateException;",
                        "未持有條件所屬的鎖",
                    );
                }
                match (name, sig) {
                    ("signal" | "signalAll", "()V") => {
                        return self.signal_waiters(id, lock, name == "signalAll");
                    }
                    ("await", "()V" | "(JLjava/util/concurrent/TimeUnit;)Z") => {
                        let current = self.current_thread()?;
                        let until = if args.len() == 4 {
                            Some(self.lock_deadline(&args[1..])?)
                        } else {
                            None
                        };
                        if std::mem::take(
                            &mut self
                                .threads
                                .get_mut(&current)
                                .context("缺少執行緒")?
                                .interrupted,
                        ) {
                            return self
                                .exception("Ljava/lang/InterruptedException;", "等候條件時遭中斷");
                        }
                        let notified = self.release_for_wait(current, id, lock, until, false)?;
                        return Ok(if until.is_some() { notified } else { 0 });
                    }
                    _ => bail!("尚未支援此鎖條件操作"),
                }
            }
            (RW | LOCK, "<init>", "()V" | "(Z)V") => {
                let fair = args.get(1).copied().unwrap_or_default();
                self.obj_mut(id)?.items = vec![0, 0, fair];
                if owner == RW {
                    for class in [READ, WRITE] {
                        let sub = self.named(class, "")?;
                        self.obj_mut(sub)?.listener = id;
                        self.obj_mut(id)?.items.push(sub);
                    }
                }
            }
            (LOCK | RW | READ | WRITE, _, _) => {
                let target = if matches!(owner, READ | WRITE) {
                    self.obj(id)?.listener
                } else {
                    id
                };
                let state = &self.obj(target)?.items;
                ensure!(state.len() >= 3, "鎖尚未初始化");
                let index = usize::from(owner == READ);
                let held = |mode| {
                    self.lock_holds
                        .get(&(target, self.running_thread, mode))
                        .copied()
                        .unwrap_or(0)
                };
                let own = held(index);
                let key = (target, self.running_thread, index);
                match (name, sig) {
                    ("readLock" | "writeLock", _) if owner == RW => {
                        return state
                            .get(3 + usize::from(name == "writeLock"))
                            .copied()
                            .context("讀寫鎖無效");
                    }
                    ("lock" | "lockInterruptibly", "()V")
                    | ("tryLock", "()Z" | "(JLjava/util/concurrent/TimeUnit;)Z")
                        if owner != RW =>
                    {
                        let busy = (state[0] != 0 && held(0) == 0)
                            || (owner == WRITE && state[0] == 0 && state[1] != 0);
                        let until = if args.len() == 4 {
                            Some(self.lock_deadline(&args[1..])?)
                        } else {
                            None
                        };
                        if name == "lockInterruptibly" || until.is_some() {
                            let thread = self.current_thread()?;
                            if std::mem::take(
                                &mut self
                                    .threads
                                    .get_mut(&thread)
                                    .context("缺少執行緒")?
                                    .interrupted,
                            ) {
                                return self
                                    .exception("Ljava/lang/InterruptedException;", "取鎖遭中斷");
                            }
                        }
                        if busy {
                            if (name == "tryLock" && until.is_none())
                                || until.is_some_and(|t| t <= Instant::now())
                            {
                                return Ok(0);
                            }
                            ensure!(owner == LOCK, "尚未支援等待已被占用的讀寫鎖");
                            let reason = WaitFor::Acquire(target, name != "lock");
                            if self.running_thread != 0 {
                                return self.suspend(reason, until);
                            }
                            if self.park_main(reason, until)? == 0 {
                                return Ok(0);
                            }
                        }
                        self.obj_mut(target)?.items[index] += 1;
                        self.lock_holds.insert(key, own + 1);
                        return Ok(u32::from(name == "tryLock"));
                    }
                    ("unlock", "()V") if owner != RW => {
                        if own == 0 {
                            return self.exception(
                                "Ljava/lang/IllegalMonitorStateException;",
                                "目前執行緒未持有鎖",
                            );
                        }
                        self.obj_mut(target)?.items[index] -= 1;
                        if own == 1 {
                            self.lock_holds.remove(&key);
                        } else {
                            self.lock_holds.insert(key, own - 1);
                        }
                    }
                    ("getReadLockCount", "()I") => return Ok(state[1]),
                    ("getReadHoldCount", "()I") => return Ok(held(1)),
                    ("getHoldCount" | "getWriteHoldCount", "()I") => return Ok(own),
                    ("isLocked" | "isWriteLocked", "()Z") => return Ok(u32::from(state[0] != 0)),
                    ("isHeldByCurrentThread" | "isWriteLockedByCurrentThread", "()Z") => {
                        return Ok(u32::from(own != 0));
                    }
                    ("isFair", "()Z") => return Ok(state[2]),
                    ("hasQueuedThreads", "()Z") | ("getQueueLength", "()I") => return Ok(0),
                    _ => bail!("尚未支援此鎖操作"),
                }
            }
            _ => bail!("尚未支援此執行緒操作"),
        }
        Ok(0)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    fn paused(name: &str) -> Result<(App, u32)> {
        let dir = std::env::var_os("AOS_ANDROID_FIXTURES")
            .unwrap_or_else(|| "build/android-direct/fixtures".into());
        let mut app = App::load(&Path::new(&dir).join(name))?;
        app.start()?;
        app.idle()?;
        let id = *app.waits.keys().next().context("背景工作未暫停")?;
        assert_eq!(app.waits[&id].stack.len(), 2);
        assert!(app.threads[&id].started && !app.threads[&id].done);
        assert_eq!(app.obj(app.root)?.background, Some(0xff07050c));
        // 不依賴測試機速度，逾時另由桌面輸出測試驗證。
        app.waits.get_mut(&id).unwrap().until = None;
        assert!(app.next_worker_wake().is_none());
        Ok((app, id))
    }
    fn wake(app: &mut App, id: u32) -> Result<()> {
        app.api(
            &Member::new(SUPPORT, "unpark", "(Ljava/lang/Thread;)V"),
            &[id],
        )?;
        Ok(())
    }
    fn interrupt(app: &mut App, id: u32) -> Result<()> {
        app.api(&Member::new(THREAD, "interrupt", "()V"), &[id])?;
        Ok(())
    }

    #[test]
    #[ignore = "需先產生 park.apk"]
    fn permit_and_resume() -> Result<()> {
        let (mut app, id) = paused("park.apk")?;
        let blocker = Member::new(
            SUPPORT,
            "getBlocker",
            "(Ljava/lang/Thread;)Ljava/lang/Object;",
        );
        assert_eq!(app.api(&blocker, &[id])?, app.activity);
        let calls = app.calls;
        let charged = app.allocated;
        let stack = app.waits[&id].size();
        // 交還事件迴圈後即使方法被淘汰，也可重新編譯並從原來的呼叫點繼續。
        app.methods.clear();
        app.method_order.clear();
        app.method_bytes = 0;
        wake(&mut app, id)?;
        wake(&mut app, id)?;
        assert!(app.next_worker_wake().is_some_and(|t| t <= Instant::now()));
        app.idle()?;
        assert!(!app.threads[&id].permit);
        assert_eq!(app.waits[&id].stack.len(), 2);
        assert!(app.waits[&id].until.is_some());
        assert_eq!(app.obj(app.root)?.background, Some(0xff07050c));
        wake(&mut app, id)?;
        app.idle()?;
        assert_eq!(app.obj(app.root)?.background, Some(0xff0705cc));
        assert_eq!(app.api(&blocker, &[id])?, 0);
        assert_eq!(app.allocated, charged - stack);
        assert_eq!(app.calls, calls);
        assert!(app.waits.is_empty() && app.threads[&id].done);
        assert_eq!(app.running_thread, 0);
        assert_eq!(app.depth, 0);
        assert!(app.call_stack.is_empty());
        Ok(())
    }

    #[test]
    #[ignore = "需先產生 park.apk 與 sleep.apk"]
    fn interrupt_and_catch() -> Result<()> {
        let (mut app, id) = paused("park.apk")?;
        interrupt(&mut app, id)?;
        app.idle()?;
        assert!(app.waits.is_empty() && app.threads[&id].interrupted);
        assert_eq!(app.obj(app.root)?.background, Some(0xff0705cc));
        let (mut app, id) = paused("sleep.apk")?;
        wake(&mut app, id)?;
        assert!(app.next_worker_wake().is_none());
        interrupt(&mut app, id)?;
        app.idle()?;
        assert!(app.threads[&id].done && !app.threads[&id].interrupted);
        assert_eq!(app.obj(app.root)?.background, Some(0xff070570));
        assert!(app.waits.is_empty());
        Ok(())
    }
}
