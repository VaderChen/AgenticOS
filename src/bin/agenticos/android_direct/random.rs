//! java.util.Random 的可重現序列，僅用於一般 Java 操作。
//! SecureRandom 維持獨立的系統亂數來源。
use super::*;
pub(super) const TYPE: &str = "Ljava/util/Random;";
const MULT: u64 = 0x5deece66d;
const MASK: u64 = (1 << 48) - 1;
impl App {
    fn random_bits(&mut self, id: u32, n: u32) -> Result<u32> {
        if self.obj(id)?.ty != TYPE {
            return self
                .invoke(&Member::new(TYPE, "next", "(I)I"), &[id, n], 0x6e)
                .map(|v| v as u32);
        }
        self.next_random(id, n)
    }
    fn next_random(&mut self, id: u32, n: u32) -> Result<u32> {
        ensure!((1..=32).contains(&n), "位元數無效");
        let seed = &mut self.obj_mut(id)?.scalar;
        *seed = seed.wrapping_mul(MULT).wrapping_add(11) & MASK;
        Ok((*seed >> (48 - n)) as u32)
    }
    pub(super) fn random_api(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, rest) = args.split_first().context("缺少亂數物件")?;
        Ok(match (m.name.as_str(), m.sig.as_str(), rest) {
            ("<init>", "()V", []) | ("<init>" | "setSeed", "(J)V", [_, _]) => {
                let seed = if rest.is_empty() {
                    rand::random()
                } else {
                    api::pair(rest, 0)?
                };
                self.obj_mut(id)?.scalar = (seed ^ MULT) & MASK;
                0
            }
            ("next", "(I)I", [n]) => self.next_random(id, *n)?.into(),
            ("nextInt", "()I", []) => self.random_bits(id, 32)?.into(),
            ("nextInt", "(I)I", [bound]) => {
                if *bound as i32 <= 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "隨機數上限無效");
                }
                loop {
                    self.tick()?;
                    let bits = self.random_bits(id, 31)?;
                    if bound.is_power_of_two() {
                        break (u64::from(*bound) * u64::from(bits)) >> 31;
                    }
                    let x = bits % bound;
                    if bits - x + (bound - 1) <= i32::MAX as u32 {
                        break u64::from(x);
                    }
                }
            }
            ("nextBoolean", "()Z", []) => self.random_bits(id, 1)?.into(),
            ("nextFloat", "()F", []) => {
                ((self.random_bits(id, 24)? as f32 / (1u32 << 24) as f32).to_bits()).into()
            }
            ("nextLong", "()J", []) => {
                let hi = u64::from(self.random_bits(id, 32)?) << 32;
                hi.wrapping_add(self.random_bits(id, 32)? as i32 as u64)
            }
            ("nextDouble", "()D", []) => {
                let v = (u64::from(self.random_bits(id, 26)?) << 27)
                    | u64::from(self.random_bits(id, 27)?);
                (v as f64 / (1u64 << 53) as f64).to_bits()
            }
            ("nextBytes", "([B)V", [b]) => {
                if *b == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少陣列");
                }
                ensure!(self.obj(*b)?.ty == "[B", "需要位元組陣列");
                let n = self.obj(*b)?.bytes.len();
                for pos in (0..n).step_by(4) {
                    let bits = if self.obj(id)?.ty == TYPE {
                        self.next_random(id, 32)?
                    } else {
                        self.invoke(&Member::new(TYPE, "nextInt", "()I"), &[id], 0x6e)? as u32
                    };
                    let count = 4.min(n - pos);
                    self.obj_mut(*b)?.bytes[pos..pos + count]
                        .copy_from_slice(&bits.to_le_bytes()[..count]);
                }
                0
            }
            _ => bail!("尚未支援此亂數操作"),
        })
    }
}
