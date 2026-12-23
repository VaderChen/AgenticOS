//! 比較原始紀錄。不能直接以兩份排行相減，否則會漏掉排行以外的工具。
use super::{Metrics, Profile, RANKS, Rank, parse_input, read};
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use serde_json::{Value, json};
use std::{cmp::Reverse, collections::BTreeMap};

type Identity = (Option<String>, Option<String>, String);

#[derive(Clone, Copy, Default, Serialize)]
struct Stats {
    total: i64,
    failed: i64,
    timed: i64,
    p50_ms: Option<i64>,
    p95_ms: Option<i64>,
    duration_sum_ms: Option<i64>,
}

impl Stats {
    fn summarize(mut metrics: Metrics) -> Self {
        let c = &metrics.counts;
        metrics.times.sort_unstable();
        Self {
            total: c.total as i64,
            failed: c.status_counts.get("failed").copied().unwrap_or(0) as i64,
            timed: c.timed as i64,
            p50_ms: metrics.percentile(50).map(i64::from),
            p95_ms: metrics.percentile(95).map(i64::from),
            duration_sum_ms: (c.timed > 0).then_some(c.duration_sum_ms as i64),
        }
    }

    fn delta(self, before: Self) -> Self {
        let diff = |a: Option<i64>, b: Option<i64>| a.zip(b).map(|(x, y)| x - y);
        Self {
            total: self.total - before.total,
            failed: self.failed - before.failed,
            timed: self.timed - before.timed,
            p50_ms: diff(self.p50_ms, before.p50_ms),
            p95_ms: diff(self.p95_ms, before.p95_ms),
            duration_sum_ms: diff(self.duration_sum_ms, before.duration_sum_ms),
        }
    }

    fn score(&self, rank: Rank) -> Option<i64> {
        match rank {
            Rank::Duration => self.duration_sum_ms,
            Rank::Failures => Some(self.failed),
            Rank::Calls => Some(self.total),
            Rank::P95 => self.p95_ms,
        }
    }
}

#[derive(Default)]
struct Pair {
    baseline: Option<Stats>,
    current: Option<Stats>,
}

impl Pair {
    fn delta(&self) -> Stats {
        self.current
            .unwrap_or_default()
            .delta(self.baseline.unwrap_or_default())
    }
}

// 每組只保留彙整數字。沒有計時的項目保留缺值，實測零毫秒則參與比較。
fn collect(profile: Profile<'_>, groups: &mut BTreeMap<Identity, Pair>, baseline: bool) -> Stats {
    let mut all = Metrics {
        counts: profile.all,
        times: vec![],
    };
    all.times.reserve(all.counts.timed);
    for ((namespace, server, name), m) in profile.groups {
        all.times.extend_from_slice(&m.times);
        let key = (
            namespace.map(str::to_owned),
            server.map(str::to_owned),
            name.to_owned(),
        );
        let pair = groups.entry(key).or_default();
        let stats = Some(Stats::summarize(m));
        if baseline {
            pair.baseline = stats
        } else {
            pair.current = stats
        }
    }
    Stats::summarize(all)
}

pub(super) fn report(data: &Value, base: &Value, rank: Rank) -> Result<Value> {
    let offset = match data.get("comparison_offset") {
        Some(v) => v
            .as_u64()
            .and_then(|v| usize::try_from(v).ok())
            .context("比較起點須為非負整數")?,
        None => 0,
    };
    let parsed;
    let base = if let Some(text) = base.as_str() {
        parsed = parse_input(text).context("基準紀錄無效")?;
        &parsed
    } else {
        base
    };
    ensure!(
        base.get("baseline").is_none()
            && base.get("format").is_none()
            && data.get("format").is_none(),
        "比較時請使用兩組原始紀錄，不可使用已截斷的排行或巢狀比較"
    );
    let mut groups = BTreeMap::new();
    let mut sample = |input: &Value, is_base| {
        read(input, |p, partial, info| {
            Ok((collect(p, &mut groups, is_base), partial, info))
        })
    };
    let (before, base_partial, base_stream) = sample(base, true).context("基準紀錄無效")?;
    let (now, partial, stream) = sample(data, false).context("本次紀錄無效")?;
    let mut ranked: Vec<_> = groups.iter().collect();
    let count = ranked.len();
    ensure!(offset == 0 || offset < count, "比較起點超出工具數");
    let current_only = ranked.iter().filter(|(_, p)| p.baseline.is_none()).count();
    let baseline_only = ranked.iter().filter(|(_, p)| p.current.is_none()).count();
    // 缺值排在所有可比數值之後。同分依命名空間、伺服器、名稱穩定分頁。
    ranked.sort_unstable_by_key(|(name, pair)| (Reverse(pair.delta().score(rank)), *name));
    let end = (offset + RANKS).min(count);
    let tools = ranked[offset..end]
        .iter()
        .map(|((namespace, server, name), p)| {
            let presence = if p.current.is_none() {
                "baseline_only"
            } else if p.baseline.is_none() {
                "current_only"
            } else {
                "both"
            };
            json!({"namespace":namespace,"server":server,"name":name,"presence":presence,
            "baseline":p.baseline,"current":p.current,"delta":p.delta()})
        })
        .collect::<Vec<_>>();
    Ok(json!({
        "format":"agenticos.tool-comparison.v1","rank_by":rank,
        "baseline":before,"current":now,"delta":now.delta(before),
        "partial":base_partial||partial,"baseline_partial":base_partial,"current_partial":partial,
        "baseline_stream":base_stream,"current_stream":stream,
        "tool_count":count,"both":count-current_only-baseline_only,
        "current_only":current_only,"baseline_only":baseline_only,
        "offset":offset,"next_offset":(end<count).then_some(end),"tools":tools
    }))
}

