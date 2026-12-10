use super::{
    Access, Profile,
    sensors::{Temperature, temperatures},
};
use anyhow::{Context, Result, ensure};
use flate2::read::GzDecoder;
use std::{
    collections::HashMap,
    fmt::Write as _,
    fs,
    io::{self, BufRead, BufReader, Write as _},
    net::{Ipv4Addr, SocketAddr},
    os::unix::{
        fs::{PermissionsExt, chown},
        process::CommandExt,
    },
    path::{Path, PathBuf},
    process::{Child, Command, Stdio},
    sync::Arc,
    time::{Duration, Instant},
};
use tempfile::{NamedTempFile, TempDir};
use tokio::{
    net::UdpSocket,
    task::{AbortHandle, JoinSet},
    time::timeout,
};

const USER: &str = "agenticos-bmc-ipmi";
pub(super) const PACKAGE: &str = "openipmi-lanserv";

fn tool_path(name: &str) -> Option<PathBuf> {
    ["/usr/bin", "/usr/sbin"]
        .into_iter()
        .map(|p| Path::new(p).join(name))
        .find(|path| path.is_file())
}

fn executable(name: &str) -> Result<PathBuf> {
    tool_path(name).with_context(|| format!("請安裝 Alpine 的 {PACKAGE} 套件"))
}

pub(super) fn missing_package() -> Option<&'static str> {
    ["ipmi_sim", "sdrcomp"]
        .iter()
        .any(|tool| tool_path(tool).is_none())
        .then_some(PACKAGE)
}

pub(super) fn tools() -> Result<()> {
    executable("ipmi_sim")?;
    executable("sdrcomp")?;
    service_ids()?;
    Ok(())
}

fn service_ids() -> Result<(u32, u32)> {
    let account = fs::read_to_string("/etc/passwd")?;
    let mut fields = account
        .lines()
        .filter_map(|line| line.strip_prefix(USER))
        .find_map(|line| line.strip_prefix(':'))
        .context("缺少 IPMI 專用系統帳號")?
        .split(':')
        .skip(1);
    let uid = fields
        .next()
        .context("IPMI 系統帳號缺少 UID")?
        .parse::<u32>()?;
    let gid = fields
        .next()
        .context("IPMI 系統帳號缺少 GID")?
        .parse::<u32>()?;
    ensure!(uid != 0 && gid != 0, "IPMI 系統帳號需要獨立的非管理員身分");
    Ok((uid, gid))
}

fn android_network_group() -> Option<libc::gid_t> {
    let config = fs::File::open("/proc/config.gz").ok()?;
    BufReader::new(GzDecoder::new(config))
        .lines()
        .map_while(io::Result::ok)
        .any(|line| line == "CONFIG_ANDROID_PARANOID_NETWORK=y")
        .then_some(3003)
}

struct Hardware {
    child: Child,
    directory: TempDir,
    sensors: Vec<Temperature>,
}

impl Drop for Hardware {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}

impl Hardware {
    fn sample(&mut self) -> Result<()> {
        if let Some(status) = self.child.try_wait()? {
            anyhow::bail!("本機 IPMI 服務程序已退出（{status}）");
        }
        for (index, sensor) in self.sensors.iter().enumerate() {
            let path = self.directory.path().join(format!("temp-{index}"));
            if let Some(value) = sensor.read().filter(|v| *v <= 127.0) {
                let value = (value.round() as i16 + 128) as u8;
                if fs::read_to_string(&path)
                    .ok()
                    .is_some_and(|s| s.trim().parse() == Ok(value))
                {
                    continue;
                }
                let mut file = NamedTempFile::new_in(self.directory.path())?;
                file.as_file()
                    .set_permissions(fs::Permissions::from_mode(0o644))?;
                writeln!(file, "{value}")?;
                file.persist(path)?;
            } else if path.exists() {
                fs::remove_file(path)?;
            }
        }
        Ok(())
    }
}

