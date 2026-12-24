//! 桌面計時器只在已確認送達且狀態相符時回報成功。
pub mod presets;
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};

pub const GROUP_ACTIONS: [&str; 5] = ["pause-all", "resume-all", "reset-paused", "restart-finished", "clear-finished"];

pub const ACTIONS: [&str; 8] = ["duplicate", "pause", "resume", "reset", "restart", "add-minute", "subtract-minute", "cancel"];

#[derive(Debug, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Reading {
    pub id: u64,
    pub duration_seconds: u32,
    pub remaining_ms: u64,
    pub state: String,
    pub title: String,
}

#[derive(Debug, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum Receipt<T = Reading> {
    NotDispatched,
    Rejected(String),
    Applied(Vec<T>),
}

pub fn valid_title(title: &str) -> bool {
    title.len() <= 80 && !title.chars().any(char::is_control)
}

pub(crate) fn skipped(reason: &str) -> Value {
    json!({"error":reason,"dispatched":false,"execution_state":"not_dispatched"})
}

pub(crate) fn unknown() -> Value {
    json!({"error":"desktop_timer_request_unconfirmed","execution_state":"outcome_unknown",
        "hint":"請用 desktop_timers 核對現況，未確認前勿重送。"})
}

pub(crate) fn valid(action: &str, value: &str, title: &str) -> bool {
    let Ok(n) = value.parse::<u64>() else {
        return false;
    };
    n > 0
        && n.to_string() == value
        && if action == "start" {
            n <= 86400 && valid_title(title)
        } else if action == "rename" {
            valid_title(title)
        } else {
            ACTIONS.contains(&action) && title.is_empty()
        }
}

