//! Java 金鑰和參數物件。副本只存於工作階段，不把內容轉成診斷文字。
use super::*;
use subtle::ConstantTimeEq;
use zeroize::Zeroizing;

pub(super) const SECRET: &str = "Ljavax/crypto/spec/SecretKeySpec;";
pub(super) const IV: &str = "Ljavax/crypto/spec/IvParameterSpec;";
pub(super) const GCM: &str = "Ljavax/crypto/spec/GCMParameterSpec;";
pub(super) type KeyMap = HashMap<u32, Zeroizing<Vec<u8>>>;
const ARG: &str = "Ljava/lang/IllegalArgumentException;";
impl App {
    pub(super) fn key_spec(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少參數物件")?;
        let ty = self.obj(id)?.ty.as_str();
        match (ty, m.name.as_str(), m.sig.as_str(), params) {
            (SECRET, "getAlgorithm", "()Ljava/lang/String;", []) => {
                return Ok(self.obj(id)?.listener);
            }
            (SECRET, "getFormat", "()Ljava/lang/String;", []) => return self.string("RAW"),
            (SECRET, "getEncoded", "()[B", []) => {
                let bytes = self.keys.get(&id).context("金鑰未初始化")?;
                let copy = self.array("[B", bytes.len())?;
                self.objects[copy as usize]
                    .bytes
                    .copy_from_slice(&self.keys[&id]);
                return Ok(copy);
            }
            (SECRET, "equals", "(Ljava/lang/Object;)Z", [other]) => {
                return Ok(self.equal(id, *other).into());
            }
            (SECRET, "hashCode", "()I", []) => {
                let alg = &self.obj(self.obj(id)?.listener)?.text;
                // 同名同值的物件須有相同雜湊碼。
                return Ok(services::string_hash(&alg.to_ascii_lowercase()));
            }
            (IV | GCM, "getIV", "()[B", []) => {
                let copy = self.array("[B", self.obj(id)?.bytes.len())?;
                self.obj_mut(copy)?.bytes = self.obj(id)?.bytes.clone();
                return Ok(copy);
            }
            (GCM, "getTLen", "()I", []) => return Ok(self.obj(id)?.scalar as u32),
            (_, "<init>", _, _) => (),
            _ => bail!("不支援此金鑰或參數操作"),
        }
        let (source, offset, len, algorithm, bits) = match (ty, m.sig.as_str(), params) {
            (SECRET, "([BLjava/lang/String;)V", [data, alg]) => (*data, 0, None, *alg, 0),
            (SECRET, "([BIILjava/lang/String;)V", [data, start, len, alg]) => {
                (*data, *start, Some(*len), *alg, 0)
            }
            (IV, "([B)V", [data]) => (*data, 0, None, 0, 0),
            (IV, "([BII)V", [data, start, len]) => (*data, *start, Some(*len), 0, 0),
            (GCM, "(I[B)V", [bits, data]) => (*data, 0, None, 0, *bits),
            (GCM, "(I[BII)V", [bits, data, start, len]) => (*data, *start, Some(*len), 0, *bits),
            _ => bail!("不支援的參數建構子"),
        };
        let secret = ty == SECRET;
        if source == 0 || secret && algorithm == 0 || (bits as i32) < 0 {
            return self.exception(
                if ty == IV && len.is_none() {
                    "Ljava/lang/NullPointerException;"
                } else {
                    ARG
                },
                "參數無效",
            );
        }
        let array = self.obj(source)?;
        ensure!(array.ty == "[B", "參數來源型別錯誤");
        if secret {
            ensure!(
                self.obj(algorithm)?.ty == "Ljava/lang/String;",
                "演算法名稱型別無效"
            );
        }
        let offset = offset as usize;
        let length = len.map_or(array.bytes.len(), |n| n as usize);
        if offset.saturating_add(length) > array.bytes.len() || secret && length == 0 {
            return self.exception(ARG, "參數範圍無效");
        }
        self.charge(80 + length)?;
        let data = self.obj(source)?.bytes[offset..offset + length].to_vec();
        if secret {
            self.keys.insert(id, Zeroizing::new(data));
            self.obj_mut(id)?.listener = algorithm;
        } else {
            let obj = self.obj_mut(id)?;
            obj.bytes = data;
            obj.scalar = bits.into();
        }
        Ok(0)
    }
    pub(super) fn same_key(&self, a: u32, b: u32) -> bool {
        let (Some(x), Some(y)) = (self.keys.get(&a), self.keys.get(&b)) else {
            return false;
        };
        let name = |id| {
            self.obj(id)
                .and_then(|o| self.obj(o.listener))
                .map(|o| o.text.as_str())
        };
        name(a).is_ok_and(|l| name(b).is_ok_and(|r| l.eq_ignore_ascii_case(r)))
            && bool::from(x.as_slice().ct_eq(y.as_slice()))
    }
}
