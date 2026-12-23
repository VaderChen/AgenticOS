use crate::store::{GuestOutcome, Observation};
use serde::{Deserialize, Deserializer, de::IgnoredAny};
use serde_json::json;
use std::collections::{BTreeMap, btree_map::Entry};

#[derive(Clone, Copy, PartialEq, Eq)]
pub(crate) enum ToolOutcome {
    Returned,
    Verified,
    Failed,
    Unknown,
    NotDispatched,
}

#[derive(Deserialize)]
struct Status {
    error: Option<IgnoredAny>,
    execution_state: Option<String>,
    #[serde(default, rename = "exit_code", deserialize_with = "exit_failed")]
    exit_failed: bool,
}

fn exit_failed<'de, D: Deserializer<'de>>(value: D) -> Result<bool, D::Error> {
    Ok(Option::<i32>::deserialize(value)? != Some(0))
}

impl ToolOutcome {
    pub(crate) fn of(record: &Observation) -> Self {
        if record.not_dispatched {
            return Self::NotDispatched;
        }
        match record.guest_outcome {
            Some(GuestOutcome::Unconfirmed) => return Self::Unknown,
            Some(GuestOutcome::Verified) => return Self::Verified,
            None => {}
        }
        // 有些工具直接傳回字串、陣列或數字。只檢查物件的頂層狀態。
        if !record.result.trim_start().starts_with('{') {
            return Self::Returned;
        }
        let Ok(status) = serde_json::from_str::<Status>(&record.result) else {
            return Self::Unknown;
        };
        match status.execution_state.as_deref() {
            Some("state_verified" | "already_applied") => Self::Verified,
            Some("outcome_unknown" | "verification_unavailable") => Self::Unknown,
            Some("not_dispatched" | "repeated_rejection") => Self::NotDispatched,
            _ if status.error.is_some() || status.exit_failed => Self::Failed,
            _ => Self::Returned,
        }
    }

    pub(crate) fn wire(self) -> char {
        match self {
            Self::Returned => 'r',
            Self::Verified => 'v',
            Self::Failed => 'f',
            Self::Unknown => 'u',
            Self::NotDispatched => 'n',
        }
    }

    pub(crate) fn status(self) -> &'static str {
        match self {
            Self::Returned => "returned",
            Self::Verified => "state_verified",
            Self::Failed => "failed",
            Self::Unknown => "outcome_unknown",
            Self::NotDispatched => "not_dispatched",
        }
    }

    pub(crate) fn from_status(value: &str) -> Option<Self> {
        [
            Self::Returned,
            Self::Verified,
            Self::Failed,
            Self::Unknown,
            Self::NotDispatched,
        ]
        .into_iter()
        .find(|state| state.status() == value)
    }
}

pub(crate) fn interrupted_before_dispatch(record: &Observation) -> bool {
    #[derive(Deserialize)]
    struct Reason<'a> {
        error: &'a str,
    }
    record.not_dispatched
        && serde_json::from_str::<Reason<'_>>(&record.result).is_ok_and(|reason| {
            matches!(reason.error, "reply_stopped" | "expired" | "batch_interrupted")
        })
}

pub(crate) fn file_metadata_query(name: &str) -> bool {
    matches!(
        name,
        "host_file_stat"
            | "namei"
            | "getfacl"
            | "host_file_xattrs"
            | "host_file_selection_info"
            | "readlink"
            | "realpath"
            | "mount_for_path"
            | "mount_policy"
            | "filesystem_capacity_for_path"
    )
}

// 前景檔案查詢可重新取得讀值。這份清單用於回覆中斷後的核對。
pub(crate) fn local_file_inspection(name: &str) -> bool {
    file_metadata_query(name)
        || matches!(
            name,
            "host_file_sha256"
                | "host_verify_sha256_manifest"
                | "host_generate_sha256_manifest"
                | "host_file_compare"
                | "host_text_diff"
                | "host_directory_compare"
                | "host_directory_compare_page"
                | "host_archive_volume_plan"
                | "host_archive_list"
                | "host_archive_preview"
                | "host_archive_search"
                | "host_archive_verify"
                | "host_font_info"
                | "host_image_neighbors"
                | "host_image_info"
                | "host_name_search"
                | "host_text_search"
                | "host_pattern_search"
                | "host_filtered_text_search"
                | "host_filtered_search"
        )
}

fn interrupted_cli_read(record: &Observation) -> bool {
    #[derive(Deserialize)]
    struct Dispatch<'a> {
        error: &'a str,
        #[serde(default)]
        read_only: bool,
    }
    record.namespace() == Some("cli")
        && serde_json::from_str::<Dispatch<'_>>(&record.result).is_ok_and(|dispatch| {
            // 舊版只標註背景診斷工具。可依本機檔案查詢的名稱辨認舊紀錄。
            dispatch.error == "cli_result_not_recorded"
                && (dispatch.read_only || local_file_inspection(&record.name))
        })
}

pub(crate) struct ReviewEntry<'a> {
    index: usize,
    record: &'a Observation,
    status: ToolOutcome,
}

