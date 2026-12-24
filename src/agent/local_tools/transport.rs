//! 主執行緒持續讀取取消通知。桌面及檔案操作只交給一名工作者，維持派送順序。
use super::{LIMIT, QUEUE_URI, Service, State, error, respond};
use anyhow::Result;
use serde::Deserialize;
use serde_json::Value;
use std::{
    collections::VecDeque,
    io::{BufRead, Read, Write},
    sync::{
        Mutex,
        atomic::{AtomicBool, Ordering},
        mpsc,
    },
    time::{Duration, Instant},
};

const SLOTS: usize = crate::agent::MAX_PARALLEL_SAMPLES;
const HELPER_IDLE: Duration = Duration::from_secs(1);
const MAX_PENDING: usize = 64;
const MAX_BYTES: usize = 2 * 1024 * 1024;
const UPDATE_WINDOW: Duration = Duration::from_millis(40);

#[derive(Deserialize)]
struct Header {
    jsonrpc: String,
    method: String,
    id: Value,
}

// 只讓無外部狀態、輸入較小的計算超車。以與 execute 相同的 Value 解析重複欄位。
fn independent(line: &[u8], deferred: bool) -> bool {
    if line.len() > super::catalog::INDEPENDENT_BYTES {
        return false;
    }
    let Ok(request) = serde_json::from_slice::<Value>(line) else {
        return false;
    };
    if request["method"] != "tools/call" {
        return false;
    }
    let params = &request["params"];
    let target = if deferred {
        if params["name"] != "agenticos.call" || params["arguments"].get("steps").is_some() {
            return false;
        }
        &params["arguments"]
    } else {
        params
    };
    let Some(name) = target["name"].as_str() else {
        return false;
    };
    super::catalog::independent_calculation(name.strip_prefix("cli.").unwrap_or(name))
}

struct Work {
    independent: bool,
    id: Value,
    raw: Vec<u8>,
}

#[derive(Default)]
struct Pending {
    waiting: VecDeque<Work>,
    running: [Option<Value>; SLOTS],
    bytes: usize,
    query_budget: Option<Sample>,
    rejected: u64,
    cancelled: u64,
    updates: Option<mpsc::SyncSender<()>>,
}

impl Pending {
    // 只傳遞變動訊號。滿了表示已有通知待送，不需要保留更多工作或參數。
    fn changed(&self) {
        if let Some(updates) = &self.updates {
            let _ = updates.try_send(());
        }
    }

    fn register(&mut self, id: Value, line: &[u8], independent: bool) -> Result<(), Value> {
        if self.running.iter().flatten().any(|v| v == &id)
            || self.waiting.iter().any(|job| job.id == id)
        {
            return Err(error(&id, -32600, "要求識別碼仍在使用中"));
        }
        // 保留原始資料而非完整的 JSON 樹，限制等待中請求的總記憶體。
        let count = self.waiting.len() + self.running.iter().flatten().count();
        if count >= MAX_PENDING || self.bytes + line.len() > MAX_BYTES {
            self.rejected += 1;
            self.changed();
            let mut reply = error(&id, -32000, "工具佇列已滿，此要求未派送");
            reply["error"]["data"] = serde_json::json!({
                "dispatched":false, "pending":count, "maxPending":MAX_PENDING,
                "bytes":self.bytes, "maxBytes":MAX_BYTES
            });
            return Err(reply);
        }
        self.bytes += line.len();
        self.waiting.push_back(Work {
            id,
            independent,
            raw: line.to_vec(),
        });
        self.changed();
        Ok(())
    }

    fn cancel(&mut self, id: &Value, stop: &[AtomicBool; SLOTS]) {
        if let Some(slot) = self.running.iter().position(|v| v.as_ref() == Some(id)) {
            if !stop[slot].swap(true, Ordering::AcqRel) {
                self.cancelled += 1;
                self.changed();
            }
        } else if let Some(i) = self.waiting.iter().position(|work| work.id == *id) {
            // 即使前一項仍在等待桌面回覆，也立即釋出已取消要求的容量。
            self.bytes -= self.waiting.remove(i).unwrap().raw.len();
            self.cancelled += 1;
            self.changed();
        }
    }

