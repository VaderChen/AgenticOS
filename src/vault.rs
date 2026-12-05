//! 本機憑證金庫。Agent 通道只傳送項目名稱與驗證結果。
mod gui;
mod mail;
mod transport;
pub use mail::run as mail_ui;

use anyhow::{Context, Result, bail, ensure};
use argon2::{Algorithm, Argon2, Block, Params, Version};
use ring::{
    aead::{AES_256_GCM, Aad, LessSafeKey, Nonce, UnboundKey},
    rand::{SecureRandom, SystemRandom},
};
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::{
    collections::BTreeMap,
    env,
    fs::{self, DirBuilder, File, OpenOptions},
    io::{self, BufRead, BufReader, Read, Write},
    net::{IpAddr, Shutdown},
    os::{
        fd::AsRawFd,
        linux::net::SocketAddrExt,
        unix::{
            fs::{DirBuilderExt, MetadataExt, OpenOptionsExt},
            net::{SocketAddr, UnixListener, UnixStream},
        },
    },
    path::{Path, PathBuf},
    time::{Duration, Instant},
};
use tempfile::NamedTempFile;
use zeroize::{Zeroize, Zeroizing};

const MAGIC: &[u8; 8] = b"AOSVLT1\0";
const MAX_STORE: u64 = 1024 * 1024;
const MAX_SECRET: usize = 16 * 1024;
const LEASE: Duration = Duration::from_secs(300);
const BROKER_IO: Duration = Duration::from_secs(13);
const LOCK_MARK: &str = "/etc/agenticos/screen-locked";
pub(crate) const REQUEST_FRAME: u8 = 0x1b;

#[derive(Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
enum Auth {
    None,
    Password {
        value: String,
    },
    Bearer {
        value: String,
    },
    Key {
        private_key: String,
        passphrase: String,
    },
}

impl Drop for Auth {
    fn drop(&mut self) {
        match self {
            Self::Password { value } | Self::Bearer { value } => value.zeroize(),
            Self::Key {
                private_key,
                passphrase,
            } => {
                private_key.zeroize();
                passphrase.zeroize();
            }
            Self::None => {}
        }
    }
}

#[derive(Serialize, Deserialize)]
#[serde(tag = "kind", rename_all = "snake_case")]
enum Entry {
    Https {
        url: String,
        username: String,
        auth: Auth,
    },
    Ip {
        address: IpAddr,
    },
    Ssh {
        remote: Remote,
        auth: Auth,
    },
    Sftp {
        remote: Remote,
        auth: Auth,
    },
}

#[derive(Serialize, Deserialize)]
struct Remote {
    host: String,
    port: u16,
    username: String,
    host_key: String,
}

type Entries = BTreeMap<String, Entry>;

impl Entry {
    fn kind(&self) -> &'static str {
        match self {
            Self::Https { .. } => "https",
            Self::Ip { .. } => "ip",
            Self::Ssh { .. } => "ssh",
            Self::Sftp { .. } => "sftp",
        }
    }

    fn print_target(&self) {
        match self {
            Self::Https { url, .. } => println!("{url}"),
            Self::Ip { address } => println!("{address}"),
            Self::Ssh { remote, .. } | Self::Sftp { remote, .. } => {
                println!("{} · {}:{}", self.kind(), remote.host, remote.port);
            }
        }
    }
}

fn valid_name(name: &str) -> bool {
    (1..=48).contains(&name.len())
        && name.as_bytes()[0].is_ascii_alphanumeric()
        && name
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || matches!(b, b'-' | b'_'))
}

struct Draft<'a> {
    alias: &'a str,
    kind: &'a str,
    endpoint: &'a str,
    port: &'a str,
}

impl<'a> Draft<'a> {
    fn validate(alias: &'a str, kind: &'a str, endpoint: &'a str, port: &'a str) -> Result<Self> {
        ensure!(
            valid_name(alias) && endpoint.len() <= 2048 && !endpoint.chars().any(char::is_control),
            "憑證請求的項目名稱或目的地無效"
        );
        match kind {
            "https" => {
                let url = transport::https_url(endpoint)?;
                ensure!(
                    port.is_empty() && url.query().is_none(),
                    "HTTPS 請求需使用不含查詢參數的網址"
                );
            }
            "ip" => {
                ensure!(
                    port.is_empty() && endpoint.parse::<IpAddr>().is_ok(),
                    "IP 位址無效"
                );
            }
            "ssh" | "sftp" => {
                ensure!(transport::host_ok(endpoint), "主機名稱或 IP 位址無效");
                port_number(port)?;
            }
            _ => bail!("憑證金庫類型無效"),
        }
        Ok(Self {
            alias,
            kind,
            endpoint,
            port,
        })
    }

