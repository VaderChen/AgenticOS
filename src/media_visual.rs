//! 原生播放器的偏好設定與桌面回覆。
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};

pub const MODES: [&str; 4] = ["spectrum", "waveform", "both", "cover"];
pub fn request(mode: &str, colors: &str) -> Option<[u8; 4]> {
    let visual = match mode {
        "keep" => b'=',
        _ => b'0' + MODES.iter().position(|&v| v == mode)? as u8,
    };
    let cycle = match colors {
        "keep" if mode != "keep" => b'=',
        "on" => b'+',
        "off" => b'-',
        _ => return None,
    };
    Some([b'@', b'W', visual, cycle])
}

#[derive(Serialize, Deserialize, Debug)]
#[serde(tag = "outcome", rename_all = "snake_case", deny_unknown_fields)]
pub enum Receipt {
    Acknowledged { visual: String, colors: bool },
    Rejected {},
    NotDispatched {},
    OutcomeUnknown {},
}

impl Receipt {
    pub fn from_reply(data: &[u8]) -> Self {
        match data {
            [0, 1, mode, colors @ 0..=1] if (*mode as usize) < MODES.len() => Self::Acknowledged {
                visual: MODES[*mode as usize].into(),
                colors: *colors == 1,
            },
            [4] => Self::Rejected {},
            _ => Self::OutcomeUnknown {},
        }
    }

    pub(crate) fn checked_result(bytes: &[u8], mode: &str, colors: &str) -> Value {
        match serde_json::from_slice::<Self>(bytes) {
            Ok(Self::Acknowledged {
                visual,
                colors: active,
            }) if MODES.contains(&visual.as_str())
                && (mode == "keep" || mode == visual)
                && (colors == "keep" || colors == if active { "on" } else { "off" }) =>
            {
                json!({"desktop_acknowledged":true, "visual":visual,"colors":active})
            }
            Ok(Self::Rejected {}) => {
                json!({"error":"media_visual_request_rejected","dispatched":true})
            }
            Ok(Self::NotDispatched {}) => {
                json!({"error":"media_visual_not_dispatched","execution_state":"not_dispatched","dispatched":false})
            }
            _ => {
                json!({"error":"media_visual_request_unconfirmed","execution_state":"outcome_unknown"})
            }
        }
    }
}

#[test]
fn media_visual_validates_inputs_and_replies() {
    assert_eq!(request("keep", "on"), Some(*b"@W=+"));
    assert_eq!(request("cover", "keep"), Some(*b"@W3="));
    assert_eq!(request("both", "off"), Some(*b"@W2-"));
    for pair in [("keep", "keep"), ("unknown", "off"), ("cover", "toggle")] {
        assert_eq!(request(pair.0, pair.1), None);
    }
    let check = |raw: &[u8]| {
        Receipt::checked_result(
            &serde_json::to_vec(&Receipt::from_reply(raw)).unwrap(),
            "both",
            "off",
        )
    };
    assert_eq!(check(&[0, 1, 2, 0])["desktop_acknowledged"], true);
    assert_eq!(check(&[4])["error"], "media_visual_request_rejected");
    for raw in [
        &[][..],
        &[0],
        &[0, 1, 2, 1],
        &[0, 1, 1, 0],
        &[0, 1, 4, 0],
        &[0, 1, 2, 0, 0],
        &[0, 2, 2, 0],
    ] {
        assert_eq!(check(raw)["execution_state"], "outcome_unknown");
    }
}
