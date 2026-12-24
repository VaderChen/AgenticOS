//! Session 和本機工具共用的單張本地生圖流程。
mod draft;
mod worker_io;
mod placement;
mod preserve;
mod recolor;
mod faces;
mod pool;
mod standalone;
pub(crate) use pool::SOCKET as POOL_SOCKET;
pub(crate) use standalone::control as standalone_control;
pub use pool::pool_control;
mod intent;
pub(super) mod cleanup;
use crate::{
    process,
    store::Message,
    wire::{CONVERSATION_EDIT, Wire},
};
use anyhow::{Context, Result, ensure};
use image::{ImageFormat, ImageReader};
use placement::{Devices, Placement, Resources};
use serde::{Deserialize, Serialize};
use std::{
    fs,
    io::{Read, Write},
    path::{Path, PathBuf},
    sync::atomic::AtomicBool,
    time::{Duration, Instant},
};
const CONFIG: &str = "/opt/agenticos/local-ai/image/current/images.json";
const SIDE: u32 = 160;
const SIGMAS: &str = "1.0,0.978453,0.95418,0.926626,0.89508,0.845148,0.704534,0.414568,0.0";

const STANDARD: [(u32,u32);7] = [(512,512),(576,432),(624,416),(768,432),(432,576),(416,624),(432,768)];
const HIGH: [(u32,u32);7] = [(1024,1024),(1152,864),(1248,832),(1280,720),(864,1152),(832,1248),(720,1280)];

#[derive(Clone, Copy, Serialize, Deserialize)]
#[serde(try_from = "String", into = "String")]
enum ImageSize {
    Fixed(u32,u32),
    Auto,
}

impl Default for ImageSize {
    fn default() -> Self { Self::Fixed(512,512) }
}

impl TryFrom<String> for ImageSize {
    type Error = &'static str;
    fn try_from(value: String) -> std::result::Result<Self, Self::Error> {
        if value == "auto" { return Ok(Self::Auto); }
        STANDARD.into_iter().chain(HIGH)
            .find(|(w,h)| value == format!("{w}x{h}"))
            .map(|(w,h)| Self::Fixed(w,h))
            .ok_or("不支援的圖片尺寸")
    }
}

impl From<ImageSize> for String {
    fn from(size: ImageSize) -> Self {
        match size {
            ImageSize::Fixed(w,h) => format!("{w}x{h}"),
            ImageSize::Auto => "auto".into(),
        }
    }
}

impl ImageSize {
    fn dimensions(self, source: Option<(u32,u32)>) -> Result<(u32,u32)> {
        if let Self::Fixed(w,h) = self { return Ok((w,h)); }
        let (w,h) = source.context("自動比例只適用於圖生圖")?;
        // 裁切保留率為兩個交叉乘積的較小值除以較大值。以整數比較避免四捨五入。
        let retained = |&(tw,th): &(u32,u32)| {
            let a = u128::from(w)*u128::from(th);
            let b = u128::from(h)*u128::from(tw);
            (a.min(b),a.max(b))
        };
        Ok(STANDARD.into_iter().max_by(|a,b| {
            let (n,d)=retained(a);
            let (m,e)=retained(b);
            (n*e).cmp(&(m*d))
        }).unwrap())
    }
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub(crate) struct Job {
    #[serde(default)]
    pub model: Option<String>,
    pub prompt: String,
    #[serde(default)]
    pub source: Option<PathBuf>,
    #[serde(default)]
    pub strength: Option<f32>,
    #[serde(default)]
    keep_face: bool,
    #[serde(default)]
    keep_pose: bool,
    #[serde(default)]
    face_box: Option<[u16; 4]>,
    #[serde(default)]
    pub seed: Option<u32>,
    #[serde(default)]
    size: ImageSize,
}
#[derive(Deserialize)]
struct Engine {
    exe: PathBuf,
    backend: Option<String>,
    quant: Option<String>,
    diffusion_model: PathBuf,
    vae: PathBuf,
    llm: PathBuf,
    args: Vec<String>,
    model_name: Option<String>,
    sigmas: Option<String>,
    vision: Option<PathBuf>,
}
#[derive(Serialize, Deserialize)]
pub(crate) struct Output {
    pub path: PathBuf,
    pub model: String,
    pub backend: String,
    pub seed: u32,
    pub width: u32,
    pub height: u32,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub face_masks: Option<usize>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub edit_check: Option<String>,
    #[serde(default, skip_serializing)]
    preview: String,
}

impl Output {
    fn pixels(&self) -> Result<Vec<u8>> {
        use base64::Engine as _;
        let pixels = base64::engine::general_purpose::STANDARD.decode(&self.preview)?;
        ensure!(pixels.len() == (SIDE * SIDE * 3) as usize, "縮圖尺寸無效");
        Ok(pixels)
    }

    // 使用工作程序傳回的像素，避免以 MCP 服務帳號重新開啟桌面檔案。
    pub(crate) fn preview_png(&self) -> Result<String> {
        use base64::Engine as _;
        use image::{ExtendedColorType, ImageEncoder, codecs::png::PngEncoder};
        let mut png = Vec::new();
        PngEncoder::new(&mut png).write_image(
            &self.pixels()?,
            SIDE,
            SIDE,
            ExtendedColorType::Rgb8,
        )?;
        Ok(base64::engine::general_purpose::STANDARD.encode(png))
    }
}

fn command(text: &str) -> Option<(bool, &str)> {
    let text = text.trim();
    for (key, edit) in [
        ("/image", false),
        ("/generate", false),
        ("/edit-image", true),
        ("文生圖", false),
        ("圖生圖", true),
    ] {
        if let Some(rest) = text.strip_prefix(key)
            && (rest.is_empty()
                || rest.starts_with(char::is_whitespace)
                || rest.starts_with(['：', ':']))
        {
            return Some((edit, rest.trim_start_matches(['：', ':']).trim()));
        }
    }
    None
}
pub(super) fn matches(text: &str) -> bool {
    command(text).is_some()
}
fn saved_path(message: &Message) -> Option<&Path> {
    if message.role != "assistant" {
        return None;
    }
    let path = Path::new(
        message
            .content
            .lines()
            .last()?
            .strip_prefix('`')?
            .strip_suffix('`')?,
    );
    image_id(path)?;
    Some(path)
}
fn image_id(path: &Path) -> Option<uuid::Uuid> {
    let name = path
        .file_name()?
        .to_str()?
        .strip_prefix("agenticos-")?
        .strip_suffix(".png")?;
    uuid::Uuid::parse_str(name).ok()
}
// 相對編號只計算目前對話中的圖片回覆，避免其他訊息改變編號。
fn previous_image<'a>(history: &'a [Message], index: &str) -> Result<(&'a Path, &'a Message)> {
    let usage = "請以 @1 指定最近一張圖片，@2 指定倒數第二張，依此類推";
    ensure!(index.bytes().all(|b| b.is_ascii_digit()), usage);
    let offset = index.parse::<usize>().context(usage)?.checked_sub(1).context(usage)?;
    history.iter().rev()
        .filter_map(|msg| saved_path(msg).map(|path| (path, msg)))
        .nth(offset)
        .with_context(|| format!("目前對話找不到倒數第 {index} 張圖片"))
}