    fn matches(&self, entry: &Entry) -> bool {
        if self.kind != entry.kind() {
            return false;
        }
        match entry {
            Entry::Https { url, .. } => {
                transport::https_url(url).ok() == transport::https_url(self.endpoint).ok()
            }
            Entry::Ip { address } => self.endpoint.parse::<IpAddr>().ok() == Some(*address),
            Entry::Ssh { remote, .. } | Entry::Sftp { remote, .. } => {
                remote.host.eq_ignore_ascii_case(self.endpoint)
                    && port_number(self.port).ok() == Some(remote.port)
            }
        }
    }
}

fn port_number(raw: &str) -> Result<u16> {
    ensure!(
        raw.len() <= 5 && raw.bytes().all(|byte| byte.is_ascii_digit()),
        "SSH 或 SFTP 連接埠無效"
    );
    let port = if raw.is_empty() {
        22
    } else {
        raw.parse::<u16>()?
    };
    ensure!(port != 0, "SSH 或 SFTP 連接埠無效");
    Ok(port)
}

pub(crate) fn request(alias: &str, kind: &str, endpoint: &str, port: &str) -> Result<String> {
    Draft::validate(alias, kind, endpoint, port)?;
    ensure!(!Path::new(LOCK_MARK).exists(), "請先解鎖桌面再開啟憑證金庫");
    Ok([alias, kind, endpoint, port].join("\t"))
}

fn key(passphrase: &[u8], salt: &[u8]) -> Result<LessSafeKey> {
    let params =
        Params::new(64 * 1024, 3, 4, Some(32)).map_err(|_| anyhow::anyhow!("金庫加密設定無效"))?;
    let mut blocks = Zeroizing::new(vec![Block::default(); params.block_count()]);
    let mut bytes = Zeroizing::new([0; 32]);
    Argon2::new(Algorithm::Argon2id, Version::V0x13, params)
        .hash_password_into_with_memory(passphrase, salt, bytes.as_mut(), blocks.as_mut_slice())
        .map_err(|_| anyhow::anyhow!("無法產生金庫鑰匙"))?;
    Ok(LessSafeKey::new(
        UnboundKey::new(&AES_256_GCM, bytes.as_ref())
            .map_err(|_| anyhow::anyhow!("金庫鑰匙無效"))?,
    ))
}

fn seal(entries: &impl Serialize, passphrase: &[u8]) -> Result<Vec<u8>> {
    let mut salt = [0; 16];
    let mut nonce = [0; 12];
    let random = SystemRandom::new();
    random
        .fill(&mut salt)
        .and_then(|_| random.fill(&mut nonce))
        .map_err(|_| anyhow::anyhow!("系統亂數來源無法使用"))?;
    let header = [MAGIC.as_slice(), &salt, &nonce].concat();
    let mut data = Zeroizing::new(serde_json::to_vec(entries)?);
    ensure!(data.len() as u64 + 52 <= MAX_STORE, "金庫容量已滿");
    let tag = key(passphrase, &salt)?
        .seal_in_place_separate_tag(
            Nonce::assume_unique_for_key(nonce),
            Aad::from(&header),
            &mut data,
        )
        .map_err(|_| anyhow::anyhow!("金庫加密失敗"))?;
    Ok([header.as_slice(), data.as_slice(), tag.as_ref()].concat())
}

