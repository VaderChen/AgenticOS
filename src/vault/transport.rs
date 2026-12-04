//! 代用端只回傳固定欄位。SSH 只驗證登入，HTTPS 不跟隨轉址。
use super::{Auth, Entry, Remote};
use anyhow::{Context, Result, ensure};
use base64::{Engine, engine::general_purpose::STANDARD};
use serde_json::{Value, json};
use std::{
    net::{IpAddr, SocketAddr, TcpStream, ToSocketAddrs},
    sync::mpsc,
    time::{Duration, Instant},
};

pub(super) fn https_url(raw: &str) -> Result<reqwest::Url> {
    let url = reqwest::Url::parse(raw).map_err(|_| anyhow::anyhow!("HTTPS 網址無效"))?;
    ensure!(
        raw.len() <= 2048
            && url.scheme() == "https"
            && url.host().is_some()
            && url.username().is_empty()
            && url.password().is_none()
            && url.fragment().is_none(),
        "請填寫 HTTPS 網址，帳密請填在獨立欄位"
    );
    Ok(url)
}

pub(super) fn host_ok(host: &str) -> bool {
    if host.parse::<IpAddr>().is_ok() {
        return true;
    }
    !host.is_empty()
        && host.len() <= 253
        && host.trim_end_matches('.').split('.').all(|label| {
            (1..=63).contains(&label.len())
                && !label.starts_with('-')
                && !label.ends_with('-')
                && label
                    .bytes()
                    .all(|b| b.is_ascii_alphanumeric() || b == b'-')
        })
}

pub(super) fn validate_remote(remote: &Remote) -> Result<()> {
    ensure!(
        host_ok(&remote.host) && remote.port > 0,
        "SSH 或 SFTP 主機位址或連接埠無效"
    );
    let username = &remote.username;
    ensure!(
        (1..=64).contains(&username.len())
            && !username.starts_with('-')
            && username
                .bytes()
                .all(|b| b.is_ascii_alphanumeric() || b"_-.".contains(&b)),
        "SSH 或 SFTP 帳號無效"
    );
    let mut parts = remote.host_key.split_ascii_whitespace();
    let kind = parts.next().context("缺少主機公鑰類型")?;
    ensure!(
        matches!(
            kind,
            "ssh-ed25519"
                | "ssh-rsa"
                | "ecdsa-sha2-nistp256"
                | "ecdsa-sha2-nistp384"
                | "ecdsa-sha2-nistp521"
        ),
        "主機公鑰類型無效"
    );
    let data = STANDARD.decode(parts.next().context("缺少主機公鑰")?)?;
    ensure!(
        parts.next().is_none()
            && data.len() <= 8192
            && data.get(..4) == Some(&(kind.len() as u32).to_be_bytes())
            && data.get(4..4 + kind.len()) == Some(kind.as_bytes()),
        "主機公鑰格式無效"
    );
    Ok(())
}

fn remaining(deadline: Instant) -> Result<Duration> {
    let timeout = deadline.saturating_duration_since(Instant::now());
    ensure!(!timeout.is_zero(), "金庫授權已結束或連線逾時");
    Ok(timeout)
}

fn tcp(remote: &Remote, deadline: Instant) -> Result<TcpStream> {
    let addresses = if let Ok(ip) = remote.host.parse::<IpAddr>() {
        vec![SocketAddr::new(ip, remote.port)]
    } else {
        let (send, receive) = mpsc::sync_channel(1);
        let host = remote.host.clone();
        let port = remote.port;
        std::thread::Builder::new()
            .name("vault-resolve".into())
            .spawn(move || {
                let result = (host.as_str(), port)
                    .to_socket_addrs()
                    .map(|list| list.take(16).collect::<Vec<_>>());
                let _ = send.send(result);
            })?;
        receive.recv_timeout(remaining(deadline)?)??
    };
    for address in addresses {
        if let Ok(stream) = TcpStream::connect_timeout(&address, remaining(deadline)?) {
            return Ok(stream);
        }
    }
    anyhow::bail!("無法連線")
}

fn limit(session: &ssh2::Session, deadline: Instant) -> Result<()> {
    session.set_timeout(remaining(deadline)?.as_millis().clamp(1, u32::MAX as u128) as u32);
    Ok(())
}

fn ssh_check(remote: &Remote, auth: &Auth, deadline: Instant, sftp: bool) -> Result<Value> {
    validate_remote(remote)?;
    let pinned = STANDARD.decode(
        remote
            .host_key
            .split_ascii_whitespace()
            .nth(1)
            .context("缺少主機公鑰")?,
    )?;
    let mut session = ssh2::Session::new()?;
    session.set_tcp_stream(tcp(remote, deadline)?);
    session.method_pref(ssh2::MethodType::HostKey,
        "ssh-ed25519,ecdsa-sha2-nistp256,ecdsa-sha2-nistp384,ecdsa-sha2-nistp521,rsa-sha2-512,rsa-sha2-256")?;
    limit(&session, deadline)?;
    session.handshake()?;
    if !session.host_key().is_some_and(|(key, _)| key == pinned) {
        return Ok(json!({"status":"host_key_mismatch"}));
    }
    limit(&session, deadline)?;
    let authenticated = match auth {
        Auth::Password { value } => session.userauth_password(&remote.username, value),
        Auth::Key {
            private_key,
            passphrase,
        } => session.userauth_pubkey_memory(
            &remote.username,
            None,
            private_key,
            (!passphrase.is_empty()).then_some(passphrase.as_str()),
        ),
        _ => anyhow::bail!("SSH 或 SFTP 驗證類型無效"),
    };
    if authenticated.is_err() || !session.authenticated() {
        return Ok(json!({"status":"authentication_failed"}));
    }
    if sftp {
        limit(&session, deadline)?;
        let _subsystem = session.sftp()?;
    }
    Ok(json!({"status":"connected"}))
}

pub(super) fn check(entry: &Entry, lease: Instant) -> Result<Value> {
    let deadline = lease.min(Instant::now() + Duration::from_secs(9));
    match entry {
        Entry::Https {
            url,
            username,
            auth,
        } => {
            let timeout = deadline.saturating_duration_since(Instant::now());
            ensure!(!timeout.is_zero(), "金庫授權已結束");
            let client = reqwest::blocking::Client::builder()
                .https_only(true)
                .no_proxy()
                .redirect(reqwest::redirect::Policy::none())
                .timeout(timeout)
                .build()?;
            let request = client.head(https_url(url)?);
            let request = match auth {
                Auth::None => request,
                Auth::Password { value } => request.basic_auth(username, Some(value)),
                Auth::Bearer { value } => request.bearer_auth(value),
                _ => anyhow::bail!("HTTPS 驗證類型無效"),
            };
            let response = request.send()?;
            Ok(json!({"status":"http_response","code":response.status().as_u16()}))
        }
        Entry::Ssh { remote, auth } => ssh_check(remote, auth, deadline, false),
        Entry::Sftp { remote, auth } => ssh_check(remote, auth, deadline, true),
        Entry::Ip { .. } => Ok(json!({"status":"local_record_only"})),
    }
}
