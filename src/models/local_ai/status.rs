//! 讀取服務實際啟動的後端，並以不喚醒模型的健康端點檢查服務。
use super::performance::Backend;
use crate::{http::Http, models::provider::LOCAL_BASE};
use anyhow::{Result, bail};
use serde::Serialize;
use std::{
    fs,
    io::{self, Read, Write},
    path::Path,
    sync::{Arc, atomic::AtomicBool},
    time::{Duration, Instant},
};

#[derive(Default, PartialEq, Eq, Serialize)]
#[serde(rename_all = "lowercase")]
enum State {
    #[default]
    Unknown,
    Unready,
    Ready,
}

#[derive(Default, Serialize)]
pub(crate) struct Status {
    state: State,
    backend: Option<&'static str>,
    device: Option<String>,
    model: Option<&'static str>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pid: Option<u32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    start_ticks: Option<u64>,
    #[serde(skip_serializing_if = "Option::is_none")]
    launch: Option<Launch>,
    #[serde(skip_serializing_if = "Option::is_none")]
    external_api: Option<crate::models::local_ai_api::load::Load>,
}

#[derive(Default, Serialize, Debug, PartialEq)]
pub(crate) struct Launch {
    threads: Option<u32>,
    threads_batch: Option<u32>,
    cache_ram_mib: Option<u32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub(crate) idle_unload_seconds: Option<u32>,
    #[serde(skip)]
    strata_front: bool,
}

// 僅保留啟動器傳入的數字，不傳出程序參數、檔名或憑證。未指定的值由引擎決定。
fn launch_args(proc: &Path, pid: u32) -> Option<Launch> {
    const MAX: u64 = 65536;
    let mut bytes = Vec::new();
    fs::File::open(proc.join(pid.to_string()).join("cmdline"))
        .ok()?
        .take(MAX + 1)
        .read_to_end(&mut bytes)
        .ok()?;
    if bytes.len() > MAX as usize || bytes.last() != Some(&0) {
        return None;
    }
    let fields = bytes[..bytes.len() - 1].split(|b| *b == 0);
    let mut args = fields.clone().skip(1);
    let mut launch = Launch::default();
    while let Some(flag) = args.next() {
        let (slot, allow_zero) = match flag {
            b"--threads" => (&mut launch.threads, false),
            b"--threads-batch" => (&mut launch.threads_batch, false),
            b"--cache-ram" => (&mut launch.cache_ram_mib, true),
            b"--sleep-idle-seconds" | b"--idle-unload" => (&mut launch.idle_unload_seconds, true),
            _ => continue,
        };
        let value = args.next()?;
        if slot.is_some() || !value.iter().all(u8::is_ascii_digit) {
            return None;
        }
        let n = std::str::from_utf8(value).ok()?.parse::<u32>().ok()?;
        if n == 0 && !allow_zero {
            return None;
        }
        *slot = Some(n);
    }
    launch.strata_front = fields.clone().any(|s| s.ends_with(b"/strata_http.py"))
        && fields.clone().zip(fields.skip(1)).any(|(a, b)| a == b"--engine" && b == b"strata");
    (launch != Launch::default()).then_some(launch)
}

#[derive(PartialEq)]
pub(crate) struct Runtime {
    pid: u32,
    started: u64,
    backend: &'static str,
    device: Option<String>,
    model: &'static str,
}

const RUNTIME_FILE: &str = "/run/agenticos-local-ai/runtime";

pub(crate) fn backend_identity(model: &str) -> Option<(u32, u64, Backend)> {
    let runtime = Runtime::current()?;
    if runtime.model != model {
        return None;
    }
    let backend = match runtime.backend {
        "cpu" => Backend::Cpu,
        "vulkan" => Backend::Vulkan,
        "cuda" => Backend::Cuda,
        "hip" => Backend::Hip,
        _ => return None,
    };
    Some((runtime.pid, runtime.started, backend))
}

fn numbered_device(value: &str, prefix: &str) -> bool {
    value.strip_prefix(prefix).is_some_and(|number| {
        !number.is_empty() && number.bytes().all(|byte| byte.is_ascii_digit())
    }) && value.len() <= prefix.len() + 5
}

impl Runtime {
    pub(crate) fn current() -> Option<Self> {
        let record = fs::read_to_string(RUNTIME_FILE).ok()?;
        Self::parse(&record).filter(|r| r.alive(Path::new("/proc")))
    }