fn launch(
    socket: std::net::UdpSocket,
    username: &str,
    password: &str,
    guid: &str,
) -> Result<Hardware> {
    let port = socket.local_addr()?.port();
    let directory = tempfile::Builder::new()
        .prefix("agenticos-ipmi-")
        .tempdir_in("/run")?;
    let root = directory.path();
    let state = root.join("ipmi_sim/agenticos");
    fs::create_dir_all(&state)?;
    let (uid, gid) = service_ids()?;
    let config = root.join("lan.conf");
    let board = root.join("board.emu");
    let host_power = root.join("host-power");
    // 服務在線期間主機已開機。這個查詢掛鉤只回覆狀態。
    fs::write(&host_power,b"#!/bin/sh\n[ \"$#\" -eq 2 ] && [ \"$1\" = get ] && [ \"$2\" = power ] || exit 1\nprintf 'power:1\\n'\n")?;
    chown(&host_power, None, Some(gid))?;
    fs::set_permissions(&host_power, fs::Permissions::from_mode(0o750))?;
    fs::write(
        &config,
        format!(
            "name \"agenticos\"\nset_working_mc 0x20\nstartlan 1\naddr 127.0.0.1 {port}\npriv_limit user\nguid {guid}\nendlan\nchassis_control \"{}\"\nuser 2 true \"{username}\" \"{password}\" user 4 none\n",
            host_power.display()
        ),
    )?;
    let sensors = temperatures();
    let mut emulation = String::from(
        "mc_setbmc 0x20\nmc_add 0x20 0 no-device-sdrs 0x23 1 0 0x83 0 0 persist_sdr\n",
    );
    let mut definitions = String::new();
    for (index, sensor) in sensors.iter().enumerate() {
        let number = index + 1;
        let path = root.join(format!("temp-{index}"));
        let label: String = sensor
            .label
            .chars()
            .map(|ch| {
                if ch.is_ascii_alphanumeric() || matches!(ch, ' ' | '_' | '-' | '.') {
                    ch
                } else {
                    '_'
                }
            })
            .take(16)
            .collect();
        writeln!(
            emulation,
            "sensor_add 0x20 0 {number} 0x01 0x01 poll 1000 file \"{}\" base=10\nsensor_set_event_support 0x20 0 {number} disable scanning none 000000000000000 000000000000000 000000000000000 000000000000000",
            path.display()
        )?;
        writeln!(
            definitions,
            "sdr type 1\n sensor_owner_id 0x20\n sensor_owner_lun 0\n channel_number 0\n sensor_number {number}\n entity_id system_board\n entity_instance 1\n sensor_type Temperature\n init_scanning true\n init_sensor_type true\n default_sensor_scan_on true\n event_reading_type_code 1\n analog_data_format unsigned\n base_unit degrees_C\n linearization linear\n m 1\n b -128\n r_exp 0\n b_exp 0\n id_string \"{label}\"\nendsdr"
        )?;
    }
    emulation.push_str("mc_enable 0x20\n");
    fs::write(&board, emulation)?;
    if !sensors.is_empty() {
        let sdr = root.join("sensors.sdr");
        fs::write(&sdr, definitions)?;
        let compiled_path = state.join("sdr.20.main");
        let compiled = Command::new(executable("sdrcomp")?)
            .env_clear()
            .arg("-o")
            .arg(&compiled_path)
            .arg(&sdr)
            .status()?;
        ensure!(compiled.success(), "無法建立本機 IPMI 感測器資料表");
        chown(&compiled_path, Some(uid), Some(gid))?;
        fs::set_permissions(compiled_path, fs::Permissions::from_mode(0o600))?;
    }
    for path in [&config, &board] {
        chown(path, None, Some(gid))?;
        fs::set_permissions(path, fs::Permissions::from_mode(0o640))?;
    }
    chown(root, None, Some(gid))?;
    fs::set_permissions(root, fs::Permissions::from_mode(0o750))?;
    for path in [state.parent().expect("IPMI state parent"), state.as_path()] {
        chown(path, Some(uid), Some(gid))?;
    }
    let parent = std::process::id();
    let network_group = android_network_group();
    let mut process = Command::new(executable("ipmi_sim")?);
    process
        .env_clear()
        .args(["-n", "-c"])
        .arg(config)
        .arg("-f")
        .arg(board)
        .arg("-s")
        .arg(root)
        .stdin(Stdio::null())
        .stdout(Stdio::null());
    unsafe {
        process.pre_exec(move || {
            // 此類核心以 AID_INET 授權 AF_INET，服務檔案仍由獨立帳號群組隔離。
            let groups = network_group.as_slice();
            if libc::setgroups(groups.len(), groups.as_ptr()) != 0
                || libc::setgid(gid) != 0
                || libc::setuid(uid) != 0
                || libc::prctl(libc::PR_SET_PDEATHSIG, libc::SIGKILL) != 0
            {
                return Err(io::Error::last_os_error());
            }
            if libc::getppid() as u32 != parent {
                return Err(io::Error::from_raw_os_error(libc::ESRCH));
            }
            Ok(())
        });
    }
    drop(socket);
    Ok(Hardware {
        child: process.spawn()?,
        directory,
        sensors,
    })
}

