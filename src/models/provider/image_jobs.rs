//! 桌面控制通道只傳工作識別碼及結果，生成期間主事件迴圈仍可回應。
//! 只有既有生圖程序能取得顯示卡群組，模型路徑與引擎參數由站台設定決定。
use super::*;
use std::sync::Mutex;
use uuid::Uuid;

struct Worker {
    id: Uuid,
    stop: Arc<AtomicBool>,
    worker: std::thread::JoinHandle<Result<Value>>,
    updated: Instant,
}

static BENCHMARK: Mutex<Option<Worker>> = Mutex::new(None);
static TOKENS: Mutex<Option<Worker>> = Mutex::new(None);
static IMAGE: Mutex<Option<Worker>> = Mutex::new(None);

pub(super) fn dispatch(name: &str, args: &BTreeMap<String, String>) -> Result<Value> {
    ensure!(args.len() == 1, "工作參數錯誤");
    let benchmark = matches!(name, "local_ai_benchmark" | "benchmark_result" | "benchmark_cancel");
    let tokens = matches!(name, "local_ai_tokens" | "tokens_result" | "tokens_cancel");
    let active = if tokens { &TOKENS } else if benchmark { &BENCHMARK } else { &IMAGE };
    let mut slot = active.lock().map_err(|_| anyhow::anyhow!("背景服務無法使用"))?;
    if matches!(name, "local_image_generate" | "local_ai_benchmark" | "local_ai_tokens") {
        if let Some(last) = slot.as_ref() {
            ensure!(
                last.worker.is_finished() && last.updated.elapsed() > Duration::from_secs(30),
                "已有同類工作正在執行或等候取回"
            );
        }
        let id = Uuid::new_v4();
        let stop = Arc::new(AtomicBool::new(false));
        let cancel = stop.clone();
        let worker = if tokens {
            let input = args.get("request").context("缺少分詞參數")?.clone();
            std::thread::Builder::new().name("agent-tokens".into()).spawn(move || {
                crate::models::local_ai_api::tokens::run(&input, Some(&cancel), None)
            })?
        } else if benchmark {
            let runs = args.get("runs").context("缺少測速次數")?.clone();
            ensure!(matches!(runs.as_str(), "1" | "2" | "3" | "4" | "5"), "請指定 1 至 5 次");
            std::thread::Builder::new().name("agent-benchmark".into()).spawn(move || {
                crate::models::local_ai::benchmark::measure(&runs, Some(&cancel), Some(Instant::now()+Duration::from_secs(610)))
            })?
        } else {
            let job: crate::session::images::Job =
                serde_json::from_str(args.get("request").context("缺少生圖要求")?)?;
            std::thread::Builder::new().name("agent-image".into()).spawn(move || {
                use crate::session::images;
                match images::run(job, Some(&cancel), None) {
                    Ok(image) => Ok(serde_json::to_value(image)?),
                    Err(e) => match images::tool_failure(crate::status_code(&e)) {
                        Some(failure) => Ok(failure.details()),
                        None => Err(e),
                    },
                }
            })?
        };
        *slot = Some(Worker {
            id,
            stop,
            worker,
            updated: Instant::now(),
        });
        return Ok(serde_json::json!({"job":id.to_string()}));
    }
    let id = Uuid::parse_str(args.get("job").context("缺少工作識別碼")?)?;
    let active = slot
        .as_mut()
        .filter(|r| r.id == id)
        .context("找不到背景工作")?;
    if matches!(name,"image_cancel" | "benchmark_cancel" | "tokens_cancel") {
        active
            .stop
            .store(true, std::sync::atomic::Ordering::Release);
        *slot = None;
        return Ok(serde_json::json!({"cancelled":true}));
    }
    active.updated = Instant::now();
    if !active.worker.is_finished() {
        return Ok(serde_json::json!({"job":id.to_string()}));
    }
    let finished = slot.take().context("背景工作已結束")?;
    finished
        .worker
        .join()
        .map_err(|_| anyhow::anyhow!("背景工作中斷"))?
}