fn parse_seed(value: &str, history: &[Message]) -> Result<u32> {
    let mut usage = "請輸入 --seed 0 到 2147483647，或用 --seed @1 沿用最近一張圖片的種子";
    let digits = if let Some(index) = value.strip_prefix('@') {
        let (_, msg) = previous_image(history, index)?;
        usage = "指定的圖片沒有可用的種子，請直接輸入數字";
        let (header, path) = msg.content.trim_end().split_once("\n\n").context(usage)?;
        ensure!(!header.contains('\n') && !path.contains('\n'), usage);
        header.rsplit_once(" · PNG · --seed ").context(usage)?.1
    } else {
        value
    };
    ensure!(digits.bytes().all(|b| b.is_ascii_digit()), usage);
    Ok(digits.parse::<i32>().context(usage)? as u32)
}

fn parse(edit: bool, text: &str, history: &[Message]) -> Result<Job> {
    let (source, prompt) = if !edit {
        (None, text)
    } else if let Some(rest) = text.strip_prefix('"') {
        // 選檔器以兩個連續雙引號表示檔名本身的雙引號。
        let mut file = String::new();
        let mut tail = rest;
        loop {
            let (part, after) = tail
                .split_once('"')
                .context("請用雙引號括住原圖的絕對路徑")?;
            file.push_str(part);
            if let Some(next) = after.strip_prefix('"') {
                file.push('"');
                tail = next;
            } else {
                break (Some(file.into()), after.trim());
            }
        }
    } else if text.starts_with('@') {
        let (reference, prompt) = text[1..]
            .split_once(char::is_whitespace)
            .context("請在圖片編號後輸入修改描述")?;
        ensure!(!prompt.trim().is_empty(), "請輸入修改描述");
        (Some(previous_image(history, reference)?.0.to_owned()), prompt.trim())
    } else if text.starts_with('/') {
        let (file, prompt) = text
            .split_once(char::is_whitespace)
            .context("請在檔名後輸入修改描述")?;
        (Some(file.into()), prompt.trim())
    } else {
        (
            Some(
                history
                    .iter()
                    .rev()
                    .find_map(saved_path)
                    .context(
                        "請先產生一張圖片，或輸入 /edit-image \"/完整路徑/圖片.png\" 修改描述",
                    )?
                    .to_owned(),
            ),
            text,
        )
    };
    // 選檔器替換路徑時保留後面的選項，讓草稿和歷史訊息可以直接重送。
    let mut prompt = prompt;
    let mut keep_face = false;
    let mut keep_pose = false;
    let mut face_box = None;
    let mut strength = None;
    let mut seed = None;
    let mut size = None;
    let mut model = None;
    loop {
        let key = prompt
            .split(|c: char| c == '=' || c.is_whitespace())
            .next()
            .unwrap_or_default();
        let usage = match key {
            "--model" => "請指定已安裝的圖片模型",
            "--size" => "請指定 --size 512x512、576x432、624x416、768x432、432x576、416x624、432x768、1024x1024、1152x864、1248x832、1280x720、864x1152、832x1248、720x1280，再加上圖片描述",
            "--seed" => "請輸入 --seed 0 到 2147483647，再加上圖片描述",
            "--preserve" => "請指定 face、pose 或 both",
            "--face-box" => "請以萬分比指定左、上、右、下四個座標",
            "--strength" => "請輸入 --strength 10% 到 95%，再加上修改描述",
            _ => break,
        };
        let rest = &prompt[key.len()..];
        let (value, description) = rest
            .strip_prefix('=')
            .unwrap_or_else(|| rest.trim_start())
            .split_once(char::is_whitespace)
            .context(usage)?;
        if key == "--preserve" {
            ensure!(edit && !keep_face && !keep_pose, "保留條件僅供改圖，請只指定一次");
            ensure!(matches!(value, "face" | "pose" | "both"), usage);
            keep_face = value != "pose";
            keep_pose = value != "face";
        } else if key == "--face-box" {
            ensure!(edit && face_box.is_none(), "臉部範圍僅供改圖，請只指定一次");
            let coords = value.splitn(5, ',').map(str::parse::<u16>).collect::<Result<Vec<_>, _>>().context(usage)?;
            let area = coords.try_into().ok().context(usage)?;
            ensure!(preserve::valid_box(area), usage);
            face_box = Some(area);
        } else if key == "--model" {
            ensure!(model.is_none(), "請只指定一次模型");
            image_slot(value)?;
            model = Some(value.to_owned());
        } else if key == "--size" {
            ensure!(size.is_none(), "請只指定一次圖片尺寸");
            size = Some(
                serde_json::from_value(serde_json::Value::String(value.into())).context(usage)?,
            );
        } else if key == "--seed" {
            ensure!(seed.is_none(), "請只指定一次種子");
            seed = Some(parse_seed(value, history)?);
        } else {
            ensure!(edit, "重繪強度只適用於圖生圖");
            ensure!(strength.is_none(), "請只指定一次重繪強度");
            let digits = value.strip_suffix('%').context(usage)?;
            ensure!(
                digits.len() == 2 && digits.bytes().all(|b| b.is_ascii_digit()),
                usage
            );
            let percent = digits.parse::<u8>().context(usage)?;
            ensure!((10..=95).contains(&percent), usage);
            strength = Some(f32::from(percent) / 100.0);
        }
        prompt = description.trim_start();
        ensure!(!prompt.is_empty(), usage);
    }
    ensure!(edit || !matches!(size, Some(ImageSize::Auto)), "自動比例只適用於圖生圖");
    ensure!(face_box.is_none() || keep_face, "框選範圍需要開啟保留人臉");
    Ok(Job {
        keep_face,
        keep_pose,
        face_box,
        model,
        prompt: prompt.into(),
        source,
        strength,
        seed,
        size: size.unwrap_or_default(),
    })
}
fn decode(path: &Path) -> Result<(image::DynamicImage, image::metadata::Orientation)> {
    use std::os::unix::fs::OpenOptionsExt;
    let file = fs::OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NONBLOCK)
        .open(path)?;
    decode_file(file)
}

fn decode_file(file: fs::File) -> Result<(image::DynamicImage, image::metadata::Orientation)> {
    use image::ImageDecoder;
    let meta = file.metadata()?;
    ensure!(
        meta.is_file() && meta.len() <= 32 << 20,
        "請使用 32 MiB 以內的圖片"
    );
    let mut reader = ImageReader::new(std::io::BufReader::new(file)).with_guessed_format()?;
    ensure!(
        matches!(
            reader.format(),
            Some(ImageFormat::Jpeg | ImageFormat::Png | ImageFormat::WebP)
        ),
        "請使用 PNG、JPEG 或 WebP 圖片"
    );
    let mut limits = image::Limits::default();
    limits.max_image_width = Some(8192);
    limits.max_image_height = Some(8192);
    limits.max_alloc = Some(192 << 20);
    reader.limits(limits.clone());
    let mut decoder = reader.into_decoder()?;
    limits.reserve(decoder.total_bytes())?;
    decoder.set_limits(limits)?;
    let orientation = decoder
        .orientation()
        .unwrap_or(image::metadata::Orientation::NoTransforms);
    Ok((image::DynamicImage::from_decoder(decoder)?, orientation))
}

