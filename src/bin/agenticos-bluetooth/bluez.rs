//! BlueZ Adapter1、Device1 與 Agent1 後端。所有代碼與裝置路徑只在此處解析。
use super::protocol::{self, Action, Adapter, Device, Snapshot};
use anyhow::{Result, anyhow, bail};
use dbus::arg::{PropMap, Variant, prop_cast};
use dbus::channel::{BusType, Channel};
use dbus::{Message, MessageType, Path};
use std::collections::BTreeMap;
use std::io::{self, Read, Write};
use std::os::fd::AsRawFd;
use std::os::unix::net::UnixStream;
use std::time::{Duration, Instant};

type Objects = BTreeMap<Path<'static>, BTreeMap<String, PropMap>>;
const BLUEZ: &str = "org.bluez";
const ADAPTER: &str = "org.bluez.Adapter1";
const DEVICE: &str = "org.bluez.Device1";
const MANAGER: &str = "org.bluez.AgentManager1";
const AGENT: &str = "org.bluez.Agent1";
const ENDPOINT: &str = "/org/agenticos/BluetoothAgent";
const DBUS: &str = "org.freedesktop.DBus";
const PROPS: &str = "org.freedesktop.DBus.Properties";
const OBJECTS: &str = "org.freedesktop.DBus.ObjectManager";
const GATEWAY: &str = "/run/agenticos-bluetooth/guest.sock";
const CALL_TIMEOUT: Duration = Duration::from_secs(4);

fn call(bus: &str, path: &str, iface: &str, method: &str) -> Message {
    Message::new_method_call(bus, path, iface, method).expect("已驗證的 D-Bus 名稱")
}
fn rejected(m: &Message) -> Message {
    m.error(&"org.bluez.Error.Rejected".into(), c"配對請求已拒絕")
}
fn remote_error(name: &str) -> &'static str {
    match name.rsplit('.').next().unwrap_or_default() {
        "NotReady" => "not_ready",
        "UnknownObject" | "DoesNotExist" => "not_found",
        "ServiceUnknown" | "NameHasNoOwner" | "Disconnected" => "unavailable",
        "NotSupported" | "UnknownMethod" => "not_supported",
        "NotAuthorized" | "AccessDenied" => "not_authorized",
        "AuthenticationFailed" => "auth_failed",
        "Rejected" | "AuthenticationRejected" => "rejected",
        "Canceled" | "AuthenticationCanceled" => "canceled",
        "NoReply" | "Timeout" | "AuthenticationTimeout" => "timeout",
        "InProgress" => "busy",
        "InvalidArguments" | "InvalidArgs" => "invalid",
        _ => "failed",
    }
}
fn icon(value: &str) -> &'static str {
    match value {
        "input-keyboard" => "keyboard",
        "input-mouse" | "input-tablet" | "input-touchpad" => "mouse",
        "input-gaming" => "gamepad",
        "audio-headset" | "audio-headphones" => "headset",
        "audio-card" | "audio-speakers" => "speaker",
        "phone" | "modem" => "phone",
        "computer" => "computer",
        _ => "generic",
    }
}
fn label(props: &PropMap, key: &str) -> String {
    prop_cast::<String>(props, key).cloned().unwrap_or_default()
}
fn flag(props: &PropMap, key: &str) -> bool {
    props
        .get(key)
        .and_then(|v| v.0.as_i64())
        .unwrap_or_default()
        != 0
}
fn device_row(path: &Path<'_>, props: &PropMap, adapter: &str) -> Option<Device> {
    if adapter.is_empty() || props.get("Adapter")?.0.as_str()? != adapter {
        return None;
    }
    let mut name = label(props, "Alias");
    if name.is_empty() {
        name = label(props, "Address");
    }
    Some(Device {
        id: path.to_string(),
        name,
        paired: flag(props, "Paired"),
        connected: flag(props, "Connected"),
        trusted: flag(props, "Trusted"),
        icon: icon(&label(props, "Icon")),
    })
}

