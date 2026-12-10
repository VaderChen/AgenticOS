//! 本地模型已完成回合的速度資料。
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};

#[derive(Clone, Copy, Debug, Eq, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub(crate) enum Backend {
    Cpu,
    Vulkan,
    Cuda,
    Hip,
}

impl Backend {
    fn id(self) -> &'static str {
        match self {
            Self::Cpu => "cpu",
            Self::Vulkan => "vulkan",
            Self::Cuda => "cuda",
            Self::Hip => "hip",
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Serialize, Deserialize)]
struct Phase {
    tokens: u32,
    milliseconds: f64,
}

impl Phase {
    fn from_server(tokens: &Value, milliseconds: &Value) -> Option<Self> {
        let tokens = u32::try_from(tokens.as_u64()?).ok()?;
        let milliseconds = milliseconds.as_f64()?;
        (milliseconds.is_finite() && milliseconds >= 0.0).then_some(Self {
            tokens,
            milliseconds,
        })
    }

    fn tokens_per_second(self) -> Option<f64> {
        let rate = f64::from(self.tokens) * 1000.0 / self.milliseconds;
        (rate.is_finite() && rate > 0.0 && rate < 1_000_000_000.0).then_some(rate)
    }
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct Timing {
    prompt: Option<Phase>,
    generation: Option<Phase>,
    cached_tokens: Option<u32>,
}

impl Timing {
    pub(crate) fn from_server(fields: &Value) -> Option<Self> {
        let prompt = Phase::from_server(&fields["prompt_n"], &fields["prompt_ms"]);
        let generation = Phase::from_server(&fields["predicted_n"], &fields["predicted_ms"]);
        if [prompt, generation]
            .into_iter()
            .flatten()
            .all(|phase| phase.tokens == 0)
        {
            return None;
        }
        let cached_tokens = fields["cache_n"]
            .as_u64()
            .and_then(|n| u32::try_from(n).ok());
        Some(Self {
            prompt,
            generation,
            cached_tokens,
        })
    }
}

#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
pub struct Inference {
    model: String,
    backend: Option<Backend>,
    first_text_ms: Option<u64>,
    #[serde(flatten)]
    timing: Timing,
}

fn model_name(model: &str) -> bool {
    !model.is_empty()
        && model.len() <= 63
        && model
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || b"._-".contains(&byte))
}

impl Inference {
    pub(crate) fn new(
        model: &str,
        backend: Option<Backend>,
        first_text_ms: Option<u64>,
        timing: Timing,
    ) -> Option<Self> {
        model_name(model).then(|| Self {
            model: model.into(),
            backend,
            first_text_ms,
            timing,
        })
    }

    pub(crate) fn report(&self) -> Value {
        json!({
            "model": self.model,
            "backend": self.backend,
            "first_text_ms": self.first_text_ms,
            "prompt_tokens": self.timing.prompt.map(|phase| phase.tokens),
            "prompt_ms": self.timing.prompt.map(|phase| phase.milliseconds),
            "prompt_tokens_per_second": self.timing.prompt.and_then(Phase::tokens_per_second),
            "generated_tokens": self.timing.generation.map(|phase| phase.tokens),
            "generation_ms": self.timing.generation.map(|phase| phase.milliseconds),
            "generation_tokens_per_second": self.timing.generation.and_then(Phase::tokens_per_second),
            "cached_tokens": self.timing.cached_tokens,
        })
    }

    pub(crate) fn display_values(&self) -> [&str; 2] {
        [&self.model, self.backend.map_or("-", Backend::id)]
    }

    pub(crate) fn display_metrics(&self) -> [String; 3] {
        let speed = |phase: Option<Phase>| {
            phase
                .and_then(Phase::tokens_per_second)
                .map_or_else(|| "-".into(), |value| format!("{value:.1}"))
        };
        [
            self.first_text_ms
                .map_or_else(|| "-".into(), |value| value.to_string()),
            speed(self.timing.prompt),
            speed(self.timing.generation),
        ]
    }

    pub(crate) fn frame(&self, serial: u32) -> Option<String> {
        let [model, backend] = self.display_values();
        let [first, prompt, generation] = self.display_metrics();
        model_name(model).then(|| {
            format!("performance-v1\t{serial}\t{model}\t{backend}\t{first}\t{prompt}\t{generation}")
        })
    }
}
