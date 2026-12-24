//! 主機的入站規則只寫入 AgenticOS 自己的 Netfilter 規則。
mod legacy;
pub(crate) mod summary;
use crate::monitor::{Protocol, listener, sockets};
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use std::{
    collections::BTreeSet,
    fmt::{self, Write as _},
    fs::{self, File, OpenOptions},
    io::{ErrorKind, Read},
    net::{IpAddr, Ipv4Addr, Ipv6Addr, SocketAddr},
    os::{
        fd::AsRawFd,
        unix::fs::{MetadataExt, OpenOptionsExt, PermissionsExt},
    },
    path::{Path, PathBuf},
    process::Command,
    time::{Duration, Instant},
};

const TABLE: &str = "agenticos_firewall";
const TABLE_COMMENT: &str = "agenticos-firewall";
const CONFIG: &str = "/etc/agenticos/firewall.json";
const CONFIG_LIMIT: usize = 32 * 1024;
const LOCK: &str = "/run/agenticos-firewall.lock";
const WATCH_LOCK: &str = "/run/agenticos-firewall-watch.lock";
const YOURDESK: &str = "/opt/agenticos/yourdesk/agenticos-yourdesk";

#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
enum Transport {
    Tcp,
    Udp,
}

impl Transport {
    fn parse(value: &str) -> Result<Self> {
        match value {
            "tcp" => Ok(Self::Tcp),
            "udp" => Ok(Self::Udp),
            _ => anyhow::bail!("請指定 tcp 或 udp"),
        }
    }
}

impl fmt::Display for Transport {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(match self {
            Self::Tcp => "tcp",
            Self::Udp => "udp",
        })
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Source {
    address: IpAddr,
    prefix: u8,
}

impl Source {
    fn new(address: IpAddr, prefix: u8) -> Result<Self> {
        let address = match address {
            IpAddr::V4(ip) => {
                ensure!(prefix <= 32, "IPv4 前綴須為 0 至 32");
                Ipv4Addr::from(if prefix == 0 {
                    0
                } else {
                    u32::from(ip) & (u32::MAX << (32 - prefix))
                })
                .into()
            }
            IpAddr::V6(ip) => {
                ensure!(prefix <= 128, "IPv6 前綴須為 0 至 128");
                Ipv6Addr::from(if prefix == 0 {
                    0
                } else {
                    u128::from(ip) & (u128::MAX << (128 - prefix))
                })
                .into()
            }
        };
        Ok(Self { address, prefix })
    }

    fn host(address: IpAddr) -> Self {
        Self {
            address,
            prefix: if address.is_ipv4() { 32 } else { 128 },
        }
    }

    fn parse(value: &str) -> Result<Self> {
        if let Some((address, prefix)) = value.split_once('/') {
            Self::new(address.parse()?, prefix.parse()?)
        } else {
            Ok(Self::host(value.parse()?))
        }
    }
}

impl fmt::Display for Source {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{}/{}", self.address, self.prefix)
    }
}

#[derive(Clone, Debug, PartialEq, Eq, PartialOrd, Ord, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Manual {
    protocol: Transport,
    port: u16,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    port_end: Option<u16>,
    source: Option<Source>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    interface: Option<String>,
}

fn validate_interface(name: &str) -> Result<()> {
    ensure!(
        !name.is_empty()
            && name.len() < libc::IFNAMSIZ
            && !name.starts_with('-')
            && !matches!(name, "." | "..")
            && name
                .bytes()
                .all(|byte| byte.is_ascii_alphanumeric() || b"._-".contains(&byte)),
        "網路介面名稱須為 1 至 15 個英數字或 . _ - 字元"
    );
    Ok(())
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
enum Service {
    Ipmi,
    Redfish,
    Ssh,
    Yourdesk,
    #[serde(rename = "local-ai-api")]
    LocalAiApi,
    AirDrop,
}

impl Service {
    const ALL: [Self; 5] = [
        Self::Ipmi,
        Self::Redfish,
        Self::Ssh,
        Self::Yourdesk,
        Self::LocalAiApi,
    ];

    fn id(self) -> &'static str {
        match self {
            Self::Ipmi => "ipmi",
            Self::Redfish => "redfish",
            Self::Ssh => "ssh",
            Self::Yourdesk => "yourdesk",
            Self::LocalAiApi => "local-ai-api",
            Self::AirDrop => "airdrop",
        }
    }
}

#[derive(Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Config {
    enabled: bool,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    engine: Option<Kind>,
    rules: BTreeSet<Manual>,
    #[serde(default, skip_serializing_if = "BTreeSet::is_empty")]
    paused_rules: BTreeSet<Manual>,
    #[serde(default, skip_serializing_if = "BTreeSet::is_empty")]
    paused_services: BTreeSet<Service>,
}

impl Config {
    fn current_engine(&self) -> Option<Kind> {
        self.engine.or(self.enabled.then_some(Kind::Nftables))
    }

