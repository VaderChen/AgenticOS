//! 桌面、終端機和 Agent 共用的數學運算。
use anyhow::{Result, bail};
use serde::Serialize;
use std::fmt;

mod programmer;

const MAX_BYTES: usize = 512;
const MAX_DEPTH: usize = 32;
const USAGE: &str = "用法  agenticos --calculate [--json] [--] '算式'\n\
  agenticos --calculate --programmer [--bits 8|16|32|64] [--base 2|8|10|16] [--signed] [--json] -- '算式'\n\
  支援括號、四則、次方、百分比、平方根與科學記號。\n\
  在 Linux 可用 --open 開啟原生計算機。";

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Error {
    Syntax,
    DivisionByZero,
    Domain,
    Range,
    Limit,
}

impl Error {
    fn code(self) -> &'static str {
        match self {
            Self::Syntax => "syntax",
            Self::DivisionByZero => "zero",
            Self::Domain => "domain",
            Self::Range => "range",
            Self::Limit => "limit",
        }
    }
}

impl fmt::Display for Error {
    fn fmt(&self, out: &mut fmt::Formatter<'_>) -> fmt::Result {
        out.write_str(match self {
            Self::Syntax => "算式格式有誤",
            Self::DivisionByZero => "除數不可為零",
            Self::Domain => "算式在實數範圍內無解",
            Self::Range => "超出可表示的數值範圍",
            Self::Limit => "算式過長或括號及次方嵌套過深",
        })
    }
}
impl std::error::Error for Error {}

#[derive(Serialize)]
pub struct Calculation {
    pub result: String,
    pub value: f64,
}

type Number = std::result::Result<f64, Error>;

fn finite(value: f64) -> Number {
    if value.is_nan() {
        Err(Error::Domain)
    } else if value.is_infinite() {
        Err(Error::Range)
    } else {
        Ok(value)
    }
}

struct Parser<'a>(&'a str);

impl Parser<'_> {
    fn eat(&mut self, token: &str) -> bool {
        self.0 = self.0.trim_start();
        let Some(rest) = self.0.strip_prefix(token) else {
            return false;
        };
        self.0 = rest;
        true
    }

    fn sum(&mut self, depth: usize) -> Number {
        let mut value = self.product(depth)?;
        loop {
            if self.eat("+") {
                value = finite(value + self.product(depth)?)?;
            } else if self.eat("-") {
                value = finite(value - self.product(depth)?)?;
            } else {
                return Ok(value);
            }
        }
    }

    fn product(&mut self, depth: usize) -> Number {
        let mut value = self.signed(depth)?;
        loop {
            if self.eat("*") {
                value = finite(value * self.signed(depth)?)?;
            } else if self.eat("/") {
                let divisor = self.signed(depth)?;
                if divisor == 0.0 {
                    return Err(Error::DivisionByZero);
                }
                value = finite(value / divisor)?;
            } else {
                return Ok(value);
            }
        }
    }

    fn signed(&mut self, depth: usize) -> Number {
        if depth >= MAX_DEPTH {
            return Err(Error::Limit);
        }
        if self.eat("-") {
            return Ok(-self.signed(depth + 1)?);
        }
        if self.eat("+") {
            return self.signed(depth + 1);
        }
        let mut base = self.primary(depth)?;
        while self.eat("%") {
            base /= 100.0;
        }
        if self.eat("^") {
            let exponent = self.signed(depth + 1)?;
            if base == 0.0 && exponent < 0.0 {
                return Err(Error::DivisionByZero);
            }
            return finite(base.powf(exponent));
        }
        Ok(base)
    }

    fn group(&mut self, depth: usize) -> Number {
        let value = self.sum(depth + 1)?;
        if !self.eat(")") {
            return Err(Error::Syntax);
        }
        Ok(value)
    }

    fn primary(&mut self, depth: usize) -> Number {
        if self.eat("sqrt") || self.eat("√") {
            if !self.eat("(") {
                return Err(Error::Syntax);
            }
            return finite(self.group(depth)?.sqrt());
        }
        if self.eat("(") {
            return self.group(depth);
        }
        if self.eat("pi") || self.eat("π") {
            return Ok(std::f64::consts::PI);
        }
        if self.eat("e") {
            return Ok(std::f64::consts::E);
        }
        let bytes = self.0.as_bytes();
        let mut end = bytes
            .iter()
            .take_while(|byte| byte.is_ascii_digit())
            .count();
        if bytes.get(end) == Some(&b'.') {
            end += 1;
            end += bytes[end..]
                .iter()
                .take_while(|byte| byte.is_ascii_digit())
                .count();
        }
        if matches!(bytes.get(end), Some(b'e' | b'E')) {
            end += 1;
            if matches!(bytes.get(end), Some(b'+' | b'-')) {
                end += 1;
            }
            end += bytes[end..]
                .iter()
                .take_while(|byte| byte.is_ascii_digit())
                .count();
        }
        let (token, rest) = self.0.split_at(end);
        let value = finite(token.parse().map_err(|_| Error::Syntax)?)?;
        self.0 = rest;
        Ok(value)
    }
}

