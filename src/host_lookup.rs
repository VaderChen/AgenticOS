//! 桌面網路、終端機與 Agent 共用的系統名稱解析。
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{
    collections::BTreeSet,
    fmt,
    net::IpAddr,
    process::Command,
    sync::atomic::AtomicBool,
    time::{Duration, Instant},
};

#[derive(Debug)]
pub enum LookupError {
    InvalidHost,
    NoAddresses,
}

impl fmt::Display for LookupError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(match self {
            Self::InvalidHost => "請提供單一有效的主機名稱或 IP 位址",
            Self::NoAddresses => "系統名稱解析器未回傳位址",
        })
    }
}

impl std::error::Error for LookupError {}

#[derive(Serialize)]
pub struct Lookup {
    pub hostname: String,
    pub addresses: Vec<String>,
}

impl Lookup {
    pub fn text(&self) -> String {
        let mut text = self.addresses.join("\n");
        text.push('\n');
        text
    }
}

pub fn lookup(hostname: &str, until: Option<Instant>, stop: Option<&AtomicBool>) -> Result<Lookup> {
    let hostname = resolver_hostname(hostname).map_err(|_| LookupError::InvalidHost)?;
    let (name, args): (&str, &[&str]) = if cfg!(target_os = "macos") {
        ("dscacheutil", &["-q", "host", "-a", "name"])
    } else {
        ("getent", &["ahosts"])
    };
    let path = crate::process::executable(name).context("找不到系統名稱解析指令")?;
    let mut command = Command::new(path);
    command
        .env_clear()
        .env("PATH", "/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin")
        .env("LC_ALL", "C")
        .args(args)
        .arg(&hostname);
    #[cfg(target_os = "linux")]
    {
        use std::{io, os::unix::process::CommandExt};
        let parent = std::process::id() as libc::pid_t;
        // 關閉桌面視窗時一併停止解析器，包含仍在等候 DNS 回應的 getent。
        unsafe {
            command.pre_exec(move || {
                if libc::prctl(libc::PR_SET_PDEATHSIG, libc::SIGKILL) < 0 {
                    return Err(io::Error::last_os_error());
                }
                if libc::getppid() != parent {
                    return Err(io::Error::from(io::ErrorKind::Interrupted));
                }
                Ok(())
            });
        }
    }
    let deadline = Instant::now() + Duration::from_secs(12);
    let (status, bytes) = crate::process::bounded_output(
        &mut command,
        &[],
        stop,
        32780,
        Some(until.map_or(deadline, |other| deadline.min(other))),
    )?;
    if name == "getent" && status.code() == Some(2) {
        return Err(LookupError::NoAddresses.into());
    }
    ensure!(
        status.success(),
        "系統名稱解析器查詢失敗（結束碼 {:?}）",
        status.code()
    );
    let addresses = resolver_addresses(std::str::from_utf8(&bytes)?)?;
    Ok(Lookup {
        hostname,
        addresses,
    })
}

pub(crate) fn resolver_hostname(raw: &str) -> Result<String> {
    if let Ok(ip) = raw.parse::<IpAddr>() {
        return Ok(ip.to_string());
    }
    ensure!(
        !raw.is_empty()
            && raw.len() <= 1024
            && raw.chars().all(|c| {
                if c.is_ascii() {
                    c.is_ascii_alphanumeric() || matches!(c, '.' | '-')
                } else {
                    !c.is_control() && !c.is_whitespace()
                }
            }),
        "請提供單一主機名稱或 IP 位址"
    );
    let url::Host::Domain(host) = url::Host::parse(raw).context("無效的主機名稱")? else {
        anyhow::bail!("請提供完整的主機名稱或 IP 位址")
    };
    let name = host.strip_suffix('.').unwrap_or(&host);
    ensure!(
        name.len() <= 253
            && name.split('.').all(|label| {
                (1..=63).contains(&label.len())
                    && !label.starts_with('-')
                    && !label.ends_with('-')
                    && label
                        .bytes()
                        .all(|c| c.is_ascii_alphanumeric() || c == b'-')
            }),
        "無效的主機名稱"
    );
    Ok(host)
}

pub(crate) fn resolver_addresses(text: &str) -> Result<Vec<String>> {
    let mut seen = BTreeSet::new();
    let mut output = Vec::new();
    for line in text.lines().map(str::trim) {
        let (first, rest) = line.split_once(char::is_whitespace).unwrap_or((line, ""));
        // macOS 每個欄位可含多個值，getent 的位址只出現在第一欄。
        let values = if matches!(first, "ip_address:" | "ipv6_address:") {
            rest
        } else {
            first
        };
        for value in values.split_ascii_whitespace() {
            let (ip, zone) = value
                .split_once('%')
                .map_or((value, None), |(ip, z)| (ip, Some(z)));
            let Ok(ip) = ip.parse::<IpAddr>() else {
                continue;
            };
            if zone
                .is_some_and(|z| !ip.is_ipv6() || z.is_empty() || z.chars().any(char::is_control))
            {
                continue;
            }
            if seen.insert((ip, zone)) {
                output.push(value.to_owned());
            }
        }
    }
    ensure!(!output.is_empty(), LookupError::NoAddresses);
    Ok(output)
}
