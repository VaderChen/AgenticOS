use crate::{
    fault,
    http::{Http, Response},
    models::responses::Responses,
    store::{Store, Tokens},
};
use anyhow::{Context, Result, bail, ensure};
use base64::{Engine, engine::general_purpose::URL_SAFE_NO_PAD};
use chrono::{DateTime, Duration as TimeDelta, Utc};
use jsonwebtoken::{Algorithm, DecodingKey, Validation, decode, decode_header};
use rand::{RngCore, rngs::OsRng};
use reqwest::Url;
use serde::{Deserialize, de::DeserializeOwned};
use serde_json::Value;
use sha2::{Digest, Sha256};
use std::{
    collections::HashMap,
    io::{self, BufRead, BufReader, Read, Write},
    net::{TcpListener, TcpStream},
    process::{Command, Stdio},
    sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
    },
    thread,
    time::{Duration, Instant},
};
use subtle::ConstantTimeEq;

pub const INVOKE: &str = "chatgpt.tokens.use.direct";
pub struct Api {
    pub issuer: String,
    pub resource: String,
    pub client: Http,
    pub stop: Arc<AtomicBool>,
}
pub fn granted(scope: &str) -> bool {
    scope.split_whitespace().any(|s| s == INVOKE)
}
fn nonce() -> String {
    let mut bytes = [0; 48];
    OsRng.fill_bytes(&mut bytes);
    URL_SAFE_NO_PAD.encode(bytes)
}
fn same(a: &str, b: &str) -> bool {
    a.as_bytes().ct_eq(b.as_bytes()).into()
}
pub fn open_url(url: &str) -> Result<()> {
    let cmd = if cfg!(target_os = "macos") {
        "open"
    } else {
        "xdg-open"
    };
    let mut p = Command::new(cmd)
        .arg(url)
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()?;
    thread::spawn(move || {
        let _ = p.wait();
    });
    Ok(())
}
pub(crate) fn json_body<T: DeserializeOwned>(r: Response, limit: u64) -> Result<T> {
    ensure!(r.status().is_success(), "HTTP {}", r.status().as_u16());
    let mut bytes = Vec::new();
    r.take(limit + 1).read_to_end(&mut bytes)?;
    ensure!(bytes.len() as u64 <= limit, "伺服器資料超出大小限制");
    Ok(serde_json::from_slice(&bytes)?)
}
fn callback(stream: &mut TcpStream, state: &str) -> Result<Option<HashMap<String, String>>> {
    stream.set_read_timeout(Some(Duration::from_secs(3)))?;
    stream.set_write_timeout(Some(Duration::from_secs(3)))?;
    let mut first = String::new();
    let mut reader = BufReader::new((&mut *stream).take(8193));
    reader.read_line(&mut first)?;
    let mut header = String::new();
    loop {
        header.clear();
        if reader.read_line(&mut header)? == 0 || header == "\r\n" || header == "\n" {
            break;
        }
    }
    let mut words = first.split_whitespace();
    let url = words
        .next()
        .filter(|s| *s == "GET")
        .and_then(|_| words.next())
        .filter(|p| p.starts_with("/auth/callback?"))
        .and_then(|p| Url::parse(&format!("http://127.0.0.1{p}")).ok());
    let params = url
        .map(|u| u.query_pairs().into_owned().collect::<HashMap<_, _>>())
        .filter(|q| q.get("state").is_some_and(|s| same(s, state)));
    let (status, text) = if params.is_some() {
        ("200 OK", "Return to AgenticOS. / 請返回 AgenticOS。")
    } else {
        ("400 Bad Request", "Invalid callback")
    };
    write!(
        stream,
        "HTTP/1.1 {status}\r\nConnection: close\r\nCache-Control: no-store\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: {}\r\n\r\n{text}",
        text.len()
    )?;
    Ok(params)
}
#[derive(Deserialize)]
struct Claims {
    sub: String,
    nonce: String,
    iat: i64,
    aud: Value,
    #[serde(default)]
    email: String,
    #[serde(default)]
    azp: String,
}
impl Api {
    pub fn new() -> Result<Self> {
        let stop = Arc::new(AtomicBool::new(false));
        Ok(Self {
            issuer: "https://auth.openai.com".into(),
            resource: "https://api.openai.com/v1".into(),
            client: Http::new(stop.clone())?,
            stop,
        })
    }

