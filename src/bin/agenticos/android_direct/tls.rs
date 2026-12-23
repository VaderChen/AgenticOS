//! Java TLS 用戶端組態。只建立 TLS 狀態，此處沒有網路或外部檔案存取權。
use super::*;
use rustls::{ClientConfig, RootCertStore, version};
use std::sync::{Arc, OnceLock};

pub(super) const HTTPS: &str = "Ljavax/net/ssl/HttpsURLConnection;";
pub(super) const CONTEXT: &str = "Ljavax/net/ssl/SSLContext;";
pub(super) const SPI: &str = "Ljavax/net/ssl/SSLContextSpi;";
pub(super) const SOCKET: &str = "Ljavax/net/ssl/SSLSocket;";
pub(super) const SERVER_FACTORY: &str = "Ljavax/net/ssl/SSLServerSocketFactory;";
pub(super) const FACTORY: &str = "Ljavax/net/ssl/SSLSocketFactory;";
const INIT: &str =
    "([Ljavax/net/ssl/KeyManager;[Ljavax/net/ssl/TrustManager;Ljava/security/SecureRandom;)V";
const KEY_FACTORY: &str = "Ljavax/net/ssl/KeyManagerFactory;";
const TRUST_FACTORY: &str = "Ljavax/net/ssl/TrustManagerFactory;";
const XKEY: &str = "Ljavax/net/ssl/X509KeyManager;";
const XTRUST: &str = "Ljavax/net/ssl/X509TrustManager;";
pub(super) fn manager(ty: &str) -> bool {
    matches!(ty, KEY_FACTORY | TRUST_FACTORY | XKEY | XTRUST)
}
// 工作階段不匯入主機身分或用戶端私鑰。憑證鏈驗證與 HTTPS 共用信任根。
fn roots() -> Arc<RootCertStore> {
    static ROOTS: OnceLock<Arc<RootCertStore>> = OnceLock::new();
    ROOTS
        .get_or_init(|| {
            Arc::new(RootCertStore::from_iter(
                webpki_roots::TLS_SERVER_ROOTS.iter().cloned(),
            ))
        })
        .clone()
}
impl App {
    fn check_server_chain(&mut self, chain: u32, auth: u32) -> Result<u32> {
        if chain == 0
            || self.obj(chain)?.items.is_empty()
            || auth == 0
            || self.obj(auth)?.text.is_empty()
        {
            return self.exception(
                "Ljava/lang/IllegalArgumentException;",
                "缺少憑證鏈或驗證方法",
            );
        }
        let ids = self.obj(chain)?.items.clone();
        let fail = "Ljava/security/cert/CertificateException;";
        if ids.len() > 32 || ids.contains(&0) {
            return self.exception(fail, "憑證鏈長度或內容無效");
        }
        let mut chain = Vec::new();
        let mut total = 0usize;
        for id in ids {
            let der = self.invoke(
                &Member::new("Ljava/security/cert/Certificate;", "getEncoded", "()[B"),
                &[id],
                0x6e,
            )? as u32;
            if der == 0 || self.obj(der)?.ty != "[B" {
                return self.exception(fail, "無法讀取憑證");
            }
            let buf = &self.obj(der)?.bytes;
            total += buf.len();
            if total > 1024 * 1024 {
                return self.exception(fail, "憑證過大");
            }
            chain.push(rustls::pki_types::CertificateDer::from(buf.clone()));
        }
        let verified = rustls::server::ParsedCertificate::try_from(&chain[0]).and_then(|ee| {
            rustls::client::verify_server_cert_signed_by_trust_anchor(
                &ee,
                &roots(),
                &chain[1..],
                rustls::pki_types::UnixTime::now(),
                rustls::crypto::ring::default_provider()
                    .signature_verification_algorithms
                    .all,
            )
        });
        if verified.is_err() {
            return self.exception(fail, "無法驗證伺服器憑證鏈");
        }
        Ok(0)
    }
    pub(super) fn manager_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        self.ensure_tls_provider()?;
        let owner = m.owner.as_str();
        let key = owner == KEY_FACTORY;
        match (owner, m.name.as_str(), m.sig.as_str(), args) {
            (KEY_FACTORY | TRUST_FACTORY, "getDefaultAlgorithm", "()Ljava/lang/String;", []) => {
                let name = self.intern(
                    if key {
                        "ssl.KeyManagerFactory.algorithm"
                    } else {
                        "ssl.TrustManagerFactory.algorithm"
                    },
                    None,
                )?;
                self.provider_api(
                    &Member::new(
                        provider::SECURITY,
                        "getProperty",
                        "(Ljava/lang/String;)Ljava/lang/String;",
                    ),
                    &[name],
                )
            }
            (KEY_FACTORY | TRUST_FACTORY, "getInstance", _, [alg]) => {
                if *alg == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少演算法");
                }
                let name = self.obj(*alg)?.text.clone();
                if !["PKIX", "X509", "X.509"]
                    .iter()
                    .any(|v| v.eq_ignore_ascii_case(&name))
                {
                    return self.exception(ALGORITHM_ERROR, "不支援的管理員演算法");
                }
                self.named(owner, &name)
            }
            (KEY_FACTORY | TRUST_FACTORY, "getAlgorithm", "()Ljava/lang/String;", [id]) => {
                self.string(&self.obj(*id)?.text.clone())
            }
            (KEY_FACTORY | TRUST_FACTORY, "getProvider", "()Ljava/security/Provider;", [_]) => {
                Ok(self.tls.builtin)
            }
            (KEY_FACTORY, "init", "(Ljava/security/KeyStore;[C)V", [id, 0, 0])
            | (TRUST_FACTORY, "init", "(Ljava/security/KeyStore;)V", [id, 0]) => {
                let manager = self.named(if key { XKEY } else { XTRUST }, "")?;
                self.obj_mut(*id)?.listener = manager;
                Ok(0)
            }
            (KEY_FACTORY | TRUST_FACTORY, "init", _, _) => self.exception(
                "Ljava/security/KeyStoreException;",
                "不支援自訂金鑰或信任庫",
            ),
            (KEY_FACTORY, "getKeyManagers", "()[Ljavax/net/ssl/KeyManager;", [id])
            | (TRUST_FACTORY, "getTrustManagers", "()[Ljavax/net/ssl/TrustManager;", [id]) => {
                let manager = self.obj(*id)?.listener;
                if manager == 0 {
                    return self.exception("Ljava/lang/IllegalStateException;", "管理員尚未初始化");
                }
                let list = self.array(&m.sig[2..], 1)?;
                self.obj_mut(list)?.items[0] = manager;
                Ok(list)
            }
            (
                XKEY,
                "chooseClientAlias"
                | "chooseServerAlias"
                | "getServerAliases"
                | "getClientAliases"
                | "getPrivateKey"
                | "getCertificateChain",
                _,
                _,
            ) => Ok(0),
            (
                XTRUST,
                "checkServerTrusted",
                "([Ljava/security/cert/X509Certificate;Ljava/lang/String;)V",
                [_, chain, auth],
            ) => self.check_server_chain(*chain, *auth),
            (XTRUST, "checkClientTrusted", _, _) => self.exception(
                "Ljava/security/cert/CertificateException;",
                "禁止用戶端憑證連入工作階段",
            ),
            _ => bail!("尚未支援此 TLS 管理員操作"),
        }
    }
}

