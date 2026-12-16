//! 只在已知的生圖設定上調整權重放置。保留自訂引擎的參數。
use super::Engine;
use crate::process;
use anyhow::Result;
use std::{
    io::{self, Read},
    path::Path,
    process::{Command, Stdio},
    time::{Duration, Instant},
};

#[derive(Clone, Copy, Debug, PartialEq)]
pub(super) enum Placement {
    Rocm { fast: bool },
    Configured,
    Stream,
    Cpu,
}

pub(super) struct Devices {
    pub requested: String,
    pub cpu: bool,
    pub gpu: Option<bool>,
}

fn probe(cmd: &mut Command, timeout: Duration) -> Option<String> {
    process::stop_with_parent(cmd);
    let (status, data) =
        process::bounded_output(cmd, &[], None, 64 << 10, Some(Instant::now() + timeout)).ok()?;
    status
        .success()
        .then(|| String::from_utf8_lossy(&data).into_owned())
}

const IMAGE_ROOT: &str = "/opt/agenticos/local-ai/image";
const ROCM_RUN: &str = "/opt/agenticos/local-ai/image/rocm-enabled/run";

fn list_devices(exe: &Path, family: &str) -> Option<String> {
    probe(
        Command::new(exe)
            .env("AGENTICOS_STRATA_MODEL_ID", family)
            .arg("--list-devices"),
        Duration::from_secs(10),
    )
}

// 僅沿用安裝器已啟用的 Radeon 後端。桌面帳號能看見的裝置可能與常駐服務不同。
pub(super) fn preferred_rocm(cfg: &Engine, family: &str) -> Option<Placement> {
    let root = Path::new(IMAGE_ROOT);
    if cfg.backend.as_deref() != Some("vulkan")
        || cfg.args != ["--backend", "vulkan0", "--diffusion-fa"]
        || cfg.exe.file_name()? != "run"
        || cfg.exe.parent()?.parent()? != root
        || !(matches!(
            cfg.model_name.as_deref(),
            Some("qwen-image-2.1-turbo" | "z-image-turbo")
        ) || (cfg.model_name.is_none() && cfg.quant.as_deref() == Some("Q4_K_M")))
        || !Path::new(ROCM_RUN).is_file()
        || std::fs::read_to_string(cfg.exe.with_file_name("backend"))
            .ok()?
            .trim()
            != "radeon"
    {
        return None;
    }
    let devices = list_devices(Path::new(ROCM_RUN), family)?;
    devices
        .lines()
        .any(|line| {
            line.split_whitespace()
                .next()
                .is_some_and(|id| id.eq_ignore_ascii_case("rocm0"))
        })
        .then(|| Placement::Rocm {
            fast: root.join("rocm-fast").is_file(),
        })
}

impl Devices {
    pub fn detect(cfg: &Engine, family: &str) -> Self {
        let requested = cfg
            .args
            .windows(2)
            .find(|pair| pair[0] == "--backend")
            .map(|pair| pair[1].as_str())
            .unwrap_or("auto")
            .to_ascii_lowercase();
        let mut devices = Self {
            requested,
            cpu: false,
            gpu: None,
        };
        if (devices.requested.starts_with("cuda") || devices.requested.starts_with("vulkan"))
            && let Some(list) = list_devices(&cfg.exe, family)
        {
            let has = |name: &str| {
                list.lines()
                    .filter_map(|l| l.split_whitespace().next())
                    .any(|id| id.eq_ignore_ascii_case(name))
            };
            devices.cpu = has("CPU");
            devices.gpu = Some(has(&devices.requested));
        }
        devices
    }
}

// 已指定可見裝置時，CUDA0 是清單第一張卡。未指定時不猜測多卡順序。
fn selected_cuda_mib(raw: &str, visible: Option<&str>) -> Option<u64> {
    let selector = visible.map(|list| list.split(',').next().unwrap_or("").trim());
    let mut selected = None;
    for line in raw.lines().filter(|line| !line.trim().is_empty()) {
        let mut fields = line.split(',').map(str::trim);
        let index = fields.next()?.parse::<u32>().ok()?;
        let uuid = fields.next()?.strip_prefix("GPU-")?;
        let free = fields.next()?;
        if fields.next().is_some() {
            return None;
        }
        let matches = match selector {
            None => true,
            Some(id) => match id.strip_prefix("GPU-") {
                Some(prefix) => !prefix.is_empty() && uuid.starts_with(prefix),
                None => id.parse::<u32>().ok()? == index,
            },
        };
        if matches {
            if selected.is_some() {
                return None;
            }
            selected = Some(free.parse().ok()?);
        }
    }
    selected
}