    fn read() -> Result<Self> {
        let file = match OpenOptions::new()
            .read(true)
            .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK | libc::O_CLOEXEC)
            .open(CONFIG)
        {
            Ok(file) => file,
            Err(error) if error.kind() == ErrorKind::NotFound => return Ok(Self::default()),
            Err(error) => return Err(error).context("無法讀取防火牆設定"),
        };
        let mut json = Vec::new();
        file.take((CONFIG_LIMIT + 1) as u64)
            .read_to_end(&mut json)?;
        ensure!(json.len() <= CONFIG_LIMIT, "防火牆設定過大");
        let config: Self = serde_json::from_slice(&json).context("防火牆設定格式錯誤")?;
        ensure!(config.rules.len() <= 64, "手動規則已超過 64 條");
        ensure!(
            config.paused_rules.is_subset(&config.rules),
            "暫停清單包含不存在的手動規則"
        );
        for rule in &config.rules {
            ensure!(
                rule.port != 0 && rule.port_end.is_none_or(|end| end > rule.port),
                "防火牆規則的連接埠範圍無效"
            );
            if let Some(name) = &rule.interface {
                validate_interface(name)?;
            }
            if let Some(source) = rule.source {
                ensure!(
                    Source::new(source.address, source.prefix)? == source,
                    "防火牆規則的來源位址無效"
                );
            }
        }
        Ok(config)
    }
}

#[derive(Clone, PartialEq, Eq, PartialOrd, Ord, Serialize)]
struct Allowance {
    service: &'static str,
    protocol: Transport,
    port: u16,
    #[serde(skip_serializing_if = "Option::is_none")]
    port_end: Option<u16>,
    destination: Option<IpAddr>,
    source: Option<Source>,
    #[serde(skip_serializing_if = "Option::is_none")]
    interface: Option<String>,
}

impl Allowance {
    fn ports(&self, separator: char) -> String {
        match self.port_end {
            Some(end) => format!("{}{separator}{end}", self.port),
            None => self.port.to_string(),
        }
    }
}

impl From<&Manual> for Allowance {
    fn from(rule: &Manual) -> Self {
        Self {
            service: "manual",
            protocol: rule.protocol,
            port: rule.port,
            port_end: rule.port_end,
            destination: None,
            source: rule.source,
            interface: rule.interface.clone(),
        }
    }
}

fn same_namespace(net: Option<u64>, expected: u64) -> bool {
    net == Some(expected)
}

fn managed_sockets(paused: &BTreeSet<Service>) -> Result<BTreeSet<Allowance>> {
    let mut rows = BTreeSet::new();
    let namespace = fs::metadata("/proc/self/ns/net")
        .context("無法驗證防火牆的網路命名空間")?
        .ino();
    for protocol in [Protocol::Ipmi, Protocol::Redfish] {
        let (service, transport) = match protocol {
            Protocol::Ipmi => (Service::Ipmi, Transport::Udp),
            Protocol::Redfish => (Service::Redfish, Transport::Tcp),
        };
        if paused.contains(&service) {
            continue;
        }
        let Ok(health) = listener::health::status_in_network(protocol, namespace) else {
            continue;
        };
        if health.state != listener::health::State::Listening {
            continue;
        }
        let Some(address) = health.listening_at else {
            continue;
        };
        let Ok(Some(profile)) =
            listener::profile_at(Path::new(listener::SETTINGS), &health.protocol)
        else {
            continue;
        };
        if profile.bind != address.ip() {
            continue;
        }
        for client in profile.clients.into_iter().map(|ip| ip.to_canonical()) {
            let target = address.ip().to_canonical();
            if client.is_ipv4() == target.is_ipv4() && !target.is_loopback() {
                rows.insert(Allowance {
                    service: service.id(),
                    protocol: transport,
                    port: address.port(),
                    port_end: None,
                    destination: Some(target),
                    source: Some(Source::host(client)),
                    interface: None,
                });
            }
        }
    }

    let monitored = [
        Service::Ssh,
        Service::Yourdesk,
        Service::LocalAiApi,
        Service::AirDrop,
    ]
    .into_iter()
    .filter(|service| !paused.contains(service))
    .filter(|service| *service != Service::LocalAiApi || crate::models::local_ai_api::enabled());
    watched_sockets(namespace, &monitored.collect::<Vec<_>>(), &mut rows)?;
    Ok(rows)
}

pub(crate) fn local_ai_api_listening() -> Result<bool> {
    let namespace = fs::metadata("/proc/self/ns/net")?.ino();
    let mut rows = BTreeSet::new();
    watched_sockets(namespace, &[Service::LocalAiApi], &mut rows)?;
    Ok(!rows.is_empty())
}

// 與 apps/yourdesk/peer.go 的主機入口同步。檢視端及設定程序也使用同一執行檔。
fn yourdesk_host_command(line: &[u8]) -> bool {
    let mut args = line.strip_suffix(&[0]).unwrap_or(line).split(|b| *b == 0);
    args.next().is_some_and(|name| !name.is_empty())
        && matches!(
            args.next(),
            Some(b"--host" | b"--host-default" | b"--host-uid" | b"--host-uid-default")
        )
        && args.next().is_none()
}

#[test]
fn yourdesk_only_recognizes_host_modes() {
    for mode in ["--host", "--host-default", "--host-uid", "--host-uid-default"] {
        assert!(yourdesk_host_command(format!("agenticos-yourdesk\0{mode}\0").as_bytes()));
    }
    for other in ["", "--device-info", "--host-x", "--host\0--extra", "viewer\0--host"] {
        assert!(!yourdesk_host_command(format!("agenticos-yourdesk\0{other}\0").as_bytes()));
    }
}

