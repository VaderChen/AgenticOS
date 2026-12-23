//! Java MessageDigest 以 RustCrypto 提供相容的串流摘要。
use super::*;
use sha2::{Digest, Sha224, Sha256, Sha384, Sha512, digest::DynDigest};

pub(super) const TYPE: &str = "Ljava/security/MessageDigest;";
pub(super) type State = Box<dyn DynDigest>;

impl App {
    pub(super) fn digest_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少摘要參數")?;
        let (name, sig) = (m.name.as_str(), m.sig.as_str());
        if name == "isEqual" && sig == "([B[B)Z" {
            use subtle::ConstantTimeEq;
            let rhs = *params.first().context("缺少比較目標")?;
            if id == rhs {
                return Ok(1);
            }
            if id == 0 || rhs == 0 {
                return Ok(0);
            }
            return Ok(bool::from(
                self.obj(id)?
                    .bytes
                    .as_slice()
                    .ct_eq(self.obj(rhs)?.bytes.as_slice()),
            )
            .into());
        }
        if name == "getInstance" && sig == "(Ljava/lang/String;)Ljava/security/MessageDigest;" {
            if id == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少演算法");
            }
            let algorithm = self.obj(id)?.text.to_ascii_uppercase();
            let context: State = match algorithm.as_str() {
                "MD5" => Box::new(md5::Md5::new()),
                "SHA-224" | "SHA224" => Box::new(Sha224::new()),
                "SHA-256" | "SHA256" => Box::new(Sha256::new()),
                "SHA-384" | "SHA384" => Box::new(Sha384::new()),
                "SHA-512" | "SHA512" => Box::new(Sha512::new()),
                _ => return self.exception("Ljava/security/NoSuchAlgorithmException;", &algorithm),
            };
            self.charge(std::mem::size_of_val(context.as_ref()))?;
            let result = self.named(TYPE, &algorithm)?;
            self.digests.insert(result, context);
            return Ok(result);
        }
        // 由 DEX 宣告的 MessageDigest 子類別保有自己的 SPI，不能拿平台的摘要狀態取代。
        if let ("<init>", "(Ljava/lang/String;)V", [algorithm]) = (name, sig, params) {
            return self
                .put_instance_field(
                    id,
                    &Member::new(TYPE, "algorithm", "Ljava/lang/String;"),
                    u64::from(*algorithm),
                )
                .map(|_| 0);
        }
        let Some(ctx) = self.digests.get(&id) else {
            let invoke = |app: &mut App, op: &str, sig: &str, a: &[u32]| -> Result<u32> {
                Ok(app.invoke(
                    &Member::new("Ljava/security/MessageDigestSpi;", op, sig),
                    a,
                    0x6e,
                )? as u32)
            };
            return match (name, sig, params) {
                ("getAlgorithm", "()Ljava/lang/String;", []) => Ok(self
                    .obj(id)?
                    .fields
                    .get(&Member::new(TYPE, "algorithm", "Ljava/lang/String;"))
                    .copied()
                    .unwrap_or_default()
                    as u32),
                ("getDigestLength", "()I", []) => invoke(self, "engineGetDigestLength", sig, args),
                ("reset", "()V", []) => invoke(self, "engineReset", sig, args),
                ("update", "(B)V" | "([BII)V", _) => invoke(self, "engineUpdate", sig, args),
                ("digest", "()[B", []) => invoke(self, "engineDigest", sig, args),
                ("update", "([B)V", [input]) | ("digest", "([B)[B", [input]) => {
                    if *input == 0 {
                        return self.exception("Ljava/lang/NullPointerException;", "缺少摘要輸入");
                    }
                    let len = self.obj(*input)?.bytes.len() as u32;
                    invoke(self, "engineUpdate", "([BII)V", &[id, *input, 0, len])?;
                    if name == "digest" {
                        invoke(self, "engineDigest", "()[B", &[id])
                    } else {
                        Ok(0)
                    }
                }
                _ => bail!("尚未支援此摘要子類別操作 {name}{sig}"),
            };
        };
        let size = ctx.output_size();
        match (name, sig, params) {
            ("getAlgorithm", "()Ljava/lang/String;", []) => {
                return self.string(&self.obj(id)?.text.clone());
            }
            ("clone", "()Ljava/lang/Object;", []) => {
                self.charge(std::mem::size_of_val(ctx.as_ref()))?;
                let state = self.digests[&id].clone();
                let copy = self.named(TYPE, &self.obj(id)?.text.clone())?;
                self.digests.insert(copy, state);
                return Ok(copy);
            }
            ("getDigestLength", "()I", []) => return Ok(size as u32),
            ("reset", "()V", []) => self.digests.get_mut(&id).unwrap().reset(),
            ("update", "(B)V", [b]) => self.digests.get_mut(&id).unwrap().update(&[*b as u8]),
            ("digest", "([BII)I", [dest, offset, len]) => {
                let off = *offset as usize;
                if *dest == 0 || off.saturating_add(*len as usize) > self.obj(*dest)?.bytes.len() {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "摘要輸出範圍超界");
                }
                if (*len as usize) < size {
                    return self.exception("Ljava/security/DigestException;", "摘要輸出空間不足");
                }
                let output = self.digests.get_mut(&id).unwrap().finalize_reset();
                self.obj_mut(*dest)?.bytes[off..off + size].copy_from_slice(&output);
                return Ok(size as u32);
            }
            ("update", "(Ljava/nio/ByteBuffer;)V", [source]) => {
                let data = self.consume_bytes(*source, 16 * 1024 * 1024)?;
                self.digests.get_mut(&id).unwrap().update(&data);
            }
            ("digest", "()[B", []) => (),
            ("digest", "([B)[B", [input])
            | ("update", "([B)V", [input])
            | ("update", "([BII)V", [input, _, _]) => {
                if *input == 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "缺少位元組陣列");
                }
                let src = self.obj(*input)?;
                ensure!(src.ty == "[B", "摘要來源不是位元組陣列");
                let (start, len) = if let [_, offset, len] = params {
                    (*offset as usize, *len as usize)
                } else {
                    (0, src.bytes.len())
                };
                if start.saturating_add(len) > src.bytes.len() {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "摘要範圍越界");
                }
                self.digests
                    .get_mut(&id)
                    .unwrap()
                    .update(&self.objects[*input as usize].bytes[start..start + len]);
            }
            _ => bail!("尚未支援此摘要操作"),
        }
        if name != "digest" {
            return Ok(0);
        }
        let array = self.array("[B", size)?;
        let digest = self.digests.get_mut(&id).unwrap().finalize_reset();
        self.obj_mut(array)?.bytes.copy_from_slice(&digest);
        Ok(array)
    }
}

