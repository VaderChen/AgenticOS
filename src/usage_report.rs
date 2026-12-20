//! 統計逐次推論用量，僅在有回報快取的輸入中計算命中率。
mod pricing;
use crate::prompt_usage::{ReplyUsage, RoundUsage};
use anyhow::{Context, Result, ensure};
use pricing::{Cost, Pricing, Rate};
use serde::Deserialize;
use serde_json::{Value, json};
use std::io::{self, Read};

pub(crate) const ID: &str = "development.usage-report";
pub(crate) const HELP: &str = r#"統計模型用量、快取命中率與推理 token 占輸出比例。request 為 JSON 字串，例如 {"records":[{"input_tokens":100,"cached_input_tokens":60,"output_tokens":10},{"prompt_tokens":40,"completion_tokens":3}]}。1 至 128 筆獨立用量，可包在 usage 或 response.usage。Codex App Server 的 tokenUsage 只讀取 last，token_count 或其 event_msg 外層只讀 info.last_token_usage，逐次用量請勿重複傳入。可加 "group_by":"model" 依 model 或 response.model 分組，items 按總量遞減，同量依首次出現排序。offset 從 0 起，limit 1 至 50，預設 20，next_offset 為 null 時結束。每筆可填 preflight_tokens（local_ai_tokens 的 count）核對輸入，preflight 只計有預檢值的紀錄，delta 為實際減預檢。未分組時 comparison_rows 逐筆列出原始索引（從 0 起）、預檢、實際、差額。請只提供模型名稱和用量欄位，避免傳送對話。選填 context_window（正整數或 "auto"，後者逐筆讀取 Codex tokenUsage.modelContextWindow、info.model_context_window 或 LocalAI 的頂層 context_size） 與每輪預留輸出 reserve_output（預設 0，小於視窗），context 回報每次輸入加上實際和預留輸出兩者較大值的峰值 peak_required、最小餘量 minimum_remaining 及超額索引 exceeded（從 0 起）。分組時每個 items 項目也回報 context，超額索引一律對應原始 records。快取與推理未回報或不合理時不列入各自比率分母。另可用 "rates":[{"input":"2","cached":"0.5","output":"8"}],"budget":"1" 試算費用。費率為每百萬 token 的非負十進位字串，同幣別，小數至多六位。加 model 指定模型，省略 model 為預設，省略 cached 則同輸入。cost.minimum 和 maximum 為費用範圍，unknown_cache、unpriced 為快取不明且影響計價、缺費率的原始索引。缺費率時上限為 null。選填總預算時 status 為 within、over 或 uncertain。"#;
const LIMIT: usize = 65536;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Request {
    records: Vec<Value>,
    rates: Option<Vec<Rate>>,
    budget: Option<String>,
    context_window: Option<Value>,
    reserve_output: Option<u32>,
    group_by: Option<String>,
    offset: Option<usize>,
    limit: Option<usize>,
}

fn parse_record(row: &Value) -> (RoundUsage, Option<u64>) {
    // 只取本次讀值。缺少 last 時不可退回整段對話的累計用量。
    if let Some(event) = row
        .pointer("/params/tokenUsage")
        .or_else(|| row.get("tokenUsage"))
    {
        let last = &event["last"];
        return (
            RoundUsage::from_compatible(&json!({
                "input_tokens":last["inputTokens"], "cached_input_tokens":last["cachedInputTokens"],
                "output_tokens":last["outputTokens"], "reasoning_output_tokens":last["reasoningOutputTokens"]
            })),
            event["modelContextWindow"].as_u64(),
        );
    }
    let event = if row["type"] == "event_msg" {
        &row["payload"]
    } else {
        row
    };
    if event["type"] == "token_count" {
        let info = &event["info"];
        return (
            RoundUsage::from_compatible(&info["last_token_usage"]),
            info["model_context_window"].as_u64(),
        );
    }
    let usage = row
        .pointer("/response/usage")
        .or_else(|| row.get("usage"))
        .unwrap_or(row);
    (
        RoundUsage::from_compatible(usage),
        row["context_size"].as_u64(),
    )
}

