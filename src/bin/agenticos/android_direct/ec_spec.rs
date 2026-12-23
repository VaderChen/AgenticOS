//! Java EC 規格僅保存公開參數。金鑰匯入與驗簽由憑證模組另外處理。
use super::*;
pub(super) const FIELD: &str = "Ljava/security/spec/ECFieldFp;";
pub(super) const POINT: &str = "Ljava/security/spec/ECPoint;";
pub(super) const CURVE: &str = "Ljava/security/spec/EllipticCurve;";
pub(super) const PARAMS: &str = "Ljava/security/spec/ECParameterSpec;";
pub(super) const PUBLIC: &str = "Ljava/security/spec/ECPublicKeySpec;";
pub(super) const NAMED: &str = "Ljava/security/spec/ECGenParameterSpec;";
const BAD: &str = "Ljava/lang/IllegalArgumentException;";
impl App {
    pub(super) fn ec_spec(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少 EC 規格")?;
        let kind = self.obj(id)?.ty.clone();
        let op = m.name.as_str();
        let sig = m.sig.as_str();
        if op == "<init>" {
            let big = big_integer::TYPE;
            let types: &[&str] = match (kind.as_str(), sig) {
                (FIELD, "(Ljava/math/BigInteger;)V") => &[big],
                (POINT, "(Ljava/math/BigInteger;Ljava/math/BigInteger;)V") => &[big, big],
                (
                    CURVE,
                    "(Ljava/security/spec/ECField;Ljava/math/BigInteger;Ljava/math/BigInteger;)V",
                ) => &[FIELD, big, big],
                (
                    PARAMS,
                    "(Ljava/security/spec/EllipticCurve;Ljava/security/spec/ECPoint;Ljava/math/BigInteger;I)V",
                ) => &[CURVE, POINT, big, "I"],
                (PUBLIC, "(Ljava/security/spec/ECPoint;Ljava/security/spec/ECParameterSpec;)V") => {
                    &[POINT, PARAMS]
                }
                (NAMED, "(Ljava/lang/String;)V") => &["Ljava/lang/String;"],
                _ => bail!("尚未支援此 EC 參數建構子 {kind}{sig}"),
            };
            ensure!(
                types.len() == rest.len() && self.obj(id)?.items.is_empty(),
                "EC 參數個數或狀態錯誤"
            );
            for (&item, &ty) in rest.iter().zip(types) {
                if ty == "I" {
                    continue;
                }
                if item == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少 EC 參數");
                }
                if self.obj(item)?.ty != ty {
                    return self.exception(BAD, "不支援此 EC 參數型別");
                }
            }
            match kind.as_str() {
                FIELD if self.read_big(rest[0])? <= 0.into() => {
                    return self.exception(BAD, "模數必須為正數");
                }
                CURVE => {
                    let p = *self
                        .obj(rest[0])?
                        .items
                        .first()
                        .context("未設定 EC 質數域")?;
                    let p = self.read_big(p)?;
                    for &item in &rest[1..] {
                        let n = self.read_big(item)?;
                        if n < 0.into() || n >= p {
                            return self.exception(BAD, "曲線係數超出欄位範圍");
                        }
                    }
                }
                PARAMS if self.read_big(rest[2])? <= 0.into() || rest[3] as i32 <= 0 => {
                    return self.exception(BAD, "階與餘因子必須為正數");
                }
                PUBLIC if self.obj(rest[0])?.items.is_empty() => {
                    return self.exception(BAD, "公開金鑰不可使用無窮遠點");
                }
                _ => {}
            }
            // 僅具實值相等語意的三種物件需要比較鍵。每段加上長度以保留數值分界。
            let mut key = Vec::new();
            if matches!(kind.as_str(), FIELD | POINT | CURVE) {
                for &item in rest {
                    let part = &self.obj(item)?.bytes;
                    ensure!(!part.is_empty(), "EC 參數尚未初始化");
                    key.extend_from_slice(&(part.len() as u32).to_be_bytes());
                    key.extend_from_slice(part);
                }
            }
            self.charge(key.len() + 4 * rest.len())?;
            let obj = self.obj_mut(id)?;
            obj.items = rest.to_vec();
            obj.bytes = key;
            return Ok(0);
        }
        let idx = match (kind.as_str(), op, sig, rest) {
            (FIELD, "getP", "()Ljava/math/BigInteger;", [])
            | (POINT, "getAffineX", "()Ljava/math/BigInteger;", [])
            | (CURVE, "getField", "()Ljava/security/spec/ECField;", [])
            | (PARAMS, "getCurve", "()Ljava/security/spec/EllipticCurve;", [])
            | (PUBLIC, "getW", "()Ljava/security/spec/ECPoint;", [])
            | (NAMED, "getName", "()Ljava/lang/String;", []) => 0,
            (POINT, "getAffineY", "()Ljava/math/BigInteger;", [])
            | (CURVE, "getA", "()Ljava/math/BigInteger;", [])
            | (PARAMS, "getGenerator", "()Ljava/security/spec/ECPoint;", [])
            | (PUBLIC, "getParams", "()Ljava/security/spec/ECParameterSpec;", []) => 1,
            (CURVE, "getB", "()Ljava/math/BigInteger;", [])
            | (PARAMS, "getOrder", "()Ljava/math/BigInteger;", []) => 2,
            (PARAMS, "getCofactor", "()I", []) => 3,
            (CURVE, "getSeed", "()[B", []) => return Ok(0),
            (FIELD, "getFieldSize", "()I", []) => {
                let p = *self.obj(id)?.items.first().context("未初始化的質數域")?;
                return Ok(self.read_big(p)?.bits() as u32);
            }
            (_, "equals", "(Ljava/lang/Object;)Z", [other]) => {
                return Ok(self.equal(id, *other).into());
            }
            (FIELD | POINT | CURVE, "hashCode", "()I", []) => {
                return Ok(self
                    .obj(id)?
                    .bytes
                    .iter()
                    .fold(0u32, |h, b| h.wrapping_mul(31).wrapping_add(*b as u32)));
            }
            (_, "hashCode", "()I", []) => return Ok(id),
            _ => bail!("尚未支援此 EC 參數操作 {op}{sig}"),
        };
        if kind == POINT && self.obj(id)?.items.is_empty() {
            return Ok(0);
        }
        self.obj(id)?
            .items
            .get(idx)
            .copied()
            .context("EC 參數未初始化")
    }
}