fn prepare_source(path: &Path, size: ImageSize) -> Result<image::DynamicImage> {
    use image::metadata::Orientation::*;
    let (mut image, orientation) = match worker_io::inherited(draft::INPUT)? {
        Some(file) => decode_file(file)?,
        None => decode(path)?,
    };
    // 先在原圖座標裁切，縮小後才旋轉，避免再配置全尺寸旋轉圖。
    let rotated = matches!(
        orientation,
        Rotate90 | Rotate270 | Rotate90FlipH | Rotate270FlipH
    );
    let (w, h) = (image.width(), image.height());
    let oriented = if rotated { (h, w) } else { (w, h) };
    let (mut tw, mut th) = size.dimensions(Some(oriented))?;
    if rotated {
        std::mem::swap(&mut tw, &mut th);
    }
    let cw = ((h * tw + th / 2) / th).clamp(1, w);
    let ch = ((w * th + tw / 2) / tw).clamp(1, h);
    if (w, h) != (cw, ch) {
        image = image.crop_imm((w - cw) / 2, (h - ch) / 2, cw, ch);
    }
    let mut input = image.resize_exact(tw, th, image::imageops::FilterType::Triangle);
    input.apply_orientation(orientation);
    Ok(input)
}

// sd-server 會將部分尺寸向上對齊至 32 像素。只裁去引擎補上的邊緣，拒收其他尺寸。
fn exact_output(path: &Path, width: u32, height: u32) -> Result<image::DynamicImage> {
    let (image, _) = decode(path)?;
    let (w, h) = (image.width(), image.height());
    if (w, h) == (width, height) {
        return Ok(image);
    }
    ensure!(
        (w, h) == (width.next_multiple_of(32), height.next_multiple_of(32)),
        "生圖尺寸不符，收到 {w} × {h}，預期 {width} × {height}"
    );
    let cropped = image.crop_imm((w - width) / 2, (h - height) / 2, width, height);
    cropped.save_with_format(path, ImageFormat::Png)?;
    Ok(cropped)
}

use crate::models::provider::images::image_slot;

fn generate(job: Job, config: &Path, home: &Path) -> Result<serde_json::Value> {
    generate_with(
        job,
        config,
        home,
        Resources::current,
        placement::free_cuda_mib,
    )
}

fn image_config(job: &Job, config: &Path) -> Result<(Option<&'static str>, Option<PathBuf>)> {
    let slot = job.model.as_deref().map(image_slot).transpose()?;
    let root = config.parent().and_then(Path::parent).context("圖片設定路徑錯誤")?;
    let slot = slot.or_else(|| {
        (job.source.is_some() && job.strength.is_none() && root.join("edit/ready").is_file()
            && root.join("edit").canonicalize().is_ok_and(|target| root.join("qwen-edit").canonicalize().ok().as_ref() == Some(&target)))
            .then_some("qwen-edit")
    });
    // 舊版只有 current 的安裝也能接受明確的模型名稱。下方仍要核對設定中的名稱。
    let slot = slot.filter(|name| root.join(name).join("images.json").exists());
    let selected = slot.map(|name| root.join(name).join("images.json"));
    Ok((slot, selected))
}