#[derive(Default)]
struct Bucket {
    usage: ReplyUsage,
    cost: Cost,
    peak: u64,
    minimum: Option<i64>,
    exceeded: Vec<usize>,
    comparisons: Vec<[i64; 4]>,
}

impl Bucket {
    fn record(
        &mut self,
        index: usize,
        usage: RoundUsage,
        demand: Option<(u64, u32)>,
        estimate: Option<u32>,
    ) {
        if let (Some(expected), Some(input)) = (estimate, usage.input) {
            let actual = input.input_tokens as i64;
            let expected = i64::from(expected);
            self.comparisons
                .push([index as i64, expected, actual, actual - expected]);
        }
        self.usage.record_round(usage);
        if let Some((required, window)) = demand {
            let remaining = i64::from(window) - required as i64;
            self.peak = self.peak.max(required);
            self.minimum = Some(self.minimum.map_or(remaining, |prev| prev.min(remaining)));
            if remaining < 0 {
                self.exceeded.push(index);
            }
        }
    }

    fn report(&self, req: &Request) -> Result<Value> {
        let mut result = summary(&self.usage)?;
        if !self.comparisons.is_empty() {
            let rows = &self.comparisons;
            let estimated: i64 = rows.iter().map(|r| r[1]).sum();
            let actual: i64 = rows.iter().map(|r| r[2]).sum();
            result["preflight"] = json!({
                "checked":rows.len(), "estimated":estimated, "actual":actual, "delta":actual-estimated,
                "underestimated":rows.iter().filter(|r| r[3]>0).count(),
                "overestimated":rows.iter().filter(|r| r[3]<0).count(),
                "max_absolute_delta":rows.iter().map(|r| r[3].abs()).max(),
            });
            if req.group_by.is_none() {
                result["comparison_rows"] = json!(rows);
            }
        }
        if let Some(window) = &req.context_window {
            result["context"] = json!({
                "window":window, "reserve_output":req.reserve_output.unwrap_or(0),
                "peak_required":self.peak, "minimum_remaining":self.minimum, "exceeded":self.exceeded
            });
        }
        Ok(result)
    }
}

