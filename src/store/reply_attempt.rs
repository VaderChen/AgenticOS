//! 持久化回覆嘗試的狀態與時間，供桌面和 CLI 查驗。
use serde::{Deserialize, Serialize};
use std::time::Duration;

pub(crate) const RETAINED_ATTEMPTS: usize = 96;

#[derive(Clone, Copy, Debug, Deserialize, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub(crate) enum AttemptState {
    Completed,
    Interrupted,
    Failed,
    Steered,
    Recovered,
}

impl AttemptState {
    pub(crate) fn token(self) -> &'static str {
        match self {
            Self::Completed => "completed",
            Self::Interrupted => "interrupted",
            Self::Failed => "failed",
            Self::Steered => "steered",
            Self::Recovered => "recovered",
        }
    }
}

#[derive(Clone, Deserialize, Serialize)]
pub(crate) struct AttemptEnd {
    pub(crate) state: AttemptState,
    pub(crate) finished_at_ms: Option<u64>,
    pub(crate) duration_ms: Option<u64>,
    pub(crate) error_code: Option<String>,
}

impl AttemptEnd {
    pub(crate) fn now(state: AttemptState, elapsed: Duration, error_code: Option<&str>) -> Self {
        Self {
            state,
            finished_at_ms: timestamp(),
            duration_ms: elapsed.as_millis().try_into().ok(),
            error_code: error_code.map(str::to_owned),
        }
    }

    pub(super) fn recovered(state: AttemptState) -> Self {
        Self {
            state,
            finished_at_ms: None,
            duration_ms: None,
            error_code: None,
        }
    }
}

#[derive(Clone, Deserialize, Serialize)]
pub(crate) struct ReplyAttempt {
    pub(crate) run_id: String,
    pub(crate) previous_run_id: Option<String>,
    pub(crate) question_index: Option<usize>,
    pub(crate) started_at_ms: Option<u64>,
    #[serde(flatten)]
    pub(crate) end: AttemptEnd,
}

pub(super) fn timestamp() -> Option<u64> {
    chrono::Utc::now().timestamp_millis().try_into().ok()
}

pub(super) fn append(attempts: &mut Vec<ReplyAttempt>, attempt: ReplyAttempt) {
    attempts.push(attempt);
    let excess = attempts.len().saturating_sub(RETAINED_ATTEMPTS);
    attempts.drain(..excess);
}