    // CUDA、HIP 與 Vulkan 的裝置編號不等同 DRM 順序。只對唯一相符的卡報數。
    fn adapter<'a>(&self, report: &'a crate::monitor::gpu_devices::Report)
        -> Option<&'a crate::monitor::gpu_devices::Device>
    {
        if report.limited || report.next_cursor.is_some() || report.adapters.len() != report.total {
            return None;
        }
        let mut devices = report.adapters.iter().filter(|gpu| match self.backend {
            "cuda" => gpu.vendor_id.as_deref() == Some("10de") || gpu.driver.as_deref() == Some("nvidia"),
            "hip" => gpu.vendor_id.as_deref() == Some("1002") || gpu.driver.as_deref() == Some("amdgpu"),
            "vulkan" => true,
            _ => false,
        });
        let only = devices.next()?;
        devices.next().is_none().then_some(only)
    }

    pub(crate) fn add_resources(&self, result: &mut serde_json::Value) -> Result<()> {
        use serde_json::json;
        let report = self.device.as_ref().and_then(|_| crate::monitor::gpu_devices::read(0).ok());
        // 取樣期間若切換引擎，不把舊服務的卸載能力配到新模型。
        anyhow::ensure!(Self::current().as_ref() == Some(self), "推論服務已切換，請重新查詢");
        result["backend"] = json!(self.backend);
        result["device"] = json!(self.device);
        result["configured_model"] = json!(self.model);
        if let Some(gpu) = report.as_ref().and_then(|r| self.adapter(r)) {
            let metrics = &gpu.metrics;
            result["adapter_id"] = json!(gpu.id);
            result["vram_free_source"] = json!(metrics.vram_free_source);
            result["free_mib"] = json!(metrics.vram_free_bytes.map(|n| n >> 20));
            result["total_mib"] = json!(metrics.vram_total_bytes.map(|n| n >> 20));
        }
        Ok(())
    }

    fn parse(record: &str) -> Option<Self> {
        let mut fields = record.strip_suffix('\n')?.split('\t');
        if fields.next()? != "v1" {
            return None;
        }
        let pid = fields.next()?.parse().ok().filter(|pid: &u32| *pid > 0)?;
        let started = fields.next()?.parse().ok()?;
        let backend = fields.next()?;
        let device = fields.next()?;
        let backend = match backend {
            "hip" if numbered_device(device, "HIP") => "hip",
            "cuda" if numbered_device(device, "CUDA") => "cuda",
            "vulkan" if numbered_device(device, "Vulkan") => "vulkan",
            "cpu" if device == "none" => "cpu",
            _ => return None,
        };
        let id = fields.next()?;
        let model = &super::catalog().iter().find(|m| m.id == id)?.alias;
        if fields.next().is_some() {
            return None;
        }
        Some(Self {
            pid,
            started,
            backend,
            device: (backend != "cpu").then(|| device.to_owned()),
            model,
        })
    }

    fn alive(&self, proc: &Path) -> bool {
        process_link(proc, self.pid).is_some_and(|(_, started)| started == self.started)
    }

    fn launch(&self, proc: &Path) -> Option<Launch> {
        let mut args = launch_args(proc, self.pid).unwrap_or_default();
        if args.idle_unload_seconds.is_none()
            && matches!(self.backend, "cuda" | "hip")
            && fs::read_to_string(proc.join(self.pid.to_string()).join("comm"))
                .is_ok_and(|name| name.trim() == "strata-host")
        {
            args.idle_unload_seconds = self.front_timeout(proc);
        }
        (args != Launch::default()).then_some(args)
    }

    // Strata 載入後登記的是引擎 PID。閒置計時仍由 HTTP 前端管理，中間可有一層 run。
    // 只繼承經核對的秒數，不把前端參數當成引擎設定，也不讀取程序環境。
    fn front_timeout(&self, proc: &Path) -> Option<u32> {
        let (mut pid, mut started) = process_link(proc, self.pid)?;
        if started != self.started {
            return None;
        }
        for _ in 0..2 {
            if pid <= 1 {
                break;
            }
            let link @ (parent, ticks) = process_link(proc, pid)?;
            if ticks > started {
                break;
            }
            let args = launch_args(proc, pid);
            if process_link(proc, pid) != Some(link) {
                break;
            }
            if let Some(front) = args.filter(|a| a.strata_front) {
                return front.idle_unload_seconds;
            }
            (pid, started) = (parent, ticks);
        }
        None
    }
}

