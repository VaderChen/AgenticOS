//! 只傳送提示與已縮放的原圖，模型及引擎路徑由站台服務自行讀取。
use super::*;
use base64::{Engine as _, engine::general_purpose::STANDARD};
use sha2::{Digest, Sha256};

pub(super) fn render(
    cfg: &Engine,
    prompt: &str,
    source: Option<&Path>,
    (width, height): (u32, u32),
    strength: f32,
    seed: u32,
    work: &Path,
) -> Result<Option<PathBuf>> {
    let socket = Path::new("/run/agenticos-local-ai/render.sock");
    if !socket.exists() || cfg.args.get(1).map(String::as_str) != Some("cuda0") {
        return Ok(None);
    }
    let original = source.map(fs::read).transpose()?.unwrap_or_default();
    let key = format!("{:x}", Sha256::digest(fs::read(CONFIG)?));
    let body = serde_json::json!({
        "prompt": prompt, "source": STANDARD.encode(original), "strength": strength,
        "width":width, "height":height, "seed":seed, "key":key
    });
    let client = reqwest::blocking::Client::builder()
        .no_proxy()
        .unix_socket(socket.to_owned())
        .redirect(reqwest::redirect::Policy::none())
        .timeout(Duration::from_secs(1800))
        .build()?;
    let response = client
        .post("http://localhost/render")
        .json(&body)
        .send()
        .context("無法連接本機模型調度服務")?;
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
