use super::{Error, MAX_DEPTH, USAGE, normalize};
use anyhow::{Result, anyhow, bail, ensure};
use serde::Serialize;

#[derive(Clone, Copy)]
struct Format {
    bits: u32,
    base: u32,
    signed: bool,
}

impl Format {
    fn mask(self) -> u64 {
        u64::MAX >> (64 - self.bits)
    }

    fn signed_value(self, value: u64) -> i64 {
        let extension = 64 - self.bits;
        ((value << extension) as i64) >> extension
    }
}

#[derive(Serialize)]
struct IntegerResult {
    bits: u32,
    base: u32,
    signed: bool,
    decimal: String,
    hexadecimal: String,
    octal: String,
    binary: String,
}

type Integer = std::result::Result<u64, Error>;

#[derive(Clone, Copy)]
enum Operator {
    Or,
    Xor,
    And,
    Left,
    Right,
    Add,
    Subtract,
    Multiply,
    Divide,
    Remainder,
}

const OPERATORS: &[(&str, u8, Operator)] = &[
    ("|", 1, Operator::Or),
    ("^", 2, Operator::Xor),
    ("&", 3, Operator::And),
    ("<<", 4, Operator::Left),
    (">>", 4, Operator::Right),
    ("+", 5, Operator::Add),
    ("-", 5, Operator::Subtract),
    ("*", 6, Operator::Multiply),
    ("/", 6, Operator::Divide),
    ("%", 6, Operator::Remainder),
];

struct Parser<'a> {
    remaining: &'a str,
    format: Format,
}

impl Parser<'_> {
    fn infix(&mut self, minimum_precedence: u8, depth: usize) -> Integer {
        let mut value = self.atom(depth)?;
        loop {
            self.remaining = self.remaining.trim_start();
            let Some((token, precedence, op)) =
                OPERATORS.iter().copied().find(|&(token, precedence, _)| {
                    precedence >= minimum_precedence && self.remaining.starts_with(token)
                })
            else {
                return Ok(value);
            };
            self.remaining = &self.remaining[token.len()..];
            let right = self.infix(precedence + 1, depth + 1)?;
            value = self.apply(op, value, right)?;
        }
    }

    fn atom(&mut self, depth: usize) -> Integer {
        if depth >= MAX_DEPTH {
            return Err(Error::Limit);
        }
        self.remaining = self.remaining.trim_start();
        match self.remaining.as_bytes().first() {
            Some(sign @ (b'-' | b'+' | b'~')) => {
                let sign = *sign;
                self.remaining = &self.remaining[1..];
                let value = self.atom(depth + 1)?;
                Ok(match sign {
                    b'-' => value.wrapping_neg() & self.format.mask(),
                    b'~' => !value & self.format.mask(),
                    _ => value,
                })
            }
            Some(b'(') => {
                self.remaining = &self.remaining[1..];
                let value = self.infix(1, depth + 1)?;
                self.remaining = self
                    .remaining
                    .trim_start()
                    .strip_prefix(')')
                    .ok_or(Error::Syntax)?;
                Ok(value)
            }
            _ => self.literal(),
        }
    }

    fn literal(&mut self) -> Integer {
        let end = self
            .remaining
            .bytes()
            .take_while(u8::is_ascii_alphanumeric)
            .count();
        let (token, rest) = self.remaining.split_at(end);
        let (digits, base) = match token.as_bytes() {
            [b'0', b'x' | b'X', ..] => (&token[2..], 16),
            [b'0', b'o' | b'O', ..] => (&token[2..], 8),
            [b'0', b'b' | b'B', ..] if token.len() > 2 || self.format.base != 16 => {
                (&token[2..], 2)
            }
            _ => (token, self.format.base),
        };
        if digits.is_empty() {
            return Err(Error::Syntax);
        }
        let value = u64::from_str_radix(digits, base).map_err(|error| {
            if error.kind() == &std::num::IntErrorKind::PosOverflow {
                Error::Range
            } else {
                Error::Syntax
            }
        })?;
        if value > self.format.mask() {
            return Err(Error::Range);
        }
        self.remaining = rest;
        Ok(value)
    }

    fn apply(&self, operator: Operator, left: u64, right: u64) -> Integer {
        use Operator::*;
        let format = self.format;
        let result = match operator {
            Or => left | right,
            Xor => left ^ right,
            And => left & right,
            Add => left.wrapping_add(right),
            Subtract => left.wrapping_sub(right),
            Multiply => left.wrapping_mul(right),
            Divide | Remainder if right == 0 => return Err(Error::DivisionByZero),
            Divide | Remainder if format.signed => {
                let left = i128::from(format.signed_value(left));
                let right = i128::from(format.signed_value(right));
                (if matches!(operator, Divide) {
                    left / right
                } else {
                    left % right
                }) as u64
            }
            Divide => left / right,
            Remainder => left % right,
            Left | Right if right >= u64::from(format.bits) => return Err(Error::Range),
            Left => left << right,
            Right if format.signed => (format.signed_value(left) >> right) as u64,
            Right => left >> right,
        };
        Ok(result & format.mask())
    }
}