fn watched_sockets(
    namespace: u64,
    monitored: &[Service],
    rows: &mut BTreeSet<Allowance>,
) -> Result<()> {
    if monitored.is_empty() {
        return Ok(());
    }
    for process in fs::read_dir("/proc")?.take(8192).flatten() {
        let path = process.path();
        let name = process.file_name();
        let Some(pid) = name
            .to_str()
            .filter(|v| !v.is_empty() && v.bytes().all(|b| b.is_ascii_digit()))
        else {
            continue;
        };
        let Ok(comm) = fs::read_to_string(path.join("comm")) else {
            continue;
        };
        let service = match comm.trim() {
            "owly" if Path::new("/sys/class/net/awdl0").exists() => Service::AirDrop,
            "sshd" => Service::Ssh,
            "agenticos-yourd" => Service::Yourdesk,
            crate::models::local_ai_api::PROCESS_NAME => Service::LocalAiApi,
            _ => continue,
        };
        if !monitored.contains(&service) {
            continue;
        }
        let executable = match service {
            Service::AirDrop => "/opt/agenticos/owly",
            Service::Ssh => "/usr/sbin/sshd",
            Service::Yourdesk => YOURDESK,
            Service::LocalAiApi => "/opt/agenticos/agenticos",
            _ => continue,
        };
        if !fs::read_link(path.join("exe")).is_ok_and(|path| path == Path::new(executable)) {
            continue;
        }
        if service == Service::Yourdesk
            && !fs::read(path.join("cmdline"))
                .is_ok_and(|line| yourdesk_host_command(&line))
        {
            continue;
        }
        if service == Service::LocalAiApi
            && !fs::read(path.join("cmdline")).is_ok_and(|line| {
                let mut args = line.split(|b| *b == 0).skip(1);
                args.next() == Some(b"--local-ai-api") && args.next() == Some(b"serve")
            })
        {
            continue;
        }
        let mut cursor = "0".to_owned();
        let mut start = None;
        for _ in 0..8 {
            let Ok(page) = sockets::read_page_for(pid, &cursor, start, &|| Ok(())) else {
                break;
            };
            if !same_namespace(page.network_namespace, namespace) {
                break;
            }
            start = Some(page.start_ticks);
            for row in page.entries.into_iter().filter_map(|entry| entry.details) {
                let protocol = match (row.protocol, row.state) {
                    ("tcp" | "tcp6", "LISTEN") => Transport::Tcp,
                    ("udp" | "udp6", "UNCONN") if service == Service::Yourdesk => Transport::Udp,
                    _ => continue,
                };
                let Some(address) = row
                    .local
                    .filter(|a| a.port() != 0 && !a.ip().to_canonical().is_loopback())
                else {
                    continue;
                };
                if service == Service::LocalAiApi && address != crate::models::local_ai_api::BIND {
                    continue;
                }
                // WebRTC 也會綁定共用的 mDNS 埠。不可藉此擴大既有的區網探索規則。
                if service == Service::Yourdesk && protocol == Transport::Udp && address.port() == 5353 {
                    continue;
                }
                if service == Service::AirDrop {
                    if address.port() == 8770
                        && matches!(address.ip(), IpAddr::V6(v) if v.is_unicast_link_local())
                    {
                        for (protocol, port) in [(Transport::Tcp, 8770), (Transport::Udp, 5353)] {
                            rows.insert(Allowance {
                                service: service.id(),
                                protocol,
                                port,
                                port_end: None,
                                source: Some(Source::new("fe80::".parse()?, 10)?),
                                destination: None,
                                interface: Some("awdl0".into()),
                            });
                        }
                    }
                    continue;
                }
                let destination = destination(address);
                rows.insert(Allowance {
                    service: service.id(),
                    protocol,
                    port: address.port(),
                    port_end: None,
                    destination: Some(destination),
                    source: None,
                    interface: None,
                });
                // YourDesk 的 Go 雙堆疊端點也接受 IPv4，IPv4 關閉時不影響 IPv6 端點。
                if service == Service::Yourdesk
                    && destination == IpAddr::V6(std::net::Ipv6Addr::UNSPECIFIED)
                {
                    rows.insert(Allowance {
                        service: service.id(),
                        protocol,
                        port: address.port(),
                        port_end: None,
                        destination: Some(std::net::Ipv4Addr::UNSPECIFIED.into()),
                        source: None,
                        interface: None,
                    });
                }
            }
            let Some(next) = page.next_cursor else {
                break;
            };
            cursor = next;
        }
    }
    Ok(())
}

fn destination(address: SocketAddr) -> IpAddr {
    address.ip().to_canonical()
}

fn family(address: IpAddr) -> &'static str {
    if address.is_ipv4() { "ip" } else { "ip6" }
}

fn ruleset(enabled: bool, rules: &BTreeSet<Allowance>) -> String {
    let mut out = format!("destroy table inet {TABLE}\n");
    if !enabled {
        return out;
    }
    writeln!(out,"table inet {TABLE} {{\n comment \"{TABLE_COMMENT}\";\n chain input {{\n type filter hook input priority filter; policy drop;").unwrap();
    out.push_str(" iifname \"lo\" accept\n ct state invalid drop\n ct state established,related accept\n ip protocol icmp accept\n meta l4proto ipv6-icmp accept\n meta nfproto ipv4 udp sport 67 udp dport 68 accept\n ip6 saddr fe80::/10 udp sport 547 udp dport 546 accept\n");
    for rule in rules {
        out.push(' ');
        if let Some(name) = &rule.interface {
            write!(out, "iifname \"{name}\" ").unwrap();
        }
        if let Some(address) = rule.destination {
            if address.is_unspecified() {
                write!(
                    out,
                    "meta nfproto {} ",
                    if address.is_ipv4() { "ipv4" } else { "ipv6" }
                )
                .unwrap();
            } else {
                write!(out, "{} daddr {address} ", family(address)).unwrap();
            }
        }
        if let Some(source) = rule.source {
            write!(out, "{} saddr {source} ", family(source.address)).unwrap();
        }
        writeln!(
            out,
            "{} dport {} accept comment \"{}\"",
            rule.protocol,
            rule.ports('-'),
            rule.service
        )
        .unwrap();
    }
    out.push_str(" counter drop\n }\n}\n");
    out
}

