use super::{SETTINGS, port_at, profile_file};
use crate::monitor::Protocol;
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    fs::{self, File, OpenOptions},
    io::{self, Read, Write},
    net::{IpAddr, SocketAddr},
    os::{
        fd::AsRawFd,
        unix::fs::{MetadataExt, OpenOptionsExt, PermissionsExt},
    },
    path::{Path, PathBuf},
};

pub const STATE_DIR: &str = "/run/agenticos-bmc";

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum State {
    Disabled,
    Unconfigured,
    Unavailable,
    Applying,
    Listening,
    AddressInUse,
    AddressUnavailable,
    PermissionDenied,
    ConfigurationError,
    StartupFailed,
}

impl State {
    fn wire(self) -> &'static str {
        match self {
            Self::Applying => "applying",
            Self::Listening => "listening",
            Self::AddressInUse => "address_in_use",
            Self::AddressUnavailable => "address_unavailable",
            Self::PermissionDenied => "permission_denied",
            Self::ConfigurationError => "configuration_error",
            Self::StartupFailed => "startup_failed",
            _ => "idle",
        }
    }

    fn from_wire(value: &str) -> Option<Self> {
        [
            Self::Applying,
            Self::Listening,
            Self::AddressInUse,
            Self::AddressUnavailable,
            Self::PermissionDenied,
            Self::ConfigurationError,
            Self::StartupFailed,
        ]
        .into_iter()
        .find(|state| state.wire() == value)
    }

    pub(super) fn bind_failure(error: &anyhow::Error) -> Self {
        match error.downcast_ref::<io::Error>().map(io::Error::kind) {
            Some(io::ErrorKind::AddrInUse) => Self::AddressInUse,
            Some(io::ErrorKind::AddrNotAvailable) => Self::AddressUnavailable,
            Some(io::ErrorKind::PermissionDenied) => Self::PermissionDenied,
            _ => Self::StartupFailed,
        }
    }
}

#[derive(Serialize)]
pub struct Health {
    pub protocol: Protocol,
    pub enabled: bool,
    pub configured: bool,
    pub requested_port: Option<u16>,
    pub state: State,
    pub listening_at: Option<SocketAddr>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub missing_package: Option<&'static str>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub scope: Option<NetworkScope>,
}

#[derive(Clone, PartialEq, Eq, Serialize)]
pub struct NetworkScope {
    pub bind: IpAddr,
    pub allowed_sources: Vec<IpAddr>,
}

fn filename(protocol: &Protocol) -> &'static str {
    match protocol {
        Protocol::Ipmi => "ipmi.status",
        Protocol::Redfish => "redfish.status",
    }
}

fn read_at(file: &Path, max: u64) -> io::Result<String> {
    read_bounded(open_status(file)?, max)
}

fn open_status(file: &Path) -> io::Result<File> {
    OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK | libc::O_CLOEXEC)
        .open(file)
}

fn read_bounded(file: File, max: u64) -> io::Result<String> {
    let mut text = String::new();
    file.take(max + 1).read_to_string(&mut text)?;
    if text.len() as u64 > max {
        return Err(io::Error::from(io::ErrorKind::InvalidData));
    }
    Ok(text)
}

fn process_start(pid: u32) -> Option<u64> {
    let stat = read_at(Path::new(&format!("/proc/{pid}/stat")), 4096).ok()?;
    let mut fields = stat.rsplit_once(')')?.1.split_ascii_whitespace();
    if matches!(fields.next()?, "Z" | "X") {
        return None;
    }
    fields.nth(18)?.parse().ok()
}

pub(super) struct Owner {
    _lock: File,
    pid: u32,
    start: u64,
    dir: PathBuf,
}

impl Owner {
    pub(super) fn new(dir: &Path) -> Result<Self> {
        fs::create_dir_all(dir)?;
        fs::set_permissions(dir, fs::Permissions::from_mode(0o755))?;
        let lock = OpenOptions::new()
            .write(true)
            .create(true)
            .mode(0o600)
            .custom_flags(libc::O_NOFOLLOW | libc::O_CLOEXEC)
            .open(dir.join("daemon.lock"))?;
        ensure!(
            unsafe { libc::flock(lock.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) } == 0,
            "無法取得管理服務鎖定，請確認 agenticos-bmc 是否已在執行"
        );
        let pid = std::process::id();
        let start = process_start(pid).context("無法取得管理服務啟動時刻")?;
        Ok(Self {
            _lock: lock,
            pid,
            start,
            dir: dir.to_owned(),
        })
    }