// /proc/PID/stat 的名稱可含空白與右括號。狀態、父 PID、啟動時間分別是欄位 3、4、22。
fn process_link(proc: &Path, pid: u32) -> Option<(u32, u64)> {
    let stat = fs::read_to_string(proc.join(pid.to_string()).join("stat")).ok()?;
    let mut fields = stat.rsplit_once(") ")?.1.split_whitespace();
    if matches!(fields.next()?, "Z" | "X" | "x") {
        return None;
    }
    Some((fields.next()?.parse().ok()?, fields.nth(17)?.parse().ok()?))
}

fn health() -> Result<bool> {
    let mut http = Http::new(Arc::new(AtomicBool::new(false)))?.loopback()?;
    http.deadline = Some(Instant::now() + Duration::from_millis(700));
    let address = LOCAL_BASE.trim_end_matches("/v1");
    let response = http.send(|client| client.get(format!("{address}/health")))?;
    if response.status() != reqwest::StatusCode::OK {
        return Ok(false);
    }
    let result: serde_json::Value = serde_json::from_reader(response.take(512))?;
    Ok(result["status"] == "ok")
}

fn read_runtime(status_path: &Path, proc: &Path, probe: impl FnOnce() -> bool) -> Status {
    let Ok(record) = fs::read_to_string(status_path) else {
        return Status::default();
    };
    let Some(runtime) = Runtime::parse(&record).filter(|runtime| runtime.alive(proc)) else {
        return Status::default();
    };
    let ready = probe();
    let launch = runtime.launch(proc);
    if !runtime.alive(proc) || fs::read_to_string(status_path).ok().as_deref() != Some(&record) {
        return Status::default();
    }
    Status {
        state: if ready { State::Ready } else { State::Unready },
        backend: Some(runtime.backend),
        device: runtime.device,
        model: Some(runtime.model),
        pid: Some(runtime.pid),
        start_ticks: Some(runtime.started),
        launch,
        external_api: None,
    }
}

pub(crate) fn read() -> Status {
    let mut status = read_runtime(Path::new(RUNTIME_FILE), Path::new("/proc"), || {
        health().unwrap_or(false)
    });
    status.external_api = crate::models::local_ai_api::load::read();
    status
}

// 桌面與壓力查詢只核對程序身分，無須呼叫推論 HTTP 服務。
pub(crate) fn current_launch() -> Option<Launch> {
    read_runtime(Path::new(RUNTIME_FILE), Path::new("/proc"), || false).launch
}

pub(crate) fn strata_front(pid: u32) -> bool {
    launch_args(Path::new("/proc"), pid).is_some_and(|launch| launch.strata_front)
}

fn display_value(n: Option<u32>) -> String {
    n.map_or_else(|| "-".to_owned(), |v| v.to_string())
}

impl Status {
    pub(crate) fn write_ui(&self, mut out: impl Write) -> io::Result<()> {
        let state = match self.state {
            State::Ready => "ready",
            State::Unready => "unready",
            State::Unknown => "unknown",
        };
        writeln!(
            out,
            "local-runtime\t{}\t{}\t{}\t{}",
            state,
            self.backend.unwrap_or("-"),
            self.device.as_deref().unwrap_or("-"),
            self.model.unwrap_or("-")
        )?;
        if let (Some(pid), Some(start_ticks)) = (self.pid, self.start_ticks) {
            writeln!(out, "local-process\t{pid}\t{start_ticks}")?;
        }
        Ok(())
    }
}

// 共用池由桌面帳號查詢，獨立服務沿用目前權限。只有新版桌面才要求額外取樣。
fn pool_ui() -> Option<String> {
    let resources = std::env::var_os("AGENTICOS_BUDGET_RESOURCES").as_deref() == Some(std::ffi::OsStr::new("1"));
    let data = if Path::new("/run/agenticos-local-ai/render.sock").try_exists().ok()? {
        let (mut cmd, _) = crate::desktop::desktop_account::command().ok()?;
        cmd.args(["--local-ai-pool", "status"]);
        let deadline = Instant::now() + Duration::from_secs(3);
        let (status, bytes) = crate::process::bounded_output(&mut cmd, &[], None, 8192, Some(deadline)).ok()?;
        if !status.success() {
            return None;
        }
        serde_json::from_slice(&bytes).ok()?
    } else if resources {
        crate::session::images::standalone_control("status").ok()?
    } else {
        return None;
    };
    let capacity = std::env::var_os("AGENTICOS_BUDGET_CAPACITY").as_deref() == Some(std::ffi::OsStr::new("1"));
    pool_lines(&data, capacity, resources)
}