fn generate_with(
    job: Job,
    config: &Path,
    home: &Path,
    mut sample: impl FnMut() -> Resources,
    free_cuda: impl Fn() -> Option<u64>,
) -> Result<serde_json::Value> {
    use std::os::unix::fs::DirBuilderExt;
    let permit = worker_io::permit()?;
    ensure!(
        !job.prompt.trim().is_empty() && job.prompt.len() <= 8192 && !job.prompt.contains('\0'),
        "請輸入 1 到 8192 位元組的圖片描述"
    );
    ensure!(
        job.strength.is_none() || job.source.is_some(),
        "重繪強度只適用於圖生圖"
    );
    ensure!(job.source.is_some() || !matches!(job.size, ImageSize::Auto), "自動比例只適用於圖生圖");
    // 每個請求只抽一次，切換裝置或卸載部分權重時沿用同一個種子。
    let seed = job
        .seed
        .unwrap_or_else(|| (uuid::Uuid::new_v4().as_u128() as u32) & i32::MAX as u32);
    ensure!(seed <= i32::MAX as u32, "種子須介於 0 和 2147483647");
    let (slot, selected) = image_config(&job, config)?;
    // 生成期間持有同一份模型設定的共享鎖，移除時須先取得獨佔鎖。
    let model_file = fs::File::open(selected.as_deref().unwrap_or(config))
        .context("尚未安裝本機生圖模型，請先在本地圖片生成安裝模型")?;
    model_file.try_lock_shared().context("模型正在變更，請稍後再試")?;
    let cfg: Engine = serde_json::from_reader(&model_file)?;
    let model = cfg.model_name.as_deref().unwrap_or("qwen-image-2.1-turbo");
    ensure!(job.model.as_deref().is_none_or(|id| id == model), "選取的圖片模型已變更");
    let chroma = model == "uncanny-chroma-v1.3-flash";
    let editing = model == "qwen-image-edit-2511-uncensored";
    if editing {
        ensure!(job.source.is_some() && cfg.vision.is_some(), "Qwen-Image-Edit 需要原圖與視覺編碼器");
        ensure!(job.strength.is_none(), "指令編輯不使用重繪強度");
    }
    let (description, strength) = job.edit_settings(editing)?;
    ensure!((0.1..=0.95).contains(&strength), "重繪強度須介於 0.1 和 0.95");
    let folder = home.join("Pictures/AgenticOS");
    fs::DirBuilder::new()
        .recursive(true)
        .mode(0o700)
        .create(&folder)?;
    let lock = fs::OpenOptions::new()
        .create(true)
        .write(true)
        .truncate(false)
        .open(folder.join(".render.lock"))?;
    lock.try_lock().context("另一張圖片正在生成，請稍後再試")?;
    let work = tempfile::tempdir_in(&folder)?;
    let prompt = work.path().join("prompt.txt");
    fs::write(&prompt, &description)?;
    let family = fs::read_to_string("/var/lib/agenticos-local-ai/model-id")
        .unwrap_or_else(|_| "qwen4-35b-a3b".into());
    let (source, width, height) = if let Some(file) = job.source {
        ensure!(file.is_absolute(), "請使用原圖的絕對路徑");
        let input = work.path().join("source.png");
        let prepared = prepare_source(&file, job.size).map_err(|error| {
            let code = match error.downcast_ref::<std::io::Error>() {
                Some(e) if e.kind() != std::io::ErrorKind::UnexpectedEof => "chat_source_access",
                _ => "chat_source_invalid",
            };
            error.context(crate::Fault(code)).context("無法讀取原圖")
        })?;
        prepared.save(&input)?;
        (Some(input), prepared.width(), prepared.height())
    } else {
        let (width, height) = job.size.dimensions(None)?;
        (None, width, height)
    };
    let pooled = if config == Path::new(CONFIG) && cfg.backend.as_deref() == Some("cuda") {
        pool::render(&cfg, slot, &description, source.as_deref(), (width, height), strength, seed, work.path())?
    } else {
        None
    };
    if let Some(permit) = permit
        && pooled.is_none() && cfg.backend.as_deref() == Some("cuda")
        && cfg.args.first().is_some_and(|arg| arg == "--backend")
        && cfg.args.get(1).is_some_and(|arg| arg == "cuda0")
    {
        worker_io::cuda_ready(permit)?;
    }
    let mut preferred = placement::preferred_rocm(&cfg, family.trim());
    let mut devices = None;
    let mut previous = None;
    let (result, backend) = loop {
        if let Some(path) = pooled {
            break (path, "cuda0".to_owned());
        }
        let budget = sample();
        let (mode, backend) = if let Some(rocm) = preferred.take() {
            (rocm, "rocm0")
        } else {
            // ROCm 成功時不必啟動 Vulkan 程序探測裝置。
            let devices = devices.get_or_insert_with(|| Devices::detect(&cfg, family.trim()));
            let mode = placement::select(&cfg, devices, &budget, previous, &free_cuda)?;
            let backend = if mode == Placement::Cpu {
                "cpu"
            } else {
                devices.requested.as_str()
            };
            (mode, backend)
        };
        // 每個模式最多執行一次，失敗的部分輸出不得交給後續模式。
        let result = work.path().join(match mode {
            Placement::Rocm { .. } => "rocm.png",
            Placement::Configured => "output.png",
            Placement::Stream => "stream.png",
            Placement::Cpu => "cpu.png",
        });
        let mut cmd = mode.command(&cfg);
        cmd.arg("--diffusion-model")
            .arg(&cfg.diffusion_model)
            .arg("--vae")
            .arg(&cfg.vae)
            .arg(if chroma { "--t5xxl" } else { "--llm" })
            .arg(&cfg.llm)
            .arg("--prompt-file")
            .arg(&prompt)
            .args([
                "--steps",
                if editing { "4" } else { "8" },
                "--cfg-scale",
                "1.0",
                "--sampling-method",
                "euler",
                "-W",
                &width.to_string(),
                "-H",
                &height.to_string(),
                "-s",
            ])
            .arg(seed.to_string())
            .arg("-o")
            .arg(&result);
        mode.apply(&mut cmd, &cfg);
        if (editing || chroma || model == "ernie-image-turbo-unfiltered-q8")
            && backend == "vulkan0" && mode == Placement::Configured && !cfg.args.iter().any(|arg| arg == "--mmap")
        {
            cmd.arg("--mmap");
        }
        if editing {
            cmd.arg("--llm_vision").arg(cfg.vision.as_ref().unwrap())
                .args(["--flow-shift", "3"]);
        } else if !matches!(model, "z-image-turbo" | "uncanny-chroma-v1.3-flash" | "ernie-image-turbo-unfiltered-q8") {
            cmd.arg("--sigmas")
                .arg(cfg.sigmas.as_deref().unwrap_or(SIGMAS));
        }
        if editing {
            cmd.arg("--ref-image").arg(source.as_ref().unwrap());
        } else if let Some(input) = &source {
            cmd.arg("--init-img")
                .arg(input)
                .arg("--strength")
                .arg(strength.to_string());
        }
        if let Some(n) = budget.threads {
            cmd.arg("--threads").arg(n.to_string());
        }
        cmd.env("AGENTICOS_STRATA_MODEL_ID", family.trim());
        let (success, oom) = placement::execute(cmd)?;
        if success {
            break (result, backend.to_owned());
        }
        ensure!(oom, "生圖引擎執行失敗，請確認模型及 GPU 資源");
        ensure!(mode != Placement::Cpu, memory_error("生圖引擎記憶體不足"));
        // 選配後端僅嘗試一次。顯存不足時，從原設定重新評估 GPU 與主機記憶體。
        if !matches!(mode, Placement::Rocm { .. }) {
            previous = Some(mode);
        }
    };
    let mut image = exact_output(&result, width, height)?;
    let mut face_masks = None;
    if job.keep_face {
        let input = source.as_deref().context("缺少原圖")?;
        let (masked, count) = if let Some(area) = job.face_box {
            (preserve::restore(image, input, area)?, 1)
        } else {
            preserve::restore_faces(image, input)?
        };
        image = masked;
        face_masks = Some(count);
    }
    // 遮罩已還原的像素不再著色。所有前端都從同一張最終圖產生預覽與檢查結果。
    let mut edit_check = None;
    if let (Some(path), Some(tint)) = (source.as_deref(), recolor::requested(&job.prompt)) {
        let original = image::open(path)?.into_rgba8();
        let mut candidate = image.into_rgba8();
        ensure!(original.dimensions() == candidate.dimensions(), "改色範圍與原圖尺寸不符");
        let changed = tint.apply(original.as_raw(), candidate.as_mut(), width as usize);
        image = image::DynamicImage::ImageRgba8(candidate);
        edit_check = Some(if changed { "localized" } else { "color_unconfirmed" });
    }
    if face_masks.unwrap_or(0) > 0 || edit_check == Some("localized") {
        image.save_with_format(&result, image::ImageFormat::Png)?;
    }
    let thumbnail = image.thumbnail(SIDE, SIDE).to_rgb8();
    // 對話與 MCP 共用固定尺寸的 RGB 縮圖，保留完整構圖。
    let preview = if thumbnail.dimensions() == (SIDE, SIDE) {
        thumbnail
    } else {
        let mut canvas = image::RgbImage::from_pixel(SIDE, SIDE, image::Rgb([32, 36, 44]));
        image::imageops::replace(
            &mut canvas,
            &thumbnail,
            ((SIDE - thumbnail.width()) / 2).into(),
            ((SIDE - thumbnail.height()) / 2).into(),
        );
        canvas
    };
    let path = folder.join(format!("agenticos-{}.png", uuid::Uuid::new_v4()));
    use std::os::unix::fs::PermissionsExt;
    fs::set_permissions(&result, fs::Permissions::from_mode(0o600))?;
    fs::hard_link(&result, &path)?;
    use base64::Engine as _;
    Ok(
        serde_json::json!({"path":path,"model":model,"backend":backend,"seed":seed,"width":width,"height":height,"face_masks":face_masks,"edit_check":edit_check,"preview":base64::engine::general_purpose::STANDARD.encode(preview.as_raw())}),
    )
}

// 桌面沿用已翻譯的資源錯誤，CLI 與工具保留具體的裝置或主機限制。
fn memory_error(detail: &'static str) -> anyhow::Error {
    crate::fault("out_of_memory").context(detail)
}

