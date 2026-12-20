//! 桌面合成送出耗時及 WebView 動畫回呼間隔。保留取樣順序供圖表重播。
use anyhow::{Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::io::{self, Read};

pub(crate) const ID: &str = "development.frame-report";
pub(crate) const HELP: &str = r#"畫格分析。request 是 JSON 字串，例如 {"source":"webview_interval","refresh_millihertz":60000,"samples_us":[16600,33120,20100]}。source 可為 desktop_submit（合成送出）或 webview_interval（動畫回呼間隔）。1 至 2048 筆微秒整數，更新率未知填 0。回報 P50、P95、P99、最長連續超時與最高耗時位置，序號從 1 起算。excess_us 為累計超時微秒，top_overruns 按累計超時取前五段，含起訖序號與段內峰值位置。可選 baseline 傳入前次相同來源與更新率的取樣物件，comparison 回傳本次減基準的分位數、峰值微秒差，以及超時占比差 over_budget_delta_bps（100 基點等於一個百分點）。period_counts 依序列出不超過一週期、超過一至二週期、超過二至三週期、超過三週期的筆數，更新率未知時為 null。adjacent 統計相鄰取樣的絕對差值，含 p95_us、max_us 與最大差值後一筆的序號 peak_at。comparison.adjacent_p95_delta_us 為相鄰差值 P95 的變化。樣本不足兩筆時為 null。slowest_5pct 的 count、cutoff_us、mean_us 為最慢 5% 的筆數（向上取整）、其中最低耗時與四捨五入的平均微秒。comparison.slowest_5pct_mean_delta_us 為平均差。不可推論為面板掉幀。讀取 Linux 桌面可用 desktop_frame_report。"#;
const LIMIT: usize = 65536;

#[derive(Deserialize)]
struct Input {
    #[serde(flatten)]
    current: Series,
    baseline: Option<Series>,
}

#[derive(Deserialize, serde::Serialize)]
struct Series {
    source: String,
    refresh_millihertz: u32,
    samples_us: Vec<u64>,
}

#[derive(serde::Serialize)]
struct Overrun {
    start: usize,
    end: usize,
    peak_at: usize,
    excess_us: u64,
}

#[derive(serde::Serialize)]
struct Adjacent {
    p95_us: u64,
    max_us: u64,
    peak_at: usize,
}

// 相鄰差值必須在原始順序上計算。暫存空間稍後可直接用來排序取樣。
fn adjacent(samples: &[u64], scratch: &mut Vec<u64>) -> Option<Adjacent> {
    scratch.clear();
    if samples.len() < 2 {
        return None;
    }
    let (mut max_us, mut peak_at) = (0, 2);
    for (i, pair) in samples.windows(2).enumerate() {
        let difference = pair[1].abs_diff(pair[0]);
        if difference > max_us {
            max_us = difference;
            peak_at = i + 2;
        }
        scratch.push(difference);
    }
    let rank = (95 * scratch.len() - 1) / 100;
    let p95_us = *scratch.select_nth_unstable(rank).1;
    Some(Adjacent {
        p95_us,
        max_us,
        peak_at,
    })
}

// 沿用分位數的排序結果。2048 筆、每筆最多一天，累加不會超出 u64。
fn slowest(sorted: &[u64]) -> (usize, u64, u64) {
    let count = sorted.len().div_ceil(20);
    let tail = &sorted[sorted.len() - count..];
    let mean = (tail.iter().sum::<u64>() + count as u64 / 2) / count as u64;
    (count, tail[0], mean)
}

pub fn calculate(input: &str) -> Result<Value> {
    ensure!(input.len() <= LIMIT, "輸入超過 64 KiB");
    let Input { current, baseline } =
        serde_json::from_str(input).map_err(|_| anyhow::anyhow!("請核對來源、更新率及微秒陣列"))?;
    let Series {
        source,
        refresh_millihertz: hz,
        samples_us: s,
    } = current;
    ensure!(
        matches!(source.as_str(), "desktop_submit" | "webview_interval"),
        "未知的量測來源"
    );
    ensure!(
        hz == 0 || (1000..=1000000).contains(&hz),
        "更新率應為 1 到 1000 Hz，未知請填 0"
    );
    let n = s.len();
    let valid = |values: &[u64]| {
        (1..=2048).contains(&values.len()) && values.iter().all(|&v| v <= 86400000000)
    };
    ensure!(
        valid(&s) && baseline.as_ref().is_none_or(|b| valid(&b.samples_us)),
        "請提供 1 至 2048 筆微秒值，每筆最多一天"
    );
    let budget = 1_000_000_000u64.checked_div(hz as u64);
    let (mut peak, mut longest, mut over, mut first) = (0, 0, 0, None);
    let mut excess = 0;
    let mut top = Vec::<Overrun>::with_capacity(5);
    let mut i = 0;
    while i < n {
        if s[i] > s[peak] {
            peak = i;
        }
        let Some(limit) = budget.filter(|&b| s[i] > b) else {
            i += 1;
            continue;
        };
        let (start, mut local_peak, mut sum) = (i, i, 0);
        while i < n && s[i] > limit {
            if s[i] > s[local_peak] {
                local_peak = i;
            }
            sum += s[i] - limit;
            i += 1;
        }
        if s[local_peak] > s[peak] {
            peak = local_peak;
        }
        excess += sum;
        over += i - start;
        if i - start > longest {
            longest = i - start;
            first = Some(start + 1);
        }
        // 同分時保留先出現的區段，不配置完整的超時清單。
        let rank = top.partition_point(|v| v.excess_us >= sum);
        if rank < 5 {
            if top.len() == 5 {
                top.pop();
            }
            top.insert(
                rank,
                Overrun {
                    start: start + 1,
                    end: i,
                    peak_at: local_peak + 1,
                    excess_us: sum,
                },
            );
        }
    }
    let mut sorted = Vec::with_capacity(n.max(baseline.as_ref().map_or(0, |b| b.samples_us.len())));
    let variation = adjacent(&s, &mut sorted);
    sorted.clear();
    sorted.extend_from_slice(&s);
    sorted.sort_unstable();
    // 以完整週期倍數計算邊界，避免先截短單一週期再相乘的誤差。
    let period_counts = budget.map(|_| {
        let through = |k: u64| sorted.partition_point(|&us| us <= k * 1_000_000_000 / hz as u64);
        let (one, two, three) = (n - over, through(2), through(3));
        [one, two - one, three - two, n - three]
    });
    let (count, cutoff, mean) = slowest(&sorted);
    let mut report = json!({"slowest_5pct":{"count":count,"cutoff_us":cutoff,"mean_us":mean},"adjacent":variation,"source":source,"refresh_millihertz":hz,"samples_us":s,"count":n,
   "p50_us":sorted[(n-1)/2],"p95_us":sorted[(95*n-1)/100],"p99_us":sorted[(99*n-1)/100],
   "max_us":s[peak],"peak_at":peak+1,"budget_us":budget,"period_counts":period_counts,"over_budget":budget.map(|_|over),
   "longest_run":budget.map(|_|longest),"run_start":first,
   "excess_us":budget.map(|_|excess),"top_overruns":budget.map(|_|top)});
    if let Some(base) = baseline {
        ensure!(
            base.source == source && base.refresh_millihertz == hz,
            "基準的量測來源與更新率必須相同"
        );
        let m = base.samples_us.len();
        report["baseline"] = json!(&base);
        // 先保留本次分位數，再重用排序緩衝區計算基準差值。
        let current = [50, 95, 99, 100].map(|p| sorted[(p * n - 1) / 100] as i64);
        let baseline_variation = adjacent(&base.samples_us, &mut sorted);
        let mut prior = base.samples_us;
        prior.sort_unstable();
        let [p50, p95, p99, max] = [50, 95, 99, 100].map(|p| prior[(p * m - 1) / 100] as i64);
        let rate = |count: usize, total: usize| ((count * 10000 + total / 2) / total) as i64;
        let change = budget.map(|limit| {
            let late = m - prior.partition_point(|&us| us <= limit);
            rate(over, n) - rate(late, m)
        });
        let mut comparison = json!({
            "slowest_5pct_mean_delta_us":mean as i64 - slowest(&prior).2 as i64,
            "baseline_count":m, "p50_delta_us":current[0]-p50, "p95_delta_us":current[1]-p95,
            "p99_delta_us":current[2]-p99, "max_delta_us":current[3]-max, "over_budget_delta_bps":change
        });
        comparison["adjacent_p95_delta_us"] = json!(
            variation
                .zip(baseline_variation)
                .map(|(a, b)| a.p95_us as i64 - b.p95_us as i64)
        );
        report["comparison"] = comparison;
    }
    Ok(report)
}
pub fn cli(args: &[String]) -> Result<()> {
    ensure!(args.len() <= 1, "請提供一份 JSON");
    let mut input = String::new();
    match args.first().map(String::as_str) {
        Some("-h" | "--help") => {
            println!("agenticos --frame-report [JSON|-|--desktop]\n{HELP}");
            return Ok(());
        }
        Some("-") | None => {
            io::stdin()
                .take(LIMIT as u64 + 1)
                .read_to_string(&mut input)?;
        }
        Some(s) => input.push_str(s),
    }
    println!("{}", calculate(&input)?);
    Ok(())
}
