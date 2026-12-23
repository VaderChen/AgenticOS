//! 十進位數以任意精度整數與有號小數位數保存，時間與金額運算不經浮點。
use super::*;
use num_bigint_dig::{BigInt, Sign};
pub(super) const TYPE: &str = "Ljava/math/BigDecimal;";
const ARITH: &str = "Ljava/lang/ArithmeticException;";
const LIMIT: i32 = 16_384;

fn pow10(n: i32) -> Result<BigInt> {
    ensure!((0..=LIMIT).contains(&n), "十進位展開長度超限");
    Ok(big_integer::power(BigInt::from(10), n as u32))
}

fn parse(text: &str) -> Option<(BigInt, i32)> {
    let (number, exponent) = if let Some((number, exp)) = text.split_once(['e', 'E']) {
        (number, exp.parse::<i32>().ok()?)
    } else {
        (text, 0)
    };
    let unsigned = number.strip_prefix(['+', '-']).unwrap_or(number);
    let (left, right) = unsigned.split_once('.').unwrap_or((unsigned, ""));
    if left.len() + right.len() == 0
        || !left
            .bytes()
            .chain(right.bytes())
            .all(|b| b.is_ascii_digit())
    {
        return None;
    }
    let n = BigInt::parse_bytes(format!("{left}{right}").as_bytes(), 10)?;
    Some((
        if number.starts_with('-') { -n } else { n },
        (right.len() as i32).checked_sub(exponent)?,
    ))
}

fn formatted(n: &BigInt, scale: i32, plain: bool) -> Result<String> {
    let raw = n.to_string();
    let digits = raw.trim_start_matches('-');
    let sign = if raw.starts_with('-') { "-" } else { "" };
    let point = digits.len() as i64 - i64::from(scale);
    if !plain && (scale < 0 || point < -5) {
        let fraction = if digits.len() > 1 {
            format!(".{}", &digits[1..])
        } else {
            String::new()
        };
        return Ok(format!("{sign}{}{fraction}E{:+}", &digits[..1], point - 1));
    }
    ensure!(scale.unsigned_abs() <= LIMIT as u32, "十進位文字超限");
    Ok(if scale <= 0 {
        if n.sign() == Sign::NoSign {
            raw
        } else {
            raw + &"0".repeat((-scale) as usize)
        }
    } else if point <= 0 {
        format!("{sign}0.{}{digits}", "0".repeat((-point) as usize))
    } else {
        let (a, b) = raw.split_at(raw.len() - scale as usize);
        format!("{a}.{b}")
    })
}

