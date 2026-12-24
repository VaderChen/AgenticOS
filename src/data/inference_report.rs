//! 本地推論量測摘要。僅處理計時與數量，不輸出提示、生成內容或程序識別碼。
use anyhow::{Context, Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::io::{self, Read};

pub(crate) const ID: &str = "development.inference-report";
pub(crate) const HELP: &str = r#"推論效能報表。request 是 --local-ai-benchmark --json 的 JSON 字串，或 {"samples":[{"model":"demo","backend":"cuda","first_text_ms":130,"elapsed_ms":980,"generated_tokens":30,"generation_ms":800}]}。1 至 128 筆同模型與後端樣本。回報首段文字與總耗時 P50/P95、生成速度、端到端速度與總量，不執行推論。可在同一物件加 baseline 傳入另一份含 samples 的基準測速結果。兩組可用不同後端，模型、workload、max_output_tokens 須相同。comparison 包含基準摘要及各指標的 delta（本次減基準）、change_pct（相對變化百分比，基準為零時為 null）。workload_verified 為 false 表示需自行確認負載。選填 limits 物件，以 max_first_text_p95_ms、max_elapsed_p95_ms、min_generation_tps、min_end_to_end_tps、min_runs 核對本次數值。相對門檻 max_first_text_p95_rise_pct、max_elapsed_p95_rise_pct、max_generation_drop_pct、max_end_to_end_drop_pct 以百分比限制延遲增加或速度下降，改善為負值。須有 baseline 及已核對的 workload、max_output_tokens。回傳 checks.passed 和 checks.metrics，無法計算的指定指標視為未達標。"#;
const LIMIT: usize = 65536;

#[derive(Deserialize)]
struct Sample {
    model: String,
    backend: String,
    first_text_ms: u32,
    elapsed_ms: u32,
    generated_tokens: u32,
    generation_ms: f64,
}

fn label(s: &str) -> bool {
    !s.is_empty()
        && s.len() <= 128
        && s.bytes()
            .all(|b| b.is_ascii_alphanumeric() || b"._:/-".contains(&b))
}

#[derive(serde::Serialize)]
struct Latency {
    p50: u32,
    p95: u32,
    max: u32,
}

#[derive(serde::Serialize)]
struct Summary {
    model: String,
    backend: String,
    runs: usize,
    first_text_ms: Latency,
    elapsed_ms: Latency,
    generated_tokens: u64,
    generation_ms: f64,
    generation_tokens_per_second: f64,
    end_to_end_tokens_per_second: Option<f64>,
}

fn latency(mut values: Vec<u32>) -> Latency {
    values.sort_unstable();
    let n = values.len();
    Latency {
        p50: values[(n - 1) / 2],
        p95: values[(95 * n - 1) / 100],
        max: values[n - 1],
    }
}

fn summary(samples: &[Value]) -> Result<Summary> {
    ensure!((1..=128).contains(&samples.len()), "請提供 1 至 128 筆量測");
    let mut identity = None;
    let mut first = Vec::with_capacity(samples.len());
    let mut elapsed = Vec::with_capacity(samples.len());
    let mut tokens = 0u64;
    let mut ms = 0.0;
    for (i, value) in samples.iter().enumerate() {
        let s = Sample::deserialize(value)
            .with_context(|| format!("第 {} 筆欄位不完整或格式錯誤", i + 1))?;
        ensure!(
            label(&s.model) && label(&s.backend),
            "第 {} 筆模型或後端名稱無效",
            i + 1
        );
        ensure!(
            s.first_text_ms <= s.elapsed_ms
                && s.generated_tokens > 0
                && s.generation_ms > 0.0
                && s.generation_ms <= u32::MAX as f64
                && f64::from(s.generated_tokens) * 1000.0 / s.generation_ms < 1e9,
            "第 {} 筆計時或生成量無效",
            i + 1
        );
        let key = (s.model, s.backend);
        ensure!(
            identity.as_ref().is_none_or(|previous| previous == &key),
            "請分開分析不同模型或後端"
        );
        identity = Some(key);
        first.push(s.first_text_ms);
        elapsed.push(s.elapsed_ms);
        tokens += u64::from(s.generated_tokens);
        ms += s.generation_ms;
    }
    let (model, backend) = identity.context("缺少量測")?;
    let wall_ms: u64 = elapsed.iter().map(|&v| u64::from(v)).sum();
    Ok(Summary {
        model,
        backend,
        runs: samples.len(),
        first_text_ms: latency(first),
        elapsed_ms: latency(elapsed),
        generated_tokens: tokens,
        generation_ms: ms,
        generation_tokens_per_second: tokens as f64 * 1000.0 / ms,
        end_to_end_tokens_per_second: (wall_ms > 0)
            .then(|| tokens as f64 * 1000.0 / wall_ms as f64),
    })
}

pub(crate) fn summarize(samples: &[Value]) -> Result<Value> {
    Ok(serde_json::to_value(summary(samples)?)?)
}

fn change(current: f64, base: f64) -> Value {
    let delta = current - base;
    json!({"delta":delta,"change_pct":(base!=0.0).then(||delta*100.0/base)})
}

fn latency_change(current: &Latency, base: &Latency) -> Value {
    json!({"p50":change(current.p50.into(),base.p50.into()),
           "p95":change(current.p95.into(),base.p95.into())})
}

fn report(data: &Value) -> Result<Summary> {
    summary(data["samples"].as_array().context("請提供 samples 陣列")?)
}

// 以未四捨五入的本次量測核對。未要求的指標不影響結果，缺少讀值不能視為零。
fn check_limits(limits: &Value, current: &Summary, comparison: &Value) -> Result<Value> {
    let regression = |change: &Value, direction: f64| {
        if comparison["workload_verified"] != true {
            return None;
        }
        change["change_pct"].as_f64().map(|v| v * direction)
    };
    let entries = limits
        .as_object()
        .filter(|m| !m.is_empty())
        .context("limits 須為非空物件")?;
    let mut metrics = serde_json::Map::new();
    let mut passed = true;
    for (key, value) in entries {
        let (actual, maximum) = match key.as_str() {
            "max_first_text_p95_ms" => (Some(current.first_text_ms.p95 as f64), true),
            "max_elapsed_p95_ms" => (Some(current.elapsed_ms.p95 as f64), true),
            "min_generation_tps" => (Some(current.generation_tokens_per_second), false),
            "min_end_to_end_tps" => (current.end_to_end_tokens_per_second, false),
            "max_first_text_p95_rise_pct" => {
                (regression(&comparison["first_text_ms"]["p95"], 1.0), true)
            }
            "max_elapsed_p95_rise_pct" => (regression(&comparison["elapsed_ms"]["p95"], 1.0), true),
            "max_generation_drop_pct" => (
                regression(&comparison["generation_tokens_per_second"], -1.0),
                true,
            ),
            "max_end_to_end_drop_pct" => (
                regression(&comparison["end_to_end_tokens_per_second"], -1.0),
                true,
            ),
            "min_runs" => (Some(current.runs as f64), false),
            _ => anyhow::bail!("未知的推論效能門檻"),
        };
        let limit = value
            .as_f64()
            .filter(|v| (0.0..=u32::MAX as f64).contains(v))
            .context("效能門檻須為非負數且不超過 4294967295")?;
        if key == "min_runs" {
            ensure!(
                limit.fract() == 0.0 && (1.0..=128.0).contains(&limit),
                "min_runs 須為 1 至 128 的整數"
            );
        }
        let ok = actual.is_some_and(|v| if maximum { v <= limit } else { v >= limit });
        passed &= ok;
        metrics.insert(
            key.clone(),
            json!({"actual":actual,"limit":value,"passed":ok}),
        );
    }
    Ok(json!({"passed":passed,"metrics":metrics}))
}

pub(crate) fn calculate(input: &str) -> Result<Value> {
    ensure!(input.len() <= LIMIT, "輸入超過 64 KiB");
    let data: Value = serde_json::from_str(input)?;
    let current = report(&data)?;
    let mut result = serde_json::to_value(&current)?;
    if let Some(base) = data.get("baseline") {
        let previous = report(base).context("基準資料無效")?;
        ensure!(current.model == previous.model, "請比較相同模型");
        // 只比較兩組宣告的條件。缺少工作負載資訊時保留數值，另行標示。
        ensure!(
            data.get("workload") == base.get("workload")
                && data.get("max_output_tokens") == base.get("max_output_tokens")
                && data
                    .get("workload")
                    .is_none_or(|v| v.as_str().is_some_and(label))
                && data
                    .get("max_output_tokens")
                    .is_none_or(|v| matches!(v.as_u64(), Some(1..=4294967295))),
            "請核對兩組工作負載及輸出上限"
        );
        result["comparison"] = json!({
            "workload_verified":data.get("workload").is_some() && data.get("max_output_tokens").is_some(),
            "first_text_ms":latency_change(&current.first_text_ms,&previous.first_text_ms),
            "elapsed_ms":latency_change(&current.elapsed_ms,&previous.elapsed_ms),
            "generation_tokens_per_second":change(current.generation_tokens_per_second, previous.generation_tokens_per_second),
            "end_to_end_tokens_per_second":current.end_to_end_tokens_per_second.zip(previous.end_to_end_tokens_per_second).map(|(a,b)|change(a,b)),
            "baseline":previous
        });
    }
    if let Some(limits) = data.get("limits") {
        result["checks"] = check_limits(limits, &current, &result["comparison"])?;
    }
    Ok(result)
}
pub fn cli(args: &[String]) -> Result<()> {
    let (args, strict) = match args {
        [flag, rest @ ..] if flag == "--fail-on-limit" => (rest, true),
        [rest @ .., flag] if flag == "--fail-on-limit" => (rest, true),
        _ => (args, false),
    };
    ensure!(args.len() <= 1, "請提供一份 JSON");
    let mut input = String::new();
    match args.first().map(String::as_str) {
        Some("-h" | "--help") => {
            println!(
                "agenticos --inference-report [JSON|-] [--fail-on-limit]\n指定 --fail-on-limit 時須提供 limits，未達標會先輸出報表再以非零狀態結束。\n{HELP}"
            );
            return Ok(());
        }
        Some("-") | None => {
            io::stdin()
                .take(LIMIT as u64 + 1)
                .read_to_string(&mut input)?;
        }
        Some(text) => input.push_str(text),
    }
    let report = calculate(&input)?;
    ensure!(
        !strict || report.get("checks").is_some(),
        "--fail-on-limit 須搭配 limits"
    );
    println!("{report}");
    ensure!(
        !strict || report["checks"]["passed"] == true,
        "推論效能未達門檻"
    );
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    fn sample(n: u32) -> Value {
        json!({"model":"org/model:7b","backend":"cuda","first_text_ms":n,"elapsed_ms":500+n,"generated_tokens":10,"generation_ms":n*10,"prompt":"private"})
    }
    #[test]
    fn ordered_latency_and_weighted_speed() {
        let data: Vec<_> = (1..=20).rev().map(sample).collect();
        let r = summarize(&data).unwrap();
        assert_eq!(r["first_text_ms"], json!({"p50":10,"p95":19,"max":20}));
        assert_eq!(r["generation_tokens_per_second"], 200000. / 2100.);
        assert!(!r.to_string().contains("private"));
    }
    #[test]
    fn reject_invalid_or_mixed() {
        for (key, val) in [
            ("model", json!("other")),
            ("backend", json!("cpu")),
            ("generation_ms", json!(0)),
            ("first_text_ms", json!(800)),
            ("generated_tokens", json!(-1)),
        ] {
            let mut invalid = sample(3);
            invalid[key] = val;
            assert!(summarize(&[sample(4), invalid]).is_err());
        }
        assert!(summarize(&[]).is_err());
        assert!(summarize(&vec![sample(1); 129]).is_err());
    }

    #[test]
    fn compare_reports_without_echoing_private_fields() {
        let base =
            json!({"samples":[sample(10)],"workload":"test-v1","max_output_tokens":64,"pid":991});
        let mut request = json!({"samples":[sample(1),sample(5),sample(8)],"workload":"test-v1","max_output_tokens":64,"baseline":base});
        for row in request["samples"].as_array_mut().unwrap() {
            row["backend"] = json!("vulkan");
        }
        let r = calculate(&request.to_string()).unwrap();
        let c = &r["comparison"];
        assert_eq!(c["baseline"]["backend"], "cuda");
        assert_eq!(c["workload_verified"], true);
        assert_eq!(c["first_text_ms"]["p50"]["change_pct"], -50.);
        assert_eq!(c["elapsed_ms"]["p95"]["delta"], -2.);
        assert_eq!(r["end_to_end_tokens_per_second"], 30000. / 1514.);
        assert_eq!(
            c["generation_tokens_per_second"]["delta"],
            30000. / 140. - 100.
        );
        assert!(!r.to_string().contains("private") && !r.to_string().contains("pid"));
        for (key, val) in [
            ("workload", json!("other")),
            ("max_output_tokens", json!(1)),
            ("samples", json!([])),
        ] {
            let mut bad = request.clone();
            bad["baseline"][key] = val;
            assert!(calculate(&bad.to_string()).is_err());
        }
        request["baseline"]["samples"][0]["model"] = json!("another");
        assert!(calculate(&request.to_string()).is_err());
    }

    #[test]
    fn unavailable_ratios_are_not_zero() {
        let mut instant = sample(4);
        instant["first_text_ms"] = json!(0);
        instant["elapsed_ms"] = json!(0);
        let request = json!({"samples":[sample(1)],"baseline":{"samples":[instant]}});
        let r = calculate(&request.to_string()).unwrap();
        let c = &r["comparison"];
        assert_eq!(c["workload_verified"], false);
        assert_eq!(c["first_text_ms"]["p50"]["delta"], 1.);
        assert!(c["first_text_ms"]["p50"]["change_pct"].is_null());
        assert!(c["end_to_end_tokens_per_second"].is_null());
        assert!(c["baseline"]["end_to_end_tokens_per_second"].is_null());
    }

    #[test]
    fn relative_limits_require_verified_workload_and_measurable_rates() -> Result<()> {
        let base = json!({"workload":"short","max_output_tokens":64,"samples":[
            {"model":"demo","backend":"cpu","first_text_ms":100,"elapsed_ms":400,
             "generated_tokens":20,"generation_ms":200}]});
        let mut q = base.clone();
        q["baseline"] = base;
        q["samples"][0]["backend"] = json!("metal");
        q["samples"][0]["first_text_ms"] = json!(110);
        q["samples"][0]["elapsed_ms"] = json!(500);
        q["samples"][0]["generation_ms"] = json!(160);
        q["limits"] = json!({"max_first_text_p95_rise_pct":10,"max_elapsed_p95_rise_pct":25,
            "max_generation_drop_pct":0,"max_end_to_end_drop_pct":20,"min_runs":1});
        let checks =
            |q: &Value| -> Result<Value> { Ok(calculate(&q.to_string())?["checks"].clone()) };
        let r = checks(&q)?;
        assert_eq!(r["passed"], true);
        assert_eq!(r["metrics"]["max_generation_drop_pct"]["actual"], -25.0);
        q["limits"]["max_end_to_end_drop_pct"] = json!(19.999);
        assert_eq!(checks(&q)?["passed"], false);
        q["baseline"]["samples"][0]["first_text_ms"] = json!(0);
        assert!(checks(&q)?["metrics"]["max_first_text_p95_rise_pct"]["actual"].is_null());
        q["baseline"].as_object_mut().unwrap().remove("workload");
        q.as_object_mut().unwrap().remove("workload");
        assert!(checks(&q)?["metrics"]["max_elapsed_p95_rise_pct"]["actual"].is_null());
        q.as_object_mut().unwrap().remove("baseline");
        assert_eq!(checks(&q)?["passed"], false);
        Ok(())
    }
}