// 隔離客體用實際匯出的 Adapter1 判斷開機完成。先訂閱再查目前狀態，
// 因此不論 BlueZ 先啟動或稍後才登記控制器，都不會遺漏通知。
pub fn wait_controller(power_off: bool) -> Result<()> {
    let bus = Channel::get_private(BusType::System)?;
    let rule = "type='signal',sender='org.bluez',interface='org.freedesktop.DBus.ObjectManager',member='InterfacesAdded'";
    bus.send_with_reply_and_block(
        call(DBUS, "/org/freedesktop/DBus", DBUS, "AddMatch").append1(rule),
        CALL_TIMEOUT,
    )?;
    let deadline = Instant::now() + Duration::from_secs(40);
    loop {
        let mut query = call(BLUEZ, "/", OBJECTS, "GetManagedObjects");
        query.set_auto_start(false);
        if let Ok(reply) = bus.send_with_reply_and_block(query, CALL_TIMEOUT)
            && let Some((path, _)) = reply
                .read1::<Objects>()?
                .into_iter()
                .find(|(_, interfaces)| interfaces.contains_key(ADAPTER))
        {
            if power_off {
                bus.send_with_reply_and_block(
                    call(BLUEZ, &path, PROPS, "Set").append3(ADAPTER, "Powered", Variant(false)),
                    CALL_TIMEOUT,
                )?;
            }
            return Ok(());
        }
        loop {
            let remaining = deadline.saturating_duration_since(Instant::now());
            if remaining.is_zero() {
                bail!("等候 BlueZ 控制器逾時");
            }
            let Some(msg) = bus.blocking_pop_message(remaining.min(CALL_TIMEOUT))? else {
                break;
            };
            if msg.interface().as_deref() == Some(OBJECTS)
                && msg.member().as_deref() == Some("InterfacesAdded")
                && msg
                    .read2::<Path, BTreeMap<String, PropMap>>()
                    .is_ok_and(|(_, interfaces)| interfaces.contains_key(ADAPTER))
            {
                break;
            }
        }
    }
}

struct ReadRequest {
    device: Option<Path<'static>>,
    requested: bool,
    deadline: Instant,
}
struct Operation {
    serial: u32,
    verb: &'static str,
    device: String,
    deadline: Instant,
    trusting: bool,
}
struct Challenge {
    token: u32,
    kind: &'static str,
    device: String,
    request: Option<Message>,
    deadline: Instant,
}
struct Session {
    bus: Channel,
    owner: String,
    adapter: String,
    state: Snapshot,
    agent: bool,
    watching: bool,
    reads: BTreeMap<u32, ReadRequest>,
    scan_owned: bool,
    stop_at: Option<Instant>,
    dirty_at: Option<Instant>,
    op: Option<Operation>,
    challenge: Option<Challenge>,
    sequence: u32,
}

