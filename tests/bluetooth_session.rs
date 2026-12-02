//! 使用獨立 D-Bus 與可控制的 BlueZ 測試裝置，走正式執行檔及配對代理的非同步回呼。
#![cfg(target_os = "linux")]
use dbus::arg::{PropMap, RefArg, Variant};
use dbus::channel::Channel;
use dbus::{Message, Path};
use std::collections::BTreeMap;
use std::io::{BufRead, BufReader, Write};
use std::process::{Child, Command, Stdio};
use std::sync::mpsc::{self, Receiver};
use std::time::Duration;

const ADAPTER: &str = "/org/bluez/hci0";
const DEVICE: &str = "/org/bluez/hci0/dev_10_20_30_40_50_60";
const DEVICE_IF: &str = "org.bluez.Device1";
const ADAPTER_IF: &str = "org.bluez.Adapter1";
const DELAY: Duration = Duration::from_secs(6);
struct Process(Child);
impl Drop for Process {
    fn drop(&mut self) {
        let _ = self.0.kill();
        let _ = self.0.wait();
    }
}
fn property<T: RefArg + 'static>(v: T) -> Variant<Box<dyn RefArg>> {
    Variant(Box::new(v))
}
#[derive(Default)]
struct Radio {
    scan: bool,
    power: bool,
    paired: bool,
    connected: bool,
    trusted: bool,
    removed: bool,
    attempts: u32,
}
impl Radio {
    fn objects(&self) -> BTreeMap<Path<'static>, BTreeMap<String, PropMap>> {
        let a = PropMap::from([
            ("Alias".into(), property("測試控制器".to_string())),
            ("Powered".into(), property(self.power)),
            ("Discovering".into(), property(self.scan)),
        ]);
        let mut tree = BTreeMap::from([(
            Path::new(ADAPTER).unwrap(),
            BTreeMap::from([(ADAPTER_IF.into(), a)]),
        )]);
        if !self.removed {
            let d = PropMap::from([
                ("Alias".into(), property("測試\t鍵盤".to_string())),
                ("Adapter".into(), property(Path::new(ADAPTER).unwrap())),
                ("Paired".into(), property(self.paired)),
                ("Connected".into(), property(self.connected)),
                ("Trusted".into(), property(self.trusted)),
                ("Icon".into(), property("input-keyboard".to_string())),
            ]);
            tree.insert(
                Path::new(DEVICE).unwrap(),
                BTreeMap::from([(DEVICE_IF.into(), d)]),
            );
        }
        tree
    }
    fn respond(&mut self, c: &Channel, m: &Message) -> Message {
        let method = m.member().unwrap().to_string();
        match &*method {
            "GetManagedObjects" => return m.method_return().append1(self.objects()),
            "RegisterAgent" => {
                let (_, capability) = m.read2::<Path, String>().unwrap();
                assert_eq!(capability, "KeyboardDisplay");
            }
            "StartDiscovery" => {
                self.scan = true;
                self.removed = false;
            }
            "StopDiscovery" => self.scan = false,
            "Connect" => self.connected = true,
            "Disconnect" => self.connected = false,
            "RemoveDevice" => {
                assert_eq!(&*m.read1::<Path>().unwrap(), DEVICE);
                self.removed = true;
                self.paired = false;
                self.trusted = false;
            }
            "Set" => {
                let (_, k, value) = m.read3::<String, String, Variant<bool>>().unwrap();
                match &*k {
                    "Powered" => self.power = value.0,
                    "Trusted" => self.trusted = value.0,
                    _ => panic!("未知屬性"),
                }
            }
            "Pair" => {
                self.attempts += 1;
                let device = Path::new(DEVICE).unwrap();
                let request = |f| {
                    Message::new_method_call(
                        m.sender().unwrap(),
                        "/org/agenticos/BluetoothAgent",
                        "org.bluez.Agent1",
                        f,
                    )
                    .unwrap()
                };
                let prompt = match self.attempts {
                    1 => request("RequestConfirmation").append2(device, 345u32),
                    2 => request("RequestPinCode").append1(device),
                    _ => {
                        c.send_with_reply_and_block(
                            request("DisplayPasskey").append3(device.clone(), 7654u32, 0u16),
                            DELAY,
                        )
                        .unwrap();
                        request("RequestPasskey").append1(device)
                    }
                };
                let answer = c.send_with_reply_and_block(prompt, DELAY);
                if self.attempts == 1 {
                    assert_eq!(answer.unwrap_err().name(), Some("org.bluez.Error.Rejected"));
                    return m.error(
                        &"org.bluez.Error.AuthenticationRejected".into(),
                        c"rejected",
                    );
                }
                if self.attempts == 2 {
                    assert_eq!(answer.unwrap().read1::<String>().unwrap(), "legacy7")
                } else {
                    assert_eq!(answer.unwrap().read1::<u32>().unwrap(), 709)
                }
                self.paired = true;
            }
            "CancelPairing" => (),
            _ => panic!("意外的 BlueZ 方法 {method}"),
        }
        m.method_return()
    }
}
fn expect(rx: &Receiver<String>, prefix: &str) -> String {
    loop {
        let s = rx.recv_timeout(DELAY).expect("讀取藍牙事件逾時");
        if s.starts_with(prefix) {
            return s;
        }
    }
}
fn test_bus() -> (Process, String, Channel) {
    let mut daemon = Process(
        Command::new("dbus-daemon")
            .args(["--session", "--nofork", "--print-address=1"])
            .stdout(Stdio::piped())
            .spawn()
            .unwrap(),
    );
    let addr = BufReader::new(daemon.0.stdout.take().unwrap())
        .lines()
        .next()
        .unwrap()
        .unwrap();
    let mut bus = Channel::open_private(&addr).unwrap();
    bus.register().unwrap();
    let m = Message::new_method_call(
        "org.freedesktop.DBus",
        "/org/freedesktop/DBus",
        "org.freedesktop.DBus",
        "RequestName",
    )
    .unwrap()
    .append2("org.bluez", 0u32);
    assert_eq!(
        bus.send_with_reply_and_block(m, DELAY)
            .unwrap()
            .read1::<u32>()
            .unwrap(),
        1
    );
    (daemon, addr, bus)
}
#[test]
fn bluez_pairing_and_device_lifecycle() {
    if Command::new("dbus-daemon")
        .arg("--version")
        .output()
        .is_err()
    {
        eprintln!("此環境缺少 dbus-daemon，略過獨立匯流排測試");
        return;
    }
    let (_daemon, addr, bus) = test_bus();
    let fake = std::thread::spawn(move || {
        let mut radio = Radio::default();
        let mut stop_reply = None;
        while let Ok(Some(m)) = bus.blocking_pop_message(DELAY * 2) {
            if m.msg_type() == dbus::MessageType::MethodCall {
                let reply = radio.respond(&bus, &m);
                if m.member().as_deref() == Some("StopDiscovery") {
                    // 控制器先通知狀態改變，再於同步讀取清單時送回停止確認。
                    stop_reply = Some(reply);
                    let changed = Message::new_signal(
                        ADAPTER,
                        "org.freedesktop.DBus.Properties",
                        "PropertiesChanged",
                    )
                    .unwrap()
                    .append3(
                        ADAPTER_IF,
                        PropMap::from([("Discovering".into(), property(false))]),
                        Vec::<String>::new(),
                    );
                    bus.send(changed).unwrap();
                    continue;
                }
                if m.member().as_deref() == Some("GetManagedObjects")
                    && let Some(stop) = stop_reply.take()
                {
                    bus.send(stop).unwrap();
                }
                let _ = bus.send(reply);
                if radio.removed
                    && radio.attempts == 3
                    && m.member().as_deref() == Some("GetManagedObjects")
                {
                    bus.flush();
                    break;
                }
            }
        }
    });
    let path = std::env::var_os("AOS_TEST_BLUETOOTH_BINARY")
        .unwrap_or_else(|| env!("CARGO_BIN_EXE_agenticos-bluetooth").into());
    let mut app = Process(
        Command::new(path)
            .arg("--ui")
            .env("DBUS_SYSTEM_BUS_ADDRESS", &addr)
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .spawn()
            .unwrap(),
    );
    let mut input = app.0.stdin.take().unwrap();
    let output = app.0.stdout.take().unwrap();
    let (tx, rx) = mpsc::channel();
    std::thread::spawn(move || {
        for line in BufReader::new(output).lines().map_while(Result::ok) {
            if tx.send(line).is_err() {
                break;
            }
        }
    });
    let mut send = |s: &str| {
        writeln!(input, "{s}").unwrap();
        input.flush().unwrap();
    };
    expect(&rx, "adapter\t1\t0\t0\t測試控制器");
    expect(
        &rx,
        &format!("device\t{DEVICE}\t0\t0\t0\tkeyboard\t測試 鍵盤"),
    );
    send("power\ton");
    expect(&rx, "result\tpower\tok");
    expect(&rx, "adapter\t1\t1\t0");
    send("scan");
    expect(&rx, "result\tscan\tok");
    expect(&rx, "adapter\t1\t1\t1");
    send("stop");
    expect(&rx, "result\tstop\tok");
    expect(&rx, "adapter\t1\t1\t0");
    send(&format!("pair\t{DEVICE}"));
    let p = expect(&rx, "prompt\t");
    let f: Vec<_> = p.split('\t').collect();
    assert_eq!(&f[2..], ["confirm", DEVICE, "000345"]);
    send("reply\t99\taccept");
    expect(&rx, "result\treply\terror\tnot_found");
    send(&format!("reply\t{}\treject", f[1]));
    expect(&rx, "result\tpair\terror\trejected");
    send(&format!("pair\t{DEVICE}"));
    let p = expect(&rx, "prompt\t");
    let f: Vec<_> = p.split('\t').collect();
    assert_eq!(&f[2..], ["pin", DEVICE, ""]);
    send(&format!("reply\t{}\taccept\tlegacy7", f[1]));
    expect(&rx, "result\tpair\tok");
    expect(&rx, &format!("device\t{DEVICE}\t1\t0\t1"));
    send(&format!("connect\t{DEVICE}"));
    expect(&rx, "result\tconnect\tok");
    expect(&rx, &format!("device\t{DEVICE}\t1\t1\t1"));
    send(&format!("disconnect\t{DEVICE}"));
    expect(&rx, "result\tdisconnect\tok");
    expect(&rx, &format!("device\t{DEVICE}\t1\t0\t1"));
    send(&format!("forget\t{DEVICE}"));
    expect(&rx, "result\tforget\tok");
    expect(&rx, "begin");
    expect(&rx, "end");
    send("scan");
    expect(&rx, &format!("device\t{DEVICE}\t0\t0\t0"));
    send(&format!("pair\t{DEVICE}"));
    let p = expect(&rx, "prompt\t");
    assert!(p.ends_with(&format!("\tdisplay\t{DEVICE}\t007654")));
    let p = expect(&rx, "prompt\t");
    let f: Vec<_> = p.split('\t').collect();
    assert_eq!(&f[2..], ["passkey", DEVICE, ""]);
    send(&format!("reply\t{}\taccept\t9999999", f[1]));
    expect(&rx, "result\treply\terror\tinvalid");
    send(&format!("reply\t{}\taccept\t000709", f[1]));
    expect(&rx, "result\tpair\tok");
    expect(&rx, &format!("device\t{DEVICE}\t1\t0\t1"));
    send(&format!("forget\t{DEVICE}"));
    expect(&rx, "result\tforget\tok");
    expect(&rx, "end");
    fake.join().unwrap();
    drop(input);
    assert!(app.0.wait().unwrap().success());
}

