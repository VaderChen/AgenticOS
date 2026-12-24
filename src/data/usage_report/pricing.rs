//! 每百萬 token 費率保留六位小數，乘以用量後以萬億分之一為單位累加。
use crate::calc::fixed_decimal::{decimal, fixed};
use crate::models::prompt_usage::{InputUsage, OutputUsage};
use anyhow::{Context, Result, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::collections::HashMap;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub(super) struct Rate {
    model: Option<String>,
    input: String,
    cached: Option<String>,
    output: String,
}

struct Price {
    input: u128,
    cached: u128,
    output: u128,
}

pub(super) struct Pricing<'a> {
    rates: HashMap<Option<&'a str>, Price>,
    pub budget: Option<u128>,
}

fn amount(units: u128) -> String {
    let text = fixed(units, 12);
    text.trim_end_matches('0').trim_end_matches('.').to_owned()
}

impl<'a> Pricing<'a> {
    pub fn parse(rates: Option<&'a [Rate]>, budget: Option<&str>) -> Result<Option<Self>> {
        let Some(rates) = rates else {
            ensure!(budget.is_none(), "比較預算須指定 rates");
            return Ok(None);
        };
        ensure!((1..=129).contains(&rates.len()), "請提供 1 至 129 組費率");
        let mut prices = HashMap::new();
        for (index, rate) in rates.iter().enumerate() {
            let model = rate.model.as_deref();
            if let Some(name) = model {
                ensure!(
                    !name.trim().is_empty()
                        && name.len() <= 128
                        && !name.contains(char::is_control),
                    "第 {} 組費率的模型名稱無效",
                    index + 1
                );
            }
            let read = |text: &str, field: &str| {
                decimal(text, 6).with_context(|| {
                    format!(
                        "第 {} 組{field}費率須為非負數，整數最多九位、小數最多六位",
                        index + 1
                    )
                })
            };
            let input = read(&rate.input, "輸入")?;
            let cached = rate
                .cached
                .as_deref()
                .map(|v| read(v, "快取"))
                .transpose()?
                .unwrap_or(input);
            let output = read(&rate.output, "輸出")?;
            ensure!(
                prices
                    .insert(
                        model.map(str::trim),
                        Price {
                            input,
                            cached,
                            output
                        }
                    )
                    .is_none(),
                "第 {} 組費率重複指定模型或預設值",
                index + 1
            );
        }
        let budget = budget
            .map(|v| decimal(v, 6).context("預算須為非負數，整數最多九位、小數最多六位"))
            .transpose()?;
        Ok(Some(Self {
            rates: prices,
            budget: budget.map(|n| n * 1_000_000),
        }))
    }

    pub fn quote(&self, model: Option<&str>, input: InputUsage, output: OutputUsage) -> Quote {
        let Some(rate) = self.rates.get(&model).or_else(|| self.rates.get(&None)) else {
            return Quote::Missing;
        };
        let count = u128::from(input.input_tokens);
        let base = u128::from(output.output_tokens) * rate.output;
        let charge = |cached: u128| base + (count - cached) * rate.input + cached * rate.cached;
        match input.cached_tokens {
            Some(n) => {
                let value = charge(n.into());
                Quote::Range(value, value)
            }
            None => {
                let (a, b) = (charge(0), charge(count));
                Quote::Range(a.min(b), a.max(b))
            }
        }
    }
}

#[derive(Clone, Copy)]
pub(super) enum Quote {
    Missing,
    Range(u128, u128),
}

#[derive(Default)]
pub(super) struct Cost {
    low: u128,
    high: u128,
    priced: usize,
    unpriced_count: usize,
    unknown_cache_count: usize,
    unpriced: Vec<usize>,
    unknown_cache: Vec<usize>,
}

impl Cost {
    pub fn add(&mut self, index: usize, quote: Quote, details: bool) {
        match quote {
            Quote::Missing => {
                self.unpriced_count += 1;
                if details {
                    self.unpriced.push(index);
                }
            }
            Quote::Range(low, high) => {
                self.priced += 1;
                self.low += low;
                self.high += high;
                if low != high {
                    self.unknown_cache_count += 1;
                    if details {
                        self.unknown_cache.push(index);
                    }
                }
            }
        }
    }