pub(super) fn free_cuda_mib() -> Option<u64> {
    let raw = probe(
        Command::new(process::executable("nvidia-smi")?)
            .env("LC_ALL", "C")
            .args(["--query-gpu=index,uuid,memory.free", "--format=csv,noheader,nounits"]),
        Duration::from_millis(800),
    )?;
    let visible = std::env::var_os("CUDA_VISIBLE_DEVICES");
    selected_cuda_mib(&raw, match &visible {
        Some(ids) => Some(ids.to_str()?),
        None => None,
    })
}

// Strata 沒有共用繪圖 socket。只在低於串流下限時要求服務釋放閒置權重，
// 服務以自己的工作佇列判斷是否忙碌，下一筆對話仍會按需載入。
const CUDA_STREAM_MIN_MIB: u64 = 2048;

#[cfg(target_os = "linux")]
pub(super) fn release_idle_cuda() -> Result<()> {
    use crate::local_ai::{performance::Backend, status::backend_identity};
    use std::fs;
    let Some(model) = crate::local_ai::installed_alias() else {
        return Ok(());
    };
    let Some(runtime @ (pid, _, Backend::Cuda)) = backend_identity(model) else {
        return Ok(());
    };
    if !fs::read_to_string(format!("/proc/{pid}/comm")).is_ok_and(|s| s.trim() == "strata-host")
        || !matches!(free_cuda_mib(), Some(free) if free < CUDA_STREAM_MIN_MIB)
    {
        return Ok(());
    }
    let key = crate::local_ai_api::engine_key()?;
    let client = reqwest::blocking::Client::builder()
        .no_proxy()
        .redirect(reqwest::redirect::Policy::none())
        .timeout(Duration::from_secs(8))
        .build()?;
    if backend_identity(model) != Some(runtime) {
        return Ok(());
    }
    let response = client
        .post(format!("{}/unload?wait=0", crate::provider::LOCAL_BASE))
        .bearer_auth(key.as_str())
        .json(&serde_json::json!({}))
        .send()?;
    anyhow::ensure!(response.status().is_success(),
        "本地推論服務尚未釋放 GPU（{}），請稍後重試", response.status());
    for _ in 0..6 {
        if free_cuda_mib().is_none_or(|free| free >= CUDA_STREAM_MIN_MIB) {
            return Ok(());
        }
        std::thread::sleep(Duration::from_millis(150));
    }
    anyhow::bail!("GPU 可用顯存仍不足，請稍後再試")
}

fn weights_mib(cfg: &Engine) -> Option<u64> {
    [&cfg.diffusion_model, &cfg.vae, &cfg.llm]
        .into_iter().chain(cfg.vision.iter())
        .try_fold(0u64, |total, path| {
            let size = path.metadata().ok()?.len();
            total.checked_add(size).filter(|_| size > 0)
        })
        .map(|n| n.div_ceil(1 << 20))
}

fn can_host(weights: u64, available: Option<u64>) -> bool {
    weights > 0 && weights <= crate::monitor::dispatch::image_offload_limit(available)
}

pub(super) struct Resources {
    pub ram_mib: Option<u64>,
    pub critical: bool,
    pub threads: Option<usize>,
}

impl Resources {
    pub fn current() -> Self {
        let budget = crate::monitor::dispatch::current();
        Self {
            ram_mib: budget.available_mib(),
            critical: budget.critical_memory(),
            threads: budget.inference.threads,
        }
    }
}