pub(crate) fn checked(data: &[u8], action: &str, value: &str, title: &str) -> Value {
    let readings = match serde_json::from_slice::<Receipt>(data) {
        Ok(Receipt::Applied(list)) => list,
        Ok(Receipt::NotDispatched) => return skipped("desktop_timer_unavailable"),
        Ok(Receipt::Rejected(reason)) => {
            return json!({"error":"desktop_timer_rejected","reason":reason,"dispatched":true});
        }
        Err(_) => return unknown(),
    };

    // 桌面依遞增 ID 附加新項目。只把目標項目交給呼叫端。
    let mut prev = 0;
    if readings.len() > 8
        || !readings.iter().all(|r| {
            let ok = r.id > prev
                && (1..=86400).contains(&r.duration_seconds)
                && r.remaining_ms <= u64::from(r.duration_seconds) * 1000
                && match r.state.as_str() {
                    "paused" | "running" => r.remaining_ms > 0,
                    "finished" => r.remaining_ms == 0,
                    _ => false,
                };
            prev = r.id;
            ok
        })
    {
        return unknown();
    }
    if GROUP_ACTIONS.contains(&action) {
        if readings.iter().any(|timer| match action {
            "pause-all" => timer.state == "running",
            "resume-all" => timer.state == "paused",
            "reset-paused" => timer.state == "paused"
                && timer.remaining_ms != u64::from(timer.duration_seconds) * 1000,
            "restart-finished" | "clear-finished" => timer.state == "finished",
            _ => true,
        }) {
            return unknown();
        }
        let count = |state: &str| readings.iter().filter(|timer| timer.state == state).count();
        return json!({"execution_state":"state_verified","action":action,
            "running":count("running"),"paused":count("paused"),"finished":count("finished")});
    }
    let Ok(n) = value.parse::<u64>() else { return unknown() };
    if action == "duplicate" {
        let Some(source) = readings.iter().find(|r| r.id == n) else { return unknown() };
        let Some(copy) = readings.last() else { return unknown() };
        if copy.id <= n || copy.title != source.title || copy.duration_seconds != source.duration_seconds
            || copy.state == "paused" {
            return unknown();
        }
        return json!({"execution_state":"state_verified","action":action,"source_id":n,"id":copy.id,"timer":copy});
    }
    let target = if action == "start" {
        readings.last()
    } else {
        readings.iter().find(|r| r.id == n)
    };
    if action == "cancel" && target.is_none() {
        return json!({"execution_state":"state_verified","action":action,"id":n,"removed":true});
    }
    let Some(timer) = target else {
        return unknown();
    };
    let verified = match action {
        "rename" => timer.title == title,
        "start" => {
            timer.title == title
                && u64::from(timer.duration_seconds) == n
                && timer.state != "paused"
        }
        "add-minute" => timer.duration_seconds > 60 && timer.remaining_ms > 0,
        "subtract-minute" => timer.duration_seconds <= 86400 - 60 && timer.remaining_ms > 0,
        "reset" => timer.state == "paused"
            && timer.remaining_ms == u64::from(timer.duration_seconds) * 1000,
        "pause" => timer.state == "paused",
        "resume" | "restart" => timer.state != "paused",
        _ => false,
    };
    if !verified {
        return unknown();
    }
    json!({"execution_state":"state_verified","action":action,"id":timer.id,"timer":timer})
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn reset_requires_full_paused_duration() {
        for (state, ms, ok) in [("paused", 90000, true), ("running", 90000, false),
                                ("paused", 89999, false), ("finished", 0, false)] {
            let data = json!({"applied":[{"id":2,"duration_seconds":90,"remaining_ms":ms,
                "state":state,"title":"泡茶"}]});
            let reply = checked(&serde_json::to_vec(&data).unwrap(), "reset", "2", "");
            assert_eq!(reply["execution_state"] == "state_verified", ok);
        }
    }
    #[test]
    fn duplicate_requires_distinct_matching_countdown() {
        let data = br#"{"applied":[{"id":2,"title":"tea","duration_seconds":30,"remaining_ms":12000,"state":"paused"},{"id":7,"title":"tea","duration_seconds":30,"remaining_ms":29999,"state":"running"}]}"#;
        let copy = checked(data, "duplicate", "2", "");
        assert_eq!(copy["source_id"], 2);
        assert_eq!(copy["id"], 7);
        assert_eq!(checked(data, "duplicate", "7", ""), unknown());
        assert_eq!(checked(data, "duplicate", "1", ""), unknown());
        for (field, value) in [("title",json!("other")), ("duration_seconds",json!(60)), ("state",json!("paused"))] {
            let mut invalid: Value = serde_json::from_slice(data).unwrap();
            invalid["applied"][1][field] = value;
            assert_eq!(checked(&serde_json::to_vec(&invalid).unwrap(), "duplicate", "2", ""), unknown());
        }
    }

    #[test]
    fn verify_identity_state_and_rejection() {
        let data=br#"{"applied":[{"id":3,"title":"hidden","duration_seconds":10,"remaining_ms":0,"state":"finished"},{"id":5,"title":"work","duration_seconds":30,"remaining_ms":29999,"state":"running"}]}"#;
        let started = checked(data, "start", "30", "work");
        assert_eq!(started["id"], 5);
        assert!(!started.to_string().contains("hidden"));
        for (action, value, title) in [
            ("start", "30", "other"),
            ("start", "15", "work"),
            ("add-minute", "5", ""),
            ("add-minute", "3", ""),
            ("pause", "5", ""),
            ("cancel", "5", ""),
            ("resume", "6", ""),
        ] {
            assert_eq!(checked(data, action, value, title), unknown());
        }
        assert_eq!(checked(data, "cancel", "4", "")["removed"], true);
        assert_eq!(checked(b"{}", "cancel", "4", ""), unknown());
        assert_eq!(
            checked(br#""not_dispatched""#, "pause", "4", "")["dispatched"],
            false
        );
        assert_eq!(
            checked(br#"{"rejected":"state"}"#, "pause", "4", "")["reason"],
            "state"
        );
        for value in ["0", "-1", "+2", "01", "86401"] {
            assert!(!valid("start", value, ""));
        }
        assert!(valid("start", "86400", &"a".repeat(80)));
        assert!(!valid("start", "10", &"日".repeat(27)));
        assert!(!valid("start", "10", "a\nb"));
        assert!(!valid("pause", "0", ""));
    }

    #[test]
    fn reset_paused_requires_full_duration_and_allows_finished() {
        let data = br#"{"applied":[{"id":1,"duration_seconds":90,"remaining_ms":90000,"state":"paused","title":""},{"id":2,"duration_seconds":30,"remaining_ms":0,"state":"finished","title":""}]}"#;
        let result = checked(data, "reset-paused", "", "");
        assert_eq!(result["paused"], 1);
        assert_eq!(result["finished"], 1);
        let stale = std::str::from_utf8(data).unwrap().replace("90000", "89999");
        assert_eq!(checked(stale.as_bytes(), "reset-paused", "", ""), unknown());
    }
}
