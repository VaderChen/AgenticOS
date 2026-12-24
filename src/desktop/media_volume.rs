//! 播放器私有音量，桌面確認表示已接受設定，不代表音訊裝置實測值。
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};

pub fn request(value: &str) -> Option<[u8; 3]> {
    let code = match value {
        "mute" => 1,
        "unmute" => 102,
        _ => {
            let n = value.parse::<u8>().ok()?;
            if n > 100 || n.to_string() != value {
                return None;
            }
            n + 1
        }
    };
    Some([b'@', b'U', code])
}

pub fn matches_target(value: &str, volume: u8) -> bool {
    volume <= 100
        && request(value).is_some_and(|p| {
            if p[2] == 102 {
                volume > 0
            } else {
                p[2] == volume + 1
            }
        })
}

#[derive(Serialize, Deserialize, Debug, PartialEq)]
#[serde(tag = "outcome", rename_all = "snake_case", deny_unknown_fields)]
pub enum Receipt {
    Acknowledged { volume: u8 },
    Rejected {},
    NotDispatched {},
    OutcomeUnknown {},
}

impl Receipt {
    pub fn from_reply(data: &[u8], target: &str) -> Self {
        match data {
            [0, 1, n] if matches_target(target, *n) => Self::Acknowledged { volume: *n },
            [4] | [8] | [12] => Self::Rejected {},
            _ => Self::OutcomeUnknown {},
        }
    }
    pub fn checked_result(data: &[u8], target: &str) -> Value {
        match serde_json::from_slice::<Self>(data) {
            Ok(Self::Acknowledged { volume }) if matches_target(target, volume) => {
                json!({"desktop_acknowledged":true,"volume":volume,"muted":volume==0})
            }
            Ok(Self::Rejected {}) => {
                json!({"error":"media_volume_request_rejected","dispatched":true})
            }
            Ok(Self::NotDispatched {}) => {
                json!({"error":"media_volume_not_dispatched","execution_state":"not_dispatched","dispatched":false})
            }
            _ => {
                json!({"error":"media_volume_request_unconfirmed","execution_state":"outcome_unknown"})
            }
        }
    }
}
#[test]
fn volume_receipt_bounds() {
    for n in 0..=100 {
        let target = n.to_string();
        assert_eq!(
            Receipt::from_reply(&[0, 1, n], &target),
            Receipt::Acknowledged { volume: n }
        );
    }
    for v in ["-1", "01", "+2", "101", "toggle", ""] {
        assert!(request(v).is_none());
    }
    assert_eq!(
        Receipt::from_reply(&[0, 1, 0], "unmute"),
        Receipt::OutcomeUnknown {}
    );
    assert_eq!(
        Receipt::from_reply(&[0, 1, 1, 0], "1"),
        Receipt::OutcomeUnknown {}
    );
    assert_eq!(
        Receipt::checked_result(br#"{"outcome":"acknowledged","volume":255}"#, "unmute")["execution_state"],
        "outcome_unknown"
    );
}