fn allowances(config: &Config) -> Result<BTreeSet<Allowance>> {
    let mut active = managed_sockets(&config.paused_services)?;
    active.extend(
        config
            .rules
            .difference(&config.paused_rules)
            .map(Allowance::from),
    );
    Ok(active)
}

fn executable(name: &str) -> Option<PathBuf> {
    ["/usr/sbin", "/sbin", "/usr/bin"]
        .iter()
        .map(|dir| Path::new(dir).join(name))
        .find(|path| path.is_file())
}

fn deadline() -> Instant {
    Instant::now() + Duration::from_secs(3)
}

fn command_output(command: &mut Command) -> Result<Vec<u8>> {
    let program = command.get_program().to_string_lossy().into_owned();
    let (status, out, _) = crate::process::bounded_output_with_stderr(
        command.env("LC_ALL", "C"),
        None,
        262144,
        deadline(),
    )?;
    ensure!(status.success(), "{program} 無法查詢核心防火牆規則");
    Ok(out)
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "kebab-case")]
enum Kind {
    Nftables,
    IptablesLegacy,
}

enum Backend {
    Nftables(PathBuf),
    IptablesLegacy(legacy::Legacy),
}

#[derive(Clone, Copy, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
struct Blocked {
    packets: u64,
    bytes: u64,
}

#[derive(Clone, Copy)]
struct Observed {
    engine: Kind,
    active: bool,
    blocked: Option<Blocked>,
}

struct NftRules {
    rows: Vec<serde_json::Value>,
    blocked: Option<Blocked>,
}

impl NftRules {
    fn has_drop_policy(&self) -> bool {
        self.rows.iter().any(|row| {
            let chain = &row["chain"];
            chain["name"] == "input"
                && chain["type"] == "filter"
                && chain["hook"] == "input"
                && chain["prio"] == 0
                && chain["policy"] == "drop"
        })
    }

    fn managed(&self) -> bool {
        // 舊版沒有表格註記，但即使清空鏈內規則，核心仍執行原本的拒絕政策。
        self.has_drop_policy()
            || self.rows.iter().any(|row| {
                let table = &row["table"];
                table["name"] == TABLE
                    && table["family"] == "inet"
                    && table["comment"] == TABLE_COMMENT
            })
    }
}

enum KernelRules {
    Nftables(NftRules),
    IptablesLegacy([legacy::Chain; 2]),
}

impl KernelRules {
    fn observe(&self, engine: Kind) -> Observed {
        let active = self.active();
        Observed {
            engine,
            active,
            blocked: if active { self.blocked() } else { None },
        }
    }

    fn same_rules(&self, other: &Self) -> bool {
        match (self, other) {
            (Self::Nftables(a), Self::Nftables(b)) => a.rows == b.rows,
            (Self::IptablesLegacy(a), Self::IptablesLegacy(b)) => a == b,
            _ => false,
        }
    }

    fn blocked(&self) -> Option<Blocked> {
        match self {
            Self::Nftables(rules) => rules.blocked,
            Self::IptablesLegacy([v4, v6]) => {
                let (v4, v6) = (v4.blocked()?, v6.blocked()?);
                Some(Blocked {
                    packets: v4.packets.saturating_add(v6.packets),
                    bytes: v4.bytes.saturating_add(v6.bytes),
                })
            }
        }
    }

    fn active(&self) -> bool {
        match self {
            Self::Nftables(rules) => {
                rules.has_drop_policy()
                    && rules
                        .rows
                        .iter()
                        .rev()
                        .find(|row| row["rule"]["chain"] == "input")
                        .and_then(|row| row["rule"]["expr"].as_array())
                        .and_then(|expr| expr.last())
                        .is_some_and(|expr| expr.get("drop").is_some())
            }
            Self::IptablesLegacy(chains) => chains.iter().all(legacy::Chain::active),
        }
    }

    fn has_managed_rules(&self) -> bool {
        match self {
            Self::Nftables(rules) => rules.managed(),
            Self::IptablesLegacy(chains) => chains.iter().any(legacy::Chain::managed),
        }
    }
}

impl Backend {
    fn observe(preferred: Option<Kind>) -> Option<Observed> {
        let (backend, kernel) = Self::detect(preferred)?;
        Some(kernel.observe(backend.kind()))
    }

    fn program(kind: Kind) -> Option<Self> {
        match kind {
            Kind::Nftables => executable("nft").map(Self::Nftables),
            Kind::IptablesLegacy => legacy::Legacy::new().map(Self::IptablesLegacy),
        }
    }

    fn detect(preferred: Option<Kind>) -> Option<(Self, KernelRules)> {
        [Kind::Nftables, Kind::IptablesLegacy]
            .into_iter()
            .filter(|kind| preferred.is_none_or(|preferred| preferred == *kind))
            .filter_map(Self::program)
            .find_map(|backend| {
                let rules = backend.snapshot().ok()?;
                Some((backend, rules))
            })
    }