fn unseal<T: serde::de::DeserializeOwned>(input: &[u8], passphrase: &[u8]) -> Result<T> {
    ensure!(
        (52..=MAX_STORE as usize).contains(&input.len()) && input.starts_with(MAGIC),
        "金庫格式無效"
    );
    let (header, encrypted) = input.split_at(36);
    let mut data = Zeroizing::new(encrypted.to_vec());
    let plaintext = key(passphrase, &header[8..24])?
        .open_in_place(
            Nonce::assume_unique_for_key(header[24..36].try_into()?),
            Aad::from(header),
            &mut data,
        )
        .map_err(|_| anyhow::anyhow!("金庫密語不正確或檔案已改動"))?;
    serde_json::from_slice(plaintext).map_err(|_| anyhow::anyhow!("金庫內容無效"))
}

struct Vault {
    dir: PathBuf,
    owner: u32,
}

impl Vault {
    fn local() -> Result<Self> {
        Self::local_store("vault")
    }

    fn local_store(name: &str) -> Result<Self> {
        let owner = unsafe { libc::geteuid() };
        ensure!(owner != 0, "請以桌面的一般 Linux 帳號開啟憑證金庫");
        let home = PathBuf::from(env::var_os("HOME").context("找不到本機家目錄")?);
        let dir = home.join(".local/share/agenticos").join(name);
        DirBuilder::new().recursive(true).mode(0o700).create(&dir)?;
        let metadata = fs::symlink_metadata(&dir)?;
        ensure!(
            metadata.is_dir() && metadata.uid() == owner && metadata.mode() & 0o077 == 0,
            "金庫目錄權限無效"
        );
        Ok(Self { dir, owner })
    }

    fn open(&self, passphrase: &[u8]) -> Result<(Entries, Option<(u64, u64)>)> {
        self.open_records(passphrase)
    }

    fn open_records<T: serde::de::DeserializeOwned + Default>(
        &self, passphrase: &[u8],
    ) -> Result<(T, Option<(u64, u64)>)> {
        let file = match OpenOptions::new()
            .read(true)
            .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
            .open(self.dir.join("vault.aos"))
        {
            Ok(file) => file,
            Err(e) if e.kind() == io::ErrorKind::NotFound => return Ok((T::default(), None)),
            Err(e) => return Err(e.into()),
        };
        let metadata = file.metadata()?;
        ensure!(
            metadata.is_file() && metadata.uid() == self.owner && metadata.mode() & 0o077 == 0,
            "金庫檔案權限無效"
        );
        let mut encrypted = Vec::new();
        file.take(MAX_STORE + 1).read_to_end(&mut encrypted)?;
        Ok((
            unseal(&encrypted, passphrase)?,
            Some((metadata.dev(), metadata.ino())),
        ))
    }

    fn lock(&self) -> Result<File> {
        let file = OpenOptions::new()
            .create(true)
            .truncate(false)
            .write(true)
            .mode(0o600)
            .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
            .open(self.dir.join("write.lock"))?;
        let metadata = file.metadata()?;
        ensure!(
            metadata.is_file() && metadata.uid() == self.owner && metadata.mode() & 0o077 == 0,
            "金庫鎖定檔案權限無效"
        );
        ensure!(
            unsafe { libc::flock(file.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) } == 0,
            "另一個金庫操作正在儲存"
        );
        Ok(file)
    }

    fn save(&self, entries: &impl Serialize, passphrase: &[u8]) -> Result<()> {
        let mut file = NamedTempFile::new_in(&self.dir)?;
        file.write_all(&seal(entries, passphrase)?)?;
        file.as_file().sync_all()?;
        file.persist(self.dir.join("vault.aos"))?;
        File::open(&self.dir)?.sync_all()?;
        Ok(())
    }

    fn still_current(&self, version: (u64, u64)) -> bool {
        fs::symlink_metadata(self.dir.join("vault.aos")).is_ok_and(|meta| {
            meta.is_file() && meta.uid() == self.owner && (meta.dev(), meta.ino()) == version
        })
    }
}

struct Tty(File);
struct Echo<'a>(&'a File, libc::termios);
impl Drop for Echo<'_> {
    fn drop(&mut self) {
        unsafe { libc::tcsetattr(self.0.as_raw_fd(), libc::TCSANOW, &self.1) };
    }
}

