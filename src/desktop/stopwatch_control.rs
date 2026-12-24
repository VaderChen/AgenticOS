//! 桌面碼表共用分圈統計與操作回覆驗證。
use crate::desktop::timer_control::{Receipt, skipped};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};

pub const ACTIONS: [&str; 6] = ["start", "pause", "resume", "lap", "reset", "undo"];

#[derive(Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct StopwatchLap {
    pub lap: usize,
    pub split_ms: u64,
    pub delta_ms: Option<i64>,
    pub total_ms: u64,
}

#[derive(Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct StopwatchReading {
    pub state: String,
    pub elapsed_ms: u64,
    pub laps: Vec<StopwatchLap>,
    pub summary: Option<LapSummary>,
}

#[derive(Serialize, Deserialize, PartialEq)]
#[serde(deny_unknown_fields)]
pub struct LapSummary {
    pub fastest_laps: Vec<usize>,
    pub slowest_laps: Vec<usize>,
    pub average_ms: u64,
}

/// 桌面單調時鐘讀值限於 i64 毫秒，差值可正可負。
pub fn lap_delta(previous: Option<&StopwatchLap>, split_ms: u64) -> Option<i64> {
    let prior = previous?.split_ms;
    i64::try_from(i128::from(split_ms) - i128::from(prior)).ok()
}

pub fn lap_summary(laps: &[StopwatchLap]) -> Option<LapSummary> {
    let fastest = laps.iter().map(|lap| lap.split_ms).min()?;
    let slowest = laps.iter().map(|lap| lap.split_ms).max()?;
    let matching = |time| {
        laps.iter()
            .filter(|lap| lap.split_ms == time)
            .map(|lap| lap.lap)
            .collect()
    };
    Some(LapSummary {
        fastest_laps: matching(fastest),
        slowest_laps: matching(slowest),
        average_ms: laps.last()?.total_ms / laps.len() as u64,
    })
}

#[test]
fn stopwatch_completed_laps_only() {
    assert!(lap_summary(&[]).is_none());
    let mut laps = Vec::new();
    let mut total_ms = 0;
    for split_ms in [500, 0, 501, 0, 501] {
        total_ms += split_ms;
        laps.push(StopwatchLap {
            lap: laps.len() + 1,
            delta_ms: lap_delta(laps.last(), split_ms),
            split_ms,
            total_ms,
        });
    }
    assert_eq!(laps.iter().map(|l| l.delta_ms).collect::<Vec<_>>(),
               [None, Some(-500), Some(501), Some(-501), Some(501)]);
    let summary = lap_summary(&laps).unwrap();
    assert_eq!(summary.fastest_laps, [2, 4]);
    assert_eq!(summary.slowest_laps, [3, 5]);
    assert_eq!(summary.average_ms, 300);
    let single = lap_summary(&laps[..1]).unwrap();
    assert_eq!(single.fastest_laps, single.slowest_laps);
    assert_eq!(single.average_ms, 500);
}

pub(crate) fn unknown() -> Value {
    json!({"error":"desktop_stopwatch_request_unconfirmed","execution_state":"outcome_unknown",
           "hint":"請用 desktop_stopwatch 核對狀態與分圈，勿直接重送。"})
}

pub(crate) fn checked(data: &[u8], action: &str) -> Value {
    let mut list = match serde_json::from_slice::<Receipt<StopwatchReading>>(data) {
        Ok(Receipt::Applied(list)) if list.len() == 1 => list,
        Ok(Receipt::NotDispatched) => return skipped("desktop_stopwatch_unavailable"),
        Ok(Receipt::Rejected(reason)) => {
            return json!({"error":"desktop_stopwatch_rejected","reason":reason,"dispatched":true});
        }
        _ => return unknown(),
    };
    let r = list.pop().unwrap();
    let mut previous = 0u64;
    if r.elapsed_ms > i64::MAX as u64 || r.laps.len() > 64
        || !r.laps.iter().enumerate().all(|(i, lap)| {
            let valid = lap.lap == i + 1
                && previous.checked_add(lap.split_ms) == Some(lap.total_ms)
                && lap.total_ms <= r.elapsed_ms
                && lap.delta_ms == lap_delta(r.laps[..i].last(), lap.split_ms);
            previous = lap.total_ms;
            valid
        })
        || r.summary != lap_summary(&r.laps)
    {
        return unknown();
    }
    let cleared = r.laps.is_empty() && r.elapsed_ms == 0;
    let valid = match action {
        "start" => r.state == "running" && cleared,
        "pause" => r.state == "paused",
        "resume" => r.state == "running",
        "lap" => r.state == "running" && !r.laps.is_empty() && previous == r.elapsed_ms,
        "undo" => matches!(r.state.as_str(), "running" | "paused") && r.laps.len() < 64,
        "reset" => r.state == "idle" && cleared,
        _ => false,
    };
    if !valid {
        return unknown();
    }
    json!({"action":action,"dispatched":true,"state_verified":true,"stopwatch":r})
}

#[test]
fn verify_undo_receipt() {
    let check = |state, laps: Vec<Value>| {
        let reading = json!({"state":state,"elapsed_ms":42,"laps":laps,"summary":null});
        checked(json!({"applied":[reading]}).to_string().as_bytes(), "undo")
    };
    for state in ["running", "paused"] {
        assert_eq!(check(state, vec![])["state_verified"], true);
    }
    assert_eq!(check("idle", vec![]), unknown());
    assert_eq!(check("running", vec![json!({"lap":1,"split_ms":50,"total_ms":50})]), unknown());
}

#[test]
fn verify_lap_receipt() {
    let mut v = json!({"applied":[{"state":"running","elapsed_ms":32,"laps":[{"lap":1,"split_ms":32,"total_ms":32}],"summary":{"fastest_laps":[1],"slowest_laps":[1],"average_ms":32}}]});
    let check = |v: &Value, action| checked(v.to_string().as_bytes(), action);
    assert_eq!(check(&v, "lap")["state_verified"], true);
    for action in ["start", "pause", "reset"] {
        assert_eq!(check(&v, action), unknown());
    }
    v["applied"][0]["laps"][0]["delta_ms"] = json!(0);
    assert_eq!(check(&v, "lap"), unknown());
    v["applied"][0]["laps"][0]["delta_ms"] = Value::Null;
    v["applied"][0]["elapsed_ms"] = json!(33);
    assert_eq!(check(&v, "lap"), unknown());
    v["applied"][0]["elapsed_ms"] = json!(32);
    v["applied"][0]["laps"][0]["split_ms"] = json!(31);
    assert_eq!(check(&v, "lap"), unknown());
    assert_eq!(checked(b"{", "lap"), unknown());
}
