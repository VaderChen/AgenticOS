//! 全螢幕請求只在桌面回報指定狀態時確認成功。
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};

pub const MODES: [&str; 2] = ["off", "on"];

pub fn request(mode: &str) -> Option<[u8; 3]> {
    Some([
        b'@',
        b'F',
        b'0' + MODES.iter().position(|&v| v == mode)? as u8,
    ])
}

#[derive(Serialize, Deserialize, Debug, PartialEq)]
#[serde(tag = "outcome", rename_all = "snake_case", deny_unknown_fields)]
pub enum Receipt {
    Acknowledged { fullscreen: bool },
    Rejected {},
    NotDispatched {},
    OutcomeUnknown {},
}

impl Receipt {
    pub fn from_reply(data: &[u8], target: &str) -> Self {
        match data {
            [0, 1, state @ 0..=1] if MODES[*state as usize] == target => Self::Acknowledged {
                fullscreen: *state == 1,
            },
            [4] | [12] => Self::Rejected {},
            _ => Self::OutcomeUnknown {},
        }
    }

    pub(crate) fn checked_result(bytes: &[u8], target: &str) -> Value {
        match serde_json::from_slice::<Self>(bytes) {
            Ok(Self::Acknowledged { fullscreen }) if MODES[fullscreen as usize] == target => {
                json!({"desktop_acknowledged":true,"fullscreen":fullscreen})
            }
            Ok(Self::Rejected {}) => {
                json!({"error":"media_fullscreen_request_rejected","dispatched":true})
            }
            Ok(Self::NotDispatched {}) => {
                json!({"error":"media_fullscreen_not_dispatched","execution_state":"not_dispatched","dispatched":false})
            }
            _ => {
                json!({"error":"media_fullscreen_request_unconfirmed","execution_state":"outcome_unknown"})
            }
        }
    }
}

#[test]
fn media_fullscreen_verifies_both_reply_boundaries() {
    assert_eq!(request("toggle"), None);
    for (target, state) in [("on", 1), ("off", 0)] {
        assert_eq!(request(target), Some([b'@', b'F', b'0' + state]));
        let data = serde_json::to_vec(&Receipt::from_reply(&[0, 1, state], target)).unwrap();
        assert_eq!(
            Receipt::checked_result(&data, target)["fullscreen"],
            state == 1
        );
        assert_eq!(
            Receipt::checked_result(&data, MODES[1 - state as usize])["execution_state"],
            "outcome_unknown"
        );
        for raw in [
            &[][..],
            &[0, 1],
            &[0, 1, 2],
            &[0, 1, 1 - state],
            &[0, 1, state, 0],
            &[4, 0],
        ] {
            assert_eq!(Receipt::from_reply(raw, target), Receipt::OutcomeUnknown {});
        }
    }
    for code in [4, 12] {
        assert_eq!(Receipt::from_reply(&[code], "on"), Receipt::Rejected {});
    }
    for bad in [
        r#"{"outcome":"acknowledged","fullscreen":true,"other":1}"#,
        r#"{"outcome":"acknowledged"}"#,
    ] {
        assert_eq!(
            Receipt::checked_result(bad.as_bytes(), "on")["execution_state"],
            "outcome_unknown"
        );
    }
}
