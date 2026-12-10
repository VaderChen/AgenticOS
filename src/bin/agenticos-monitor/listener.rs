use agenticos::monitor::listener::{self, Profile, SETTINGS};
use agenticos::monitor::services::Manager;
use anyhow::{Context, Result, bail, ensure};
use serde_json::json;
use std::{
    fs::{self, File, OpenOptions},
    io::{self, Read, Write},
    os::unix::fs::{MetadataExt, OpenOptionsExt},
    path::Path,
    process::Command,
};
use zeroize::Zeroizing;

pub const USAGE: &str = "agenticos-monitor listener port ipmi|redfish [PORT]\n\
agenticos-monitor listener configure ipmi BIND_IP USER CLIENT_IP...\n\
agenticos-monitor listener configure redfish BIND_IP USER CERT_PEM KEY_PEM [--allow-power] CLIENT_IP...\n\
agenticos-monitor listener status [ipmi|redfish]\n\
agenticos-monitor listener disable ipmi|redfish\n\
agenticos-monitor listener start\n\
agenticos-monitor listener serve";

const MONITOR: &str = "/usr/local/bin/agenticos-monitor";
const TABLET_SERVICE: &str = "/sbin/tablet-service";

fn busybox_entry(text: &str, tablet: bool) -> Option<String> {
    let direct = format!("{MONITOR} listener serve");
    let registered = format!("{TABLET_SERVICE} agenticos-bmc {direct}");
    if text.lines().any(|line| {
        let mut fields = line.trim().splitn(4, ':');
        if line.trim_start().starts_with('#') || fields.nth(2).map(str::trim) != Some("respawn") {
            return false;
        }
        let Some(command) = fields.next() else {
            return false;
        };
        let words = command.split_ascii_whitespace();
        words.clone().eq(direct.split_ascii_whitespace())
            || words.eq(registered.split_ascii_whitespace())
    }) {
        return None;
    }
    let separator = if text.is_empty() || text.ends_with('\n') {
        ""
    } else {
        "\n"
    };
    let command = if tablet { registered } else { direct };
    Some(format!("{separator}::respawn:{command}\n"))
}

fn install_busybox_entry(inittab: &Path, tablet: bool) -> Result<()> {
    let source = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(inittab)
        .context("無法讀取 BusyBox init 的 /etc/inittab")?;
    let metadata = source.metadata()?;
    ensure!(metadata.is_file(), "/etc/inittab 須為一般檔案");
    let mut text = String::new();
    const LIMIT: u64 = 64 * 1024;
    source.take(LIMIT + 1).read_to_string(&mut text)?;
    ensure!(text.len() as u64 <= LIMIT, "/etc/inittab 超過讀取上限");
    let Some(entry) = busybox_entry(&text, tablet) else {
        return Ok(());
    };
    let directory = inittab.parent().context("找不到 /etc/inittab 的目錄")?;
    let mut staged = tempfile::NamedTempFile::new_in(directory)?;
    staged.as_file().set_permissions(metadata.permissions())?;
    staged.write_all(text.as_bytes())?;
    staged.write_all(entry.as_bytes())?;
    staged.as_file().sync_all()?;
    staged.persist(inittab)?;
    File::open(directory)?.sync_all()?;
    Ok(())
}

fn enable_busybox() -> Result<()> {
    let root = fs::metadata("/")?;
    let init_root = fs::metadata("/proc/1/root")?;
    ensure!(
        root.dev() == init_root.dev() && root.ino() == init_root.ino(),
        "請在 BusyBox init 所屬的系統啟動服務"
    );
    ensure!(
        Path::new(MONITOR).is_file(),
        "找不到已安裝的 agenticos-monitor"
    );
    let lock = OpenOptions::new()
        .read(true)
        .write(true)
        .create(true)
        .truncate(false)
        .custom_flags(libc::O_NOFOLLOW)
        .mode(0o600)
        .open("/run/agenticos-bmc-start.lock")?;
    lock.lock()?;
    install_busybox_entry(
        Path::new("/etc/inittab"),
        Path::new(TABLET_SERVICE).is_file(),
    )?;
    // 保留既有的啟動項目，只通知目前這個系統的 BusyBox init 重新讀取。
    if unsafe { libc::kill(1, libc::SIGHUP) } != 0 {
        return Err(io::Error::last_os_error()).context("無法通知 BusyBox init 啟動管理服務");
    }
    Ok(())
}

fn enable_openrc() -> Result<()> {
    let registered = Command::new("/sbin/rc-update")
        .args(["add", "agenticos-bmc", "default"])
        .status()?;
    ensure!(registered.success(), "無法登錄對外管理連線服務");
    let active = Command::new("/sbin/rc-service")
        .args(["agenticos-bmc", "start"])
        .status()?;
    ensure!(active.success(), "無法啟動對外管理連線服務");
    Ok(())
}

