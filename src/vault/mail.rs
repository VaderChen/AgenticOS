//! 以裝置帳號管理收發郵件。應用程式只取得可顯示的資料。
use super::{LOCK_MARK, Vault};
use anyhow::{Context, Result, bail, ensure};
use base64::{Engine, engine::general_purpose::STANDARD};
use imap::{Client, Session, types::Flag};
use mail_parser::MessageParser;
use rustls::{ClientConfig, ClientConnection, RootCertStore, StreamOwned, pki_types::ServerName};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::{
    io::{self, BufRead, BufReader, Read, Write},
    net::{TcpStream, ToSocketAddrs},
    os::unix::process::CommandExt,
    path::Path,
    process::{Command, Stdio},
    sync::Arc,
    time::Duration,
};
use tempfile::NamedTempFile;
use zeroize::{Zeroize, Zeroizing};

const TIMEOUT: Duration = Duration::from_secs(12);
const PAGE: u32 = 24;
const MAX_BODY: usize = 64 * 1024;
const MAX_RESPONSE: usize = 4 * 1024 * 1024;

#[derive(Clone, Copy, Deserialize, Serialize)]
#[serde(rename_all = "snake_case")]
enum Provider {
    Gmail,
    Icloud,
    Imap,
}

#[derive(Deserialize, Serialize)]
struct Account {
    id: String,
    provider: Provider,
    email: String,
    imap: String,
    imap_port: u16,
    smtp: String,
    smtp_port: u16,
    secret: String,
    enabled: bool,
}

impl Drop for Account {
    fn drop(&mut self) {
        self.secret.zeroize();
    }
}

#[derive(Default, Deserialize, Serialize)]
struct Accounts {
    accounts: Vec<Account>,
    preferred: Option<String>,
}

#[derive(Deserialize)]
struct NewAccount {
    provider: Provider,
    email: String,
    #[serde(default)]
    imap: String,
    #[serde(default)]
    smtp: String,
    #[serde(default = "default_imap")]
    imap_port: u16,
    #[serde(default = "default_smtp")]
    smtp_port: u16,
    secret: String,
}
fn default_imap() -> u16 {
    993
}
fn default_smtp() -> u16 {
    587
}

impl Drop for NewAccount {
    fn drop(&mut self) {
        self.secret.zeroize();
    }
}

fn email(address: &str) -> bool {
    let Some((name, domain)) = address.rsplit_once('@') else {
        return false;
    };
    !name.is_empty()
        && address.len() <= 254
        && name.len() <= 64
        && name
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || b".!#$%&'*+-/=?^_`{|}~".contains(&byte))
        && !name.starts_with('.')
        && !name.ends_with('.')
        && !name.contains("..")
        && hostname(domain)
}

fn hostname(host: &str) -> bool {
    !host.is_empty()
        && host.len() <= 253
        && host.split('.').all(|part| {
            !part.is_empty()
                && part.len() <= 63
                && !part.starts_with('-')
                && !part.ends_with('-')
                && part
                    .bytes()
                    .all(|byte| byte.is_ascii_alphanumeric() || byte == b'-')
        })
}

impl NewAccount {
    fn validate(self) -> Result<Account> {
        ensure!(
            email(&self.email)
                && !self.secret.is_empty()
                && self.secret.len() <= 1024
                && !self.secret.chars().any(char::is_control),
            "invalid"
        );
        let (imap, imap_port, smtp, smtp_port) = match self.provider {
            Provider::Gmail => ("imap.gmail.com", 993, "smtp.gmail.com", 587),
            Provider::Icloud => ("imap.mail.me.com", 993, "smtp.mail.me.com", 587),
            Provider::Imap => (
                self.imap.as_str(),
                self.imap_port,
                self.smtp.as_str(),
                self.smtp_port,
            ),
        };
        ensure!(
            hostname(imap) && hostname(smtp) && imap_port > 0 && smtp_port > 0,
            "invalid"
        );
        Ok(Account {
            id: uuid::Uuid::new_v4().simple().to_string(),
            provider: self.provider,
            email: self.email.clone(),
            imap: imap.into(),
            imap_port,
            smtp: smtp.into(),
            smtp_port,
            secret: self.secret.clone(),
            enabled: true,
        })
    }
}

