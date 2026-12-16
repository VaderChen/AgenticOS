//! 讀取服務實際啟動的後端，並以不喚醒模型的健康端點檢查服務。
use super::performance::Backend;
use crate::{http::Http, provider::LOCAL_BASE};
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
    external_api: Option<crate::local_ai_api::load::Load>,
}

#[derive(Default, Serialize, Debug, PartialEq)]
pub(crate) struct Launch {
    threads: Option<u32>,
    threads_batch: Option<u32>,
    cache_ram_mib: Option<u32>,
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
    let mut args = bytes[..bytes.len() - 1].split(|b| *b == 0).skip(1);
    let mut launch = Launch::default();
    while let Some(flag) = args.next() {
        let (slot, allow_zero) = match flag {
            b"--threads" => (&mut launch.threads, false),
            b"--threads-batch" => (&mut launch.threads_batch, false),
            b"--cache-ram" => (&mut launch.cache_ram_mib, true),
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
    (launch != Launch::default()).then_some(launch)
}

struct Runtime {
    pid: u32,
    started: u64,
    backend: &'static str,
    device: Option<String>,
    model: &'static str,
}

const RUNTIME_FILE: &str = "/run/agenticos-local-ai/runtime";

pub(crate) fn backend_identity(model: &str) -> Option<(u32, u64, Backend)> {
    let record = fs::read_to_string(RUNTIME_FILE).ok()?;
    let runtime = Runtime::parse(&record)?;
    if runtime.model != model || !runtime.alive(Path::new("/proc")) {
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
        let Ok(stat) = fs::read_to_string(proc.join(self.pid.to_string()).join("stat")) else {
            return false;
        };
        let Some((_, fields)) = stat.rsplit_once(") ") else {
            return false;
        };
        let mut fields = fields.split_whitespace();
        if matches!(fields.next(), None | Some("Z" | "X" | "x")) {
            return false;
        }
        // state 是欄位 3，啟動時間是欄位 22。
        fields.nth(18).and_then(|field| field.parse().ok()) == Some(self.started)
    }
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
    let launch = launch_args(proc, runtime.pid);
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
    status.external_api = crate::local_ai_api::load::read();
    status
}

// 桌面與壓力查詢只核對程序身分，無須呼叫推論 HTTP 服務。
pub(crate) fn current_launch() -> Option<Launch> {
    read_runtime(Path::new(RUNTIME_FILE), Path::new("/proc"), || false).launch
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

// 模型池為可選服務。舊版本或沒有 CUDA 的站台繼續只報告原來的啟動參數。
fn pool_ui() -> Option<String> {
    if !Path::new("/run/agenticos-local-ai/render.sock").exists() {
        return None;
    }
    let (mut cmd, _) = crate::desktop_account::command().ok()?;
    cmd.args(["--local-ai-pool", "status"]);
    let deadline = Instant::now() + Duration::from_secs(3);
    let (status, bytes) = crate::process::bounded_output(&mut cmd, &[], None, 8192, Some(deadline)).ok()?;
    if !status.success() {
        return None;
    }
    let data: serde_json::Value = serde_json::from_slice(&bytes).ok()?;
    if data["busy"].as_bool()? {
        return Some("P busy".to_owned());
    }
    let free = data["free_mib"].as_u64().and_then(|n| u32::try_from(n).ok());
    let names: Vec<_> = ["text", "image"].into_iter()
        .filter_map(|key| data[key].as_str())
        .filter(|name| !name.is_empty() && name.len() <= 96 && name.bytes().all(|b| b.is_ascii_alphanumeric() || b"-._".contains(&b)))
        .collect();
    let models = if names.is_empty() { "-".to_owned() } else { names.join(" + ") };
    // 舊桌面只接受單一數值。由新版桌面主動要求容量欄位。
    if std::env::var_os("AGENTICOS_BUDGET_CAPACITY").as_deref() == Some(std::ffi::OsStr::new("1")) {
        let total = data["total_mib"].as_u64().and_then(|n| u32::try_from(n).ok());
        if let (Some(free), Some(total)) = (free, total) {
            if total > 0 && free <= total {
                return Some(format!("P {free}/{total} {models}"));
            }
        }
    }
    Some(format!("P {} {models}", display_value(free)))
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
            "x\0--threads\x001\0--threads\x002\0",
            "x\0--cache-ram\x00123",
            "x\0--threads\0bad\0",
            "x\0--threads\x000\0",
        ] {
            fs::write(&cmdline, bad).unwrap();
            assert!(launch_args(path, 411).is_none());
        }
        fs::write(&cmdline, b"llama-server\0--cache-ram\x00128\0").unwrap();
        let cpu = read_runtime(&record, path, || false);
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
