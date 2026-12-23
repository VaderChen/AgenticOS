//! APK 透過 JCA 讀取 DER 憑證和公開金鑰。解析成功不代表簽章或憑證鏈受信任。
use super::*;
use rustls::pki_types::{CertificateDer, SubjectPublicKeyInfoDer};
use spki::{SubjectPublicKeyInfoRef, der::Decode};
pub(super) const PAIR: &str = "Ljava/security/KeyPair;";
pub(super) const GENERATOR: &str = "Ljava/security/KeyPairGenerator;";
pub(super) const PRIVATE: &str = "Ljava/security/PrivateKey;";
pub(super) const PKCS8: &str = "Ljava/security/spec/PKCS8EncodedKeySpec;";
pub(super) const FACTORY: &str = "Ljava/security/cert/CertificateFactory;";
pub(super) const KEY_FACTORY: &str = "Ljava/security/KeyFactory;";
pub(super) const SPEC: &str = "Ljava/security/spec/X509EncodedKeySpec;";
pub(super) const KEY: &str = "Ljava/security/PublicKey;";
const CERT_ERROR: &str = "Ljava/security/cert/CertificateException;";
const NO_ALG: &str = "Ljava/security/NoSuchAlgorithmException;";
const KEY_ERROR: &str = "Ljava/security/spec/InvalidKeySpecException;";
const LIMIT: usize = 1024 * 1024;
fn algorithm(buf: &[u8]) -> Option<&'static str> {
    let info = SubjectPublicKeyInfoRef::from_der(buf).ok()?;
    if info.subject_public_key.as_bytes()?.is_empty() {
        return None;
    }
    match info.algorithm.oid.to_string().as_str() {
        "1.2.840.113549.1.1.1" => Some("RSA"),
        "1.2.840.10045.2.1" => Some("EC"),
        "1.3.101.112" => Some("Ed25519"),
        _ => None,
    }
}
impl App {
    // 指定提供者時只使用它所註冊的服務。缺少實作不能切換至內建驗簽。
    fn jca_service(&mut self, kind: &str, name: u32, provider: u32, by_name: bool) -> Result<u32> {
        if name == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "未指定演算法");
        }
        if provider == 0 || by_name && self.obj(provider)?.text.is_empty() {
            return self.exception("Ljava/lang/IllegalArgumentException;", "缺少提供者");
        }
        let p = if by_name {
            let p = self.provider_api(
                &Member::new(
                    provider::SECURITY,
                    "getProvider",
                    "(Ljava/lang/String;)Ljava/security/Provider;",
                ),
                &[provider],
            )?;
            if p == 0 {
                return self.exception("Ljava/security/NoSuchProviderException;", "未登記此提供者");
            }
            p
        } else {
            provider
        };
        let (label, base) = if kind == KEY_FACTORY {
            ("KeyFactory", "Ljava/security/KeyFactorySpi;")
        } else {
            ("Signature", "Ljava/security/SignatureSpi;")
        };
        let ty = self.intern(label, None)?;
        let service = self.invoke(
            &Member::new(
                provider::TYPE,
                "getService",
                "(Ljava/lang/String;Ljava/lang/String;)Ljava/security/Provider$Service;",
            ),
            &[p, ty, name],
            0x6e,
        )? as u32;
        let Some(spi) = self.provider_spi(p, service, base)? else {
            return self.exception(NO_ALG, "提供者未支援此演算法");
        };
        let result = self.named(kind, &self.obj(name)?.text.clone())?;
        let obj = self.obj_mut(result)?;
        obj.id = p;
        obj.base_context = spi;
        Ok(result)
    }
    fn public_key(&mut self, data: &[u8], requested: Option<&str>) -> Result<u32> {
        let Some(alg) = algorithm(data) else {
            return self.exception(KEY_ERROR, "無效或不支援的公開金鑰");
        };
        if requested.is_some_and(|s| !alg.eq_ignore_ascii_case(s))
            || webpki::RawPublicKeyEntity::try_from(&SubjectPublicKeyInfoDer::from(data)).is_err()
        {
            return self.exception(KEY_ERROR, "公開金鑰格式或演算法不符");
        }
        self.charge(data.len())?;
        let id = self.named(KEY, alg)?;
        self.obj_mut(id)?.bytes = data.to_vec();
        Ok(id)
    }
    // 每次只讀取一份 DER，不取走串流中的下一份憑證。
    fn certificate(&mut self, input: u32) -> Result<u32> {
        if input == 0 {
            return self.exception(CERT_ERROR, "缺少憑證串流");
        }
        let read = Member::new("Ljava/io/InputStream;", "read", "([BII)I");
        let buf = self.array("[B", 4096)?;
        let mut data = Vec::new();
        let read_to = |app: &mut App, data: &mut Vec<u8>, end: usize| -> Result<()> {
            while data.len() < end {
                app.tick()?;
                let len = (end - data.len()).min(4096) as u32;
                let n = app.invoke(&read, &[input, buf, 0, len], 0x6e)? as i32;
                if n <= 0 || n as u32 > len {
                    return app.exception(CERT_ERROR, "無法完整讀取 DER 憑證");
                }
                data.extend_from_slice(&app.obj(buf)?.bytes[..n as usize]);
            }
            Ok(())
        };
        read_to(self, &mut data, 2)?;
        let extra = match data[1] {
            0..=0x7f => 0,
            0x81..=0x83 => (data[1] & 127) as usize,
            _ => return self.exception(CERT_ERROR, "DER 憑證長度編碼無效"),
        };
        read_to(self, &mut data, 2 + extra)?;
        let Ok(header) = spki::der::Header::from_der(&data) else {
            return self.exception(CERT_ERROR, "DER 憑證標頭無效");
        };
        let end = data.len() + u32::from(header.length) as usize;
        if header.tag != spki::der::Tag::Sequence || end > LIMIT {
            return self.exception(CERT_ERROR, "DER 憑證格式或長度無效");
        }
        read_to(self, &mut data, end)?;
        if webpki::EndEntityCert::try_from(&CertificateDer::from(data.as_slice())).is_err() {
            return self.exception(CERT_ERROR, "無效或不支援的 X.509 憑證");
        }
        self.charge(data.len())?;
        let cert = self.named(tls_session::CERT, "")?;
        self.obj_mut(cert)?.bytes = data;
        Ok(cert)
    }
    // 只使用本工作階段建立的金鑰，不存取主機鑰匙圈。限制高成本的產生次數。
    fn generate_rsa_pair(&mut self) -> Result<u32> {
        use rsa::pkcs8::{EncodePrivateKey, EncodePublicKey};
        ensure!(self.generated_pairs < 4, "金鑰產生次數超限");
        self.generated_pairs += 1;
        let secret =
            rsa::RsaPrivateKey::new(&mut rand::rngs::OsRng, 2048).context("建立金鑰失敗")?;
        let public = secret.to_public_key().to_public_key_der()?;
        let private = secret.to_pkcs8_der()?;
        let pk = self.public_key(public.as_bytes(), Some("RSA"))?;
        let sk = self.named(PRIVATE, "RSA")?;
        self.charge(private.as_bytes().len())?;
        self.obj_mut(sk)?.bytes = private.as_bytes().to_owned();
        let pair = self.named(PAIR, "")?;
        self.obj_mut(pair)?.items = vec![pk, sk];
        Ok(pair)
    }
    pub(super) fn certificate_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        match (m.owner.as_str(), m.name.as_str(), m.sig.as_str(), args) {
            (
                FACTORY,
                "getInstance",
                "(Ljava/lang/String;)Ljava/security/cert/CertificateFactory;",
                [name],
            ) => {
                if *name == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "未指定憑證類型");
                }
                let typ = self.obj(*name)?.text.clone();
                if !matches!(typ.to_ascii_uppercase().as_str(), "X509" | "X.509") {
                    return self.exception(CERT_ERROR, "不支援的憑證類型");
                }
                self.named(FACTORY, &typ)
            }
            (
                FACTORY,
                "generateCertificate",
                "(Ljava/io/InputStream;)Ljava/security/cert/Certificate;",
                [_, input],
            ) => self.certificate(*input),
            (
                tls_session::CERT | "Ljava/security/cert/Certificate;",
                "getPublicKey",
                "()Ljava/security/PublicKey;",
                [id],
            ) => {
                let der = CertificateDer::from(self.obj(*id)?.bytes.as_slice());
                let Ok(cert) = webpki::EndEntityCert::try_from(&der) else {
                    return self.exception(CERT_ERROR, "X.509 憑證無效");
                };
                let key = cert.subject_public_key_info();
                self.public_key(key.as_ref(), None)
            }
            (
                KEY_FACTORY,
                "getInstance",
                "(Ljava/lang/String;)Ljava/security/KeyFactory;",
                [name],
            ) => {
                if *name == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "未指定金鑰演算法");
                }
                let alg = self.obj(*name)?.text.clone();
                if !matches!(alg.to_ascii_uppercase().as_str(), "RSA" | "EC" | "ED25519") {
                    return self.exception(NO_ALG, "不支援的金鑰演算法");
                }
                self.named(KEY_FACTORY, &alg)
            }
            (
                KEY_FACTORY,
                "getInstance",
                "(Ljava/lang/String;Ljava/security/Provider;)Ljava/security/KeyFactory;",
                [name, p],
            ) => self.jca_service(KEY_FACTORY, *name, *p, false),
            (
                KEY_FACTORY,
                "getInstance",
                "(Ljava/lang/String;Ljava/lang/String;)Ljava/security/KeyFactory;",
                [name, p],
            ) => self.jca_service(KEY_FACTORY, *name, *p, true),
            (KEY_FACTORY, "getProvider", "()Ljava/security/Provider;", [id])
                if self.obj(*id)?.id != 0 =>
            {
                Ok(self.obj(*id)?.id)
            }
            (
                GENERATOR,
                "getInstance",
                "(Ljava/lang/String;)Ljava/security/KeyPairGenerator;",
                [name],
            ) => {
                if *name == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "未指定演算法");
                }
                if !self.obj(*name)?.text.eq_ignore_ascii_case("RSA") {
                    return self.exception(NO_ALG, "沒有此金鑰產生器");
                }
                self.named(GENERATOR, "RSA")
            }
            (GENERATOR, "initialize", "(I)V", [_, 2048]) => Ok(0),
            (GENERATOR, "initialize", "(I)V", [_, _]) => self.exception(
                "Ljava/security/InvalidParameterException;",
                "僅支援 RSA 2048",
            ),
            (GENERATOR, "generateKeyPair" | "genKeyPair", "()Ljava/security/KeyPair;", [_]) => {
                self.generate_rsa_pair()
            }
            (
                PAIR,
                "<init>",
                "(Ljava/security/PublicKey;Ljava/security/PrivateKey;)V",
                [pair, pk, sk],
            ) => {
                self.obj_mut(*pair)?.items = vec![*pk, *sk];
                Ok(0)
            }
            (PAIR, "getPublic", "()Ljava/security/PublicKey;", [pair])
            | (PAIR, "getPrivate", "()Ljava/security/PrivateKey;", [pair]) => self
                .obj(*pair)?
                .items
                .get(usize::from(m.name == "getPrivate"))
                .copied()
                .context("金鑰對未初始化"),
            (
                KEY_FACTORY,
                "generatePrivate",
                "(Ljava/security/spec/KeySpec;)Ljava/security/PrivateKey;",
                [factory, spec],
            ) if self.obj(*factory)?.base_context == 0 => {
                if *spec == 0
                    || self.obj(*spec)?.ty != PKCS8
                    || !self.obj(*factory)?.text.eq_ignore_ascii_case("RSA")
                    || ring::signature::RsaKeyPair::from_pkcs8(&self.obj(*spec)?.bytes).is_err()
                {
                    return self.exception(KEY_ERROR, "無效或不支援的 PKCS#8 金鑰");
                }
                let key = self.named(PRIVATE, "RSA")?;
                self.charge(self.obj(*spec)?.bytes.len())?;
                self.obj_mut(key)?.bytes = self.obj(*spec)?.bytes.clone();
                Ok(key)
            }
            (SPEC | PKCS8, "<init>", "([B)V", [id, src]) => {
                if *src == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "未指定金鑰資料");
                }
                let bytes = &self.obj(*src)?.bytes;
                ensure!(bytes.len() <= LIMIT, "金鑰過大");
                self.charge(bytes.len())?;
                self.obj_mut(*id)?.bytes = self.obj(*src)?.bytes.clone();
                Ok(0)
            }
            (
                KEY_FACTORY,
                "generatePublic",
                "(Ljava/security/spec/KeySpec;)Ljava/security/PublicKey;",
                [id, spec],
            ) => {
                let spi = self.obj(*id)?.base_context;
                if spi != 0 {
                    return Ok(self.invoke(
                        &Member::new(
                            "Ljava/security/KeyFactorySpi;",
                            "engineGeneratePublic",
                            &m.sig,
                        ),
                        &[spi, *spec],
                        0x6e,
                    )? as u32);
                }
                if *spec == 0 || self.obj(*spec)?.ty != SPEC {
                    return self.exception(KEY_ERROR, "需要 X.509 公開金鑰規格");
                }
                self.public_key(
                    &self.obj(*spec)?.bytes.clone(),
                    Some(&self.obj(*id)?.text.clone()),
                )
            }
            (FACTORY, "getType", "()Ljava/lang/String;", [id])
            | (
                KEY_FACTORY | GENERATOR | KEY | PRIVATE,
                "getAlgorithm",
                "()Ljava/lang/String;",
                [id],
            ) => self.string(&self.obj(*id)?.text.clone()),
            (KEY | SPEC, "getFormat", "()Ljava/lang/String;", [_]) => self.string("X.509"),
            (PRIVATE | PKCS8, "getFormat", "()Ljava/lang/String;", [_]) => self.string("PKCS#8"),
            (KEY | SPEC | PRIVATE | PKCS8, "getEncoded", "()[B", [id]) => {
                let arr = self.array("[B", self.obj(*id)?.bytes.len())?;
                self.obj_mut(arr)?.bytes = self.obj(*id)?.bytes.clone();
                Ok(arr)
            }
            _ => bail!("尚未支援此憑證操作"),
        }
    }
}