    fn select(preferred: Option<Kind>, rules: &BTreeSet<Allowance>) -> Result<Self> {
        if let Some(kind) = preferred {
            return Self::detect(Some(kind))
                .map(|(backend, _)| backend)
                .context("原設定的核心防火牆後端目前無法使用");
        }
        [Kind::Nftables, Kind::IptablesLegacy]
            .into_iter()
            .filter_map(Self::program)
            .find(|backend| {
                backend
                    .snapshot()
                    .is_ok_and(|kernel| kernel.active() || backend.check(rules).is_ok())
            })
            .context("核心不支援這組防火牆規則，請檢查 nftables 或 iptables-legacy")
    }

    fn kind(&self) -> Kind {
        match self {
            Self::Nftables(_) => Kind::Nftables,
            Self::IptablesLegacy(_) => Kind::IptablesLegacy,
        }
    }

    fn snapshot(&self) -> Result<KernelRules> {
        match self {
            Self::Nftables(program) => Ok(KernelRules::Nftables(snapshot_nft(program)?)),
            Self::IptablesLegacy(backend) => Ok(KernelRules::IptablesLegacy(backend.snapshot()?)),
        }
    }

    fn apply(&self, enabled: bool, rules: &BTreeSet<Allowance>) -> Result<()> {
        match self {
            Self::Nftables(program) => apply_nft(program, enabled, rules, false),
            Self::IptablesLegacy(backend) => backend.apply(enabled, rules, false),
        }
    }

    fn check(&self, rules: &BTreeSet<Allowance>) -> Result<()> {
        match self {
            Self::Nftables(program) => apply_nft(program, true, rules, true),
            Self::IptablesLegacy(backend) => backend.apply(true, rules, true),
        }
    }
}

fn apply_nft(program: &Path, enabled: bool, rules: &BTreeSet<Allowance>, test: bool) -> Result<()> {
    let mut cmd = Command::new(program);
    if test {
        cmd.arg("-c");
    }
    cmd.args(["-f", "-"]).env("LC_ALL", "C");
    let body = ruleset(enabled, rules);
    let (status, _) =
        crate::process::bounded_output(&mut cmd, body.as_bytes(), None, 4096, Some(deadline()))?;
    ensure!(
        status.success(),
        "核心未接受 AgenticOS 防火牆規則，請確認 nftables、核心模組及權限"
    );
    Ok(())
}

fn nft_rows(out: &[u8]) -> Result<Vec<serde_json::Value>> {
    #[derive(Deserialize)]
    struct Listing {
        nftables: Vec<serde_json::Value>,
    }
    let listing: Listing = serde_json::from_slice(out).context("無法辨識核心防火牆規則")?;
    Ok(listing.nftables)
}

fn snapshot_nft(program: &Path) -> Result<NftRules> {
    let out =
        match command_output(Command::new(program).args(["-j", "list", "table", "inet", TABLE])) {
            Ok(out) => out,
            Err(error) => {
                let tables = command_output(Command::new(program).args(["-j", "list", "tables"]))?;
                if nft_rows(&tables)?
                    .iter()
                    .any(|row| row["table"]["family"] == "inet" && row["table"]["name"] == TABLE)
                {
                    return Err(error);
                }
                return Ok(NftRules {
                    rows: Vec::new(),
                    blocked: None,
                });
            }
        };
    let mut rows = nft_rows(&out)?;
    rows.retain(|row| row.get("metainfo").is_none());
    let blocked = rows
        .iter()
        .rev()
        .find(|row| row["rule"]["chain"] == "input")
        .and_then(|row| {
            let expr = row["rule"]["expr"].as_array()?;
            let [counter, drop] = expr.as_slice() else {
                return None;
            };
            drop.get("drop")?;
            Some(Blocked {
                packets: counter["counter"]["packets"].as_u64()?,
                bytes: counter["counter"]["bytes"].as_u64()?,
            })
        });
    for row in &mut rows {
        // 保留計數器規則本身，流量變化不觸發防火牆重寫。
        if let Some(expr) = row
            .get_mut("rule")
            .and_then(|rule| rule.get_mut("expr"))
            .and_then(serde_json::Value::as_array_mut)
        {
            for entry in expr {
                if let Some(counter) = entry
                    .get_mut("counter")
                    .and_then(serde_json::Value::as_object_mut)
                {
                    counter.remove("packets");
                    counter.remove("bytes");
                }
            }
        }
        if let Some(objects) = row.as_object_mut() {
            for object in objects
                .values_mut()
                .filter_map(serde_json::Value::as_object_mut)
            {
                object.remove("handle");
            }
        }
    }
    Ok(NftRules { rows, blocked })
}

fn lock() -> Result<File> {
    let file = OpenOptions::new()
        .write(true)
        .create(true)
        .mode(0o600)
        .custom_flags(libc::O_NOFOLLOW | libc::O_CLOEXEC)
        .open(LOCK)?;
    let until = Instant::now() + Duration::from_secs(4);
    loop {
        if unsafe { libc::flock(file.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) } == 0 {
            return Ok(file);
        }
        let error = std::io::Error::last_os_error();
        if !matches!(error.kind(), ErrorKind::WouldBlock | ErrorKind::Interrupted) {
            return Err(error.into());
        }
        ensure!(Instant::now() < until, "防火牆正在套用另一筆設定");
        std::thread::sleep(Duration::from_millis(25));
    }
}