impl Session {
    fn new() -> Result<Self> {
        let mut bus = Channel::get_private(BusType::System)?;
        bus.set_watch_enabled(true);
        for rule in [
            "type='signal',sender='org.bluez',interface='org.freedesktop.DBus.ObjectManager'",
            "type='signal',sender='org.bluez',interface='org.freedesktop.DBus.Properties',arg0='org.bluez.Adapter1'",
            "type='signal',sender='org.bluez',interface='org.freedesktop.DBus.Properties',arg0='org.bluez.Device1'",
            "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.bluez'",
        ] {
            bus.send_with_reply_and_block(
                call(DBUS, "/org/freedesktop/DBus", DBUS, "AddMatch").append1(rule),
                CALL_TIMEOUT,
            )?;
        }
        let mut s = Self {
            bus,
            owner: String::new(),
            adapter: String::new(),
            state: Snapshot::default(),
            agent: false,
            watching: false,
            reads: BTreeMap::new(),
            scan_owned: false,
            stop_at: None,
            dirty_at: None,
            op: None,
            challenge: None,
            sequence: 0,
        };
        s.identify();
        let _ = s.read_state();
        Ok(s)
    }
    fn identify(&mut self) {
        self.owner = self
            .bus
            .send_with_reply_and_block(
                call(DBUS, "/org/freedesktop/DBus", DBUS, "GetNameOwner").append1(BLUEZ),
                CALL_TIMEOUT,
            )
            .ok()
            .and_then(|m| m.read1::<String>().ok())
            .unwrap_or_default();
    }
    fn read_state(&mut self) -> Result<()> {
        if self.owner.is_empty() {
            self.state = Snapshot::default();
            self.adapter.clear();
            return Ok(());
        }
        let response = self.bus.send_with_reply_and_block(
            call(&self.owner, "/", OBJECTS, "GetManagedObjects"),
            CALL_TIMEOUT,
        )?;
        self.apply_objects(response.read1::<Objects>()?);
        Ok(())
    }
    fn apply_objects(&mut self, objects: Objects) {
        // 先延用使用中的控制器，新工作階段優先選擇已供電的控制器。
        let adapter = objects
            .iter()
            .filter_map(|(p, ifaces)| Some((p, ifaces.get(ADAPTER)?)))
            .min_by_key(|(p, props)| (p.to_string() != self.adapter, !flag(props, "Powered")));
        let mut state = Snapshot::default();
        if let Some((path, props)) = adapter {
            if self.adapter != path.as_ref() || !flag(props, "Discovering") {
                self.scan_owned = false;
                self.stop_at = None;
            }
            self.adapter = path.to_string();
            state.adapter = Some(Adapter {
                name: label(props, "Alias"),
                powered: flag(props, "Powered"),
                discovering: flag(props, "Discovering"),
            });
            for (path, ifaces) in &objects {
                let Some(props) = ifaces.get(DEVICE) else {
                    continue;
                };
                if let Some(row) = device_row(path, props, &self.adapter) {
                    state.devices.push(row);
                }
            }
        } else {
            self.adapter.clear();
            self.scan_owned = false;
            self.stop_at = None;
        }
        self.state = state;
    }
    fn refresh(&mut self) -> std::result::Result<(), &'static str> {
        self.dirty_at = None;
        self.read_state().map_err(|_| "unavailable")?;
        self.state.emit();
        Ok(())
    }
    fn read_async(
        &mut self,
        device: Option<Path<'static>>,
        requested: bool,
    ) -> std::result::Result<(), &'static str> {
        if self.owner.is_empty() {
            return Err("unavailable");
        }
        if let Some(r) = self.reads.values_mut().find(|r| r.device == device) {
            r.requested |= requested;
            return Ok(());
        }
        let msg = match &device {
            Some(p) => call(&self.owner, p, PROPS, "GetAll").append1(DEVICE),
            None => call(&self.owner, "/", OBJECTS, "GetManagedObjects"),
        };
        let serial = self.bus.send(msg).map_err(|_| "unavailable")?;
        self.reads.insert(
            serial,
            ReadRequest {
                device,
                requested,
                deadline: Instant::now() + CALL_TIMEOUT,
            },
        );
        Ok(())
    }
    fn read_reply(&mut self, mut msg: Message, request: ReadRequest) {
        let result = msg
            .as_result()
            .map(|_| ())
            .map_err(|e| remote_error(e.name().unwrap_or_default()));
        let outcome = match (request.device, result) {
            (None, Ok(())) => msg
                .read1::<Objects>()
                .map(|o| {
                    self.apply_objects(o);
                    self.state.emit();
                })
                .map_err(|_| "invalid"),
            (Some(p), Ok(())) => msg
                .read1::<PropMap>()
                .map(|props| match device_row(&p, &props, &self.adapter) {
                    Some(row) => self.upsert(row),
                    None => self.remove(&p),
                })
                .map_err(|_| "invalid"),
            (Some(p), Err("not_found")) => {
                self.remove(&p);
                Ok(())
            }
            (_, Err(code)) => Err(code),
        };
        if request.requested || outcome.is_err() {
            protocol::result("refresh", outcome);
        }
    }
    fn mark_changed(&mut self) {
        self.dirty_at
            .get_or_insert_with(|| Instant::now() + Duration::from_millis(180));
    }
    fn upsert(&mut self, row: Device) {
        if let Some(previous) = self.state.devices.iter_mut().find(|d| d.id == row.id) {
            if *previous != row {
                row.emit("upsert");
                *previous = row;
            }
        } else {
            row.emit("upsert");
            self.state.devices.push(row);
        }
    }
    fn remove(&mut self, id: &str) {
        self.reads.retain(|_, q| q.device.as_deref() != Some(id));
        if let Some(i) = self.state.devices.iter().position(|d| d.id == id) {
            self.state.devices.swap_remove(i);
            protocol::removed(id);
        }
    }
    fn device_changed(&mut self, path: &Path<'_>, props: PropMap, invalid: Vec<String>) {
        const FIELDS: [&str; 7] = [
            "Alias",
            "Address",
            "Paired",
            "Connected",
            "Trusted",
            "Icon",
            "Adapter",
        ];
        let invalidated = invalid.iter().any(|k| FIELDS.contains(&k.as_str()));
        if !invalidated && !props.keys().any(|k| FIELDS.contains(&k.as_str())) {
            return;
        }
        let row = self.state.devices.iter().find(|d| d.id == path.as_ref());
        if let Some(entry) = row
            && !invalidated
            && !props.contains_key("Adapter")
            && !props.contains_key("Address")
            && !(props.contains_key("Alias") && label(&props, "Alias").is_empty())
        {
            let mut next = entry.clone();
            if props.contains_key("Alias") {
                next.name = label(&props, "Alias");
            }
            if props.contains_key("Paired") {
                next.paired = flag(&props, "Paired");
            }
            if props.contains_key("Connected") {
                next.connected = flag(&props, "Connected");
            }
            if props.contains_key("Trusted") {
                next.trusted = flag(&props, "Trusted");
            }
            if props.contains_key("Icon") {
                next.icon = icon(&label(&props, "Icon"));
            }
            self.upsert(next);
        } else {
            // 查證單一裝置時仍繼續接收其他裝置與配對事件。
            if self
                .read_async(Some(path.clone().into_static()), false)
                .is_err()
            {
                self.mark_changed();
            }
        }
    }
    fn on_bluez_signal(&mut self, m: &Message) {
        match (m.interface().as_deref(), m.member().as_deref()) {
            (Some(OBJECTS), Some("InterfacesAdded")) => {
                let Ok((path, interfaces)) = m.read2::<Path, BTreeMap<String, PropMap>>() else {
                    return;
                };
                if interfaces.contains_key(ADAPTER) {
                    self.mark_changed();
                }
                if let Some(row) = interfaces
                    .get(DEVICE)
                    .and_then(|p| device_row(&path, p, &self.adapter))
                {
                    self.upsert(row);
                }
            }
            (Some(OBJECTS), Some("InterfacesRemoved")) => {
                let Ok((path, interfaces)) = m.read2::<Path, Vec<String>>() else {
                    return;
                };
                if interfaces.iter().any(|i| i == DEVICE) {
                    self.remove(&path);
                }
                if path.as_ref() == self.adapter && interfaces.iter().any(|i| i == ADAPTER) {
                    self.mark_changed();
                }
            }
            (Some(PROPS), Some("PropertiesChanged")) => {
                let Some(path) = m.path() else { return };
                let Ok((iface, props, invalid)) = m.read3::<String, PropMap, Vec<String>>() else {
                    return;
                };
                if iface == DEVICE {
                    self.device_changed(&path, props, invalid);
                } else if iface == ADAPTER && path.as_ref() == self.adapter {
                    if invalid
                        .iter()
                        .any(|s| matches!(s.as_str(), "Alias" | "Powered" | "Discovering"))
                    {
                        self.mark_changed();
                    } else if let Some(a) = &mut self.state.adapter {
                        if props.contains_key("Alias") {
                            a.name = label(&props, "Alias");
                        }
                        if props.contains_key("Powered") {
                            a.powered = flag(&props, "Powered");
                        }
                        if props.contains_key("Discovering") {
                            a.discovering = flag(&props, "Discovering");
                            if !a.discovering {
                                self.scan_owned = false;
                                self.stop_at = None;
                            }
                        }
                        if props
                            .keys()
                            .any(|s| matches!(s.as_str(), "Alias" | "Powered" | "Discovering"))
                        {
                            self.state.emit_adapter();
                        }
                    }
                }
            }
            _ => (),
        }
    }
    fn register(&mut self) -> std::result::Result<(), &'static str> {
        if self.agent {
            return Ok(());
        }
        let m = call(&self.owner, "/org/bluez", MANAGER, "RegisterAgent")
            .append2(Path::new(ENDPOINT).unwrap(), "KeyboardDisplay");
        self.bus
            .send_with_reply_and_block(m, CALL_TIMEOUT)
            .map_err(|e| remote_error(e.name().unwrap_or_default()))?;
        self.agent = true;
        Ok(())
    }
    fn device(&self, id: &str) -> std::result::Result<&Device, &'static str> {
        self.state
            .devices
            .iter()
            .find(|d| d.id == id)
            .ok_or("not_found")
    }
    fn begin(
        &mut self,
        verb: &'static str,
        id: &str,
        msg: Message,
    ) -> std::result::Result<(), &'static str> {
        let serial = self.bus.send(msg).map_err(|_| "unavailable")?;
        self.op = Some(Operation {
            serial,
            verb,
            device: id.to_owned(),
            deadline: Instant::now() + Duration::from_secs(if verb == "pair" { 120 } else { 35 }),
            trusting: false,
        });
        Ok(())
    }
    fn command(&mut self, line: &str) {
        let verb = line.split('\t').next().unwrap_or("");
        let outcome = self.handle(line);
        if !matches!(outcome, Ok(false)) {
            protocol::result(verb, outcome.map(|_| ()));
        }
    }
    fn handle(&mut self, line: &str) -> std::result::Result<bool, &'static str> {
        let action = Action::parse(line).ok_or("invalid")?;
        match action {
            Action::Watch => {
                self.watching = true;
                return Ok(true);
            }
            Action::Refresh => {
                if self.watching && !self.owner.is_empty() {
                    self.read_async(None, true)?;
                    return Ok(false);
                }
                self.refresh()?;
                return Ok(true);
            }
            Action::Reply {
                token,
                accept,
                value,
            } => {
                self.answer(token, accept, value)?;
                return Ok(true);
            }
            _ => (),
        }
        if self.op.is_some() {
            return Err("busy");
        }
        if self.adapter.is_empty() {
            return Err("not_ready");
        }
        let (verb, id, msg) = match action {
            Action::Scan(on) => {
                if self.scan_owned == on {
                    return Ok(true);
                }
                (
                    if on { "scan" } else { "stop" },
                    "",
                    call(
                        &self.owner,
                        &self.adapter,
                        ADAPTER,
                        if on {
                            "StartDiscovery"
                        } else {
                            "StopDiscovery"
                        },
                    ),
                )
            }
            Action::Power(on) => (
                "power",
                "",
                call(&self.owner, &self.adapter, PROPS, "Set").append3(
                    ADAPTER,
                    "Powered",
                    Variant(on),
                ),
            ),
            Action::Pair(id) => {
                if self.device(id)?.paired {
                    return Ok(true);
                }
                self.register()?;
                ("pair", id, call(&self.owner, id, DEVICE, "Pair"))
            }
            Action::Connect(id) => {
                if self.device(id)?.connected {
                    return Ok(true);
                }
                ("connect", id, call(&self.owner, id, DEVICE, "Connect"))
            }
            Action::Disconnect(id) => {
                if !self.device(id)?.connected {
                    return Ok(true);
                }
                (
                    "disconnect",
                    id,
                    call(&self.owner, id, DEVICE, "Disconnect"),
                )
            }
            Action::Forget(id) => {
                self.device(id)?;
                (
                    "forget",
                    id,
                    call(&self.owner, &self.adapter, ADAPTER, "RemoveDevice")
                        .append1(Path::new(id).map_err(|_| "invalid")?),
                )
            }
            _ => unreachable!(),
        };
        self.begin(verb, id, msg)?;
        Ok(false)
    }
    fn clear_challenge(&mut self, reject: bool) {
        if let Some(c) = self.challenge.take() {
            if let Some(m) = c.request
                && reject
            {
                let _ = self.bus.send(rejected(&m));
            }
            println!("clear");
        }
    }
    fn cancel_pair(&self, id: &str) {
        if !self.owner.is_empty() {
            let mut cancel = call(&self.owner, id, DEVICE, "CancelPairing");
            cancel.set_no_reply(true);
            let _ = self.bus.send(cancel);
        }
    }
    fn answer(
        &mut self,
        token: u32,
        accept: bool,
        value: &str,
    ) -> std::result::Result<(), &'static str> {
        let c = self.challenge.as_ref().ok_or("not_found")?;
        if c.token != token {
            return Err("not_found");
        }
        if accept && c.kind == "display" {
            return Err("invalid");
        }
        if let Some(m) = &c.request {
            let response = match (accept, c.kind) {
                (false, _) => rejected(m),
                (true, "passkey")
                    if !value.is_empty()
                        && value.len() <= 6
                        && value.bytes().all(|b| b.is_ascii_digit()) =>
                {
                    m.method_return()
                        .append1(value.parse::<u32>().map_err(|_| "invalid")?)
                }
                (true, "pin") if !value.is_empty() && value.len() <= 16 => {
                    m.method_return().append1(value)
                }
                (true, "confirm" | "authorize") if value.is_empty() => m.method_return(),
                _ => return Err("invalid"),
            };
            self.bus.send(response).map_err(|_| "unavailable")?;
        } else if !accept {
            self.cancel_pair(&c.device);
        }
        self.clear_challenge(false);
        Ok(())
    }
    fn agent_call(&mut self, m: Message) {
        let sender = m.sender().map(|s| s.to_string()).unwrap_or_default();
        if self.owner.is_empty()
            || sender != self.owner
            || m.path().as_deref() != Some(ENDPOINT)
            || m.interface().as_deref() != Some(AGENT)
        {
            let _ = self.bus.send(rejected(&m));
            return;
        }
        let member = m.member().map(|v| v.to_string()).unwrap_or_default();
        match &*member {
            "Release" | "Cancel" => {
                self.clear_challenge(true);
                if member == "Release" {
                    self.agent = false
                }
                let _ = self.bus.send(m.method_return());
                return;
            }
            _ => (),
        }
        let Some(path) = m.get1::<Path>() else {
            let _ = self.bus.send(rejected(&m));
            return;
        };
        let id = path.to_string();
        // 此代理僅代管使用者在這個視窗發起的配對；其他應用與背景要求由各自的代理處理。
        if !self
            .op
            .as_ref()
            .is_some_and(|o| o.verb == "pair" && o.device == id)
        {
            let _ = self.bus.send(rejected(&m));
            return;
        }
        let (kind, value) = match member.as_str() {
            "RequestConfirmation" => (
                "confirm",
                m.read2::<Path, u32>().ok().map(|(_, p)| format!("{p:06}")),
            ),
            "DisplayPasskey" => (
                "display",
                m.read3::<Path, u32, u16>()
                    .ok()
                    .map(|(_, p, _)| format!("{p:06}")),
            ),
            "DisplayPinCode" => ("display", m.read2::<Path, String>().ok().map(|(_, p)| p)),
            "RequestPinCode" => ("pin", Some(String::new())),
            "RequestPasskey" => ("passkey", Some(String::new())),
            "RequestAuthorization" | "AuthorizeService" => ("authorize", Some(String::new())),
            _ => {
                let _ = self.bus.send(rejected(&m));
                return;
            }
        };
        let Some(value) = value else {
            let _ = self.bus.send(rejected(&m));
            return;
        };
        self.clear_challenge(true);
        self.sequence = self.sequence.wrapping_add(1);
        let request = if kind == "display" {
            let _ = self.bus.send(m.method_return());
            None
        } else {
            Some(m)
        };
        protocol::prompt(self.sequence, kind, &id, &value);
        self.challenge = Some(Challenge {
            token: self.sequence,
            kind,
            device: id,
            request,
            deadline: Instant::now() + Duration::from_secs(110),
        });
    }
    fn complete(&mut self, mut m: Message) {
        let sender = m.sender();
        if sender.as_deref() != Some(&self.owner)
            && !(m.msg_type() == MessageType::Error && sender.as_deref() == Some(DBUS))
        {
            return;
        }
        if let Some(q) = m.get_reply_serial().and_then(|id| self.reads.remove(&id)) {
            self.read_reply(m, q);
            return;
        }
        if self.op.as_ref().map(|o| o.serial) != m.get_reply_serial() {
            return;
        }
        let Some(mut op) = self.op.take() else { return };
        let outcome = m
            .as_result()
            .map(|_| ())
            .map_err(|e| remote_error(e.name().unwrap_or_default()));
        if op.verb == "pair" {
            self.clear_challenge(true);
            // 只有使用者選取的裝置成功配對後才開放下次自動重新連線。
            if outcome.is_ok() && !op.trusting {
                let trust = call(&self.owner, &op.device, PROPS, "Set").append3(
                    DEVICE,
                    "Trusted",
                    Variant(true),
                );
                if let Ok(serial) = self.bus.send(trust) {
                    op.serial = serial;
                    op.trusting = true;
                    op.deadline = Instant::now() + CALL_TIMEOUT;
                    self.op = Some(op);
                    return;
                }
                protocol::result("pair", Err("unavailable"));
                return;
            }
        }
        if outcome.is_ok() {
            match op.verb {
                "scan" => {
                    self.scan_owned = true;
                    self.stop_at = Some(Instant::now() + Duration::from_secs(30));
                }
                "stop" => {
                    self.scan_owned = false;
                    self.stop_at = None;
                }
                _ => (),
            }
        }
        protocol::result(op.verb, outcome);
        if !self.watching || outcome.is_err() {
            self.mark_changed();
        }
    }
    fn dispatch(&mut self, m: Message) {
        match m.msg_type() {
            MessageType::Signal => {
                let sender = m.sender().map(|v| v.to_string()).unwrap_or_default();
                if sender == DBUS
                    && m.member().as_deref() == Some("NameOwnerChanged")
                    && let Ok((name, _, next)) = m.read3::<String, String, String>()
                    && name == BLUEZ
                {
                    self.clear_challenge(true);
                    self.agent = false;
                    self.scan_owned = false;
                    self.stop_at = None;
                    if let Some(o) = self.op.take() {
                        protocol::result(o.verb, Err("unavailable"))
                    }
                    if self.reads.values().any(|q| q.requested) {
                        protocol::result("refresh", Err("unavailable"));
                    }
                    self.reads.clear();
                    self.owner = next;
                    self.state = Snapshot::default();
                    self.adapter.clear();
                    if self.watching {
                        self.state.emit();
                    }
                    self.mark_changed();
                } else if sender == self.owner {
                    if self.watching {
                        self.on_bluez_signal(&m);
                    } else {
                        self.mark_changed();
                    }
                }
            }
            MessageType::MethodCall => self.agent_call(m),
            MessageType::MethodReturn | MessageType::Error => self.complete(m),
        }
    }
    fn tick(&mut self) {
        let now = Instant::now();
        self.reads.retain(|_, q| {
            if q.deadline > now {
                return true;
            }
            if q.requested {
                protocol::result("refresh", Err("timeout"));
            }
            false
        });
        if self.challenge.as_ref().is_some_and(|c| c.deadline <= now) {
            self.clear_challenge(true);
        }
        if self.op.as_ref().is_some_and(|o| o.deadline <= now) {
            let o = self.op.take().unwrap();
            if o.verb == "pair" {
                self.clear_challenge(true);
                self.cancel_pair(&o.device);
            }
            protocol::result(o.verb, Err("timeout"));
            self.mark_changed();
        }
        if self.op.is_none() && self.stop_at.is_some_and(|t| t <= now) {
            self.stop_at = None;
            self.command("stop");
        }
        if self.dirty_at.is_some_and(|t| t <= now) {
            self.dirty_at = None;
            let result = if self.watching && !self.owner.is_empty() {
                self.read_async(None, false)
            } else {
                self.refresh()
            };
            if let Err(e) = result {
                protocol::result("refresh", Err(e));
            }
        }
    }
    fn serve(&mut self) -> Result<()> {
        self.state.emit();
        let mut line = Vec::new();
        let mut chunk = [0u8; 1024];
        loop {
            self.bus
                .read_write(Some(Duration::ZERO))
                .map_err(|_| anyhow!("D-Bus 已中斷"))?;
            while let Some(m) = self.bus.pop_message() {
                self.dispatch(m);
            }
            self.tick();
            // 同步讀取裝置清單時，libdbus 也可能已讀入其他操作的回覆。
            // 核心 socket 此時可為空，必須先處理佇列再等待 fd。
            if let Some(m) = self.bus.pop_message() {
                self.dispatch(m);
                continue;
            }
            let w = self.bus.watch();
            let mut fds = [
                libc::pollfd {
                    fd: 0,
                    events: libc::POLLIN,
                    revents: 0,
                },
                libc::pollfd {
                    fd: w.fd,
                    events: libc::POLLIN | if w.write { libc::POLLOUT } else { 0 },
                    revents: 0,
                },
            ];
            let now = Instant::now();
            let ms = [
                self.stop_at.filter(|_| self.op.is_none()),
                self.dirty_at,
                self.reads.values().map(|q| q.deadline).min(),
                self.op.as_ref().map(|o| o.deadline),
                self.challenge.as_ref().map(|c| c.deadline),
            ]
            .into_iter()
            .flatten()
            .min()
            .map(|t| t.saturating_duration_since(now).as_millis().min(120000) as i32)
            .unwrap_or(-1);
            let n = unsafe { libc::poll(fds.as_mut_ptr(), 2, ms) };
            if n < 0 {
                let e = io::Error::last_os_error();
                if e.kind() == io::ErrorKind::Interrupted {
                    continue;
                }
                return Err(e.into());
            }
            if fds[0].revents != 0 {
                // 直接讀取 poll 監看的 fd，避免標準輸入的內部緩衝區留下未處理的指令。
                let n = unsafe { libc::read(0, chunk.as_mut_ptr().cast(), chunk.len()) };
                if n < 0 {
                    let error = io::Error::last_os_error();
                    if error.kind() == io::ErrorKind::Interrupted {
                        continue;
                    }
                    return Err(error.into());
                }
                if n == 0 {
                    break;
                }
                for &b in &chunk[..n as usize] {
                    if b == b'\n' {
                        if let Ok(s) = std::str::from_utf8(&line) {
                            self.command(s.trim_end_matches('\r'))
                        } else {
                            protocol::result("input", Err("invalid"))
                        }
                        line.clear();
                    } else if line.len() < 1024 {
                        line.push(b)
                    } else {
                        return Err(anyhow!("指令過長"));
                    }
                }
            }
        }
        self.clear_challenge(true);
        if let Some(o) = self.op.take()
            && o.verb == "pair"
        {
            self.cancel_pair(&o.device);
        }
        self.bus.flush();
        Ok(())
    }
}

