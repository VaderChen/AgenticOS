//! Linux 串列埠。每個桌面視窗獨立持有一個連線，資料以十六進位跨越 WebView。
use anyhow::{Result, bail};
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
    collections::VecDeque,
    fs::{File, OpenOptions},
    io::{self, Read, Write},
    os::{
        fd::{AsRawFd, FromRawFd},
        unix::fs::{FileTypeExt, OpenOptionsExt},
    },
};

fn allowed(name: &str) -> bool {
    [
        "ttyUSB", "ttyACM", "ttyS", "ttyAMA", "ttyTHS", "ttyHS", "ttySC", "ttymxc", "ttyO",
        "ttySTM", "ttyXRUSB", "rfcomm",
    ]
    .iter()
    .any(|prefix| {
        name.strip_prefix(prefix)
            .is_some_and(|n| !n.is_empty() && n.len() <= 6 && n.bytes().all(|b| b.is_ascii_digit()))
    })
}
// 只查詢裝置節點權限。開啟串列埠可能切換 DTR 並重設開發板。
fn access_status(path: &std::path::Path) -> &'static str {
    use std::os::unix::ffi::OsStrExt;
    let Ok(path) = std::ffi::CString::new(path.as_os_str().as_bytes()) else {
        return "unknown";
    };
    let rc = unsafe {
        libc::faccessat(libc::AT_FDCWD, path.as_ptr(), libc::R_OK | libc::W_OK, libc::AT_EACCESS)
    };
    if rc == 0 {
        "read_write"
    } else if io::Error::last_os_error().kind() == io::ErrorKind::PermissionDenied {
        "denied"
    } else {
        "unknown"
    }
}

fn usb_device(device: &std::path::Path) -> Option<Value> {
    let hex_id = |path: std::path::PathBuf| {
        let raw = std::fs::read_to_string(path).ok()?;
        let id = raw.trim();
        (id.len() == 4 && id.bytes().all(|b| b.is_ascii_hexdigit())).then(|| id.to_ascii_lowercase())
    };
    // 只取最近一層 USB 裝置，不使用上游集線器的名稱或序號。
    let usb = device.ancestors().find(|p| p.join("idVendor").exists())?;
    let vendor = hex_id(usb.join("idVendor"))?;
    let product = hex_id(usb.join("idProduct"))?;
    let label = std::fs::read_to_string(usb.join("product")).unwrap_or_default();
    let label: String = label.chars().filter(|c| {
        !c.is_control() && !matches!(c, '\u{202a}'..='\u{202e}' | '\u{2066}'..='\u{2069}')
    }).take(48).collect();
    Some(json!({"vid":vendor,"pid":product,"product":label.trim()}))
}

fn port_info(name: &str) -> Value {
    let access = access_status(&std::path::Path::new("/dev").join(name));
    let usb = std::fs::canonicalize(format!("/sys/class/tty/{name}/device"))
        .ok().and_then(|p| usb_device(&p));
    json!({"port":name,"access":access,"usb":usb})
}

#[test]
fn usb_identity_uses_nearest_device() {
    let root = tempfile::tempdir().unwrap();
    let dev = root.path().join("1-1");
    std::fs::create_dir(&dev).unwrap();
    std::fs::write(root.path().join("idVendor"), "1234").unwrap();
    std::fs::write(root.path().join("idProduct"), "5678").unwrap();
    std::fs::write(dev.join("idVendor"), "1A86\n").unwrap();
    let tty = dev.join("1-1:1.0/ttyUSB0");
    assert!(usb_device(&tty).is_none());
    std::fs::write(dev.join("idProduct"), "55d4").unwrap();
    std::fs::write(dev.join("product"), "USB\u{202e} Serial\n").unwrap();
    assert_eq!(usb_device(&tty).unwrap(),json!({"vid":"1a86","pid":"55d4","product":"USB Serial"}));
    assert_eq!(access_status(&tty), "unknown");
}

pub fn ports() -> Result<Value> {
    let mut ports = Vec::new();
    let active = std::fs::read_to_string("/sys/class/tty/console/active").unwrap_or_default();
    for entry in std::fs::read_dir("/dev")? {
        let entry = entry?;
        let name = entry.file_name();
        let Some(name) = name.to_str() else { continue };
        if allowed(name)
            && !active.split_whitespace().any(|p| p == name)
            && entry.file_type().is_ok_and(|t| t.is_char_device())
        {
            ports.push(name.to_owned());
        }
    }
    ports.sort();
    // WebView 管線每筆回覆上限為 64 KiB，保留所有名稱並限制額外資訊。
    let devices: Vec<_> = ports.iter().take(128).map(|name| port_info(name)).collect();
    Ok(json!({"ports":ports,"devices":devices,"details_truncated":ports.len()>devices.len()}))
}