pub(super) fn select(
    cfg: &Engine,
    devices: &Devices,
    budget: &Resources,
    previous: Option<Placement>,
    free_cuda: impl FnOnce() -> Option<u64>,
) -> Result<Placement> {
    use Placement::*;
    let enough_ram = |weights| !budget.critical && can_host(weights, budget.ram_mib);
    if devices.gpu == Some(false) && devices.cpu {
        anyhow::ensure!(previous.is_none(), "生圖引擎無法使用指定的 GPU");
        // 缺少大小資訊時保留原有的裝置相容行為，但不在高記憶體壓力下切換。
        anyhow::ensure!(
            !budget.critical
                && weights_mib(cfg).is_none_or(|w| budget.ram_mib.is_none() || enough_ram(w)),
            "指定的 GPU 不可用，主機記憶體不足以改用 CPU"
        );
        return Ok(Cpu);
    }
    let configured = || {
        anyhow::ensure!(previous.is_none(), "GPU 記憶體不足，請先釋放其他工作");
        Ok(Configured)
    };
    let cuda = cfg.args
        == [
            "--backend",
            "cuda0",
            "--diffusion-fa",
            "--mmap",
            "--rng",
            "cuda",
            "--sampler-rng",
            "cuda",
        ];
    let vulkan = cfg.args == ["--backend", devices.requested.as_str(), "--diffusion-fa"]
        && devices.requested.starts_with("vulkan");
    if devices.gpu != Some(true) || !(cuda || vulkan) || previous == Some(Cpu) {
        return configured();
    }
    let Some(weights) = weights_mib(cfg) else {
        return configured();
    };
    if !enough_ram(weights) {
        anyhow::ensure!(previous.is_none(), "GPU 顯存不足，主機記憶體也無法承接權重");
        return Ok(Configured);
    }
    // 顯存不足後只向下一階移動。分批載入仍失敗時，不能再次使用同一模式。
    if cuda && previous != Some(Stream) {
        let plan = free_cuda().map(|free| cuda_plan(weights, free, devices.cpu));
        return Ok(match previous {
            None => plan.unwrap_or(Configured),
            Some(Configured) if plan == Some(Cpu) => Cpu,
            _ => Stream,
        });
    }
    if previous.is_some() && devices.cpu {
        return Ok(Cpu);
    }
    configured()
}

fn cuda_plan(weights: u64, free: u64, cpu: bool) -> Placement {
    if free >= weights.saturating_add(2048) {
        Placement::Configured
    } else if free < CUDA_STREAM_MIN_MIB && cpu {
        Placement::Cpu
    } else {
        Placement::Stream
    }
}

impl Placement {
    pub fn command(self, cfg: &Engine) -> Command {
        match self {
            Self::Rocm { .. } => Command::new(ROCM_RUN),
            _ => Command::new(&cfg.exe),
        }
    }

    pub fn apply(self, cmd: &mut Command, cfg: &Engine) {
        if let Self::Rocm { fast } = self {
            cmd.args([
                "--backend",
                "rocm0",
                "--diffusion-fa",
                "--mmap",
                "--conv-direct",
                "auto,vae=on",
            ]);
            if fast {
                cmd.args([
                    "--cache-mode",
                    "easycache",
                    "--cache-option",
                    "threshold=0.35,start=0.2,end=0.85",
                ]);
            }
        } else if self == Self::Cpu {
            cmd.args(["--backend", "cpu", "--mmap", "--diffusion-fa"]);
        } else {
            cmd.args(&cfg.args);
            if self == Self::Stream {
                cmd.arg("--offload-to-cpu");
            }
        }
    }
}

// 同時排空兩個輸出串流，不寫入提示詞或完整引擎日誌。保留跨區塊的錯誤片段。
fn gpu_oom(mut reader: impl Read) -> io::Result<bool> {
    let mut buf = [0u8; 8192];
    let mut kept = 0;
    let mut found = false;
    loop {
        let count = reader.read(&mut buf[kept..])?;
        if count == 0 {
            return Ok(found);
        }
        if found {
            continue;
        }
        let len = kept + count;
        buf[..len].make_ascii_lowercase();
        let log = String::from_utf8_lossy(&buf[..len]);
        found = [
            "cudamalloc failed: out of memory",
            "cuda error: out of memory",
            "hipmalloc failed: out of memory",
            "hip error: out of memory",
            "hiperroroutofmemory",
            "vk_error_out_of_device_memory",
            "vk::outofdevicememoryerror",
            "vk::result::eerroroutofdevicememory",
        ]
        .iter()
        .any(|marker| log.contains(marker));
        kept = len.min(64);
        buf.copy_within(len - kept..len, 0);
    }
}