    // 讀取端直接取得同一時刻的統計，不觸發硬體取樣或派送工作。
    fn snapshot(&self, parallel: bool) -> Value {
        let running = self.running.iter().flatten().count();
        let queued = self.waiting.len();
        let sample = self.query_budget.map(|sample| {
            let age = sample.at.elapsed();
            serde_json::json!({"workers":sample.workers,"reason":sample.reason,
                "ageMs":age.as_millis() as u64,"fresh":age < QueryBudget::INTERVAL})
        });
        serde_json::json!({
            "running":running, "queued":queued,
            "queuedQueries":self.waiting.iter().filter(|job| job.independent).count(),
            "pending":running + queued, "maxPending":MAX_PENDING,
            "bytes":self.bytes, "maxBytes":MAX_BYTES,
            "parallelQueries":parallel, "sample":sample,
            "rejectedFull":self.rejected, "cancelled":self.cancelled
        })
    }

    fn start(&mut self, slot: usize, stop: &AtomicBool) -> Option<Vec<u8>> {
        let work = if slot == 0 {
            self.waiting.pop_front()?
        } else {
            let Sample {
                at,
                workers: allowed,
                ..
            } = self.query_budget?;
            // 降載期間，尚未完成的查詢也要計入。過期時由第一個查詢工作者重新取樣。
            if at.elapsed() >= QueryBudget::INTERVAL
                || slot >= allowed
                || self.running[1..].iter().flatten().count() + 1 >= allowed
            {
                return None;
            }
            let i = self.waiting.iter().position(|job| job.independent)?;
            self.waiting.remove(i)?
        };
        self.running[slot] = Some(work.id);
        stop.store(false, Ordering::Release);
        self.changed();
        Some(work.raw)
    }

    fn finish(&mut self, slot: usize, len: usize, stop: &AtomicBool) -> bool {
        self.running[slot] = None;
        self.bytes -= len;
        self.changed();
        !stop.load(Ordering::Acquire)
    }
}

fn send(output: &Mutex<impl Write>, reply: Value) -> Result<()> {
    write_packet(&mut *output.lock().unwrap(), &reply)
}

fn write_packet(out: &mut impl Write, reply: &Value) -> Result<()> {
    serde_json::to_writer(&mut *out, reply)?;
    out.write_all(b"\n")?;
    out.flush()?;
    Ok(())
}

pub(super) struct QueueResource<'a> {
    pub snapshot: &'a dyn Fn() -> Value,
    pub watch: &'a mut dyn FnMut(bool) -> Result<()>,
}

// 通知執行緒只存在於已訂閱的連線。寫出通知時不持有佇列鎖，慢速讀取端不阻塞取消。
struct Subscription<'a, 'scope> {
    pending: &'a Mutex<Pending>,
    worker: Option<std::thread::ScopedJoinHandle<'scope, Result<()>>>,
}

impl Subscription<'_, '_> {
    fn close(&mut self) -> Result<()> {
        if let Some(worker) = self.worker.take() {
            self.pending.lock().unwrap().updates = None;
            worker.thread().unpark();
            worker
                .join()
                .map_err(|_| anyhow::anyhow!("佇列通知異常停止"))??;
        }
        Ok(())
    }
}

impl Drop for Subscription<'_, '_> {
    fn drop(&mut self) {
        // 輸入端提前失敗時也必須關閉傳送端，讓 scoped worker 能退出。
        let _ = self.close();
    }
}

fn queue_updates(rx: mpsc::Receiver<()>, output: &Mutex<impl Write>) -> Result<()> {
    while rx.recv().is_ok() {
        // 固定窗口合併連續變動，持續繁忙時仍會送出通知。閒置時停在 recv。
        std::thread::park_timeout(UPDATE_WINDOW);
        let _ = rx.try_recv();
        send(
            output,
            serde_json::json!({
                "jsonrpc":"2.0","method":"notifications/resources/updated","params":{"uri":QUEUE_URI}
            }),
        )?;
    }
    Ok(())
}