pub fn worker() -> Result<()> {
    ensure!(unsafe { libc::geteuid() } != 0, "請使用桌面帳號");
    let job = serde_json::from_reader(std::io::stdin().take(65537))?;
    let home = PathBuf::from(std::env::var_os("HOME").context("缺少個人資料夾")?);
    let reply = generate(job, Path::new(CONFIG), &home)
        .unwrap_or_else(|e| serde_json::json!({"error":e.to_string(), "code":crate::status_code(&e)}));
    serde_json::to_writer(std::io::stdout(), &reply)?;
    Ok(())
}

pub(crate) fn run(job: Job, stop: Option<&AtomicBool>, until: Option<Instant>) -> Result<Output> {
    run_with_input(job, stop, until, None).map_err(|e| {
        match tool_failure(crate::status_code(&e)) {
            Some(failure) => failure.into_error(),
            None => e,
        }
    })
}

// 對話、桌面背景工作與直接呼叫共用 Fault 代碼。對外只提供固定訊息，避免夾帶原圖路徑。
pub(crate) struct ToolFailure {
    code: &'static str,
    message: &'static str,
    hint: &'static str,
}

impl ToolFailure {
    pub(crate) fn details(&self) -> serde_json::Value {
        serde_json::json!({"code":self.code, "error":self.message, "hint":self.hint})
    }

    pub(crate) fn into_error(self) -> anyhow::Error {
        crate::fault(self.code).context(format!("{}{}", self.message, self.hint))
    }
}

pub(crate) fn tool_failure(code: &str) -> Option<ToolFailure> {
    let (code, message, hint) = match code {
        "chat_source_access" => (
            "chat_source_access", "無法存取原圖。",
            "請確認檔案仍存在且桌面帳號可讀取，或重新貼上原圖。",
        ),
        "chat_source_invalid" => (
            "chat_source_invalid", "無法解碼原圖。",
            "請使用完整的 PNG、JPEG 或 WebP，大小上限 32 MiB，長寬各不超過 8192 像素。",
        ),
        "out_of_memory" => (
            "out_of_memory", "生圖所需的記憶體不足。",
            "可用 gpu_status 和 memory_status 查詢顯存與主機記憶體。若 local_ai_pool_status 顯示可用且閒置，可依 release_targets 用 local_ai_pool_release 釋放不用的模型。也可參考 idle_unload_seconds 等待閒置卸載，或查 provider_profile，在 local_image_generate 的 request 切換較小的已安裝 model 或降低 size。",
        ),
        _ => return None,
    };
    Some(ToolFailure { code, message, hint })
}

fn run_with_input(job: Job, stop: Option<&AtomicBool>, until: Option<Instant>, input: Option<fs::File>) -> Result<Output> {
    if !crate::models::local_ai::Feature::Images.enabled() {
        anyhow::bail!("本地圖片生成已關閉，請在 AI 供應商中開啟");
    }
    let mut cmd = crate::desktop::desktop_account::image_command()?;
    #[cfg(test)]
    if let Some(path) = std::env::var_os("AOS_TEST_IMAGE_BINARY") {
        cmd = crate::desktop::desktop_account::command_for(Path::new(&path))?.0;
        if let Some(home) = std::env::var_os("AOS_TEST_IMAGE_HOME") {
            cmd.env("HOME", home);
        }
    }
    if let Some(file) = input {
        worker_io::pass(&mut cmd, draft::INPUT, file);
    }
    cmd.arg("--session-image-worker");
    let timeout = Instant::now() + Duration::from_secs(1800);
    let deadline = until.unwrap_or(timeout).min(timeout);
    let input = serde_json::to_vec(&job)?;
    let (status, out) = if unsafe { libc::geteuid() } == 0 && !Path::new(pool::SOCKET).exists() {
        worker_io::run(&mut cmd, &input, stop, deadline, placement::release_idle_cuda)?
    } else {
        process::bounded_output(&mut cmd, &input, stop, 128 << 10, Some(deadline))?
    };
    ensure!(status.success(), "生圖程序未能完成");
    let value: serde_json::Value = serde_json::from_slice(&out)?;
    if let Some(error) = value["error"].as_str() {
        match value["code"].as_str() {
            Some("out_of_memory") => return Err(crate::fault("out_of_memory").context(error.to_owned())),
            Some("chat_source_access") => return Err(crate::fault("chat_source_access").context(error.to_owned())),
            Some("chat_source_invalid") => return Err(crate::fault("chat_source_invalid").context(error.to_owned())),
            _ => anyhow::bail!("{error}"),
        }
    }
    Ok(serde_json::from_value(value)?)
}

pub(super) fn answer(
    text: &str,
    thread: &crate::store::Thread,
    dir: &Path,
    stop: &std::sync::Arc<AtomicBool>,
    model: Option<&dyn crate::models::responses::Model>,
) -> Option<Result<String>> {
    let (edit, prompt) = command(text)?;
    let reply = || -> Result<String> {
        let history = &thread.messages;
        let mut job = parse(edit, prompt, history)?;
        if text.trim_start().starts_with("/generate") {
            job = intent::resolve(job, history, model, stop)?;
        }
        let input = draft::open(dir, &thread.id, job.source.as_deref())
            .context(crate::Fault("chat_source_access"))?;
        let output = run_with_input(job, Some(stop), None, input)?;
        let id = image_id(&output.path).context("圖片檔名無效")?;
        let pixels = output.pixels()?;
        let mut tmp = tempfile::NamedTempFile::new_in(dir)?;
        tmp.write_all(&pixels)?;
        tmp.persist_noclobber(dir.join(format!("preview-{id}.rgb")))?;
        Ok(format!(
            "{} · {} · {} × {}{}{} · PNG · --seed {}\n\n`{}`",
            output.model,
            output.backend,
            output.width,
            output.height,
            output.edit_check.map(|s| format!(" · edit-check={s}")).unwrap_or_default(),
            output.face_masks.map(|n| format!(" · face-mask={n}")).unwrap_or_default(),
            output.seed,
            output.path.display()
        ))
    };
    Some(reply())
}

