//! 以裝置帳號管理收發郵件。應用程式只取得可顯示的資料。
use super::{LOCK_MARK, Vault};
use crate::workspace::mailto::{email, hostname};
use anyhow::{Context, Result, bail, ensure};
use base64::{
    Engine,
    engine::general_purpose::{STANDARD, STANDARD_NO_PAD},
};
use imap::{
    Client, Session,
    types::{Flag, NameAttribute},
};
use mail_parser::{Message, MessageParser, MimeHeaders};
use rustls::{ClientConfig, ClientConnection, RootCertStore, StreamOwned, pki_types::ServerName};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::{
    ffi::OsString,
    fs::OpenOptions,
    io::{self, BufRead, BufReader, Read, Write},
    net::{TcpStream, ToSocketAddrs},
    os::unix::{fs::OpenOptionsExt, process::CommandExt},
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
const MAX_MESSAGE: usize = 12 * 1024 * 1024;
const MAX_OUTGOING_ATTACHMENTS: usize = 4;
const MAX_OUTGOING_BYTES: usize = 8 * 1024 * 1024;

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
    Folders {
        id: String,
    },
    Inbox {
        id: String,
        #[serde(default = "inbox_folder")]
        folder: String,
        #[serde(default)]
        query: String,
        before: Option<u32>,
        validity: Option<u32>,
    },
    Read {
        id: String,
        #[serde(flatten)]
        message: MessageKey,
    },
    SetSeen {
        id: String,
        #[serde(flatten)]
        message: MessageKey,
        seen: bool,
    },
    SaveAttachment {
        id: String,
        #[serde(flatten)]
        message: MessageKey,
        index: u32,
    },
    Send {
        id: String,
        to: String,
        #[serde(default)]
        cc: String,
        #[serde(default)]
        bcc: String,
        subject: String,
        body: String,
        reply_id: Option<String>,
    },
}

#[derive(Deserialize)]
struct MessageKey {
    #[serde(default = "inbox_folder")]
    folder: String,
    uid: u32,
    validity: u32,
}