pub(crate) fn calculate(input: &str) -> Result<Value> {
    ensure!(input.len() <= LIMIT, "輸入超過 64 KiB");
    let req: Request = serde_json::from_str(input)?;
    ensure!(
        (1..=128).contains(&req.records.len()),
        "請提供 1 至 128 筆用量"
    );
    let grouped = req.group_by.as_deref() == Some("model");
    ensure!(grouped || req.group_by.is_none(), "group_by 僅支援 model");
    ensure!(
        grouped || (req.offset.is_none() && req.limit.is_none()),
        "分頁須指定 group_by"
    );
    let limit = req.limit.unwrap_or(20);
    ensure!((1..=50).contains(&limit), "limit 須為 1 至 50");
    let mut groups = std::collections::HashMap::new();
    let reserve = req.reserve_output.unwrap_or(0);
    let window = match req.context_window.as_ref() {
        None => {
            ensure!(
                req.reserve_output.is_none(),
                "預留輸出須指定 context_window"
            );
            None
        }
        Some(v) if v == "auto" => None,
        Some(v) => Some(
            v.as_u64()
                .and_then(|n| u32::try_from(n).ok())
                .context("context_window 須為正整數或 auto")?,
        ),
    };
    let pricing = Pricing::parse(req.rates.as_deref(), req.budget.as_deref())?;
    let mut totals = Bucket::default();
    for (i, row) in req.records.iter().enumerate() {
        let (usage, reported_window) = parse_record(row);
        let (input, output) = usage
            .input
            .zip(usage.output)
            .filter(|(input, output)| {
                u32::try_from(input.input_tokens).is_ok()
                    && u32::try_from(output.output_tokens).is_ok()
            })
            .with_context(|| format!("第 {} 筆輸入與輸出須為非負 32 位整數", i + 1))?;
        let demand = if req.context_window.is_some() {
            let limit = window
                .or_else(|| u32::try_from(reported_window?).ok())
                .filter(|&n| n > reserve)
                .with_context(|| format!("第 {} 筆視窗須大於預留輸出", i + 1))?;
            // 快取與推理已包含在供應商回報總數，無須再加一次。
            let required = input.input_tokens + output.output_tokens.max(u64::from(reserve));
            Some((required, limit))
        } else {
            None
        };
        let estimate = row
            .get("preflight_tokens")
            .filter(|v| !v.is_null())
            .map(|v| {
                v.as_u64()
                    .and_then(|n| u32::try_from(n).ok())
                    .with_context(|| format!("第 {} 筆預檢輸入須為非負 32 位整數", i + 1))
            })
            .transpose()?;
        totals.record(i, usage, demand, estimate);
        if grouped || pricing.is_some() {
            let model = match row
                .get("model")
                .filter(|v| !v.is_null())
                .or_else(|| row.pointer("/response/model"))
            {
                None | Some(Value::Null) => None,
                Some(Value::String(name))
                    if name.len() <= 128 && !name.contains(char::is_control) =>
                {
                    Some(name.trim()).filter(|v| !v.is_empty())
                }
                _ => anyhow::bail!(
                    "第 {} 筆模型名稱須為 128 位元組以內且無控制字元的文字",
                    i + 1
                ),
            };
            let quote = pricing.as_ref().map(|p| p.quote(model, input, output));
            if let Some(cost) = quote {
                totals.cost.add(i, cost);
            }
            if grouped {
                let bucket = &mut groups
                    .entry(model)
                    .or_insert_with(|| (i, Bucket::default()))
                    .1;
                bucket.record(i, usage, demand, estimate);
                if let Some(cost) = quote {
                    bucket.cost.add(i, cost);
                }
            }
        }
    }
    let mut result = totals.report(&req)?;
    if let Some(p) = &pricing {
        result["cost"] = totals.cost.report(p.budget);
    }
    if grouped {
        let mut groups: Vec<_> = groups.into_iter().collect();
        groups.sort_unstable_by_key(|(_, (first, bucket))| {
            let usage = &bucket.usage;
            let total = usage.input_tokens + usage.output.map_or(0, |o| o.output_tokens);
            (std::cmp::Reverse(total), *first)
        });
        let offset = req.offset.unwrap_or_default();
        ensure!(offset <= groups.len(), "offset 超出模型數量");
        let end = (offset + limit).min(groups.len());
        let mut items = Vec::with_capacity(end - offset);
        for (name, (_, usage)) in &groups[offset..end] {
            let mut item = usage.report(&req)?;
            item["model"] = json!(name);
            if pricing.is_some() {
                item["cost"] = usage.cost.report(None);
            }
            items.push(item);
        }
        result["groups"] = json!(groups.len());
        result["items"] = Value::Array(items);
        result["offset"] = json!(offset);
        result["next_offset"] = json!((end < groups.len()).then_some(end));
    }
    Ok(result)
}