pub(super) fn preview(
    wire: &mut Wire,
    dir: &Path,
    thread: &str,
    revision: u32,
    index: usize,
    msg: &Message,
) -> Result<()> {
    let Some(path) = saved_path(msg) else {
        return Ok(());
    };
    let Some(id) = image_id(path) else {
        return Ok(());
    };
    use base64::Engine as _;
    use std::{fmt::Write as _, os::unix::fs::OpenOptionsExt};
    // 所有預覽均為固定尺寸。拒絕連結、管線與異常檔案，讀完才開始更新桌面。
    const BYTES: usize = (SIDE * SIDE * 3) as usize;
    const PART: usize = 20 * SIDE as usize * 3;
    let Ok(mut file) = fs::File::options().read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(dir.join(format!("preview-{id}.rgb"))) else { return Ok(()) };
    if !file.metadata().is_ok_and(|m| m.is_file() && m.len() == BYTES as u64) {
        return Ok(());
    }
    let mut pixels = vec![0; BYTES];
    if file.read_exact(&mut pixels).is_err() {
        return Ok(());
    }
    let mut data = String::with_capacity(PART / 3 * 4 + path.as_os_str().len() + 128);
    for (part, rows) in pixels.chunks_exact(PART).enumerate() {
        data.clear();
        write!(data, "image-page\t{thread}\t{revision}\t{index}\t{part}\t")?;
        if part == 0 {
            write!(data, "{}\t", path.display())?;
        }
        base64::engine::general_purpose::STANDARD.encode_string(rows, &mut data);
        wire.send(CONVERSATION_EDIT, &data)?;
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn preview_rejects_invalid_storage() -> Result<()> {
        use std::os::unix::{fs::symlink, net::UnixStream};
        let dir = tempfile::tempdir()?;
        let id = uuid::Uuid::new_v4();
        let msg = Message { role: "assistant".into(), content: format!("`/tmp/agenticos-{id}.png`") };
        let file = dir.path().join(format!("preview-{id}.rgb"));
        let (host, mut peer) = UnixStream::pair()?;
        let mut wire = Wire::new(host)?;
        for n in [0, 76799, 76801, 128 << 20] {
            fs::File::create(&file)?.set_len(n)?;
            preview(&mut wire, dir.path(), "test", 1, 2, &msg)?;
        }
        fs::remove_file(&file)?;
        let other = dir.path().join("other.rgb");
        fs::File::create(&other)?.set_len(76800)?;
        symlink(other, &file)?;
        preview(&mut wire, dir.path(), "test", 1, 2, &msg)?;
        wire.send(b'!', "done")?;
        assert_eq!(crate::wire::read_frame(&mut peer)?.0, b'!');
        Ok(())
    }

    #[test]
    fn commands_only_match_explicit_image_requests() -> Result<()> {
        assert_eq!(command("文生圖：一棵樹"), Some((false, "一棵樹")));
        assert_eq!(command("/edit-image: blue"), Some((true, "blue")));
        for text in [
            "什麼是圖生圖？",
            "/images/foo.png",
            "/image-info",
            "文生圖功能說明",
        ] {
            assert!(!matches(text));
        }
        let job = parse(true, "\"/tmp/a b.png\" 加上月亮", &[])?;
        assert_eq!(job.source.as_deref(), Some(Path::new("/tmp/a b.png")));
        assert_eq!(job.prompt, "加上月亮");
        let quoted = parse(true, r#""/tmp/我的 ""照片"".png" 轉成素描"#, &[])?;
        assert_eq!(
            quoted.source.as_deref(),
            Some(Path::new(r#"/tmp/我的 "照片".png"#))
        );
        assert_eq!(quoted.prompt, "轉成素描");
        assert!(parse(true, r#""/tmp/未完成.png"#, &[]).is_err());
        assert!(parse(true, "下一張", &[]).is_err());
        let first = format!("/tmp/agenticos-{}.png", uuid::Uuid::new_v4());
        let history = [
            Message {
                role: "assistant".into(),
                content: format!("圖片\n`{first}`"),
            },
            Message {
                role: "user".into(),
                content: format!("`/tmp/agenticos-{}.png`", uuid::Uuid::new_v4()),
            },
        ];
        assert_eq!(
            parse(true, "改成藍色", &history)?.source,
            Some(first.into())
        );
        Ok(())
    }
    #[test]
    fn relative_image_and_seed_references() -> Result<()> {
        let first = format!("/tmp/agenticos-{}.png", uuid::Uuid::new_v4());
        let second = format!("/tmp/agenticos-{}.png", uuid::Uuid::new_v4());
        let history = [
            Message { role: "assistant".into(), content: format!("舊圖\n`{first}`") },
            Message { role: "assistant".into(), content: format!("模型 · cpu · 512 × 512 · PNG · --seed 0\n\n`{first}`") },
            Message { role: "user".into(), content: format!("`{second}`") },
            Message { role: "assistant".into(), content: format!("模型 · gpu · 640 × 384 · PNG · --seed 98\n\n`{second}`") },
            Message { role: "assistant".into(), content: "無法完成圖片生成。".into() },
        ];
        let (edit, text) = command("圖生圖：@2 --seed=@1 --size auto --strength 45% 水彩 @2").unwrap();
        let job = parse(edit, text, &history)?;
        assert_eq!(job.source.as_deref(), Some(Path::new(&first)));
        assert_eq!(job.seed, Some(98));
        assert_eq!(job.strength, Some(0.45));
        assert_eq!(job.prompt, "水彩 @2");
        assert_eq!(parse(false, "--seed @2 星空", &history)?.seed, Some(0));
        assert_eq!(parse(true, "@3 星空", &history)?.source, Some(first.into()));
        assert_eq!(parse(true, "天空", &history)?.source, Some(second.into()));
        for bad in ["@2", "@0 天空", "@4 天空", "@-1 天空", "--seed @3 天空",
                    "--seed @0 天空", "--seed @4 天空", "--seed @x 天空"] {
            assert!(parse(true, bad, &history).is_err(), "{bad}");
        }
        assert!(parse(false, "--seed @1 星空", &[]).is_err());
        Ok(())
    }

    #[test]
    fn seed_options_preserve_prompt_and_source() -> Result<()> {
        let job = parse(false, "--seed=0 畫一盞燈 --seed 文字", &[])?;
        assert_eq!(job.seed, Some(0));
        assert_eq!(job.prompt, "畫一盞燈 --seed 文字");
        let job = parse(
            true,
            r#""/tmp/一 張.png" --strength=45% --seed 2147483647 暖光"#,
            &[],
        )?;
        assert_eq!(job.seed, Some(2147483647));
        assert_eq!(job.source.unwrap(), Path::new("/tmp/一 張.png"));
        assert_eq!(job.prompt, "暖光");
        assert_eq!(job.strength, Some(0.45));
        for bad in [
            "--seed",
            "--seed 1",
            "--seed -1 x",
            "--seed=+3 x",
            "--seed 1.5 x",
            "--seed 2147483648 x",
            "--seed 1 --seed=2 x",
        ] {
            assert!(parse(false, bad, &[]).is_err());
        }
        Ok(())
    }

    #[test]
    fn edit_strength_survives_history_and_picker() -> Result<()> {
        let file = format!("/tmp/agenticos-{}.png", uuid::Uuid::new_v4());
        let history = [Message {
            role: "assistant".into(),
            content: format!("圖片\n`{file}`"),
        }];
        for percent in [10, 35, 65, 80, 95] {
            let prompt = format!("--strength {percent}%  改成水彩");
            let job = parse(true, &prompt, &history)?;
            assert_eq!(job.source.as_deref(), Some(Path::new(&file)));
            assert_eq!(job.prompt, "改成水彩");
            let worker: Job = serde_json::from_slice(&serde_json::to_vec(&job)?)?;
            assert_eq!(worker.strength, Some(percent as f32 / 100.0));
        }
        let job = parse(true, r#""/tmp/我的 ""照片"".png" --strength=72% 藍色"#, &[])?;
        assert_eq!(
            job.source.as_deref(),
            Some(Path::new(r#"/tmp/我的 "照片".png"#))
        );
        assert_eq!(job.prompt, "藍色");
        assert_eq!(job.strength, Some(0.72));
        assert_eq!(parse(true, "亮度增加 20%", &history)?.strength, None);
        assert!(parse(false, "--strength 50% 畫一朵花", &[]).is_err());
        for bad in [
            "--strength",
            "--strength 10%",
            "--strength 09% x",
            "--strength 96% x",
            "--strength NaN x",
            "--strength=80 x",
        ] {
            assert!(parse(true, bad, &history).is_err());
        }
        Ok(())
    }
    #[test]
    fn source_orientation_and_center_crop() -> Result<()> {
        use image::{ImageEncoder, Rgb, RgbImage, codecs::jpeg::JpegEncoder};
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("直拍.jpg");
        let photo = RgbImage::from_fn(96, 64, |x, y| {
            Rgb([
                if x < 48 { 240 } else { 10 },
                if y < 32 { 240 } else { 10 },
                0,
            ])
        });
        for tag in 1u8..=8 {
            let mut bytes = vec![];
            let mut encoder = JpegEncoder::new_with_quality(&mut bytes, 95);
            // 小端序 TIFF，唯一的 IFD 欄位為 Orientation。
            encoder.set_exif_metadata(vec![
                73, 73, 42, 0, 8, 0, 0, 0, 1, 0, 18, 1, 3, 0, 1, 0, 0, 0, tag, 0, 0, 0, 0, 0, 0, 0,
            ])?;
            encoder.encode_image(&photo)?;
            fs::write(&path, &bytes)?;
            let auto = prepare_source(&path, ImageSize::Auto)?;
            assert_eq!((auto.width(), auto.height()), if tag >= 5 { (416, 624) } else { (624, 416) });
            let wide = prepare_source(&path, ImageSize::Fixed(768,432))?;
            assert_eq!((wide.width(), wide.height()), (768, 432));
            let actual = prepare_source(&path, ImageSize::default())?.to_rgb8();
            let mut expected = image::open(&path)?;
            expected.apply_orientation(image::metadata::Orientation::from_exif(tag).unwrap());
            let expected = expected
                .resize_to_fill(512, 512, image::imageops::FilterType::Triangle)
                .to_rgb8();
            for (x, y) in [(32, 32), (480, 32), (32, 480), (480, 480)] {
                assert_eq!(
                    actual.get_pixel(x, y),
                    expected.get_pixel(x, y),
                    "EXIF {tag}"
                );
            }
            assert_eq!(fs::read(&path)?, bytes);
        }
        let path = dir.path().join("長條.png");
        for (w, h) in [(8192, 1), (1, 8192)] {
            let mut strip = RgbImage::new(w, h);
            strip.put_pixel((w - 1) / 2, (h - 1) / 2, Rgb([255, 0, 0]));
            strip.save(&path)?;
            let result = prepare_source(&path, ImageSize::default())?.to_rgb8();
            assert_eq!(result.dimensions(), (512, 512));
            assert!(result.pixels().all(|p| p.0 == [255, 0, 0]));
        }
        Ok(())
    }

    #[test]
    fn aligned_output_matches_selected_ratio() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("aligned.png");
        for (w, h) in STANDARD.into_iter().chain(HIGH) {
            let (aw, ah) = (w.next_multiple_of(32), h.next_multiple_of(32));
            let mut padded = image::RgbImage::new(aw, ah);
            padded.put_pixel((aw - w) / 2, (ah - h) / 2, image::Rgb([5, 13, 21]));
            padded.save(&path)?;
            let result = exact_output(&path, w, h)?;
            assert_eq!(result.as_rgb8().unwrap().get_pixel(0, 0).0, [5, 13, 21]);
            assert_eq!(image::image_dimensions(&path)?, (w, h));
        }
        assert!(exact_output(&path, 512, 512).is_err());
        Ok(())
    }

    #[test]
    fn session_image_size_options() -> Result<()> {
        for (model, slot) in [("uncanny-chroma-v1.3-flash", "chroma"), ("ernie-image-turbo-unfiltered-q8", "ernie")] {
            let job = parse(false, &format!("--model {model} 山景"), &[])?;
            assert_eq!(image_slot(job.model.as_deref().unwrap())?, slot);
        }
        let id = "qwen-image-edit-2511-uncensored";
        let job = parse(true, &format!("/tmp/a.png --model {id} --size 512x512 山景"), &[])?;
        assert_eq!(job.model.as_deref(), Some(id));
        assert!(parse(false, "--model ../bad 山景", &[]).is_err());
        for (w,h) in STANDARD.into_iter().chain(HIGH) {
            let job=parse(false,&format!("--size {w}x{h} 山景"),&[])?;
            assert_eq!(job.size.dimensions(None)?,(w,h));
            let edit=parse(true,&format!("/tmp/a.png --size {w}x{h} 山景"),&[])?;
            assert_eq!(edit.size.dimensions(Some((300,300)))?,(w,h));
        }
        for (w,h) in STANDARD {
            assert_eq!(ImageSize::Auto.dimensions(Some((w*2,h*2)))?,(w,h));
        }
        let edit = parse(true, "/tmp/photo.png --size auto --seed 2 夕陽", &[])?;
        assert_eq!(edit.size.dimensions(Some((110, 100)))?, (512, 512));
        assert_eq!(edit.size.dimensions(Some((130, 100)))?, (576, 432));
        assert_eq!(edit.size.dimensions(Some((100, 130)))?, (432, 576));
        assert!(parse(false, "--size auto 山景", &[]).is_err());
        let job = parse(false, "--size=768x432 --seed 1 山景", &[])?;
        assert_eq!(job.size.dimensions(None)?, (768, 432));
        assert_eq!(job.prompt, "山景");
        assert_eq!(parse(false, "山景", &[])?.size.dimensions(None)?, (512, 512));
        assert!(parse(false, "--size 512x512 --size 432x768 山景", &[]).is_err());
        assert!(parse(false, "--size 0x0 山景", &[]).is_err());
        Ok(())
    }

    #[test]
    fn session_and_tool_send_same_strength_to_engine() -> Result<()> {
        use std::os::unix::fs::PermissionsExt;
        let home = tempfile::tempdir()?;
        let source = home.path().join(format!("agenticos-{}.png", uuid::Uuid::new_v4()));
        image::RgbImage::new(12, 16).save(&source)?;
        let engine = home.path().join("check.sh");
        // 以測試程序核對傳到引擎的參數和提示檔，避免依賴實際模型。
        fs::write(
            &engine,
            r#"#!/bin/sh
set -eu
while [ "$#" -gt 0 ]; do
    case "$1" in
        --init-img) input=$2 ;;
        -W) width=$2 ;;
        -H) height=$2 ;;
        --strength) strength=$2 ;;
        -s) seed=$2 ;;
        --prompt-file) prompt=$2 ;;
        -o) output=$2 ;;
    esac
    shift
done
test "$seed" = 12345
test "$width:$height" = 432:768
test "$strength" = 0.8
test "$(cat "$prompt")" = 水彩
cp "$input" "$output"
"#,
        )?;
        fs::set_permissions(&engine, fs::Permissions::from_mode(0o700))?;
        let config = home.path().join("images.json");
        fs::write(
            &config,
            serde_json::to_vec(&serde_json::json!({
                "exe":engine, "diffusion_model":"unused", "vae":"unused", "llm":"unused",
                "args":["--backend","cpu"]
            }))?,
        )?;
        let session = parse(
            true,
            &format!(
                r#""{}" --seed 12345 --size 432x768 --strength 80% 水彩"#,
                source.display()
            ),
            &[],
        )?;
        let tool = serde_json::from_value(
            serde_json::json!({"prompt":"水彩","source":source,"strength":0.8,"seed":12345,"size":"432x768"}),
        )?;
        let history = [Message {
            role: "assistant".into(),
            content: format!("模型 · cpu · 512 × 512 · PNG · --seed 12345\n\n`{}`", source.display()),
        }];
        let reused = parse(true, "@1 --seed @1 --size 432x768 --strength 80% 水彩", &history)?;
        for job in [session, tool, reused] {
            let result: Output = serde_json::from_value(generate(job, &config, home.path())?)?;
            assert_eq!(result.seed, 12345);
            assert_eq!(result.backend, "cpu");
            assert_eq!(image::image_dimensions(&result.path)?, (432, 768));
            assert_eq!((result.width, result.height), (432, 768));
            let pixels = result.pixels()?;
            assert_eq!(&pixels[..3], &[32, 36, 44]);
            // 直向縮圖等比置中，檢查第一列的實際圖像起點。
            let left = ((SIDE - SIDE * result.width / result.height) / 2) as usize * 3;
            assert_eq!(&pixels[left - 3..left], &[32, 36, 44]);
            assert_eq!(&pixels[left..left + 3], &[0, 0, 0]);
            assert!(!result.preview_png()?.is_empty());
        }
        assert_eq!(image::image_dimensions(source)?, (12, 16));
        Ok(())
    }
    #[test]
    fn gpu_exhaustion_rechecks_budgets_and_isolates_outputs() -> Result<()> {
        use std::os::unix::fs::PermissionsExt;
        let dir = tempfile::tempdir()?;
        let home = dir.path();
        let source = home.join("original.png");
        image::RgbImage::new(16, 16).save(&source)?;
        let engine = home.join("engine.sh");
        fs::write(
            &engine,
            r#"#!/bin/sh
set -eu
if [ "$1" = --list-devices ]; then
    printf 'CPU\nCUDA0\n'
    exit 0
fi
stream=no
while [ "$#" -gt 0 ]; do
    case "$1" in
        --backend) backend=$2 ;;
        --offload-to-cpu) stream=yes ;;
        --threads) threads=$2 ;;
        --init-img) input=$2 ;;
        -W) width=$2 ;;
        -H) height=$2 ;;
        --strength) strength=$2 ;;
        -s) seed=$2 ;;
        --prompt-file) prompt=$2 ;;
        -o) output=$2 ;;
    esac
    shift
