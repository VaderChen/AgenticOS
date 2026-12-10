//! 前景對話與終端機共用的計畫證據查詢。
use super::{
    EVIDENCE_PAGE_BYTES, Inspection, Plan, PlanSnapshot, Reading, Step, digest_reading,
    evidence_label, evidence_reference, evidence_state, staged_readings, step_inspection,
};
use anyhow::{Context, Result, bail, ensure};
use serde_json::{Value, json};
use sha2::{Digest, Sha256};
use std::{io, path::PathBuf};

const USAGE: &str = "用法  agenticos --plan-evidence 計畫ID[:步驟[:證據]] [--offset 位元組] [--data-dir 目錄]\n\
  以 JSON 列出步驟或證據。步驟和已保存的證據序號從 1 開始。\n\
  可貼上桌面複製的參照，或沿用 reference 與 next_offset 續讀。";

struct Target<'a> {
    id: &'a str,
    step: Option<usize>,
    reading: Option<&'a str>,
}

impl<'a> Target<'a> {
    fn parse(text: &'a str) -> Result<Self> {
        let mut fields = text.trim().splitn(3, ':');
        let id = fields.next().unwrap_or_default();
        ensure!(
            !id.is_empty()
                && id.len() <= 64
                && id
                    .bytes()
                    .all(|byte| byte.is_ascii_alphanumeric() || matches!(byte, b'-' | b'_')),
            crate::fault("invalid_plan_evidence_reference")
        );
        let step = fields
            .next()
            .map(|field| {
                field
                    .parse::<usize>()
                    .ok()
                    .filter(|&n| n > 0)
                    .ok_or_else(|| crate::fault("invalid_evidence_step"))
            })
            .transpose()?;
        let reading = fields.next();
        if let Some(reference) = reading {
            ensure!(
                matches!(reference, "result" | "checkpoint")
                    || reference_number(reference).is_some()
                    || hash_reference(reference, 'r')
                    || hash_reference(reference, 'c'),
                crate::fault("invalid_plan_evidence_reference")
            );
        }
        Ok(Self { id, step, reading })
    }

    fn read(&self, plan: &Plan, offset: usize) -> Result<Value> {
        let Some(number) = self.step else {
            ensure!(offset == 0, crate::fault("invalid_evidence_offset"));
            let steps: Vec<_> = plan.steps.iter().enumerate().map(|(i, step)| json!({
                "step":i+1, "title":evidence_label(&step.title, 256),
                "reference":format!("{}:{}",plan.id,i+1),
                "has_result":step.result.is_some(), "has_checkpoint":step.checkpoint.is_some(),
                "readings":step.readings.len()+staged_readings(step_inspection(plan,i)).iter().flatten().count(),
            })).collect();
            return Ok(json!({"plan_id":plan.id,"state":plan.key(),"steps":steps}));
        };
        let index = number - 1;
        let step = plan
            .steps
            .get(index)
            .ok_or_else(|| crate::fault("invalid_evidence_step"))?;
        let inspection = step_inspection(plan, index);
        let staged = staged_readings(inspection);
        let base = format!("{}:{number}", plan.id);
        let Some(reference) = self.reading else {
            ensure!(offset == 0, crate::fault("invalid_evidence_offset"));
            let mut items = Vec::new();
            if let Some(result) = &step.result {
                items.push(json!({"reference":format!("{base}:result"),"kind":"result","total_bytes":result.len()}));
            }
            if let Some(checkpoint) = &step.checkpoint {
                let text = checkpoint.display(&plan.language);
                items.push(
                    json!({"reference":format!("{base}:{}",checkpoint_token(&text)),
                    "kind":"checkpoint","total_bytes":text.len()}),
                );
            }
            items.extend(step.readings.iter().enumerate().map(|(i, read)| {
                reading_item(step, read, Some(i + 1), format!("{base}:{}", i + 1))
            }));
            items.extend(staged.iter().flatten().map(|read| {
                reading_item(
                    step,
                    read,
                    None,
                    format!("{base}:{}", evidence_reference(read)),
                )
            }));
            let pending = match inspection {
                Some(Inspection::HostBatch { calls, .. }) => {
                    calls.len().saturating_sub(staged.iter().flatten().count())
                }
                Some(_) => 1,
                None => 0,
            };
            return Ok(
                json!({"plan_id":plan.id,"step":number,"title":evidence_label(&step.title,256),
                "pending_readings":pending,"items":items}),
            );
        };
        let (mut item, text) = if reference == "result" {
            (
                json!({"reference":format!("{base}:result"),"kind":"result"}),
                std::borrow::Cow::Borrowed(
                    step.result
                        .as_deref()
                        .ok_or_else(|| crate::fault("evidence_not_available"))?,
                ),
            )
        } else if reference == "checkpoint" || hash_reference(reference, 'c') {
            let text = step
                .checkpoint
                .as_ref()
                .ok_or_else(|| crate::fault("evidence_not_available"))?
                .display(&plan.language);
            let token = checkpoint_token(&text);
            ensure!(
                reference == token || (reference == "checkpoint" && offset == 0),
                crate::fault("stale_plan_evidence_reference")
            );
            (
                json!({"reference":format!("{base}:{token}"),"kind":"checkpoint"}),
                std::borrow::Cow::Owned(text),
            )
        } else {
            let (number, read) = if let Some(number) = reference_number(reference) {
                step.readings
                    .get(number - 1)
                    .map(|read| (Some(number), read))
            } else {
                digest_reading(step, staged, reference)
            }
            .ok_or_else(|| crate::fault("evidence_not_available"))?;
            let mut item = reading_item(step, read, number, format!("{base}:{reference}"));
            if offset == 0 && !read.path.is_empty() {
                let end = page_bytes(&read.path)?;
                item["path"] = json!(&read.path[..end]);
                item["path_truncated"] = json!(end < read.path.len());
            }
            if offset == 0 && !read.arguments.is_empty() {
                let bytes = serde_json::to_vec(&read.arguments)?.len();
                if bytes <= 1024 {
                    item["arguments"] = json!(read.arguments);
                } else {
                    item["arguments_bytes"] = json!(bytes);
                }
            }
            (item, std::borrow::Cow::Borrowed(read.output.as_str()))
        };
        let tail = text
            .get(offset..)
            .ok_or_else(|| crate::fault("invalid_evidence_offset"))?;
        ensure!(
            offset == 0 || !tail.is_empty(),
            crate::fault("invalid_evidence_offset")
        );
        let end = offset + page_bytes(tail)?;
        item["plan_id"] = json!(plan.id);
        item["step"] = json!(number);
        item["offset"] = json!(offset);
        item["chunk"] = json!(&text[offset..end]);
        item["total_bytes"] = json!(text.len());
        item["next_offset"] = json!((end < text.len()).then_some(end));
        Ok(item)
    }
}