#[derive(Deserialize)]
#[serde(tag = "op", rename_all = "lowercase", deny_unknown_fields)]
enum Request {
    List,
    Selftest,
    Open {
        port: String,
        baud: u32,
        bits: u8,
        parity: String,
        stop: u8,
        flow: String,
    },
    Read,
    Write {
        hex: String,
    },
    Close,
}
struct Port {
    device: File,
    original: libc::termios,
    peer: Option<File>,
    buffer: VecDeque<u8>,
    lost: usize,
}
impl Drop for Port {
    fn drop(&mut self) {
        unsafe {
            libc::tcsetattr(self.device.as_raw_fd(), libc::TCSANOW, &self.original);
        }
    }
}
fn checked(rc: i32) -> io::Result<()> {
    if rc < 0 {
        Err(io::Error::last_os_error())
    } else {
        Ok(())
    }
}
// 只接收桌面授權後已開啟的單一裝置，不接收密碼或群組權限。
fn desktop_device(name: &str) -> io::Result<File> {
    use libc::*;
    println!("authorize\t{name}");
    io::stdout().flush()?;
    let mut byte = 0u8;
    let mut iov = iovec { iov_base: (&mut byte as *mut u8).cast(), iov_len: 1 };
    let mut control = [0usize; 8];
    unsafe {
        let mut msg: msghdr = std::mem::zeroed();
        msg.msg_iov = &mut iov;
        msg.msg_iovlen = 1;
        msg.msg_control = control.as_mut_ptr().cast();
        msg.msg_controllen = CMSG_SPACE(size_of::<i32>() as _) as _;
        if recvmsg(0, &mut msg, MSG_CMSG_CLOEXEC) != 1 {
            return Err(io::ErrorKind::PermissionDenied.into());
        }
        let header = CMSG_FIRSTHDR(&msg);
        if header.is_null() || (*header).cmsg_level != SOL_SOCKET || (*header).cmsg_type != SCM_RIGHTS {
            return Err(io::ErrorKind::PermissionDenied.into());
        }
        let count = ((*header).cmsg_len as usize - CMSG_LEN(0) as usize) / size_of::<i32>();
        let mut files = (0..count).map(|i| File::from_raw_fd(*CMSG_DATA(header).cast::<i32>().add(i)));
        let file = files.next().ok_or(io::ErrorKind::PermissionDenied)?;
        if byte != 1 || count != 1 || msg.msg_flags & MSG_CTRUNC != 0 {
            files.for_each(drop);
            return Err(io::ErrorKind::PermissionDenied.into());
        }
        use std::os::unix::fs::MetadataExt;
        let selected = std::fs::symlink_metadata(format!("/dev/{name}"))?;
        let actual = file.metadata()?;
        if selected.dev() != actual.dev() || selected.ino() != actual.ino() {
            return Err(io::ErrorKind::NotConnected.into());
        }
        Ok(file)
    }
}

