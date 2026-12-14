//! 監控本機和明確登錄的管理控制器，並提供管理控制器的專用操作。
#[cfg(target_os = "linux")]
pub mod accounts;
pub mod bmc;

/// 桌面程序列表、終端機與本機工具使用相同的狀態分組。
pub const PROCESS_STATES: [&str; 8] = [
    "all", "running", "stopped", "waiting", "zombie", "sleeping", "idle", "unknown",
];
#[cfg(target_os = "linux")]
pub mod boot;
#[cfg(target_os = "linux")]
pub mod cgroups;
#[cfg(target_os = "linux")]
pub mod cgroup_scope;
#[cfg(any(target_os = "linux", test))]
pub mod cpu_list;
pub mod mount_info;
#[cfg(target_os = "linux")]
pub mod clock;
#[cfg(target_os = "linux")]
pub mod descriptors;
#[cfg(target_os = "linux")]
pub mod file_users;
#[cfg(target_os = "linux")]
pub mod dns;
#[cfg(target_os = "linux")]
pub mod neighbors;
#[cfg(target_os = "linux")]
pub mod connections;
#[cfg(target_os = "linux")]
pub mod gpu_devices;
#[cfg(target_os = "linux")]
pub mod kernel_log;
mod ipmi;
pub mod local;
pub mod pressure;
pub(crate) mod dispatch;

pub fn inference_budget() -> dispatch::InferenceBudget {
    dispatch::current().inference
}

#[cfg(target_os = "linux")]
pub mod memory;
#[cfg(target_os = "linux")]
pub mod namespaces;
#[cfg(target_os = "linux")]
mod proc_entries;
#[cfg(target_os = "linux")]
pub mod process_gpu;
#[cfg(target_os = "linux")]
pub mod process_identity;
#[cfg(target_os = "linux")]
pub mod process_limits;
#[cfg(target_os = "linux")]
pub mod process_location;
#[cfg(target_os = "linux")]
pub mod process_memory;
#[cfg(target_os = "linux")]
pub mod process_maps;
mod redfish;
#[cfg(target_os = "linux")]
pub mod listener;
#[cfg(target_os = "linux")]
pub mod route;
pub mod service_log;
#[cfg(target_os = "linux")]
pub mod smart_disk;
pub mod services;
#[cfg(target_os = "linux")]
pub mod sockets;
#[cfg(target_os = "linux")]
pub mod threads;
#[cfg(target_os = "linux")]
pub mod unlinked_files;
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use std::{
    collections::BTreeMap,
    fs::{self, File, OpenOptions},
    io::{Read, Write},
    os::unix::fs::{DirBuilderExt, MetadataExt, OpenOptionsExt},
    path::{Path, PathBuf},
};
use tempfile::NamedTempFile;
use url::Url;

pub const LIMITS: [&str; 6] = [
    "lower_fatal",
    "lower_critical",
    "lower_warning",
    "upper_warning",
    "upper_critical",
    "upper_fatal",
];

