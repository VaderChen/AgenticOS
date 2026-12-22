//! 常用倒數以固定格號存取。儲存與還原不回傳其他格的內容。
use super::valid_title;
#[cfg(any(target_os = "linux", test))]
use super::{Receipt, skipped};
use anyhow::{Context, ensure};
use serde::{Deserialize, Serialize};
#[cfg(any(target_os = "linux", test))]
use serde_json::{Value, json};

const DEFAULTS: [u32; 5] = [60, 180, 300, 600, 900];

#[derive(Debug, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Preset {
    pub slot: usize,
    pub duration_seconds: u32,
    pub custom: bool,
    pub title: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub timer_id: Option<u64>,
}

pub struct Request<'a> {
    action: &'a str,
    slot: usize,
    seconds: u32,
    title: &'a str,
}

fn positive(s: &str) -> Option<u32> {
    s.parse::<u32>()
        .ok()
        .filter(|n| *n > 0 && n.to_string() == s)
}

impl<'a> Request<'a> {
    pub fn parse<T: AsRef<str>>(args: &'a [T]) -> Option<Self> {
        let action = args.first()?.as_ref();
        let mut req = Self {
            action,
            slot: 0,
            seconds: 0,
            title: "",
        };
        if action == "presets" {
            return (args.len() == 1).then_some(req);
        }
        req.slot = positive(args.get(1)?.as_ref())? as usize;
        if req.slot > DEFAULTS.len() {
            return None;
        }
        match action {
            "save-preset" if matches!(args.len(), 3 | 4) => {
                req.seconds = positive(args[2].as_ref())?;
                req.title = args.get(3).map_or("", AsRef::as_ref);
                (req.seconds <= 86400 && valid_title(req.title)).then_some(req)
            }
            "start-preset" | "reset-preset" if args.len() == 2 => Some(req),
            _ => None,
        }
    }

    pub fn wire(&self) -> String {
        match self.action {
            "presets" => self.action.to_owned(),
            "save-preset" => format!(
                "{}\t{}\t{}\t{}",
                self.action, self.slot, self.seconds, self.title
            ),
            _ => format!("{}\t{}", self.action, self.slot),
        }
    }

    fn matches(&self, rows: &[Preset]) -> bool {
        let list = self.action == "presets";
        rows.len() == if list { DEFAULTS.len() } else { 1 }
            && rows.iter().enumerate().all(|(i, p)| {
                let slot = if list { i + 1 } else { self.slot };
                p.slot == slot
                    && (1..=86400).contains(&p.duration_seconds)
                    && valid_title(&p.title)
                    && (p.custom || p.title.is_empty() && p.duration_seconds == DEFAULTS[slot - 1])
                    && match self.action {
                        "start-preset" => p.timer_id.is_some_and(|id| id > 0),
                        "reset-preset" => p.timer_id.is_none() && !p.custom,
                        "save-preset" => {
                            p.timer_id.is_none()
                                && p.custom
                                && p.title == self.title
                                && p.duration_seconds == self.seconds
                        }
                        _ => p.timer_id.is_none(),
                    }
            })
    }

    pub fn rows<'s>(&self, lines: impl Iterator<Item = &'s str>) -> anyhow::Result<Vec<Preset>> {
        let mut rows = Vec::new();
        for line in lines {
            let mut parts = line.splitn(5, '\t');
            let mut field = || parts.next().context("常用時間欄位不足");
            let slot = field()?.parse()?;
            let duration_seconds = field()?.parse()?;
            let custom = field()?;
            ensure!(matches!(custom, "0" | "1"), "常用時間狀態有誤");
            let timer_id: u64 = field()?.parse()?;
            rows.push(Preset {
                slot,
                duration_seconds,
                custom: custom == "1",
                title: field()?.into(),
                timer_id: (timer_id != 0).then_some(timer_id),
            });
        }
        ensure!(self.matches(&rows), "桌面回覆與常用時間要求不一致");
        Ok(rows)
    }

    #[cfg(any(target_os = "linux", test))]
    pub(crate) fn unknown(&self) -> Value {
        if self.action == "start-preset" {
            return super::unknown();
        }
        json!({"error":"desktop_timer_preset_unconfirmed","execution_state":"outcome_unknown",
               "hint":"請先用 desktop_timer_presets 核對常用時間，勿直接重送。"})
    }

    #[cfg(any(target_os = "linux", test))]
    pub(crate) fn checked(&self, data: &[u8]) -> Value {
        match serde_json::from_slice::<Receipt<Preset>>(data) {
            Ok(Receipt::NotDispatched) => skipped("desktop_timer_unavailable"),
            Ok(Receipt::Rejected(reason)) => {
                json!({"error":"desktop_timer_rejected","reason":reason,"dispatched":true})
            }
            Ok(Receipt::Applied(rows)) if self.matches(&rows) => {
                if self.action == "presets" {
                    return json!(rows);
                }
                json!({"action":self.action,"execution_state":"state_verified","preset":rows[0]})
            }
            _ => self.unknown(),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn saving_rejects_invalid_fields_and_does_not_accept_another_slot() {
        for args in [
            ["save-preset", "0", "1", ""],
            ["save-preset", "6", "1", ""],
            ["save-preset", "3", "086", ""],
            ["save-preset", "4", "86401", ""],
            ["save-preset", "5", "90", "換\n行"],
            ["save-preset", "1", "90", "隔\t開"],
        ] {
            assert!(Request::parse(&args).is_none());
        }
        let req = Request::parse(&["save-preset", "5", "91", "泡茶"]).unwrap();
        assert_eq!(req.wire(), "save-preset\t5\t91\t泡茶");
        let rows = req.rows(["5\t91\t1\t0\t泡茶"].into_iter()).unwrap();
        let data = serde_json::to_vec(&Receipt::Applied(rows)).unwrap();
        assert_eq!(req.checked(&data)["execution_state"], "state_verified");
        for line in [
            "4\t91\t1\t0\t泡茶",
            "5\t91\t1\t0\t其他",
            "5\t91\t1\t9\t泡茶",
            "5\t91\t0\t0\t泡茶",
        ] {
            assert!(req.rows([line].into_iter()).is_err());
        }
        assert_eq!(req.checked(b"{"), req.unknown());
    }

    #[test]
    fn starting_requires_new_id_and_reset_requires_the_default() {
        let req = Request::parse(&["start-preset", "3"]).unwrap();
        let reset = Request::parse(&["reset-preset", "3"]).unwrap();
        let restored = "3\t300\t0\t0\t";
        assert!(req.rows([restored].into_iter()).is_err());
        assert!(req.rows(["3\t300\t0\t8\t"].into_iter()).is_ok());
        assert!(reset.rows([restored].into_iter()).is_ok());
        assert!(reset.rows(["3\t301\t0\t0\t"].into_iter()).is_err());
        assert!(reset.rows(["3\t300\t1\t0\t"].into_iter()).is_err());
        assert!(
            Request::parse(&["presets"])
                .unwrap()
                .rows([restored].into_iter())
                .is_err()
        );
        assert_eq!(req.checked(b"{}")["execution_state"], "outcome_unknown");
    }
}
