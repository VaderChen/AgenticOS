//! 終端機分頁排序的桌面回執。CLI 與本機 Agent 使用相同的結果分類。
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};

#[derive(Clone, Copy, Debug, Deserialize, Serialize, PartialEq, Eq)]
#[serde(rename_all = "snake_case")]
pub enum PlacementOutcome {
    Acknowledged,
    TabNotFound,
    PositionOutOfRange,
    PaneNotFound,
    Rejected,
    NotDispatched,
    OutcomeUnknown,
}

#[derive(Debug, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct PlacementReceipt {
    pub tab_id: u32,
    pub position: u8,
    pub outcome: PlacementOutcome,
}

impl PlacementReceipt {
    // 不接受其他分頁、其他位置、舊版或不完整的回執。
    pub(crate) fn checked_result(input: &[u8], id: &str, slot: &str) -> Value {
        let outcome = serde_json::from_slice::<Self>(input)
            .ok()
            .filter(|r| r.tab_id.to_string() == id && r.position.to_string() == slot)
            .map_or(PlacementOutcome::OutcomeUnknown, |r| r.outcome);
        outcome.result(json!({"tab_id":id, "position":slot}))
    }
}

#[derive(Debug, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct FocusReceipt {
    pub tab_id: Value,
    pub pane: String,
    pub outcome: PlacementOutcome,
}

impl FocusReceipt {
    pub fn target(id: &str) -> Option<Value> {
        match id {
            "first" | "last" | "next" | "previous" => Some(json!(id)),
            _ => id.parse::<u32>().ok().filter(|n| *n > 0 && n.to_string() == id).map(|n| json!(n)),
        }
    }

    pub(crate) fn checked_result(input: &[u8], id: &str, pane: &str) -> Value {
        let outcome = serde_json::from_slice::<Self>(input)
            .ok()
            .filter(|r| Self::target(id).as_ref() == Some(&r.tab_id) && r.pane == pane)
            .map_or(PlacementOutcome::OutcomeUnknown, |r| r.outcome);
        outcome.result(json!({"tab_id":id, "pane":pane}))
    }
}

impl PlacementOutcome {
    fn result(self, mut result: Value) -> Value {
        use PlacementOutcome::*;
        match self {
            Acknowledged => result["desktop_acknowledged"] = json!(true),
            NotDispatched => {
                result["error"] = json!("terminal_tab_request_not_dispatched");
                result["execution_state"] = json!("not_dispatched");
                result["dispatched"] = json!(false);
            }
            OutcomeUnknown => {
                result["error"] = json!("terminal_tab_request_unconfirmed");
                result["execution_state"] = json!("outcome_unknown");
            }
            TabNotFound | PositionOutOfRange | PaneNotFound | Rejected => {
                result["error"] = json!("terminal_tab_request_rejected");
                result["dispatched"] = json!(true);
                result["reason"] = json!(self);
            }
        }
        result
    }
}

#[test]
fn terminal_place_tab_validates_receipt_identity_and_delivery() {
    use PlacementOutcome::*;
    let check = |outcome| {
        let receipt = PlacementReceipt {
            tab_id: 7,
            position: 2,
            outcome,
        };
        PlacementReceipt::checked_result(&serde_json::to_vec(&receipt).unwrap(), "7", "2")
    };
    assert_eq!(check(Acknowledged)["desktop_acknowledged"], true);
    assert_eq!(check(NotDispatched)["dispatched"], false);
    assert_eq!(check(OutcomeUnknown)["execution_state"], "outcome_unknown");
    for reason in [TabNotFound, PositionOutOfRange, Rejected] {
        let reply = check(reason);
        assert_eq!(reply["error"], "terminal_tab_request_rejected");
        assert_eq!(reply["reason"], json!(reason));
        assert_eq!(reply["dispatched"], true);
    }
    for input in [
        "",
        r#"{"tab_id":8,"position":2,"outcome":"acknowledged"}"#,
        r#"{"tab_id":7,"position":1,"outcome":"acknowledged"}"#,
        r#"{"tab_id":7,"position":2,"outcome":"invalid"}"#,
        r#"{"tab_id":7,"position":2,"outcome":"acknowledged","error":"conflict"}"#,
    ] {
        let reply = PlacementReceipt::checked_result(input.as_bytes(), "7", "2");
        assert_eq!(reply["execution_state"], "outcome_unknown");
        assert!(reply.get("desktop_acknowledged").is_none());
    }
}

#[test]
fn terminal_focus_checks_tab_and_pane() {
    let response = br#"{"tab_id":3,"pane":"2","outcome":"acknowledged"}"#;
    assert_eq!(FocusReceipt::checked_result(response,"3","2")["desktop_acknowledged"], true);
    for (id,pane) in [("3","keep"), ("3","1"), ("4","2")] {
        assert_eq!(FocusReceipt::checked_result(response,id,pane)["execution_state"], "outcome_unknown");
    }
    assert_eq!(FocusReceipt::checked_result(
        br#"{"tab_id":3,"position":2,"outcome":"acknowledged"}"#,"3","2"
    )["execution_state"], "outcome_unknown");
}