#[derive(Clone, Serialize)]
pub struct Metric {
    pub key: String,
    pub label: String,
    pub value: String,
    pub unit: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub health: Option<&'static str>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub available: Option<bool>,
    #[serde(skip_serializing_if = "BTreeMap::is_empty")]
    pub thresholds: BTreeMap<&'static str, f64>,
}
impl Metric {
    pub fn number(key: &str, label: &str, n: f64, unit: &str) -> Self {
        Self::text(key, label, &format!("{n:.1}"), unit)
    }
    pub fn text(key: &str, label: &str, value: &str, unit: &str) -> Self {
        Self {
            key: key.into(),
            label: label.into(),
            value: value.into(),
            unit: unit.into(),
            health: None,
            available: None,
            thresholds: BTreeMap::new(),
        }
    }
}
#[derive(Serialize, Deserialize, Clone, PartialEq)]
#[serde(rename_all = "lowercase")]
pub enum Protocol {
    Redfish,
    Ipmi,
}
impl Protocol {
    pub fn name(&self) -> &'static str {
        match self {
            Self::Redfish => "Redfish",
            Self::Ipmi => "IPMI",
        }
    }

    pub fn enabled(&self) -> Result<bool> {
        self.enabled_in(Path::new("/etc/agenticos"))
    }

    fn enabled_in(&self, dir: &Path) -> Result<bool> {
        let flag = match self {
            Self::Redfish => "redfish.disabled",
            Self::Ipmi => "ipmi.disabled",
        };
        match fs::symlink_metadata(dir.join(flag)) {
            Ok(_) => Ok(false),
            Err(err) if err.kind() == std::io::ErrorKind::NotFound => Ok(true),
            Err(err) => Err(err).context("無法讀取管理控制器的系統設定"),
        }
    }

    fn check_enabled(&self) -> Result<()> {
        ensure!(self.enabled()?, "{} 已在系統設定關閉", self.name());
        Ok(())
    }
}
#[derive(Serialize, Deserialize)]
pub struct Target {
    pub protocol: Protocol,
    pub endpoint: String,
    pub username: String,
    pub password: String,
    #[serde(default)]
    pub ca_pem: Option<String>,
    #[serde(default = "default_cipher")]
    pub cipher: u8,
}
pub fn default_cipher() -> u8 {
    17
}
pub fn valid_name(s: &str) -> bool {
    !s.is_empty()
        && s != "local"
        && s.len() <= 36
        && s.bytes()
            .all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'_')
}
pub fn directory() -> Result<PathBuf> {
    let config = std::env::var_os("XDG_CONFIG_HOME")
        .map(PathBuf::from)
        .filter(|path| path.is_absolute());
    let base = match config {
        Some(path) => path,
        None => {
            PathBuf::from(std::env::var_os("HOME").context("找不到使用者家目錄")?).join(".config")
        }
    };
    Ok(base.join("agenticos/controllers"))
}
impl Target {
    pub fn validate(&self) -> Result<()> {
        ensure!(
            !self.username.trim().is_empty()
                && self.username.len() <= 128
                && !self.username.contains(['\n', '\0', '\r'])
                && self.password.len() <= 512
                && !self.password.is_empty()
                && !self.password.contains(['\n', '\0', '\r']),
            "管理帳號不完整"
        );
        let url = self.url()?;
        ensure!(
            url.has_host()
                && url.username().is_empty()
                && url.password().is_none()
                && url.query().is_none()
                && url.fragment().is_none(),
            "控制器位址無效"
        );
        match self.protocol {
            Protocol::Redfish => ensure!(
                url.scheme() == "https"
                    && matches!(url.path(), "" | "/" | "/redfish/v1" | "/redfish/v1/"),
                "Redfish 需要 HTTPS 來源網址"
            ),
            Protocol::Ipmi => ensure!(
                (url.path().is_empty() || url.path() == "/") && matches!(self.cipher, 3 | 17),
                "IPMI 需要主機名稱及選用的連接埠，加密套件可選 17 或 3"
            ),
        }
        Ok(())
    }
    pub fn url(&self) -> Result<Url> {
        Ok(match self.protocol {
            Protocol::Redfish => Url::parse(&self.endpoint)?,
            Protocol::Ipmi => Url::parse(&format!("ipmi://{}", self.endpoint))?,
        })
    }
    pub fn visit(
        &self,
        inventory: bool,
        on_row: &mut dyn FnMut(usize, &Metric),
    ) -> Result<Vec<Metric>> {
        self.validate()?;
        self.protocol.check_enabled()?;
        match self.protocol {
            Protocol::Redfish => redfish::read(self, inventory, on_row),
            Protocol::Ipmi if inventory => ipmi::inventory(self, on_row),
            Protocol::Ipmi => ipmi::read(self, on_row),
        }
    }
    pub fn read(&self) -> Result<Vec<Metric>> {
        self.visit(false, &mut |_, _| {})
    }
    pub fn inventory(&self) -> Result<Vec<Metric>> {
        self.visit(true, &mut |_, _| {})
    }
}
pub fn targets(dir: &Path) -> Result<Vec<String>> {
    let entries = match fs::read_dir(dir) {
        Ok(v) => v,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(vec![]),
        Err(e) => return Err(e.into()),
    };
    let mut names = vec![];
    for e in entries {
        let e = e?;
        let path = e.path();
        if e.file_type()?.is_file()
            && path.extension().is_some_and(|v| v == "json")
            && let Some(n) = path
                .file_stem()
                .and_then(|s| s.to_str())
                .filter(|s| valid_name(s))
        {
            names.push(n.into());
        }
    }
    names.sort();
    Ok(names)
}
pub fn save(dir: &Path, name: &str, t: &Target) -> Result<()> {
    ensure!(valid_name(name), "控制器名稱限英文、數字、底線與連字號");
    t.validate()?;
    fs::DirBuilder::new()
        .recursive(true)
        .mode(0o700)
        .create(dir)?;
    let mut temp = NamedTempFile::new_in(dir)?;
    serde_json::to_writer(&mut temp, t)?;
    temp.flush()?;
    temp.as_file().sync_all()?;
    temp.persist(dir.join(format!("{name}.json")))?;
    File::open(dir)?.sync_all()?;
    Ok(())
}
pub fn load(dir: &Path, name: &str) -> Result<Target> {
    ensure!(valid_name(name), "無效的控制器名稱");
    let f = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW)
        .open(dir.join(format!("{name}.json")))?;
    let m = f.metadata()?;
    ensure!(
        m.is_file()
            && m.mode() & 0o077 == 0
            && m.uid() == unsafe { libc::geteuid() }
            && m.len() <= 96000,
        "控制器憑證檔案權限不符"
    );
    Ok(serde_json::from_reader(f.take(96000))?)
}

// 同一輪查詢中的位置固定，補齊同一個感測器時通知訂閱者更新該列。
struct MetricRows<'a> {
    values: Vec<Metric>,
    on_row: &'a mut dyn FnMut(usize, &Metric),
}
impl<'a> MetricRows<'a> {
    fn new(on_row: &'a mut dyn FnMut(usize, &Metric)) -> Self {
        Self {
            values: Vec::new(),
            on_row,
        }
    }
    fn push(&mut self, row: Metric) {
        (self.on_row)(self.values.len(), &row);
        self.values.push(row);
    }
    fn updated(&mut self, index: usize) {
        (self.on_row)(index, &self.values[index]);
    }
}