impl App {
    pub(super) fn new_decimal(&mut self, n: BigInt, s: i32) -> Result<u32> {
        let id = self.named(TYPE, "")?;
        self.store_big(id, n)?;
        self.obj_mut(id)?.scalar = s as u64;
        Ok(id)
    }
    fn decimal_parts(&mut self, id: u32) -> Result<(BigInt, i32)> {
        if id == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少十進位數");
        }
        let obj = self.obj(id)?;
        ensure!(obj.ty == TYPE && !obj.bytes.is_empty(), "無效十進位數");
        Ok((BigInt::from_signed_bytes_be(&obj.bytes), obj.scalar as i32))
    }
    fn rounded_quotient(&mut self, n: BigInt, d: BigInt, mode: u64) -> Result<BigInt> {
        if d.sign() == Sign::NoSign {
            return self.exception(ARITH, "除以零");
        }
        let q = &n / &d;
        let r = &n % &d;
        if r.sign() == Sign::NoSign {
            return Ok(q);
        }
        let negative = n.sign() != d.sign();
        let up = match mode {
            0 => true,
            1 => false,
            2 => !negative,
            3 => negative,
            4..=6 => {
                let twice = if r.sign() == Sign::Minus { -r } else { r } << 1usize;
                let divisor = if d.sign() == Sign::Minus { -d } else { d };
                twice > divisor
                    || (twice == divisor
                        && (mode == 4
                            || mode == 6 && (&q % BigInt::from(2)).sign() != Sign::NoSign))
            }
            7 => return self.exception(ARITH, "需要捨入"),
            _ => bail!("無效的捨入模式"),
        };
        Ok(if up {
            q + BigInt::from(if negative { -1 } else { 1 })
        } else {
            q
        })
    }
    fn rescale(&mut self, n: BigInt, from: i32, to: i32, mode: u64) -> Result<BigInt> {
        if from == to || n.sign() == Sign::NoSign {
            return Ok(n);
        }
        let Some(diff) = to.checked_sub(from) else {
            return self.exception(ARITH, "位數溢位");
        };
        if diff >= 0 {
            Ok(n * pow10(diff)?)
        } else {
            self.rounded_quotient(n, pow10(diff.saturating_neg())?, mode)
        }
    }
    pub(super) fn decimal_api(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let name = m.name.as_str();
        let sig = m.sig.as_str();
        let first = *args.first().context("十進位參數不足")?;
        let result = match (name, sig, args) {
            ("valueOf", "(J)Ljava/math/BigDecimal;", [_, _])
            | ("valueOf", "(JI)Ljava/math/BigDecimal;", [_, _, _]) => self.new_decimal(
                (api::pair(args, 0)? as i64).into(),
                args.get(2).copied().unwrap_or(0) as i32,
            )?,
            ("<init>", _, _) | ("valueOf", "(D)Ljava/math/BigDecimal;", [_, _]) => {
                let (n, s) = match (sig, args) {
                    ("(I)V", [_, a]) => ((*a as i32).into(), 0),
                    ("(J)V", [_, _, _]) => ((api::pair(args, 1)? as i64).into(), 0),
                    ("(Ljava/math/BigInteger;)V", [_, v])
                    | ("(Ljava/math/BigInteger;I)V", [_, v, _]) => {
                        (self.read_big(*v)?, args.get(2).copied().unwrap_or(0) as i32)
                    }
                    ("(Ljava/lang/String;)V", [_, id]) => {
                        if *id == 0 {
                            return self.exception("Ljava/lang/NullPointerException;", "缺少數字");
                        }
                        let text = &self.obj(*id)?.text;
                        ensure!(text.len() <= LIMIT as usize, "十進位輸入過長");
                        let Some(pair) = parse(text) else {
                            return self
                                .exception("Ljava/lang/NumberFormatException;", "無效十進位數");
                        };
                        pair
                    }
                    ("(D)Ljava/math/BigDecimal;", [_, _]) => {
                        let Some((n, s)) =
                            parse(&api::decimal_text(f64::from_bits(api::pair(args, 0)?)))
                        else {
                            return self.exception("Ljava/lang/NumberFormatException;", "非有限數");
                        };
                        return Ok(self.new_decimal(n, s)?.into());
                    }
                    _ => bail!("尚未支援此十進位建構式"),
                };
                self.store_big(first, n)?;
                self.obj_mut(first)?.scalar = s as u64;
                0
            }
            ("equals", "(Ljava/lang/Object;)Z", [a, b]) => self.equal(*a, *b).into(),
            _ => {
                let (n, s) = self.decimal_parts(first)?;
                match (name, sig, args) {
                    ("scale", "()I", [_]) => s as u32,
                    ("precision", "()I", [_]) => n.to_string().trim_start_matches('-').len() as u32,
                    ("signum", "()I", [_]) => n.cmp(&BigInt::from(0)) as i32 as u32,
                    ("unscaledValue", "()Ljava/math/BigInteger;", [_]) => self.new_big(n)?,
                    ("toString" | "toPlainString", "()Ljava/lang/String;", [_]) => {
                        self.string(&formatted(&n, s, name == "toPlainString")?)?
                    }
                    ("doubleValue", "()D", [_]) => {
                        return Ok(format!("{}e{}", n, -i64::from(s)).parse::<f64>()?.to_bits());
                    }
                    ("toBigInteger" | "toBigIntegerExact", "()Ljava/math/BigInteger;", [_]) => {
                        let v =
                            self.rescale(n, s, 0, if name.ends_with("Exact") { 7 } else { 1 })?;
                        self.new_big(v)?
                    }
                    ("longValue" | "longValueExact", "()J", [_])
                    | ("intValue" | "intValueExact", "()I", [_]) => {
                        let exact = name.ends_with("Exact");
                        let v = self.rescale(n, s, 0, if exact { 7 } else { 1 })?;
                        let bytes = v.to_signed_bytes_be();
                        if exact && bytes.len() > if sig == "()J" { 8 } else { 4 } {
                            return self.exception(ARITH, "整數溢位");
                        }
                        let hi = if v.sign() == Sign::Minus { u64::MAX } else { 0 };
                        return Ok(bytes.iter().fold(hi, |a, &b| a << 8 | u64::from(b)));
                    }
                    (
                        "setScale",
                        "(ILjava/math/RoundingMode;)Ljava/math/BigDecimal;",
                        [_, scale, _],
                    )
                    | ("setScale", "(I)Ljava/math/BigDecimal;", [_, scale]) => {
                        let mode = if let Some(&id) = args.get(2) {
                            if id == 0 {
                                return self
                                    .exception("Ljava/lang/NullPointerException;", "缺少捨入模式");
                            }
                            self.obj(id)?.scalar
                        } else {
                            7
                        };
                        let v = self.rescale(n, s, *scale as i32, mode)?;
                        self.new_decimal(v, *scale as i32)?
                    }
                    (
                        "movePointLeft" | "movePointRight" | "scaleByPowerOfTen",
                        "(I)Ljava/math/BigDecimal;",
                        [_, by],
                    ) => {
                        let Some(scale) = (if name == "movePointLeft" {
                            s.checked_add(*by as i32)
                        } else {
                            s.checked_sub(*by as i32)
                        }) else {
                            return self.exception(ARITH, "位數溢位");
                        };
                        let target = if name == "scaleByPowerOfTen" || *by == 0 {
                            scale
                        } else {
                            scale.max(0)
                        };
                        let v = self.rescale(n, scale, target, 7)?;
                        self.new_decimal(v, target)?
                    }
                    (
                        "divide",
                        "(Ljava/math/BigDecimal;Ljava/math/RoundingMode;)Ljava/math/BigDecimal;",
                        [_, other, _],
                    )
                    | (
                        "divide",
                        "(Ljava/math/BigDecimal;ILjava/math/RoundingMode;)Ljava/math/BigDecimal;",
                        [_, other, _, _],
                    ) => {
                        let mode = *args.last().unwrap();
                        if mode == 0 {
                            return self
                                .exception("Ljava/lang/NullPointerException;", "缺少捨入模式");
                        }
                        let mode = self.obj(mode)?.scalar;
                        let scale = if args.len() == 4 { args[2] as i32 } else { s };
                        let (b, t) = self.decimal_parts(*other)?;
                        let delta = i64::from(scale) + i64::from(t) - i64::from(s);
                        ensure!(delta.abs() <= i64::from(LIMIT), "十進位除法展開長度超限");
                        let factor = pow10(delta.unsigned_abs() as i32)?;
                        let q = if delta >= 0 {
                            self.rounded_quotient(n * factor, b, mode)?
                        } else {
                            self.rounded_quotient(n, b * factor, mode)?
                        };
                        self.new_decimal(q, scale)?
                    }
                    ("multiply", "(Ljava/math/BigDecimal;)Ljava/math/BigDecimal;", [_, other]) => {
                        let (b, t) = self.decimal_parts(*other)?;
                        let Some(scale) = s.checked_add(t) else {
                            return self.exception(ARITH, "位數溢位");
                        };
                        self.new_decimal(n * b, scale)?
                    }
                    (
                        "add" | "subtract",
                        "(Ljava/math/BigDecimal;)Ljava/math/BigDecimal;",
                        [_, other],
                    )
                    | (
                        "compareTo",
                        "(Ljava/math/BigDecimal;)I" | "(Ljava/lang/Object;)I",
                        [_, other],
                    ) => {
                        let (b, t) = self.decimal_parts(*other)?;
                        let scale = s.max(t);
                        let a = self.rescale(n, s, scale, 7)?;
                        let b = self.rescale(b, t, scale, 7)?;
                        if name == "compareTo" {
                            a.cmp(&b) as i32 as u32
                        } else {
                            self.new_decimal(if name == "add" { a + b } else { a - b }, scale)?
                        }
                    }
                    _ => bail!("尚未支援此十進位操作"),
                }
            }
        };
        Ok(result.into())
    }
}