fn setup(desktop: bool, name: &str, baud: u32, bits: u8, parity: &str, stop: u8, flow: &str) -> io::Result<Port> {
    use libc::*;
    let invalid = io::ErrorKind::InvalidInput;
    let rate = match baud {
        300 => B300,
        600 => B600,
        1200 => B1200,
        2400 => B2400,
        4800 => B4800,
        9600 => B9600,
        19200 => B19200,
        38400 => B38400,
        57600 => B57600,
        115200 => B115200,
        230400 => B230400,
        460800 => B460800,
        921600 => B921600,
        1000000 => B1000000,
        _ => return Err(invalid.into()),
    };
    let flags = match bits {
        5 => CS5,
        6 => CS6,
        7 => CS7,
        8 => CS8,
        _ => return Err(invalid.into()),
    } | match parity {
        "none" => 0,
        "even" => PARENB,
        "odd" => PARENB | PARODD,
        _ => return Err(invalid.into()),
    } | match stop {
        1 => 0,
        2 => CSTOPB,
        _ => return Err(invalid.into()),
    } | match flow {
        "none" | "xon" => 0,
        "rts" => CRTSCTS,
        _ => return Err(invalid.into()),
    };
    let (device, peer) = if name == "loopback" {
        // 測試模式只連到本程序建立的虛擬終端。
        let (mut master, mut slave) = (-1, -1);
        unsafe {
            checked(openpty(
                &mut master,
                &mut slave,
                std::ptr::null_mut(),
                std::ptr::null(),
                std::ptr::null(),
            ))?;
            (File::from_raw_fd(slave), Some(File::from_raw_fd(master)))
        }
    } else {
        if !allowed(name)
            || !ports().map_err(io::Error::other)?["ports"]
                .as_array()
                .unwrap()
                .iter()
                .any(|p| p == name)
        {
            return Err(invalid.into());
        }
        let device = OpenOptions::new()
            .read(true)
            .write(true)
            .custom_flags(O_NOCTTY | O_NONBLOCK | O_NOFOLLOW)
            .open(format!("/dev/{name}"))
            .or_else(|err| {
                if desktop && err.kind() == io::ErrorKind::PermissionDenied {
                    desktop_device(name)
                } else {
                    Err(err)
                }
            })?;
        if !device.metadata()?.file_type().is_char_device() {
            return Err(invalid.into());
        }
        unsafe {
            checked(flock(device.as_raw_fd(), LOCK_EX | LOCK_NB))?;
        }
        (device, None)
    };
    let fd = device.as_raw_fd();
    unsafe {
        for f in std::iter::once(&device).chain(peer.iter()) {
            checked(fcntl(f.as_raw_fd(), F_SETFL, O_NONBLOCK))?;
        }
        let mut mode: termios = std::mem::zeroed();
        checked(tcgetattr(fd, &mut mode))?;
        let original = mode;
        cfmakeraw(&mut mode);
        mode.c_cflag = (mode.c_cflag & !(CSIZE | PARENB | PARODD | CSTOPB | CRTSCTS | CMSPAR))
            | flags
            | CLOCAL
            | CREAD;
        mode.c_iflag = if flow == "xon" { IXON | IXOFF } else { 0 };
        mode.c_cc[VMIN] = 1;
        mode.c_cc[VTIME] = 0;
        checked(cfsetispeed(&mut mode, rate))?;
        checked(cfsetospeed(&mut mode, rate))?;
        checked(tcsetattr(fd, TCSANOW, &mode))?;
        Ok(Port {
            device,
            original,
            peer,
            buffer: VecDeque::new(),
            lost: 0,
        })
    }
}
impl Port {
    fn collect(&mut self) -> io::Result<()> {
        let mut data = [0; 8192];
        for _ in 0..8 {
            match self.device.read(&mut data) {
                Ok(0) => return Err(io::ErrorKind::UnexpectedEof.into()),
                Ok(n) => {
                    let extra = (self.buffer.len() + n).saturating_sub(262144);
                    self.buffer.drain(..extra);
                    self.lost += extra;
                    self.buffer.extend(&data[..n]);
                }
                Err(e) if e.kind() == io::ErrorKind::WouldBlock => break,
                Err(e) => return Err(e),
            }
        }
        Ok(())
    }
    fn receive(&mut self) -> io::Result<Value> {
        use std::fmt::Write;
        self.collect()?;
        let mut hex = String::new();
        for b in self.buffer.drain(..self.buffer.len().min(16384)) {
            write!(hex, "{b:02X}").unwrap();
        }
        Ok(json!({"hex":hex,"lost":std::mem::take(&mut self.lost),"pending":self.buffer.len()}))
    }
    fn write(&mut self, hex: &str) -> io::Result<Value> {
        if hex.is_empty()
            || hex.len() > 8192
            || hex.len() % 2 != 0
            || !hex.bytes().all(|b| b.is_ascii_hexdigit())
        {
            return Err(io::ErrorKind::InvalidInput.into());
        }
        let data: Vec<_> = (0..hex.len())
            .step_by(2)
            .map(|i| u8::from_str_radix(&hex[i..i + 2], 16).unwrap())
            .collect();
        let n = match self.device.write(&data) {
            Ok(n) => n,
            Err(e) if e.kind() == io::ErrorKind::WouldBlock => 0,
            Err(e) => return Err(e),
        };
        if let Some(peer) = &mut self.peer {
            let mut echo = [0; 4096];
            let mut done = 0;
            while done < n {
                let mut event = libc::pollfd {
                    fd: peer.as_raw_fd(),
                    events: libc::POLLIN,
                    revents: 0,
                };
                if unsafe { libc::poll(&mut event, 1, 200) } <= 0 {
                    return Err(io::ErrorKind::TimedOut.into());
                }
                let count = peer.read(&mut echo[..n - done])?;
                if count == 0 {
                    return Err(io::ErrorKind::UnexpectedEof.into());
                }
                peer.write_all(&echo[..count])?;
                done += count;
            }
        }
        Ok(json!({"sent":n}))
    }
}
/// 固定使用虛擬終端，涵蓋 NUL、控制碼及所有高位元組。
pub fn selftest() -> io::Result<Value> {
    use std::time::{Duration, Instant};
    let mut port = setup(false, "loopback", 115200, 8, "none", 1, "none")?;
    let pattern: String = (0..=255u8).map(|b| format!("{b:02X}")).collect();
    let sent = port.write(&pattern)?["sent"].as_u64().unwrap_or_default();
    let deadline = Instant::now() + Duration::from_millis(500);
    while port.buffer.len() < sent as usize {
        port.collect()?;
        if port.buffer.len() >= sent as usize || Instant::now() >= deadline {
            break;
        }
        std::thread::sleep(Duration::from_millis(1));
    }
    let passed = sent == 256 && port.lost == 0 && port.buffer.iter().copied().eq(0..=255u8);
    Ok(json!({"port":"loopback","passed":passed,"sent":sent,"received":port.buffer.len()}))
}