fn execute(
    bridge: &Service,
    mut request: Value,
    stop: &AtomicBool,
    output: &Mutex<impl Write>,
) -> Option<Value> {
    let token = request
        .get_mut("params")
        .and_then(|params| params.get_mut("_meta"))
        .and_then(|meta| meta.get_mut("progressToken"))
        .map(Value::take);
    if let Some(value) = &token
        && !(value.is_string() || value.is_i64() || value.is_u64())
    {
        return Some(error(
            &request["id"],
            -32602,
            "progressToken 須為字串或整數",
        ));
    }
    // 只回傳用戶端指定的代碼和執行階段，不包含參數、路徑或工具輸出。
    let report = |progress: f64, total: usize, message: &str| {
        let notice = serde_json::json!({"jsonrpc":"2.0","method":"notifications/progress",
            "params":{"progressToken":token,"progress":progress,"total":total,"message":message}});
        send(output, notice)
    };
    let run = super::Execution {
        stop: Some(stop),
        notify: token.as_ref().map(|_| &report as _),
        ..Default::default()
    };
    let listing = request["method"] == "tools/list";
    if listing {
        run.report(0.0, "正在列出工具").ok()?;
    }
    let reply = respond(bridge, &mut State::Ready, request, run, None)?;
    if listing && reply.get("result").is_some() {
        run.report(1.0, "工具清單已就緒").ok()?;
    }
    Some(reply)
}

#[derive(Clone, Copy, PartialEq)]
struct Sample {
    at: Instant,
    workers: usize,
    reason: &'static str,
}

#[derive(Default)]
struct QueryBudget(Option<Sample>);

impl QueryBudget {
    const INTERVAL: Duration = Duration::from_millis(250);

    fn sample(&mut self, read: impl FnOnce() -> (usize, &'static str)) -> Sample {
        if self.0.is_none_or(|s| s.at.elapsed() >= Self::INTERVAL) {
            let (workers, reason) = read();
            self.0 = Some(Sample {
                at: Instant::now(),
                workers: workers.clamp(1, SLOTS),
                reason,
            });
        }
        self.0.unwrap()
    }
}

impl Pending {
    // 保留主工作者，額外工作者只取獨立查詢。已派送的工作在降載時仍佔用名額。
    fn query_demand(&self) -> usize {
        let active = self.running[1..].iter().flatten().count();
        let waiting = self.waiting.iter().filter(|w| w.independent).count();
        if waiting == 0 {
            0
        } else {
            (active + waiting).min(SLOTS - 1)
        }
    }
}

type Helper<'scope> = (
    mpsc::SyncSender<()>,
    std::thread::ScopedJoinHandle<'scope, Result<()>>,
);

// 先在佇列鎖內關閉超額槽位，讓收到舊喚醒訊號的工作者也無法再取件。
// 已在執行的查詢照常完成。只從尾端回收，保留其餘工作者的槽位編號。
fn resize_helpers(
    pending: &Mutex<Pending>,
    helpers: &mut Vec<Helper<'_>>,
    budget: Option<Sample>,
) -> Result<()> {
    let keep = {
        let mut queue = pending.lock().unwrap();
        if queue.query_budget != budget {
            queue.query_budget = budget;
            queue.changed();
        }
        let needed = budget.map_or(0, |s| s.workers.saturating_sub(2));
        let busy = queue.running[2..].iter().rposition(Option::is_some);
        needed.max(busy.map_or(0, |index| index + 1))
    };
    while helpers.len() > keep {
        let (signal, worker) = helpers.pop().unwrap();
        drop(signal);
        worker
            .join()
            .map_err(|_| anyhow::anyhow!("查詢工作者異常停止"))??;
    }
    Ok(())
}