pub(super) async fn open(
    address: SocketAddr,
    profile: Profile,
) -> Result<impl Future<Output = Result<()>> + Send> {
    let Access::Ipmi { password, guid } = &profile.access else {
        unreachable!()
    };
    let listener = UdpSocket::bind(address).await?;
    let held = std::net::UdpSocket::bind((Ipv4Addr::LOCALHOST, 0))?;
    let backend = held.local_addr()?;
    let mut hardware = launch(held, &profile.username, password, guid)?;
    let probe = UdpSocket::bind((Ipv4Addr::LOCALHOST, 0)).await?;
    let query = [
        6, 0, 0xff, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0, 9, 0x20, 0x18, 0xc8, 0x81, 0, 0x38, 0x8e, 2, 0xb7,
    ];
    let until = Instant::now() + Duration::from_secs(2);
    let mut reply = [0; 256];
    loop {
        hardware.sample()?;
        probe.send_to(&query, backend).await?;
        if let Ok(Ok((length, peer))) =
            timeout(Duration::from_millis(50), probe.recv_from(&mut reply)).await
            && peer == backend
            && length >= 25
            && reply[19] == 0x38
            && reply[20] == 0
            && reply[22] & 0x80 != 0
        {
            break;
        }
        ensure!(Instant::now() < until, "本機 IPMI 後端未就緒");
    }
    Ok(datagrams(listener, profile, backend, hardware))
}

// 公開入口只接受 RMCP+ 的協商與已加密且已驗證的 IPMI 資料。
fn rmcp_plus(data: &[u8]) -> bool {
    if !data.starts_with(&[6, 0, 0xff, 7]) {
        return false;
    }
    if data.get(4..13) == Some(&[0; 9]) {
        return data.get(15).is_some_and(|v| v >> 2 == 6) && data.get(19) == Some(&0x38);
    }
    if data.get(4) != Some(&6) {
        return false;
    }
    match data.get(5) {
        Some(0x10) => {
            data.len() == 48
                && data.get(14..16) == Some(&[32, 0])
                && data.get(24..48)
                    == Some(&[
                        0, 0, 0, 8, 1, 0, 0, 0, 1, 0, 0, 8, 1, 0, 0, 0, 2, 0, 0, 8, 1, 0, 0, 0,
                    ])
        }
        Some(0x12 | 0x14 | 0xc0) => data.len() >= 16,
        _ => false,
    }
}

struct Peer {
    socket: Arc<UdpSocket>,
    reply_task: AbortHandle,
    last_request: Instant,
}

impl Drop for Peer {
    fn drop(&mut self) {
        self.reply_task.abort();
    }
}

async fn datagrams(
    listener: UdpSocket,
    profile: Profile,
    backend: SocketAddr,
    mut hardware: Hardware,
) -> Result<()> {
    let listener = Arc::new(listener);
    let mut tasks = JoinSet::new();
    let mut peers: HashMap<SocketAddr, Peer> = HashMap::new();
    // 保留一個額外位元組，避免把已截斷的超長封包送往 BMC。
    let mut data = [0; 2049];
    let mut updated = Instant::now();
    let mut next_sample = Instant::now();
    loop {
        let packet = timeout(Duration::from_millis(500), listener.recv_from(&mut data)).await;
        if Instant::now() >= next_sample {
            hardware.sample()?;
            next_sample = Instant::now() + Duration::from_secs(2);
        }
        if updated.elapsed() >= Duration::from_secs(5) {
            peers.retain(|_, peer| {
                peer.last_request.elapsed() < Duration::from_secs(60)
                    && !peer.reply_task.is_finished()
            });
            while tasks.try_join_next().is_some() {}
            updated = Instant::now();
        }
        let Ok(packet) = packet else { continue };
        let (length, address) = packet?;
        if length == data.len() || !profile.permits(address) || !rmcp_plus(&data[..length]) {
            continue;
        }
        if !peers.contains_key(&address) && peers.len() < 32 {
            let socket = Arc::new(UdpSocket::bind((Ipv4Addr::LOCALHOST, 0)).await?);
            socket.connect(backend).await?;
            let reply_task =
                tasks.spawn(datagram_replies(socket.clone(), listener.clone(), address));
            peers.insert(
                address,
                Peer {
                    socket,
                    reply_task,
                    last_request: Instant::now(),
                },
            );
        }
        if let Some(peer) = peers.get_mut(&address) {
            peer.last_request = Instant::now();
            let _ = timeout(
                Duration::from_millis(200),
                peer.socket.send(&data[..length]),
            )
            .await;
        }
    }
}

async fn datagram_replies(
    upstream: Arc<UdpSocket>,
    downstream: Arc<UdpSocket>,
    peer: SocketAddr,
) -> io::Result<()> {
    let mut data = [0; 2049];
    loop {
        let length = upstream.recv(&mut data).await?;
        if length < data.len() {
            let _ = timeout(
                Duration::from_millis(200),
                downstream.send_to(&data[..length], peer),
            )
            .await;
        }
    }
}