fn update(change: impl FnOnce(&mut Config) -> Result<()>) -> Result<Config> {
    let _lock = lock()?;
    let previous = Config::read()?;
    let mut next = previous.clone();
    change(&mut next)?;
    ensure!(next.rules.len() <= 64, "最多可保存 64 條手動規則");
    let next_rules = if next.enabled {
        allowances(&next)?
    } else {
        BTreeSet::new()
    };
    let backend = if next.enabled || previous.enabled {
        Some(Backend::select(previous.current_engine(), &next_rules)?)
    } else {
        None
    };
    next.engine = backend.as_ref().filter(|_| next.enabled).map(Backend::kind);
    let dir = Path::new(CONFIG).parent().context("找不到防火牆設定目錄")?;
    fs::create_dir_all(dir)?;
    let mut stage = tempfile::NamedTempFile::new_in(dir)?;
    stage
        .as_file()
        .set_permissions(fs::Permissions::from_mode(0o644))?;
    serde_json::to_writer(&mut stage, &next)?;
    stage.as_file().sync_all()?;

    if let Some(backend) = &backend
        && let Err(error) = backend.apply(next.enabled, &next_rules)
    {
        summary::invalidate();
        return Err(error);
    }
    if let Err(error) = stage.persist(CONFIG) {
        summary::invalidate();
        if let Some(backend) = &backend {
            let old_rules = if previous.enabled {
                allowances(&previous)?
            } else {
                BTreeSet::new()
            };
            backend
                .apply(previous.enabled, &old_rules)
                .context("無法回復先前的防火牆規則")?;
        }
        return Err(error).context("無法儲存防火牆設定");
    }
    let observed = match backend {
        Some(backend) => backend
            .snapshot()
            .ok()
            .map(|kernel| kernel.observe(backend.kind())),
        None => Backend::observe(next.current_engine()),
    };
    publish_state(&next, observed, Some(&next_rules));
    File::open(dir)?.sync_all()?;
    Ok(next)
}

fn publish_state(config: &Config, observed: Option<Observed>, rules: Option<&BTreeSet<Allowance>>) {
    if summary::publish(config, observed, rules).is_err() {
        summary::invalidate();
    }
}

struct Applied {
    kind: Kind,
    rules: BTreeSet<Allowance>,
    kernel: KernelRules,
}

fn clear_stale_rules() -> Result<Option<Observed>> {
    let mut observed = None;
    for kind in [Kind::Nftables, Kind::IptablesLegacy] {
        let Some((backend, mut kernel)) = Backend::detect(Some(kind)) else {
            continue;
        };
        // 程序可能在核心提交與設定檔改名之間中止。停用時回收可辨識的系統規則。
        if kernel.has_managed_rules() {
            backend.apply(false, &BTreeSet::new())?;
            kernel = backend.snapshot()?;
            ensure!(!kernel.has_managed_rules(), "核心仍保留已停用的防火牆規則");
        }
        observed.get_or_insert_with(|| kernel.observe(kind));
    }
    Ok(observed)
}

fn synchronize(config: &Config, last: &mut Option<Applied>, check_at: &mut Instant) -> Result<()> {
    let now = Instant::now();
    if !config.enabled {
        if last.take().is_some() || now >= *check_at {
            publish_state(config, clear_stale_rules()?, None);
            *check_at = now + Duration::from_secs(30);
        }
        return Ok(());
    }
    let rules = allowances(config)?;
    let preferred = config.current_engine();
    let changed = last
        .as_ref()
        .is_none_or(|previous| preferred != Some(previous.kind) || previous.rules != rules);
    if changed || now >= *check_at {
        let (backend, mut kernel) =
            Backend::detect(preferred).context("核心的防火牆後端無法使用")?;
        if changed
            || !kernel.active()
            || last
                .as_ref()
                .is_some_and(|previous| !previous.kernel.same_rules(&kernel))
        {
            backend.apply(true, &rules)?;
            kernel = backend.snapshot()?;
            ensure!(kernel.active(), "核心未保留已套用的防火牆規則");
        }
        publish_state(config, Some(kernel.observe(backend.kind())), Some(&rules));
        *last = Some(Applied {
            kind: backend.kind(),
            rules,
            kernel,
        });
        *check_at = now + Duration::from_secs(10);
    }
    Ok(())
}

pub(crate) fn restore() -> Result<()> {
    let _lock = lock()?;
    let result =
        Config::read().and_then(|config| synchronize(&config, &mut None, &mut Instant::now()));
    if result.is_err() {
        summary::invalidate();
    }
    result
}

fn reconcile() -> Result<()> {
    let _watch = watch_lock()?.context("防火牆同步服務已啟動")?;
    let mut last = None;
    let mut failure = None;
    let mut check_kernel_at = Instant::now();
    loop {
        let result = lock().and_then(|_lock| {
            let result = Config::read()
                .and_then(|config| synchronize(&config, &mut last, &mut check_kernel_at));
            if result.is_err() {
                summary::invalidate();
                last = None;
            }
            result
        });
        if let Err(error) = result {
            let message = error.to_string();
            if failure.as_deref() != Some(message.as_str()) {
                eprintln!("防火牆無法同步。{message}");
            }
            failure = Some(message);
        } else {
            failure = None;
        }
        std::thread::sleep(Duration::from_secs(1));
    }
}

fn watch_lock() -> Result<Option<File>> {
    let file = OpenOptions::new()
        .write(true)
        .create(true)
        .mode(0o600)
        .custom_flags(libc::O_NOFOLLOW | libc::O_CLOEXEC)
        .open(WATCH_LOCK)?;
    if unsafe { libc::flock(file.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) } == 0 {
        return Ok(Some(file));
    }
    let error = std::io::Error::last_os_error();
    if error.kind() == ErrorKind::WouldBlock {
        return Ok(None);
    }
    Err(error.into())
}