impl Tty {
    fn read(&mut self, label: &str, private: bool) -> Result<Zeroizing<String>> {
        self.0.write_all(label.as_bytes())?;
        let echo = if private {
            let mut state = std::mem::MaybeUninit::uninit();
            ensure!(
                unsafe { libc::tcgetattr(self.0.as_raw_fd(), state.as_mut_ptr()) } == 0,
                "無法關閉金庫輸入回顯"
            );
            let state = unsafe { state.assume_init() };
            let mut hidden = state;
            hidden.c_lflag &= !(libc::ECHO | libc::ECHONL);
            ensure!(
                unsafe { libc::tcsetattr(self.0.as_raw_fd(), libc::TCSANOW, &hidden) } == 0,
                "無法關閉金庫輸入回顯"
            );
            Some(Echo(&self.0, state))
        } else {
            None
        };
        let mut bytes = Zeroizing::new(Vec::new());
        let count = BufReader::new((&self.0).take((MAX_SECRET + 2) as u64))
            .read_until(b'\n', &mut bytes)?;
        drop(echo);
        if private {
            self.0.write_all(b"\n")?;
        }
        ensure!(
            count > 0 && bytes.last() == Some(&b'\n'),
            "金庫輸入中斷或過長"
        );
        let value = std::str::from_utf8(&bytes)?.trim_end_matches(['\n', '\r']);
        ensure!(!value.chars().any(char::is_control), "金庫欄位含無效字元");
        Ok(Zeroizing::new(value.to_owned()))
    }

    fn prompt(&mut self, label: &str) -> Result<String> {
        self.read(label, false).map(|text| text.trim().to_owned())
    }

    fn passphrase(&mut self, creating: bool) -> Result<Zeroizing<String>> {
        let passphrase = self.read("金庫密語（不顯示） ", true)?;
        ensure!(!passphrase.is_empty(), "金庫密語不可空白");
        if creating {
            ensure!(
                passphrase.chars().count() >= 12,
                "新金庫密語至少須有 12 個字元"
            );
            let repeated = self.read("再輸入一次密語 ", true)?;
            ensure!(*repeated == *passphrase, "兩次金庫密語不同");
        }
        Ok(passphrase)
    }
}

trait Form {
    fn field(&mut self, id: &str, label: &str, private: bool) -> Result<Zeroizing<String>>;

    fn setting(&mut self, id: &str, label: &str) -> Result<String> {
        self.field(id, label, false).map(|value| value.trim().to_owned())
    }

    fn secret(&mut self, id: &str, label: &str) -> Result<String> {
        let mut value = self.field(id, label, true)?;
        ensure!(id == "key_phrase" || !value.is_empty(), "憑證不可空白");
        Ok(std::mem::take(&mut *value))
    }
}

impl Form for Tty {
    fn field(&mut self, _: &str, label: &str, private: bool) -> Result<Zeroizing<String>> {
        self.read(label, private)
    }
}

