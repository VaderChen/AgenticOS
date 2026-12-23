//! 明確授權的 HTTPS。只接受指定網域或限路徑的單層主機樣式與標準連接埠，使用已篩選且固定的公開位址。
//! 憑證驗證仍使用原始網域，沒有主機代理、自動重導、Cookie 或用戶端身分。
use super::*;
use reqwest::{
    Method, Url,
    header::{HeaderMap, HeaderName, HeaderValue},
};
use std::{
    collections::BTreeMap,
    net::{IpAddr, SocketAddr, ToSocketAddrs},
    time::Duration,
};
pub(super) mod cronet;
pub(super) const BASE: &str = "Ljava/net/URLConnection;";
pub(super) const HTTP: &str = "Ljava/net/HttpURLConnection;";
pub(super) const INTERNET: &str = "android.permission.INTERNET";
const MAX_BODY: usize = 4 * 1024 * 1024;
const IO: &str = "Ljava/io/IOException;";
const PROTOCOL: &str = "Ljava/net/ProtocolException;";
fn public(ip: IpAddr) -> bool {
    match ip {
        IpAddr::V4(ip) => !matches!(
            ip.octets(),
            [0 | 10 | 127 | 224..=255, ..]
                | [100, 64..=127, ..]
                | [169, 254, ..]
                | [172, 16..=31, ..]
                | [192, 0, 0 | 2, _]
                | [192, 88, 99, _]
                | [192, 168, ..]
                | [198, 18 | 19, ..]
                | [198, 51, 100, _]
                | [203, 0, 113, _]
        ),
        IpAddr::V6(ip) => {
            matches!(ip.segments(), [0x2000..=0x3fff, ..])
                && !matches!(
                    ip.segments(),
                    [0x2001, 0..=0x1ff | 0xdb8, ..] | [0x2002, ..] | [0x3fff, 0..=0xfff, ..]
                )
        }
    }
}
fn valid_host(name: &str) -> bool {
    name.len() <= 253
        && name.contains('.')
        && name.split('.').all(|s| {
            !s.is_empty()
                && s.len() <= 63
                && !s.starts_with('-')
                && !s.ends_with('-')
                && s.bytes()
                    .all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == b'-')
        })
        && !matches!(
            name.rsplit('.').next(),
            Some("localhost" | "local" | "internal" | "lan" | "home" | "arpa" | "onion")
        )
        && matches!(url::Host::parse(name),Ok(url::Host::Domain(v)) if v==name)
}
fn target(url: &Url) -> Option<&str> {
    if url.scheme() != "https"
        || !url.username().is_empty()
        || url.password().is_some()
        || url.port().is_some()
    {
        return None;
    }
    url.domain().filter(|n| valid_host(n))
}
fn addresses(host: &str) -> Result<Vec<SocketAddr>> {
    let host = format!("{host}.");
    let (tx, rx) = std::sync::mpsc::sync_channel(1);
    std::thread::Builder::new()
        .name("android-https-dns".into())
        .spawn(move || {
            let result = (host.as_str(), 443)
                .to_socket_addrs()
                .map(|i| i.take(16).collect::<Vec<_>>());
            let _ = tx.send(result);
        })?;
    let addrs = rx.recv_timeout(Duration::from_millis(1800))??;
    ensure!(
        !addrs.is_empty() && addrs.iter().all(|s| public(s.ip())),
        "無公開位址"
    );
    Ok(addrs)
}