#[derive(Deserialize)]
#[serde(tag = "op", rename_all = "snake_case")]
enum Request {
    Unlock,
    Accounts,
    Add {
        account: NewAccount,
    },
    SetEnabled {
        id: String,
        enabled: bool,
    },
    SetDefault {
        id: String,
    },
    Remove {
        id: String,
    },
    Inbox {
        id: String,
        before: Option<u32>,
        validity: Option<u32>,
    },
    Read {
        id: String,
        uid: u32,
        validity: u32,
    },
    Send {
        id: String,
        to: String,
        subject: String,
        body: String,
    },
}

fn inventory(accounts: &Accounts) -> Value {
    json!({"accounts":accounts.accounts.iter().map(|account|json!({
        "id":account.id,"provider":account.provider,"email":account.email,"enabled":account.enabled
    })).collect::<Vec<_>>(),"preferred":accounts.preferred})
}

struct BoundedStream {
    stream: StreamOwned<ClientConnection, TcpStream>,
    remaining: usize,
}
impl Read for BoundedStream {
    fn read(&mut self, bytes: &mut [u8]) -> io::Result<usize> {
        if self.remaining == 0 {
            return Err(io::Error::other("mail response exceeds limit"));
        }
        let len = bytes.len().min(self.remaining);
        let count = self.stream.read(&mut bytes[..len])?;
        self.remaining -= count;
        Ok(count)
    }
}
impl Write for BoundedStream {
    fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
        self.stream.write(bytes)
    }
    fn flush(&mut self) -> io::Result<()> {
        self.stream.flush()
    }
}

fn inbox_session(account: &Account) -> Result<Session<BoundedStream>> {
    let tcp = (account.imap.as_str(), account.imap_port)
        .to_socket_addrs()
        .context("network")?
        .take(6)
        .find_map(|address| TcpStream::connect_timeout(&address, Duration::from_secs(4)).ok())
        .context("network")?;
    tcp.set_read_timeout(Some(TIMEOUT))?;
    tcp.set_write_timeout(Some(TIMEOUT))?;
    let mut roots = RootCertStore::empty();
    roots.add_parsable_certificates(rustls_native_certs::load_native_certs().certs);
    let config = ClientConfig::builder()
        .with_root_certificates(roots)
        .with_no_client_auth();
    let connection = ClientConnection::new(
        Arc::new(config),
        ServerName::try_from(account.imap.clone())?,
    )?;
    let mut client = Client::new(BoundedStream {
        stream: StreamOwned::new(connection, tcp),
        remaining: MAX_RESPONSE,
    });
    client.read_greeting().context("network")?;
    client
        .login(&account.email, &account.secret)
        .map_err(|_| anyhow::anyhow!("authentication"))
}

fn bounded_text(value: &str, max: usize) -> String {
    value
        .chars()
        .filter(|c| !c.is_control() || matches!(c, '\n' | '\t'))
        .take(max)
        .collect()
}

fn sender(parsed: &mail_parser::Message<'_>) -> (String, String) {
    parsed
        .from()
        .and_then(|from| from.first())
        .map_or((String::new(), String::new()), |from| {
            let address = bounded_text(from.address().unwrap_or_default(), 254);
            let name = bounded_text(from.name().unwrap_or(&address), 200);
            (name, address)
        })
}

