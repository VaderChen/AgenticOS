//! BitSet 共用物件表的字組儲存，容量以 Java 的 64 位元為單位。
use super::*;
impl App {
    fn grow_bits(&mut self, id: u32, bits: usize) -> Result<()> {
        let words = bits.div_ceil(64) * 2;
        let old = self.obj(id)?.items.len();
        if words > old {
            ensure!(words <= 131072, "位元集合過大");
            self.charge((words - old) * 4)?;
            self.obj_mut(id)?.items.resize(words, 0);
        }
        Ok(())
    }
    pub(super) fn bit_set(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, values) = args.split_first().context("缺少位元集合")?;
        let name = m.name.as_str();
        let sig = m.sig.as_str();
        let first = values.first().copied().unwrap_or(0) as usize;
        let words = &self.obj(id)?.items;
        if first > i32::MAX as usize {
            return self.exception(
                if name == "<init>" {
                    "Ljava/lang/NegativeArraySizeException;"
                } else {
                    "Ljava/lang/IndexOutOfBoundsException;"
                },
                "位元索引為負",
            );
        }
        match (name, sig) {
            ("<init>", "()V" | "(I)V") => {
                self.grow_bits(id, if values.is_empty() { 64 } else { first })?
            }
            ("size", "()I") => return Ok(words.len() as u32 * 32),
            ("isEmpty", "()Z") => return Ok(words.iter().all(|&w| w == 0) as u32),
            ("length", "()I") => {
                return Ok(words
                    .iter()
                    .rposition(|w| *w != 0)
                    .map_or(0, |i| (i + 1) as u32 * 32 - words[i].leading_zeros()));
            }
            ("cardinality", "()I") => return Ok(words.iter().map(|w| w.count_ones()).sum()),
            ("get", "(I)Z") => {
                return Ok((words.get(first / 32).copied().unwrap_or(0) >> (first % 32)) & 1);
            }
            ("nextSetBit" | "nextClearBit", "(I)I") => {
                for (i, &word) in words.iter().enumerate().skip(first / 32) {
                    let mut w = if name == "nextSetBit" { word } else { !word };
                    if i == first / 32 {
                        w &= u32::MAX << (first % 32);
                    }
                    if w != 0 {
                        return Ok(i as u32 * 32 + w.trailing_zeros());
                    }
                }
                return Ok(if name == "nextSetBit" {
                    u32::MAX
                } else {
                    first.max(words.len() * 32) as u32
                });
            }
            ("clear", "()V") => self.obj_mut(id)?.items.fill(0),
            ("set" | "clear" | "flip", "(I)V" | "(II)V") | ("set", "(IZ)V" | "(IIZ)V") => {
                let end = if sig.starts_with("(II") {
                    *values.get(1).context("缺少範圍")? as usize
                } else {
                    first + 1
                };
                if end < first || end > i32::MAX as usize + 1 {
                    return self.exception("Ljava/lang/IndexOutOfBoundsException;", "無效位元範圍");
                }
                if end == first {
                    return Ok(0);
                }
                let clear = name == "clear" || sig.ends_with("Z)V") && values.last() == Some(&0);
                if !clear {
                    self.grow_bits(id, end)?;
                }
                let words = &mut self.obj_mut(id)?.items;
                let limit = end.min(words.len() * 32);
                if first >= limit {
                    return Ok(0);
                }
                for i in first / 32..=(limit - 1) / 32 {
                    let lo = first.saturating_sub(i * 32);
                    let hi = (limit - i * 32).min(32);
                    let mask = (u32::MAX << lo) & (u32::MAX >> (32 - hi));
                    if clear {
                        words[i] &= !mask;
                    } else if name == "flip" {
                        words[i] ^= mask;
                    } else {
                        words[i] |= mask;
                    }
                }
            }
            _ => bail!("尚未支援此位元集合操作"),
        }
        Ok(0)
    }
}
