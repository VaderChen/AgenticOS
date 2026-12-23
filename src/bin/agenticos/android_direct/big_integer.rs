//! Java 大整數使用最短的二補數表示，值與輸出陣列分別扣除工作階段的記憶體額度。
use super::*;
use num_bigint_dig::{BigInt, Sign};

pub(super) const TYPE: &str = "Ljava/math/BigInteger;";
const MAX_BYTES: usize = 8192;
const FORMAT: &str = "Ljava/lang/NumberFormatException;";
const ARITHMETIC: &str = "Ljava/lang/ArithmeticException;";

pub(super) fn power(mut base: BigInt, mut n: u32) -> BigInt {
    let mut value = BigInt::from(1);
    while n > 0 {
        if n & 1 != 0 {
            value *= &base;
        }
        n >>= 1;
        if n > 0 {
            base = &base * &base;
        }
    }
    value
}
impl App {
    pub(super) fn store_big(&mut self, id: u32, value: BigInt) -> Result<()> {
        let mut bytes = value.to_signed_bytes_be();
        if bytes.is_empty() {
            bytes.push(0);
        }
        ensure!(bytes.len() <= MAX_BYTES, "大整數長度超限");
        self.charge(bytes.len())?;
        self.obj_mut(id)?.bytes = bytes;
        Ok(())
    }
    pub(super) fn new_big(&mut self, n: BigInt) -> Result<u32> {
        let id = self.named(TYPE, "")?;
        self.store_big(id, n)?;
        Ok(id)
    }
    pub(super) fn read_big(&mut self, id: u32) -> Result<BigInt> {
        if id == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少大整數");
        }
        self.big_value(id)
    }
    pub(super) fn big_value(&self, id: u32) -> Result<BigInt> {
        let obj = self.obj(id)?;
        ensure!(obj.ty == TYPE && !obj.bytes.is_empty(), "無效的大整數");
        Ok(BigInt::from_signed_bytes_be(&obj.bytes))
    }
    pub(super) fn big_low(&self, id: u32) -> Result<u64> {
        let bytes = &self.obj(id)?.bytes;
        let high = if *bytes.first().context("未初始化的大整數")? & 128 != 0 {
            u64::MAX
        } else {
            0
        };
        Ok(bytes[bytes.len().saturating_sub(8)..]
            .iter()
            .fold(high, |n, &b| (n << 8) | u64::from(b)))
    }
    pub(super) fn big_integer(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (name, sig) = (m.name.as_str(), m.sig.as_str());
        match (name, sig, args) {
            ("valueOf", "(J)Ljava/math/BigInteger;", [_, _]) => {
                let value = api::pair(args, 0)? as i64;
                let key = match value {
                    0 => "ZERO",
                    1 => "ONE",
                    10 => "TEN",
                    _ => return self.new_big(value.into()),
                };
                Ok(self.static_field(&Member::new(TYPE, key, TYPE))? as u32)
            }
            ("<init>", "(Ljava/lang/String;)V", [id, input])
            | ("<init>", "(Ljava/lang/String;I)V", [id, input, _]) => {
                if *input == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "空字串參照");
                }
                let text = &self.obj(*input)?.text;
                let radix = args.get(2).copied().unwrap_or(10);
                ensure!(text.len() <= 2 * MAX_BYTES, "大整數輸入過長");
                let digits = text.strip_prefix(['+', '-']).unwrap_or(text);
                if !(2..=36).contains(&radix)
                    || digits.is_empty()
                    || !digits.chars().all(|c| c.is_digit(radix))
                {
                    return self.exception(FORMAT, "無效的數字或進位");
                }
                let Some(n) = BigInt::parse_bytes(text.as_bytes(), radix) else {
                    return self.exception(FORMAT, "無效的大整數");
                };
                self.store_big(*id, n)?;
                Ok(0)
            }
            ("<init>", "(ILjava/util/Random;)V", [id, bits, rng]) => {
                if (*bits as i32) < 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "位元數不可為負");
                }
                if *rng == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少亂數來源");
                }
                ensure!((*bits as usize) < MAX_BYTES * 8, "大整數長度超限");
                let length = (*bits as usize).div_ceil(8);
                let buffer = self.array("[B", length)?;
                self.invoke(
                    &Member::new(random::TYPE, "nextBytes", "([B)V"),
                    &[*rng, buffer],
                    0x6e,
                )?;
                let bytes = &mut self.obj_mut(buffer)?.bytes;
                if let Some(first) = bytes.first_mut() {
                    *first &= u8::MAX >> (length * 8 - *bits as usize);
                }
                let n = BigInt::from_bytes_be(Sign::Plus, bytes);
                self.store_big(*id, n)?;
                Ok(0)
            }
            ("<init>", "([B)V", [id, input]) | ("<init>", "(I[B)V", [id, _, input]) => {
                if *input == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少位元組陣列");
                }
                let obj = self.obj(*input)?;
                ensure!(
                    obj.ty == "[B" && obj.bytes.len() <= MAX_BYTES,
                    "大整數位元組輸入錯誤或過長"
                );
                let n = if args.len() == 2 {
                    if obj.bytes.is_empty() {
                        return self.exception(FORMAT, "空的二補數");
                    }
                    BigInt::from_signed_bytes_be(&obj.bytes)
                } else {
                    let sign = match args[1] as i32 {
                        -1 => Sign::Minus,
                        1 => Sign::Plus,
                        0 if obj.bytes.iter().all(|&b| b == 0) => Sign::NoSign,
                        _ => return self.exception(FORMAT, "不合法的大整數符號"),
                    };
                    BigInt::from_bytes_be(sign, &obj.bytes)
                };
                self.store_big(*id, n)?;
                Ok(0)
            }
            ("toByteArray", "()[B", [id]) => {
                let data = self.obj(*id)?.bytes.clone();
                let a = self.array("[B", data.len())?;
                self.obj_mut(a)?.bytes = data;
                Ok(a)
            }
            ("equals", "(Ljava/lang/Object;)Z", [id, b]) => Ok(self.equal(*id, *b).into()),
            ("intValue", "()I", [id]) => Ok(self.big_low(*id)? as u32),
            ("hashCode", "()I", [id]) => {
                let (sign, bytes) = self.read_big(*id)?.to_bytes_be();
                let mut hash = 0u32;
                for group in bytes.rchunks(4).rev() {
                    let word = group.iter().fold(0u32, |a, &b| (a << 8) | u32::from(b));
                    hash = hash.wrapping_mul(31).wrapping_add(word);
                }
                Ok(if sign == Sign::Minus {
                    hash.wrapping_neg()
                } else {
                    hash
                })
            }
            ("toString", "()Ljava/lang/String;", [id])
            | ("toString", "(I)Ljava/lang/String;", [id, _]) => {
                let radix = args
                    .get(1)
                    .copied()
                    .filter(|r| (2..=36).contains(r))
                    .unwrap_or(10);
                let text = self.read_big(*id)?.to_str_radix(radix);
                self.string(&text)
            }
            ("signum", "()I", [id]) => Ok(match self.read_big(*id)?.sign() {
                Sign::Plus => 1,
                Sign::Minus => u32::MAX,
                _ => 0,
            }),
            ("bitLength", "()I", [id]) => {
                let n = self.read_big(*id)?;
                Ok(if n.sign() == Sign::Minus {
                    (-n - BigInt::from(1)).bits()
                } else {
                    n.bits()
                } as u32)
            }
            ("pow", "(I)Ljava/math/BigInteger;", [id, e]) => {
                if (*e as i32) < 0 {
                    return self.exception(ARITHMETIC, "不可使用負指數");
                }
                let n = self.read_big(*id)?;
                // 先以位數下界排除過大的結果，避免尚未扣除配額就建立巨大暫存值。
                if (n.bits().saturating_sub(1) as u64) * u64::from(*e) > (MAX_BYTES * 8) as u64 {
                    return self.exception(ARITHMETIC, "大整數次方超限");
                }
                self.new_big(power(n, *e))
            }
            ("shiftLeft" | "shiftRight", "(I)Ljava/math/BigInteger;", [id, count]) => {
                let n = self.read_big(*id)?;
                let delta = i64::from(*count as i32) * if name == "shiftRight" { -1 } else { 1 };
                if n.sign() == Sign::NoSign || delta == 0 {
                    return Ok(*id);
                }
                if delta > 0 {
                    if delta + n.bits() as i64 > (MAX_BYTES * 8) as i64 {
                        return self.exception(ARITHMETIC, "大整數左移超限");
                    }
                    self.new_big(n << delta as usize)
                } else {
                    let bits = (-delta as usize).min(n.bits());
                    self.new_big(n >> bits)
                }
            }
            ("testBit", "(I)Z", [id, bit]) => {
                if (*bit as i32) < 0 {
                    return self.exception(ARITHMETIC, "位元位置不可為負數");
                }
                let bytes = &self.obj(*id)?.bytes;
                let idx = *bit as usize / 8;
                let byte = if idx >= bytes.len() {
                    return Ok((bytes[0] >> 7).into());
                } else {
                    bytes[bytes.len() - 1 - idx]
                };
                Ok(u32::from(byte >> (*bit % 8) & 1))
            }
            ("negate" | "abs", "()Ljava/math/BigInteger;", [id]) => {
                let n = self.read_big(*id)?;
                if name == "abs" && n.sign() != Sign::Minus {
                    return Ok(*id);
                }
                self.new_big(-n)
            }
            ("compareTo", "(Ljava/math/BigInteger;)I" | "(Ljava/lang/Object;)I", [a, b]) => {
                Ok(self.read_big(*a)?.cmp(&self.read_big(*b)?) as i32 as u32)
            }
            (
                "add" | "subtract" | "multiply" | "or" | "divide" | "remainder" | "mod",
                "(Ljava/math/BigInteger;)Ljava/math/BigInteger;",
                [a, b],
            )
            | ("divideAndRemainder", "(Ljava/math/BigInteger;)[Ljava/math/BigInteger;", [a, b]) => {
                let a = self.read_big(*a)?;
                let b = self.read_big(*b)?;
                let n = match name {
                    "add" => a + b,
                    "subtract" => a - b,
                    "multiply" => a * b,
                    "or" => a | b,
                    _ if b.sign() == Sign::NoSign => {
                        return self.exception(ARITHMETIC, "除數不可為零");
                    }
                    "divide" => a / b,
                    "remainder" => a % b,
                    "mod" if b.sign() == Sign::Minus => {
                        return self.exception(ARITHMETIC, "模數必須為正數");
                    }
                    "mod" => {
                        let r = a % &b;
                        if r.sign() == Sign::Minus { r + b } else { r }
                    }
                    _ => {
                        let q = self.new_big(&a / &b)?;
                        let r = self.new_big(a % b)?;
                        let arr = self.array("[Ljava/math/BigInteger;", 2)?;
                        self.obj_mut(arr)?.items.copy_from_slice(&[q, r]);
                        return Ok(arr);
                    }
                };
                self.new_big(n)
            }
            _ => bail!("尚未支援此大整數 API"),
        }
    }
}