const ALGORITHM_ERROR: &str = "Ljava/security/NoSuchAlgorithmException;";
const PROTOCOLS: [&str; 4] = ["Default", "TLS", "TLSv1.2", "TLSv1.3"];

#[derive(Default)]
pub(super) struct State {
    builtin: u32,
    default_context: u32,
    https_factory: u32,
    verifier: u32,
    system_verifier: u32,
    sockets: std::collections::HashSet<u32>,
    plain_contexts: std::collections::HashSet<u32>,
    plain_factories: std::collections::HashSet<u32>,
    plain_sockets: std::collections::HashSet<u32>,
    clients: HashMap<u32, Arc<ClientConfig>>,
}
pub(super) fn config(protocol: &str) -> Result<Arc<ClientConfig>> {
    let roots = roots();
    let versions: &[&rustls::SupportedProtocolVersion] =
        match protocol.to_ascii_uppercase().as_str() {
            "DEFAULT" | "TLS" => &[&version::TLS13, &version::TLS12],
            "TLSV1.2" => &[&version::TLS12],
            "TLSV1.3" => &[&version::TLS13],
            _ => bail!("未支援的 TLS 協定"),
        };
    let mut provider = rustls::crypto::ring::default_provider();
    provider
        .cipher_suites
        .retain(|s| versions.contains(&s.version()));
    Ok(Arc::new(
        ClientConfig::builder_with_provider(Arc::new(provider))
            .with_protocol_versions(versions)?
            .with_root_certificates(roots)
            .with_no_client_auth(),
    ))
}