// 驗簽僅委派給 WebPKI 的已登記演算法。錯誤的演算法、編碼或簽章一律無法通過。
pub(super) const SIGNATURE: &str = "Ljava/security/Signature;";
const SIG_ERROR: &str = "Ljava/security/SignatureException;";
const MAX_SIGNED: usize = 4 * 1024 * 1024;
type Verifier = &'static dyn rustls::pki_types::SignatureVerificationAlgorithm;
fn verifier(alg: &str) -> Option<(&'static str, &'static [Verifier])> {
    use webpki::ring::*;
    static ALGORITHMS: &[(&str, &str, &[Verifier])] = &[
        ("SHA256WITHRSA", "RSA", &[RSA_PKCS1_2048_8192_SHA256]),
        ("SHA384WITHRSA", "RSA", &[RSA_PKCS1_2048_8192_SHA384]),
        ("SHA512WITHRSA", "RSA", &[RSA_PKCS1_2048_8192_SHA512]),
        // WebPKI 同時核對 SPKI 的曲線識別碼及實際簽章。雜湊演算法固定由 JCA 名稱指定。
        (
            "SHA256WITHECDSA",
            "EC",
            &[ECDSA_P256_SHA256, ECDSA_P384_SHA256],
        ),
        (
            "SHA384WITHECDSA",
            "EC",
            &[ECDSA_P256_SHA384, ECDSA_P384_SHA384],
        ),
        ("ED25519", "Ed25519", &[ED25519]),
    ];
    ALGORITHMS
        .iter()
        .find(|row| row.0 == alg)
        .map(|&(_, key, schemes)| (key, schemes))
}
impl App {
    pub(super) fn signature_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少簽章參數")?;
        let name = m.name.as_str();
        let sig = m.sig.as_str();
        if name == "getInstance"
            && let [p] = tail
        {
            return match sig {
                "(Ljava/lang/String;Ljava/security/Provider;)Ljava/security/Signature;" => {
                    self.jca_service(SIGNATURE, id, *p, false)
                }
                "(Ljava/lang/String;Ljava/lang/String;)Ljava/security/Signature;" => {
                    self.jca_service(SIGNATURE, id, *p, true)
                }
                _ => bail!("未支援此簽章提供者參數"),
            };
        }
        if name == "getInstance" && sig == "(Ljava/lang/String;)Ljava/security/Signature;" {
            if id == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少演算法名稱");
            }
            let alg = self.obj(id)?.text.clone();
            if verifier(&alg.to_ascii_uppercase()).is_none() {
                return self.exception(NO_ALG, "不支援此驗簽演算法");
            }
            return self.named(SIGNATURE, &alg);
        }
        let data = self.obj(id)?;
        let alg = data.text.clone();
        let spi = data.base_context;
        if spi != 0 {
            let base = "Ljava/security/SignatureSpi;";
            let call = |app: &mut App, op: &str, sig: &str, args: &[u32]| -> Result<u32> {
                Ok(app.invoke(&Member::new(base, op, sig), args, 0x6e)? as u32)
            };
            return match (name, sig, tail) {
                ("getProvider", "()Ljava/security/Provider;", []) => Ok(data.id),
                ("getAlgorithm", "()Ljava/lang/String;", []) => self.string(&alg),
                ("initVerify", "(Ljava/security/PublicKey;)V", [key]) => {
                    self.obj_mut(id)?.listener = 0;
                    call(self, "engineInitVerify", sig, &[spi, *key])?;
                    self.obj_mut(id)?.listener = *key;
                    Ok(0)
                }
                ("update" | "verify", _, _) if data.listener == 0 => {
                    self.exception(SIG_ERROR, "尚未設定驗簽金鑰")
                }
                ("update", "([B)V" | "([BII)V", [array, ..])
                | ("verify", "([B)Z" | "([BII)Z", [array, ..]) => {
                    if *array == 0 || self.obj(*array)?.ty != "[B" {
                        return self
                            .exception("Ljava/lang/IllegalArgumentException;", "缺少驗簽資料");
                    }
                    let bytes = &self.obj(*array)?.bytes;
                    let (start, len) = match tail {
                        [_] => (0, bytes.len()),
                        [_, s, n] => (*s as usize, *n as usize),
                        _ => bail!("驗簽參數錯誤"),
                    };
                    let Some(part) = bytes.get(start..start.saturating_add(len)) else {
                        return self
                            .exception("Ljava/lang/IllegalArgumentException;", "驗簽範圍超界");
                    };
                    if name == "update" {
                        return call(
                            self,
                            "engineUpdate",
                            "([BII)V",
                            &[spi, *array, start as u32, len as u32],
                        );
                    }
                    let arg = if len == bytes.len() {
                        *array
                    } else {
                        let slice = part.to_vec();
                        let arr = self.array("[B", len)?;
                        self.obj_mut(arr)?.bytes = slice;
                        arr
                    };
                    call(self, "engineVerify", "([B)Z", &[spi, arg])
                }
                ("update", "(B)V", [v]) => call(self, "engineUpdate", sig, &[spi, *v]),
                ("update", "(Ljava/nio/ByteBuffer;)V", [buf]) => {
                    let bytes = self.consume_bytes(*buf, MAX_SIGNED)?;
                    let len = bytes.len();
                    let arr = self.array("[B", len)?;
                    self.obj_mut(arr)?.bytes = bytes;
                    call(self, "engineUpdate", "([BII)V", &[spi, arr, 0, len as u32])
                }
                _ => bail!("未支援此驗簽服務操作 {name}{sig}"),
            };
        }
        let (key_type, schemes) = verifier(&alg.to_ascii_uppercase()).context("無效的簽章物件")?;
        let public = data.listener;
        let remaining = MAX_SIGNED.saturating_sub(data.bytes.len());
        match (name, sig, tail) {
            ("getAlgorithm", "()Ljava/lang/String;", []) => return self.string(&alg),
            ("initVerify", "(Ljava/security/PublicKey;)V", [key]) => {
                let key = *key;
                if key == 0 || self.obj(key)?.ty != KEY || self.obj(key)?.text != key_type {
                    return self
                        .exception("Ljava/security/InvalidKeyException;", "不相符的驗簽金鑰");
                }
                let state = self.obj_mut(id)?;
                state.listener = key;
                state.bytes.clear();
                return Ok(0);
            }
            ("update" | "verify", _, _) if public == 0 => {
                return self.exception(SIG_ERROR, "尚未設定驗簽金鑰");
            }
            ("update", "(Ljava/nio/ByteBuffer;)V", [buffer]) => {
                let chunk = self.consume_bytes(*buffer, remaining)?;
                self.charge(chunk.len())?;
                self.obj_mut(id)?.bytes.extend_from_slice(&chunk);
                return Ok(0);
            }
            ("update", "(B)V", [value]) => {
                ensure!(remaining != 0, "待驗簽資料超限");
                self.charge(1)?;
                self.obj_mut(id)?.bytes.push(*value as u8);
                return Ok(0);
            }
            ("update", "([B)V" | "([BII)V", _) | ("verify", "([B)Z" | "([BII)Z", _) => (),
            _ => bail!("尚未支援此簽章操作 {name}{sig}"),
        }
        let array = *tail.first().context("缺少簽章資料")?;
        if array == 0 {
            return self.exception("Ljava/lang/IllegalArgumentException;", "未提供驗簽資料");
        }
        let bytes = &self.obj(array)?.bytes;
        let (start, len) = match tail {
            [_] => (0, bytes.len()),
            [_, a, n] => (*a as usize, *n as usize),
            _ => bail!("驗簽參數無效"),
        };
        let Some(slice) = bytes.get(start..start.saturating_add(len)) else {
            return self.exception("Ljava/lang/IllegalArgumentException;", "驗簽範圍超界");
        };
        if name == "update" {
            ensure!(len <= remaining, "待驗簽資料超限");
            self.charge(len)?;
            let slice = self.obj(array)?.bytes[start..start + len].to_vec();
            self.obj_mut(id)?.bytes.extend_from_slice(&slice);
            return Ok(0);
        }
        let der = SubjectPublicKeyInfoDer::from(self.obj(public)?.bytes.as_slice());
        let key = webpki::RawPublicKeyEntity::try_from(&der)
            .map_err(|_| anyhow::anyhow!("無效驗簽金鑰"))?;
        let data = &self.obj(id)?.bytes;
        let verified = schemes
            .iter()
            .any(|&scheme| key.verify_signature(scheme, data, slice).is_ok());
        self.obj_mut(id)?.bytes.clear();
        Ok(verified.into())
    }
}