impl<'a> ReviewEntry<'a> {
    pub(crate) fn receipt(&self) -> (&'a Observation, ToolOutcome) {
        (self.record, self.status)
    }
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub(crate) enum Review {
    Unresolved,
    Recovered,
}

fn review_entries<'a>(
    records: impl Iterator<Item = &'a Observation>,
    review: Review,
) -> impl Iterator<Item = ReviewEntry<'a>> {
    let mut pending = BTreeMap::<_, ReviewEntry<'_>>::new();
    for (index, record) in records.enumerate() {
        // arguments 含命名空間與正規化參數。不同目標的成功不能清除原操作的失敗。
        let status = ToolOutcome::of(record);
        if status == ToolOutcome::NotDispatched && !interrupted_before_dispatch(record) {
            continue;
        }
        let key = (record.name.as_str(), record.arguments.as_str());
        match (status, pending.entry(key)) {
            // 保留真正解除待確認狀態的第一筆證據。後續正常呼叫不覆蓋它，
            // 同一操作再發生問題時，則由下方失敗分支取代。
            (ToolOutcome::Verified | ToolOutcome::Returned, Entry::Occupied(mut previous))
                if !matches!(previous.get().status, ToolOutcome::Returned | ToolOutcome::Verified)
                    && (status == ToolOutcome::Verified
                        || previous.get().status != ToolOutcome::Unknown
                        || interrupted_cli_read(previous.get().record)) =>
            {
                if review == Review::Recovered {
                    previous.insert(ReviewEntry { index, record, status });
                } else {
                    previous.remove();
                }
            }
            (ToolOutcome::Failed | ToolOutcome::NotDispatched, Entry::Occupied(previous))
                if matches!(
                    previous.get(),
                    ReviewEntry {
                        status: ToolOutcome::Unknown,
                        ..
                    }
                ) =>
            {
                // 新的拒絕或等待派送不能補足前一次未知結果的證據。
            }
            (ToolOutcome::NotDispatched, Entry::Occupied(previous))
                if previous.get().status == ToolOutcome::Failed => {}
            (ToolOutcome::Failed | ToolOutcome::Unknown | ToolOutcome::NotDispatched, entry) => {
                entry.insert_entry(ReviewEntry {
                    index,
                    record,
                    status,
                });
            }
            _ => {}
        }
    }
    pending.into_values().filter(move |entry| {
        let recovered = matches!(entry.status, ToolOutcome::Returned | ToolOutcome::Verified);
        recovered == (review == Review::Recovered)
    })
}

pub(crate) fn unresolved<'a>(
    records: impl Iterator<Item = &'a Observation>,
) -> Vec<ReviewEntry<'a>> {
    let mut remaining: Vec<_> = review_entries(records, Review::Unresolved).collect();
    // 先確認可能已生效的操作，再檢查失敗與從未派送的項目。
    remaining.sort_unstable_by_key(|entry| {
        let priority = match entry.status {
            ToolOutcome::Unknown => 0,
            ToolOutcome::Failed => 1,
            _ => 2,
        };
        (priority, entry.index)
    });
    remaining
}

// 先用同一提問的完整紀錄消解重試，再套用狀態、文字與分頁篩選。
// 只保留指向原紀錄的索引，避免複製可能很大的工具輸出或參數。
pub(crate) fn review_filter<'a>(
    review: Review,
    records: impl Iterator<Item = &'a Observation>,
) -> impl Fn(&Observation) -> bool + 'a {
    let keys: std::collections::HashSet<_> = review_entries(records, review)
        .map(|entry| {
            let r = entry.record;
            (r.run.as_str(), r.call.as_str(), r.name.as_str())
        })
        .collect();
    move |r| keys.contains(&(r.run.as_str(), r.call.as_str(), r.name.as_str()))
}