done
test ! -e "$output"
test "$strength" = 0.45
test "$(cat "$prompt")" = 水彩
echo "$seed" >> "$0.seeds"
echo "$backend $stream $threads" >> "$0.calls"
if [ "$backend" = cpu ]; then
    cp "$input" "$output"
    exit 0
fi
echo partial > "$output"
echo 'CUDA error: out of memory' >&2
exit 1
"#,
        )?;
        fs::set_permissions(&engine, fs::Permissions::from_mode(0o700))?;
        let config = home.join("images.json");
        fs::write(
            &config,
            serde_json::to_vec(&serde_json::json!({
                "exe":engine, "diffusion_model":source, "vae":source, "llm":source,
                "args":["--backend","cuda0","--diffusion-fa","--mmap","--rng","cuda","--sampler-rng","cuda"]
            }))?,
        )?;
        let job = || Job {
            keep_face: false,
            keep_pose: false,
            face_box: None,
            model: None,
            prompt: "水彩".into(),
            source: Some(source.clone()),
            strength: Some(0.45),
            seed: None,
            size: ImageSize::default(),
        };
        let calls = home.join("engine.sh.calls");
        let render = |critical_at| {
            let mut n = 0;
            generate_with(
                job(),
                &config,
                home,
                || {
                    n += 1;
                    Resources {
                        ram_mib: Some(8192),
                        critical: n == critical_at,
                        threads: Some(8 >> n),
                    }
                },
                || Some(4096),
            )
        };
        let result: Output = serde_json::from_value(render(0)?)?;
        assert_eq!(result.backend, "cpu");
        assert!(result.seed <= i32::MAX as u32);
        assert_eq!(
            fs::read_to_string(home.join("engine.sh.seeds"))?,
            format!("{}\n", result.seed).repeat(3)
        );
        assert_eq!(image::image_dimensions(result.path)?, (512, 512));
        assert_eq!(
            fs::read_to_string(&calls)?,
            "cuda0 no 4\ncuda0 yes 2\ncpu no 1\n"
        );
        fs::write(&calls, "")?;
        let error = render(3).unwrap_err();
        assert_eq!(crate::status_code(&error), "out_of_memory");
        assert!(error.to_string().contains("主機記憶體"));
        assert_eq!(fs::read_to_string(calls)?, "cuda0 no 4\ncuda0 yes 2\n");
        assert_eq!(image::image_dimensions(source)?, (16, 16));
        Ok(())
    }

    #[test]
    fn memory_hint_offers_idle_release_and_per_request_switching() {
        let details = tool_failure("out_of_memory").unwrap().details();
        let hint = details["hint"].as_str().unwrap();
        for term in ["gpu_status", "local_ai_pool_status", "閒置", "local_ai_pool_release", "release_targets", "idle_unload_seconds",
                     "provider_profile", "local_image_generate", "model", "size"] {
            assert!(hint.contains(term), "{term}");
        }
        assert!(!tool_failure("chat_source_invalid").unwrap().hint.contains("local_ai_pool_release"));
    }

    #[test]
    fn reject_invalid_requests_before_loading_model() {
        for json in [
            r#"{"prompt":" "}"#,
            r#"{"prompt":"a","seed":2147483648}"#,
            r#"{"prompt":"a","strength":0.2}"#,
            r#"{"prompt":"a","source":"/tmp/a","strength":1.1}"#,
        ] {
            let e = generate(
                serde_json::from_str(json).unwrap(),
                Path::new("/missing"),
                Path::new("/missing"),
            )
            .unwrap_err();
            assert!(!e.to_string().contains("安裝"));
        }
        assert!(serde_json::from_str::<Job>(r#"{"prompt":"a","exe":"other"}"#).is_err());
    }
}
