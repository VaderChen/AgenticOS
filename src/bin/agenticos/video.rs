//! 影片生成工作，與桌面和終端機共用同一個 Vulkan 引擎。
use anyhow::{Context, Result, bail, ensure};
use signal_hook::consts::{SIGINT, SIGTERM};
use std::{
    env,
    ffi::OsString,
    fs,
    io::{self, BufRead, BufReader, Read, Write},
    os::unix::{ffi::OsStrExt, net::UnixStream, process::CommandExt},
    path::{Path, PathBuf},
    process::{Child, Command, Stdio},
    sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
        mpsc,
    },
    time::Duration,
};
#[path = "video/models.rs"]
mod models;

const CORE: &[&str] = &[
    "processor/added_tokens.txt",
    "processor/merges.txt",
    "processor/vocab.txt",
    "text_encoder/embedding.bin",
    "text_encoder/text_encoder.ncnn.param",
    "text_encoder/text_encoder.ncnn.bin",
    "vae/decoder.ncnn.param",
    "vae/decoder.ncnn.bin",
    "audio_vae/decoder.ncnn.param",
    "audio_vae/decoder.ncnn.bin",
    "transformer/fl2va/transformer-core.ncnn.param",
    "transformer/fl2va/transformer-core.ncnn.bin",
    "transformer/fl2va/fixed-build/modulations.ncnn.param",
    "transformer/fl2va/fixed-build/modulations.ncnn.bin",
    "transformer/fl2va/fixed-modulations-bf16-steps50-none.bin",
];
const KEYFRAMES: &[&str] = &[
    "vae/encoder_spatial.ncnn.param",
    "vae/encoder_spatial.ncnn.bin",
    "vision/vision_encoder.ncnn.param",
    "vision/vision_encoder.ncnn.bin",
    "vision/vision_pos_embed.f32",
    "transformer/fl2va/fixed-modulations-bf16-steps50-video.bin",
];

fn data_dir() -> Result<PathBuf> {
    Ok(
        PathBuf::from(env::var_os("HOME").context("找不到本機使用者目錄")?)
            .join(".local/share/agenticos/h3"),
    )
}

fn engine() -> Option<PathBuf> {
    if let Some(path) = env::var_os("AGENTICOS_H3_ENGINE") {
        let path = PathBuf::from(path);
        return (path.is_absolute() && path.is_file()).then_some(path);
    }
    [
        "/opt/agenticos/h3/bin/h3-ncnn-vulkan",
        "/usr/local/bin/h3-ncnn-vulkan",
        "/usr/bin/h3-ncnn-vulkan",
    ]
    .into_iter()
    .map(PathBuf::from)
    .find(|path| path.is_file())
    .or_else(|| {
        let path = data_dir().ok()?.join("bin/h3-ncnn-vulkan");
        path.is_file().then_some(path)
    })
}