    #[cfg(target_os = "linux")]
    pub fn local_only() -> Self {
        let stop = Arc::new(AtomicBool::new(false));
        Self { issuer: String::new(), resource: String::new(), client: Http::local_only(stop.clone()), stop }
    }
    fn tokens(&self, form: &[(&str, &str)]) -> Result<Tokens> {
        let r = self.client.send(|c| {
            c.post(format!("{}/api/accounts/oauth/token", self.issuer))
                .form(form)
        })?;
        json_body(r, 1 << 20).map_err(|_| fault("auth_error"))
    }
    fn verify_id(&self, jwt: &str, client_id: &str, nonce: &str) -> Result<Claims> {
        let header = decode_header(jwt)?;
        ensure!(header.alg == Algorithm::RS256, "ID token 簽章演算法不符");
        let keys: Value = json_body(
            self.client
                .send(|c| c.get(format!("{}/.well-known/jwks.json", self.issuer)))?,
            1 << 20,
        )?;
        let mut validation = Validation::new(Algorithm::RS256);
        validation.set_issuer(&[&self.issuer]);
        validation.set_audience(&[client_id]);
        validation.set_required_spec_claims(&["iss", "sub", "aud", "exp"]);
        validation.leeway = 0;
        validation.validate_nbf = true;
        for jwk in keys["keys"].as_array().context("JWKS 沒有金鑰")? {
            if jwk["kty"] != "RSA"
                || jwk["use"].as_str().is_some_and(|v| v != "sig")
                || jwk["alg"].as_str().is_some_and(|v| v != "RS256")
                || header
                    .kid
                    .as_ref()
                    .is_some_and(|k| jwk["kid"] != k.as_str())
            {
                continue;
            }
            let (Some(n), Some(e)) = (jwk["n"].as_str(), jwk["e"].as_str()) else {
                continue;
            };
            let key = DecodingKey::from_rsa_components(n, e)?;
            if let Ok(token) = decode::<Claims>(jwt, &key, &validation) {
                let c = token.claims;
                let multi = c.aud.as_array().is_some_and(|a| a.len() > 1);
                ensure!(
                    !c.sub.is_empty()
                        && c.iat > 0
                        && same(&c.nonce, nonce)
                        && (c.azp == client_id || (!multi && c.azp.is_empty())),
                    "ID token 聲明不符"
                );
                return Ok(c);
            }
        }
        bail!("無法驗證 ID token")
    }
    pub fn login(&self, store: &mut Store, browser: impl FnOnce(&str) -> Result<()>) -> Result<()> {
        let mut id = store.identity.clone();
        let client = if id.client.is_empty() {
            &id.pending
        } else {
            &id.client
        }
        .clone();
        let (state, n, verifier) = (nonce(), nonce(), nonce());
        let listener = TcpListener::bind(("127.0.0.1", 0))?;
        listener.set_nonblocking(true)?;
        let redirect = format!("http://{}/auth/callback", listener.local_addr()?);
        let mut url = Url::parse(&format!("{}/api/accounts/authorize", self.issuer))?;
        {
            let mut q = url.query_pairs_mut();
            q.append_pair(
                "client_id",
                if client.is_empty() {
                    "dynamic_agent_client"
                } else {
                    &client
                },
            )
            .append_pair("response_type", "code")
            .append_pair(
                "scope",
                &format!("openid profile email offline_access resource.invoke {INVOKE}"),
            )
            .append_pair("resource", &self.resource)
            .append_pair("redirect_uri", &redirect)
            .append_pair("state", &state)
            .append_pair("nonce", &n)
            .append_pair("code_challenge_method", "S256")
            .append_pair(
                "code_challenge",
                &URL_SAFE_NO_PAD.encode(Sha256::digest(verifier.as_bytes())),
            )
            .append_pair("ext_agent_host_id", &id.host);
            if client.is_empty() {
                q.append_pair("agent_name_hint", "AgenticOS");
            } else if !id.email.is_empty() {
                q.append_pair("login_hint", &id.email);
            }
        }
        browser(url.as_str())?;
        let until = Instant::now() + Duration::from_secs(180);
        let result = loop {
            if self.stop.load(Ordering::Relaxed) || Instant::now() >= until {
                return Err(fault("auth_error"));
            }
            match listener.accept() {
                Ok((mut stream, _)) => {
                    if let Ok(Some(q)) = callback(&mut stream, &state) {
                        break q;
                    }
                }
                Err(e) if e.kind() == io::ErrorKind::WouldBlock => {
                    thread::sleep(Duration::from_millis(25))
                }
                Err(e) => return Err(e.into()),
            }
        };
        let issued = result
            .get("client_id")
            .filter(|c| !c.is_empty())
            .unwrap_or(&client)
            .clone();
        let code = result
            .get("code")
            .filter(|c| !c.is_empty())
            .context("缺少授權碼")?;
        ensure!(
            result.get("error").is_none_or(String::is_empty)
                && !issued.is_empty()
                && issued != "dynamic_agent_client"
                && (client.is_empty() || issued == client),
            "授權客戶端不符"
        );
        id.pending = issued.clone();
        store.set_identity(id.clone())?;
        let mut tokens = self.tokens(&[
            ("grant_type", "authorization_code"),
            ("client_id", &issued),
            ("redirect_uri", &redirect),
            ("code_verifier", &verifier),
            ("code", code),
            ("resource", &self.resource),
        ])?;
        let c = self.verify_id(&tokens.id_token, &issued, &n)?;
        ensure!(id.subject.is_empty() || id.subject == c.sub, "授權帳號不符");
        set_expiry(&mut tokens)?;
        id.tokens = tokens;
        id.pending.clear();
        id.client = issued;
        id.subject = c.sub;
        id.email = if c.email.is_empty() {
            "ChatGPT".into()
        } else {
            c.email
        };
        store.set_identity(id)
    }
    pub fn access(&self, store: &mut Store, force: bool) -> Result<String> {
        let mut id = store.identity.clone();
        let old = &id.tokens;
        if old.access_token.is_empty() {
            return Err(fault("needs_login"));
        }
        if !granted(&old.scope) {
            return Err(fault("plan_error"));
        }
        let near_expiry = DateTime::parse_from_rfc3339(&old.expires_at)
            .map_or(true, |t| t.timestamp() - Utc::now().timestamp() < 60);
        if force || near_expiry {
            if old.refresh_token.is_empty() {
                return Err(fault("auth_error"));
            }
            let mut next = self.tokens(&[
                ("grant_type", "refresh_token"),
                ("client_id", &id.client),
                ("refresh_token", &old.refresh_token),
                ("resource", &self.resource),
            ])?;
            if next.refresh_token.is_empty() {
                next.refresh_token = old.refresh_token.clone();
            }
            if next.scope.is_empty() {
                next.scope = old.scope.clone();
            }
            if next.id_token.is_empty() {
                next.id_token = old.id_token.clone();
            }
            set_expiry(&mut next)?;
            id.tokens = next;
            store.set_identity(id)?;
        }
        if !granted(&store.identity.tokens.scope) {
            return Err(fault("plan_error"));
        }
        Ok(store.identity.tokens.access_token.clone())
    }
    fn revoke(&self, client: &str, refresh: &str) -> Result<()> {
        if refresh.is_empty() {
            return Ok(());
        }
        let doc: Value = json_body(
            self.client
                .send(|c| c.get(format!("{}/.well-known/openid-configuration", self.issuer)))?,
            1 << 20,
        )?;
        let url = Url::parse(
            doc["revocation_endpoint"]
                .as_str()
                .context("找不到撤銷端點")?,
        )?;
        ensure!(
            url.origin() == Url::parse(&self.issuer)?.origin()
                && url.username().is_empty()
                && url.password().is_none(),
            "撤銷端點與 issuer 不符"
        );
        let res = self.client.send(|c| {
            c.post(url).form(&[
                ("token", refresh),
                ("token_type_hint", "refresh_token"),
                ("client_id", client),
            ])
        })?;
        ensure!(res.status().is_success(), "撤銷失敗");
        Ok(())
    }
    pub fn logout(&self, store: &mut Store) -> Result<()> {
        let mut id = store.identity.clone();
        let revoked = self.revoke(&id.client, &id.tokens.refresh_token).is_ok();
        id.tokens = Tokens::default();
        store.set_identity(id)?;
        if !revoked {
            return Err(fault("logout_warning"));
        }
        Ok(())
    }
    pub fn model(&self, store: &mut Store) -> Result<Responses> {
        self.model_for_answer(store, None, None)
    }
    pub(crate) fn model_for_answer(
        &self,
        store: &mut Store,
        deadline: Option<Instant>,
        stop: Option<Arc<AtomicBool>>,
    ) -> Result<Responses> {
        let mut client = self.client.clone();
        client.deadline = deadline;
        client.operation_stop = stop;
        // 更新權杖須連同儲存作業一起完成。模型清單可隨前景回覆中止。
        let mut token = self.access(store, false)?;
        let models = |token: &str| {
            client.send(|c| {
                c.get(format!("{}/models", self.resource))
                    .bearer_auth(token)
            })
        };
        let mut res = models(&token)?;
        if res.status().as_u16() == 401 {
            if client
                .operation_stop
                .as_ref()
                .is_some_and(|stop| stop.load(Ordering::Acquire))
            {
                return Err(fault("reply_stopped"));
            }
            token = self.access(store, true)?;
            res = models(&token)?;
        }
        crate::models::responses::check_status(&res)?;
        let list: Value = json_body(res, 2 << 20)?;
        let model = list["models"]
            .as_array()
            .and_then(|a| {
                a.iter()
                    .filter(|m| m["visibility"] == "list")
                    .find_map(|m| m["slug"].as_str().filter(|s| !s.is_empty()))
            })
            .ok_or_else(|| fault("plan_error"))?;
        Ok(Responses::new(client, &self.resource, token, model.into()))
    }
}
fn set_expiry(t: &mut Tokens) -> Result<()> {
    let Some(end) = TimeDelta::try_seconds(t.expires_in)
        .filter(|_| t.expires_in > 0 && !t.access_token.is_empty())
        .and_then(|d| Utc::now().checked_add_signed(d))
    else {
        return Err(fault("auth_error"));
    };
    t.expires_at = end.to_rfc3339_opts(chrono::SecondsFormat::AutoSi, true);
    Ok(())
}