#[cfg(test)]
mod tests {
    use crate::tool_profile::calculate;
    use serde_json::json;

    #[test]
    fn baseline_differences_preserve_unknowns_and_scope() {
        let input = json!({
            "baseline":{"entries":[
                {"name":"read","namespace":"cli","status":"returned","duration_ms":9},
                {"name":"read","namespace":"desktop","status":"running","duration_ms":30},
                {"name":"one","status":"failed","duration_ms":14}],"total":4},
            "entries":[
                {"name":"read","namespace":"cli","status":"failed","duration_ms":0},
                {"name":"read","namespace":"desktop","status":"returned","duration_ms":4},
                {"name":"two","status":"returned","duration_ms":10}],
            "rank_by":"p95"
        });
        let r = calculate(&input.to_string()).unwrap();
        assert_eq!(r["partial"], true);
        assert_eq!(r["both"], 2);
        assert_eq!(r["current_only"], 1);
        assert_eq!(r["baseline_only"], 1);
        assert_eq!(r["delta"]["duration_sum_ms"], -9);
        assert_eq!(r["delta"]["p95_ms"], -4);
        assert_eq!(r["tools"][0]["delta"]["failed"], 1);
        assert_eq!(r["tools"][0]["delta"]["p95_ms"], -9);
        assert!(r["tools"][1]["delta"]["p95_ms"].is_null());
        assert_eq!(r["tools"][1]["presence"], "baseline_only");
        assert_eq!(r["tools"][2]["presence"], "current_only");
        assert!(r["tools"][3]["baseline"]["p95_ms"].is_null());
    }

    #[test]
    fn comparison_keeps_missing_time_distinct_from_zero() {
        let input = json!({
            "baseline":[{"name":"read","status":"returned"}],
            "entries":[{"name":"read","status":"returned","duration_ms":0}]
        });
        let result = calculate(&input.to_string()).unwrap();
        assert_eq!(result["current"]["p95_ms"], 0);
        assert!(result["delta"]["p95_ms"].is_null());
        assert!(result["delta"]["duration_sum_ms"].is_null());
        assert!(result["tools"][0]["delta"]["duration_sum_ms"].is_null());
        let empty = calculate(r#"{"baseline":[],"entries":[]}"#).unwrap();
        assert_eq!(empty["tool_count"], 0);
        assert!(empty["next_offset"].is_null());
    }

    #[test]
    fn compare_before_paging() {
        let entries = |bump: u32| {
            (0..15)
                .map(|i| {
                    json!({"name":format!("run{i:02}"),"status":"returned",
            "duration_ms":if i==14 {bump} else {100}})
                })
                .collect::<Vec<_>>()
        };
        let mut request = json!({"baseline":entries(1),"entries":entries(3)});
        let first = calculate(&request.to_string()).unwrap();
        assert_eq!(first["tools"][0]["name"], "run14");
        assert_eq!(first["tools"][0]["delta"]["duration_sum_ms"], 2);
        assert_eq!(first["next_offset"], 12);
        request["comparison_offset"] = first["next_offset"].clone();
        let next = calculate(&request.to_string()).unwrap();
        assert_eq!(next["tools"].as_array().unwrap().len(), 3);
        assert_eq!(next["tools"][0]["name"], "run11");
        assert!(next["next_offset"].is_null());
        for offset in [json!(-1), json!(15), json!(16), json!(0.5), json!("2")] {
            request["comparison_offset"] = offset;
            assert!(calculate(&request.to_string()).is_err());
        }
        for bad in [
            json!({"baseline":[],"entries":[]}),
            json!({"format":"agenticos.tool-profile.v1"}),
            json!("oops"),
            json!(null),
        ] {
            assert!(calculate(&json!({"baseline":bad,"entries":[]}).to_string()).is_err());
        }
    }
}
