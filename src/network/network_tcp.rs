//! 桌面、命令列與 Agent 共用的 TCP 連線測試。
use crate::network::host_lookup::{LookupError, lookup, probe_address, resolver_hostname};
use anyhow::{Result, ensure};
use rustix::{
    event::{PollFd, PollFlags, Timespec, poll},
    io::Errno,
    net::{AddressFamily, SocketFlags, SocketType, connect, socket_with, sockopt::socket_error},
};
use serde::Serialize;
use std::{
    ffi::CString,
    net::{IpAddr, SocketAddr, SocketAddrV4, SocketAddrV6, TcpStream},
    os::fd::AsFd,
    sync::atomic::{AtomicBool, Ordering},
    time::{Duration, Instant},
};

const TOTAL: Duration = Duration::from_secs(9);
const RESOLVE: Duration = Duration::from_secs(4);
const ATTEMPT: Duration = Duration::from_millis(1200);
const LIMIT: usize = 8;

#[derive(Debug)]
pub struct InvalidEndpoint;

impl std::fmt::Display for InvalidEndpoint {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str("請輸入主機名稱:連接埠，或 [IPv6]:連接埠")
    }
}

impl std::error::Error for InvalidEndpoint {}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum State {
    Connected,
    Refused,
    TimedOut,
    Unreachable,
    Denied,
    Failed,
}

impl State {
    pub fn key(self) -> &'static str {
        match self {
            Self::Connected => "connected",
            Self::Refused => "refused",
            Self::TimedOut => "timed_out",
            Self::Unreachable => "unreachable",
            Self::Denied => "denied",
            Self::Failed => "failed",
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            Self::Connected => "已連線",
            Self::Refused => "連線遭拒",
            Self::TimedOut => "連線逾時",
            Self::Unreachable => "目的地無法到達",
            Self::Denied => "連線未獲准",
            Self::Failed => "連線失敗",
        }
    }
}

#[derive(Serialize)]
pub struct Attempt {
    pub address: SocketAddr,
    pub source: Option<SocketAddr>,
    pub state: State,
    pub elapsed_us: u64,
}

impl Attempt {
    pub fn milliseconds(&self) -> String {
        format!("{}.{:03}", self.elapsed_us / 1000, self.elapsed_us % 1000)
    }
}

#[derive(Serialize)]
pub struct Report {
    pub hostname: String,
    pub port: u16,
    pub connected: bool,
    pub incomplete: bool,
    pub resolved_addresses: usize,
    pub attempts: Vec<Attempt>,
}

fn endpoint(input: &str) -> Result<(String, u16)> {
    let (host, port) = input.trim().rsplit_once(':').ok_or(InvalidEndpoint)?;
    let port = port
        .parse::<u16>()
        .ok()
        .filter(|n| *n != 0 && port.bytes().all(|c| c.is_ascii_digit()))
        .ok_or(InvalidEndpoint)?;
    if let Some(host) = host.strip_prefix('[').and_then(|s| s.strip_suffix(']')) {
        ensure!(
            probe_address(host).is_some_and(|ip| ip.is_ipv6()),
            InvalidEndpoint
        );
        return Ok((host.to_owned(), port));
    }
    ensure!(!host.contains(':'), InvalidEndpoint);
    Ok((resolver_hostname(host).map_err(|_| InvalidEndpoint)?, port))
}

fn scoped_address(address: &str, port: u16) -> Result<SocketAddr> {
    match probe_address(address).ok_or(InvalidEndpoint)? {
        IpAddr::V4(ip) => Ok(SocketAddr::V4(SocketAddrV4::new(ip, port))),
        IpAddr::V6(ip) => {
            let scope_id = if let Some((_, scope)) = address.split_once('%') {
                let id = if scope.bytes().all(|b| b.is_ascii_digit()) {
                    scope.parse::<u32>().map_err(|_| InvalidEndpoint)?
                } else {
                    let name = CString::new(scope).map_err(|_| InvalidEndpoint)?;
                    // 名稱已由系統解析器或使用者提供，以核心介面識別碼指定區域。
                    unsafe { libc::if_nametoindex(name.as_ptr()) }
                };
                ensure!(id != 0, InvalidEndpoint);
                id
            } else {
                0
            };
            Ok(SocketAddr::V6(SocketAddrV6::new(ip, port, 0, scope_id)))
        }
    }
}