fn provision(form: &mut impl Form, draft: Option<&Draft>) -> Result<Entry> {
    let kind = if let Some(draft) = draft {
        draft.kind.to_owned()
    } else {
        form.setting("kind", "類型 https / ip / ssh / sftp > ")?
    };
    match kind.as_str() {
        "ip" => Ok(Entry::Ip {
            address: if let Some(draft) = draft {
                draft.endpoint.parse()?
            } else {
                form.setting("ip", "IP 位址 > ")?.parse()?
            },
        }),
        "https" => {
            let url = if let Some(draft) = draft {
                draft.endpoint.to_owned()
            } else {
                form.setting("url", "完整 HTTPS 網址 > ")?
            };
            transport::https_url(&url)?;
            let (username, auth) = match form.setting("https_auth", "驗證 none / basic / bearer > ")?.as_str() {
                "none" => (String::new(), Auth::None),
                "basic" => {
                    let username = form.secret("username", "帳號（不顯示） ")?;
                    ensure!(
                        !username.is_empty() && !username.contains(':'),
                        "HTTP 帳號無效"
                    );
                    (
                        username,
                        Auth::Password {
                            value: form.secret("password", "密碼（不顯示） ")?,
                        },
                    )
                }
                "bearer" => {
                    let value = Zeroizing::new(form.secret("token", "API 金鑰或權杖（不顯示） ")?);
                    ensure!(value.bytes().all(|b| b.is_ascii_graphic()), "權杖格式無效");
                    (
                        String::new(),
                        Auth::Bearer {
                            value: value.to_string(),
                        },
                    )
                }
                _ => bail!("HTTPS 驗證類型無效"),
            };
            Ok(Entry::Https {
                url,
                username,
                auth,
            })
        }
        "ssh" | "sftp" => {
            let (host, port) = if let Some(draft) = draft {
                (draft.endpoint.to_owned(), port_number(draft.port)?)
            } else {
                (
                    form.setting("host", "主機名稱或 IP 位址 > ")?,
                    port_number(&form.setting("port", "連接埠，留空用 22 > ")?)?,
                )
            };
            let username = form.secret("username", "帳號（不顯示） ")?;
            let host_key = form.setting("host_key", "已核對的主機公鑰（類型與 Base64） > ")?;
            let remote = Remote {
                host,
                port,
                username,
                host_key,
            };
            transport::validate_remote(&remote)?;
            let auth = match form.setting("ssh_auth", "驗證 password / key > ")?.as_str() {
                "password" => Auth::Password {
                    value: form.secret("password", "密碼（不顯示） ")?,
                },
                "key" => {
                    let path = form.setting("key_file", "本機私鑰檔案的完整路徑 > ")?;
                    let file = OpenOptions::new()
                        .read(true)
                        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
                        .open(&path)?;
                    ensure!(file.metadata()?.is_file(), "私鑰必須為本機一般檔案");
                    let mut private_key = Zeroizing::new(String::new());
                    file.take((MAX_SECRET + 1) as u64)
                        .read_to_string(&mut private_key)?;
                    ensure!(
                        (1..=MAX_SECRET).contains(&private_key.len())
                            && private_key.starts_with("-----BEGIN ")
                            && !private_key.contains('\0'),
                        "私鑰格式無效或檔案過大"
                    );
                    let passphrase = form.secret("key_phrase", "私鑰密語（無密語可留空） ")?;
                    Auth::Key {
                        private_key: std::mem::take(&mut *private_key),
                        passphrase,
                    }
                }
                _ => bail!("SSH 或 SFTP 驗證類型無效"),
            };
            Ok(if kind == "ssh" {
                Entry::Ssh { remote, auth }
            } else {
                Entry::Sftp { remote, auth }
            })
        }
        _ => bail!("金庫項目類型無效"),
    }
}

#[derive(Serialize, Deserialize)]
#[serde(tag = "op", rename_all = "snake_case", deny_unknown_fields)]
enum Request {
    List,
    Check { alias: String },
}

fn address(owner: u32) -> io::Result<SocketAddr> {
    SocketAddr::from_abstract_name(format!("agenticos-vault-v1-{owner}").as_bytes())
}

fn peer(stream: &UnixStream) -> io::Result<u32> {
    let mut cred: libc::ucred = unsafe { std::mem::zeroed() };
    let mut size = std::mem::size_of::<libc::ucred>() as libc::socklen_t;
    let result = unsafe {
        libc::getsockopt(
            stream.as_raw_fd(),
            libc::SOL_SOCKET,
            libc::SO_PEERCRED,
            (&mut cred as *mut libc::ucred).cast(),
            &mut size,
        )
    };
    if result == 0 {
        Ok(cred.uid)
    } else {
        Err(io::Error::last_os_error())
    }
}

fn response(alias: &str, entry: &Entry, request: Request, deadline: Instant) -> Value {
    match request {
        Request::List => json!({"entries":[{"alias":alias,"kind":entry.kind()}]}),
        Request::Check { alias: requested } if requested == alias => {
            let result = transport::check(entry, deadline)
                .unwrap_or_else(|_| json!({"status":"connection_failed"}));
            json!({"alias":alias,"kind":entry.kind(),"result":result})
        }
        Request::Check { .. } => json!({"error":"vault_entry_not_authorized"}),
    }
}

fn serve(vault: &Vault, version: (u64, u64), alias: &str, entry: &Entry) -> Result<()> {
    serve_with_notice(vault, version, alias, entry, || {
        println!("已授權 {alias}，五分鐘後自動鎖定。按 Ctrl+C 可立即結束。");
        Ok(())
    })?;
    println!("憑證金庫已鎖定。");
    Ok(())
}

