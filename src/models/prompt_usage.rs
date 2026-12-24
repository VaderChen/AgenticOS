//! 統一供應商回報的 token 計量。快取包含在輸入，推理包含在輸出。
use crate::models::local_ai::performance::Inference;
use serde::{Deserialize, Serialize};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct InputUsage {
    /// 供應商回報的全部輸入，包含讀取或建立快取的部分。
    pub input_tokens: u64,
    /// None 表示無法由供應商欄位確定。Some(0) 表示回報沒有讀取快取。
    pub cached_tokens: Option<u64>,
}

/// 供應商已回報的輸出。未回報推理用量與明確回報零分開表示。
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct OutputUsage {
    pub output_tokens: u64,
    pub reasoning_tokens: Option<u64>,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub(crate) struct RoundUsage {
    pub input: Option<InputUsage>,
    pub output: Option<OutputUsage>,
}

impl RoundUsage {
    pub fn from_compatible(usage: &serde_json::Value) -> Self {
        let responses = usage.get("input_tokens").is_some()
            || (usage.get("prompt_tokens").is_none() && usage.get("output_tokens").is_some());
        let (output, details) = if responses {
            ("output_tokens", "output_tokens_details")
        } else {
            ("completion_tokens", "completion_tokens_details")
        };
        Self {
            input: InputUsage::from_compatible(usage),
            output: usage[output].as_u64().map(|output_tokens| {
                let reasoning_tokens = usage[details]
                    .get("reasoning_tokens")
                    .or_else(|| usage.get("reasoning_output_tokens"))
                    .and_then(serde_json::Value::as_u64)
                    .filter(|&n| n <= output_tokens);
                OutputUsage {
                    output_tokens,
                    reasoning_tokens,
                }
            }),
        }
    }

    pub fn take(model: &mut dyn crate::models::responses::Model) -> Self {
        Self {
            input: model.take_input_usage(),
            output: model.take_output_usage(),
        }
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
pub(crate) struct OutputTotals {
    pub reported_rounds: u32,
    pub output_tokens: u64,
    pub reasoning_rounds: u32,
    /// 只有明確回報推理量的那部分輸出，作為比率分母。
    pub reasoning_base_tokens: u64,
    pub reasoning_tokens: u64,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
pub(crate) struct CacheUsage {
    pub reported_rounds: u32,
    pub input_tokens: u64,
    pub cached_tokens: u64,
}

#[derive(Clone, Debug, Default, PartialEq, Serialize, Deserialize)]
pub(crate) struct ReplyUsage {
    pub rounds: u32,
    pub reported_rounds: u32,
    pub input_tokens: u64,
    pub cache: Option<CacheUsage>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub output: Option<OutputTotals>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub inference: Option<Inference>,
}

impl ReplyUsage {
    #[cfg(test)]
    pub fn record(&mut self, usage: Option<InputUsage>) {
        self.record_round(RoundUsage {
            input: usage,
            output: None,
        });
    }

    pub fn record_round(&mut self, usage: RoundUsage) {
        let mut round = Self {
            rounds: 1,
            ..Self::default()
        };
        if let Some(usage) = usage.input {
            round.reported_rounds = 1;
            round.input_tokens = usage.input_tokens;
            round.cache = usage
                .cached_tokens
                .filter(|&n| n <= usage.input_tokens)
                .map(|cached_tokens| CacheUsage {
                    reported_rounds: 1,
                    input_tokens: usage.input_tokens,
                    cached_tokens,
                });
        }
        if let Some(out) = usage.output {
            let reasoning = out.reasoning_tokens.filter(|&n| n <= out.output_tokens);
            round.output = Some(OutputTotals {
                reported_rounds: 1,
                output_tokens: out.output_tokens,
                reasoning_rounds: u32::from(reasoning.is_some()),
                reasoning_base_tokens: reasoning.map_or(0, |_| out.output_tokens),
                reasoning_tokens: reasoning.unwrap_or(0),
            });
        }
        self.merge(&round);
    }

    pub fn merge(&mut self, other: &Self) {
        self.rounds = self.rounds.saturating_add(other.rounds);
        self.reported_rounds = self.reported_rounds.saturating_add(other.reported_rounds);
        self.input_tokens = self.input_tokens.saturating_add(other.input_tokens);
        if let Some(read) = other.output {
            let out = self.output.get_or_insert_with(OutputTotals::default);
            out.reported_rounds = out.reported_rounds.saturating_add(read.reported_rounds);
            out.output_tokens = out.output_tokens.saturating_add(read.output_tokens);
            out.reasoning_rounds = out.reasoning_rounds.saturating_add(read.reasoning_rounds);
            out.reasoning_base_tokens = out
                .reasoning_base_tokens
                .saturating_add(read.reasoning_base_tokens);
            out.reasoning_tokens = out.reasoning_tokens.saturating_add(read.reasoning_tokens);
        }
        if let Some(read) = other.cache {
            let cache = self.cache.get_or_insert_with(CacheUsage::default);
            cache.reported_rounds = cache.reported_rounds.saturating_add(read.reported_rounds);
            cache.input_tokens = cache.input_tokens.saturating_add(read.input_tokens);
            cache.cached_tokens = cache.cached_tokens.saturating_add(read.cached_tokens);
        }
    }

    pub fn observed(self) -> Option<Self> {
        (self.reported_rounds != 0 || self.output.is_some() || self.inference.is_some())
            .then_some(self)
    }

    pub fn totals(&self) -> Self {
        Self {
            rounds: self.rounds,
            reported_rounds: self.reported_rounds,
            input_tokens: self.input_tokens,
            cache: self.cache,
            output: self.output,
            inference: None,
        }
    }

    // 保留舊版輸入用量封包。輸出讀值另送，舊桌面可直接略過。
    pub fn output_frame(&self, kind: &str, subject: impl std::fmt::Display) -> Option<String> {
        let out = self.output?;
        Some(format!(
            "{kind}\t{subject}\t{}\t{}\t{}\t{}\t{}\t{}",
            self.rounds,
            out.reported_rounds,
            out.output_tokens,
            out.reasoning_rounds,
            out.reasoning_base_tokens,
            out.reasoning_tokens
        ))
    }

    pub fn frame(&self, kind: &str, subject: impl std::fmt::Display) -> String {
        let cache = self.cache.unwrap_or_default();
        format!(
            "{kind}\t{subject}\t{}\t{}\t{}\t{}\t{}\t{}",
            self.rounds,
            self.reported_rounds,
            self.input_tokens,
            cache.reported_rounds,
            cache.input_tokens,
            cache.cached_tokens,
        )
    }
}

impl InputUsage {
    /// 依輸入欄位選取同一格式的快取統計，避免混用供應商的欄位。
    pub(crate) fn from_compatible(usage: &serde_json::Value) -> Option<Self> {
        let (input, details) = if usage.get("input_tokens").is_some() {
            ("input_tokens", "input_tokens_details")
        } else {
            ("prompt_tokens", "prompt_tokens_details")
        };
        let input_tokens = usage[input].as_u64()?;
        let cached_tokens = usage[details]
            .get("cached_tokens")
            .or_else(|| usage.get("cached_input_tokens"))
            .and_then(serde_json::Value::as_u64)
            .filter(|&count| count <= input_tokens);
        Some(Self {
            input_tokens,
            cached_tokens,
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn prompt_usage_legacy_and_partial_output_preserve_coverage() {
        let mut old: ReplyUsage = serde_json::from_value(json!({
            "rounds":2,"reported_rounds":1,"input_tokens":30,"cache":null
        }))
        .unwrap();
        assert!(old.output.is_none());
        let mut extra = ReplyUsage::default();
        for sample in [
            json!({"output_tokens":10,"output_tokens_details":{"reasoning_tokens":0}}),
            json!({"input_tokens":1,"output_tokens":5,"output_tokens_details":{"reasoning_tokens":9}}),
            json!({"prompt_tokens":20,"completion_tokens":6,"completion_tokens_details":{"reasoning_tokens":3}}),
        ] {
            extra.record_round(RoundUsage::from_compatible(&sample));
        }
        old.merge(&extra);
        assert_eq!(old.rounds, 5);
        assert_eq!(old.reported_rounds, 3);
        assert_eq!(
            old.totals().output,
            Some(OutputTotals {
                reported_rounds: 3,
                output_tokens: 21,
                reasoning_rounds: 2,
                reasoning_base_tokens: 16,
                reasoning_tokens: 3
            })
        );
        assert_eq!(
            old.output_frame("output-v1", 7).unwrap(),
            "output-v1\t7\t5\t3\t21\t2\t16\t3"
        );
        assert_eq!(
            serde_json::from_value::<ReplyUsage>(serde_json::to_value(&old).unwrap()).unwrap(),
            old
        );
    }
}