fn guest(
    mut socket: UnixStream,
    mut input: impl Read + Send + 'static,
    mut output: impl Write + AsRawFd,
) -> Result<()> {
    socket.write_all(b"OPEN\n")?;
    // 客體用同一個 virtio 埠先讀 OPEN，再交給服務。第一個回覆是交接完成的訊號。
    // 呼叫端可以提早訂閱，指令先留在輸入佇列。畫面關閉時也能立即結束等待。
    let mut waiting = [
        libc::pollfd {
            fd: socket.as_raw_fd(),
            events: libc::POLLIN,
            revents: 0,
        },
        libc::pollfd {
            fd: output.as_raw_fd(),
            events: 0,
            revents: 0,
        },
    ];
    loop {
        if unsafe { libc::poll(waiting.as_mut_ptr(), 2, -1) } >= 0 {
            if waiting[1].revents != 0 || waiting[0].revents & libc::POLLIN == 0 {
                return Ok(());
            }
            break;
        }
        let error = io::Error::last_os_error();
        if error.kind() != io::ErrorKind::Interrupted {
            return Err(error.into());
        }
    }
    let mut tx = socket.try_clone()?;
    std::thread::spawn(move || {
        let _ = io::copy(&mut input, &mut tx);
        let _ = tx.shutdown(std::net::Shutdown::Write);
    });
    io::copy(&mut socket, &mut output)?;
    Ok(())
}

