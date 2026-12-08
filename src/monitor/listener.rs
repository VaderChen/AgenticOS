use super::Protocol;
use anyhow::{Context, Result, ensure};
use rand::{Rng, distributions::Alphanumeric};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::{
    fs::{self, File, OpenOptions},
    io::{ErrorKind, Read, Write},
    net::{IpAddr, SocketAddr},
    os::unix::fs::{OpenOptionsExt, PermissionsExt},
    path::Path,
};
pub mod health;
mod ipmi;
mod redfish;
mod runtime;
mod sensors;

pub const SETTINGS: &str = "/etc/agenticos";

fn profile_file(protocol: &Protocol) -> &'static str {
    match protocol {
        Protocol::Ipmi => "ipmi.listener.json",
        Protocol::Redfish => "redfish.listener.json",
    }
}

#[derive(Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Profile {
    pub bind: IpAddr,
    pub clients: Vec<IpAddr>,
    pub username: String,
    access: Access,
}

#[derive(Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(tag = "protocol", rename_all = "lowercase")]
enum Access {
    Ipmi {
        password: String,
        guid: String,
    },
    Redfish {
        hash: [u8; 32],
        cert: String,
        key: String,
        power: bool,
    },
}

fn usable_ip(ip: IpAddr) -> bool {
    !ip.is_unspecified() && !ip.is_multicast() && ip != std::net::Ipv4Addr::BROADCAST
}

impl Profile {
    pub fn ipmi(bind: IpAddr, username: String, clients: Vec<IpAddr>) -> Result<(Self, String)> {
        ipmi::tools()?;
        // OpenIPMI 設定檔的使用者密碼與 LANplus 用戶端相容長度為 16 個字元。
        let password = secret(16);
        let profile = Self {
            bind,
            clients,
            username,
            access: Access::Ipmi {
                password: password.clone(),
                guid: uuid::Uuid::new_v4().simple().to_string(),
            },
        };
        profile.validate(&Protocol::Ipmi)?;
        Ok((profile, password))
    }

    pub fn redfish(
        bind: IpAddr,
        username: String,
        clients: Vec<IpAddr>,
        cert: String,
        key: String,
        power: bool,
    ) -> Result<(Self, String)> {
        redfish::tls(&cert, &key)?;
        let password = secret(32);
        let hash = password_hash(&username, &password);
        let profile = Self {
            bind,
            clients,
            username,
            access: Access::Redfish {
                hash,
                cert,
                key,
                power,
            },
        };
        profile.validate(&Protocol::Redfish)?;
        Ok((profile, password))
    }

    fn validate(&self, protocol: &Protocol) -> Result<()> {
        ensure!(usable_ip(self.bind), "請選擇一個本機管理介面的 IP 位址");
        ensure!(
            !self.username.is_empty()
                && self.username.len() <= 16
                && self
                    .username
                    .bytes()
                    .all(|b| b.is_ascii_alphanumeric() || matches!(b, b'_' | b'-')),
            "管理帳號須使用一至十六個英數字、底線或連字號"
        );
        ensure!(
            (1..=16).contains(&self.clients.len()) && self.clients.iter().copied().all(usable_ip),
            "請指定一至十六個可連線的管理端 IP 位址"
        );
        match (&self.access, protocol) {
            (Access::Ipmi { password, guid }, Protocol::Ipmi) => ensure!(
                password.len() == 16
                    && password.bytes().all(|b| b.is_ascii_alphanumeric())
                    && guid.len() == 32
                    && guid.bytes().all(|b| b.is_ascii_hexdigit()),
                "IPMI 憑證格式錯誤"
            ),
            (Access::Redfish { cert, key, .. }, Protocol::Redfish) => ensure!(
                cert.len() <= 32768 && key.len() <= 8192,
                "HTTPS 憑證或私鑰超過大小限制"
            ),
            _ => anyhow::bail!("管理服務設定的通訊協定不符"),
        }
        Ok(())
    }

    fn permits(&self, peer: SocketAddr) -> bool {
        self.clients
            .iter()
            .any(|ip| ip.to_canonical() == peer.ip().to_canonical())
    }
}

fn secret(length: usize) -> String {
    rand::thread_rng()
        .sample_iter(&Alphanumeric)
        .take(length)
        .map(char::from)
        .collect()
}

fn password_hash(username: &str, password: &str) -> [u8; 32] {
    let mut hash = Sha256::new();
    hash.update(username);
    hash.update([0]);
    hash.update(password);
    hash.finalize().into()
}

