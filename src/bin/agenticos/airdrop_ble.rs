//! 只處理本輪掃描的新廣播，不記錄鄰近裝置的位址或聯絡人雜湊。
use super::*;
use dbus::arg::{PropMap, prop_cast};
use dbus::channel::{BusType, Channel};
use dbus::{Message, Path as BusPath};
use std::collections::HashMap;
use std::time::Instant;

fn advert(mut bytes: &[u8]) -> bool {
    while let [kind, len, rest @ ..] = bytes {
        let Some((v, next)) = rest.split_at_checked(*len as usize) else {
            return false;
        };
        if *kind == 5 {
            return v.len() == 18 && matches!(v[8], 1 | 3);
        }
        bytes = next;
    }
    false
}
fn matches(props: &PropMap) -> bool {
    let Some(data) = props.get("ManufacturerData").and_then(|v| v.0.as_iter()) else {
        return false;
    };
    let mut it = data;
    while let (Some(key), Some(val)) = (it.next(), it.next()) {
        if key.as_u64() != Some(76) {
            continue;
        }
        if let Some(bytes) = val
            .as_iter()
            .and_then(|mut v| v.next())
            .and_then(|v| v.as_iter())
        {
            return advert(
                &bytes
                    .take(256)
                    .filter_map(|n| n.as_u64().map(|v| v as u8))
                    .collect::<Vec<_>>(),
            );
        }
    }
    false
}
pub(super) fn wait() -> Result<()> {
    const BLUE: &str = "org.bluez";
    const ADAPTER: &str = "org.bluez.Adapter1";
    const DEVICE: &str = "org.bluez.Device1";
    const MANAGER: &str = "org.freedesktop.DBus.ObjectManager";
    const PROPS: &str = "org.freedesktop.DBus.Properties";
    const BUS: &str = "org.freedesktop.DBus";
    let bus = Channel::get_private(BusType::System)?;
    let call = |msg: Message| bus.send_with_reply_and_block(msg, Duration::from_secs(4));
    let all = call(Message::new_method_call(BLUE, "/", MANAGER, "GetManagedObjects").unwrap())?;
    let objects: HashMap<BusPath, HashMap<String, PropMap>> = all.read1()?;
    let (path, _) = objects
        .iter()
        .find(|(_, m)| {
            m.get(ADAPTER)
                .is_some_and(|p| prop_cast::<bool>(p, "Powered") == Some(&true))
        })
        .context("請開啟藍牙")?;
    let prefix = format!("{path}/dev_");
    for (iface, event) in [(MANAGER, "InterfacesAdded"), (PROPS, "PropertiesChanged")] {
        let rule = format!("type='signal',sender='org.bluez',interface='{iface}',member='{event}'");
        call(
            Message::new_method_call(BUS, "/org/freedesktop/DBus", BUS, "AddMatch")
                .unwrap()
                .append1(rule),
        )?;
    }
    let request = |method: &'static str| {
        Message::new_method_call(BLUE, path.clone(), ADAPTER, method).unwrap()
    };
    let mut filter = PropMap::new();
    filter.insert(
        "Transport".into(),
        dbus::arg::Variant(Box::new("le".to_owned())),
    );
    filter.insert("DuplicateData".into(), dbus::arg::Variant(Box::new(true)));
    call(request("SetDiscoveryFilter").append1(filter))?;
    call(request("StartDiscovery"))?;
    println!("listening");
    loop {
        bus.read_write(Some(Duration::from_secs(2)))
            .map_err(|_| anyhow::anyhow!("藍牙服務離線"))?;
        while let Some(msg) = bus.pop_message() {
            let seen = match msg.member().as_deref() {
                Some("InterfacesAdded") => msg
                    .read2::<BusPath, HashMap<String, PropMap>>()
                    .is_ok_and(|(p, m)| {
                        p.starts_with(&prefix) && m.get(DEVICE).is_some_and(matches)
                    }),
                Some("PropertiesChanged") if msg.path().is_some_and(|p| p.starts_with(&prefix)) => {
                    msg.read2::<String, PropMap>()
                        .is_ok_and(|(iface, m)| iface == DEVICE && matches(&m))
                }
                _ => false,
            };
            if seen {
                println!("wake");
                return Ok(());
            }
        }
    }
}
pub(super) fn listen() -> Result<()> {
    use std::os::fd::AsRawFd;
    let mut peer: libc::ucred = unsafe { std::mem::zeroed() };
    let mut size = std::mem::size_of_val(&peer) as libc::socklen_t;
    ensure!(
        unsafe {
            libc::getsockopt(
                0,
                libc::SOL_SOCKET,
                libc::SO_PEERCRED,
                (&mut peer as *mut libc::ucred).cast(),
                &mut size,
            )
        } == 0
            && peer.uid == 0
            && peer.pid == unsafe { libc::getppid() },
        "僅供桌面呼叫"
    );
    let dir =
        PathBuf::from(std::env::var_os("HOME").context("缺少家目錄")?).join("Downloads/AirDrop");
    fs::create_dir_all(&dir)?;
    ensure!(dir.symlink_metadata()?.is_dir(), "無效的接收目錄");
    let mut lease = radio_for(true)?;
    let mut cmd = owly(&["receive", "--port", "8770", "--json", "--dir"]);
    cmd.arg(&dir);
    apply_display_name(&mut cmd);
    let mut rx = Session(cmd.stdin(Stdio::piped()).stdout(Stdio::piped()).spawn()?);
    let mut input = rx.0.stdin.take().unwrap();
    let output = rx.0.stdout.take().unwrap();
    let (tx, events) = std::sync::mpsc::sync_channel(8);
    std::thread::spawn(move || {
        for line in BufReader::new(output).lines().map_while(Result::ok) {
            if tx.send(line).is_err() {
                break;
            }
        }
    });
    let mut pending = None;
    let mut until = Instant::now() + Duration::from_secs(45);
    let mut active = None;
    while Instant::now() < until {
        if let Some(l) = lease.as_mut() {
            ensure!(l.session.0.try_wait()?.is_none(), "通道關閉")
        }
        let mut fd = libc::pollfd {
            fd: io::stdin().as_raw_fd(),
            events: libc::POLLIN,
            revents: 0,
        };
        if unsafe { libc::poll(&mut fd, 1, 0) } > 0 {
            let mut line = String::new();
            if io::stdin().read_line(&mut line)? == 0 || line.trim() == "stop" {
                return Ok(());
            }
            if let Some(id) = pending {
                let accept = line.trim() == format!("yes {id}");
                if accept || line.trim() == format!("no {id}") {
                    writeln!(input, "{}", json!({"id":id,"accept":accept}))?;
                    pending = None;
                    if !accept {
                        return Ok(());
                    }
                    active = Some(id);
                    until = Instant::now() + Duration::from_secs(600);
                    println!("receiving");
                }
            }
        }
        match events.recv_timeout(Duration::from_millis(100)) {
            Ok(line) => {
                let msg: Value = serde_json::from_str(&line)?;
                let id = msg["id"].as_u64().unwrap_or(0);
                match msg["event"].as_str() {
                    Some("ready") => println!("ready"),
                    Some("request") => {
                        let items = msg["items"].as_array().context("缺少內容")?;
                        let names = items
                            .iter()
                            .map(|x| safe(x.as_str().unwrap_or("")))
                            .collect::<Vec<_>>()
                            .join("、");
                        let sender = safe(msg["sender"].as_str().unwrap_or(""));
                        let sender = if sender.is_empty() {
                            "?".to_string()
                        } else {
                            sender
                        };
                        if pending.is_some()
                            || active.is_some()
                            || names.is_empty()
                            || names.len() + sender.len() > 1800
                        {
                            writeln!(input, "{}", json!({"id":id,"accept":false}))?;
                        } else {
                            pending = Some(id);
                            until = Instant::now() + Duration::from_secs(15);
                            println!("ask\t{id}\t{sender}\t{}\t{names}", items.len());
                        }
                    }
                    Some("withdrawn") if pending == Some(id) => return Ok(()),
                    Some("received") if active == Some(id) => {
                        println!("saved");
                        return Ok(());
                    }
                    Some("urls") if active == Some(id) => {
                        let mut file = tempfile::Builder::new()
                            .prefix("AirDrop-")
                            .suffix(".txt")
                            .tempfile_in(&dir)?;
                        for link in msg["urls"].as_array().context("無效的連結清單")? {
                            writeln!(file, "{}", safe(link.as_str().context("無效的網址")?))?;
                        }
                        file.keep()?;
                        println!("saved");
                        return Ok(());
                    }
                    Some("failed") => bail!("接收失敗"),
                    _ => {}
                }
            }
            Err(std::sync::mpsc::RecvTimeoutError::Disconnected) => bail!("接收器已停止"),
            _ => {}
        }
    }
    Ok(())
}
#[test]
fn filter_airdrop() {
    let mut b = vec![5, 18, 64];
    b.resize(20, 0);
    b[10] = 3;
    assert!(advert(&b));
    assert!(!advert(&b[..19]));
    b[10] = 1;
    assert!(advert(&b));
    b[10] = 2;
    assert!(!advert(&b));
}