fn inbox_folder() -> String {
    "INBOX".into()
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

fn connect(account: &Account, limit: usize) -> Result<Session<BoundedStream>> {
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
        remaining: limit,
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

fn valid_folder(value: &str) -> bool {
    !value.is_empty() && value.len() <= 1024 && !value.chars().any(char::is_control)
}

fn folder_label(name: &str) -> String {
    let mut decoded = String::new();
    let mut rest = name;
    while let Some((prefix, tail)) = rest.split_once('&') {
        decoded.push_str(prefix);
        let Some((encoded, next)) = tail.split_once('-') else {
            return name.into();
        };
        if encoded.is_empty() {
            decoded.push('&');
        } else {
            let Ok(bytes) = STANDARD_NO_PAD.decode(encoded.replace(',', "/")) else {
                return name.into();
            };
            if bytes.len() % 2 != 0 {
                return name.into();
            }
            let chars = bytes
                .chunks_exact(2)
                .map(|pair| u16::from_be_bytes([pair[0], pair[1]]));
            let Ok(label) = char::decode_utf16(chars).collect::<Result<String, _>>() else {
                return name.into();
            };
            decoded.push_str(&label);
        }
        rest = next;
    }
    decoded.push_str(rest);
    if valid_folder(&decoded) {
        decoded
    } else {
        name.into()
    }
}

fn folders(session: &mut Session<impl Read + Write>) -> Result<Value> {
    let records = session.list(Some(""), Some("*")).context("network")?;
    let mut folders = Vec::new();
    for record in records.iter() {
        let name = record.name();
        if !valid_folder(name) || name.eq_ignore_ascii_case("INBOX") {
            continue;
        }
        let mut kind = "";
        let mut selectable = true;
        for attribute in record.attributes() {
            let NameAttribute::Custom(flag) = attribute else {
                selectable &= *attribute != NameAttribute::NoSelect;
                continue;
            };
            match flag.to_ascii_lowercase().as_str() {
                "\\noselect" | "\\nonexistent" => selectable = false,
                "\\sent" => kind = "sent",
                "\\drafts" => kind = "drafts",
                "\\trash" => kind = "trash",
                "\\junk" => kind = "junk",
                "\\archive" => kind = "archive",
                _ => {}
            }
        }
        if selectable {
            folders.push((name, folder_label(name), kind));
        }
    }
    folders.sort_unstable_by(|a, b| a.1.cmp(&b.1).then(a.0.cmp(b.0)));
    folders.dedup_by_key(|folder| folder.0);
    let more = folders.len() > 256;
    let items: Vec<_> = std::iter::once(("INBOX", "INBOX".into(), "inbox"))
        .chain(folders.into_iter().take(256))
        .map(|(id, name, kind)| json!({"id":id,"name":name,"kind":kind}))
        .collect();
    Ok(json!({"folders":items,"truncated":more}))
}

fn search_criteria(query: &str, before: Option<u32>, literals: bool) -> Result<String> {
    ensure!(
        query.len() <= 512 && !query.chars().any(char::is_control),
        "invalid"
    );
    let range = before.map_or_else(|| "ALL".into(), |uid| format!("UID 1:{}", uid - 1));
    if query.is_empty() {
        Ok(range)
    } else if query.is_ascii() {
        let quoted = query.replace('\\', "\\\\").replace('"', "\\\"");
        Ok(format!("{range} TEXT \"{quoted}\""))
    } else {
        ensure!(literals, "search_charset");
        Ok(format!(
            "CHARSET UTF-8 {range} TEXT {{{}+}}\r\n{query}",
            query.len()
        ))
    }
}

fn inbox(
    session: &mut Session<impl Read + Write>,
    folder: &str,
    query: &str,
    before: Option<u32>,
    expected: Option<u32>,
) -> Result<Value> {
    ensure!(valid_folder(folder) && before != Some(0), "invalid");
    let mailbox = session.examine(folder).context("network")?;
    let validity = mailbox.uid_validity.context("invalid_mailbox")?;
    ensure!(
        expected.is_none_or(|expected| expected == validity),
        "changed"
    );
    if mailbox.exists == 0 || before == Some(1) {
        return Ok(json!({"messages":[],"validity":validity}));
    }
    let literals = if query.is_ascii() {
        false
    } else {
        let caps = session.capabilities().context("network")?;
        ["LITERAL+", "LITERAL-", "IMAP4rev2", "IMAP4REV2"]
            .into_iter()
            .any(|cap| caps.has_str(cap))
    };
    let search = search_criteria(query, before, literals)?;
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

fn validate_key(key: &MessageKey, mailbox: imap::types::Mailbox) -> Result<()> {
    ensure!(mailbox.uid_validity == Some(key.validity), "changed");
    Ok(())
}

fn with_message(
    session: &mut Session<impl Read + Write>,
    key: &MessageKey,
    action: impl FnOnce(&Message<'_>, bool) -> Result<Value>,
) -> Result<Value> {
    ensure!(
        valid_folder(&key.folder) && key.uid > 0 && key.validity > 0,
        "invalid"
    );
    validate_key(key, session.examine(&key.folder).context("network")?)?;
    let fetch = format!("(UID FLAGS BODY.PEEK[]<0.{}>)", MAX_MESSAGE + 1);
    let messages = session
        .uid_fetch(key.uid.to_string(), fetch)
        .context("network")?;
    let record = messages
        .iter()
        .find(|item| item.uid == Some(key.uid))
        .context("changed")?;
    let bytes = record.body().context("invalid_mailbox")?;
    ensure!(bytes.len() <= MAX_MESSAGE, "message_limit");
    let parser = MessageParser::default();
    let message = parser.parse(bytes).context("invalid_mailbox")?;
    action(&message, record.flags().contains(&Flag::Seen))
}

fn attachment_label(part: &mail_parser::MessagePart<'_>, index: u32) -> String {
    let name: String = part
        .attachment_name()
        .unwrap_or_default()
        .chars()
        .filter(|ch| !ch.is_control())
        .map(|ch| if matches!(ch, '/' | '\\') { '_' } else { ch })
        .take(60)
        .collect();
    let name = name.trim_matches(|ch: char| ch.is_whitespace() || ch == '.');
    if name.is_empty() {
        format!("attachment-{}", index + 1)
    } else {
        name.into()
    }
}

fn read_message(message: &Message<'_>, seen: bool) -> Result<Value> {
    let (from, address) = sender(message);
    let text = message.body_text(0).unwrap_or_default();
    let reply_address = message
        .reply_to()
        .and_then(|addresses| addresses.first())
        .and_then(|from| from.address())
        .filter(|value| email(value))
        .unwrap_or(&address);
    let attachments: Vec<_> = message
        .attachments()
        .enumerate()
        .take(128)
        .map(|(index, part)| {
            let index = index as u32;
            json!({"index":index,"name":attachment_label(part,index),"size":part.contents().len()})
        })
        .collect();
    Ok(json!({
        "from":from,"address":address,"reply_to":reply_address,
        "reply_id":message.message_id().filter(|id| email(id)),
        "subject":bounded_text(message.subject().unwrap_or_default(),300),
        "date":message.date().map(|date|date.to_timestamp()),
        "body":bounded_text(&text,MAX_BODY),"seen":seen,
        "attachments":attachments,"attachment_count":message.attachment_count()
    }))
}

fn set_seen(
    session: &mut Session<impl Read + Write>,
    key: &MessageKey,
    seen: bool,
) -> Result<Value> {
    ensure!(
        valid_folder(&key.folder) && key.uid > 0 && key.validity > 0,
        "invalid"
    );
    validate_key(key, session.select(&key.folder).context("network")?)?;
    let mode = if seen {
        "+FLAGS (\\Seen)"
    } else {
        "-FLAGS (\\Seen)"
    };
    let records = session
        .uid_store(key.uid.to_string(), mode)
        .context("network")?;
    let record = records
        .iter()
        .find(|item| item.uid == Some(key.uid))
        .context("changed")?;
    let actual = record.flags().contains(&Flag::Seen);
    ensure!(actual == seen, "flag_read_only");
    Ok(json!({"seen":actual}))
}

fn save_attachment(message: &Message<'_>, index: u32, path: &Path) -> Result<Value> {
    let part = message.attachment(index).context("changed")?;
    let directory = path.parent().context("invalid")?;
    let mut temporary = NamedTempFile::new_in(directory).context("attachment_save")?;
    temporary
        .write_all(part.contents())
        .context("attachment_save")?;
    temporary.as_file().sync_all().context("attachment_save")?;
    temporary
        .persist_noclobber(path)
        .context("attachment_save")?;
    Ok(json!({"saved":true}))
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

use crate::workspace::mailto::Recipients;

fn envelope(out: &mut impl Write, recipients: &Recipients<'_>) -> io::Result<()> {
    for recipient in recipients.envelope() {
        config(out, "mail-rcpt", recipient)?;
    }
    Ok(())
}

fn write_base64(out: &mut impl Write, bytes: &[u8]) -> Result<()> {
    let mut encoded = [0; 76];
    for line in bytes.chunks(57) {
        let len = STANDARD.encode_slice(line, &mut encoded)?;
        out.write_all(&encoded[..len])?;
        out.write_all(b"\r\n")?;
    }
    Ok(())
}

fn write_attachment(out: &mut impl Write, path: &Path, remaining: &mut usize) -> Result<()> {
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(path)
        .context("attachment_input")?;
    let metadata = file.metadata().context("attachment_input")?;
    ensure!(metadata.is_file(), "attachment_input");
    ensure!(metadata.len() <= *remaining as u64, "attachment_limit");
    let mut bytes = Zeroizing::new(Vec::new());
    file.take(*remaining as u64 + 1)
        .read_to_end(&mut bytes)
        .context("attachment_input")?;
    ensure!(bytes.len() <= *remaining, "attachment_limit");
    *remaining -= bytes.len();
    let name = path
        .file_name()
        .context("attachment_input")?
        .to_string_lossy();
    let mut fields = Vec::new();
    let mut field = String::new();
    for ch in name.chars() {
        if field.len() >= 48 {
            fields.push(std::mem::take(&mut field));
        }
        for byte in ch.encode_utf8(&mut [0; 4]).bytes() {
            field.push_str(&format!("%{byte:02X}"));
        }
    }
    fields.push(field);
    write!(
        out,
        "Content-Type: application/octet-stream\r\nContent-Transfer-Encoding: base64\r\nContent-Disposition: attachment"
    )?;
    for (index, field) in fields.iter().enumerate() {
        let charset = if index == 0 { "UTF-8''" } else { "" };
        write!(out, ";\r\n filename*{index}*={charset}{field}")?;
    }
    out.write_all(b"\r\n\r\n")?;
    write_base64(out, &bytes)
}

fn message(
    out: &mut impl Write,
    account: &Account,
    recipients: &Recipients<'_>,
    subject: &str,
    body: &str,
    reply_id: Option<&str>,
    attachments: &[OsString],
) -> Result<()> {
    ensure!(
        subject.len() <= 998
            && !subject.chars().any(char::is_control)
            && (!body.trim().is_empty() || !attachments.is_empty())
            && body.len() <= MAX_BODY
            && reply_id.is_none_or(email),
        "invalid"
    );
    let date = chrono::Utc::now().to_rfc2822();
    let id = uuid::Uuid::new_v4().simple();
    let domain = account.email.rsplit_once('@').context("invalid")?.1;
    write!(
        out,
        "Date: {date}\r\nMessage-ID: <{id}@{domain}>\r\nFrom: <{}>\r\n",
        account.email
    )?;
    // 密件副本只寫入 SMTP 信封，不加入 MIME 標頭。
    for (name, addresses) in [("To", &recipients.to), ("Cc", &recipients.cc)] {
        for (i, address) in addresses.iter().enumerate() {
            if i == 0 {
                write!(out, "{name}: ")?;
            } else {
                write!(out, ",\r\n ")?;
            }
            write!(out, "<{address}>")?;
        }
        if !addresses.is_empty() {
            out.write_all(b"\r\n")?;
        }
    }
    write!(out, "Subject: {}\r\nMIME-Version: 1.0\r\n", encoded_subject(subject))?;
    if let Some(parent) = reply_id {
        write!(out, "In-Reply-To: <{parent}>\r\nReferences: <{parent}>\r\n")?;
    }
    let boundary = format!("agenticos-{id}");
    if !attachments.is_empty() {
        write!(
            out,
            "Content-Type: multipart/mixed; boundary=\"{boundary}\"\r\n\r\n--{boundary}\r\n"
        )?;
    }
    out.write_all(
        b"Content-Type: text/plain; charset=UTF-8\r\nContent-Transfer-Encoding: base64\r\n\r\n",
    )?;
    let normalized = body
        .replace("\r\n", "\n")
        .replace('\r', "\n")
        .replace('\n', "\r\n");
    write_base64(out, normalized.as_bytes())?;
    if !attachments.is_empty() {
        let mut remaining = MAX_OUTGOING_BYTES;
        for path in attachments {
            write!(out, "\r\n--{boundary}\r\n")?;
            write_attachment(out, Path::new(path), &mut remaining)?;
        }
        write!(out, "\r\n--{boundary}--\r\n")?;
    }
    Ok(())
}

fn config(writer: &mut impl Write, key: &str, value: &str) -> io::Result<()> {
    let escaped = Zeroizing::new(value.replace('\\', "\\\\").replace('"', "\\\""));
    writeln!(writer, "{key} = \"{}\"", escaped.as_str())
}

fn send(
    account: &Account,
    recipients: &Recipients<'_>,
    subject: &str,
    body: &str,
    reply_id: Option<&str>,
    attachments: &[OsString],
) -> Result<Value> {
    ensure!(!recipients.to.is_empty(), "invalid");
    let mut file = NamedTempFile::new()?;
    {
        let mut output = io::BufWriter::new(file.as_file_mut());
        message(
            &mut output,
            account,
            recipients,
            subject,
            body,
            reply_id,
            attachments,
        )?;
        output.flush()?;
    }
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
        envelope(&mut pipe, recipients)?;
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

enum LocalFiles<'a> {
    None,
    Attach(&'a [OsString]),
    Save(&'a Path),
}

impl<'a> LocalFiles<'a> {
    fn parse(arguments: &'a [OsString], request: &Request) -> Result<Self> {
        match arguments {
            [flag, path]
                if flag == "--save-attachment"
                    && matches!(request, Request::SaveAttachment { .. }) =>
            {
                let path = Path::new(path);
                ensure!(path.is_absolute() && path.file_name().is_some(), "invalid");
                Ok(Self::Save(path))
            }
            [flag, paths @ ..] if flag == "--attach" && matches!(request, Request::Send { .. }) => {
                ensure!(
                    (1..=MAX_OUTGOING_ATTACHMENTS).contains(&paths.len())
                        && paths.iter().all(|path| Path::new(path).is_absolute()),
                    "invalid"
                );
                Ok(Self::Attach(paths))
            }
            [] if !matches!(request, Request::SaveAttachment { .. }) => Ok(Self::None),
            _ => bail!("invalid"),
        }
    }
}

fn dispatch(
    vault: &Vault,
    phrase: &[u8],
    request: Request,
    files: LocalFiles<'_>,
) -> Result<Value> {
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
        Request::Folders { id } => return folders(&mut connect(resolve(&id)?, MAX_RESPONSE)?),
        Request::Inbox {
            id,
            folder,
            query,
            before,
            validity,
        } => {
            return inbox(
                &mut connect(resolve(&id)?, MAX_RESPONSE)?,
                &folder,
                query.trim(),
                before,
                validity,
            );
        }
        Request::Read { id, message } => {
            return with_message(
                &mut connect(resolve(&id)?, MAX_MESSAGE + MAX_RESPONSE)?,
                &message,
                read_message,
            );
        }
        Request::SetSeen { id, message, seen } => {
            return set_seen(&mut connect(resolve(&id)?, MAX_RESPONSE)?, &message, seen);
        }
        Request::SaveAttachment { id, message, index } => {
            let LocalFiles::Save(path) = files else {
                bail!("invalid")
            };
            return with_message(
                &mut connect(resolve(&id)?, MAX_MESSAGE + MAX_RESPONSE)?,
                &message,
                |mail, _| save_attachment(mail, index, path),
            );
        }
        Request::Send {
            id,
            to,
            cc,
            bcc,
            subject,
            body,
            reply_id,
        } => {
            let attachments = match files {
                LocalFiles::Attach(paths) => paths,
                _ => &[],
            };
            return send(
                resolve(&id)?,
                &Recipients::parse(&to, &cc, &bcc).context("invalid")?,
                &subject,
                &body,
                reply_id.as_deref(),
                attachments,
            );
        }
    }
    if save {
        ensure!(!Path::new(LOCK_MARK).exists(), "locked");
        vault.save(&accounts, phrase)?;
    }
    Ok(inventory(&accounts))
}

pub fn run(arguments: &[OsString]) -> Result<()> {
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
        let request = serde_json::from_slice(&request).context("invalid")?;
        let files = LocalFiles::parse(arguments, &request)?;
        let vault = Vault::local_store("mail-accounts")?;
        dispatch(
            &vault,
            phrase.trim_end_matches('\n').as_bytes(),
            request,
            files,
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
                "search_charset",
                "flag_read_only",
                "message_limit",
                "attachment_input",
                "attachment_limit",
                "attachment_save",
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

#[cfg(test)]
mod tests {
    use super::*;
    use std::{cell::RefCell, io::Cursor, rc::Rc};

    struct ImapFixture {
        replies: Cursor<Vec<u8>>,
        commands: Rc<RefCell<Vec<u8>>>,
    }

    impl Read for ImapFixture {
        fn read(&mut self, output: &mut [u8]) -> io::Result<usize> {
            self.replies.read(output)
        }
    }

    impl Write for ImapFixture {
        fn write(&mut self, input: &[u8]) -> io::Result<usize> {
            self.commands.borrow_mut().write(input)
        }

        fn flush(&mut self) -> io::Result<()> {
            Ok(())
        }
    }

    fn fixture(replies: &str) -> (Session<ImapFixture>, Rc<RefCell<Vec<u8>>>) {
        let commands = Rc::new(RefCell::new(Vec::new()));
        let mut client = Client::new(ImapFixture {
            replies: Cursor::new(
                format!("* OK IMAP fixture\r\na1 OK login\r\n{replies}").into_bytes(),
            ),
            commands: commands.clone(),
        });
        client.read_greeting().unwrap();
        (
            client
                .login("test", "fixture")
                .map_err(|(error, _)| error)
                .unwrap(),
            commands,
        )
    }

    #[test]
    fn imap_mailboxes_search_and_seen_state_keep_folder_and_uid_validity() -> Result<()> {
        let header = "From: Tester <test@example.test>\r\nSubject: Found\r\n\r\n";
        let replies = format!(
            "* LIST (\\Noselect) \"/\" \"Parent\"\r\n* LIST (\\Sent) \"/\" \"Parent/&ZeVnLIqe-\"\r\na2 OK listed\r\n\
             * 1 EXISTS\r\n* OK [UIDVALIDITY 42]\r\na3 OK [READ-ONLY] selected\r\n\
             * CAPABILITY IMAP4rev1 LITERAL+\r\na4 OK capabilities\r\n* SEARCH 7\r\na5 OK matched\r\n\
             * 1 FETCH (UID 7 FLAGS () BODY[HEADER] {{{}}}\r\n{header})\r\na6 OK fetched\r\n\
             * 1 EXISTS\r\n* OK [UIDVALIDITY 42]\r\na7 OK [READ-WRITE] selected\r\n\
             * 1 FETCH (UID 7 FLAGS (\\Seen))\r\na8 OK updated\r\n\
             * 1 EXISTS\r\n* OK [UIDVALIDITY 43]\r\na9 OK selected\r\n",
            header.len()
        );
        let (mut session, commands) = fixture(&replies);
        let listed = folders(&mut session)?;
        assert_eq!(
            listed["folders"],
            json!([
                {"id":"INBOX","name":"INBOX","kind":"inbox"},
                {"id":"Parent/&ZeVnLIqe-","name":"Parent/日本語","kind":"sent"}
            ])
        );
        let mut key = MessageKey {
            folder: "Parent/&ZeVnLIqe-".into(),
            uid: 7,
            validity: 42,
        };
        let page = inbox(&mut session, &key.folder, "搜尋", Some(8), Some(42))?;
        assert_eq!(page["messages"][0]["subject"], "Found");
        assert_eq!(page["messages"][0]["seen"], false);
        assert_eq!(set_seen(&mut session, &key, true)?["seen"], true);
        key.validity = 41;
        assert_eq!(
            set_seen(&mut session, &key, false).unwrap_err().to_string(),
            "changed"
        );
        let recorded = String::from_utf8(commands.borrow().clone())?;
        assert!(recorded.contains("EXAMINE \"Parent/&ZeVnLIqe-\"\r\n"));
        assert!(recorded.contains("UID SEARCH CHARSET UTF-8 UID 1:7 TEXT {6+}\r\n搜尋\r\n"));
        assert_eq!(recorded.matches("UID STORE").count(), 1);
        assert!(search_criteria("text\r\n", None, false).is_err());
        assert_eq!(
            search_criteria("a\\\"b", None, false)?,
            "ALL TEXT \"a\\\\\\\"b\""
        );
        Ok(())
    }

    #[test]
    fn mail_mime_roundtrip_preserves_attachment_name_bytes_and_recipients() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let name = "照片和長檔名安全傳輸測試✨2026.txt";
        let file = dir.path().join(name);
        std::fs::write(&file, [0u8, 255, 127, 13, 10])?;
        let account = NewAccount {
            provider: Provider::Gmail,
            email: "tester@example.test".into(),
            imap: String::new(),
            smtp: String::new(),
            imap_port: 993,
            smtp_port: 587,
            secret: "fixture".into(),
        }
        .validate()?;
        let to = Recipients::parse("first@example.test, second@example.test",
            "copy@example.test", "hidden@example.test").context("invalid")?;
        let mut config_bytes = Vec::new();
        envelope(&mut config_bytes, &to)?;
        let config = String::from_utf8(config_bytes)?;
        assert_eq!(config.lines().count(), 4);
        for address in to.envelope() {
            assert!(config.contains(&format!("mail-rcpt = \"{address}\"")));
        }
        let mut bytes = Vec::new();
        message(
            &mut bytes,
            &account,
            &to,
            "郵件測試",
            "<img>純文字",
            Some("parent@example.test"),
            &[file.into_os_string()],
        )?;
        let parser = MessageParser::default();
        let parsed = parser.parse(&bytes).context("MIME 解析失敗")?;
        assert!(String::from_utf8_lossy(&bytes).contains("\r\nCc: <copy@example.test>\r\n"));
        assert!(!String::from_utf8_lossy(&bytes).contains("hidden@example.test"));
        assert!(parsed.bcc().is_none());
        assert_eq!(
            parsed
                .to()
                .and_then(|addresses| addresses.as_list())
                .unwrap()
                .len(),
            2
        );
        assert_eq!(
            parsed.attachment(0).and_then(MimeHeaders::attachment_name),
            Some(name)
        );
        assert_eq!(
            parsed.attachment(0).unwrap().contents(),
            &[0u8, 255, 127, 13, 10]
        );
        assert!(
            bytes
                .windows(b"In-Reply-To: <parent@example.test>".len())
                .any(|line| line == b"In-Reply-To: <parent@example.test>")
        );
        let mail = read_message(&parsed, false)?;
        assert_eq!(mail["subject"], "郵件測試");
        assert!(mail["body"].as_str().unwrap().contains("<img>純文字"));
        assert_eq!(mail["attachments"][0]["name"], name);
        let raw = std::str::from_utf8(&bytes)?;
        let (mut session, commands) = fixture(&format!(
            "* 1 EXISTS\r\n* OK [UIDVALIDITY 7]\r\na2 OK selected\r\n\
             * 1 FETCH (UID 5 FLAGS () BODY[]<0> {{{}}}\r\n{raw})\r\na3 OK fetched\r\n",
            bytes.len()
        ));
        let key = MessageKey {
            folder: "INBOX".into(),
            uid: 5,
            validity: 7,
        };
        assert_eq!(
            with_message(&mut session, &key, read_message)?["subject"],
            "郵件測試"
        );
        assert!(String::from_utf8_lossy(&commands.borrow()).contains("BODY.PEEK[]<0."));
        let saved = dir.path().join("saved");
        assert_eq!(save_attachment(&parsed, 0, &saved)?["saved"], true);
        assert_eq!(std::fs::read(&saved)?, &[0u8, 255, 127, 13, 10]);
        assert_eq!(
            save_attachment(&parsed, 0, &saved).unwrap_err().to_string(),
            "attachment_save"
        );
        Ok(())
    }
}
