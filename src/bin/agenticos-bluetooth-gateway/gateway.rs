use super::input::{Event, Input};
use anyhow::{Context, Result, bail, ensure};
use std::{
    ffi::CStr,
    fs::{self, File},
    io::{self, Read, Write},
    net::Shutdown,
    os::{
        fd::{AsRawFd, RawFd},
        unix::{
            fs::PermissionsExt,
            net::{UnixListener, UnixStream},
            process::CommandExt,
        },
    },
    path::Path,
    process::{Child, Command, Stdio},
    sync::atomic::{AtomicBool, Ordering},
    thread,
    time::{Duration, Instant},
};

const UI: &str = "/run/agenticos-bluetooth/guest.sock";
const PRIVATE: &str = "/run/agenticos-bluetooth/private";
const PAGE: &str = "/run/agenticos-bluetooth/private/ui.sock";
const INPUT: &str = "/run/agenticos-bluetooth/private/input.sock";
const START: &str = "/var/lib/agenticos-dev/bluetooth/current/start";
const BONDS: &str = "/var/lib/agenticos-dev/bluetooth/bonds.ext4";
const RECONNECT: &str = "/var/lib/agenticos-dev/bluetooth/reconnect";
const START_TIMEOUT: Duration = Duration::from_secs(120);
static STOP: AtomicBool = AtomicBool::new(false);
extern "C" fn stop(_: libc::c_int) {
    STOP.store(true, Ordering::Relaxed);
}