fn serve_with_notice(vault: &Vault, version: (u64, u64), alias: &str, entry: &Entry,
    on_ready: impl FnOnce() -> Result<()>) -> Result<()> {
    let listener = UnixListener::bind_addr(&address(vault.owner)?).context("憑證金庫已開啟")?;
    let deadline = Instant::now() + LEASE;
    on_ready()?;
    let mut watch = libc::pollfd {
        fd: listener.as_raw_fd(),
        events: libc::POLLIN,
        revents: 0,
    };
    while vault.still_current(version) && !Path::new(LOCK_MARK).exists() {
        let remaining = deadline.saturating_duration_since(Instant::now());
        if remaining.is_zero() {
            break;
        }
        let timeout = remaining
            .as_nanos()
            .div_ceil(1_000_000)
            .clamp(1, i32::MAX as u128) as i32;
        let ready = unsafe { libc::poll(&mut watch, 1, timeout) };
        if ready < 0 {
            if io::Error::last_os_error().kind() == io::ErrorKind::Interrupted {
                continue;
            }
            return Err(io::Error::last_os_error().into());
        }
        if ready == 0 {
            break;
        }
        let (mut stream, _) = listener.accept()?;
        let authorized = peer(&stream).is_ok_and(|uid| uid == 0);
        if !authorized || Instant::now() >= deadline || !vault.still_current(version) {
            continue;
        }
        stream.set_read_timeout(Some(Duration::from_secs(1)))?;
        stream.set_write_timeout(Some(Duration::from_secs(1)))?;
        let mut bytes = Vec::new();
        let Ok(_) = (&stream).take(1025).read_to_end(&mut bytes) else {
            continue;
        };
        if bytes.len() <= 1024
            && let Ok(request) = serde_json::from_slice(&bytes)
            && Instant::now() < deadline
            && vault.still_current(version)
            && !Path::new(LOCK_MARK).exists()
        {
            let payload = response(alias, entry, request, deadline);
            let _ = serde_json::to_writer(&mut stream, &payload);
        }
    }
    Ok(())
}

fn desktop_owner() -> Option<u32> {
    if unsafe { libc::geteuid() } != 0 {
        return None;
    }
    let mut result = std::ptr::null_mut();
    let mut record = std::mem::MaybeUninit::<libc::passwd>::uninit();
    let mut buffer = [0u8; 8192];
    let rc = unsafe {
        libc::getpwnam_r(
            c"agenticos".as_ptr(),
            record.as_mut_ptr(),
            buffer.as_mut_ptr().cast(),
            buffer.len(),
            &mut result,
        )
    };
    if rc == 0 && !result.is_null() {
        return Some(unsafe { (*result).pw_uid }).filter(|uid| *uid != 0);
    }
    None
}

pub(crate) fn agent_enabled() -> bool {
    desktop_owner().is_some()
}

pub(crate) fn call(alias: Option<&str>) -> Result<Value> {
    let owner = desktop_owner().context("憑證金庫不在目前的桌面帳號")?;
    let request = match alias {
        Some(alias) => {
            ensure!(valid_name(alias), "憑證金庫項目名稱無效");
            Request::Check {
                alias: alias.to_owned(),
            }
        }
        None => Request::List,
    };
    let mut stream = UnixStream::connect_addr(&address(owner)?)
        .context("憑證金庫已鎖定。請在桌面開啟並授權該項目")?;
    ensure!(peer(&stream)? == owner, "無法確認本機憑證金庫");
    stream.set_write_timeout(Some(Duration::from_secs(1)))?;
    stream.set_read_timeout(Some(BROKER_IO))?;
    serde_json::to_writer(&mut stream, &request)?;
    stream.shutdown(Shutdown::Write)?;
    let mut bytes = Vec::new();
    stream.take(4097).read_to_end(&mut bytes)?;
    ensure!(bytes.len() <= 4096, "憑證金庫回覆超過上限");
    serde_json::from_slice(&bytes).context("憑證金庫未完成請求")
}