#[derive(Serialize)]
struct Status {
    enabled: bool,
    backend: bool,
    engine: Option<Kind>,
    active: Option<bool>,
    observation: &'static str,
    observed_ms_ago: Option<u64>,
    #[serde(skip_serializing_if = "Option::is_none")]
    blocked: Option<Blocked>,
    rules: BTreeSet<Allowance>,
    #[serde(skip_serializing_if = "BTreeSet::is_empty")]
    paused_rules: BTreeSet<Manual>,
    #[serde(skip_serializing_if = "BTreeSet::is_empty")]
    paused_services: BTreeSet<Service>,
}

fn snapshot() -> Result<Status> {
    let config = Config::read()?;
    let checked = summary::for_status(&config);
    let rules = allowances(&config).or_else(|error| {
        if unsafe { libc::geteuid() } == 0 {
            Err(error)
        } else {
            Ok(config
                .rules
                .difference(&config.paused_rules)
                .map(Allowance::from)
                .collect())
        }
    })?;
    Ok(Status {
        enabled: config.enabled,
        backend: checked.engine.is_some(),
        engine: checked.engine,
        active: checked.active,
        observation: checked.observation,
        observed_ms_ago: checked.observed_ms_ago,
        blocked: checked.blocked,
        rules,
        paused_rules: config.paused_rules,
        paused_services: config.paused_services,
    })
}

#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
enum Output {
    Json,
    Ui,
    UiStats,
    UiServices,
    UiInterfaces,
    UiPortRanges,
}

fn show(output: Output) -> Result<()> {
    let status = snapshot()?;
    if output == Output::Json {
        println!("{}", serde_json::to_string(&status)?);
        return Ok(());
    }
    println!(
        "S\t{}\t{}\t{}",
        u8::from(status.enabled),
        u8::from(status.backend),
        status
            .active
            .map_or("?", |active| if active { "1" } else { "0" })
    );
    if output >= Output::UiStats
        && let Some(blocked) = status.blocked
    {
        println!("B\t{}\t{}", blocked.packets, blocked.bytes);
    }
    if output >= Output::UiInterfaces {
        println!("I");
    }
    if output == Output::UiPortRanges {
        println!("V\tport-ranges");
    }
    if output >= Output::UiServices {
        for service in Service::ALL {
            let enabled = !status.paused_services.contains(&service);
            println!("A\t{}\t{}", service.id(), u8::from(enabled));
        }
    }
    let paused: BTreeSet<_> = status.paused_rules.iter().map(Allowance::from).collect();
    for rule in status
        .rules
        .union(&paused)
        .filter(|rule| rule.service == "manual")
        .chain(status.rules.iter().filter(|rule| rule.service != "manual"))
    {
        if (output < Output::UiInterfaces && rule.interface.is_some())
            || (output < Output::UiPortRanges && rule.port_end.is_some())
        {
            continue;
        }
        print!(
            "{}\t{}\t{}\t{}\t{}\t{}",
            if paused.contains(rule) { 'P' } else { 'R' },
            rule.service,
            rule.protocol,
            rule.ports('-'),
            rule.source
                .map_or_else(|| "-".into(), |source| source.to_string()),
            rule.destination
                .map_or_else(|| "-".into(), |address| address.to_string())
        );
        if output >= Output::UiInterfaces {
            print!("\t{}", rule.interface.as_deref().unwrap_or("-"));
        }
        println!();
    }
    Ok(())
}

fn start_openrc() -> Result<()> {
    if !Path::new("/run/openrc/softlevel").exists()
        || !Path::new("/etc/init.d/agenticos-firewall").is_file()
    {
        ensure!(
            watch_lock()?.is_none(),
            "請先啟動防火牆同步服務（agenticos --firewall watch）"
        );
        return Ok(());
    }
    for (tool, args) in [
        (
            "/sbin/rc-update",
            ["add", "agenticos-firewall", "default"].as_slice(),
        ),
        (
            "/sbin/rc-service",
            ["agenticos-firewall", "start"].as_slice(),
        ),
    ] {
        let mut cmd = Command::new(tool);
        cmd.args(args);
        let (status, _) = crate::process::bounded_output(
            &mut cmd,
            &[],
            None,
            16384,
            Some(Instant::now() + Duration::from_secs(8)),
        )?;
        ensure!(status.success(), "無法登錄防火牆同步服務");
    }
    Ok(())
}