    pub(super) fn reporter(&self, protocol: &Protocol) -> Reporter {
        Reporter {
            file: self.dir.join(filename(protocol)),
            pid: self.pid,
            start: self.start,
            last: None,
            scope: None,
        }
    }
}

#[derive(Clone, Copy, PartialEq, Eq)]
struct Publication {
    port: Option<u16>,
    state: State,
    address: Option<SocketAddr>,
}

pub(super) struct Reporter {
    file: PathBuf,
    pid: u32,
    start: u64,
    last: Option<Publication>,
    scope: Option<(SocketAddr, NetworkScope)>,
}

impl Reporter {
    pub(super) fn has_report(&self) -> bool {
        self.last.is_some() || self.scope.is_some()
    }

    pub(super) fn applying(&mut self, port: u16) -> Result<()> {
        if self
            .last
            .is_none_or(|last| last.port != Some(port) || last.state == State::Listening)
        {
            self.publish(Some(port), State::Applying, None)?;
        }
        Ok(())
    }

    pub(super) fn clear(&mut self) -> io::Result<()> {
        self.last = None;
        let state = remove_if_present(&self.file);
        let scope = self.clear_scope();
        state.and(scope)
    }

    pub(super) fn clear_scope(&mut self) -> io::Result<()> {
        remove_if_present(&self.file.with_extension("scope"))?;
        self.scope = None;
        Ok(())
    }

    pub(super) fn publish_scope(&mut self, address: SocketAddr, clients: &[IpAddr]) -> Result<()> {
        if self
            .scope
            .as_ref()
            .is_some_and(|(old, scope)| *old == address && scope.allowed_sources == clients)
        {
            return Ok(());
        }
        let mut output = snapshot_file(&self.file)?;
        write!(
            output,
            "v1\t{}\t{}\t{}\t{}\t",
            self.pid,
            self.start,
            address.port(),
            address.ip()
        )?;
        for (index, client) in clients.iter().enumerate() {
            if index != 0 {
                write!(output, ",")?;
            }
            write!(output, "{client}")?;
        }
        writeln!(output)?;
        output.persist(self.file.with_extension("scope"))?;
        self.scope = Some((
            address,
            NetworkScope {
                bind: address.ip(),
                allowed_sources: clients.to_vec(),
            },
        ));
        Ok(())
    }

    pub(super) fn publish(
        &mut self,
        port: Option<u16>,
        state: State,
        address: Option<SocketAddr>,
    ) -> Result<()> {
        let value = Publication {
            port,
            state,
            address,
        };
        if Some(value) == self.last {
            return Ok(());
        }
        let mut output = snapshot_file(&self.file)?;
        writeln!(
            output,
            "v1\t{}\t{}\t{}\t{}\t{}",
            self.pid,
            self.start,
            port.unwrap_or(0),
            state.wire(),
            address.map_or_else(|| "-".into(), |address| address.to_string())
        )?;
        output.persist(&self.file)?;
        self.last = Some(value);
        Ok(())
    }
}

fn snapshot_file(path: &Path) -> Result<tempfile::NamedTempFile> {
    let file = tempfile::NamedTempFile::new_in(path.parent().context("缺少狀態目錄")?)?;
    file.as_file()
        .set_permissions(fs::Permissions::from_mode(0o644))?;
    Ok(file)
}

fn remove_if_present(path: &Path) -> io::Result<()> {
    match fs::remove_file(path) {
        Err(error) if error.kind() == io::ErrorKind::NotFound => Ok(()),
        result => result,
    }
}

impl Drop for Reporter {
    fn drop(&mut self) {
        let _ = self.clear();
    }
}

