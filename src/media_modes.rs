//! 隨機與重複模式共用一筆桌面請求。只接受和指定目標相符的回覆。
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};

pub const SHUFFLE: [&str; 2] = ["off", "on"];
pub const REPEAT: [&str; 3] = ["off", "all", "one"];

fn encode(value: &str, choices: &[&str]) -> Option<u8> {
    match value {
        "keep" => Some(b'='),
        _ => Some(b'0' + choices.iter().position(|&v| v == value)? as u8),
    }
}

pub fn request(shuffle: &str, repeat: &str) -> Option<[u8; 4]> {
    if (shuffle, repeat) == ("keep", "keep") {
        return None;
    }
    Some([
        b'@',
        b'M',
        encode(shuffle, &SHUFFLE)?,
        encode(repeat, &REPEAT)?,
    ])
}

#[derive(Serialize, Deserialize, Debug, PartialEq)]
#[serde(tag = "outcome", rename_all = "snake_case", deny_unknown_fields)]
pub enum Receipt {
    Acknowledged { shuffle: bool, repeat: String },
    Rejected {},
    NotDispatched {},
    OutcomeUnknown {},
}

impl Receipt {
    fn verified(self, s: &str, r: &str) -> Self {
        if let Self::Acknowledged {
            shuffle,
            ref repeat,
        } = self
        {
            if !REPEAT.contains(&repeat.as_str())
                || (r != "keep" && repeat != r)
                || (s != "keep" && SHUFFLE[shuffle as usize] != s)
                || request(s, r).is_none()
            {
                return Self::OutcomeUnknown {};
            }
        }
        self
    }

    pub fn from_reply(data: &[u8], s: &str, r: &str) -> Self {
        match data {
            [0, 1, shuffle @ 0..=1, repeat @ 0..=2] => Self::Acknowledged {
                shuffle: *shuffle == 1,
                repeat: REPEAT[*repeat as usize].into(),
            }
            .verified(s, r),
            [4] | [6] | [8] => Self::Rejected {},
            _ => Self::OutcomeUnknown {},
        }
    }

    pub(crate) fn checked_result(bytes: &[u8], s: &str, r: &str) -> Value {
        match serde_json::from_slice::<Self>(bytes)
            .unwrap_or(Self::OutcomeUnknown {})
            .verified(s, r)
        {
            Self::Acknowledged { shuffle, repeat } => {
                json!({"desktop_acknowledged":true,"shuffle":shuffle,"repeat":repeat})
            }
            Self::Rejected {} => json!({"error":"media_modes_request_rejected","dispatched":true}),
            Self::NotDispatched {} => {
                json!({"error":"media_modes_not_dispatched","execution_state":"not_dispatched","dispatched":false})
            }
            Self::OutcomeUnknown {} => {
                json!({"error":"media_modes_request_unconfirmed","execution_state":"outcome_unknown"})
            }
        }
    }
}

#[test]
fn media_modes_validates_targets_and_both_receipts() {
    assert_eq!(request("keep", "one"), Some(*b"@M=2"));
    assert_eq!(request("on", "keep"), Some(*b"@M1="));
    for (s, r) in [("keep", "keep"), ("off", "unknown"), ("toggle", "one")] {
        assert_eq!(request(s, r), None);
    }
    for data in [
        &[][..],
        &[0, 1, 1],
        &[0, 1, 2, 1],
        &[0, 1, 1, 3],
        &[0, 1, 0, 1],
        &[0, 1, 1, 1, 0],
    ] {
        assert_eq!(
            Receipt::from_reply(data, "on", "all"),
            Receipt::OutcomeUnknown {}
        );
    }
    let bytes = serde_json::to_vec(&Receipt::from_reply(&[0, 1, 1, 2], "on", "one")).unwrap();
    assert_eq!(
        Receipt::checked_result(&bytes, "keep", "one")["desktop_acknowledged"],
        true
    );
    assert_eq!(
        Receipt::checked_result(&bytes, "on", "off")["execution_state"],
        "outcome_unknown"
    );
    assert_eq!(
        Receipt::checked_result(
            br#"{"outcome":"acknowledged","shuffle":true,"repeat":"bad"}"#,
            "on",
            "keep"
        )["execution_state"],
        "outcome_unknown"
    );
}