pub(crate) fn check_cancel(stop: Option<&AtomicBool>) -> Result<()> {
    ensure!(
        !stop.is_some_and(|s| s.load(Ordering::Acquire)),
        crate::fault("interrupted")
    );
    Ok(())
}

pub(crate) fn wait_socket(
    socket: &impl AsFd,
    interest: PollFlags,
    deadline: Instant,
    stop: Option<&AtomicBool>,
) -> Result<rustix::io::Result<()>> {
    let mut fds = [PollFd::new(socket, interest)];
    loop {
        check_cancel(stop)?;
        let mut wait = deadline.saturating_duration_since(Instant::now());
        if wait.is_zero() {
            return Ok(Err(Errno::TIMEDOUT));
        }
        if stop.is_some() {
            wait = wait.min(Duration::from_millis(25));
        }
        let timeout = Timespec {
            tv_sec: wait.as_secs() as i64,
            tv_nsec: wait.subsec_nanos().into(),
        };
        match poll(&mut fds, Some(&timeout)) {
            Ok(0) | Err(Errno::INTR) => continue,
            Ok(_) => {
                check_cancel(stop)?;
                return Ok(Ok(()));
            }
            Err(error) => return Ok(Err(error)),
        }
    }
}

fn connect_until(
    address: &SocketAddr,
    deadline: Instant,
    stop: Option<&AtomicBool>,
) -> Result<rustix::io::Result<TcpStream>> {
    let family = if address.is_ipv4() {
        AddressFamily::INET
    } else {
        AddressFamily::INET6
    };
    let socket = match socket_with(
        family,
        SocketType::STREAM,
        SocketFlags::NONBLOCK | SocketFlags::CLOEXEC,
        None,
    ) {
        Ok(socket) => socket,
        Err(error) => return Ok(Err(error)),
    };
    let result = match connect(&socket, address) {
        Err(Errno::INPROGRESS | Errno::ALREADY | Errno::INTR) => {
            wait_socket(&socket, PollFlags::OUT, deadline, stop)?
                .and_then(|_| socket_error(&socket)?)
        }
        result => result,
    };
    Ok(result.map(|_| TcpStream::from(socket)))
}

pub(crate) fn dial(
    input: &str,
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
    mut event: impl FnMut(&Attempt) -> Result<()>,
) -> Result<(Report, Option<TcpStream>)> {
    let (hostname, port) = endpoint(input)?;
    check_cancel(stop)?;
    let started = Instant::now();
    let end = started + TOTAL;
    let end = until.map_or(end, |until| end.min(until));
    let mut addresses = if probe_address(&hostname).is_some() {
        vec![scoped_address(&hostname, port)?]
    } else {
        let resolved = lookup(&hostname, Some(end.min(started + RESOLVE)), stop)?;
        let mut addresses = Vec::new();
        for address in resolved.addresses {
            if let Ok(address) = scoped_address(&address, port) {
                if !addresses.contains(&address) {
                    addresses.push(address);
                }
            }
        }
        addresses
    };
    let first = addresses.first().ok_or(LookupError::NoAddresses)?;
    // 保留首選位址，失敗後先嘗試另一個位址族，降低雙堆疊的等待時間。
    if let Some(index) = addresses
        .iter()
        .position(|ip| ip.is_ipv4() != first.is_ipv4())
    {
        addresses[1..=index].rotate_right(1);
    }
    let resolved_addresses = addresses.len();
    let mut attempts = Vec::with_capacity(resolved_addresses.min(LIMIT));
    let mut connected_socket = None;
    for address in addresses.into_iter().take(LIMIT) {
        check_cancel(stop)?;
        let started = Instant::now();
        if started >= end {
            break;
        }
        let (state, source) = match connect_until(&address, end.min(started + ATTEMPT), stop)? {
            Ok(socket) => {
                let source = socket.local_addr().ok();
                connected_socket = Some(socket);
                (State::Connected, source)
            }
            Err(error) => (
                match error {
                    Errno::CONNREFUSED => State::Refused,
                    Errno::TIMEDOUT => State::TimedOut,
                    Errno::NETUNREACH | Errno::HOSTUNREACH | Errno::NETDOWN | Errno::HOSTDOWN => {
                        State::Unreachable
                    }
                    Errno::ACCESS | Errno::PERM => State::Denied,
                    _ => State::Failed,
                },
                None,
            ),
        };
        check_cancel(stop)?;
        let attempt = Attempt {
            address,
            source,
            state,
            elapsed_us: started.elapsed().as_micros() as u64,
        };
        event(&attempt)?;
        attempts.push(attempt);
        if state == State::Connected {
            break;
        }
    }
    let connected = connected_socket.is_some();
    let report = Report {
        hostname,
        port,
        connected,
        incomplete: !connected && attempts.len() < resolved_addresses,
        resolved_addresses,
        attempts,
    };
    Ok((report, connected_socket))
}