fn pool_lines(data: &serde_json::Value, capacity: bool, resources: bool) -> Option<String> {
    let busy = data["busy"].as_bool();
    if !resources && busy? {
        return Some("P busy".to_owned());
    }
    let number = |key: &str| data[key].as_u64().and_then(|n| u32::try_from(n).ok());
    let free = number("free_mib");
    let names: Vec<_> = ["text", "image"].into_iter()
        .filter_map(|key| data[key].as_str())
        .filter(|name| !name.is_empty() && name.len() <= 96 && name.bytes().all(|b| b.is_ascii_alphanumeric() || b"-._".contains(&b)))
        .collect();
    let models = if names.is_empty() { "-".to_owned() } else { names.join(" + ") };
    let amount = match (free, number("total_mib")) {
        (Some(f), Some(t)) if (capacity || resources) && t > 0 && f <= t => format!("{f}/{t}"),
        _ => display_value(free),
    };
    let mut line = format!("P {amount} {models}");
    if resources {
        let idle = number("idle_unload_seconds").filter(|n| *n > 0);
        let controller = match data["controller"].as_str() {
            Some("strata") => "strata",
            Some("modelpool") => "modelpool",
            _ if data["device"].is_string() || idle.is_some() => "-",
            _ => return None,
        };
        let device = data["device"].as_str().filter(|d|
            ["CUDA", "HIP", "Vulkan"].iter().any(|prefix| numbered_device(d, prefix))
        ).unwrap_or("-");
        let estimate = u8::from(data["vram_free_source"] == "estimated" && free.is_some());
        let state = match busy { Some(true) => "busy", Some(false) => "idle", None => "-" };
        line.push_str(&format!("\nR {controller} {device} {} {state} {estimate}", display_value(idle)));
    }
    Some(line)
}

