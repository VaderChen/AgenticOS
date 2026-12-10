//! 統一供應商回報的輸入 token 計量，保留未回報快取欄位的情形。
use serde::{Deserialize, Serialize};
use crate::local_ai::performance::Inference;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct InputUsage {
    /// 供應商回報的全部輸入，包含讀取或建立快取的部分。
    pub input_tokens: u64,
    /// None 表示無法由供應商欄位確定。Some(0) 表示回報沒有讀取快取。
    pub cached_tokens: Option<u64>,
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
    pub inference: Option<Inference>,
}

impl ReplyUsage {
    pub fn record(&mut self, usage: Option<InputUsage>) {
        let mut round = Self { rounds: 1, ..Self::default() };
        if let Some(usage) = usage {
            round.reported_rounds = 1;
            round.input_tokens = usage.input_tokens;
            round.cache = usage.cached_tokens.filter(|&n| n <= usage.input_tokens).map(|cached_tokens| {
                CacheUsage { reported_rounds: 1, input_tokens: usage.input_tokens, cached_tokens }
            });
        }
        self.merge(&round);
    }

    pub fn merge(&mut self, other: &Self) {
        self.rounds = self.rounds.saturating_add(other.rounds);
        self.reported_rounds = self.reported_rounds.saturating_add(other.reported_rounds);
        self.input_tokens = self.input_tokens.saturating_add(other.input_tokens);
        if let Some(read) = other.cache {
            let cache = self.cache.get_or_insert_with(CacheUsage::default);
            cache.reported_rounds = cache.reported_rounds.saturating_add(read.reported_rounds);
            cache.input_tokens = cache.input_tokens.saturating_add(read.input_tokens);
            cache.cached_tokens = cache.cached_tokens.saturating_add(read.cached_tokens);
        }
    }

    pub fn observed(self) -> Option<Self> {
        (self.reported_rounds != 0 || self.inference.is_some()).then_some(self)
    }

    pub fn totals(&self) -> Self {
        Self {
            rounds: self.rounds,
            reported_rounds: self.reported_rounds,
            input_tokens: self.input_tokens,
            cache: self.cache,
            inference: None,
        }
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
