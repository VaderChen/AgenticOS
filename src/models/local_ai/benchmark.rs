//! 以固定工作負載量測本機 Responses 服務。
use super::{
    performance::{Backend, Inference},
    status::backend_identity,
};
use crate::{
    http::Http,
    models::provider::{LOCAL_BASE, Provider, load_local},
    models::responses::{check_status, read_stream_with_limit},
};
use anyhow::{Context, Result, bail, ensure};
use serde_json::{Value, json};
use std::{
    io::{self, Read},
    sync::{Arc, atomic::AtomicBool},
    time::{Duration, Instant},
};

const USAGE: &str = "用法  agenticos --local-ai-benchmark [--runs 1–5] [--json]";
const WORKLOAD: &str = "short-story-v1";
const OUTPUT_TOKENS: u32 = 64;
const PROMPT: &str = "Tell a story about two hikers finding shelter during a storm. Start with the story and write at least one hundred words.";

fn elapsed_ms(started: Instant) -> u64 {
    u64::try_from(started.elapsed().as_millis()).unwrap_or(u64::MAX)
}

fn sample(
    client: &Http,
    provider: &Provider,
    body: &Value,
    runtime: (u32, u64, Backend),
) -> Result<Value> {
    ensure!(
        backend_identity(&provider.model) == Some(runtime),
        "本地推論程序已變更，請重新量測"
    );
    let started = Instant::now();
    let response = client.send(|client| {
        client
            .post(format!("{LOCAL_BASE}/responses"))
            .bearer_auth(&provider.key)
            .header("Accept", "text/event-stream")
            .timeout(Duration::from_secs(120))
            .json(body)
    })?;
    check_status(&response)?;
    ensure!(response.is_event_stream(), "本地模型未提供 Responses 串流");
    let mut first_text = None;
    let (_, _, timing) = read_stream_with_limit(
        response.take(1 << 20),
        &mut |part| {
            if !part.trim().is_empty() {
                first_text.get_or_insert_with(|| elapsed_ms(started));
            }
            Ok(())
        },
        true,
    )?;
    let total_ms = elapsed_ms(started);
    ensure!(
        backend_identity(&provider.model) == Some(runtime),
        "量測期間本地推論程序已變更"
    );
    ensure!(first_text.is_some(), "量測期間未收到可見文字");
    let timing = timing.context("本地模型未回報階段計時")?;
    let mut report = Inference::new(&provider.model, Some(runtime.2), first_text, timing)
        .context("本地模型名稱格式不符")?
        .report();
    ensure!(
        report["generation_tokens_per_second"].is_number(),
        "本地模型未回報有效的文字生成速度"
    );
    report["elapsed_ms"] = json!(total_ms);
    Ok(report)
}

pub(crate) fn cli(options: &[String]) -> Result<()> {
    if options == ["--help"] {
        println!("{USAGE}");
        return Ok(());
    }
    let mut json_output = false;
    let mut count = None;
    let mut options = options.iter().map(String::as_str);
    while let Some(option) = options.next() {
        match option {
            "--json" if !json_output => json_output = true,
            "--runs" if count.is_none() => {
                count = options.next().and_then(|value| value.parse::<u8>().ok());
                ensure!(matches!(count, Some(1..=5)), "{USAGE}");
            }
            _ => bail!("{USAGE}"),
        }
    }

    let count = count.unwrap_or(2);
    let provider = load_local()?;
    let runtime = backend_identity(&provider.model).context("無法核對正在運作的本地模型")?;
    let client = Http::new(Arc::new(AtomicBool::new(false)))?.loopback()?;
    let mut body = json!({
        "model": provider.model,
        "input": PROMPT,
        "stream": true,
        "store": false,
        "temperature": 0,
        "max_output_tokens": OUTPUT_TOKENS,
    });
    body.as_object_mut()
        .expect("測試請求為 JSON 物件")
        .extend(super::direct_answer_fields(&provider.model));
    // 測速固定量測可見輸出，同步設定 Responses 與模型模板的推理開關。
    if let Some(native) = super::profile(&provider.model).and_then(|p| p.efforts.get("none").cloned()) {
        body["reasoning"] = json!({"effort":"none"});
        body["chat_template_kwargs"]["reasoning_effort"] = json!(native);
    }
    let mut samples = Vec::with_capacity(usize::from(count));
    for run in 1..=count {
        if !json_output {
            eprintln!("量測本地模型 {run}/{count}");
        }
        let report = sample(&client, &provider, &body, runtime)
            .with_context(|| format!("第 {run} 次量測失敗"))?;
        samples.push(report);
    }

    let summary = crate::data::inference_report::summarize(&samples)?;
    if json_output {
        serde_json::to_writer(
            io::stdout().lock(),
            &json!({
                "workload": WORKLOAD,
                "max_output_tokens": OUTPUT_TOKENS,
                "pid": runtime.0,
                "start_ticks": runtime.1,
                "samples": samples,
                "summary": summary,
            }),
        )?;
        println!();
    } else {
        let backend = samples[0]["backend"].as_str().unwrap_or("—");
        println!(
            "{} · {backend} · PID {} · {WORKLOAD}",
            provider.model, runtime.0
        );
        println!(
            "次數\t首段文字 (ms)\t總耗時 (ms)\t提示處理 (token/s)\t文字生成 (token/s)\t快取 token"
        );
        for (index, sample) in samples.iter().enumerate() {
            let integer = |key: &str| {
                sample[key]
                    .as_u64()
                    .map_or_else(|| "—".into(), |n| n.to_string())
            };
            let rate = |key: &str| {
                sample[key]
                    .as_f64()
                    .map_or_else(|| "—".into(), |n| format!("{n:.1}"))
            };
            println!(
                "{}\t{}\t{}\t{}\t{}\t{}",
                index + 1,
                integer("first_text_ms"),
                integer("elapsed_ms"),
                rate("prompt_tokens_per_second"),
                rate("generation_tokens_per_second"),
                integer("cached_tokens"),
            );
        }
        println!("首段文字 P50 {} ms，P95 {} ms，整體生成速度 {:.1} token/s",
                 summary["first_text_ms"]["p50"], summary["first_text_ms"]["p95"],
                 summary["generation_tokens_per_second"].as_f64().unwrap_or_default());
    }
    Ok(())
}

// 僅執行自身的固定短文工作負載。服務帳號在子程序內讀取設定，通道只回傳量測。
pub(crate) fn measure(runs: &str, stop: Option<&AtomicBool>, until: Option<Instant>) -> Result<Value> {
    ensure!(matches!(runs, "1" | "2" | "3" | "4" | "5"), "請指定 1 至 5 次");
    let mut command = std::process::Command::new(std::env::current_exe()?);
    command.env_clear().args(["--local-ai-benchmark", "--runs", runs, "--json"]);
    let (status, bytes) = crate::process::bounded_output(&mut command, &[], stop, 8192, until)?;
    ensure!(status.success(), "量測失敗，請確認本地模型已就緒且支援計時");
    let data: Value = serde_json::from_slice(&bytes)?;
    Ok(json!({"samples":data["samples"], "summary":data["summary"], "workload":data["workload"]}))
}
