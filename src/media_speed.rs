//! 播放器的定位、倍速和播放狀態指令只送一次。桌面接受要求後，另外讀取引擎回報的實際值。
#[path = "media_time.rs"]
mod time;
pub fn parse_timecode(text: &str) -> Option<u32> {
    time::parse_timecode_bytes(text.as_bytes())
}
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};

pub const SPEEDS: [&str; 7] = ["0.5", "0.75", "1", "1.25", "1.5", "1.75", "2"];

pub fn percent(value: &str) -> Option<u8> {
    let rate = value.parse::<f64>().ok()?;
    ((0.5..=2.0).contains(&rate) && (rate * 4.0).fract() == 0.0).then_some((rate * 100.0) as u8)
}

pub fn reported(data: &[u8]) -> Option<u8> {
    match data {
        [1, 0] => Some(0),
        [1, value @ 50..=200] if value % 25 == 0 => Some(*value),
        _ => None,
    }
}

#[derive(Debug, Serialize, Deserialize)]
#[serde(tag = "outcome", rename_all = "snake_case", deny_unknown_fields)]
pub enum Receipt {
    Observed {
        #[serde(skip_serializing_if = "Option::is_none")]
        speed: Option<f64>,
        #[serde(skip_serializing_if = "Option::is_none")]
        state: Option<String>,
    },
    Position {
        position_ms: u32,
        #[serde(skip_serializing_if = "Option::is_none")]
        duration_ms: Option<u32>,
        state: String,
    },
    Accepted {},
    NotDispatched {},
    Rejected {},
    OutcomeUnknown {},
}

// 播放中的回報包含指令傳輸和取樣時間，暫停時只允許時間基準換算誤差。
pub fn at_position(target: u32, actual: u32, state: &str) -> bool {
    match state {
        "paused" => actual.abs_diff(target) <= 50,
        "playing" => actual >= target.saturating_sub(50) && actual <= target.saturating_add(500),
        _ => false,
    }
}

#[derive(Clone, Copy)]
pub enum Seek {
    Milliseconds(u32),
    Percent(u8),
}

impl Seek {
    pub fn target(self, duration: Option<u32>) -> Option<u32> {
        match (self, duration) {
            (Self::Milliseconds(ms), None) => Some(ms),
            (Self::Percent(percent @ 0..=100), Some(length @ 1..)) => {
                Some((u64::from(length) * u64::from(percent) / 100) as u32)
            }
            _ => None,
        }
    }
}

impl Receipt {
    pub(crate) fn checked_seek(bytes: &[u8], seek: Seek) -> Value {
        match serde_json::from_slice::<Self>(bytes) {
            Ok(Self::Position {
                position_ms,
                duration_ms,
                state,
            }) if seek
                .target(duration_ms)
                .is_some_and(|target| at_position(target, position_ms, &state))
                && duration_ms.is_none_or(|length| position_ms <= length) =>
            {
                let mut result = json!({"desktop_acknowledged":true,"observed":true,"position_ms":position_ms,"state":state});
                if let Some(duration) = duration_ms {
                    result["duration_ms"] = json!(duration);
                }
                result
            }
            Ok(Self::NotDispatched {}) => {
                json!({"error":"media_seek_not_dispatched","execution_state":"not_dispatched","dispatched":false})
            }
            Ok(Self::Rejected {}) => json!({"error":"media_seek_rejected","dispatched":true}),
            other => {
                json!({"error":"media_seek_request_unconfirmed","execution_state":"outcome_unknown",
                "desktop_acknowledged":matches!(other,Ok(Self::Accepted{})).then_some(true)})
            }
        }
    }