fn process_draft(tty: &mut Tty, vault: &Vault, draft: Draft) -> Result<()> {
    println!("Agent 請求憑證");
    println!("{} · {} · {}", draft.alias, draft.kind, draft.endpoint);
    if matches!(draft.kind, "ssh" | "sftp") {
        println!("連接埠 {}", port_number(draft.port)?);
    }
    if tty.prompt("核對目的地後輸入 yes 繼續 > ")? != "yes" {
        return Ok(());
    }
    let lock = vault.lock()?;
    let exists = vault.dir.join("vault.aos").exists();
    let phrase = tty.passphrase(!exists)?;
    let (mut entries, mut version) = vault.open(phrase.as_bytes())?;
    if let Some(entry) = entries.get(draft.alias) {
        ensure!(
            draft.matches(entry),
            "同名項目的目的地不同，請在金庫使用其他名稱"
        );
    } else {
        let entry = provision(tty, Some(&draft))?;
        entries.insert(draft.alias.to_owned(), entry);
        vault.save(&entries, phrase.as_bytes())?;
        let metadata = fs::symlink_metadata(vault.dir.join("vault.aos"))?;
        version = Some((metadata.dev(), metadata.ino()));
        println!("已儲存憑證。");
    }
    let entry = entries.remove(draft.alias).context("找不到該金庫項目")?;
    drop(entries);
    drop(phrase);
    drop(lock);
    if matches!(entry, Entry::Ip { .. }) {
        return Ok(());
    }
    if tty.prompt("輸入 yes，允許 Agent 使用此項目驗證連線五分鐘 > ")? != "yes" {
        return Ok(());
    }
    serve(
        vault,
        version.context("找不到已儲存的金庫")?,
        draft.alias,
        &entry,
    )
}

fn protect_memory() -> Result<()> {
    // 兼容舊核心。兩個機制都由 Linux 提供，保管程序一律關閉 core dump。
    let limit = libc::rlimit {
        rlim_cur: 0,
        rlim_max: 0,
    };
    ensure!(
        unsafe { libc::setrlimit(libc::RLIMIT_CORE, &limit) } == 0,
        "無法保護金庫記憶體"
    );
    ensure!(
        unsafe { libc::prctl(libc::PR_SET_DUMPABLE, 0, 0, 0, 0) } == 0,
        "無法保護金庫記憶體"
    );
    Ok(())
}

pub fn run_gui() -> Result<()> {
    protect_memory()?;
    gui::run(&Vault::local()?)
}