fn missing(models: &Path, files: &[&'static str]) -> Option<&'static str> {
    files.iter().copied().find(|part| {
        !fs::metadata(models.join(part)).is_ok_and(|meta| meta.is_file() && meta.len() > 0)
    })
}

struct Settings {
    models: PathBuf,
    prompt: String,
    width: u32,
    height: u32,
    frames: u32,
    steps: u32,
    seed: u64,
    first: Option<PathBuf>,
    last: Option<PathBuf>,
    output: Option<PathBuf>,
}

impl Settings {
    fn parse(args: &[OsString]) -> Result<Self> {
        let mut cfg = Self {
            models: data_dir()?.join("models/h3"),
            prompt: String::new(),
            width: 384,
            height: 256,
            frames: 22,
            steps: 50,
            seed: 42,
            first: None,
            last: None,
            output: None,
        };
        let mut fields = args.chunks_exact(2);
        for pair in fields.by_ref() {
            let value = &pair[1];
            let text = || value.to_str().context("此影片參數需要 UTF-8 文字");
            match pair[0].to_str() {
                Some("--models") => cfg.models = PathBuf::from(value),
                Some("--prompt") => cfg.prompt = text()?.trim().to_owned(),
                Some("--size") => {
                    let (w, h) = text()?.split_once('x').context("尺寸須使用 寬x高")?;
                    (cfg.width, cfg.height) = (w.parse()?, h.parse()?);
                }
                Some("--frames") => cfg.frames = text()?.parse()?,
                Some("--steps") => cfg.steps = text()?.parse()?,
                Some("--seed") => cfg.seed = text()?.parse()?,
                Some("--first") => cfg.first = Some(PathBuf::from(value)),
                Some("--last") => cfg.last = Some(PathBuf::from(value)),
                Some("--output") => cfg.output = Some(PathBuf::from(value)),
                _ => bail!("未知的影片參數 {}", pair[0].to_string_lossy()),
            }
        }
        ensure!(fields.remainder().is_empty(), "缺少影片參數");
        ensure!(
            !cfg.prompt.is_empty() && cfg.prompt.len() <= 2048,
            "請提供最多 2 KiB 的提示文字"
        );
        ensure!(cfg.models.is_absolute(), "模型需要使用絕對路徑");
        ensure!(
            [cfg.width, cfg.height]
                .iter()
                .all(|n| (32..=4096).contains(n) && n % 32 == 0),
            "寬度與高度須介於 32–4096，且為 32 的倍數"
        );
        ensure!(
            (22..=345).contains(&cfg.frames) && (2..=100).contains(&cfg.steps),
            "格數或取樣步數超出範圍"
        );
        for path in cfg.first.iter().chain(&cfg.last) {
            ensure!(
                path.is_absolute() && path.is_file(),
                "找不到關鍵影格，請核對絕對路徑"
            );
        }
        Ok(cfg)
    }

    fn keyframes(&self) -> bool {
        self.first.is_some() || self.last.is_some()
    }

    fn command(&self, engine: &Path, candidate: Option<&Path>) -> Command {
        let mut command = Command::new(engine);
        command
            .arg("-m")
            .arg(&self.models)
            .arg("-p")
            .arg(&self.prompt)
            .args(["-t", if self.keyframes() { "fl2va" } else { "t2va" }])
            .arg("-s")
            .arg(format!("{},{}", self.width, self.height))
            .arg("-f")
            .arg(self.frames.to_string())
            .arg("-l")
            .arg(self.steps.to_string())
            .arg("-r")
            .arg(self.seed.to_string());
        if let Some(first) = &self.first {
            command.arg("-i").arg(first);
        }
        if let Some(last) = &self.last {
            command.arg("--last-image").arg(last);
        }
        if let Some(output) = candidate {
            command.arg("-o").arg(output);
        } else {
            command.arg("--estimate-memory");
        }
        command
    }
}

fn output_path(cfg: &Settings) -> Result<PathBuf> {
    if let Some(path) = &cfg.output {
        ensure!(
            path.is_absolute()
                && matches!(
                    path.extension().and_then(|ext| ext.to_str()),
                    Some("webm" | "mkv")
                ),
            "輸出需要 .webm 或 .mkv 的絕對路徑"
        );
        return Ok(path.clone());
    }
    let videos = PathBuf::from(env::var_os("HOME").context("找不到本機使用者目錄")?)
        .join("Videos/AgenticOS");
    fs::create_dir_all(&videos)?;
    Ok(videos.join(format!(
        "H3-{}-{}.webm",
        chrono::Local::now().format("%Y%m%d-%H%M%S"),
        uuid::Uuid::new_v4().simple()
    )))
}

fn record(kind: &str, detail: &str) -> io::Result<()> {
    let mut output = io::stdout().lock();
    let clean: String = detail
        .chars()
        .take(250)
        .map(|c| if c.is_control() { ' ' } else { c })
        .collect();
    writeln!(output, "{kind}\t{clean}")?;
    output.flush()
}

fn failed_child(child: &mut Child) {
    if matches!(child.try_wait(), Ok(Some(_))) {
        return;
    }
    // 引擎和它啟動的編碼程序一起停止。
    unsafe {
        libc::kill(-(child.id() as i32), libc::SIGKILL);
    }
    let _ = child.kill();
    let _ = child.wait();
}

fn report_line(line: &str, estimate: bool) -> io::Result<()> {
    if estimate {
        if let Some(peak) = line.strip_prefix("Estimated selected peak ") {
            record("L", peak)?;
        }
        return Ok(());
    }
    if let Some((step, _)) = line
        .strip_prefix("DiT ")
        .and_then(|text| text.split_once(' '))
    {
        if let Some((done, total)) = step.split_once('/') {
            if let (Ok(done), Ok(total)) = (done.parse::<u32>(), total.parse::<u32>()) {
                if (1..=100).contains(&total) && done <= total {
                    return record("P", &(10 + done * 80 / total).to_string());
                }
            }
        }
        if step == "total" {
            return record("P", "92");
        }
    }
    if !line.is_empty() && !line.starts_with("prompt = ") && !line.starts_with("output-path = ") {
        record("L", line)?;
    }
    Ok(())
}

fn run_worker(
    mut command: Command,
    name: &str,
    mut line_handler: impl FnMut(&str) -> io::Result<()>,
    mut tick: impl FnMut() -> Result<()>,
) -> Result<bool> {
    let stopped = Arc::new(AtomicBool::new(false));
    signal_hook::flag::register(SIGTERM, stopped.clone())?;
    signal_hook::flag::register(SIGINT, stopped.clone())?;
    let (read, write) = UnixStream::pair()?;
    let stdout = std::os::fd::OwnedFd::from(write.try_clone()?);
    let stderr = std::os::fd::OwnedFd::from(write);
    let mut child = command
        .process_group(0)
        .stdin(Stdio::null())
        .stdout(stdout)
        .stderr(stderr)
        .spawn()
        .with_context(|| format!("無法啟動{name}"))?;
    drop(command);
    let (lines, receive) = mpsc::sync_channel(32);
    let reading = std::thread::spawn(move || {
        for line in BufReader::new(read).split(b'\n') {
            if lines.send(line).is_err() {
                break;
            }
        }
    });
    let mut diagnostic = String::new();
    let result = (|| -> Result<bool> {
        loop {
            if stopped.load(Ordering::Acquire) {
                return Ok(false);
            }
            match receive.recv_timeout(Duration::from_millis(100)) {
                Ok(line) => {
                    let line = line?;
                    let text = String::from_utf8_lossy(&line);
                    if !text.trim().is_empty() {
                        diagnostic = text.trim().chars().take(180).collect();
                    }
                    line_handler(text.trim())?;
                }
                Err(mpsc::RecvTimeoutError::Timeout) => {}
                Err(mpsc::RecvTimeoutError::Disconnected) => {
                    if let Some(status) = child.try_wait()? {
                        ensure!(status.success(), "{name}執行失敗 · {diagnostic}");
                        return Ok(true);
                    }
                    std::thread::sleep(Duration::from_millis(50));
                }
            }
            tick()?;
        }
    })();
    if !matches!(result, Ok(true)) {
        failed_child(&mut child);
    }
    drop(receive);
    let _ = reading.join();
    result
}

fn job_lock() -> Result<fs::File> {
    let runtime = data_dir()?;
    fs::create_dir_all(&runtime)?;
    let lock = fs::OpenOptions::new()
        .create(true)
        .truncate(false)
        .write(true)
        .open(runtime.join("active.lock"))?;
    lock.try_lock().context("已有影片或模型工作正在執行")?;
    Ok(lock)
}

fn generate(cfg: Settings, estimate: bool) -> Result<()> {
    let binary = engine().context("找不到 AgenticOS Vulkan 影片引擎")?;
    ensure!(cfg.models.is_dir(), "找不到 H3 模型資料夾");
    if let Some(part) = missing(&cfg.models, CORE).or_else(|| {
        cfg.keyframes()
            .then(|| missing(&cfg.models, KEYFRAMES))
            .flatten()
    }) {
        bail!("H3 缺少模型檔案 · {part}");
    }
    let runtime = data_dir()?;
    let _lock = job_lock()?;
    let output = if estimate {
        None
    } else {
        Some(output_path(&cfg)?)
    };
    if let Some(path) = &output {
        ensure!(!path.exists(), "輸出位置已有同名檔案");
    }
    let scratch = tempfile::Builder::new()
        .prefix(".h3-work-")
        .tempdir_in(output.as_deref().and_then(Path::parent).unwrap_or(&runtime))?;
    let candidate = output.as_ref().map(|p| {
        scratch
            .path()
            .join("result")
            .with_extension(p.extension().unwrap_or_default())
    });
    let mut command = cfg.command(&binary, candidate.as_deref());
    command.env("H3_WEIGHT_TMPDIR", scratch.path());
    record("P", "0")?;
    if !run_worker(
        command,
        "Vulkan 影片引擎",
        |line| report_line(line, estimate),
        || Ok(()),
    )? {
        record("S", "cancelled")?;
    } else if let Some((candidate, output)) = candidate.zip(output) {
        let metadata = fs::symlink_metadata(&candidate).context("影片引擎未產生輸出")?;
        let mut magic = [0; 4];
        fs::File::open(&candidate)?.read_exact(&mut magic)?;
        ensure!(
            metadata.is_file() && metadata.len() > 4 && magic == [0x1a, 0x45, 0xdf, 0xa3],
            "影片封裝格式無效"
        );
        fs::hard_link(&candidate, &output).context("無法公開新影片，請核對目的資料夾")?;
        let mut text = String::new();
        use std::fmt::Write as _;
        for byte in output.as_os_str().as_bytes() {
            write!(text, "{byte:02x}")?;
        }
        // 路徑長度由 Linux 檔案系統限制；此紀錄保留完整位元組。
        println!("O\t{text}");
        io::stdout().flush()?;
        record("P", "100")?;
        record("S", "done")?;
    } else {
        record("S", "estimated")?;
    }
    Ok(())
}

pub fn run(args: Vec<OsString>) -> Result<()> {
    if args.is_empty() || (args.len() == 1 && args[0] == "--help") {
        println!(
            "AgenticOS 影片生成\n  --video probe [--keyframes] [模型目錄]\n  --video download-models text|keyframes [模型目錄]\n  --video estimate --prompt 文字 [--models 目錄] [--size 寬x高] [--frames 格數]\n  --video generate --prompt 文字 [--first 圖片] [--last 圖片] [--steps 步數] [--seed 種子] [--output 絕對路徑.webm]"
        );
        return Ok(());
    }
    if args[0] == "probe" {
        let keyframes = args.get(1).is_some_and(|value| value == "--keyframes");
        let fields = &args[1 + usize::from(keyframes)..];
        ensure!(fields.len() <= 1, "多餘的影片參數");
        let models = fields
            .first()
            .map(PathBuf::from)
            .unwrap_or(data_dir()?.join("models/h3"));
        models::offer()?;
        let state = if engine().is_none() {
            "no_engine"
        } else if let Some(file) = missing(&models, CORE)
            .or_else(|| keyframes.then(|| missing(&models, KEYFRAMES)).flatten())
        {
            record("L", file)?;
            "no_models"
        } else {
            "ready"
        };
        record("S", state)?;
        return Ok(());
    }
    let result = match args[0].to_str() {
        Some("download-models") => models::download(&args[1..]),
        Some("estimate") => Settings::parse(&args[1..]).and_then(|cfg| generate(cfg, true)),
        Some("generate") => Settings::parse(&args[1..]).and_then(|cfg| generate(cfg, false)),
        _ => bail!("未知的影片操作"),
    };
    if let Err(error) = &result {
        if let Some(preflight) = error.downcast_ref::<models::Preflight>() {
            record("S", preflight.status())?;
        } else {
            record("E", &format!("{error:#}"))?;
        }
    }
    result
}