// 第一個查詢工作者負責取樣及擴充，讀取端和主工作者都不需等候系統取樣。
fn query_workers(
    requests: mpsc::Receiver<()>,
    pending: &Mutex<Pending>,
    run_one: &(impl Fn(usize) -> Result<bool> + Sync),
    mut read: impl FnMut() -> (usize, &'static str),
) -> Result<()> {
    std::thread::scope(|scope| {
        let mut budget = QueryBudget::default();
        let mut helpers = Vec::new();
        let mut retry = None;
        loop {
            if helpers.is_empty() {
                if requests.recv().is_err() {
                    break;
                }
            } else {
                match requests.recv_timeout(HELPER_IDLE) {
                    Ok(()) => {}
                    Err(mpsc::RecvTimeoutError::Disconnected) => break,
                    Err(mpsc::RecvTimeoutError::Timeout) => {
                        resize_helpers(pending, &mut helpers, None)?;
                        continue;
                    }
                }
            }
            loop {
                let demand = pending.lock().unwrap().query_demand();
                if demand == 0 {
                    break;
                }
                let sample = budget.sample(&mut read);
                let Sample {
                    at,
                    workers: allowed,
                    ..
                } = sample;
                resize_helpers(pending, &mut helpers, Some(sample))?;
                let wanted = demand.min(allowed - 1).saturating_sub(1);
                // 積壓時才建立額外工作者，失敗後等下一次取樣再試。
                while helpers.len() < wanted && retry != Some(at) {
                    let slot = helpers.len() + 2;
                    let (tx, rx) = mpsc::sync_channel::<()>(1);
                    let worker = std::thread::Builder::new()
                        .name(format!("mcp-query-{slot}"))
                        .spawn_scoped(scope, move || -> Result<()> {
                            while rx.recv().is_ok() {
                                while run_one(slot)? {}
                            }
                            Ok(())
                        });
                    let Ok(handle) = worker else {
                        retry = Some(at);
                        break;
                    };
                    helpers.push((tx, handle));
                }
                for (tx, _) in helpers.iter().take(wanted) {
                    let _ = tx.try_send(());
                }
                if allowed > 1 && run_one(1)? {
                    continue;
                }
                // 可能仍有舊工作占用降載後的名額。無新要求時也應在下一次取樣恢復。
                if pending.lock().unwrap().query_demand() == 0 {
                    break;
                }
                let wait = QueryBudget::INTERVAL.saturating_sub(at.elapsed());
                if matches!(
                    requests.recv_timeout(wait),
                    Err(mpsc::RecvTimeoutError::Disconnected)
                ) {
                    break;
                }
            }
        }
        for (signal, worker) in helpers {
            drop(signal);
            worker
                .join()
                .map_err(|_| anyhow::anyhow!("查詢工作者異常停止"))??;
        }
        Ok(())
    })
}

fn queued_method(method: &str) -> bool {
    matches!(
        method,
        "tools/list" | "tools/call" | "agenticos/searchTools" | "agenticos/checkTools" | "agenticos/describeTools"
            | "agenticos/calculateFlow" | "agenticos/planFlow" | "agenticos/findPrompts" | "agenticos/checkPrompt" | "agenticos/runPrompt"
    )
}

pub(super) fn serve(
    bridge: &Service,
    mut input: impl BufRead,
    output: impl Write + Send,
) -> Result<()> {
    let output = Mutex::new(output);
    let pending = Mutex::new(Pending::default());
    let stop = [const { AtomicBool::new(false) }; SLOTS];
    let run_one = |slot: usize| -> Result<bool> {
        let flag = &stop[slot];
        let mut queue = pending.lock().unwrap();
        let Some(raw) = queue.start(slot, flag) else {
            return Ok(false);
        };
        drop(queue);
        let reply = match serde_json::from_slice::<Value>(&raw) {
            // 擴充方法直接接收物件，與標準工具的 request 字串共用原文檢查。
            Ok(request)
                if matches!(request["method"].as_str(), Some("agenticos/calculateFlow" | "agenticos/planFlow"))
                    && std::str::from_utf8(&raw).is_ok_and(|s| {
                        super::super::argument_json::Format::Flow.issue(s).is_some()
                    }) =>
            {
                Some(error(
                    &request["id"],
                    -32602,
                    "請核對流程的重複欄位與數字精度",
                ))
            }
            Ok(request) => execute(bridge, request, flag, &output),
            Err(_) => Some(error(&Value::Null, -32700, "JSON 格式錯誤")),
        };
        let deliver = pending.lock().unwrap().finish(slot, raw.len(), flag);
        if deliver && let Some(reply) = reply {
            send(&output, reply)?;
        }
        Ok(true)
    };
    std::thread::scope(|scope| {
        let (pending, output, stop) = (&pending, &output, &stop);
        let (main_tx, main_rx) = mpsc::sync_channel::<()>(1);
        let run_one = &run_one;
        let main = std::thread::Builder::new()
            .name("mcp-tools".into())
            .spawn_scoped(scope, move || -> Result<()> {
                while main_rx.recv().is_ok() {
                    while run_one(0)? {}
                }
                Ok(())
            })?;
        // 永遠由查詢工作者取樣，讀取端可隨時接收取消通知。
        let (query_tx, query_rx) = mpsc::sync_channel::<()>(1);
        let queries = if bridge.policy.parallel_queries {
            std::thread::Builder::new()
                .name("mcp-queries".into())
                .spawn_scoped(scope, move || {
                    query_workers(query_rx, pending, run_one, || {
                        let budget = crate::monitor::dispatch::current();
                        (budget.workers, budget.reason)
                    })
                })
                .ok()
        } else {
            None
        };
        let snapshot = || pending.lock().unwrap().snapshot(queries.is_some());
        let mut subscription = Subscription {
            pending,
            worker: None,
        };
        let mut state = State::New;
        let mut line = Vec::new();
        loop {
            line.clear();
            if input
                .by_ref()
                .take(LIMIT + 1)
                .read_until(b'\n', &mut line)?
                == 0
            {
                break;
            }
            if line.len() as u64 > LIMIT {
                if !line.ends_with(b"\n") {
                    input.skip_until(b'\n')?;
                }
                send(output, error(&Value::Null, -32600, "請求超過 256 KiB"))?;
                continue;
            }
            if state == State::Ready
                && let Ok(header) = serde_json::from_slice::<Header>(&line)
                && header.jsonrpc == "2.0"
                && queued_method(header.method.as_str())
                && (header.id.is_string() || header.id.is_u64() || header.id.is_i64())
            {
                let query = queries.is_some() && independent(&line, bridge.policy.deferred);
                let registered = pending.lock().unwrap().register(header.id, &line, query);
                match registered {
                    Ok(()) => {
                        if let Err(mpsc::TrySendError::Disconnected(_)) = main_tx.try_send(()) {
                            anyhow::bail!("工具工作者已停止");
                        }
                        if query {
                            let _ = query_tx.try_send(());
                        }
                    }
                    Err(reply) => send(output, reply)?,
                }
                continue;
            }
            let Ok(request) = serde_json::from_slice::<Value>(&line) else {
                send(output, error(&Value::Null, -32700, "JSON 格式錯誤"))?;
                continue;
            };
            // 重複的標頭欄位會被 Value 合併，不得因此繞過工作佇列直接執行。
            if state == State::Ready
                && request.get("id").is_some()
                && request["method"].as_str().is_some_and(queued_method)
            {
                send(output, error(&Value::Null, -32600, "無效的工具要求"))?;
                continue;
            }
            if state == State::Ready
                && request["jsonrpc"] == "2.0"
                && request["method"] == "notifications/cancelled"
                && request.get("id").is_none()
            {
                pending
                    .lock()
                    .unwrap()
                    .cancel(&request["params"]["requestId"], stop);
                continue;
            }
            let mut activate = None;
            let mut watch = |enabled: bool| -> Result<()> {
                if !enabled {
                    return subscription.close();
                }
                if subscription.worker.is_none() {
                    let (tx, rx) = mpsc::sync_channel(1);
                    subscription.worker = Some(
                        std::thread::Builder::new()
                            .name("mcp-queue".into())
                            .spawn_scoped(scope, move || queue_updates(rx, output))?,
                    );
                    activate = Some(tx);
                }
                Ok(())
            };
            if let Some(reply) = respond(
                bridge,
                &mut state,
                request,
                super::Execution::default(),
                Some(QueueResource {
                    snapshot: &snapshot,
                    watch: &mut watch,
                }),
            ) {
                // 先取得輸出鎖再啟用訂閱。確認回覆必定先送出，期間完成的工作也不會漏報。
                let mut out = output.lock().unwrap();
                if let Some(tx) = activate {
                    pending.lock().unwrap().updates = Some(tx);
                }
                write_packet(&mut *out, &reply)?;
            }
        }
        drop((main_tx, query_tx));
        for worker in std::iter::once(main).chain(queries) {
            worker
                .join()
                .map_err(|_| anyhow::anyhow!("工具工作者異常停止"))??;
        }
        subscription.close()
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn queue_subscription_signals_only_changes_and_bounds_backlog() {
        let (tx, rx) = mpsc::sync_channel(1);
        let mut q = Pending {
            updates: Some(tx),
            ..Pending::default()
        };
        let flags = [const { AtomicBool::new(false) }; SLOTS];
        let quiet = || assert_eq!(rx.try_recv(), Err(mpsc::TryRecvError::Empty));
        for id in 0..MAX_PENDING {
            q.register(json!(id), b"x", false).unwrap();
        }
        rx.try_recv().unwrap();
        quiet();
        q.register(json!(0), b"x", false).unwrap_err();
        q.cancel(&json!("unknown"), &flags);
        q.snapshot(false);
        quiet();
        q.register(json!("full"), b"x", false).unwrap_err();
        rx.try_recv().unwrap();
        q.start(0, &flags[0]).unwrap();
        rx.try_recv().unwrap();
        for id in [0, 1] {
            q.cancel(&json!(id), &flags);
            rx.try_recv().unwrap();
            q.cancel(&json!(id), &flags);
            quiet();
        }
        assert!(!q.finish(0, 1, &flags[0]));
        rx.try_recv().unwrap();
        let pending = Mutex::new(q);
        let sample = Some(Sample {
            at: Instant::now(),
            workers: 1,
            reason: "memory",
        });
        let mut helpers = Vec::new();
        for budget in [sample, None] {
            resize_helpers(&pending, &mut helpers, budget).unwrap();
            rx.try_recv().unwrap();
            resize_helpers(&pending, &mut helpers, budget).unwrap();
            quiet();
        }
    }

    #[test]
    fn queue_snapshot_tracks_capacity_and_stale_samples() {
        let mut q = Pending::default();
        let flags = [const { AtomicBool::new(false) }; SLOTS];
        assert!(q.snapshot(true)["sample"].is_null());
        q.query_budget = Some(Sample {
            at: Instant::now() - QueryBudget::INTERVAL,
            workers: 1,
            reason: "memory",
        });
        q.register(json!("private-id"), b"secret", true).unwrap();
        let state = q.snapshot(true);
        assert_eq!(state["sample"]["fresh"], false);
        assert_eq!(state["sample"]["reason"], "memory");
        assert_eq!(state["queuedQueries"], 1);
        assert!(!state.to_string().contains("private-id"));
        assert!(!state.to_string().contains("secret"));
        q.start(0, &flags[0]).unwrap();
        for _ in 0..2 {
            q.cancel(&json!("private-id"), &flags);
        }
        assert_eq!(q.snapshot(true)["cancelled"], 1);
        assert_eq!(q.snapshot(true)["bytes"], 6);
        assert!(!q.finish(0, 6, &flags[0]));
        assert_eq!(q.snapshot(true)["pending"], 0);
    }

    fn sample(workers: usize) -> Sample {
        Sample {
            at: Instant::now(),
            workers,
            reason: "capacity",
        }
    }

    #[test]
    fn only_small_stateless_calls_can_pass_waiting_work() {
        let call = |params: Value| {
            serde_json::to_vec(&json!({"method":"tools/call","params":params})).unwrap()
        };
        let small = json!({"name":"cli.text_stats","arguments":{"text":"a"}});
        assert!(independent(&call(small.clone()), false));
        assert!(!independent(&call(small.clone()), true));
        for name in ["table_tools", "table_query", "table_join"] {
            let target = json!({"name":name,"arguments":{"text":"a,b"}});
            assert!(independent(&call(target.clone()), false));
            let wrapper = json!({"name":"agenticos.call","arguments":target});
            assert!(independent(&call(wrapper), true));
        }
        let mut wrapped = json!({"name":"agenticos.call","arguments":small});
        assert!(independent(&call(wrapped.clone()), true));
        wrapped["arguments"]["steps"] = json!([]);
        assert!(!independent(&call(wrapped), true));
        for name in [
            "document_create",
            "host_file_sha256",
            "desktop.text_stats",
            "agenticos.search",
        ] {
            assert!(!independent(&call(json!({"name":name})), false));
        }
        assert!(!independent(
            &call(json!({"name":"text_stats","arguments":{"text":"x".repeat(16384)}})),
            false
        ));
        assert!(!independent(
            br#"{"method":"tools/call","params":{"name":"text_stats","name":"document_create"}}"#,
            false
        ));
    }

    #[test]
    fn running_queries_share_limits_but_cancel_separately() {
        let mut q = Pending::default();
        q.query_budget = Some(sample(2));
        let flags = [const { AtomicBool::new(false) }; SLOTS];
        for id in 0..MAX_PENDING {
            q.register(json!(id), b"x", id == 2).unwrap();
        }
        q.start(0, &flags[0]).unwrap();
        q.start(1, &flags[1]).unwrap();
        assert_eq!(q.running[..2], [Some(json!(0)), Some(json!(2))]);
        let full = q.register(json!(100), b"x", false).unwrap_err();
        assert_eq!(full["error"]["data"]["pending"], MAX_PENDING);
        assert_eq!(full["error"]["data"]["dispatched"], false);
        assert_eq!(
            q.register(json!(2), b"x", false).unwrap_err()["error"]["code"],
            -32600
        );
        q.cancel(&json!(2), &flags);
        assert!(!q.finish(1, 1, &flags[1]));
        assert!(q.finish(0, 1, &flags[0]));
        assert_eq!(q.bytes, MAX_PENDING - 2);
        q.start(0, &flags[0]).unwrap();
        assert_eq!(q.running[0], Some(json!(1)));
    }

    #[test]
    fn shrinking_reclaims_only_idle_tail_and_blocks_stale_wakes() -> Result<()> {
        let queue = Mutex::new(Pending::default());
        let stop = AtomicBool::new(false);
        std::thread::scope(|scope| -> Result<()> {
            let mut helpers = Vec::new();
            for _ in 2..SLOTS {
                let (tx, rx) = mpsc::sync_channel(1);
                helpers.push((
                    tx,
                    scope.spawn(move || {
                        assert!(rx.recv().is_err());
                        Ok(())
                    }),
                ));
            }
            {
                let mut q = queue.lock().unwrap();
                q.query_budget = Some(sample(SLOTS));
                q.register(json!(1), b"a", true).unwrap();
                q.register(json!(2), b"b", true).unwrap();
                assert!(q.start(2, &stop).is_some());
            }
            resize_helpers(&queue, &mut helpers, Some(sample(2)))?;
            assert_eq!(helpers.len(), 1);
            {
                let mut q = queue.lock().unwrap();
                assert!(q.start(3, &stop).is_none());
                assert!(q.finish(2, 1, &stop));
                assert!(q.start(2, &stop).is_none());
            }
            resize_helpers(&queue, &mut helpers, None)?;
            assert!(helpers.is_empty());
            assert!(queue.lock().unwrap().start(1, &stop).is_none());
            resize_helpers(&queue, &mut helpers, Some(sample(4)))?;
            assert_eq!(queue.lock().unwrap().start(1, &stop).unwrap(), b"b");
            Ok(())
        })
    }

    #[test]
    fn shrinking_budget_counts_inflight_helpers_and_honors_cancellation() {
        let mut q = Pending::default();
        let flags = [const { AtomicBool::new(false) }; SLOTS];
        for id in 0..8 {
            q.register(json!(id), &[id], id > 1).unwrap();
        }
        q.query_budget = Some(sample(4));
        for i in [0, 2, 3] {
            q.start(i, &flags[i]).unwrap();
        }
        assert_eq!(q.running[2], Some(json!(2)));
        assert_eq!(q.running[3], Some(json!(3)));
        q.query_budget = Some(sample(2));
        assert!(q.start(1, &flags[1]).is_none());
        q.cancel(&json!(3), &flags);
        assert!(!q.finish(3, 1, &flags[3]));
        assert!(q.start(1, &flags[1]).is_none());
        assert!(q.finish(2, 1, &flags[2]));
        assert!(q.start(2, &flags[2]).is_none());
        assert_eq!(q.start(1, &flags[1]).unwrap(), [4]);
        assert!(q.finish(0, 1, &flags[0]));
        assert_eq!(q.start(0, &flags[0]).unwrap(), [1]);
    }

    #[test]
    fn backlog_recovers_without_new_input_and_runs_on_three_query_threads() {
        let queue = Mutex::new(Pending::default());
        for id in 0..3 {
            queue
                .lock()
                .unwrap()
                .register(json!(id), &[id], true)
                .unwrap();
        }
        let (tx, rx) = mpsc::sync_channel(1);
        let (arrived, seen) = mpsc::channel();
        let gates: Vec<_> = (0..SLOTS).map(|_| Mutex::new(())).collect();
        let held: Vec<_> = gates.iter().map(|g| g.lock().unwrap()).collect();
        let sample = std::sync::atomic::AtomicUsize::new(0);
        let run = |slot: usize| -> Result<bool> {
            let stop = AtomicBool::new(false);
            let Some(raw) = queue.lock().unwrap().start(slot, &stop) else {
                return Ok(false);
            };
            arrived.send(slot)?;
            let _hold = gates[slot].lock().unwrap();
            assert!(queue.lock().unwrap().finish(slot, raw.len(), &stop));
            Ok(true)
        };
        std::thread::scope(|scope| {
            let (queue, run, sample) = (&queue, &run, &sample);
            let handle = scope.spawn(move || {
                query_workers(rx, queue, run, || {
                    if sample.fetch_add(1, Ordering::Relaxed) == 0 {
                        (1, "cpu")
                    } else {
                        (4, "capacity")
                    }
                })
            });
            tx.send(()).unwrap();
            let mut actual = (0..3)
                .map(|_| seen.recv_timeout(Duration::from_secs(4)))
                .collect::<Vec<_>>();
            drop(held);
            drop(tx);
            handle.join().unwrap().unwrap();
            actual.sort_by_key(|r| r.as_ref().ok().copied());
            assert_eq!(actual, [Ok(1), Ok(2), Ok(3)]);
            assert_eq!(sample.load(Ordering::Relaxed), 2);
            assert_eq!(queue.lock().unwrap().bytes, 0);
        });
    }

    #[test]
    fn cancelled_pipeline_skips_invalid_json_input() {
        let pipeline =
            crate::data::transform::Pipeline::parse(r#"[{"op":"json","mode":"pretty"}]"#).unwrap();
        let stop = AtomicBool::new(true);
        let error = pipeline
            .apply_observed("not json", Some(&stop), |_| panic!("取消後不應回報進度"))
            .unwrap_err();
        assert_eq!(error.to_string(), "轉換已取消");
    }

    #[test]
    fn cancellation_distinguishes_ids_and_releases_capacity_immediately() {
        let mut queue = Pending::default();
        let flags = [const { AtomicBool::new(false) }; SLOTS];
        let flag = &flags[0];
        let line = vec![b'x'; LIMIT as usize];
        for i in 0..MAX_BYTES / line.len() {
            queue.register(json!(i), &line, false).unwrap();
        }
        assert_eq!(
            queue.register(json!("0"), b"x", false).unwrap_err()["error"]["code"],
            -32000
        );
        assert_eq!(queue.start(0, flag).unwrap().len(), line.len());
        queue.cancel(&json!(1), &flags);
        queue.register(json!("0"), &line, false).unwrap();
        queue.cancel(&json!("0"), &flags);
        assert!(!flag.load(Ordering::Acquire));
        queue.cancel(&json!(0), &flags);
        assert!(!queue.finish(0, line.len(), flag));
        assert_eq!(queue.start(0, flag).unwrap().len(), line.len());
        assert_eq!(queue.running[0], Some(json!(2)));
        queue.cancel(&json!(0), &flags);
        assert!(queue.finish(0, line.len(), flag));
    }
}