// 可變節點必須明列固定網域、首段前綴和完整路徑。星號只能匹配第一個標籤內的非空片段。
struct Endpoint {
    suffix: String,
    label: String,
    path: String,
}
impl Endpoint {
    fn parse(value: &str, exact: bool) -> Result<Self> {
        let (host, path) = value.split_once('/').context("節點必須指定路徑")?;
        let (label, suffix) = host.split_once('.').context("節點必須指定固定網域")?;
        ensure!(
            valid_host(suffix)
                && valid_host(&host.replace('*', "a"))
                && label
                    .as_bytes()
                    .first()
                    .is_some_and(u8::is_ascii_alphanumeric)
                && !label.contains("**")
                && if exact {
                    !label.contains('*')
                } else {
                    (1..=2).contains(&label.matches('*').count())
                },
            "固定路徑需完整主機名稱，動態節點僅允許在最左側標籤的固定前綴後使用一或兩個星號"
        );
        ensure!(
            !path.is_empty()
                && path.len() <= 512
                && path.split('/').all(|s| !matches!(s, "" | "." | ".."))
                && path
                    .bytes()
                    .all(|b| b.is_ascii_alphanumeric() || b"_-./".contains(&b)),
            "節點需指定完整路徑，不接受查詢或編碼字元"
        );
        Ok(Self {
            suffix: suffix.into(),
            label: label.into(),
            path: format!("/{path}"),
        })
    }
    fn allows(&self, host: &str, path: &str) -> bool {
        let Some((label, suffix)) = host.split_once('.') else {
            return false;
        };
        if self.suffix != suffix || self.path != path {
            return false;
        }
        if !self.label.contains('*') {
            return label == self.label;
        }
        let mut pat = self.label.split('*');
        let Some(label) = label.strip_prefix(pat.next().unwrap()) else {
            return false;
        };
        let tail = pat.next_back().unwrap();
        let Some(inner) = label.strip_suffix(tail) else {
            return false;
        };
        match pat.next() {
            Some(fixed) => {
                inner.len() > fixed.len() + 1 && inner[1..inner.len() - 1].contains(fixed)
            }
            None => !inner.is_empty(),
        }
    }
}
#[derive(Default)]
pub(super) struct State {
    endpoints: Vec<Endpoint>,
    nodes: BTreeMap<String, Vec<SocketAddr>>,
    transport: cronet::Transport,
    pub(super) connected: bool,
    last_error: Option<String>,
    allowed: BTreeMap<String, Vec<SocketAddr>>,
    entries: HashMap<u32, Connection>,
    pub(super) sent: u32,
    pub(super) rejected: u32,
    pub(super) bytes: usize,
    pub(super) responses: BTreeMap<u16, u32>,
    exchanges: Vec<Value>,
}
impl State {
    // 只有實際完成伺服器驗證和 TLS 交握，才向 ConnectivityManager 發布受限網路。
    // 此步不送 HTTP 資料，也不推斷其他網域可用或主機的網路類型。
    pub(super) fn probe(&mut self) -> Result<()> {
        if self.allowed.is_empty() {
            return Ok(());
        }
        let config = tls::config("Default")?;
        let due = std::time::Instant::now() + Duration::from_secs(3);
        for (host, addrs) in &self.allowed {
            for addr in addrs.iter().take(2) {
                let Some(left) = due.checked_duration_since(std::time::Instant::now()) else {
                    return Ok(());
                };
                let Ok(mut socket) = std::net::TcpStream::connect_timeout(
                    addr,
                    left.min(Duration::from_millis(950)),
                ) else {
                    continue;
                };
                let mut client =
                    rustls::ClientConnection::new(config.clone(), host.clone().try_into()?)?;
                let ok = (|| -> Result<()> {
                    while client.is_handshaking() {
                        let left = due
                            .checked_duration_since(std::time::Instant::now())
                            .context("等待 HTTPS 逾時")?;
                        socket.set_read_timeout(Some(left))?;
                        socket.set_write_timeout(Some(left))?;
                        client.complete_io(&mut socket)?;
                    }
                    Ok(())
                })();
                if ok.is_ok() {
                    self.connected = true;
                    return Ok(());
                }
            }
        }
        Ok(())
    }