pub fn run(
    input: &str,
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
    event: impl FnMut(&Attempt) -> Result<()>,
) -> Result<Report> {
    dial(input, until, stop, event).map(|(report, _)| report)
}

#[cfg(test)]
mod tests {
    use super::*;
    use rustix::net::{bind, getsockname};
    use std::{io::Read, net::TcpListener};

    #[test]
    fn rejects_ambiguous_ipv6_urls_and_invalid_ports() {
        for input in [
            "https://example.com:443",
            "host:0",
            "host:65536",
            "host:+22",
            "host:80/path",
            "::1:80",
            "[127.0.0.1]:443",
            "[::1%]:443",
        ] {
            assert!(
                endpoint(input).unwrap_err().is::<InvalidEndpoint>(),
                "{input}"
            );
        }
        assert_eq!(endpoint("例子.台灣:443").unwrap().1, 443);
        assert_eq!(endpoint("[::1]:22").unwrap(), ("::1".into(), 22));
        assert!(matches!(
            scoped_address("fe80::1%lo", 443).unwrap(),
            SocketAddr::V6(address) if address.scope_id() != 0
        ));
        assert!(matches!(
            scoped_address("fe80::1%13", 443).unwrap(),
            SocketAddr::V6(address) if address.scope_id() == 13
        ));
    }

    #[test]
    fn tests_both_address_families_without_sending_data() -> Result<()> {
        for loopback in ["127.0.0.1:0", "[::1]:0"] {
            let listener = TcpListener::bind(loopback)?;
            let address = listener.local_addr()?;
            let mut callbacks = 0;
            let report = run(&address.to_string(), None, None, |attempt| {
                callbacks += 1;
                assert_eq!(attempt.state, State::Connected);
                assert_eq!(attempt.source.unwrap().ip(), address.ip());
                Ok(())
            })?;
            assert!(report.connected && !report.incomplete);
            assert_eq!(callbacks, 1);
            let (mut socket, _) = listener.accept()?;
            socket.set_read_timeout(Some(Duration::from_secs(1)))?;
            assert_eq!(socket.read(&mut [0])?, 0);
        }
        Ok(())
    }

    #[test]
    fn distinguishes_refusal_cancellation_and_missing_attempts() -> Result<()> {
        let socket = socket_with(
            AddressFamily::INET,
            SocketType::STREAM,
            SocketFlags::CLOEXEC,
            None,
        )?;
        bind(
            &socket,
            &SocketAddrV4::new(std::net::Ipv4Addr::LOCALHOST, 0),
        )?;
        let address = SocketAddr::try_from(getsockname(&socket)?)?.to_string();
        let report = run(&address, None, None, |_| Ok(()))?;
        assert!(!report.connected && !report.incomplete);
        assert_eq!(report.attempts[0].state, State::Refused);
        let report = run(&address, Some(Instant::now()), None, |_| unreachable!())?;
        assert!(report.incomplete && report.attempts.is_empty());
        let stop = AtomicBool::new(true);
        assert!(run(&address, None, Some(&stop), |_| unreachable!()).is_err());
        Ok(())
    }
}