fn display(value: f64) -> String {
    if value == 0.0 {
        return "0".into();
    }
    // 保留 15 位有效數字。先從同一次進位的科學記號取得小數位數。
    let scientific = format!("{value:.14e}");
    // 極接近浮點數上限時，進位可能讓結果在續算時溢位。
    if scientific.parse::<f64>().is_ok_and(f64::is_infinite) {
        return format!("{value:e}");
    }
    let (significand, exponent) = scientific.split_once('e').expect("科學記號");
    let exponent: i32 = exponent.parse().expect("科學記號指數");
    if (-6..=14).contains(&exponent) {
        let decimal = format!("{value:.width$}", width = (14 - exponent) as usize);
        return if decimal.contains('.') {
            decimal.trim_end_matches('0').trim_end_matches('.').into()
        } else {
            decimal
        };
    }
    format!(
        "{}e{exponent}",
        significand.trim_end_matches('0').trim_end_matches('.')
    )
}

fn normalize(expression: &str) -> std::result::Result<String, Error> {
    if expression.len() > MAX_BYTES {
        return Err(Error::Limit);
    }
    Ok(expression
        .replace('−', "-")
        .replace('×', "*")
        .replace('÷', "/"))
}

pub fn evaluate(expression: &str) -> std::result::Result<Calculation, Error> {
    let normalized = normalize(expression)?;
    let mut parser = Parser(&normalized);
    let value = parser.sum(0)?;
    if !parser.0.trim().is_empty() {
        return Err(Error::Syntax);
    }
    Ok(Calculation {
        result: display(value),
        value,
    })
}

pub fn cli(args: &[String]) -> Result<()> {
    if let [first, rest @ ..] = args && first == "--programmer" {
        return programmer::cli(rest);
    }
    let mut args = args.iter().map(String::as_str);
    let mut mode = args.next();
    if matches!(mode, Some("--help" | "-h")) && args.next().is_none() {
        println!("{USAGE}");
        return Ok(());
    }
    let (ui, json) = (mode == Some("--ui"), mode == Some("--json"));
    if ui || json {
        mode = args.next();
    }
    let expression = if mode == Some("--") {
        args.next()
    } else {
        mode
    };
    let Some(expression) = expression.filter(|_| args.next().is_none()) else {
        bail!("{USAGE}")
    };
    let calculated = evaluate(expression);
    if ui {
        match calculated {
            Ok(value) => println!("R\t{}", value.result),
            Err(error) => println!("E\t{}", error.code()),
        }
    } else {
        let calculated = calculated?;
        if json {
            println!("{}", serde_json::to_string(&calculated)?);
        } else {
            println!("{}", calculated.result);
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn evaluates_arithmetic_with_standard_precedence() -> Result<()> {
        for (input, expected) in [
            ("2+3×4", "14"),
            ("(2+3)×4", "20"),
            ("−2^2", "-4"),
            ("2^-3", "0.125"),
            ("2^3^2", "512"),
            ("0.1+0.2", "0.3"),
            ("√(9)+sqrt(16)", "7"),
            ("200*7.5%", "15"),
            (".5+3e−2", "0.53"),
            ("π÷pi", "1"),
            ("1/-1e−7", "-10000000"),
            ("-0", "0"),
            ("1e-9", "1e-9"),
            ("1e20", "1e20"),
        ] {
            assert_eq!(evaluate(input)?.result, expected, "{input}");
        }
        let largest = evaluate("1.7976931348623157e308")?;
        assert_eq!(evaluate(&largest.result)?.value, f64::MAX);
        Ok(())
    }

    #[test]
    fn rejects_invalid_unbounded_or_nonfinite_expressions() {
        for (input, error) in [
            ("1/0", Error::DivisionByZero),
            ("0^-1", Error::DivisionByZero),
            ("sqrt(-1)", Error::Domain),
            ("(-2)^.5", Error::Domain),
            ("1e308*10", Error::Range),
            ("1e900", Error::Range),
            ("1e+", Error::Syntax),
            ("sqrt 9", Error::Syntax),
            ("1+2abc", Error::Syntax),
            ("..2", Error::Syntax),
            ("2 3", Error::Syntax),
            ("", Error::Syntax),
        ] {
            assert_eq!(evaluate(input).err(), Some(error), "{input}");
        }
        assert_eq!(evaluate(&"-".repeat(512)).err(), Some(Error::Limit));
        assert_eq!(evaluate(&"9".repeat(513)).err(), Some(Error::Limit));
    }
}
