//! 包含兩端的 Android Range。端點委派給原類別的 Comparable，保留自訂順序。
use super::*;
pub(super) const RANGE: &str = "Landroid/util/Range;";

impl App {
    fn endpoint_cmp(&mut self, a: u32, b: u32) -> Result<i32> {
        if a == 0 || b == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "區間端點不可為空");
        }
        Ok(self.invoke(
            &Member::new(
                "Ljava/lang/Comparable;",
                "compareTo",
                "(Ljava/lang/Object;)I",
            ),
            &[a, b],
            0x72,
        )? as i32)
    }
    fn endpoints(&self, id: u32) -> Result<(u32, u32)> {
        let o = self.obj(id)?;
        ensure!(o.ty == RANGE && o.items.len() == 2, "需要已初始化的區間");
        Ok((o.items[0], o.items[1]))
    }
    fn new_range(&mut self, id: u32, lo: u32, hi: u32) -> Result<u32> {
        if self.endpoint_cmp(lo, hi)? > 0 {
            return self.exception("Ljava/lang/IllegalArgumentException;", "區間下限大於上限");
        }
        let out = if id == 0 { self.named(RANGE, "")? } else { id };
        self.charge(8)?;
        self.obj_mut(out)?.items = vec![lo, hi];
        Ok(if id == 0 { out } else { 0 })
    }
    pub(super) fn range_equals(&mut self, id: u32, other: u32) -> Result<bool> {
        if other == 0 || self.obj(other)?.ty != RANGE {
            return Ok(false);
        }
        let (a, b) = self.endpoints(id)?;
        let (c, d) = self.endpoints(other)?;
        Ok(self.element_equal(a, c)? && self.element_equal(b, d)?)
    }
    pub(super) fn range_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少區間物件")?;
        let (name, sig) = (m.name.as_str(), m.sig.as_str());
        ensure!(
            types::methods(RANGE).any(|(n, s, _)| n == name && s == sig),
            "區間操作簽章錯誤"
        );
        match (name, params) {
            ("create", [hi]) => return self.new_range(0, id, *hi),
            ("<init>", [lo, hi]) => return self.new_range(id, *lo, *hi),
            ("equals", [other]) => return Ok(self.range_equals(id, *other)?.into()),
            _ => (),
        }
        let (lo, hi) = self.endpoints(id)?;
        match (name, params) {
            ("getLower", []) => Ok(lo),
            ("getUpper", []) => Ok(hi),
            ("hashCode", []) => {
                Ok((31 ^ self.element_hash(lo)?).wrapping_mul(31) ^ self.element_hash(hi)?)
            }
            ("toString", []) => {
                let string = Member::new("Ljava/lang/Object;", "toString", "()Ljava/lang/String;");
                let lower = self.invoke(&string, &[lo], 0x6e)? as u32;
                let upper = self.invoke(&string, &[hi], 0x6e)? as u32;
                self.string(&format!(
                    "[{}, {}]",
                    self.obj(lower)?.text,
                    self.obj(upper)?.text
                ))
            }
            ("clamp", [value]) => Ok(if self.endpoint_cmp(*value, lo)? < 0 {
                lo
            } else if self.endpoint_cmp(*value, hi)? > 0 {
                hi
            } else {
                *value
            }),
            ("contains" | "extend" | "intersect", _) => {
                if params.contains(&0) {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少端點");
                }
                let (a, b, other) = match params {
                    [range] if sig.starts_with("(Landroid/util/Range;") => {
                        let (a, b) = self.endpoints(*range)?;
                        (a, b, *range)
                    }
                    [point] => (*point, *point, 0),
                    [a, b] => (*a, *b, 0),
                    _ => bail!("區間參數錯誤"),
                };
                let l = self.endpoint_cmp(a, lo)?;
                let h = self.endpoint_cmp(b, hi)?;
                if name == "contains" {
                    return Ok((l >= 0 && h <= 0).into());
                }
                let extend = name == "extend";
                let (left, right) = if extend {
                    (l < 0, h > 0)
                } else {
                    (l > 0, h < 0)
                };
                if !left && !right {
                    return Ok(id);
                }
                if other != 0
                    && (if extend {
                        l <= 0 && h >= 0
                    } else {
                        l >= 0 && h <= 0
                    })
                {
                    return Ok(other);
                }
                self.new_range(0, if left { a } else { lo }, if right { b } else { hi })
            }
            _ => bail!("尚未支援此區間操作"),
        }
    }
}