pub fn cli(args: impl IntoIterator<Item = String>) -> Result<()> {
    const USAGE: &str = "用法  agenticos --firewall status|enable|disable [--ui]\n\
        agenticos --firewall summary\n\
        agenticos --firewall allow|remove|pause|resume tcp|udp PORT|START-END [來源 IP 或 CIDR] [--interface 名稱]\n\
        agenticos --firewall pause-service|resume-service ipmi|redfish|ssh|yourdesk|local-ai-api\n\
        agenticos --firewall replace 原協定 原連接埠 原來源或- 新協定 新連接埠 [新來源] [--from-interface 原名稱] [--interface 新名稱]\n\
        agenticos --firewall restore|watch\n\
        status 顯示目前核心防護與攔截統計。summary 提供一般帳號可讀的摘要、取樣時間及已暫停的手動規則數量。";
    let args: Vec<_> = args.into_iter().collect();
    let args: Vec<_> = args.iter().map(String::as_str).collect();
    let (output, args) = match args.split_last() {
        Some((&"--ui", args)) => (Output::Ui, args),
        Some((&"--ui-services", args)) => (Output::UiServices, args),
        Some((&"--ui-interfaces", args)) => (Output::UiInterfaces, args),
        Some((&"--ui-port-ranges", args)) => (Output::UiPortRanges, args),
        _ => (Output::Json, args.as_slice()),
    };
    let ui = output != Output::Json;
    match args {
        ["status", "--ui-stats"] if !ui => show(Output::UiStats),
        ["status"] => show(output),
        ["summary"] if !ui => {
            println!("{}", serde_json::to_string(&summary::read())?);
            Ok(())
        }
        ["enable" | "disable"] => {
            let enable = args[0] == "enable";
            if enable {
                ensure!(
                    Backend::detect(Config::read()?.current_engine()).is_some(),
                    "核心的防火牆後端無法使用"
                );
                start_openrc()?;
            }
            let config = update(|config| {
                config.enabled = enable;
                Ok(())
            })?;
            if !config.enabled {
                restore()?;
            }
            show(output)
        }
        [operation @ ("pause-service" | "resume-service"), id] => {
            let service = Service::ALL
                .into_iter()
                .find(|service| service.id() == *id)
                .context("找不到這項內建服務")?;
            update(|config| {
                if *operation == "pause-service" {
                    config.paused_services.insert(service);
                } else {
                    config.paused_services.remove(&service);
                }
                Ok(())
            })?;
            show(output)
        }
        [
            operation @ ("allow" | "remove" | "pause" | "resume"),
            protocol,
            port,
            options @ ..,
        ] => {
            let (source, interface) = trailing_interface(options, "--interface");
            ensure!(source.len() <= 1, "{USAGE}");
            let rule = manual_rule(protocol, port, source.first().copied(), interface, ui)?;
            update(|config| {
                match *operation {
                    "allow" => {
                        config.paused_rules.remove(&rule);
                        config.rules.insert(rule);
                    }
                    "remove" => {
                        config.rules.remove(&rule);
                        config.paused_rules.remove(&rule);
                    }
                    "pause" | "resume" => {
                        if !config.rules.contains(&rule) {
                            return Err(ui_error(
                                ui,
                                "missing",
                                anyhow::anyhow!("找不到這條手動規則"),
                            ));
                        }
                        if *operation == "pause" {
                            config.paused_rules.insert(rule);
                        } else {
                            config.paused_rules.remove(&rule);
                        }
                    }
                    _ => unreachable!(),
                }
                Ok(())
            })?;
            show(output)
        }
        [
            "replace",
            old_protocol,
            old_port,
            old_source,
            protocol,
            port,
            options @ ..,
        ] => {
            let (options, interface) = trailing_interface(options, "--interface");
            let (source, old_interface) = trailing_interface(options, "--from-interface");
            ensure!(source.len() <= 1, "{USAGE}");
            let original = manual_rule(
                old_protocol,
                old_port,
                (*old_source != "-").then_some(*old_source),
                old_interface,
                false,
            )?;
            let rule = manual_rule(protocol, port, source.first().copied(), interface, ui)?;
            update(|config| {
                if !config.rules.contains(&original) {
                    return Err(ui_error(
                        ui,
                        "missing",
                        anyhow::anyhow!("原規則已變更或移除"),
                    ));
                }
                if original != rule {
                    if config.rules.contains(&rule) {
                        return Err(ui_error(ui, "exists", anyhow::anyhow!("相同的規則已存在")));
                    }
                    config.rules.remove(&original);
                    if config.paused_rules.remove(&original) {
                        config.paused_rules.insert(rule.clone());
                    }
                    config.rules.insert(rule);
                }
                Ok(())
            })?;
            show(output)
        }
        ["restore"] if !ui => restore(),
        ["watch"] if !ui => reconcile(),
        [] | ["--help"] | ["-h"] => {
            println!("{USAGE}");
            Ok(())
        }
        _ => anyhow::bail!("{USAGE}"),
    }
}

fn trailing_interface<'a>(args: &'a [&'a str], flag: &str) -> (&'a [&'a str], Option<&'a str>) {
    match args {
        [rest @ .., key, name] if *key == flag => (rest, Some(name)),
        _ => (args, None),
    }
}

fn parse_ports(spec: &str) -> Result<(u16, Option<u16>)> {
    let Some((first, last)) = spec.split_once(['-', ':']) else {
        return Ok((listener::parse_port(spec)?, None));
    };
    let first = listener::parse_port(first)?;
    let last = listener::parse_port(last)?;
    ensure!(first <= last, "範圍的起始連接埠不得大於結束連接埠");
    Ok((first, (first != last).then_some(last)))
}

fn manual_rule(
    protocol: &str,
    port: &str,
    source: Option<&str>,
    interface: Option<&str>,
    ui: bool,
) -> Result<Manual> {
    if let Some(name) = interface {
        validate_interface(name).map_err(|error| ui_error(ui, "interface", error))?;
    }
    let protocol = Transport::parse(protocol)?;
    let (port, port_end) = parse_ports(port).map_err(|error| ui_error(ui, "port", error))?;
    Ok(Manual {
        protocol,
        port,
        port_end,
        source: source
            .map(Source::parse)
            .transpose()
            .map_err(|error| ui_error(ui, "source", error))?,
        interface: interface.map(str::to_owned),
    })
}

fn ui_error(ui: bool, field: &str, error: anyhow::Error) -> anyhow::Error {
    if ui {
        println!("E\t{field}");
    }
    error
}