fn handle(desktop: bool, port: &mut Option<Port>, request: Request) -> io::Result<Value> {
    match request {
        Request::Selftest => selftest(),
        Request::List => ports().map_err(io::Error::other),
        Request::Close => {
            *port = None;
            Ok(json!({"closed":true}))
        }
        Request::Open {
            port: name,
            baud,
            bits,
            parity,
            stop,
            flow,
        } => {
            if port.is_some() {
                return Err(io::ErrorKind::AlreadyExists.into());
            }
            *port = Some(setup(desktop, &name, baud, bits, &parity, stop, &flow)?);
            Ok(json!({"open":name}))
        }
        other => {
            let p = port.as_mut().ok_or(io::ErrorKind::NotConnected)?;
            if let Request::Write { hex } = other {
                p.write(&hex)
            } else {
                p.receive()
            }
        }
    }
}
fn session(desktop: bool) -> Result<()> {
    let mut port: Option<Port> = None;
    let mut line = Vec::new();
    let mut data = [0; 16384];
    loop {
        let mut fds = [
            libc::pollfd {
                fd: 0,
                events: libc::POLLIN,
                revents: 0,
            },
            libc::pollfd {
                fd: port.as_ref().map_or(-1, |p| p.device.as_raw_fd()),
                events: libc::POLLIN,
                revents: 0,
            },
        ];
        let rc = unsafe { libc::poll(fds.as_mut_ptr(), 2, -1) };
        if rc < 0 && io::Error::last_os_error().kind() == io::ErrorKind::Interrupted {
            continue;
        }
        checked(rc)?;
        if fds[1].revents & (libc::POLLHUP | libc::POLLERR | libc::POLLNVAL) != 0
            || (fds[1].revents != 0 && port.as_mut().unwrap().collect().is_err())
        {
            port = None;
        }
        if fds[0].revents == 0 {
            continue;
        }
        let n = io::stdin().read(&mut data)?;
        if n == 0 {
            return Ok(());
        }
        for &b in &data[..n] {
            if b != b'\n' {
                if line.len() >= 12288 {
                    bail!("串列埠要求過長")
                }
                line.push(b);
                continue;
            }
            let result = serde_json::from_slice(&line)
                .map_err(|_| io::Error::from(io::ErrorKind::InvalidInput))
                .and_then(|req| handle(desktop, &mut port, req));
            line.clear();
            let response=result.unwrap_or_else(|e|json!({"error":match e.kind(){
                io::ErrorKind::PermissionDenied=>"permission",io::ErrorKind::AlreadyExists|io::ErrorKind::WouldBlock=>"busy",io::ErrorKind::InvalidInput=>"invalid",_=>"disconnected"}}));
            println!("{response}");
            io::stdout().flush()?;
        }
    }
}
pub fn cli(args: &[String]) -> Result<()> {
    match args {
        [] => println!("{}", ports()?),
        [flag] if flag == "selftest" => println!("{}", selftest()?),
        [flag] if flag == "list" => println!("{}", ports()?),
        [flag] if flag == "session" => session(false)?,
        [flag] if flag == "desktop-session" => session(true)?,
        [flag] if flag == "--help" => println!(
            "agenticos --uart open  開啟桌面串列埠工具，不連線。\nagenticos --uart selftest  測試虛擬迴路。\nagenticos --uart list\nagenticos --uart session  每行一筆 JSON，op 支援 list、open、read、write、close。\n範例 {{\"op\":\"open\",\"port\":\"ttyUSB0\",\"baud\":115200,\"bits\":8,\"parity\":\"none\",\"stop\":1,\"flow\":\"none\"}}\n傳送 {{\"op\":\"write\",\"hex\":\"410D0A\"}}，讀取 {{\"op\":\"read\"}}。"
        ),
        _ => bail!("請參考 --uart --help"),
    }
    Ok(())
}