// Java Mac 只使用客體明確提供的金鑰。與 APK 簽章驗證及主機憑證分開。
use ring::hmac;
pub(super) const MAC: &str = "Ljavax/crypto/Mac;";
#[derive(Clone)]
pub(super) struct Mac {
    algorithm: hmac::Algorithm,
    running: Option<(hmac::Key, hmac::Context)>,
}
impl App {
    pub(super) fn mac_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少 Mac 參數")?;
        let (name, sig) = (m.name.as_str(), m.sig.as_str());
        if name == "getInstance" && sig == "(Ljava/lang/String;)Ljavax/crypto/Mac;" {
            if id == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "未指定演算法");
            }
            let algorithm = match self.obj(id)?.text.to_ascii_uppercase().as_str() {
                "HMACSHA1" => hmac::HMAC_SHA1_FOR_LEGACY_USE_ONLY,
                "HMACSHA256" => hmac::HMAC_SHA256,
                "HMACSHA384" => hmac::HMAC_SHA384,
                "HMACSHA512" => hmac::HMAC_SHA512,
                _ => {
                    return self.exception(
                        "Ljava/security/NoSuchAlgorithmException;",
                        "不支援此訊息鑑別演算法",
                    );
                }
            };
            self.charge(size_of::<Mac>())?;
            let out = self.named(MAC, "")?;
            self.obj_mut(out)?.listener = id;
            self.macs.insert(
                out,
                Mac {
                    algorithm,
                    running: None,
                },
            );
            return Ok(out);
        }
        let state = self.macs.get(&id).context("未建立訊息鑑別器")?;
        let alg = state.algorithm;
        let size = alg.digest_algorithm().output_len();
        match (name, sig, params) {
            ("getAlgorithm", "()Ljava/lang/String;", []) => return Ok(self.obj(id)?.listener),
            ("getMacLength", "()I", []) => return Ok(size as u32),
            ("clone", "()Ljava/lang/Object;", []) => {
                let cloned = state.clone();
                self.charge(size_of::<Mac>())?;
                let out = self.named(MAC, "")?;
                self.obj_mut(out)?.listener = self.obj(id)?.listener;
                self.macs.insert(out, cloned);
                return Ok(out);
            }
            ("init", "(Ljava/security/Key;)V", [key])
            | (
                "init",
                "(Ljava/security/Key;Ljava/security/spec/AlgorithmParameterSpec;)V",
                [key, 0],
            ) => {
                let Some(bytes) = self.keys.get(key) else {
                    return self.exception(
                        "Ljava/security/InvalidKeyException;",
                        "需要工作階段的原始金鑰",
                    );
                };
                let key = hmac::Key::new(alg, bytes);
                let ctx = hmac::Context::with_key(&key);
                self.macs.get_mut(&id).unwrap().running = Some((key, ctx));
                return Ok(0);
            }
            ("reset", "()V", []) => {
                if let Some((key, ctx)) = &mut self.macs.get_mut(&id).unwrap().running {
                    *ctx = hmac::Context::with_key(key);
                }
                return Ok(0);
            }
            _ => (),
        }
        if state.running.is_none() {
            return self.exception("Ljava/lang/IllegalStateException;", "未初始化訊息鑑別器");
        }
        let single;
        let mut out = None;
        let input: &[u8] = match (name, sig, params) {
            ("update", "(B)V", [b]) => {
                single = [*b as u8];
                &single
            }
            ("update", "([B)V", [a]) | ("doFinal", "([B)[B", [a]) => {
                if *a == 0 {
                    &[]
                } else {
                    &self.obj(*a)?.bytes
                }
            }
            ("update", "([BII)V", [a, offset, count]) => {
                let start = *offset as usize;
                let Some(data) = self.obj(*a)?.bytes.get(start..start + *count as usize) else {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "訊息範圍無效");
                };
                data
            }
            ("doFinal", "([BI)V", [a, offset]) => {
                let start = *offset as usize;
                if *a == 0 || start + size > self.obj(*a)?.bytes.len() {
                    return self.exception("Ljavax/crypto/ShortBufferException;", "輸出長度不足");
                }
                out = Some((*a, start));
                &[]
            }
            ("doFinal", "()[B", []) => &[],
            _ => bail!("未支援此訊息鑑別操作"),
        };
        let mut ctx = state.running.as_ref().unwrap().1.clone();
        ctx.update(input);
        let (key, active) = self.macs.get_mut(&id).unwrap().running.as_mut().unwrap();
        if name == "update" {
            *active = ctx;
            return Ok(0);
        }
        let tag = ctx.sign();
        *active = hmac::Context::with_key(key);
        let (array, start) = match out {
            Some(v) => v,
            None => (self.array("[B", size)?, 0),
        };
        self.obj_mut(array)?.bytes[start..start + size].copy_from_slice(tag.as_ref());
        Ok(if out.is_some() { 0 } else { array })
    }
}