#[derive(Clone, Copy)]
struct Identity {
    uid: u32,
    gid: u32,
}
fn identity(name: &CStr) -> Result<Identity> {
    let entry = unsafe { libc::getpwnam(name.as_ptr()) };
    ensure!(!entry.is_null(), "找不到服務帳號 {:?}", name);
    let id = unsafe {
        Identity {
            uid: (*entry).pw_uid,
            gid: (*entry).pw_gid,
        }
    };
    ensure!(id.uid != 0 && id.gid != 0, "服務帳號必須無特權");
    Ok(id)
}
fn peer(fd: RawFd) -> io::Result<u32> {
    let mut cred: libc::ucred = unsafe { std::mem::zeroed() };
    let mut len = size_of::<libc::ucred>() as libc::socklen_t;
    let rc = unsafe {
        libc::getsockopt(
            fd,
            libc::SOL_SOCKET,
            libc::SO_PEERCRED,
            (&raw mut cred).cast(),
            &mut len,
        )
    };
    if rc < 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(cred.uid)
}
fn remove(path: &str) -> io::Result<()> {
    match fs::remove_file(path) {
        Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(()),
        result => result,
    }
}
struct Guest(Child);
impl Guest {
    fn launch(id: Identity) -> Result<Self> {
        for path in [PAGE, INPUT] {
            remove(path)?;
        }
        // SMD 裝置可隨韌體重新註冊。每次啟動前只授權這兩個藍牙通道。
        for path in ["/dev/smd2", "/dev/smd3"] {
            std::os::unix::fs::chown(path, Some(0), Some(id.gid))?;
            fs::set_permissions(path, fs::Permissions::from_mode(0o660))?;
        }
        let mut command = Command::new(START);
        command
            .args([PAGE, INPUT, BONDS])
            .stdin(Stdio::null())
            .process_group(0);
        unsafe {
            command.pre_exec(move || {
                if libc::setgroups(0, std::ptr::null()) != 0
                    || libc::setgid(id.gid) != 0
                    || libc::setuid(id.uid) != 0
                    || libc::prctl(libc::PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0
                    || libc::prctl(libc::PR_SET_PDEATHSIG, libc::SIGTERM, 0, 0, 0) != 0
                {
                    return Err(io::Error::last_os_error());
                }
                if libc::getppid() == 1 {
                    return Err(io::Error::from_raw_os_error(libc::ECANCELED));
                }
                Ok(())
            });
        }
        Ok(Self(command.spawn().context("無法啟動藍牙客體")?))
    }
}
impl Drop for Guest {
    fn drop(&mut self) {
        if self.0.try_wait().ok().flatten().is_some() {
            return;
        }
        let group = -(self.0.id() as libc::pid_t);
        unsafe {
            libc::kill(group, libc::SIGTERM);
        }
        for _ in 0..30 {
            if self.0.try_wait().ok().flatten().is_some() {
                return;
            }
            thread::sleep(Duration::from_millis(50));
        }
        unsafe {
            libc::kill(group, libc::SIGKILL);
        }
        let _ = self.0.wait();
    }
}

// 同一個視窗會話只持有兩個已驗證的 Unix socket。任一端離開時喚醒另一方向的轉送。
fn relay(a: UnixStream, b: UnixStream) -> io::Result<thread::JoinHandle<()>> {
    let (mut ar, mut br) = (a.try_clone()?, b.try_clone()?);
    thread::Builder::new()
        .name("bluetooth-ui".into())
        .spawn(move || {
            thread::scope(|s| {
                let mut to_a = &a;
                s.spawn(move || {
                    let _ = io::copy(&mut br, &mut to_a);
                    let _ = br.shutdown(Shutdown::Both);
                    let _ = to_a.shutdown(Shutdown::Both);
                });
                let mut to_b = &b;
                let _ = io::copy(&mut ar, &mut to_b);
                let _ = ar.shutdown(Shutdown::Both);
                let _ = to_b.shutdown(Shutdown::Both);
            });
        })
}
fn watch(fd: RawFd, events: i16) -> libc::pollfd {
    libc::pollfd {
        fd,
        events,
        revents: 0,
    }
}
fn mark_reconnect(enable: bool) -> Result<()> {
    if enable {
        if !Path::new(RECONNECT).exists() {
            File::create(RECONNECT)?.sync_all()?;
        }
    } else {
        remove(RECONNECT)?;
    }
    Ok(())
}
struct Radio {
    guest: Guest,
    input: Option<UnixStream>,
    device: Option<Input>,
    ready: bool,
    keep: bool,
    can_idle: bool,
    started: Instant,
    idle_since: Option<Instant>,
    buffer: Vec<u8>,
}
impl Radio {
    fn new(id: Identity) -> Result<Self> {
        Ok(Self {
            guest: Guest::launch(id)?,
            input: None,
            device: None,
            ready: false,
            keep: Path::new(RECONNECT).exists(),
            can_idle: true,
            started: Instant::now(),
            idle_since: None,
            buffer: Vec::new(),
        })
    }
    fn connect_input(&mut self) -> Result<()> {
        if self.input.is_none() {
            match UnixStream::connect(INPUT) {
                Ok(s) => {
                    s.set_nonblocking(true)?;
                    self.input = Some(s);
                }
                Err(e)
                    if matches!(
                        e.kind(),
                        io::ErrorKind::NotFound | io::ErrorKind::ConnectionRefused
                    ) => {}
                Err(e) => return Err(e.into()),
            }
        }
        Ok(())
    }
    fn receive(&mut self) -> Result<()> {
        let mut b = [0; 4096];
        let count = match self.input.as_mut().unwrap().read(&mut b) {
            Ok(0) => bail!("藍牙客體結束了輸入通道"),
            Ok(len) => len,
            Err(e) if e.kind() == io::ErrorKind::WouldBlock => return Ok(()),
            Err(e) => return Err(e.into()),
        };
        self.buffer.extend_from_slice(&b[..count]);
        let whole = self.buffer.len() / 8 * 8;
        for chunk in self.buffer[..whole].chunks_exact(8) {
            let e = Event::decode(chunk.try_into().unwrap());
            match (e.kind, e.code, e.value) {
                (0xffff, 1, 1) => {
                    if !self.ready {
                        self.device = Some(Input::create().context("無法註冊藍牙 HID 輸入裝置")?);
                    }
                    self.ready = true;
                }
                (0xffff, 2, value @ (0 | 1)) => {
                    self.keep = value == 1;
                    self.can_idle = true;
                    self.idle_since = None;
                }
                (0xffff, 3, value @ (0 | 1)) => mark_reconnect(value == 1)?,
                _ => {
                    if let Some(dev) = &mut self.device {
                        dev.send(&e)?;
                    }
                }
            }
        }
        self.buffer.drain(..whole);
        Ok(())
    }
}
impl Drop for Radio {
    fn drop(&mut self) {
        // 先讓客體停止 BlueZ 並卸載金鑰資料碟。已失聯的程序由 Guest 回收。
        if !self.ready || self.guest.0.try_wait().ok().flatten().is_some() {
            return;
        }
        if let Some(input) = &mut self.input {
            if input.write_all(&[0xff, 0xff, 4, 0, 1, 0, 0, 0]).is_ok() {
                for _ in 0..120 {
                    if self.guest.0.try_wait().ok().flatten().is_some() {
                        return;
                    }
                    thread::sleep(Duration::from_millis(100));
                }
            }
        }
    }
}
pub fn run() -> Result<()> {
    let gui = identity(c"agenticos")?;
    let user = identity(c"agenticos-bt")?;
    let lock = File::create("/run/agenticos-bluetooth/gateway.lock")?;
    ensure!(
        unsafe { libc::flock(lock.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) } == 0,
        "藍牙閘道已在運作"
    );
    for sig in [libc::SIGTERM, libc::SIGINT] {
        unsafe {
            libc::signal(sig, stop as *const () as _);
        }
    }
    fs::create_dir_all(PRIVATE)?;
    fs::set_permissions(PRIVATE, fs::Permissions::from_mode(0o700))?;
    std::os::unix::fs::chown(PRIVATE, Some(user.uid), Some(user.gid))?;
    remove(UI)?;
    let listener = UnixListener::bind(UI)?;
    std::os::unix::fs::chown(UI, Some(0), Some(gui.gid))?;
    fs::set_permissions(UI, fs::Permissions::from_mode(0o660))?;
    listener.set_nonblocking(true)?;
    let mut radio: Option<Radio> = None;
    let mut pending: Option<UnixStream> = None;
    let mut session: Option<thread::JoinHandle<()>> = None;
    let mut retry = Instant::now();
    while !STOP.load(Ordering::Relaxed) {
        if session.as_ref().is_some_and(|s| s.is_finished()) {
            let _ = session.take().unwrap().join();
        }
        if radio.is_none()
            && (pending.is_some() || (Instant::now() >= retry && Path::new(RECONNECT).exists()))
        {
            match Radio::new(user) {
                Ok(r) => radio = Some(r),
                Err(e) => {
                    eprintln!("藍牙啟動失敗：{e:#}");
                    pending.take();
                    retry = Instant::now() + Duration::from_secs(30);
                }
            }
        }
        if let Some(r) = &mut radio {
            let running = (|| -> Result<bool> {
                if r.guest.0.try_wait()?.is_some() {
                    bail!("藍牙客體已退出");
                }
                if !r.ready && r.started.elapsed() > START_TIMEOUT {
                    bail!("等候藍牙控制器逾時");
                }
                r.connect_input()?;
                if r.ready && pending.is_some() {
                    if let Ok(s) = UnixStream::connect(PAGE) {
                        session = Some(relay(pending.take().unwrap(), s)?);
                        r.can_idle = false;
                    }
                }
                if !r.ready || !r.can_idle || r.keep || session.is_some() || pending.is_some() {
                    r.idle_since = None;
                } else if r.idle_since.get_or_insert_with(Instant::now).elapsed()
                    > Duration::from_secs(6)
                {
                    return Ok(false);
                }
                Ok(true)
            })();
            if !matches!(running, Ok(true)) {
                if let Err(e) = running {
                    eprintln!("藍牙客體：{e:#}");
                }
                radio.take();
                pending.take();
                retry = Instant::now() + Duration::from_secs(15);
            }
        }
        let mut fds = [
            watch(listener.as_raw_fd(), libc::POLLIN),
            watch(
                radio
                    .as_ref()
                    .and_then(|r| r.input.as_ref())
                    .map_or(-1, AsRawFd::as_raw_fd),
                libc::POLLIN,
            ),
            watch(
                pending.as_ref().map_or(-1, AsRawFd::as_raw_fd),
                libc::POLLRDHUP,
            ),
        ];
        let timeout = match &radio {
            Some(r) if !r.ready => 150,
            Some(_) => 500,
            None if Path::new(RECONNECT).exists() => 5000,
            None => -1,
        };
        if unsafe { libc::poll(fds.as_mut_ptr(), fds.len() as _, timeout) } < 0 {
            let e = io::Error::last_os_error();
            if e.kind() == io::ErrorKind::Interrupted {
                continue;
            }
            return Err(e.into());
        }
        if fds[2].revents != 0 {
            pending.take();
        }
        if fds[1].revents != 0 {
            if let Err(e) = radio.as_mut().unwrap().receive() {
                eprintln!("藍牙輸入：{e:#}");
                radio.take();
                pending.take();
                retry = Instant::now() + Duration::from_secs(15);
            }
        }
        if fds[0].revents != 0 {
            let (mut client, _) = listener.accept()?;
            if !matches!(peer(client.as_raw_fd()),Ok(uid) if uid==0 || uid==gui.uid) {
                continue;
            }
            if session.as_ref().is_some_and(|s| s.is_finished()) {
                let _ = session.take().unwrap().join();
            }
            if pending.is_some() || session.is_some() {
                let _ = client
                    .write_all(b"begin\nadapter\t0\t0\t0\t\nend\nresult\trefresh\terror\tbusy\n");
            } else {
                pending = Some(client);
            }
        }
    }
    drop(radio);
    remove(UI)?;
    Ok(())
}
