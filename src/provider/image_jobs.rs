//! 桌面控制通道只傳工作識別碼及結果，生成期間主事件迴圈仍可回應。
//! 只有既有生圖程序能取得顯示卡群組，模型路徑與引擎參數由站台設定決定。
use super::*;
use std::sync::Mutex;
use uuid::Uuid;

struct Render {
    id: Uuid,
    stop: Arc<AtomicBool>,
    worker: std::thread::JoinHandle<Result<Value>>,
    updated: Instant,
}

static ACTIVE: Mutex<Option<Render>> = Mutex::new(None);

pub(super) fn dispatch(name: &str, args: &BTreeMap<String, String>) -> Result<Value> {
    ensure!(args.len() == 1, "生圖參數錯誤");
    let mut slot = ACTIVE
        .lock()
        .map_err(|_| anyhow::anyhow!("生圖服務無法使用"))?;
    if name == "local_image_generate" {
        let job: crate::session::images::Job =
            serde_json::from_str(args.get("request").context("缺少生圖要求")?)?;
        if let Some(last) = slot.as_ref() {
            ensure!(
                last.worker.is_finished() && last.updated.elapsed() > Duration::from_secs(30),
                "已有圖片正在生成或等候取回"
            );
        }
        let id = Uuid::new_v4();
        let stop = Arc::new(AtomicBool::new(false));
        let cancel = stop.clone();
        let worker = std::thread::Builder::new()
            .name("agent-image".into())
            .spawn(move || {
                let image = crate::session::images::run(job, Some(&cancel), None)?;
                Ok(serde_json::to_value(image)?)
            })?;
        *slot = Some(Render {
            id,
            stop,
            worker,
            updated: Instant::now(),
        });
        return Ok(serde_json::json!({"job":id.to_string()}));
    }
    let id = Uuid::parse_str(args.get("job").context("缺少生圖識別碼")?)?;
    let active = slot
        .as_mut()
        .filter(|r| r.id == id)
        .context("找不到生圖工作")?;
    if name == "image_cancel" {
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
    let finished = slot.take().context("生圖工作已結束")?;
    finished
        .worker
        .join()
        .map_err(|_| anyhow::anyhow!("生圖工作中斷"))?
}