    pub(crate) fn checked_result(bytes: &[u8], target: &str) -> Value {
        let state = match target {
            "pause" => Some("paused"),
            "resume" => Some("playing"),
            _ => None,
        };
        let prefix = if state.is_some() {
            "media_playback"
        } else {
            "media_speed"
        };
        match serde_json::from_slice::<Self>(bytes) {
            Ok(Self::Observed {
                state: Some(observed),
                speed: None,
            }) if state == Some(observed.as_str()) => {
                json!({"desktop_acknowledged":true,"state":observed,"observed":true})
            }
            Ok(Self::Observed {
                speed: Some(speed),
                state: None,
            }) if percent(target).is_some_and(|v| speed == f64::from(v) / 100.0) => {
                json!({"desktop_acknowledged":true,"speed":speed,"observed":true})
            }
            Ok(Self::NotDispatched {}) => {
                json!({"error":format!("{prefix}_not_dispatched"),"execution_state":"not_dispatched","dispatched":false})
            }
            Ok(Self::Rejected {}) => {
                json!({"error":format!("{prefix}_rejected"),"dispatched":true})
            }
            other => {
                json!({"error":format!("{prefix}_request_unconfirmed"),"execution_state":"outcome_unknown",
                "desktop_acknowledged":matches!(other,Ok(Self::Accepted{})).then_some(true)})
            }
        }
    }
}

#[test]
fn media_speed_checks_observation_and_delivery() {
    for (i, rate) in SPEEDS.iter().enumerate() {
        assert_eq!(percent(rate), Some(50 + i as u8 * 25));
    }
    for rate in ["0", "2.25", "1.01", "NaN", "-1"] {
        assert_eq!(percent(rate), None);
    }
    for raw in [&[1, 51][..], &[1, 201], &[1, 100, 1], &[2, 100]] {
        assert_eq!(reported(raw), None);
    }
    let playing = br#"{"outcome":"observed","state":"playing"}"#;
    assert_eq!(Receipt::checked_result(playing, "resume")["observed"], true);
    for target in ["pause", "1.25"] {
        assert_eq!(
            Receipt::checked_result(playing, target)["execution_state"],
            "outcome_unknown"
        );
    }
    let check = |raw: &[u8]| Receipt::checked_result(raw, "1.5");
    assert_eq!(
        check(br#"{"outcome":"observed","speed":1.5}"#)["observed"],
        true
    );
    assert_eq!(
        check(br#"{"outcome":"accepted"}"#)["desktop_acknowledged"],
        true
    );
    for raw in [
        &b""[..],
        br#"{"outcome":"observed","speed":1}"#,
        br#"{"outcome":"accepted"}"#,
    ] {
        assert_eq!(check(raw)["execution_state"], "outcome_unknown");
    }
}

#[test]
fn seek_checks_position_and_motion() {
    assert!(at_position(0, 0, "paused"));
    assert!(at_position(u32::MAX, u32::MAX, "playing"));
    assert!(!at_position(43000, 42900, "playing"));
    assert!(!at_position(43000, 43000, "buffering"));
    let data = br#"{"outcome":"position","position_ms":43100,"state":"playing"}"#;
    assert_eq!(
        Receipt::checked_seek(data, Seek::Milliseconds(43000))["observed"],
        true
    );
    assert_eq!(
        Receipt::checked_seek(data, Seek::Milliseconds(44000))["execution_state"],
        "outcome_unknown"
    );
    assert!(!at_position(43000, 43100, "paused"));
}

#[test]
fn percent_seek_checks_duration_and_media_position() {
    assert_eq!(Seek::Percent(50).target(Some(u32::MAX)), Some(u32::MAX / 2));
    assert_eq!(Seek::Percent(100).target(Some(u32::MAX)), Some(u32::MAX));
    assert_eq!(Seek::Percent(101).target(Some(1000)), None);
    assert_eq!(Seek::Percent(0).target(Some(0)), None);
    let seek = Seek::Percent(50);
    let valid =
        br#"{"outcome":"position","position_ms":108000,"state":"paused","duration_ms":216001}"#;
    assert_eq!(Receipt::checked_seek(valid, seek)["observed"], true);
    for raw in [
        &br#"{"outcome":"position","position_ms":108000,"state":"paused"}"#[..],
        br#"{"outcome":"position","position_ms":108000,"state":"playing","duration_ms":240000}"#,
        br#"{"outcome":"position","position_ms":108000,"state":"buffering","duration_ms":216000}"#,
        br#"{"outcome":"position","position_ms":0,"state":"paused","duration_ms":0}"#,
    ] {
        assert_eq!(
            Receipt::checked_seek(raw, seek)["execution_state"],
            "outcome_unknown"
        );
    }
}