fn enable_supervisor() -> Result<bool> {
    if Path::new("/run/openrc/softlevel").exists()
        && Path::new("/etc/init.d/agenticos-bmc").is_file()
    {
        enable_openrc()?;
    } else if Manager::busybox_running() {
        enable_busybox()?;
    } else {
        return Ok(false);
    }
    Ok(true)
}

pub fn run(args: &[String]) -> Result<()> {
    let args: Vec<_> = args.iter().map(String::as_str).collect();
    let dir = Path::new(SETTINGS);
    match args.as_slice() {
        ["port", protocol, values @ ..] if values.len() <= 1 => {
            let protocol = listener::parse_protocol(protocol)?;
            if let Some(port) = values.first() {
                listener::set_port_at(dir, &protocol, listener::parse_port(port)?)?;
            }
            println!("{}", listener::port_at(dir, &protocol)?);
            Ok(())
        }
        ["configure", name @ "ipmi", bind, username, clients @ ..] => {
            let protocol = listener::parse_protocol(name)?;
            let clients = clients
                .iter()
                .map(|ip| ip.parse())
                .collect::<Result<_, _>>()?;
            let (profile, password) = Profile::ipmi(bind.parse()?, (*username).into(), clients)?;
            let password = Zeroizing::new(password);
            listener::set_profile_at(dir, &protocol, &profile)?;
            println!("{}", *password);
            enable_supervisor()?;
            Ok(())
        }
        [
            "configure",
            name @ "redfish",
            bind,
            username,
            cert,
            key,
            options @ ..,
        ] => {
            let protocol = listener::parse_protocol(name)?;
            let power = options.first() == Some(&"--allow-power");
            let clients = options
                .iter()
                .skip(usize::from(power))
                .map(|ip| ip.parse())
                .collect::<Result<_, _>>()?;
            let (profile, password) = Profile::redfish(
                bind.parse()?,
                (*username).into(),
                clients,
                fs::read_to_string(cert)?,
                fs::read_to_string(key)?,
                power,
            )?;
            let password = Zeroizing::new(password);
            listener::set_profile_at(dir, &protocol, &profile)?;
            println!("{}", *password);
            enable_supervisor()?;
            Ok(())
        }
        ["status", protocol] => {
            let protocol = listener::parse_protocol(protocol)?;
            let health = listener::health::status(protocol.clone())?;
            let profile = match listener::profile_at(dir, &protocol) {
                Ok(profile) => profile
                    .map(|p| json!({"bind":p.bind,"clients":p.clients,"username":p.username})),
                Err(error)
                    if error
                        .downcast_ref::<io::Error>()
                        .is_some_and(|e| e.kind() == io::ErrorKind::PermissionDenied) =>
                {
                    None
                }
                Err(_) if health.state == listener::health::State::ConfigurationError => None,
                Err(error) => return Err(error),
            };
            println!(
                "{}",
                json!({"protocol": protocol,"enabled":health.enabled,"port":health.requested_port,
                    "profile":profile,"configured":health.configured,"state":health.state,
                    "listening_at":health.listening_at,"missing_package":health.missing_package,"scope":health.scope})
            );
            Ok(())
        }
        ["status"] => {
            println!("{}", serde_json::to_string(&listener::health::all()?)?);
            Ok(())
        }
        ["disable", protocol] => {
            listener::remove_profile_at(dir, &listener::parse_protocol(protocol)?)
        }
        ["start"] => {
            ensure!(
                listener::health::all()?
                    .iter()
                    .any(|status| status.configured && status.enabled),
                "請先設定並啟用 IPMI 或 Redfish"
            );
            ensure!(
                enable_supervisor()?,
                "目前的服務管理器請使用 agenticos-monitor listener serve"
            );
            Ok(())
        }
        ["serve"] => listener::serve(dir),
        [] | ["--help"] | ["-h"] => {
            println!("{USAGE}");
            Ok(())
        }
        _ => bail!("{USAGE}"),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn busybox_registration_preserves_other_entries_and_is_idempotent() {
        let root = tempfile::tempdir().unwrap();
        let inittab = root.path().join("inittab");
        let original = "# system service\ntty1::askfirst:/sbin/getty 9600 tty1";
        fs::write(&inittab, original).unwrap();
        install_busybox_entry(&inittab, true).unwrap();
        install_busybox_entry(&inittab, true).unwrap();
        assert_eq!(
            fs::read_to_string(inittab).unwrap(),
            format!(
                "{original}\n::respawn:{TABLET_SERVICE} agenticos-bmc {MONITOR} listener serve\n"
            )
        );
        let direct = format!("::respawn: {MONITOR}  listener serve\n");
        assert!(busybox_entry(&direct, true).is_none());
        assert!(busybox_entry(&format!("#{direct}"), false).is_some());
    }
}