pub(super) fn execute(mut cmd: Command) -> Result<(bool, bool)> {
    let (read, write) = io::pipe()?;
    process::stop_with_parent(&mut cmd);
    let mut child = cmd
        .stdin(Stdio::null())
        .stdout(write.try_clone()?)
        .stderr(write)
        .spawn()?;
    drop(cmd);
    let oom = gpu_oom(read);
    if oom.is_err() {
        let _ = child.kill();
    }
    Ok((child.wait()?.success(), oom?))
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn respects_visible_cuda_order_and_ambiguous_devices() {
        let cards = "0, GPU-abc1, 1024\n1, GPU-abc2, 16384\n";
        assert_eq!(selected_cuda_mib(cards, None), None);
        assert_eq!(selected_cuda_mib(cards, Some("1,0")), Some(16384));
        assert_eq!(selected_cuda_mib(cards, Some("GPU-abc1")), Some(1024));
        assert_eq!(selected_cuda_mib(cards, Some("GPU-abc2,GPU-abc1")), Some(16384));
        for invalid in ["GPU-abc", "GPU-", "2", "-1", "", "MIG-GPU-abc1/1/2"] {
            assert_eq!(selected_cuda_mib(cards, Some(invalid)), None);
        }
        assert_eq!(selected_cuda_mib("0, GPU-123, 0", None), Some(0));
        assert_eq!(selected_cuda_mib("0, GPU-123, N/A", None), None);
        assert_eq!(cuda_plan(10000, selected_cuda_mib(cards, Some("1")).unwrap(), true), Placement::Configured);
    }

    #[test]
    fn placement_and_headroom() {
        assert!(!can_host(10000, None));
        assert!(!can_host(10000, Some(19999)));
        assert!(can_host(10000, Some(20000)));
        assert_eq!(cuda_plan(10000, 12048, true), Placement::Configured);
        assert_eq!(cuda_plan(10000, 8192, true), Placement::Stream);
        assert_eq!(cuda_plan(10000, 1024, true), Placement::Cpu);
        assert_eq!(cuda_plan(10000, 1024, false), Placement::Stream);
    }

    #[test]
    fn fallback_requires_an_available_device_and_host_memory() -> Result<()> {
        use Placement::*;
        let mut weight = tempfile::NamedTempFile::new()?;
        std::io::Write::write_all(&mut weight, b"weights")?;
        let mut cfg = Engine {
            exe: "unused".into(),
            backend: None,
            quant: None,
            diffusion_model: weight.path().into(),
            vae: weight.path().into(),
            llm: weight.path().into(),
            args: ["--backend", "vulkan0", "--diffusion-fa"]
                .map(String::from)
                .into(),
            model_name: None,
            sigmas: None,
            vision: None,
        };
        let mut devices = Devices {
            requested: "vulkan0".into(),
            gpu: Some(true),
            cpu: true,
        };
        let mut host = Resources {
            ram_mib: Some(8192),
            critical: false,
            threads: None,
        };
        let no_probe = || panic!("不應查詢 CUDA");
        assert_eq!(select(&cfg, &devices, &host, None, no_probe)?, Configured);
        assert_eq!(
            select(&cfg, &devices, &host, Some(Configured), no_probe)?,
            Cpu
        );
        assert!(select(&cfg, &devices, &host, Some(Cpu), no_probe).is_err());
        devices.cpu = false;
        assert!(select(&cfg, &devices, &host, Some(Configured), no_probe).is_err());
        devices.cpu = true;
        cfg.args.push("--custom".into());
        assert!(select(&cfg, &devices, &host, Some(Configured), no_probe).is_err());
        devices.gpu = Some(false);
        host.ram_mib = Some(1024);
        assert!(select(&cfg, &devices, &host, None, no_probe).is_err());
        host.ram_mib = Some(8192);
        host.critical = true;
        assert!(select(&cfg, &devices, &host, None, no_probe).is_err());
        host.critical = false;
        assert_eq!(select(&cfg, &devices, &host, None, no_probe)?, Cpu);
        Ok(())
    }

    #[test]
    fn only_device_failures_across_chunks() {
        let log = format!("{}cudaMalloc failed: out of memory", "x".repeat(8188));
        assert!(gpu_oom(log.as_bytes()).unwrap());
        assert!(gpu_oom("VK_ERROR_OUT_OF_DEVICE_MEMORY".as_bytes()).unwrap());
        assert!(!gpu_oom("out of memory / invalid weights".as_bytes()).unwrap());
    }
}