fn evaluate(expression: &str, format: Format) -> std::result::Result<IntegerResult, Error> {
    let expression = normalize(expression)?;
    let mut parser = Parser {
        remaining: &expression,
        format,
    };
    let value = parser.infix(1, 0)?;
    if !parser.remaining.is_empty() {
        return Err(Error::Syntax);
    }
    let bits = format.bits as usize;
    Ok(IntegerResult {
        bits: format.bits,
        base: format.base,
        signed: format.signed,
        decimal: if format.signed {
            format.signed_value(value).to_string()
        } else {
            value.to_string()
        },
        hexadecimal: format!("{value:0width$X}", width = bits.div_ceil(4)),
        octal: format!("{value:0width$o}", width = bits.div_ceil(3)),
        binary: format!("{value:0bits$b}"),
    })
}

// Agent 的參數皆為字串。沿用同一個整數解析器，避免先轉成浮點數。
pub(crate) fn evaluate_word(
    expression: &str,
    bits: &str,
    base: &str,
    signed: &str,
) -> Result<impl Serialize> {
    let bits: u32 = bits
        .parse()
        .map_err(|_| anyhow!("位寬必須是 8、16、32 或 64"))?;
    let base: u32 = base
        .parse()
        .map_err(|_| anyhow!("進位必須是 2、8、10 或 16"))?;
    let signed = signed
        .parse()
        .map_err(|_| anyhow!("signed 必須是 true 或 false"))?;
    ensure!(
        matches!(bits, 8 | 16 | 32 | 64),
        "位寬必須是 8、16、32 或 64"
    );
    ensure!(matches!(base, 2 | 8 | 10 | 16), "進位必須是 2、8、10 或 16");
    Ok(evaluate(expression, Format { bits, base, signed })?)
}

pub(super) fn cli(args: &[String]) -> Result<()> {
    let mut format = Format {
        bits: 64,
        base: 10,
        signed: false,
    };
    let (mut ui, mut json) = (false, false);
    let mut args = args.iter().map(String::as_str);
    let expression = loop {
        let option = args.next().ok_or_else(|| anyhow!(USAGE))?;
        match option {
            "--bits" => {
                format.bits = args
                    .next()
                    .and_then(|bits| bits.parse().ok())
                    .filter(|bits| matches!(bits, 8 | 16 | 32 | 64))
                    .ok_or_else(|| anyhow!(USAGE))?;
            }
            "--base" => {
                format.base = args
                    .next()
                    .and_then(|base| base.parse().ok())
                    .filter(|base| matches!(base, 2 | 8 | 10 | 16))
                    .ok_or_else(|| anyhow!(USAGE))?;
            }
            "--signed" => format.signed = true,
            "--ui" => ui = true,
            "--json" => json = true,
            "--help" | "-h" if args.next().is_none() => {
                println!("{USAGE}");
                return Ok(());
            }
            "--" => break args.next().ok_or_else(|| anyhow!(USAGE))?,
            _ if option.starts_with("--") => bail!("{USAGE}"),
            _ => break option,
        }
    };
    ensure!(!(ui && json) && args.next().is_none(), "{USAGE}");
    let result = evaluate(expression, format);
    if ui {
        match result {
            Ok(value) => println!(
                "P\t{}\t{}\t{}\t{}",
                value.decimal, value.hexadecimal, value.octal, value.binary
            ),
            Err(error) => println!("E\t{}", error.code()),
        }
    } else if json {
        println!("{}", serde_json::to_string(&result?)?);
    } else {
        let value = result?;
        let output = match format.base {
            2 => &value.binary,
            8 => &value.octal,
            16 => &value.hexadecimal,
            _ => &value.decimal,
        };
        println!("{output}");
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn computes_exact_fixed_width_words() -> Result<()> {
        let signed = Format {
            bits: 8,
            base: 10,
            signed: true,
        };
        let unsigned = Format {
            signed: false,
            ..signed
        };
        for (expression, format, decimal, hex) in [
            ("~0", signed, "-1", "FF"),
            ("255+5", unsigned, "4", "04"),
            ("3 + 1 << 1 | 0b1", unsigned, "9", "09"),
            ("0xF0 & ~0o20 ^ 3", unsigned, "227", "E3"),
            ("-3 >> 1", signed, "-2", "FE"),
            ("-3 >> 1", unsigned, "126", "7E"),
            ("-7 / 2 + -7 % 2", signed, "-4", "FC"),
            ("-128 / -1", signed, "-128", "80"),
            (
                "0B+1",
                Format {
                    base: 16,
                    ..unsigned
                },
                "12",
                "0C",
            ),
            (
                "0xFFFFFFFFFFFFFFFE+1",
                Format {
                    bits: 64,
                    ..unsigned
                },
                "18446744073709551615",
                "FFFFFFFFFFFFFFFF",
            ),
        ] {
            let result = evaluate(expression, format)?;
            assert_eq!(result.decimal, decimal, "{expression}");
            assert_eq!(result.hexadecimal, hex, "{expression}");
            assert_eq!(result.binary.len(), format.bits as usize);
        }
        assert_eq!(evaluate("255", unsigned)?.octal, "377");
        for (expression, error) in [
            ("256", Error::Range),
            ("1<<8", Error::Range),
            ("1>>-1", Error::Range),
            ("1%0", Error::DivisionByZero),
            ("0b12", Error::Syntax),
            ("0x", Error::Syntax),
            ("1 2", Error::Syntax),
            ("1.25", Error::Syntax),
        ] {
            assert_eq!(
                evaluate(expression, unsigned).err(),
                Some(error),
                "{expression}"
            );
        }
        assert_eq!(
            evaluate(&"~".repeat(510), unsigned).err(),
            Some(Error::Limit)
        );
        Ok(())
    }
}
