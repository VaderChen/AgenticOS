//! 原生播放器的倍速和播放狀態指令只送一次。桌面接受要求後，另外讀取引擎回報的實際值。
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
    Accepted {},
    NotDispatched {},
    Rejected {},
    OutcomeUnknown {},
}

impl Receipt {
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