pub(crate) fn cli(options: &[String]) -> Result<()> {
    const USAGE: &str = "用法  agenticos --local-ai-status [--json | --help]";
    match options {
        [flag] if flag == "--help" => println!("{USAGE}"),
        [flag, rest @ ..] if flag == "--budget-ui" && (rest.is_empty() || rest == ["--image"]) => {
            let budget = crate::monitor::inference_budget();
            let launch = current_launch().unwrap_or_default();
            println!(
                "{} {} {} {} {}",
                budget.cache_ram_mib,
                budget.threads.unwrap_or(0),
                display_value(launch.cache_ram_mib),
                display_value(launch.threads),
                display_value(launch.threads_batch)
            );
            // 舊版桌面只接受五個欄位與選用的模型池資料。
            if !rest.is_empty() {
                println!("I {} {}", budget.image_offload_state, budget.image_offload_limit_mib);
            }
            if let Some(state) = pool_ui() {
                println!("{state}");
            }
        }
        [flag] if flag == "--json" => {
            #[derive(Serialize)]
            struct Report {
                #[serde(flatten)]
                status: Status,
                inference: crate::monitor::dispatch::InferenceBudget,
            }
            let report = Report { status: read(), inference: crate::monitor::inference_budget() };
            serde_json::to_writer(io::stdout().lock(), &report)?;
            println!();
        }
        [] => {
            let status = read();
            let state = match status.state {
                State::Ready => "推論服務就緒",
                State::Unready => "推論服務暫未就緒",
                State::Unknown => "無法確認本地 AI 後端",
            };
            println!("{state}");
            let budget = crate::monitor::inference_budget();
            let limit = match budget.image_offload_state {
                "pressure" => "記憶體壓力過高".to_owned(),
                "reserve" => "扣除運算預留後無餘額".to_owned(),
                "available" => format!("{} MiB", budget.image_offload_limit_mib),
                _ => "無法取得可用容量".to_owned(),
            };
            println!("主記憶體可承接的圖片權重上限\t{limit}");
            if let Some(model) = status.model {
                println!("模型\t{model}");
                println!("後端\t{}", status.device.as_deref().unwrap_or("CPU"));
            }
            if let Some(pid) = status.pid {
                println!("程序 PID\t{pid}");
            }
            if let Some(api) = status.external_api {
                println!(
                    "對外 API\t{}　完成 {}　失敗 {}　取消 {}　忙碌拒絕 {}",
                    if api.busy { "使用中" } else { "閒置" },
                    api.completed,
                    api.failed,
                    api.cancelled,
                    api.busy_rejections
                );
                if let Some(ms) = api.last_duration_ms {
                    println!(
                        "上次對外請求\t{ms} ms　HTTP {}",
                        api.last_http_status
                            .map_or_else(|| "—".into(), |s| s.to_string())
                    );
                }
            }
            if let Some(launch) = status.launch {
                println!(
                    "啟動參數（生成執行緒 / 批次執行緒 / 快取 MiB）\t{} / {} / {}",
                    display_value(launch.threads),
                    display_value(launch.threads_batch),
                    display_value(launch.cache_ram_mib)
                );
            }
        }
        _ => bail!("{USAGE}"),
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn inference_adapter_requires_one_unambiguous_gpu() {
        use crate::monitor::gpu_devices::{Device, Report};
        let device = |vendor: &str| Device {
            id: vendor.into(), vendor_id: Some(vendor.into()), driver: None,
            name: String::new(), pci_address: None, device_id: None, nodes: vec![],
            runtime_status: None, source: "test", metrics: Default::default(),
        };
        let mut cards = Report {
            adapters: vec![device("1002"), device("10de")],
            total: 2, limited: false, next_cursor: None,
        };
        let mut runtime = Runtime::parse("v1\t411\t777\tcuda\tCUDA0\tqwen4-35b-a3b\n").unwrap();
        assert_eq!(runtime.adapter(&cards).unwrap().id, "10de");
        cards.limited = true;
        assert!(runtime.adapter(&cards).is_none());
        cards.limited = false;
        cards.next_cursor = Some(2);
        assert!(runtime.adapter(&cards).is_none());
        cards.next_cursor = None;
        cards.adapters[0] = device("10de");
        assert!(runtime.adapter(&cards).is_none());
        cards.adapters[0] = device("1002");
        runtime.backend = "hip";
        assert_eq!(runtime.adapter(&cards).unwrap().id, "1002");
        runtime.backend = "vulkan";
        assert!(runtime.adapter(&cards).is_none());
        cards.adapters.pop();
        cards.total = 1;
        assert_eq!(runtime.adapter(&cards).unwrap().id, "1002");
        runtime.backend = "cpu";
        assert!(runtime.adapter(&cards).is_none());
    }

    #[test]
    fn inference_resource_rows_keep_unknown_and_busy_distinct() {
        let mut data = serde_json::json!({"available":false, "device":"Vulkan0",
            "free_mib":4096, "total_mib":49152, "vram_free_source":"estimated", "idle_unload_seconds":180});
        assert!(pool_lines(&data, true, false).is_none());
        assert_eq!(pool_lines(&data, true, true).unwrap(), "P 4096/49152 -\nR - Vulkan0 180 - 1");
        data["busy"] = true.into();
        data["controller"] = "strata".into();
        data["device"] = "CUDA0\nP busy".into();
        assert_eq!(pool_lines(&data, true, false).unwrap(), "P busy");
        assert_eq!(pool_lines(&data, true, true).unwrap(), "P 4096/49152 -\nR strata - 180 busy 1");
    }

    #[test]
    fn inference_inherits_only_verified_strata_timeout() {
        let tmp = tempfile::tempdir().unwrap();
        let proc = tmp.path();
        let process = |pid, parent, started, name: &str, args: &[u8]| {
            let dir = proc.join(format!("{pid}"));
            fs::create_dir_all(&dir).unwrap();
            fs::write(dir.join("stat"), format!("{pid} ({name}) S {parent} {}{started} 0", "0 ".repeat(17))).unwrap();
            fs::write(dir.join("comm"), name).unwrap();
            fs::write(dir.join("cmdline"), args).unwrap();
        };
        let worker = Runtime::parse("v1\t33\t888\tcuda\tCUDA0\tqwen4-35b-a3b\n").unwrap();
        process(33, 22, 888, "strata-host", b"engine\0--threads\x003\0");
        process(22, 11, 888, "run", b"run\0--serve\0");
        let front = b"python\0/opt/strata_http.py\0--engine\0strata\0--threads\x009\0--idle-unload\x00123\0";
        process(11, 1, 123, "loader", front);
        let args = worker.launch(proc).unwrap();
        assert_eq!(args.idle_unload_seconds, Some(123));
        assert_eq!(args.threads, Some(3));
        assert!(!args.strata_front);
        process(11, 1, 889, "loader", front);
        assert_eq!(worker.launch(proc).unwrap().idle_unload_seconds, None);
        process(11, 1, 123, "other", b"other\0--idle-unload\x0060\0");
        assert_eq!(worker.launch(proc).unwrap().idle_unload_seconds, None);
        process(22, 1, 123, "loader", front);
        process(33, 22, 888, "strata-host", b"engine\0--idle-unload\x000\0");
        assert_eq!(worker.launch(proc).unwrap().idle_unload_seconds, Some(0));
        process(33, 22, 888, "other", b"other\0");
        assert!(worker.launch(proc).is_none());
    }

    #[test]
    fn runtime_handles_fallback_and_rejects_stale_pids() {
        let temp = tempfile::tempdir().unwrap();
        let path = temp.path();
        let record = path.join("runtime");
        let pid = path.join("411");
        fs::create_dir(&pid).unwrap();
        let stat = pid.join("stat");
        fs::write(
            &stat,
            format!("411 (llama ) worker) S {}777 0", "0 ".repeat(18)),
        )
        .unwrap();
        fs::write(&record, "v1\t411\t777\tcuda\tCUDA0\tqwen4-35b-a3b\n").unwrap();
        let cmdline = pid.join("cmdline");
        fs::write(&cmdline,b"loader\0--library-path\0/private/lib\0llama-server\0--threads\x003\0--threads-batch\x002\0--cache-ram\x000\0--api-key-file\0/private/api-key\0").unwrap();
        let cuda = read_runtime(&record, path, || true);
        assert_eq!(cuda.device.as_deref(), Some("CUDA0"));
        assert_eq!(cuda.pid, Some(411));
        let json = serde_json::to_value(&cuda).unwrap();
        assert_eq!(
            json["launch"],
            serde_json::json!({"threads":3,"threads_batch":2,"cache_ram_mib":0})
        );
        assert!(!json.to_string().contains("private"));
        assert_eq!(cuda.start_ticks, Some(777));
        assert!(cuda.state == State::Ready);
        let mut output = Vec::new();
        cuda.write_ui(&mut output).unwrap();
        assert!(output.ends_with(b"\nlocal-process\t411\t777\n"));
        let fallback = "v1\t411\t777\tcpu\tnone\tqwen4-35b-a3b\n";
        let raced = read_runtime(&record, path, || {
            fs::write(&record, fallback).unwrap();
            true
        });
        assert!(raced.state == State::Unknown);
        assert!(raced.launch.is_none());
        for bad in [
            "x\0--idle-unload\x00180\0--sleep-idle-seconds\x0030\0",
            "x\0--sleep-idle-seconds\0-1\0",
            "x\0--threads\x001\0--threads\x002\0",
            "x\0--cache-ram\x00123",
            "x\0--threads\0bad\0",
            "x\0--threads\x000\0",
        ] {
            fs::write(&cmdline, bad).unwrap();
            assert!(launch_args(path, 411).is_none());
        }
        fs::write(&cmdline, b"loader\0/private/strata_http.py\0--engine\0strata\0--idle-unload\x00180\0").unwrap();
        let front = launch_args(path, 411).unwrap();
        assert!(front.strata_front);
        assert_eq!(front.idle_unload_seconds, Some(180));
        assert!(!serde_json::to_string(&front).unwrap().contains("strata"));
        fs::write(&cmdline, b"llama-server\0--cache-ram\x00128\0--sleep-idle-seconds\x0045\0").unwrap();
        let cpu = read_runtime(&record, path, || false);
        assert_eq!(cpu.launch.unwrap().idle_unload_seconds, Some(45));
        assert_eq!(cpu.backend, Some("cpu"));
        assert!(cpu.state == State::Unready);
        fs::write(&stat, format!("411 (reused) S {}778 0", "0 ".repeat(18))).unwrap();
        let stale = read_runtime(&record, path, || panic!("PID 已重新分配"));
        assert!(stale.state == State::Unknown);
        assert_eq!(stale.pid, None);
        assert!(stale.launch.is_none());
        assert_eq!(stale.start_ticks, None);
        output.clear();
        stale.write_ui(&mut output).unwrap();
        assert_eq!(output, b"local-runtime\tunknown\t-\t-\t-\n");
        assert!(Runtime::parse("v1\t411\t777\tcuda\tVulkan0\tqwen4-35b-a3b\n").is_none());
        assert!(Runtime::parse("v1\t411\t777\tcpu\tnone\tunknown\n").is_none());
    }
}
