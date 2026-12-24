//! 使用與桌面 CLI 相同的時間與重複規則，僅回傳已核對的目標鬧鐘。
use crate::desktop::timer_control::{Receipt, skipped, valid_title};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};

#[derive(Debug, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct AlarmReading {
    pub id: u64,
    pub time: String,
    pub weekdays: Vec<String>,
    pub enabled: bool,
    pub next_unix_seconds: Option<u64>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub skipped_unix_seconds: Option<u64>,
    pub snoozed_until_unix_seconds: Option<u64>,
    pub ringing: bool,
    pub title: String,
}

pub const ALARM_DAYS: [&str; 7] = ["sun", "mon", "tue", "wed", "thu", "fri", "sat"];

pub fn clock_minutes(time: &str) -> anyhow::Result<u16> {
    use anyhow::{Context, ensure};
    let (hour, minute) = time.split_once(':').context("時間格式為 HH:MM")?;
    ensure!(
        [hour, minute]
            .iter()
            .all(|part| part.len() == 2 && part.bytes().all(|b| b.is_ascii_digit())),
        "時間格式為 HH:MM"
    );
    let (hour, minute) = (hour.parse::<u16>()?, minute.parse::<u16>()?);
    ensure!(hour < 24 && minute < 60, "時間超出範圍");
    Ok(hour * 60 + minute)
}

pub fn alarm_schedule(time: &str, repeat: &str) -> anyhow::Result<(u16, u8)> {
    use anyhow::Context;
    let minute = clock_minutes(time)?;
    let weekdays = match repeat {
        "once" => 0,
        "daily" => 127,
        "weekdays" => 62,
        "weekends" => 65,
        list => {
            let mut mask = 0;
            for day in list.split(',') {
                let index = ALARM_DAYS
                    .iter()
                    .position(|value| *value == day)
                    .context("請指定 once、daily、weekdays、weekends 或以逗號分隔的星期")?;
                mask |= 1 << index;
            }
            mask
        }
    };
    Ok((minute, weekdays))
}

pub const ACTIONS: [&str; 11] = [
    "skip", "unskip", "enable", "disable", "remove", "snooze", "dismiss",
    "snooze-5", "snooze-15", "snooze-30", "cancel-snooze",
];

pub(crate) struct Request<'a> {
    pub action: &'a str,
    pub id: &'a str,
    pub time: &'a str,
    pub repeat: &'a str,
    pub title: &'a str,
}

pub(crate) fn unknown() -> Value {
    json!({"error":"desktop_alarm_request_unconfirmed","execution_state":"outcome_unknown",
        "hint":"請先用 desktop_alarms 核對目前排程及響鈴狀態，勿直接重送。"})
}

impl Request<'_> {
    pub fn valid(&self) -> bool {
        let valid_id = self
            .id
            .parse::<u64>()
            .is_ok_and(|id| id > 0 && id.to_string() == self.id);
        match self.action {
            "add" | "edit" => {
                (if self.action == "add" {
                    self.id.is_empty()
                } else {
                    valid_id
                }) && valid_title(self.title)
                    && self.repeat.len() <= 32
                    && alarm_schedule(self.time, self.repeat).is_ok()
            }
            _ => {
                valid_id
                    && ACTIONS.contains(&self.action)
                    && self.time.is_empty()
                    && self.repeat.is_empty()
                    && self.title.is_empty()
            }
        }
    }

    pub fn checked(&self, data: &[u8]) -> Value {
        let rows = match serde_json::from_slice::<Receipt<AlarmReading>>(data) {
            Ok(Receipt::Applied(list)) => list,
            Ok(Receipt::NotDispatched) => return skipped("desktop_alarm_unavailable"),
            Ok(Receipt::Rejected(reason)) => {
                return json!({"error":"desktop_alarm_rejected","reason":reason,"dispatched":true});
            }
            Err(_) => return unknown(),
        };
        let mut prev = 0;
        if rows.len() > 12
            || !rows.iter().all(|r| {
                let valid = r.id > prev
                    && clock_minutes(&r.time).is_ok()
                    && valid_title(&r.title)
                    && r.enabled == r.next_unix_seconds.is_some()
                    && r.next_unix_seconds != Some(0)
                    && r.skipped_unix_seconds.is_none_or(|at| at > 0 && Some(at) < r.next_unix_seconds
                        && !r.weekdays.is_empty() && !r.ringing && r.snoozed_until_unix_seconds.is_none())
                    && r.snoozed_until_unix_seconds != Some(0)
                    && !(r.ringing && r.snoozed_until_unix_seconds.is_some());
                prev = r.id;
                valid
            })
        {
            return unknown();
        }
        let id = self.id.parse::<u64>().ok();
        let target = if self.action == "add" {
            rows.last()
        } else {
            rows.iter().find(|r| Some(r.id) == id)
        };
        if self.action == "remove" && target.is_none() && id.is_some() {
            return json!({"execution_state":"state_verified","action":"remove","id":id,"removed":true});
        }
        let Some(alarm) = target else {
            return unknown();
        };
        let snoozing = matches!(self.action, "snooze" | "snooze-5" | "snooze-15" | "snooze-30");
        if alarm.ringing
            || (alarm.snoozed_until_unix_seconds.is_some() != snoozing)
        {
            return unknown();
        }
        let verified = match self.action {
            "add" | "edit" => {
                let Ok((_, mask)) = alarm_schedule(self.time, self.repeat) else {
                    return unknown();
                };
                let expected = ALARM_DAYS
                    .iter()
                    .enumerate()
                    .filter_map(|(i, d)| (mask & (1 << i) != 0).then_some(*d));
                (self.action == "edit" || alarm.enabled)
                    && alarm.time == self.time
                    && alarm.title == self.title
                    && expected.eq(alarm.weekdays.iter().map(String::as_str))
            }
            "skip" => alarm.skipped_unix_seconds.is_some(),
            "unskip" => alarm.enabled && !alarm.weekdays.is_empty() && alarm.skipped_unix_seconds.is_none(),
            "enable" => alarm.enabled,
            "disable" => !alarm.enabled,
            "dismiss" | "cancel-snooze" => true,
            _ if snoozing => true,
            _ => false,
        };
        if !verified {
            return unknown();
        }
        json!({"execution_state":"state_verified","action":self.action,"id":alarm.id,"alarm":alarm})
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn verify_alarm_target() {
        let mut request = Request {
            action: "add",
            id: "",
            time: "08:30",
            repeat: "weekends",
            title: "--json",
        };
        assert!(request.valid());
        let row = |id, title: &str| {
            json!({"id":id,"time":"08:30","weekdays":["sun","sat"],"enabled":true,
            "next_unix_seconds":123,"snoozed_until_unix_seconds":null,"ringing":false,"title":title})
        };
        let receipt = json!({"applied":[row(1,"私人"),row(2,"--json")]}).to_string();
        let result = request.checked(receipt.as_bytes());
        assert_eq!(result["id"], 2);
        assert!(!result.to_string().contains("私人"));
        request.action = "edit";
        request.id = "0";
        assert!(!request.valid());
        request.id = "1";
        assert!(request.valid());
        for bytes in [receipt.as_bytes(), b"{"] {
            assert_eq!(request.checked(bytes)["execution_state"], "outcome_unknown");
        }
        request.repeat = "mon,abc";
        assert!(!request.valid());
        request.repeat = "once";
        request.time = "24:00";
        assert!(!request.valid());
    }
}