fn reference_number(text: &str) -> Option<usize> {
    (!text.starts_with('0') && text.bytes().all(|byte| byte.is_ascii_digit()))
        .then(|| text.parse().ok())
        .flatten()
}

fn hash_reference(text: &str, prefix: char) -> bool {
    text.strip_prefix(prefix)
        .is_some_and(|hash| hash.len() == 64 && hash.bytes().all(|byte| byte.is_ascii_hexdigit()))
}

fn checkpoint_token(text: &str) -> String {
    format!("c{:x}", Sha256::digest(text.as_bytes()))
}

fn reading_item(step: &Step, reading: &Reading, number: Option<usize>, reference: String) -> Value {
    let cited = number.is_some_and(|number| {
        step.verification
            .as_ref()
            .is_some_and(|verify| verify.evidence.contains(&number))
    });
    let state = match evidence_state(reading, cited) {
        'v' => "verified",
        'r' => "ok",
        'f' => "failed",
        _ => "unknown",
    };
    json!({"reference":reference,"kind":"reading","number":number,"state":state,
        "tool":evidence_label(&reading.command,96),"total_bytes":reading.output.len()})
}

fn page_bytes(text: &str) -> Result<usize> {
    let mut end = crate::agent::utf8_prefix_len(text, EVIDENCE_PAGE_BYTES);
    // 連續的控制字元在 JSON 轉義後可能比原文大六倍。
    while crate::agent::quoted_bytes(&text[..end])? > EVIDENCE_PAGE_BYTES + 2 {
        end = text.floor_char_boundary(end / 2);
    }
    Ok(end)
}

pub(crate) fn in_conversation(
    plans: &[Plan],
    thread: &str,
    target: &str,
    offset: usize,
) -> Result<Value> {
    let target = Target::parse(target)?;
    let plan = plans
        .iter()
        .find(|plan| !thread.is_empty() && plan.thread == thread && plan.id == target.id)
        .ok_or_else(|| crate::fault("plan_not_found"))?;
    target.read(plan, offset)
}