#[test]
fn devices_arrive_while_discovery_is_still_running() {
    if Command::new("dbus-daemon")
        .arg("--version")
        .output()
        .is_err()
    {
        return;
    }
    let (_daemon, addr, bus) = test_bus();
    let second = "/org/bluez/hci0/dev_20_30_40_50_60_70";
    let fake = std::thread::spawn(move || {
        let mut radio = Radio {
            power: true,
            removed: true,
            ..Default::default()
        };
        let mut snapshots = 0;
        let mut refresh = None;
        let add = |id: &str, name: &str| {
            let fields = PropMap::from([
                ("Adapter".into(), property(Path::new(ADAPTER).unwrap())),
                ("Alias".into(), property(name.to_owned())),
            ]);
            Message::new_signal("/", "org.freedesktop.DBus.ObjectManager", "InterfacesAdded")
                .unwrap()
                .append2(
                    Path::new(id).unwrap(),
                    BTreeMap::from([(DEVICE_IF.to_owned(), fields)]),
                )
        };
        while let Some(m) = bus.blocking_pop_message(DELAY).unwrap() {
            if m.msg_type() != dbus::MessageType::MethodCall {
                continue;
            }
            match m.member().as_deref().unwrap() {
                "GetManagedObjects" => {
                    snapshots += 1;
                    if snapshots == 1 {
                        bus.send(m.method_return().append1(radio.objects()))
                            .unwrap();
                    } else {
                        assert!(radio.scan && refresh.is_none());
                        refresh = Some(m.method_return());
                        bus.send(add(DEVICE, "第一台")).unwrap();
                        bus.send(add(DEVICE, "第一台")).unwrap();
                    }
                }
                "StartDiscovery" => {
                    radio.scan = true;
                    bus.send(m.method_return()).unwrap();
                }
                "Connect" => {
                    assert!(radio.scan);
                    bus.send(m.method_return()).unwrap();
                    bus.send(
                        Message::new_signal(
                            DEVICE,
                            "org.freedesktop.DBus.Properties",
                            "PropertiesChanged",
                        )
                        .unwrap()
                        .append3(
                            DEVICE_IF,
                            PropMap::from([
                                ("Connected".into(), property(true)),
                                ("Alias".into(), property("鍵盤".to_owned())),
                            ]),
                            Vec::<String>::new(),
                        ),
                    )
                    .unwrap();
                    bus.send(add(second, "第二台")).unwrap();
                }
                "StopDiscovery" => {
                    bus.send(m.method_return()).unwrap();
                    bus.send(
                        Message::new_signal(
                            "/",
                            "org.freedesktop.DBus.ObjectManager",
                            "InterfacesRemoved",
                        )
                        .unwrap()
                        .append2(Path::new(second).unwrap(), vec![DEVICE_IF]),
                    )
                    .unwrap();
                    radio.scan = false;
                    radio.removed = false;
                    radio.connected = true;
                    bus.send(refresh.take().unwrap().append1(radio.objects()))
                        .unwrap();
                    bus.flush();
                    return snapshots;
                }
                other => panic!("未預期的查詢 {other}"),
            }
        }
        panic!("沒有收到停止搜尋")
    });
    let exe = std::env::var_os("AOS_TEST_BLUETOOTH_BINARY")
        .unwrap_or_else(|| env!("CARGO_BIN_EXE_agenticos-bluetooth").into());
    let mut app = Process(
        Command::new(exe)
            .arg("--ui")
            .env("DBUS_SYSTEM_BUS_ADDRESS", addr)
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .spawn()
            .unwrap(),
    );
    let mut input = app.0.stdin.take().unwrap();
    let (tx, rx) = mpsc::channel();
    let output = app.0.stdout.take().unwrap();
    std::thread::spawn(move || {
        for s in BufReader::new(output).lines().map_while(Result::ok) {
            if tx.send(s).is_err() {
                break;
            }
        }
    });
    expect(&rx, "end");
    writeln!(input, "watch").unwrap();
    expect(&rx, "result\twatch\tok");
    writeln!(input, "scan").unwrap();
    expect(&rx, "result\tscan\tok");
    writeln!(input, "refresh").unwrap();
    let first = expect(&rx, "upsert\t");
    assert!(first.contains(DEVICE) && first.ends_with("第一台"));
    // 第二台要在用戶端已經使用第一台後才會發布，無法用整批結果通過這個測試。
    writeln!(input, "connect\t{DEVICE}").unwrap();
    expect(&rx, "result\tconnect\tok");
    assert!(expect(&rx, "upsert\t").ends_with("\t0\t1\t0\tgeneric\t鍵盤"));
    assert!(expect(&rx, "upsert\t").ends_with("第二台"));
    writeln!(input, "stop").unwrap();
    expect(&rx, "result\tstop\tok");
    assert_eq!(expect(&rx, "remove\t"), format!("remove\t{second}"));
    expect(&rx, "result\trefresh\tok");
    assert_eq!(fake.join().unwrap(), 2);
    drop(input);
    assert!(app.0.wait().unwrap().success());
}
