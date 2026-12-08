use agenticos::monitor::listener::{self, Profile, SETTINGS};
use anyhow::{Result, bail, ensure};
use serde_json::json;
use std::{fs, io, path::Path, process::Command};
use zeroize::Zeroizing;

pub const USAGE: &str = "agenticos-monitor listener port ipmi|redfish [PORT]\n\
agenticos-monitor listener configure ipmi BIND_IP USER CLIENT_IP...\n\
agenticos-monitor listener configure redfish BIND_IP USER CERT_PEM KEY_PEM [--allow-power] CLIENT_IP...\n\
agenticos-monitor listener status [ipmi|redfish]\n\
agenticos-monitor listener disable ipmi|redfish\n\
agenticos-monitor listener serve";

fn enable_openrc() -> Result<()> {
    if !Path::new("/run/openrc/softlevel").exists()
        || !Path::new("/etc/init.d/agenticos-bmc").is_file()
    {
        return Ok(());
    }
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
            enable_openrc()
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
            enable_openrc()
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
                    "profile":profile,"configured":health.configured,"state":health.state,"listening_at":health.listening_at})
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
        ["serve"] => listener::serve(dir),
        [] | ["--help"] | ["-h"] => {
            println!("{USAGE}");
            Ok(())
        }
        _ => bail!("{USAGE}"),
    }
}