pub fn run(args: Vec<String>) -> Result<()> {
    let vault = Vault::local()?;
    protect_memory()?;
    let mut tty = Tty(OpenOptions::new()
        .read(true)
        .write(true)
        .open("/dev/tty")
        .context("請從本機互動式終端機開啟憑證金庫")?);
    println!("憑證金庫");
    match args.as_slice() {
        [] => {}
        [payload] => {
            let fields: Vec<_> = payload.split('\t').collect();
            let [alias, kind, endpoint, port] = fields.as_slice() else {
                bail!("憑證請求格式無效");
            };
            return process_draft(
                &mut tty,
                &vault,
                Draft::validate(alias, kind, endpoint, port)?,
            );
        }
        _ => bail!("憑證金庫使用本機互動式輸入"),
    }
    loop {
        let action =
            tty.prompt("\n1 列表  2 新增或更新  3 刪除  4 授權 Agent  5 查看連線資料  0 離開 > ")?;
        if action == "0" {
            return Ok(());
        }
        let result = (|| -> Result<()> {
            ensure!(
                matches!(action.as_str(), "1" | "2" | "3" | "4" | "5"),
                "請選取畫面上的功能"
            );
            let _lock = matches!(action.as_str(), "2" | "3")
                .then(|| vault.lock())
                .transpose()?;
            let exists = vault.dir.join("vault.aos").exists();
            ensure!(exists || action == "2", "請先新增一個金庫項目");
            let passphrase = tty.passphrase(!exists)?;
            let (mut entries, version) = vault.open(passphrase.as_bytes())?;
            if action == "1" {
                for (name, entry) in entries {
                    println!("{name}\t{}", entry.kind());
                }
                return Ok(());
            }
            let alias = tty.prompt("項目名稱（英文、數字、底線或連字號） > ")?;
            ensure!(valid_name(&alias), "金庫項目名稱無效");
            match action.as_str() {
                "2" => {
                    if entries.contains_key(&alias) {
                        ensure!(
                            tty.prompt("項目已存在，輸入 yes 覆蓋 > ")? == "yes",
                            "已取消更新"
                        );
                    }
                    entries.insert(alias, provision(&mut tty, None)?);
                    vault.save(&entries, passphrase.as_bytes())?;
                    println!("已儲存憑證。");
                }
                "3" => {
                    ensure!(entries.contains_key(&alias), "找不到該金庫項目");
                    ensure!(tty.prompt("輸入 yes 刪除項目 > ")? == "yes", "已取消刪除");
                    entries.remove(&alias);
                    vault.save(&entries, passphrase.as_bytes())?;
                    println!("已刪除項目。");
                }
                "4" => {
                    let entry = entries.remove(&alias).context("找不到該金庫項目")?;
                    if matches!(entry, Entry::Ip { .. }) {
                        bail!("IP 項目只用於本機紀錄");
                    }
                    entry.print_target();
                    ensure!(
                        tty.prompt("輸入 yes，授權 Agent 驗證此連線五分鐘 > ")? == "yes",
                        "已取消授權"
                    );
                    let until = version.context("找不到已儲存的金庫")?;
                    drop(entries);
                    drop(passphrase);
                    serve(&vault, until, &alias, &entry)?;
                }
                "5" => entries
                    .get(&alias)
                    .context("找不到該金庫項目")?
                    .print_target(),
                _ => unreachable!(),
            }
            Ok(())
        })();
        if let Err(error) = result {
            eprintln!("{error}");
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn drafts_are_public_metadata_for_a_single_destination() -> Result<()> {
        for (kind, endpoint, port) in [
            ("https", "https://user:secret@example.test", ""),
            ("https", "https://example.test/?token=secret", ""),
            ("https", "http://example.test/", ""),
            ("ssh", "-oProxyCommand=other", "22"),
            ("sftp", "127.0.0.1\nextra", "22"),
            ("ssh", "127.0.0.1", "0000000000000022"),
            ("ip", "not-an-ip", ""),
        ] {
            assert!(
                Draft::validate("camera", kind, endpoint, port).is_err(),
                "{kind}"
            );
        }
        let draft = Draft::validate("camera", "https", "https://example.test/status", "")?;
        let known = Entry::Https {
            url: "https://example.test/status".into(),
            username: "local-account".into(),
            auth: Auth::Password {
                value: "test-credential".into(),
            },
        };
        assert!(draft.matches(&known));
        assert!(!Draft::validate("camera", "https", "https://other.test/", "")?.matches(&known));
        assert_eq!(
            response("camera", &known, Request::List, Instant::now()),
            json!({"entries":[{"alias":"camera","kind":"https"}]})
        );
        assert_eq!(
            response(
                "camera",
                &known,
                Request::Check {
                    alias: "other".into()
                },
                Instant::now()
            ),
            json!({"error":"vault_entry_not_authorized"})
        );
        assert!(
            serde_json::from_str::<Request>(
                r#"{"op":"check","alias":"camera","endpoint":"https://other.test"}"#
            )
            .is_err()
        );
        Ok(())
    }

    #[test]
    fn vault_encrypts_credentials_and_detects_tampering() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let vault = Vault {
            dir: dir.path().into(),
            owner: unsafe { libc::geteuid() },
        };
        let entries = BTreeMap::from([(
            "demo".into(),
            Entry::Https {
                url: "https://example.test/status".into(),
                username: "local-account".into(),
                auth: Auth::Password {
                    value: "test-credential".into(),
                },
            },
        )]);
        let master = b"test vault passphrase";
        vault.save(&entries, master)?;
        let (_, version) = vault.open(master)?;
        let stored = vault.dir.join("vault.aos");
        let mut bytes = fs::read(&stored)?;
        for value in ["local-account", "test-credential", "example.test"] {
            assert!(
                !bytes
                    .windows(value.len())
                    .any(|window| window == value.as_bytes())
            );
        }
        assert_eq!(fs::metadata(&stored)?.mode() & 0o777, 0o600);
        assert!(unseal::<Entries>(&bytes, b"wrong password").is_err());
        vault.save(&entries, master)?;
        assert!(!vault.still_current(version.unwrap()));
        bytes[39] ^= 1;
        assert!(unseal::<Entries>(&bytes, master).is_err());
        Ok(())
    }
}