pub(crate) fn contains_reference(text: &str) -> bool {
    text.split(|c: char| !(c.is_ascii_alphanumeric() || matches!(c, '-' | '_' | ':')))
        .filter(|word| {
            word.as_bytes()
                .iter()
                .filter(|&&byte| byte == b':')
                .take(2)
                .count()
                == 2
        })
        .any(|word| {
            Target::parse(word).is_ok_and(|target| {
                target.reading.is_some() && uuid::Uuid::parse_str(target.id).is_ok()
            })
        })
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::plans::{Checkpoint, State, record_host_sample};
    use crate::store::Desktop;
    use std::collections::BTreeMap;

    #[test]
    fn staged_evidence_reference_survives_merge_and_snapshot_reload() -> Result<()> {
        let mut desktop = Desktop::default();
        let mut plan = Plan::new("比較開機取樣", "origin", "zh-TW", true)?;
        plan.state = State::Running;
        plan.steps.push("查看負載".into());
        let id = plan.id.clone();
        let original = json!({"exit_code":0,"stdout":"溫度🌡️".repeat(700)}).to_string();
        let early = Reading {
            command: "cli.current_identity".into(),
            path: String::new(),
            arguments: BTreeMap::new(),
            output: r#"{"exit_code":0}"#.into(),
        };
        let late = Reading {
            command: "cli.system_load".into(),
            output: original.clone(),
            ..early.clone()
        };
        plan.inspection = Some(Inspection::host_batch(serde_json::from_value(json!([
            {"name":"current_identity","arguments":{}}, {"name":"system_load","arguments":{}}
        ]))?));
        desktop.plans.push(plan);
        record_host_sample(&mut desktop, &id, 0, 1, late)?;
        let list = in_conversation(&desktop.plans, "origin", &format!("{id}:1"), 0)?;
        assert_eq!(list["pending_readings"], 1);
        assert!(list["items"][0]["number"].is_null());
        let reference = list["items"][0]["reference"].as_str().unwrap();
        assert!(contains_reference(&format!("請查看參照 `{reference}`。")));
        let first = in_conversation(&desktop.plans, "origin", reference, 0)?;
        record_host_sample(&mut desktop, &id, 0, 0, early)?;
        let dir = tempfile::tempdir()?;
        std::fs::write(
            dir.path().join("desktop.json"),
            serde_json::to_vec(&desktop)?,
        )?;
        let reopened = PlanSnapshot::read(dir.path())?;
        let again = in_conversation(&reopened.plans, "origin", reference, 0)?;
        assert_eq!(again["chunk"], first["chunk"]);
        assert_eq!(again["number"], 2);
        assert_eq!(again["reference"], reference);
        let mut joined = first["chunk"].as_str().unwrap().to_owned();
        let mut offset = first["next_offset"].as_u64();
        while let Some(next) = offset {
            assert!(original.is_char_boundary(next as usize));
            let page = in_conversation(&reopened.plans, "origin", reference, next as usize)?;
            joined.push_str(page["chunk"].as_str().unwrap());
            offset = page["next_offset"].as_u64();
        }
        assert_eq!(joined, original);
        assert_eq!(
            in_conversation(&reopened.plans, "other", reference, 0)
                .unwrap_err()
                .to_string(),
            "plan_not_found"
        );
        Ok(())
    }

    #[test]
    fn plan_results_and_checkpoint_pages_are_bounded_and_versioned() -> Result<()> {
        let mut plan = Plan::new("整理結果", "t", "zh-TW", false)?;
        let mut design: Step = "原始讀值".into();
        design.result = Some("成果🌊".into());
        design.checkpoint = Some(Checkpoint::new(&"○".repeat(1365), "下一個檢查")?);
        plan.steps.push(design);
        let id = plan.id.clone();
        let plans = std::slice::from_ref(&plan);
        let top = in_conversation(plans, "t", &id, 0)?;
        assert_eq!(top["steps"][0]["step"], 1);
        let result = in_conversation(plans, "t", &format!("{id}:1:result"), 0)?;
        assert_eq!(result["chunk"], "成果🌊");
        assert!(in_conversation(plans, "t", &format!("{id}:1:result"), 1).is_err());
        let page = in_conversation(plans, "t", &format!("{id}:1:checkpoint"), 0)?;
        let at = page["next_offset"].as_u64().unwrap() as usize;
        let reference = page["reference"].as_str().unwrap();
        assert!(
            in_conversation(plans, "t", reference, at)?["chunk"]
                .as_str()
                .unwrap()
                .contains("下一個檢查")
        );
        plan.steps[0].checkpoint = Some(Checkpoint::new("已更新", "接續")?);
        assert_eq!(
            in_conversation(&[plan], "t", reference, at)
                .unwrap_err()
                .to_string(),
            "stale_plan_evidence_reference"
        );
        assert!(page_bytes(&"\0".repeat(5000))? < EVIDENCE_PAGE_BYTES);
        Ok(())
    }
}

pub fn cli(mut args: impl Iterator<Item = String>) -> Result<()> {
    let Some(target) = args.next() else {
        bail!("{USAGE}")
    };
    if matches!(target.as_str(), "--help" | "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    let mut offset = None;
    let mut directory: Option<PathBuf> = None;
    let mut json = false;
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--offset" if offset.is_none() => {
                offset = Some(args.next().context("--offset 缺少位元組位置")?.parse()?)
            }
            "--data-dir" if directory.is_none() => {
                directory = Some(args.next().context("--data-dir 缺少路徑")?.into())
            }
            "--json" if !json => json = true,
            _ => bail!("{USAGE}"),
        }
    }
    let target = Target::parse(&target)?;
    let directory = match directory {
        Some(path) => path,
        None => PlanSnapshot::default_directory()?,
    };
    let saved = PlanSnapshot::read(&directory)?;
    let plan = saved
        .plans
        .iter()
        .find(|plan| plan.id == target.id)
        .ok_or_else(|| crate::fault("plan_not_found"))?;
    serde_json::to_writer_pretty(
        io::stdout().lock(),
        &target.read(plan, offset.unwrap_or(0))?,
    )?;
    println!();
    Ok(())
}
