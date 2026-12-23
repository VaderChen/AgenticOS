//! Java Cipher 的 AES/CBC 單次呼叫與 AES/CTR 串流。運算與填充由 RustCrypto 執行。
use super::*;
use aes::cipher::{BlockDecryptMut, BlockEncryptMut, KeyIvInit, block_padding::Pkcs7};
use rand::{RngCore, rngs::OsRng};
use zeroize::Zeroizing;

pub(super) const TYPE: &str = "Ljavax/crypto/Cipher;";
const KEY_ERR: &str = "Ljava/security/InvalidKeyException;";
const PARAM_ERR: &str = "Ljava/security/InvalidAlgorithmParameterException;";

pub(super) const GENERATOR: &str = "Ljavax/crypto/KeyGenerator;";
const CTR: &str = "AES/CTR/NoPadding";
impl App {
    pub(super) fn key_generator(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, a) = args.split_first().context("缺少金鑰產生器")?;
        match (m.name.as_str(), m.sig.as_str(), a) {
            (
                "getInstance",
                "(Ljava/lang/String;Ljava/lang/String;)Ljavax/crypto/KeyGenerator;",
                [provider],
            ) => {
                if *provider == 0 || self.obj(*provider)?.text.is_empty() {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "缺少提供者");
                }
                self.exception("Ljava/security/NoSuchProviderException;", "未登記此提供者")
            }
            ("getInstance", "(Ljava/lang/String;)Ljavax/crypto/KeyGenerator;", []) => {
                if id == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "未提供演算法");
                }
                if !self.obj(id)?.text.eq_ignore_ascii_case("AES") {
                    return self
                        .exception("Ljava/security/NoSuchAlgorithmException;", "未提供此演算法");
                }
                let generator = self.named(GENERATOR, "AES")?;
                self.obj_mut(generator)?.scalar = 128;
                Ok(generator)
            }
            ("getAlgorithm", "()Ljava/lang/String;", []) => self.string("AES"),
            ("init", "(I)V", [bits]) | ("init", "(ILjava/security/SecureRandom;)V", [bits, _]) => {
                if !matches!(bits, 128 | 192 | 256) {
                    return self.exception(
                        "Ljava/security/InvalidParameterException;",
                        "無效的 AES 金鑰長度",
                    );
                }
                let generator = self.obj_mut(id)?;
                generator.scalar = (*bits).into();
                generator.listener = a.get(1).copied().unwrap_or(0);
                Ok(0)
            }
            ("generateKey", "()Ljavax/crypto/SecretKey;", []) => {
                let generator = self.obj(id)?;
                let (size, source) = (generator.scalar as usize / 8, generator.listener);
                ensure!(matches!(size, 16 | 24 | 32), "金鑰產生器未就緒");
                self.charge(size + 80)?;
                let mut bytes = Zeroizing::new(vec![0u8; size]);
                if source == 0 || self.obj(source)?.ty == "Ljava/security/SecureRandom;" {
                    OsRng
                        .try_fill_bytes(bytes.as_mut_slice())
                        .context("系統安全亂數不可用")?;
                } else {
                    ensure!(
                        self.is_type(source, "Ljava/security/SecureRandom;")?,
                        "不支援此亂數來源"
                    );
                    let tmp = self.array("[B", size)?;
                    self.invoke(
                        &Member::new("Ljava/security/SecureRandom;", "nextBytes", "([B)V"),
                        &[source, tmp],
                        0x6e,
                    )?;
                    bytes.copy_from_slice(&self.obj(tmp)?.bytes);
                }
                let key = self.named(key_spec::SECRET, "")?;
                self.obj_mut(key)?.listener = self.intern("AES", None)?;
                self.keys.insert(key, bytes);
                Ok(key)
            }
            _ => bail!("未支援此金鑰產生器操作"),
        }
    }
    fn cipher_ctr(
        &mut self,
        id: u32,
        input: u32,
        range: Option<(u32, u32)>,
        output: Option<(u32, u32)>,
    ) -> Result<u32> {
        use aes::cipher::{StreamCipher, StreamCipherSeek};
        let state = self.obj(id)?;
        let Some(key) = self.keys.get(&state.listener) else {
            return self.exception("Ljava/lang/IllegalStateException;", "尚未初始化 Cipher");
        };
        if input == 0 {
            return self.exception("Ljava/lang/IllegalArgumentException;", "未提供輸入");
        }
        let array = self.obj(input)?;
        ensure!(array.ty == "[B", "需要位元組陣列");
        let (start, n) = range.unwrap_or((0, array.bytes.len() as u32));
        let Some(slice) = array
            .bytes
            .get(start as usize..(start as usize).saturating_add(n as usize))
        else {
            return self.exception("Ljava/lang/IllegalArgumentException;", "輸入範圍錯誤");
        };
        if let Some((out, offset)) = output {
            let dst = self.obj(out)?;
            ensure!(dst.ty == "[B", "需要位元組陣列");
            if offset as u64 + n as u64 > dst.bytes.len() as u64 {
                return self.exception("Ljavax/crypto/ShortBufferException;", "輸出陣列過小");
            }
        }
        let end = state.id.checked_add(n).context("串流長度超限")?;
        let mut result = Zeroizing::new(slice.to_vec());
        macro_rules! apply {
            ($aes:ty) => {{
                let mut cipher = ctr::Ctr128BE::<$aes>::new_from_slices(key, &state.bytes)
                    .context("不適用的金鑰或初始向量")?;
                cipher
                    .try_seek(u64::from(state.id))
                    .map_err(|_| anyhow::anyhow!("串流位置超限"))?;
                cipher
                    .try_apply_keystream(&mut result)
                    .map_err(|_| anyhow::anyhow!("串流長度超限"))?;
            }};
        }
        match key.len() {
            16 => apply!(aes::Aes128),
            24 => apply!(aes::Aes192),
            32 => apply!(aes::Aes256),
            _ => return self.exception(KEY_ERR, "不適用的金鑰"),
        };
        if let Some((out, offset)) = output {
            self.obj_mut(out)?.bytes[offset as usize..offset as usize + n as usize]
                .copy_from_slice(&result);
            self.obj_mut(id)?.id = end;
            Ok(n)
        } else {
            let out = self.array("[B", n as usize)?;
            self.obj_mut(out)?.bytes.copy_from_slice(&result);
            self.obj_mut(id)?.id = 0;
            Ok(out)
        }
    }

    pub(super) fn cipher(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, params) = args.split_first().context("缺少 Cipher 參數")?;
        match (m.name.as_str(), m.sig.as_str(), params) {
            ("getInstance", "(Ljava/lang/String;)Ljavax/crypto/Cipher;", []) => {
                if id == 0 {
                    return self
                        .exception("Ljava/security/NoSuchAlgorithmException;", "缺少演算法");
                }
                let name = self.obj(id)?.text.clone();
                if !name.eq_ignore_ascii_case(CTR)
                    && !name.eq_ignore_ascii_case("AES/CBC/PKCS5Padding")
                    && !name.eq_ignore_ascii_case("AES/CBC/PKCS7Padding")
                {
                    return self
                        .exception("Ljava/security/NoSuchAlgorithmException;", "未提供此演算法");
                }
                self.named(TYPE, &name)
            }
            ("getAlgorithm", "()Ljava/lang/String;", []) => {
                self.string(&self.obj(id)?.text.clone())
            }
            ("getIV", "()[B", []) => {
                if self.obj(id)?.bytes.is_empty() {
                    return Ok(0);
                }
                let out = self.array("[B", 16)?;
                self.obj_mut(out)?.bytes = self.obj(id)?.bytes.clone();
                Ok(out)
            }
            ("getBlockSize", "()I", []) => Ok(16),
            ("init", "(ILjava/security/Key;)V", [mode, key])
            | (
                "init",
                "(ILjava/security/Key;Ljava/security/spec/AlgorithmParameterSpec;)V",
                [mode, key, _],
            ) => {
                let obj = self.obj_mut(id)?;
                obj.listener = 0;
                obj.scalar = 0;
                obj.bytes.clear();
                obj.id = 0;
                if !matches!(*mode, 1 | 2) {
                    return self.exception(
                        "Ljava/security/InvalidParameterException;",
                        "無效的運算模式",
                    );
                }
                let Some(raw) = self.keys.get(key) else {
                    return self.exception(KEY_ERR, "需要金鑰物件");
                };
                if !self
                    .obj(self.obj(*key)?.listener)?
                    .text
                    .eq_ignore_ascii_case("AES")
                    || !matches!(raw.len(), 16 | 24 | 32)
                {
                    return self.exception(KEY_ERR, "不適用的金鑰");
                }
                let param = params.get(2).copied().unwrap_or(0);
                let iv = if param == 0 {
                    if *mode == 2 {
                        return self.exception(
                            if params.len() == 2 {
                                KEY_ERR
                            } else {
                                PARAM_ERR
                            },
                            "缺少初始向量",
                        );
                    }
                    let mut block = vec![0; 16];
                    OsRng
                        .try_fill_bytes(&mut block)
                        .context("無法產生初始向量")?;
                    block
                } else {
                    let p = self.obj(param)?;
                    if p.ty != key_spec::IV || p.bytes.len() != 16 {
                        return self.exception(PARAM_ERR, "無效的初始向量");
                    }
                    p.bytes.clone()
                };
                let obj = self.obj_mut(id)?;
                obj.bytes = iv;
                obj.listener = *key;
                obj.scalar = (*mode).into();
                Ok(0)
            }
            ("update", "([BII[BI)I", [input, i, n, out, j])
                if self.obj(id)?.text.eq_ignore_ascii_case(CTR) =>
            {
                self.cipher_ctr(id, *input, Some((*i, *n)), Some((*out, *j)))
            }
            ("doFinal", "([B)[B", [input]) | ("doFinal", "([BII)[B", [input, _, _]) => {
                if self.obj(id)?.text.eq_ignore_ascii_case(CTR) {
                    let range = if let [_, i, n] = params {
                        Some((*i, *n))
                    } else {
                        None
                    };
                    return self.cipher_ctr(id, *input, range, None);
                }
                let obj = self.obj(id)?;
                let Some(key) = self.keys.get(&obj.listener) else {
                    return self
                        .exception("Ljava/lang/IllegalStateException;", "尚未初始化 Cipher");
                };
                if *input == 0 {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "缺少輸入陣列");
                }
                let src = self.obj(*input)?;
                ensure!(src.ty == "[B", "需要位元組輸入");
                let (start, len) = if let [_, i, n] = params {
                    (*i as usize, *n as usize)
                } else {
                    (0, src.bytes.len())
                };
                let Some(data) = src.bytes.get(start..start.saturating_add(len)) else {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "輸入範圍錯誤");
                };
                let encrypt = obj.scalar == 1;
                if !encrypt && (len == 0 || len % 16 != 0) {
                    return self
                        .exception("Ljavax/crypto/IllegalBlockSizeException;", "輸入長度不符");
                }
                let mut buffer = Zeroizing::new(vec![0u8; len + if encrypt { 16 } else { 0 }]);
                buffer[..len].copy_from_slice(data);
                macro_rules! run {
                    ($aes:ty) => {{
                        if encrypt {
                            let cipher = cbc::Encryptor::<$aes>::new_from_slices(key, &obj.bytes)
                                .context("金鑰或初始向量長度錯誤")?;
                            cipher
                                .encrypt_padded_mut::<Pkcs7>(&mut buffer, len)
                                .map_err(|_| anyhow::anyhow!("輸出長度錯誤"))?
                        } else {
                            let cipher = cbc::Decryptor::<$aes>::new_from_slices(key, &obj.bytes)
                                .context("金鑰或初始向量長度錯誤")?;
                            match cipher.decrypt_padded_mut::<Pkcs7>(&mut buffer) {
                                Ok(data) => data,
                                Err(_) => {
                                    return self.exception(
                                        "Ljavax/crypto/BadPaddingException;",
                                        "無法完成運算",
                                    );
                                }
                            }
                        }
                    }};
                }
                let result = match key.len() {
                    16 => run!(aes::Aes128),
                    24 => run!(aes::Aes192),
                    32 => run!(aes::Aes256),
                    _ => return self.exception(KEY_ERR, "不適用的金鑰"),
                };
                let out = self.array("[B", result.len())?;
                self.obj_mut(out)?.bytes.copy_from_slice(result);
                Ok(out)
            }
            _ => bail!("尚未支援此 Cipher 操作"),
        }
    }
}
