//! 僅提供已通過 TLS 伺服器憑證與主機名稱驗證的工作階段給 Java。
//! 自訂 HostnameVerifier 可以再拒絕連線。它無法取消平台驗證。
use super::*;
pub(super) const SESSION: &str = "Ljavax/net/ssl/SSLSession;";
pub(super) const VERIFIER: &str = "Ljavax/net/ssl/HostnameVerifier;";
pub(super) const CERT: &str = "Ljava/security/cert/X509Certificate;";
const PEER_ERROR: &str = "Ljavax/net/ssl/SSLPeerUnverifiedException;";
impl App {
    pub(super) fn verify_session(
        &mut self,
        verifier: u32,
        name: &str,
        conn: &rustls::ClientConnection,
    ) -> Result<()> {
        if self.default_verifier(verifier) {
            return Ok(());
        }
        let chain = conn.peer_certificates().context("未收到已驗證的憑證鏈")?;
        ensure!(
            !chain.is_empty() && chain.len() <= 32,
            "伺服器憑證鏈長度無效"
        );
        let session = self.named(SESSION, name)?;
        let mut peer = Vec::with_capacity(chain.len());
        for der in chain {
            self.charge(der.len() + 4)?;
            let cert = self.named(CERT, "")?;
            self.obj_mut(cert)?.bytes = der.as_ref().to_vec();
            peer.push(cert);
        }
        let host = self.string(name)?;
        let cipher = conn
            .negotiated_cipher_suite()
            .context("未協商 TLS 加密套件")?;
        let suite = self.string(&format!("{:?}", cipher.suite()).replacen("TLS13_", "TLS_", 1))?;
        let info = self.obj_mut(session)?;
        info.id = host;
        info.listener = suite;
        info.scalar = match conn.protocol_version() {
            Some(rustls::ProtocolVersion::TLSv1_2) => 12,
            Some(rustls::ProtocolVersion::TLSv1_3) => 13,
            _ => bail!("不接受此 TLS 版本"),
        };
        info.items = peer;
        let ok = self.invoke(
            &Member::new(
                VERIFIER,
                "verify",
                "(Ljava/lang/String;Ljavax/net/ssl/SSLSession;)Z",
            ),
            &[verifier, host, session],
            0x72,
        )?;
        if ok != 1 {
            return self.exception(PEER_ERROR, "應用程式拒絕伺服器主機名稱");
        }
        Ok(())
    }
    pub(super) fn session_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        match (m.owner.as_str(), m.name.as_str(), m.sig.as_str(), args) {
            (
                VERIFIER,
                "verify",
                "(Ljava/lang/String;Ljavax/net/ssl/SSLSession;)Z",
                [id, host, session],
            ) => {
                if !self.default_verifier(*id) || *host == 0 || *session == 0 {
                    return Ok(0);
                }
                let s = self.obj(*session)?;
                Ok((s.ty == SESSION
                    && !s.items.is_empty()
                    && s.text.eq_ignore_ascii_case(&self.obj(*host)?.text))
                    as u32)
            }
            (SESSION, "getPeerCertificates", "()[Ljava/security/cert/Certificate;", [id]) => {
                let peer = self.obj(*id)?.items.clone();
                if peer.is_empty() {
                    return self.exception(PEER_ERROR, "沒有伺服器憑證");
                }
                let list = self.array("[Ljava/security/cert/Certificate;", peer.len())?;
                self.obj_mut(list)?.items = peer;
                Ok(list)
            }
            (SESSION, "getPeerHost", "()Ljava/lang/String;", [id]) => Ok(self.obj(*id)?.id),
            (SESSION, "getPeerPort", "()I", [_]) => Ok(443),
            (SESSION, "getCipherSuite", "()Ljava/lang/String;", [id]) => {
                Ok(self.obj(*id)?.listener)
            }
            (SESSION, "getProtocol", "()Ljava/lang/String;", [id]) => {
                self.string(if self.obj(*id)?.scalar == 13 {
                    "TLSv1.3"
                } else {
                    "TLSv1.2"
                })
            }
            // X509Certificate 子類別由 DEX 定義。建構時只指定類型，編碼與公開金鑰由子類別提供。
            (CERT, "<init>", "()V", [id]) if self.is_type(*id, CERT)? => {
                let typ = self.string("X.509")?;
                self.obj_mut(*id)?.listener = typ;
                Ok(0)
            }
            (CERT, "getType", "()Ljava/lang/String;", [id]) => {
                let typ = self.obj(*id)?.listener;
                if typ != 0 {
                    Ok(typ)
                } else {
                    self.string("X.509")
                }
            }
            (CERT, "getEncoded", "()[B", [id]) => {
                let buf = self.obj(*id)?.bytes.clone();
                let arr = self.array("[B", buf.len())?;
                self.obj_mut(arr)?.bytes = buf;
                Ok(arr)
            }
            (CERT, "getSubjectAlternativeNames", "()Ljava/util/Collection;", [id]) => {
                // 網路介面只允許 DNS 網域。由現有 WebPKI 解析器列出 SAN，
                // 不以此清單實作平台憑證或名稱驗證。
                let buf = self.obj(*id)?.bytes.clone();
                let der = rustls::pki_types::CertificateDer::from(buf.as_slice());
                let Ok(cert) = webpki::EndEntityCert::try_from(&der) else {
                    return self.exception(
                        "Ljava/security/cert/CertificateParsingException;",
                        "憑證格式錯誤",
                    );
                };
                let result = self.named("Ljava/util/ArrayList;", "")?;
                for (kind, text) in cert
                    .valid_dns_names()
                    .map(|s| (2, s))
                    .chain(cert.valid_uri_names().map(|s| (6, s)))
                {
                    ensure!(self.obj(result)?.items.len() < 2048, "憑證名稱過多");
                    self.charge(12)?;
                    let kind = self.box_result("I", kind)?;
                    let value = self.string(text)?;
                    let pair = self.named("Ljava/util/ArrayList;", "")?;
                    self.obj_mut(pair)?.items = vec![kind, value];
                    self.obj_mut(result)?.items.push(pair);
                }
                if self.obj(result)?.items.is_empty() {
                    return Ok(0);
                }
                Ok(result)
            }
            _ => bail!("尚未支援此 TLS 工作階段操作"),
        }
    }
}