impl App {
    pub(super) fn ensure_tls_provider(&mut self) -> Result<()> {
        if self.tls.builtin != 0 {
            return Ok(());
        }
        let p = self.named(provider::TYPE, "")?;
        let name = self.string("AgenticOS")?;
        let info = self.string("Rustls")?;
        let v = 1.0f64.to_bits();
        self.provider_api(
            &Member::new(
                provider::TYPE,
                "<init>",
                "(Ljava/lang/String;DLjava/lang/String;)V",
            ),
            &[p, name, v as u32, (v >> 32) as u32, info],
        )?;
        let service = self.string("org.agenticos.RustlsContext")?;
        self.charge(PROTOCOLS.len() * 8)?;
        for protocol in PROTOCOLS {
            let key = self.string(&format!("SSLContext.{protocol}"))?;
            self.obj_mut(p)?.items.extend([key, service]);
        }
        self.providers.order.push(p);
        self.tls.builtin = p;
        Ok(())
    }

    fn ssl_context(&mut self, protocol: u32, selected: Option<u32>) -> Result<u32> {
        if protocol == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少 TLS 協定");
        }
        if selected == Some(0) {
            return self.exception("Ljava/lang/IllegalArgumentException;", "缺少提供者");
        }
        self.ensure_tls_provider()?;
        let providers = selected.map_or_else(|| self.providers.order.clone(), |p| vec![p]);
        let ty = self.intern("SSLContext", None)?;
        let key = Member::new(
            provider::TYPE,
            "getService",
            "(Ljava/lang/String;Ljava/lang/String;)Ljava/security/Provider$Service;",
        );
        for p in providers {
            let service = self.invoke(&key, &[p, ty, protocol], 0x6e)? as u32;
            if service == 0 {
                continue;
            }
            let name = self.obj(protocol)?.text.clone();
            let id = self.named(CONTEXT, &name)?;
            self.obj_mut(id)?.id = p;
            if p == self.tls.builtin {
                if !PROTOCOLS.iter().any(|s| s.eq_ignore_ascii_case(&name)) {
                    continue;
                }
                if name.eq_ignore_ascii_case("Default") {
                    self.init_tls(id)?;
                }
            } else {
                let Some(spi) = self.provider_spi(p, service, SPI)? else {
                    continue;
                };
                self.obj_mut(id)?.listener = spi;
                // JSSE 的 Default 在建構時已初始化，不會再次呼叫 SSLContext.init。
                if name.eq_ignore_ascii_case("Default") && dex::scope(&self.obj(spi)?.ty) != 0 {
                    self.charge(16)?;
                    self.tls.plain_contexts.insert(id);
                }
            }
            return Ok(id);
        }
        self.exception(ALGORITHM_ERROR, "未找到可用的 TLS 服務提供者")
    }
    fn init_tls(&mut self, id: u32) -> Result<()> {
        let client = config(&self.obj(id)?.text)?;
        self.charge(std::mem::size_of::<ClientConfig>())?;
        self.tls.clients.insert(id, client);
        Ok(())
    }
    pub(super) fn default_verifier(&self, id: u32) -> bool {
        id != 0 && self.tls.system_verifier == id
    }
    pub(super) fn web_defaults(&mut self) -> Result<(u32, u32)> {
        let factory = self.tls_api(
            &Member::new(
                HTTPS,
                "getDefaultSSLSocketFactory",
                "()Ljavax/net/ssl/SSLSocketFactory;",
            ),
            &[],
        )?;
        let verifier = self.tls_api(
            &Member::new(
                HTTPS,
                "getDefaultHostnameVerifier",
                "()Ljavax/net/ssl/HostnameVerifier;",
            ),
            &[],
        )?;
        Ok((factory, verifier))
    }
    // 只有由預設金鑰、信任庫及亂數來源初始化的外部 SSLContext 可提供平台 HTTPS 設定。
    // 逐一記錄工廠實際回傳的通訊端，避免把未連結的自訂工廠當成平台預設值。
    pub(super) fn socket_result(&mut self, factory: u32, socket: u32) -> Result<()> {
        if socket != 0
            && self.tls.plain_factories.contains(&factory)
            && self.tls.sockets.contains(&socket)
            && self.is_type(socket, SOCKET)?
            && dex::scope(&self.obj(factory)?.ty) == dex::scope(&self.obj(socket)?.ty)
            && self.tls.plain_sockets.insert(socket)
        {
            self.charge(16)?;
        }
        Ok(())
    }
    fn tls_list(&mut self, socket: u32, name: &str) -> Result<Vec<String>> {
        let list = self.invoke(
            &Member::new(SOCKET, name, "()[Ljava/lang/String;"),
            &[socket],
            0x6e,
        )? as u32;
        ensure!(
            list != 0
                && self.obj(list)?.ty == "[Ljava/lang/String;"
                && self.obj(list)?.items.len() <= 256,
            "無效 TLS 選項"
        );
        self.obj(list)?
            .items
            .iter()
            .map(|&id| {
                let item = self.obj(id)?;
                ensure!(
                    item.ty == "Ljava/lang/String;" && item.text.len() <= 128,
                    "無效 TLS 選項名稱"
                );
                Ok(item.text.clone())
            })
            .collect()
    }
    fn provider_config(&mut self, socket: u32) -> Result<Option<Arc<ClientConfig>>> {
        for key in ["getUseClientMode", "getEnableSessionCreation"] {
            if self.invoke(&Member::new(SOCKET, key, "()Z"), &[socket], 0x6e)? == 0 {
                return Ok(None);
            }
        }
        let protocols = self.tls_list(socket, "getEnabledProtocols")?;
        let suites = self.tls_list(socket, "getEnabledCipherSuites")?;
        let mut versions = vec![];
        if protocols.iter().any(|p| p == "TLSv1.3") {
            versions.push(&version::TLS13);
        }
        if protocols.iter().any(|p| p == "TLSv1.2") {
            versions.push(&version::TLS12);
        }
        let mut provider = rustls::crypto::ring::default_provider();
        provider.cipher_suites.retain(|s| {
            versions.contains(&s.version())
                && suites.contains(&format!("{:?}", s.suite()).replacen("TLS13_", "TLS_", 1))
        });
        if provider.cipher_suites.is_empty() {
            return Ok(None);
        }
        let cfg = ClientConfig::builder_with_provider(Arc::new(provider))
            .with_protocol_versions(&versions)?
            .with_root_certificates(roots())
            .with_no_client_auth();
        Ok(Some(Arc::new(cfg)))
    }

    pub(super) fn web_config(
        &mut self,
        factory: u32,
        verifier: u32,
    ) -> Result<Option<Arc<ClientConfig>>> {
        ensure!(verifier != 0, "缺少主機名稱驗證器");
        if let Some(client) = self.tls.clients.get(&factory) {
            return Ok(Some(client.clone()));
        }
        // 讓應用程式的工廠選擇提供者，僅能使用實際由平台建立的客戶端設定。
        let socket = self.invoke(
            &Member::new(FACTORY, "createSocket", "()Ljava/net/Socket;"),
            &[factory],
            0x6e,
        )? as u32;
        if self.tls.plain_sockets.remove(&socket) {
            let result = self.provider_config(socket);
            let close = self.invoke(&Member::new(SOCKET, "close", "()V"), &[socket], 0x6e);
            let cfg = result?;
            close?;
            return Ok(cfg);
        }
        if socket == 0 || self.obj(socket)?.ty != SOCKET {
            return Ok(None);
        }
        Ok(self.tls.clients.get(&socket).cloned())
    }
    fn default_tls(&mut self) -> Result<u32> {
        if self.tls.default_context == 0 {
            let name = self.intern("Default", None)?;
            self.tls.default_context = self.ssl_context(name, None)?;
        }
        Ok(self.tls.default_context)
    }
    fn tls_factory(&mut self, id: u32, server: bool) -> Result<u32> {
        let spi = self.obj(id)?.listener;
        if spi != 0 {
            let factory = self.invoke(
                &Member::new(
                    SPI,
                    if server {
                        "engineGetServerSocketFactory"
                    } else {
                        "engineGetSocketFactory"
                    },
                    if server {
                        "()Ljavax/net/ssl/SSLServerSocketFactory;"
                    } else {
                        "()Ljavax/net/ssl/SSLSocketFactory;"
                    },
                ),
                &[spi],
                0x6e,
            )? as u32;
            if !server && factory != 0 {
                if self.tls.plain_contexts.contains(&id)
                    && dex::scope(&self.obj(factory)?.ty) == dex::scope(&self.obj(spi)?.ty)
                {
                    if self.tls.plain_factories.insert(factory) {
                        self.charge(16)?;
                    }
                } else {
                    self.tls.plain_factories.remove(&factory);
                }
            }
            return Ok(factory);
        }
        let Some(client) = self.tls.clients.get(&id).cloned() else {
            return self.exception("Ljava/lang/IllegalStateException;", "尚未初始化 SSLContext");
        };
        let factory = self.named(if server { SERVER_FACTORY } else { FACTORY }, "")?;
        self.charge(32)?;
        self.tls.clients.insert(factory, client);
        Ok(factory)
    }
    pub(super) fn tls_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        match (m.owner.as_str(), m.name.as_str(), m.sig.as_str(), args) {
            (CONTEXT, "getInstance", "(Ljava/lang/String;)Ljavax/net/ssl/SSLContext;", [name]) => {
                self.ssl_context(*name, None)
            }
            (
                CONTEXT,
                "getInstance",
                "(Ljava/lang/String;Ljava/security/Provider;)Ljavax/net/ssl/SSLContext;",
                [name, p],
            ) => self.ssl_context(*name, Some(*p)),
            (HTTPS, "setDefaultSSLSocketFactory", "(Ljavax/net/ssl/SSLSocketFactory;)V", [id]) => {
                if *id == 0 || !self.subtype(self.obj(*id)?.ty.clone(), FACTORY)? {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "缺少 HTTPS 通訊端工廠",
                    );
                }
                self.tls.https_factory = *id;
                Ok(0)
            }
            (HTTPS, "getDefaultHostnameVerifier", "()Ljavax/net/ssl/HostnameVerifier;", []) => {
                if self.tls.verifier == 0 {
                    let id = self.named("Ljavax/net/ssl/HostnameVerifier;", "")?;
                    self.tls.verifier = id;
                    self.tls.system_verifier = id;
                }
                Ok(self.tls.verifier)
            }
            (HTTPS, "setDefaultHostnameVerifier", "(Ljavax/net/ssl/HostnameVerifier;)V", [v]) => {
                if *v == 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "缺少主機名稱驗證器");
                }
                self.tls.verifier = *v;
                Ok(0)
            }
            (HTTPS, "getDefaultSSLSocketFactory", "()Ljavax/net/ssl/SSLSocketFactory;", []) => {
                if self.tls.https_factory == 0 {
                    let id = self.default_tls()?;
                    self.tls.https_factory = self.tls_factory(id, false)?;
                }
                Ok(self.tls.https_factory)
            }
            (CONTEXT, "getDefault", "()Ljavax/net/ssl/SSLContext;", []) => self.default_tls(),
            (CONTEXT, "setDefault", "(Ljavax/net/ssl/SSLContext;)V", [id]) => {
                if *id == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少預設組態");
                }
                self.tls.default_context = *id;
                Ok(0)
            }
            (CONTEXT, "getProvider", "()Ljava/security/Provider;", [id]) => Ok(self.obj(*id)?.id),
            (CONTEXT, "getProtocol", "()Ljava/lang/String;", [id]) => {
                self.string(&self.obj(*id)?.text.clone())
            }
            (CONTEXT, "init", INIT, [id, keys, trust, random]) => {
                let spi = self.obj(*id)?.listener;
                if spi != 0 {
                    self.invoke(
                        &Member::new(SPI, "engineInit", INIT),
                        &[spi, *keys, *trust, *random],
                        0x6e,
                    )?;
                    if *keys == 0
                        && *trust == 0
                        && *random == 0
                        && dex::scope(&self.obj(spi)?.ty) != 0
                    {
                        if self.tls.plain_contexts.insert(*id) {
                            self.charge(16)?;
                        }
                    } else {
                        self.tls.plain_contexts.remove(id);
                    }
                } else {
                    if self.obj(*id)?.text.eq_ignore_ascii_case("Default")
                        || *keys != 0
                        || *trust != 0
                        || *random != 0
                    {
                        return self.exception(
                            "Ljava/security/KeyManagementException;",
                            "預設組態不可重設，內建組態僅支援預設金鑰、驗證與亂數來源",
                        );
                    }
                    self.init_tls(*id)?;
                }
                Ok(0)
            }
            (CONTEXT, "getSocketFactory", "()Ljavax/net/ssl/SSLSocketFactory;", [id]) => {
                self.tls_factory(*id, false)
            }
            (SPI | FACTORY | "Ljavax/net/SocketFactory;", "<init>", "()V", [_]) => Ok(0),
            (
                FACTORY | "Ljavax/net/SocketFactory;",
                "createSocket",
                "()Ljava/net/Socket;",
                [id],
            ) => {
                let Some(client) = self.tls.clients.get(id).cloned() else {
                    return self.exception("Ljava/net/SocketException;", "工廠未提供預設通訊端");
                };
                let socket = self.named(SOCKET, "")?;
                self.charge(32)?;
                self.tls.clients.insert(socket, client);
                Ok(socket)
            }
            (SOCKET | "Ljava/net/Socket;", "<init>", "()V", [id]) => {
                if self.tls.sockets.insert(*id) {
                    self.charge(16)?;
                }
                Ok(0)
            }
            (SOCKET | "Ljava/net/Socket;", "isConnected" | "isBound", "()Z", [_]) => Ok(0),
            (SOCKET | "Ljava/net/Socket;", "isClosed", "()Z", [id]) => {
                Ok((!self.tls.clients.contains_key(id) && !self.tls.sockets.contains(id)).into())
            }
            (SOCKET | "Ljava/net/Socket;", "close", "()V", [id]) => {
                self.tls.sockets.remove(id);
                self.tls.plain_sockets.remove(id);
                self.tls.clients.remove(id);
                Ok(0)
            }
            (FACTORY, "getDefault", "()Ljavax/net/SocketFactory;", []) => {
                let id = self.default_tls()?;
                self.tls_factory(id, false)
            }
            (SERVER_FACTORY, "getDefault", "()Ljavax/net/ServerSocketFactory;", []) => {
                let id = self.default_tls()?;
                self.tls_factory(id, true)
            }
            (
                CONTEXT,
                "getServerSocketFactory",
                "()Ljavax/net/ssl/SSLServerSocketFactory;",
                [id],
            ) => self.tls_factory(*id, true),
            (SERVER_FACTORY | "Ljavax/net/ServerSocketFactory;", "<init>", "()V", [_]) => Ok(0),
            (SERVER_FACTORY | "Ljavax/net/ServerSocketFactory;", "createServerSocket", _, _) => {
                self.exception("Ljava/net/SocketException;", "工作階段禁止接收入站連線")
            }
            (
                FACTORY | SERVER_FACTORY,
                "getDefaultCipherSuites" | "getSupportedCipherSuites",
                "()[Ljava/lang/String;",
                [id],
            ) => {
                let client = self
                    .tls
                    .clients
                    .get(id)
                    .cloned()
                    .context("尚未建立用戶端組態")?;
                let suites = &client.crypto_provider().cipher_suites;
                let array = self.array("[Ljava/lang/String;", suites.len())?;
                for (i, s) in suites.iter().enumerate() {
                    let label = format!("{:?}", s.suite()).replacen("TLS13_", "TLS_", 1);
                    let value = self.string(&label)?;
                    self.obj_mut(array)?.items[i] = value;
                }
                Ok(array)
            }
            _ => bail!("尚未支援此 TLS API"),
        }
    }
}
