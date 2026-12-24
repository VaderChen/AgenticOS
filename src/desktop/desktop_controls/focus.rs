//! 單次計時沿用 v1。只有啟用四輪循環的桌面會回傳階段和輪次。
use anyhow::{Result, bail, ensure};
use serde_json::{Value, json};

pub const FOCUS_ACTIONS: [&str; 12] = [
    "start",
    "pause",
    "resume",
    "reset",
    "set-5",
    "set-15",
    "set-25",
    "set-45",
    "set-60",
    "cycle",
    "single",
    "skip-break",
];
const ROUNDS: u64 = 4;

pub fn decode_focus(body: &str, action: &str) -> Result<Value> {
    let fields: Vec<_> = body
        .strip_suffix('\n')
        .unwrap_or(body)
        .split('\t')
        .collect();
    let base = |state: &str, left: &str, total: &str| -> Result<Value> {
        Ok(
            json!({"state": state, "remaining_ms": left.parse::<u64>()?, "duration_ms": total.parse::<u64>()?}),
        )
    };
    let value = match fields.as_slice() {
        ["v1", state, left, total] => base(state, left, total)?,
        ["v2", state, left, total, phase, round, focus] => {
            let mut value = base(state, left, total)?;
            value["mode"] = json!("cycle");
            value["phase"] = json!(phase);
            value["round"] = json!(round.parse::<u64>()?);
            value["rounds"] = json!(ROUNDS);
            value["focus_ms"] = json!(focus.parse::<u64>()?);
            value
        }
        _ => bail!("番茄鐘回覆格式不符"),
    };
    ensure!(focus_confirmed(&value, action), "番茄鐘狀態未確認");
    Ok(value)
}

pub fn focus_confirmed(value: &Value, action: &str) -> bool {
    let (Some(state), Some(left), Some(duration)) = (
        value["state"].as_str(),
        value["remaining_ms"].as_u64(),
        value["duration_ms"].as_u64(),
    ) else {
        return false;
    };
    let cycle = value["mode"] == "cycle";
    let (phase, round, focus) = if cycle {
        let (Some(phase), Some(round), Some(focus)) = (
            value["phase"].as_str(),
            value["round"].as_u64(),
            value["focus_ms"].as_u64(),
        ) else {
            return false;
        };
        if value["rounds"] != ROUNDS || !(1..=ROUNDS).contains(&round) {
            return false;
        }
        let expected = match phase {
            "focus" => focus,
            "short_break" if round < ROUNDS => 5 * 60_000,
            "long_break" | "complete" if round == ROUNDS => 15 * 60_000,
            _ => return false,
        };
        if expected != duration || (state == "finished") != (phase == "complete") {
            return false;
        }
        (phase, round, focus)
    } else {
        if ["mode", "phase", "round", "rounds", "focus_ms"]
            .iter()
            .any(|k| value.get(k).is_some())
        {
            return false;
        }
        ("focus", 1, duration)
    };
    if ![5, 15, 25, 45, 60].iter().any(|m| focus == m * 60_000u64) || left > duration {
        return false;
    }
    let skipped = action == "skip-break" && cycle && phase == "focus" && round > 1 && left == focus;
    match state {
        "idle" => {
            phase == "focus"
                && round == 1
                && left == duration
                && match action {
                    "status" | "reset" => true,
                    "cycle" => cycle,
                    "single" => !cycle,
                    _ => {
                        FOCUS_ACTIONS.contains(&action)
                            && action
                                .strip_prefix("set-")
                                .and_then(|s| s.parse::<u64>().ok())
                                == Some(focus / 60_000)
                    }
                }
        }
        "running" => {
            left > 0
                && (matches!(action, "status" | "resume")
                    || skipped
                    || (action == "start" && phase == "focus" && round == 1))
        }
        "paused" => left > 0 && (matches!(action, "status" | "pause") || skipped),
        "finished" => left == 0 && (action == "status" || (cycle && action == "skip-break")),
        _ => false,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn single_and_cycle_replies_confirm_only_the_requested_action() {
        let single = decode_focus("v1\tidle\t1500000\t1500000\n", "single").unwrap();
        assert_eq!(single.as_object().unwrap().len(), 3);
        assert!(!focus_confirmed(&single, "cycle"));
        let idle =
            decode_focus("v2\tidle\t1500000\t1500000\tfocus\t1\t1500000\n", "cycle").unwrap();
        assert!(!focus_confirmed(&idle, "single"));
        assert!(focus_confirmed(&idle, "set-25"));
        assert!(!focus_confirmed(&idle, "set-5"));
        let pause = decode_focus(
            "v2\tpaused\t1039\t300000\tshort_break\t3\t1500000\n",
            "pause",
        )
        .unwrap();
        assert!(focus_confirmed(&pause, "status"));
        assert!(!focus_confirmed(&pause, "skip-break"));
        assert!(
            decode_focus(
                "v2\tpaused\t1500000\t1500000\tfocus\t4\t1500000\n",
                "skip-break"
            )
            .is_ok()
        );
        assert!(
            decode_focus(
                "v2\tfinished\t0\t900000\tcomplete\t4\t1500000\n",
                "skip-break"
            )
            .is_ok()
        );
    }

    #[test]
    fn rejects_inconsistent_focus_replies() {
        for text in [
            "v2\tidle\t1500000\t1500000\tfocus\t2\t1500000",
            "v2\trunning\t5000\t300000\tshort_break\t4\t1500000",
            "v2\trunning\t5000\t900000\tlong_break\t2\t1500000",
            "v2\trunning\t5000\t300000\tfocus\t0\t300000",
            "v2\tpaused\t300001\t300000\tshort_break\t1\t1500000",
            "v2\tpaused\t300000\t300000\tfocus\t1\t1500000",
            "v2\tfinished\t0\t900000\tlong_break\t4\t1500000",
            "v2\trunning\t1\t900000\tcomplete\t4\t1500000",
            "v1\tidle\t0\t0",
            "v1\tidle\t300000\t300000\t",
        ] {
            assert!(decode_focus(text, "status").is_err(), "{text}");
        }
    }
}