fn summary(totals: &ReplyUsage) -> Result<Value> {
    let out = totals.output.context("沒有可統計的輸出")?;
    let output = out.output_tokens;
    let reasoning = (out.reasoning_rounds > 0).then_some(out.reasoning_tokens);
    let share = (out.reasoning_base_tokens > 0)
        .then(|| out.reasoning_tokens as f64 / out.reasoning_base_tokens as f64);
    let cache = totals.cache.unwrap_or_default();
    let rate =
        (cache.input_tokens > 0).then(|| cache.cached_tokens as f64 / cache.input_tokens as f64);
    Ok(
        json!({"records":totals.rounds,"input_tokens":totals.input_tokens,"output_tokens":output,
        "total_tokens":totals.input_tokens+output,"cache_reports":cache.reported_rounds,
        "cache_input_tokens":cache.input_tokens,"cached_tokens":totals.cache.map(|c| c.cached_tokens),
        "cache_hit_ratio":rate,"reasoning_reports":out.reasoning_rounds,
        "reasoning_tokens":reasoning,"reasoning_base_tokens":out.reasoning_base_tokens,
        "reasoning_ratio":share}),
    )
}
pub fn cli(args: &[String]) -> Result<()> {
    ensure!(args.len() <= 1, "請提供一份 JSON");
    let mut input = String::new();
    match args.first().map(String::as_str) {
        Some("-h" | "--help") => {
            println!("agenticos --usage-report [JSON|-]\n{HELP}");
            return Ok(());
        }
        Some("-") | None => {
            io::stdin()
                .take(LIMIT as u64 + 1)
                .read_to_string(&mut input)?;
        }
        Some(text) => input.push_str(text),
    }
    println!("{}", calculate(&input)?);
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn preflight_counts_only_paired_inputs_and_keeps_original_indices() -> Result<()> {
        let mut request = json!({"records":[
            {"model":"A","input_tokens":11,"output_tokens":3,"preflight_tokens":8},
            {"model":"B","input_tokens":8,"output_tokens":4},
            {"model":"A","tokenUsage":{"last":{"inputTokens":3,"outputTokens":1}},"preflight_tokens":6},
            {"model":"B","usage":{"prompt_tokens":0,"completion_tokens":1},"preflight_tokens":0}
        ]});
        let report = calculate(&request.to_string())?;
        assert_eq!(
            report["comparison_rows"],
            json!([[0, 8, 11, 3], [2, 6, 3, -3], [3, 0, 0, 0]])
        );
        assert_eq!(
            report["preflight"],
            json!({"checked":3,"actual":14,"estimated":14,"delta":0,
            "underestimated":1,"overestimated":1,"max_absolute_delta":3})
        );
        request["group_by"] = json!("model");
        let grouped = calculate(&request.to_string())?;
        assert_eq!(grouped["preflight"], report["preflight"]);
        assert!(grouped.get("comparison_rows").is_none());
        assert_eq!(grouped["items"][0]["preflight"]["checked"], 2);
        assert_eq!(grouped["items"][1]["preflight"]["checked"], 1);
        for bad in [json!(-1), json!(4294967296u64), json!(2.5), json!("3")] {
            request["records"][0]["preflight_tokens"] = bad;
            assert!(calculate(&request.to_string()).is_err());
        }
        Ok(())
    }

    #[test]
    fn model_context_retains_source_indices_and_last_counts() -> Result<()> {
        let event = json!({"type":"token_count","info":{"model_context_window":80,
            "last_token_usage":{"input_tokens":70,"output_tokens":6,"cached_input_tokens":35,"reasoning_output_tokens":2},
            "total_token_usage":{"input_tokens":500,"output_tokens":600}}});
        let mut req = json!({"group_by":"model","context_window":"auto","reserve_output":20,"limit":1,
            "records":[{"model":"local","context_size":100,"usage":{"prompt_tokens":80,
                "prompt_tokens_details":{"cached_tokens":40},"completion_tokens":10}},
                {"model":"agent","type":"event_msg","payload":event},
                {"model":"local","context_size":50,"usage":{"prompt_tokens":31,"completion_tokens":24}}]});
        let result = calculate(&req.to_string())?;
        assert_eq!(result["total_tokens"], 221);
        assert_eq!(result["context"]["exceeded"], json!([1, 2]));
        assert_eq!(result["items"][0]["context"]["minimum_remaining"], -5);
        assert_eq!(result["items"][0]["context"]["peak_required"], 100);
        assert_eq!(result["items"][0]["context"]["exceeded"], json!([2]));
        req["offset"] = json!(1);
        let result = calculate(&req.to_string())?;
        assert_eq!(result["items"][0]["context"]["exceeded"], json!([1]));
        assert_eq!(result["items"][0]["cached_tokens"], 35);
        assert_eq!(result["items"][0]["reasoning_tokens"], 2);
        req["records"][1] = event;
        assert_eq!(calculate(&req.to_string())?["total_tokens"], 221);
        req["records"][1]["info"]["last_token_usage"] = Value::Null;
        assert!(calculate(&req.to_string()).is_err());
        Ok(())
    }

    #[test]
    fn usage_report_model_pages() -> Result<()> {
        let records: Vec<_> = (0..128)
            .map(|i| json!({"model":format!("m{i}"),"input_tokens":0,"output_tokens":0}))
            .collect();
        let mut req = json!({"records":records,"group_by":"model","limit":50});
        for offset in [0, 50, 100] {
            req["offset"] = json!(offset);
            let page = calculate(&req.to_string())?;
            assert_eq!(page["groups"], 128);
            assert_eq!(page["items"][0]["model"], format!("m{offset}"));
            assert!(page["items"][0]["cache_hit_ratio"].is_null());
            assert_eq!(
                page["next_offset"],
                json!((offset < 100).then_some(offset + 50))
            );
        }
        for (key, value) in [
            ("group_by", json!("secret")),
            ("offset", json!(129)),
            ("limit", json!(0)),
            ("limit", json!(51)),
        ] {
            let mut bad = req.clone();
            bad[key] = value;
            assert!(calculate(&bad.to_string()).is_err());
        }
        for label in [json!("名".repeat(43)), json!("a\tb"), json!(7)] {
            let mut input = json!({"records":[{"model":label,"input_tokens":1,"output_tokens":2}]});
            assert!(calculate(&input.to_string())?.get("items").is_none());
            input["group_by"] = json!("model");
            assert!(calculate(&input.to_string()).is_err());
        }
        Ok(())
    }

    #[test]
    fn usage_report_separates_reasoning_coverage_and_ignores_snapshot_total() -> Result<()> {
        let report = calculate(&json!({"records":[
            {"params":{"tokenUsage":{"last":{"inputTokens":10,"outputTokens":5,"reasoningOutputTokens":2,"cachedInputTokens":3},
                "total":{"inputTokens":1000,"outputTokens":300}}}},
            {"response":{"usage":{"input_tokens":5,"output_tokens":3,"output_tokens_details":{"reasoning_tokens":0}}}},
            {"usage":{"prompt_tokens":40,"completion_tokens":6,"completion_tokens_details":{"reasoning_tokens":3}}},
            {"prompt_tokens":1,"completion_tokens":4,"completion_tokens_details":{"reasoning_tokens":5}},
            {"input_tokens":4,"output_tokens":2}
        ]}).to_string())?;
        assert_eq!(report["total_tokens"], 80);
        assert_eq!(report["cached_tokens"], 3);
        assert_eq!(report["reasoning_reports"], 3);
        assert_eq!(report["reasoning_tokens"], 5);
        assert_eq!(report["reasoning_base_tokens"], 14);
        assert_eq!(report["reasoning_ratio"], 5.0 / 14.0);
        assert!(
            calculate(
                r#"{"records":[{"tokenUsage":{"total":{"inputTokens":1,"outputTokens":2}}}]}"#
            )
            .is_err()
        );
        Ok(())
    }

    #[test]
    fn usage_report_distinguishes_zero_unknown_and_invalid() -> Result<()> {
        for (n, expected) in [
            (json!(0), json!(0)),
            (json!(null), Value::Null),
            (json!(-1), Value::Null),
            (json!(2), Value::Null),
        ] {
            let report = calculate(&json!({"records":[{
                "input_tokens":1,"output_tokens":0,"output_tokens_details":{"reasoning_tokens":n}
            }]}).to_string())?;
            assert_eq!(report["reasoning_tokens"], expected);
            assert!(report["reasoning_ratio"].is_null());
        }
        Ok(())
    }
}