    pub fn report(&self, budget: Option<u128>, details: bool) -> Value {
        let complete = self.unpriced_count == 0;
        let mut result = json!({
            "priced":self.priced,
            "minimum":amount(self.low), "maximum":complete.then(||amount(self.high))
        });
        if details {
            result["unpriced"] = json!(self.unpriced);
            result["unknown_cache"] = json!(self.unknown_cache);
        } else {
            result["unpriced_count"] = json!(self.unpriced_count);
            result["unknown_cache_count"] = json!(self.unknown_cache_count);
        }
        if let Some(limit) = budget {
            result["budget"] = json!(amount(limit));
            result["status"] = json!(if self.low > limit {
                "over"
            } else if complete && self.high <= limit {
                "within"
            } else {
                "uncertain"
            });
        }
        result
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::data::usage_report::calculate;

    #[test]
    fn provider_shapes_do_not_charge_cached_or_reasoning_tokens_twice() -> Result<()> {
        let mut request = json!({
            "rates":[{"input":"2","cached":"0.5","output":"8"},
                     {"model":" local ","input":"0","output":"0"}],
            "budget":"0.00288","group_by":"model","limit":1,
            "records":[
                {"model":"a","params":{"tokenUsage":{"last":{"inputTokens":1200,"cachedInputTokens":960,
                   "outputTokens":240,"reasoningOutputTokens":120},"total":{"inputTokens":8000000}}}},
                {"response":{"model":"local","usage":{"prompt_tokens":600,"completion_tokens":180}}},
                {"model":"a","input_tokens":800,"output_tokens":0}
            ]
        });
        let page = calculate(&request.to_string())?;
        assert_eq!(
            page["cost"],
            json!({"minimum":"0.00328","maximum":"0.00448","priced":3,
                    "unknown_cache":[2],"unpriced":[],"budget":"0.00288","status":"over"})
        );
        assert_eq!(page["items"][0]["cost"]["unknown_cache"], json!([2]));
        assert!(page["items"][0]["cost"].get("status").is_none());
        request["offset"] = json!(1);
        request["budget"] = json!("0.00448");
        let next = calculate(&request.to_string())?;
        assert_eq!(next["cost"]["status"], "within");
        assert_eq!(next["items"][0]["cost"]["maximum"], "0");
        request["budget"] = json!("0.00328");
        assert_eq!(
            calculate(&request.to_string())?["cost"]["status"],
            "uncertain"
        );
        Ok(())
    }

    #[test]
    fn missing_rate_and_invalid_cache_are_distinct() -> Result<()> {
        let mut request = json!({"records":[
            {"model":"a","input_tokens":1,"cached_input_tokens":2,"output_tokens":1},
            {"input_tokens":2,"output_tokens":0}
        ],"rates":[{"model":"a","input":"0.000001","cached":"0.000002","output":"0"}],"budget":"1"});
        let cost = calculate(&request.to_string())?["cost"].clone();
        assert_eq!(
            cost,
            json!({"minimum":"0.000000000001","maximum":null,"priced":1,
                  "unpriced":[1],"unknown_cache":[0],"budget":"1","status":"uncertain"})
        );
        request["budget"] = json!("0");
        assert_eq!(calculate(&request.to_string())?["cost"]["status"], "over");
        request["records"][0]["cached_input_tokens"] = json!(0);
        assert_eq!(
            calculate(&request.to_string())?["cost"]["unknown_cache"],
            json!([])
        );
        Ok(())
    }

    #[test]
    fn cost_limits_and_compatibility() -> Result<()> {
        let mut request = json!({"records":[{"input_tokens":1,"output_tokens":1}]});
        assert!(calculate(&request.to_string())?.get("cost").is_none());
        request["budget"] = json!("2");
        assert!(calculate(&request.to_string()).is_err());
        let rate = json!({"input":"999999999.999999","output":"999999999.999999"});
        for rates in [
            json!([]),
            json!([rate, rate]),
            json!([{"input":"1e3","output":"0"}]),
            json!([{"model":"","input":"1","output":"1"}]),
            json!([{"input":"0.0000001","output":"0"}]),
            json!([{"input":"-1","output":"0"}]),
            json!([{"input":"1","output":"0","cache":"1"}]),
        ] {
            request["rates"] = rates;
            assert!(calculate(&request.to_string()).is_err());
        }
        request["rates"] = json!([rate]);
        request["records"] = json!(vec![
            json!({"input_tokens":u32::MAX,"output_tokens":u32::MAX});
            128
        ]);
        let result = calculate(&request.to_string())?;
        assert_eq!(
            result["cost"]["minimum"],
            amount(256 * u128::from(u32::MAX) * 999_999_999_999_999)
        );
        assert_eq!(result["cost"]["maximum"], result["cost"]["minimum"]);
        Ok(())
    }
}