    pub(super) fn stats(&self) -> Value {
        json!({"enabled":self.enabled(),"connected":self.connected,"connections":self.entries.len(),"last_error":self.last_error,"attempted":self.sent,"rejected":self.rejected,"received_bytes":self.bytes,"responses":self.responses,"exchanges":self.exchanges})
    }
    pub(super) fn enabled(&self) -> bool {
        !self.allowed.is_empty() || !self.endpoints.is_empty()
    }
    pub(super) fn endpoint(&mut self, value: &str) -> Result<()> {
        ensure!(self.endpoints.len() < 4, "節點樣式最多四組");
        self.endpoints.push(Endpoint::parse(value, false)?);
        Ok(())
    }
    pub(super) fn exact_path(&mut self, value: &str) -> Result<()> {
        ensure!(self.endpoints.len() < 4, "節點樣式最多四組");
        self.endpoints.push(Endpoint::parse(value, true)?);
        Ok(())
    }
    fn permits(&self, url: &Url) -> bool {
        target(url).is_some_and(|host| {
            self.allowed.contains_key(host)
                || self.endpoints.iter().any(|e| e.allows(host, url.path()))
        })
    }
    fn resolve_target<'a>(&mut self, url: &'a Url) -> Option<(&'a str, Vec<SocketAddr>)> {
        let name = target(url)?;
        if let Some(list) = self.allowed.get(name) {
            return Some((name, list.clone()));
        }
        if !self.permits(url) {
            return None;
        }
        // 動態節點單獨保存，固定 IP 不會把其他路徑變成已授權。失敗也計入查詢上限。
        if !self.nodes.contains_key(name) {
            if self.allowed.len() + self.nodes.len() >= 16 {
                return None;
            }
            self.nodes
                .insert(name.to_owned(), addresses(name).unwrap_or_default());
        }
        self.nodes
            .get(name)
            .filter(|a| !a.is_empty())
            .map(|a| (name, a.clone()))
    }
    pub(super) fn add(&mut self, name: &str) -> Result<()> {
        let name = name.to_ascii_lowercase();
        ensure!(
            self.allowed.len() < 16 && valid_host(&name),
            "僅接受完整的 HTTPS 網域，最多 16 個"
        );
        let addrs = addresses(&name)?;
        self.allowed.insert(name, addrs);
        Ok(())
    }
}
struct Reply {
    received: i64,
    status: reqwest::StatusCode,
    headers: HeaderMap,
    stream: u32,
}
struct Connection {
    factory: u32,
    verifier: u32,
    address: u32,
    url: Url,
    method: Method,
    headers: HeaderMap,
    send: bool,
    read: bool,
    follow: bool,
    read_ms: u32,
    connect_ms: u32,
    length: Option<usize>,
    output: u32,
    payload: Option<Vec<u8>>,
    reply: Option<Reply>,
    closed: bool,
}
impl Connection {
    fn new(address: u32, url: Url) -> Self {
        Self {
            factory: 0,
            verifier: 0,
            address,
            url,
            method: Method::GET,
            headers: HeaderMap::new(),
            send: false,
            read: true,
            follow: true,
            read_ms: 0,
            connect_ms: 0,
            length: None,
            output: 0,
            payload: None,
            reply: None,
            closed: false,
        }
    }
}
fn timeout(ms: u32, cap: u32) -> Duration {
    Duration::from_millis(if ms == 0 { cap } else { cap.min(ms) }.into())
}
fn safe_header(k: &str) -> bool {
    !matches!(
        k,
        "host"
            | "proxy-authorization"
            | "proxy-connection"
            | "connection"
            | "content-length"
            | "transfer-encoding"
            | "te"
            | "trailer"
            | "upgrade"
            | "cookie"
            | "cookie2"
            | "authorization"
            | "forwarded"
            | "x-forwarded-for"
            | "expect"
    ) && !k.starts_with("proxy-")
}
impl App {
    pub(super) fn web_open(&mut self, address: u32) -> Result<u32> {
        if address == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少網址");
        }
        let Ok(url) = Url::parse(&self.obj(address)?.text) else {
            return self.exception("Ljava/net/MalformedURLException;", "網址無效");
        };
        let ty = match url.scheme() {
            "https" => tls::HTTPS,
            "http" => HTTP,
            _ => return self.exception(IO, "無可用的網址處理程式"),
        };
        ensure!(self.web.entries.len() < 512, "網路連線物件上限");
        self.charge(512 + url.as_str().len())?;
        let id = self.named(ty, "")?;
        let mut c = Connection::new(address, url);
        // 每個 HTTPS 連線在建立時取得預設值。往後更換預設工廠不得修改既有連線。
        if ty == tls::HTTPS {
            (c.factory, c.verifier) = self.web_defaults()?;
        }
        self.web.entries.insert(id, c);
        Ok(id)
    }
    // 在 TLS 交握後、傳送第一個 HTTP 位元組之前同步呼叫同一條連線的 Java 驗證器。
    // 使用已核准的 IP，不能經環境代理或重新解析主機名稱。
    fn web_exchange(
        &mut self,
        c: &Connection,
        url: &Url,
        name: &str,
        addresses: &[SocketAddr],
        config: std::sync::Arc<rustls::ClientConfig>,
        method: &Method,
        body: Option<&[u8]>,
        remaining: Duration,
    ) -> Result<(reqwest::StatusCode, HeaderMap, Vec<u8>, i64)> {
        use http_body_util::{BodyExt, Full, Limited};
        use hyper::client::conn::http1;
        use hyper_util::rt::TokioIo;
        let limit = timeout(c.read_ms, 4500).min(remaining - Duration::from_millis(150));
        let start = std::time::Instant::now();
        let rt = tokio::runtime::Builder::new_current_thread()
            .enable_io()
            .enable_time()
            .build()?;
        let sni = rustls::pki_types::ServerName::try_from(name.to_owned())?;
        let handshake = rt.block_on(async {
            tokio::time::timeout(timeout(c.connect_ms, 2200).min(limit), async {
                let stream = tokio::net::TcpStream::connect(addresses).await?;
                tokio_rustls::TlsConnector::from(config)
                    .connect(sni, stream)
                    .await
            })
            .await
        });
        let tls = match handshake {
            Ok(Ok(v)) => v,
            Ok(Err(_)) => return self.exception(IO, "HTTPS 交握失敗"),
            Err(_) => return self.exception("Ljava/net/SocketTimeoutException;", "HTTPS 交握逾時"),
        };
        self.verify_session(c.verifier, name, tls.get_ref().1)?;
        if self.web.sent >= 96 {
            return self.exception(IO, "網路工作量上限");
        }
        self.web.sent += 1;
        let mut target = &url[url::Position::BeforePath..url::Position::AfterQuery];
        if target.is_empty() {
            target = "/";
        }
        let mut request = hyper::Request::builder().method(method).uri(target);
        *request.headers_mut().context("HTTP 請求格式無效")? = c.headers.clone();
        request = request.header("Host", name).header("Connection", "close");
        if let Some(data) = body {
            request = request.header("Content-Length", data.len().to_string());
        }
        let request = request.body(Full::new(bytes::Bytes::copy_from_slice(
            body.unwrap_or_default(),
        )))?;
        let Some(left) = limit.checked_sub(start.elapsed()) else {
            return self.exception("Ljava/net/SocketTimeoutException;", "等待 HTTPS 逾時");
        };
        let run = rt.block_on(async {
            tokio::time::timeout(left, async {
                let (mut tx, conn) = http1::Builder::new()
                    .max_buf_size(65536)
                    .handshake(TokioIo::new(tls))
                    .await
                    .ok()?;
                let _driver = tokio::spawn(conn);
                let response = tx.send_request(request).await.ok()?;
                let received = chrono::Utc::now().timestamp_millis();
                let (parts, body) = response.into_parts();
                let buf = Limited::new(body, MAX_BODY)
                    .collect()
                    .await
                    .ok()?
                    .to_bytes();
                Some((parts.status, parts.headers, buf.to_vec(), received))
            })
            .await
        });
        match run {
            Ok(Some(reply)) => Ok(reply),
            Ok(None) => self.exception(IO, "HTTPS 回應超限或讀取失敗"),
            Err(_) => self.exception("Ljava/net/SocketTimeoutException;", "等待 HTTPS 回應逾時"),
        }
    }

    fn web_request(&mut self, c: &mut Connection) -> Result<()> {
        if c.closed {
            return self.exception(IO, "連線已關閉");
        }
        if c.reply.is_some() {
            return Ok(());
        }
        if !self.local_permission(INTERNET) {
            self.web.rejected += 1;
            return self.exception("Ljava/net/UnknownHostException;", "工作階段沒有網路權限");
        }
        if !self.web.permits(&c.url) {
            self.web.rejected += 1;
            return self.exception("Ljava/net/UnknownHostException;", "網址未獲授權");
        }
        let Some(config) = self.web_config(c.factory, c.verifier)? else {
            return self.exception("Ljavax/net/ssl/SSLException;", "不支援自訂 TLS 工廠");
        };
        let body = if let Some(bytes) = c.payload.take() {
            bytes
        } else if c.output == 0 {
            vec![]
        } else {
            let a = self.filter_stream(
                &Member::new(streams::BYTES, "toByteArray", "()[B"),
                &[c.output],
            )? as u32;
            std::mem::take(&mut self.obj_mut(a)?.bytes)
        };
        if body.len() > 1024 * 1024 || c.length.is_some_and(|v| v != body.len()) {
            return self.exception(PROTOCOL, "傳送資料長度不符");
        }
        let mut url = c.url.clone();
        let mut method = c.method.clone();
        let mut only_get = false;
        for redirect in 0..=5 {
            let Some((name, addresses)) = self.web.resolve_target(&url) else {
                self.web.rejected += 1;
                return self.exception("Ljava/net/UnknownHostException;", "網址未獲授權");
            };
            if self.web.sent >= 96 || self.web.bytes >= 32 * 1024 * 1024 {
                return self.exception(IO, "網路工作量上限");
            }
            let remaining = self.event_timeout.saturating_sub(self.started.elapsed());
            if remaining < Duration::from_millis(300) {
                return self.exception("Ljava/net/SocketTimeoutException;", "工作階段等待逾時");
            }
            let upload = (!only_get && (c.send || !body.is_empty())).then_some(body.as_slice());
            let (status, headers, data, received) = self.web_exchange(
                c,
                &url,
                name,
                &addresses,
                config.clone(),
                &method,
                upload,
                remaining,
            )?;
            *self.web.responses.entry(status.as_u16()).or_default() += 1;
            // 僅回報獲准主機與傳輸統計，不保留 URL、查詢參數、表頭或內容。
            let kind = headers
                .get("content-type")
                .and_then(|h| h.to_str().ok())
                .and_then(|h| h.split(';').next())
                .map(str::trim)
                .filter(|s| {
                    s.len() <= 64
                        && s.contains('/')
                        && s.bytes()
                            .all(|b| b.is_ascii_alphanumeric() || b"/.-+".contains(&b))
                });
            self.charge(512 + name.len())?;
            self.web.exchanges.push(json!({"host":name,"method":method.as_str(),"status":status.as_u16(),"media_type":kind,"bytes":data.len()}));
            if c.follow
                && matches!(status.as_u16(), 301 | 302 | 303 | 307 | 308)
                && let Some(loc) = headers.get("location").and_then(|v| v.to_str().ok())
            {
                let Ok(next) = url.join(loc) else {
                    return self.exception(PROTOCOL, "重導網址無效");
                };
                if redirect == 5 || next.origin() != url.origin() {
                    return self.exception(PROTOCOL, "僅支援同來源重導，最多五次");
                }
                if status.as_u16() <= 303 && method != Method::HEAD {
                    method = Method::GET;
                    only_get = true
                }
                url = next;
                continue;
            }
            let size: usize = headers
                .iter()
                .map(|(k, v)| k.as_str().len() + v.len() + 48)
                .sum();
            if size > 65536 || self.web.bytes + data.len() > 32 * 1024 * 1024 {
                return self.exception(IO, "HTTPS 回應超限或讀取失敗");
            }
            self.web.bytes += data.len();
            self.charge(size + data.len())?;
            let stream = self.named("Ljava/io/ByteArrayInputStream;", "")?;
            self.obj_mut(stream)?.bytes = data;
            if url != c.url {
                c.address = self.named(uri::URL, url.as_str())?;
                c.url = url
            }
            c.reply = Some(Reply {
                received,
                status,
                headers,
                stream,
            });
            return Ok(());
        }
        self.exception(PROTOCOL, "重導次數超限")
    }

    fn web_header_map(
        &mut self,
        headers: &HeaderMap,
        status: Option<reqwest::StatusCode>,
    ) -> Result<u32> {
        let id = self.named("Ljava/util/LinkedHashMap;", "")?;
        let mut entries = Vec::new();
        if let Some(s) = status {
            let v = self.string(&format!("HTTP/1.1 {s}"))?;
            let list = self.named("Ljava/util/ArrayList;", "")?;
            self.obj_mut(list)?.items.push(v);
            entries.extend([0, list]);
        }
        for k in headers.keys() {
            let key = self.string(k.as_str())?;
            let list = self.named("Ljava/util/ArrayList;", "")?;
            for value in headers.get_all(k) {
                let s = self.string(&String::from_utf8_lossy(value.as_bytes()))?;
                self.charge(4)?;
                self.obj_mut(list)?.items.push(s);
            }
            entries.extend([key, list])
        }
        self.charge(entries.len() * 4)?;
        self.obj_mut(id)?.items = entries;
        Ok(id)
    }
    pub(super) fn connection_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        if m.name == "getFollowRedirects" && args.is_empty() {
            return Ok(1);
        }
        let (&id, tail) = args.split_first().context("缺少網路連線")?;
        let Some(mut c) = self.web.entries.remove(&id) else {
            return self.exception(IO, "未開啟的連線");
        };
        let result = self.connection_op(&mut c, m, tail);
        if let Err(err) = &result {
            self.web.last_error = Some(format!(
                "{} {} ({})",
                m.name,
                exceptions::thrown_id(err)
                    .and_then(|id| self.obj(id).ok())
                    .map_or("io", |e| e.ty.as_str()),
                if self.web.permits(&c.url) {
                    "已授權網域"
                } else {
                    "未授權網域"
                }
            ));
        }
        self.web.entries.insert(id, c);
        result
    }
    fn connection_op(&mut self, c: &mut Connection, m: &Member, args: &[u32]) -> Result<u32> {
        let name = m.name.as_str();
        if (name.starts_with("set") || name == "addRequestProperty") && c.reply.is_some() {
            return self.exception("Ljava/lang/IllegalStateException;", "已傳送請求");
        }
        match (name, args) {
            ("getSSLSocketFactory", []) if c.factory != 0 => return Ok(c.factory),
            ("getHostnameVerifier", []) if c.verifier != 0 => return Ok(c.verifier),
            ("setSSLSocketFactory" | "setHostnameVerifier", [v]) if c.factory != 0 => {
                if *v == 0 {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "缺少 TLS 設定");
                }
                if name == "setHostnameVerifier" {
                    c.verifier = *v;
                } else {
                    c.factory = *v;
                }
            }
            ("setConnectTimeout" | "setReadTimeout", [v]) => {
                if *v > i32::MAX as u32 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "逾時值不可為負數");
                }
                if name == "setReadTimeout" {
                    c.read_ms = *v
                } else {
                    c.connect_ms = *v
                }
            }
            ("setUseCaches" | "setDefaultUseCaches" | "setAllowUserInteraction", [_]) => (),
            ("getConnectTimeout", []) => return Ok(c.connect_ms),
            ("getReadTimeout", []) => return Ok(c.read_ms),
            ("getURL", []) => return Ok(c.address),
            ("getRequestMethod", []) => return self.string(c.method.as_str()),
            ("setDoInput", [v]) => c.read = *v != 0,
            ("setDoOutput", [v]) => c.send = *v != 0,
            ("getDoInput", []) => return Ok(c.read as u32),
            ("getDoOutput", []) => return Ok(c.send as u32),
            ("setInstanceFollowRedirects", [v]) => c.follow = *v != 0,
            ("getInstanceFollowRedirects", []) => return Ok(c.follow as u32),
            ("setRequestMethod", [v]) => {
                c.method = match self.obj(*v)?.text.as_str() {
                    "GET" => Method::GET,
                    "HEAD" => Method::HEAD,
                    "POST" => Method::POST,
                    _ => return self.exception(PROTOCOL, "不允許此 HTTP 方法"),
                };
            }
            ("setRequestProperty" | "addRequestProperty", [key, value]) => {
                if *key == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少標頭名稱");
                }
                if *value == 0 {
                    return Ok(0);
                }
                let k = &self.obj(*key)?.text;
                let v = &self.obj(*value)?.text;
                let (Ok(k), Ok(v)) = (
                    HeaderName::from_bytes(k.as_bytes()),
                    HeaderValue::from_str(v),
                ) else {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "標頭無效");
                };
                if !safe_header(k.as_str()) || c.headers.len() >= 128 || v.len() > 16384 {
                    return self.exception(PROTOCOL, "不允許此 HTTP 標頭");
                }
                self.charge(k.as_str().len() + v.len() + 64)?;
                if name == "setRequestProperty" {
                    c.headers.insert(k, v);
                } else {
                    c.headers.append(k, v);
                }
            }
            ("getRequestProperties", []) => return self.web_header_map(&c.headers, None),
            ("getRequestProperty", [k]) => {
                let Some(v) = c.headers.get(&self.obj(*k)?.text) else {
                    return Ok(0);
                };
                return self.string(&String::from_utf8_lossy(v.as_bytes()));
            }

            ("setFixedLengthStreamingMode", [v]) if *v <= i32::MAX as u32 => {
                c.length = Some(*v as usize)
            }
            ("setFixedLengthStreamingMode", [v, 0]) => c.length = Some(*v as usize),
            ("setFixedLengthStreamingMode", _) => {
                return self.exception("Ljava/lang/IllegalArgumentException;", "傳輸長度無效");
            }
            ("setChunkedStreamingMode", [_]) => c.length = None,
            ("getOutputStream", []) => {
                if !c.send || c.reply.is_some() {
                    return self.exception(PROTOCOL, "未允許輸出或已發送");
                }
                if c.method == Method::GET {
                    c.method = Method::POST
                }
                if c.method != Method::POST {
                    return self.exception(PROTOCOL, "不允許上傳");
                }
                if c.output == 0 {
                    let stream = self.named(streams::BYTES, "")?;
                    self.filter_stream(&Member::new(streams::BYTES, "<init>", "()V"), &[stream])?;
                    c.output = stream
                }
                return Ok(c.output);
            }
            ("getErrorStream", []) => {
                return Ok(c
                    .reply
                    .as_ref()
                    .filter(|r| r.status.as_u16() >= 400)
                    .map_or(0, |r| r.stream));
            }
            ("disconnect", []) => c.closed = true,
            ("usingProxy", []) => return Ok(0),
            ("connect", []) if c.send => (), // 輸出由工作階段緩衝，到讀取回應時一併送出。
            ("getInputStream", []) if !c.read => return self.exception(PROTOCOL, "未允許輸入"),
            (
                "connect" | "getInputStream" | "getResponseCode" | "getResponseMessage"
                | "getHeaderFields" | "getContentLength" | "getContentType" | "getContentEncoding",
                [],
            )
            | ("getHeaderField" | "getHeaderFieldKey", [_]) => {
                self.web_request(c)?;
                let r = c.reply.as_ref().context("缺少 HTTP 回應")?;
                let headers = &r.headers;
                let value = match name {
                    "connect" => return Ok(0),
                    "getInputStream" if r.status.as_u16() >= 400 => {
                        return self.exception("Ljava/io/FileNotFoundException;", "HTTP 錯誤回應");
                    }
                    "getInputStream" => return Ok(r.stream),
                    "getResponseCode" => return Ok(r.status.as_u16().into()),
                    "getResponseMessage" => {
                        return self.string(r.status.canonical_reason().unwrap_or(""));
                    }
                    "getHeaderFields" => return self.web_header_map(headers, Some(r.status)),
                    "getContentLength" => {
                        return Ok(headers
                            .get("content-length")
                            .and_then(|v| v.to_str().ok()?.parse::<i32>().ok())
                            .unwrap_or(-1) as u32);
                    }
                    "getContentType" => headers.get("content-type"),
                    "getContentEncoding" => headers.get("content-encoding"),
                    "getHeaderFieldKey" => {
                        return if let Some((k, _)) =
                            headers.iter().nth(args[0].wrapping_sub(1) as usize)
                        {
                            self.string(k.as_str())
                        } else {
                            Ok(0)
                        };
                    }
                    _ if args[0] == 0 => return self.string(&format!("HTTP/1.1 {}", r.status)),
                    _ if m.sig.starts_with("(I)") => {
                        headers.iter().nth((args[0] - 1) as usize).map(|(_, v)| v)
                    }
                    _ => headers.get(&self.obj(args[0])?.text),
                };
                return if let Some(v) = value {
                    self.string(&String::from_utf8_lossy(v.as_bytes()))
                } else {
                    Ok(0)
                };
            }
            _ => bail!("尚未支援此 HTTP 操作 {name}"),
        }
        Ok(0)
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn restricted_endpoints() {
        let mut state = State::default();
        for s in [
            "*.example.org/x",
            "cd*.com/x",
            "cd*.x.*.org/x",
            "cd**.example.org/x",
            "cdn.example.org/x",
            "cd*.example.org/",
            "cd*.example.org/../x",
            "cd*.example.org/x?y",
        ] {
            assert!(state.endpoint(s).is_err(), "{s}");
        }
        state.endpoint("cdn*---edge-*.example.org/media").unwrap();
        state.endpoint("img*.example.org/art/icon").unwrap();
        assert!(state.exact_path("img*.example.org/art/icon").is_err());
        state.exact_path("static.example.org/images/only").unwrap();
        let ok = |s: &str| state.permits(&Url::parse(s).unwrap());
        assert!(ok("https://cdn42---edge-west.example.org/media?x=1"));
        assert!(ok("https://img9.example.org/art/icon"));
        assert!(ok("https://static.example.org/images/only?foo=1"));
        assert!(!ok("https://static.example.org/images/only/more"));
        assert!(!ok("https://static2.example.org/images/only"));
        for url in [
            "http://img1.example.org/art/icon",
            "https://img9.example.org:8443/art/icon",
            "https://img.example.org/art/icon",
            "https://img9.sub.example.org/art/icon",
            "https://img9.example.org.evil.net/art/icon",
            "https://img8.example.org/art/icon/extra",
            "https://cdn---edge-west.example.org/media",
            "https://cdn4---edge-east.example.org/other",
        ] {
            assert!(!ok(url), "{url}")
        }
        state.nodes.insert(
            "img9.example.org".into(),
            vec!["1.1.1.1:443".parse().unwrap()],
        );
        assert!(
            state
                .resolve_target(&Url::parse("https://img9.example.org/private").unwrap())
                .is_none()
        );
        assert!(
            state
                .resolve_target(&Url::parse("https://img9.example.org/art/icon?size=8").unwrap())
                .is_some()
        );
    }
    #[test]
    fn public_https_only() {
        for address in [
            "0.0.0.0",
            "10.1.2.3",
            "127.0.0.1",
            "169.254.169.254",
            "100.67.8.9",
            "198.18.1.3",
            "192.168.0.1",
            "224.0.0.1",
            "::1",
            "fe80::1",
            "::ffff:127.0.0.1",
            "fd00::a",
            "2001:db8::a",
            "2002:7f00:1::1",
        ] {
            assert!(!public(address.parse().unwrap()), "{address}");
        }
        for url in [
            "http://www.example.com",
            "https://127.1/",
            "https://[::1]/",
            "https://x:y@example.com",
            "https://test.local",
            "https://example.com:8080/",
            "https://example.com./",
        ] {
            assert!(target(&Url::parse(url).unwrap()).is_none(), "{url}");
        }
        assert_eq!(
            target(&Url::parse("https://EXAMPLE.com:443/a?q=/").unwrap()),
            Some("example.com")
        );
        for h in [
            "host",
            "connection",
            "cookie",
            "authorization",
            "proxy-authorization",
            "transfer-encoding",
        ] {
            assert!(!safe_header(h))
        }
    }
}