pub fn parse_protocol(name: &str) -> Result<Protocol> {
    match name {
        "ipmi" => Ok(Protocol::Ipmi),
        "redfish" => Ok(Protocol::Redfish),
        _ => anyhow::bail!("通訊協定須為 ipmi 或 redfish"),
    }
}

fn port_file(protocol: &Protocol) -> &'static str {
    match protocol {
        Protocol::Ipmi => "ipmi.listen-port",
        Protocol::Redfish => "redfish.listen-port",
    }
}

pub fn parse_port(value: &str) -> Result<u16> {
    ensure!(
        !value.is_empty() && value.len() <= 5 && value.bytes().all(|c| c.is_ascii_digit()),
        "連接埠須介於 1 至 65535"
    );
    let port: u16 = value.parse().context("連接埠須介於 1 至 65535")?;
    ensure!(port != 0, "連接埠須介於 1 至 65535");
    Ok(port)
}

pub fn port_at(dir: &Path, protocol: &Protocol) -> Result<u16> {
    let path = dir.join(port_file(protocol));
    let file = match OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK | libc::O_CLOEXEC)
        .open(&path)
    {
        Ok(file) => file,
        Err(err) if err.kind() == ErrorKind::NotFound => {
            return Ok(match protocol {
                Protocol::Ipmi => 623,
                Protocol::Redfish => 443,
            });
        }
        Err(err) => return Err(err).context("無法讀取監聽連接埠"),
    };
    ensure!(file.metadata()?.is_file(), "監聽連接埠設定須為檔案");
    let mut data = String::new();
    file.take(8).read_to_string(&mut data)?;
    parse_port(data.strip_suffix('\n').context("監聽連接埠設定不完整")?)
}

pub fn set_port_at(dir: &Path, protocol: &Protocol, port: u16) -> Result<()> {
    ensure!(port != 0, "連接埠須介於 1 至 65535");
    fs::create_dir_all(dir)?;
    let mut file = tempfile::NamedTempFile::new_in(dir)?;
    writeln!(file, "{port}")?;
    file.as_file()
        .set_permissions(fs::Permissions::from_mode(0o644))?;
    file.as_file().sync_all()?;
    file.persist(dir.join(port_file(protocol)))?;
    File::open(dir)?.sync_all()?;
    Ok(())
}

pub fn profile_at(dir: &Path, protocol: &Protocol) -> Result<Option<Profile>> {
    let file = match OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK | libc::O_CLOEXEC)
        .open(dir.join(profile_file(protocol)))
    {
        Ok(file) => file,
        Err(err) if err.kind() == ErrorKind::NotFound => return Ok(None),
        Err(err) => return Err(err).context("無法讀取對外管理連線設定"),
    };
    ensure!(file.metadata()?.is_file(), "對外管理連線設定須為檔案");
    let mut contents = Vec::new();
    file.take(65537).read_to_end(&mut contents)?;
    ensure!(contents.len() <= 65536, "對外管理連線設定超過上限");
    Ok(Some(
        serde_json::from_slice(&contents).context("對外管理連線設定格式錯誤")?,
    ))
}

pub fn set_profile_at(dir: &Path, protocol: &Protocol, profile: &Profile) -> Result<()> {
    profile.validate(protocol)?;
    fs::create_dir_all(dir)?;
    let mut file = tempfile::NamedTempFile::new_in(dir)?;
    serde_json::to_writer(&mut file, profile)?;
    file.as_file().sync_all()?;
    file.persist(dir.join(profile_file(protocol)))?;
    File::open(dir)?.sync_all()?;
    Ok(())
}

pub fn remove_profile_at(dir: &Path, protocol: &Protocol) -> Result<()> {
    match fs::remove_file(dir.join(profile_file(protocol))) {
        Ok(()) => File::open(dir)?.sync_all()?,
        Err(err) if err.kind() == ErrorKind::NotFound => (),
        Err(err) => return Err(err).context("無法關閉對外管理連線"),
    }
    Ok(())
}

pub fn serve(dir: &Path) -> Result<()> {
    let owner = health::Owner::new(Path::new(health::STATE_DIR))?;
    tokio::runtime::Builder::new_current_thread()
        .enable_io()
        .enable_time()
        .build()?
        .block_on(async {
            tokio::spawn(runtime::watch(
                dir.to_owned(),
                Protocol::Ipmi,
                owner.reporter(&Protocol::Ipmi),
            ));
            runtime::watch(
                dir.to_owned(),
                Protocol::Redfish,
                owner.reporter(&Protocol::Redfish),
            )
            .await;
            Ok(())
        })
}