fn inbox(account: &Account, before: Option<u32>, expected: Option<u32>) -> Result<Value> {
    let mut session = inbox_session(account)?;
    let mailbox = session.examine("INBOX").context("network")?;
    let validity = mailbox.uid_validity.context("invalid_mailbox")?;
    ensure!(
        expected.is_none_or(|expected| expected == validity),
        "changed"
    );
    if mailbox.exists == 0 || before == Some(1) {
        return Ok(json!({"messages":[],"validity":validity}));
    }
    let search = before.map_or_else(
        || "ALL".to_string(),
        |n| format!("UID 1:{}", n.saturating_sub(1)),
    );
    let mut ids: Vec<_> = session
        .uid_search(search)
        .context("network")?
        .into_iter()
        .collect();
    if ids.is_empty() {
        return Ok(json!({"messages":[],"validity":validity}));
    }
    ids.sort_unstable();
    let start = ids.len().saturating_sub(PAGE as usize);
    let selected = ids[start..]
        .iter()
        .map(u32::to_string)
        .collect::<Vec<_>>()
        .join(",");
    let records = session
        .uid_fetch(selected, "(UID FLAGS BODY.PEEK[HEADER])")
        .context("network")?;
    let parser = MessageParser::default();
    let mut messages = Vec::new();
    let mut sorted: Vec<_> = records.iter().filter(|item| item.uid.is_some()).collect();
    sorted.sort_unstable_by_key(|item| std::cmp::Reverse(item.uid));
    for item in sorted {
        let Some(uid) = item
            .uid
            .filter(|uid| ids[start..].binary_search(uid).is_ok())
        else {
            continue;
        };
        let Some(mail) = item.header().and_then(|body| parser.parse(body)) else {
            continue;
        };
        let (from, address) = sender(&mail);
        messages.push(json!({
            "uid":uid,"from":from,"address":address,"subject":bounded_text(mail.subject().unwrap_or_default(),300),
            "date":mail.date().map(|date|date.to_timestamp()),
            "seen":item.flags().contains(&Flag::Seen)
        }));
    }
    Ok(json!({"messages":messages,"validity":validity,"before":(start > 0).then_some(ids[start])}))
}

fn read(account: &Account, uid: u32, validity: u32) -> Result<Value> {
    ensure!(uid > 0 && validity > 0, "invalid");
    let mut session = inbox_session(account)?;
    let folder = session.examine("INBOX").context("network")?;
    ensure!(folder.uid_validity == Some(validity), "changed");
    let messages = session
        .uid_fetch(uid.to_string(), "(UID RFC822.SIZE BODY.PEEK[])")
        .context("network")?;
    let record = messages
        .iter()
        .find(|item| item.uid == Some(uid))
        .context("changed")?;
    let parser = MessageParser::default();
    let message = record
        .body()
        .and_then(|bytes| parser.parse(bytes))
        .context("invalid_mailbox")?;
    let (from, address) = sender(&message);
    let text = message.body_text(0).unwrap_or_default();
    let reply_address = message
        .reply_to()
        .and_then(|addresses| addresses.first())
        .and_then(|from| from.address())
        .filter(|value| email(value))
        .unwrap_or(&address);
    Ok(json!({
        "from":from,"address":address,"reply_to":reply_address,
        "subject":bounded_text(message.subject().unwrap_or_default(),300),
        "date":message.date().map(|date|date.to_timestamp()),
        "body":bounded_text(&text,MAX_BODY),
        "attachments":message.attachment_count()
    }))
}

fn encoded_subject(subject: &str) -> String {
    let mut words = Vec::new();
    let mut part = String::new();
    for ch in subject.chars() {
        if part.len() + ch.len_utf8() > 42 {
            words.push(format!("=?UTF-8?B?{}?=", STANDARD.encode(part.as_bytes())));
            part.clear();
        }
        part.push(ch);
    }
    if !part.is_empty() {
        words.push(format!("=?UTF-8?B?{}?=", STANDARD.encode(part.as_bytes())));
    }
    words.join("\r\n ")
}