pub fn run() -> Result<()> {
    let session = Session::new();
    if !session.as_ref().is_ok_and(|s| s.state.adapter.is_some())
        && let Ok(socket) = UnixStream::connect(GATEWAY)
    {
        return guest(socket, io::stdin(), io::stdout().lock());
    }
    session?.serve()
}

#[cfg(test)]
mod guest_tests {
    use super::*;
    use std::net::Shutdown;
    use std::thread;

    #[test]
    fn early_subscription_waits_for_guest_and_closed_window_cancels() {
        for cancel in [false, true] {
            let (mut app, app_end) = UnixStream::pair().unwrap();
            let (mut peer, host) = UnixStream::pair().unwrap();
            let output = app_end.try_clone().unwrap();
            let job = thread::spawn(move || guest(host, app_end, output).unwrap());
            app.write_all(b"watch\n").unwrap();
            let mut hello = [0; 5];
            peer.read_exact(&mut hello).unwrap();
            assert_eq!(&hello, b"OPEN\n");
            peer.set_read_timeout(Some(Duration::from_millis(120)))
                .unwrap();
            let error = peer.read(&mut [0]).unwrap_err().kind();
            assert!(matches!(
                error,
                io::ErrorKind::WouldBlock | io::ErrorKind::TimedOut
            ));
            peer.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
            if cancel {
                drop(app);
                assert_eq!(peer.read(&mut [0]).unwrap(), 0);
            } else {
                peer.write_all(b"begin\nend\n").unwrap();
                let mut command = [0; 6];
                peer.read_exact(&mut command).unwrap();
                assert_eq!(&command, b"watch\n");
                peer.write_all(b"result\twatch\tok\n").unwrap();
                peer.shutdown(Shutdown::Write).unwrap();
                let mut data = [0; 26];
                app.read_exact(&mut data).unwrap();
                assert_eq!(&data, b"begin\nend\nresult\twatch\tok\n");
                drop(app);
            }
            job.join().unwrap();
        }
    }
}
