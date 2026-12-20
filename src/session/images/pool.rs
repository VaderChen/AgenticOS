//! 只傳送提示與已縮放的原圖，模型及引擎路徑由站台服務自行讀取。
use super::*;
use base64::{Engine as _, engine::general_purpose::STANDARD};
use sha2::{Digest, Sha256};

pub(crate) const SOCKET: &str = "/run/agenticos-local-ai/render.sock";

fn client(seconds: u64) -> Result<reqwest::blocking::Client> {
    Ok(reqwest::blocking::Client::builder()
        .no_proxy()
        .unix_socket(PathBuf::from(SOCKET))
        .redirect(reqwest::redirect::Policy::none())
        .timeout(Duration::from_secs(seconds))
        .build()?)
}

pub fn pool_control(action: &str) -> Result<serde_json::Value> {
    if !Path::new(SOCKET).try_exists()? {
        return super::standalone::control(action);
    }
    let client = client(10)?;
    let request = match action {
        "status" => client.get("http://localhost/pool"),
        "text" | "image" | "all" => client.post(format!("http://localhost/pool/release/{action}")),
        _ => anyhow::bail!("請指定 status、text、image 或 all"),
    };
    let response = request.send().context("無法連接本機 CUDA 模型池")?;
    ensure!(response.status().is_success(), "模型池回報 {}", response.status());
    let mut result: serde_json::Value = serde_json::from_reader(response.take(8192))?;
    // 既有模型池以 busy 表示是否能接受操作，僅缺少 socket 時才有 available 欄位。
    // 在 CLI、MCP 和桌面共用的邊界統一格式，忙碌與未啟用仍可區分。
    ensure!(result["busy"].is_boolean(), "模型池未提供忙碌狀態");
    result["available"] = serde_json::Value::Bool(true);
    result["controller"] = serde_json::json!("modelpool");
    result["release_targets"] = serde_json::json!(["text", "image", "all"]);
    Ok(result)
}

pub(super) fn render(
    cfg: &Engine,
    slot: Option<&str>,
    prompt: &str,
    source: Option<&Path>,
    (width, height): (u32, u32),
    strength: f32,
    seed: u32,
    work: &Path,
) -> Result<Option<PathBuf>> {
    let socket = Path::new(SOCKET);
    if !socket.exists() || cfg.args.get(1).map(String::as_str) != Some("cuda0") {
        return Ok(None);
    }
    let original = source.map(fs::read).transpose()?.unwrap_or_default();
    let path = Path::new("/opt/agenticos/local-ai/image").join(slot.unwrap_or("current")).join("images.json");
    let key = format!("{:x}", Sha256::digest(fs::read(path)?));
    let body = serde_json::json!({
        "prompt": prompt, "source": STANDARD.encode(original), "strength": strength,
        "width":width, "height":height, "seed":seed, "key":key,"slot":slot
    });
    let client = client(1800)?;
    let response = client
        .post("http://localhost/render")
        .json(&body)
        .send()
        .context("無法連接本機模型調度服務")?;
    ensure!(
        response.status() != reqwest::StatusCode::INSUFFICIENT_STORAGE,
        memory_error("GPU 顯存不足，暫時無法使用主記憶體承接權重，請釋放資源後重試")
    );
    ensure!(
        response.status().is_success(),
        "本機圖片引擎回報 {}",
        response.status()
    );
    let data: serde_json::Value = serde_json::from_reader(response.take(32 << 20))?;
    let bytes = STANDARD.decode(data["images"][0].as_str().context("圖片引擎未回傳圖片")?)?;
    ensure!(
        bytes.starts_with(b"\x89PNG\r\n\x1a\n"),
        "圖片引擎未回傳 PNG"
    );
    let path = work.join("pooled.png");
    fs::write(&path, bytes)?;
    Ok(Some(path))
}