fn message(account: &Account, to: &str, subject: &str, body: &str) -> Result<Vec<u8>> {
    ensure!(
        email(to)
            && subject.len() <= 998
            && !subject.chars().any(char::is_control)
            && !body.trim().is_empty()
            && body.len() <= MAX_BODY,
        "invalid"
    );
    let mut out = Vec::new();
    let date = chrono::Utc::now().to_rfc2822();
    let id = uuid::Uuid::new_v4().simple();
    let domain = account.email.rsplit_once('@').context("invalid")?.1;
    write!(
        out,
        "Date: {date}\r\nMessage-ID: <{id}@{domain}>\r\nFrom: <{}>\r\nTo: <{to}>\r\nSubject: {}\r\nMIME-Version: 1.0\r\nContent-Type: text/plain; charset=UTF-8\r\nContent-Transfer-Encoding: base64\r\n\r\n",
        account.email,
        encoded_subject(subject)
    )?;
    let normalized = body
        .replace("\r\n", "\n")
        .replace('\r', "\n")
        .replace('\n', "\r\n");
    for line in STANDARD.encode(normalized.as_bytes()).as_bytes().chunks(76) {
        out.write_all(line)?;
        out.write_all(b"\r\n")?;
    }
    Ok(out)
}

fn config(writer: &mut impl Write, key: &str, value: &str) -> io::Result<()> {
    let escaped = Zeroizing::new(value.replace('\\', "\\\\").replace('"', "\\\""));
    writeln!(writer, "{key} = \"{}\"", escaped.as_str())
}

fn send(account: &Account, to: &str, subject: &str, body: &str) -> Result<Value> {
    let content = Zeroizing::new(message(account, to, subject, body)?);
    let mut file = NamedTempFile::new()?;
    file.write_all(&content)?;
    let curl = ["/usr/local/bin/curl", "/usr/bin/curl"]
        .into_iter()
        .find(|name| Path::new(name).is_file())
        .context("unavailable")?;
    let mut command = Command::new(curl);
    command
        .args([
            "--disable",
            "--silent",
            "--noproxy",
            "*",
            "--proto",
            "=smtp,smtps",
            "--ssl-reqd",
            "--connect-timeout",
            "10",
            "--max-time",
            "25",
            "--config",
            "-",
        ])
        .env_clear()
        .env("PATH", "/usr/local/bin:/usr/bin:/bin")
        .stdin(Stdio::piped())
        .stdout(Stdio::null())
        .stderr(Stdio::null());
    let parent = std::process::id();
    unsafe {
        command.pre_exec(move || {
            if libc::prctl(libc::PR_SET_PDEATHSIG, libc::SIGTERM) == 0
                && libc::getppid() == parent as i32
            {
                Ok(())
            } else {
                Err(io::Error::other("mail service ended"))
            }
        });
    }
    let mut child = command.spawn().context("unavailable")?;
    let wrote = (|| -> Result<()> {
        let mut pipe = child.stdin.take().context("unavailable")?;
        let scheme = if account.smtp_port == 465 {
            "smtps"
        } else {
            "smtp"
        };
        config(
            &mut pipe,
            "url",
            &format!("{scheme}://{}:{}", account.smtp, account.smtp_port),
        )?;
        let user = Zeroizing::new(format!("{}:{}", account.email, account.secret));
        config(&mut pipe, "user", &user)?;
        config(&mut pipe, "mail-from", &account.email)?;
        config(&mut pipe, "mail-rcpt", to)?;
        config(
            &mut pipe,
            "upload-file",
            file.path().to_str().context("unavailable")?,
        )?;
        Ok(())
    })();
    if let Err(error) = wrote {
        let _ = child.kill();
        let _ = child.wait();
        return Err(error);
    }
    let result = child.wait()?;
    match result.code() {
        Some(0) => Ok(json!({"sent":true})),
        Some(67) => bail!("authentication"),
        _ => bail!("delivery_unknown"),
    }
}