pub(crate) fn review_prompt(pending: &[ReviewEntry<'_>], current_run: &str) -> String {
    let evidence: Vec<_> = pending.iter().take(8).map(|entry| {
        let record = entry.record;
        let reference = if record.run == current_run {
            safe_identifier(&record.call).map(str::to_owned)
        } else {
            safe_saved_ref(record)
        };
        json!({
            "tool": safe_identifier(&record.name),
            "namespace": record.namespace(),
            "result_ref": reference,
            "state": entry.status.status(),
        })
    }).collect();
    let stopped = if pending.iter().any(|entry| entry.status == ToolOutcome::NotDispatched) {
        " A not_dispatched operation was interrupted before it ran. Review the user's request and resume only the steps still needed."
    } else {
        ""
    };
    let remaining = if pending.len() > 8 {
        " If tools are available, find additional receipts for this question using list_tool_results with unresolved:turn:0 and follow next_cursor."
    } else {
        ""
    };
    format!(
        concat!(
            "Completion check: {} tool operations still require review. ",
            "These statuses come from the execution log: {}. ",
            "Verify uncertain changes through read-only inspection before assuming success. ",
            "If tools are available, use result_ref with read_tool_result as needed and address relevant gaps without redoing confirmed actions. ",
            "Otherwise give the verified result and say what remains incomplete or uncertain.{}{}"
        ),
        pending.len(),
        serde_json::Value::Array(evidence),
        stopped,
        remaining
    )
}

pub(crate) fn safe_identifier(value: &str) -> Option<&str> {
    (!value.is_empty()
        && value.len() <= 96
        && value.bytes().all(|b| b.is_ascii_alphanumeric() || b"_.:-".contains(&b)))
    .then_some(value)
}

pub(crate) fn safe_saved_ref(record: &Observation) -> Option<String> {
    let run = safe_identifier(&record.run)?;
    safe_identifier(&record.call)?;
    (!run.contains(':')).then(|| record.result_ref())
}

pub(crate) fn review_note(pending: &[ReviewEntry<'_>], language: &str) -> String {
    let (title, failed, unknown, stopped) = match language {
        "zh-TW" => ("工具執行紀錄", "未成功", "結果尚未確認", "未派送"),
        "ja" => ("ツールの実行記録", "失敗", "結果未確認", "未実行"),
        "ko" => ("도구 실행 기록", "실패", "결과 미확인", "실행하지 않음"),
        _ => ("Tool execution", "Failed", "Outcome unconfirmed", "Not dispatched"),
    };
    let mut statuses = Vec::new();
    for (label, status) in [
        (failed, ToolOutcome::Failed),
        (unknown, ToolOutcome::Unknown),
        (stopped, ToolOutcome::NotDispatched),
    ] {
        let count = pending.iter().filter(|entry| entry.status == status).count();
        if count > 0 {
            statuses.push(format!("{label} {count}"));
        }
    }
    format!("\n\n> {title} · {}", statuses.join(" · "))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn observation(call: &str, path: &str, result: &str) -> Observation {
        Observation {
            thread: "thread".into(),
            run: "run".into(),
            call: call.into(),
            name: "write".into(),
            arguments: format!("system {}", json!({"path":path,"content":"test"})),
            result: result.into(),
            duration_ms: None,
            recorded_at_ms: None,
            guest_outcome: None,
            not_dispatched: false,
        }
    }

    #[test]
    fn only_verified_state_resolves_an_unknown_outcome_for_the_same_operation() {
        let mut unconfirmed = observation("unknown", "/first", r#"{"error":"timeout"}"#);
        unconfirmed.guest_outcome = Some(GuestOutcome::Unconfirmed);
        let mut queued = observation("queued", "/first", r#"{"error":"reply_stopped"}"#);
        queued.not_dispatched = true;
        let retry_result = observation("retry", "/first", r#"{"exit_code":0}"#);
        let mut unrelated = observation("another-path", "/second", r#"{"exit_code":0}"#);
        unrelated.guest_outcome = Some(GuestOutcome::Verified);
        let mut verified = observation(
            "verified",
            "/first",
            r#"{"execution_state":"state_verified"}"#,
        );
        verified.guest_outcome = Some(GuestOutcome::Verified);
        let pending = unresolved([&unconfirmed, &queued, &retry_result, &unrelated].into_iter());
        assert_eq!(pending.len(), 1);
        let prompt = review_prompt(&pending, "another-run");
        assert!(prompt.contains("outcome_unknown") && !prompt.contains("timeout"));
        assert!(prompt.contains(r#""result_ref":"history:run:unknown""#));
        assert!(review_prompt(&pending, "run").contains(r#""result_ref":"unknown""#));
        assert_eq!(
            review_note(&pending, "zh-TW"),
            "\n\n> 工具執行紀錄 · 結果尚未確認 1"
        );
        assert!(
            unresolved([&unconfirmed, &queued, &retry_result, &unrelated, &verified].into_iter()).is_empty()
        );
        let mut invalid = observation("invalid", "/second", r#"{"error":"invalid_tool_arguments"}"#);
        invalid.not_dispatched = true;
        let pending = unresolved([&queued, &invalid, &unrelated].into_iter());
        assert_eq!(pending.len(), 1);
        assert_eq!(review_note(&pending, "zh-TW"), "\n\n> 工具執行紀錄 · 未派送 1");
        assert!(unresolved([&queued, &invalid, &retry_result].into_iter()).is_empty());
    }

    #[test]
    fn fresh_reads_resolve_missing_cli_results_for_the_same_target_only() {
        let mut missing = observation("old", "/first",
            r#"{"error":"cli_result_not_recorded","execution_state":"outcome_unknown","read_only":true}"#);
        missing.name = "directory_disk_usage".into();
        missing.arguments = r#"cli {"path":"/first"}"#.into();
        let mut fresh = missing.clone();
        fresh.call = "fresh".into();
        fresh.result = r#"{"bytes":512}"#.into();
        let mut other = fresh.clone();
        other.arguments = r#"cli {"path":"/second"}"#.into();
        assert_eq!(unresolved([&missing, &other].into_iter()).len(), 1);
        assert!(unresolved([&missing, &fresh].into_iter()).is_empty());
        missing.result = r#"{"error":"cli_result_not_recorded","execution_state":"outcome_unknown","read_only":false}"#.into();
        assert_eq!(unresolved([&missing, &fresh].into_iter()).len(), 1);
    }
}