fn read_status(
    dir: &Path,
    protocol: &Protocol,
    network_namespace: Option<u64>,
) -> Option<Publication> {
    let file = open_status(&dir.join(filename(protocol))).ok()?;
    if network_namespace.is_some() {
        let meta = file.metadata().ok()?;
        if !meta.is_file() || meta.uid() != 0 || meta.mode() & 0o022 != 0 {
            return None;
        }
    }
    let line = read_bounded(file, 192).ok()?;
    let mut fields = line.strip_suffix('\n')?.split('\t');
    if fields.next()? != "v1" {
        return None;
    }
    let pid: u32 = fields.next()?.parse().ok()?;
    let start: u64 = fields.next()?.parse().ok()?;
    let port = fields.next()?.parse::<u16>().ok().filter(|port| *port != 0);
    let state = State::from_wire(fields.next()?)?;
    let address = fields.next()?.parse::<SocketAddr>().ok();
    if fields.next().is_some()
        || (state == State::Listening && address.is_none_or(|a| Some(a.port()) != port))
    {
        return None;
    }
    if let Some(namespace) = network_namespace
        && fs::metadata(format!("/proc/{pid}/ns/net")).ok()?.ino() != namespace
    {
        return None;
    }
    if process_start(pid) != Some(start) {
        return None;
    }
    Some(Publication {
        port,
        state,
        address,
    })
}

fn read_scope(dir: &Path, protocol: &Protocol, expected_port: u16) -> Option<NetworkScope> {
    let file = open_status(&dir.join(filename(protocol)).with_extension("scope")).ok()?;
    let meta = file.metadata().ok()?;
    if !meta.is_file() || meta.uid() != 0 || meta.mode() & 0o022 != 0 {
        return None;
    }
    let line = read_bounded(file, 800).ok()?;
    let mut fields = line.strip_suffix('\n')?.split('\t');
    if fields.next()? != "v1" {
        return None;
    }
    let pid: u32 = fields.next()?.parse().ok()?;
    let start: u64 = fields.next()?.parse().ok()?;
    let port: u16 = fields.next()?.parse().ok()?;
    let bind = fields.next()?.parse().ok()?;
    if expected_port != port || process_start(pid) != Some(start) {
        return None;
    }
    let allowed_sources = fields
        .next()?
        .split(',')
        .map(str::parse)
        .collect::<Result<Vec<IpAddr>, _>>()
        .ok()?;
    if fields.next().is_some() || !(1..=16).contains(&allowed_sources.len()) {
        return None;
    }
    Some(NetworkScope {
        bind,
        allowed_sources,
    })
}

fn status_at(
    settings: &Path,
    state_dir: &Path,
    protocol: Protocol,
    network_namespace: Option<u64>,
) -> Result<Health> {
    let enabled = protocol.enabled_in(settings)?;
    let configured = match fs::symlink_metadata(settings.join(profile_file(&protocol))) {
        Ok(_) => true,
        Err(error) if error.kind() == io::ErrorKind::NotFound => false,
        Err(error) => return Err(error).context("無法查詢對外管理服務設定"),
    };
    let requested_port = port_at(settings, &protocol).ok();
    let live = enabled
        .then(|| read_status(state_dir, &protocol, network_namespace))
        .flatten();
    let listening_at = live
        .filter(|value| value.state == State::Listening)
        .and_then(|value| value.address);
    let state = if !enabled {
        State::Disabled
    } else if !configured {
        State::Unconfigured
    } else if requested_port.is_none() {
        State::ConfigurationError
    } else if let Some(live) = live {
        if live.port == requested_port {
            live.state
        } else {
            State::Applying
        }
    } else {
        State::Unavailable
    };
    Ok(Health {
        protocol,
        enabled,
        configured,
        requested_port,
        state,
        listening_at: configured.then_some(listening_at).flatten(),
        missing_package: None,
        scope: None,
    })
}

pub fn status(protocol: Protocol) -> Result<Health> {
    let mut health = status_at(Path::new(SETTINGS), Path::new(STATE_DIR), protocol, None)?;
    if health.protocol == Protocol::Ipmi && health.listening_at.is_none() {
        health.missing_package = super::ipmi::missing_package();
    }
    if health.enabled
        && health.configured
        && let Some(port) = health.requested_port
    {
        health.scope = read_scope(Path::new(STATE_DIR), &health.protocol, port);
    }
    Ok(health)
}

pub(crate) fn status_in_network(protocol: Protocol, network_namespace: u64) -> Result<Health> {
    status_at(
        Path::new(SETTINGS),
        Path::new(STATE_DIR),
        protocol,
        Some(network_namespace),
    )
}

pub fn all() -> Result<[Health; 2]> {
    Ok([status(Protocol::Ipmi)?, status(Protocol::Redfish)?])
}
