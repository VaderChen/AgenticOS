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
    }
}

pub(crate) fn read() -> Status {
    read_runtime(Path::new(RUNTIME_FILE), Path::new("/proc"), || {
        health().unwrap_or(false)
    })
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

pub(crate) fn cli(options: &[String]) -> Result<()> {
    const USAGE: &str = "用法  agenticos --local-ai-status [--json | --help]";
    match options {
        [flag] if flag == "--help" => println!("{USAGE}"),
        [flag] if flag == "--json" => {
            serde_json::to_writer(io::stdout().lock(), &read())?;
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
            if let Some(model) = status.model {
                println!("模型\t{model}");
                println!("後端\t{}", status.device.as_deref().unwrap_or("CPU"));
            }
            if let Some(pid) = status.pid {
                println!("程序 PID\t{pid}");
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
        let cuda = read_runtime(&record, path, || true);
        assert_eq!(cuda.device.as_deref(), Some("CUDA0"));
        assert_eq!(cuda.pid, Some(411));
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
        let cpu = read_runtime(&record, path, || false);
        assert_eq!(cpu.backend, Some("cpu"));
        assert!(cpu.state == State::Unready);
        fs::write(&stat, format!("411 (reused) S {}778 0", "0 ".repeat(18))).unwrap();
        let stale = read_runtime(&record, path, || panic!("PID 已重新分配"));
        assert!(stale.state == State::Unknown);
        assert_eq!(stale.pid, None);
        assert_eq!(stale.start_ticks, None);
        output.clear();
        stale.write_ui(&mut output).unwrap();
        assert_eq!(output, b"local-runtime\tunknown\t-\t-\t-\n");
        assert!(Runtime::parse("v1\t411\t777\tcuda\tVulkan0\tqwen4-35b-a3b\n").is_none());
        assert!(Runtime::parse("v1\t411\t777\tcpu\tnone\tunknown\n").is_none());
    }
}