fn dispatch(vault: &Vault, phrase: &[u8], request: Request) -> Result<Value> {
    ensure!(!Path::new(LOCK_MARK).exists(), "locked");
    let persistent = matches!(
        request,
        Request::Unlock
            | Request::Add { .. }
            | Request::SetEnabled { .. }
            | Request::SetDefault { .. }
            | Request::Remove { .. }
    );
    let _lock = if persistent {
        Some(vault.lock().context("busy")?)
    } else {
        None
    };
    let (mut accounts, version) = vault.open_records::<Accounts>(phrase).context("locked")?;
    let mut save = false;
    let resolve = |id: &str| -> Result<&Account> {
        let target = accounts
            .accounts
            .iter()
            .find(|account| account.id == id)
            .context("changed")?;
        ensure!(target.enabled, "disabled");
        ensure!(
            version.is_some_and(|version| vault.still_current(version))
                && !Path::new(LOCK_MARK).exists(),
            "changed"
        );
        Ok(target)
    };
    match request {
        Request::Unlock => {
            if version.is_none() {
                ensure!(
                    std::str::from_utf8(phrase)?.chars().count() >= 12,
                    "short_phrase"
                );
                save = true;
            }
        }
        Request::Accounts => {}
        Request::Add { account } => {
            ensure!(accounts.accounts.len() < 24, "account_limit");
            let account = account.validate()?;
            ensure!(
                !accounts
                    .accounts
                    .iter()
                    .any(|old| old.email.eq_ignore_ascii_case(&account.email)
                        && old.imap == account.imap
                        && old.imap_port == account.imap_port),
                "exists"
            );
            if accounts.preferred.is_none() {
                accounts.preferred = Some(account.id.clone());
            }
            accounts.accounts.push(account);
            save = true;
        }
        Request::SetEnabled { id, enabled } => {
            accounts
                .accounts
                .iter_mut()
                .find(|account| account.id == id)
                .context("changed")?
                .enabled = enabled;
            save = true;
        }
        Request::SetDefault { id } => {
            resolve(&id)?;
            accounts.preferred = Some(id);
            save = true;
        }
        Request::Remove { id } => {
            let index = accounts
                .accounts
                .iter()
                .position(|account| account.id == id)
                .context("changed")?;
            accounts.accounts.remove(index);
            if accounts.preferred.as_deref() == Some(&id) {
                accounts.preferred = None;
            }
            save = true;
        }
        Request::Inbox {
            id,
            before,
            validity,
        } => return inbox(resolve(&id)?, before, validity),
        Request::Read { id, uid, validity } => return read(resolve(&id)?, uid, validity),
        Request::Send {
            id,
            to,
            subject,
            body,
        } => return send(resolve(&id)?, &to, &subject, &body),
    }
    if save {
        ensure!(!Path::new(LOCK_MARK).exists(), "locked");
        vault.save(&accounts, phrase)?;
    }
    Ok(inventory(&accounts))
}

pub fn run() -> Result<()> {
    let mut input = BufReader::new(io::stdin().lock()).take((512 * 1024 + 1024) as u64);
    let mut phrase = Zeroizing::new(String::new());
    input.read_line(&mut phrase)?;
    let mut request = Zeroizing::new(Vec::new());
    input.read_to_end(&mut request)?;
    let result = (|| {
        ensure!(
            phrase.ends_with('\n') && phrase.len() <= 513 && phrase.len() > 1,
            "locked"
        );
        ensure!(request.len() <= 512 * 1024, "invalid");
        let vault = Vault::local_store("mail-accounts")?;
        dispatch(
            &vault,
            phrase.trim_end_matches('\n').as_bytes(),
            serde_json::from_slice(&request)?,
        )
    })();
    match result {
        Ok(value) => println!("{}", json!({"ok":true,"value":value})),
        Err(error) => {
            let kind = error.to_string();
            let safe = [
                "locked",
                "short_phrase",
                "invalid",
                "changed",
                "disabled",
                "authentication",
                "network",
                "invalid_mailbox",
                "exists",
                "account_limit",
                "delivery_unknown",
                "busy",
                "unavailable",
            ];
            let code = if safe.contains(&kind.as_str()) {
                &kind
            } else {
                "unavailable"
            };
            println!("{}", json!({"ok":false,"code":code}));
        }
    }
    Ok(())
}
