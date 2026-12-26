use anyhow::{Context, Result, bail, ensure};
use des::{
    Des,
    cipher::{BlockEncrypt, KeyInit},
};
use std::{
    io::{self, BufWriter, Read, Write},
    net::{TcpStream, ToSocketAddrs},
    os::{
        fd::{AsRawFd, BorrowedFd},
        unix::net::UnixStream,
    },
    time::{Duration, Instant},
};
use zeroize::{Zeroize, Zeroizing};

// 與 linux/sharing/vnc-viewer.h 共用的桌面通道。多位元組欄位採小端序。
const ADDRESS_BYTES: usize = 256;
const PASSWORD_BYTES: usize = 64;
const MAX_WIDTH: u16 = 4096;
const MAX_HEIGHT: u16 = 2160;
const SIZE: u32 = 1;
const PIXELS: u32 = 2;
const COPY: u32 = 3;
const FRAME: u32 = 4;
const AUTH_ERROR: u32 = 5;
const POINTER: u32 = 1;
const KEY: u32 = 2;

fn address(input: &str) -> Result<(&str, u16)> {
    let input = input.trim();
    let (host, port) = if let Some(inner) = input.strip_prefix('[') {
        let (host, suffix) = inner.split_once(']').context("IPv6 位址缺少右括號")?;
        (
            host,
            suffix
                .strip_prefix(':')
                .or_else(|| suffix.is_empty().then_some("5900")),
        )
    } else if input.bytes().filter(|byte| *byte == b':').count() == 1 {
        let (host, port) = input.split_once(':').unwrap();
        (host, Some(port))
    } else {
        (input, Some("5900"))
    };
    ensure!(
        !host.is_empty()
            && host
                .bytes()
                .all(|b| b.is_ascii_alphanumeric() || b".-_:%".contains(&b)),
        "VNC 主機位址無效"
    );
    let port = port.context("VNC 連接埠格式錯誤")?.parse()?;
    ensure!(port != 0, "VNC 連接埠不可為零");
    Ok((host, port))
}

fn connect(address: (&str, u16)) -> Result<TcpStream> {
    let deadline = Instant::now() + Duration::from_secs(8);
    for target in address.to_socket_addrs()?.take(8) {
        let timeout = deadline
            .saturating_duration_since(Instant::now())
            .min(Duration::from_secs(3));
        if timeout.is_zero() {
            break;
        }
        if let Ok(socket) = TcpStream::connect_timeout(&target, timeout) {
            socket.set_read_timeout(Some(Duration::from_secs(12)))?;
            socket.set_write_timeout(Some(Duration::from_secs(5)))?;
            socket.set_nodelay(true)?;
            return Ok(socket);
        }
    }
    bail!("VNC 主機連線失敗")
}

fn read<const N: usize>(channel: &mut impl Read) -> io::Result<[u8; N]> {
    let mut bytes = [0; N];
    channel.read_exact(&mut bytes)?;
    Ok(bytes)
}

fn challenge_response(challenge: &mut [u8; 16], password: &[u8]) {
    let mut key = Zeroizing::new([0; 8]);
    for (output, input) in key.iter_mut().zip(password) {
        *output = input.reverse_bits();
    }
    let cipher = Des::new((&*key).into());
    for block in challenge.chunks_exact_mut(8) {
        cipher.encrypt_block(block.into());
    }
}

fn authenticate(
    socket: &mut (impl Read + Write + AsRawFd),
    password: &[u8],
    local: bool,
) -> Result<()> {
    let greeting = read::<12>(socket)?;
    let version = match &greeting {
        b"RFB 003.003\n" => 3,
        b"RFB 003.007\n" => 7,
        b"RFB 003.008\n" => 8,
        _ => bail!("不支援的 RFB 版本"),
    };
    socket.write_all(&greeting)?;
    let allow_none = password.is_empty() && local;
    let allows = |security| match security {
        1 => allow_none,
        2 => !password.is_empty(),
        _ => false,
    };
    let security = if version == 3 {
        let security = u32::from_be_bytes(read(socket)?);
        ensure!(allows(security), "無相容的 VNC 驗證方式");
        security
    } else {
        let [count] = read(socket)?;
        let mut offered = [0; 255];
        let offered = &mut offered[..usize::from(count)];
        socket.read_exact(offered)?;
        let security = offered
            .iter()
            .copied()
            .find(|value| allows(u32::from(*value)))
            .context("無相容的 VNC 驗證方式")?;
        socket.write_all(&[security])?;
        u32::from(security)
    };
    if security == 2 {
        let mut challenge = Zeroizing::new(read::<16>(socket)?);
        challenge_response(&mut challenge, password);
        socket.write_all(&*challenge)?;
    }
    if security == 2 || version == 8 {
        ensure!(u32::from_be_bytes(read(socket)?) == 0, "VNC 驗證失敗");
    }
    socket.write_all(&[1])?;
    Ok(())
}

fn packet(output: &mut impl Write, values: [u32; 5]) -> io::Result<()> {
    let mut header = [0; 20];
    for (word, value) in header.chunks_exact_mut(4).zip(values) {
        word.copy_from_slice(&value.to_le_bytes());
    }
    output.write_all(&header)
}

struct Screen {
    width: u16,
    height: u16,
}

impl Screen {
    fn fit(&self, x: u16, y: u16, w: u16, h: u16) -> bool {
        w != 0
            && h != 0
            && u32::from(x) + u32::from(w) <= u32::from(self.width)
            && u32::from(y) + u32::from(h) <= u32::from(self.height)
    }

    fn resize(&mut self, output: &mut impl Write, width: u16, height: u16) -> Result<()> {
        ensure!(
            (1..=MAX_WIDTH).contains(&width) && (1..=MAX_HEIGHT).contains(&height),
            "VNC 畫面超出支援的解析度"
        );
        self.width = width;
        self.height = height;
        packet(output, [SIZE, 0, 0, width.into(), height.into()])?;
        Ok(())
    }

    fn request(
        &self,
        socket: &mut (impl Read + Write + AsRawFd),
        incremental: bool,
    ) -> io::Result<()> {
        let [w1, w2] = self.width.to_be_bytes();
        let [h1, h2] = self.height.to_be_bytes();
        socket.write_all(&[3, u8::from(incremental), 0, 0, 0, 0, w1, w2, h1, h2])
    }

    fn update(
        &mut self,
        socket: &mut (impl Read + Write + AsRawFd),
        output: &mut impl Write,
    ) -> Result<()> {
        let [_, high, low] = read(socket)?;
        let rectangles = u16::from_be_bytes([high, low]);
        ensure!(rectangles <= 4096, "VNC 畫面區塊過多");
        let mut resized = false;
        let mut bytes = 0u64;
        for _ in 0..rectangles {
            let [x1, x2, y1, y2, w1, w2, h1, h2, enc1, enc2, enc3, enc4] = read(socket)?;
            let x = u16::from_be_bytes([x1, x2]);
            let y = u16::from_be_bytes([y1, y2]);
            let w = u16::from_be_bytes([w1, w2]);
            let h = u16::from_be_bytes([h1, h2]);
            let encoding = i32::from_be_bytes([enc1, enc2, enc3, enc4]);
            if encoding == -223 {
                self.resize(output, w, h)?;
                resized = true;
                continue;
            }
            ensure!(self.fit(x, y, w, h), "VNC 畫面更新超出範圍");
            match encoding {
                0 => {
                    let length = u64::from(w) * u64::from(h) * 4;
                    bytes += length;
                    ensure!(
                        bytes <= 2 * u64::from(MAX_WIDTH) * u64::from(MAX_HEIGHT) * 4,
                        "VNC 單次畫面更新過大"
                    );
                    packet(output, [PIXELS, x.into(), y.into(), w.into(), h.into()])?;
                    ensure!(
                        io::copy(&mut socket.take(length), output)? == length,
                        "VNC 畫面不完整"
                    );
                }
                1 => {
                    let [x1, x2, y1, y2] = read(socket)?;
                    let sx = u16::from_be_bytes([x1, x2]);
                    let sy = u16::from_be_bytes([y1, y2]);
                    ensure!(self.fit(sx, sy, w, h), "VNC 複製來源超出範圍");
                    packet(output, [COPY, x.into(), y.into(), w.into(), h.into()])?;
                    output.write_all(&sx.to_le_bytes())?;
                    output.write_all(&sy.to_le_bytes())?;
                }
                _ => bail!("伺服器使用了未協商的畫面編碼"),
            }
        }
        packet(output, [FRAME, 0, 0, 0, 0])?;
        output.flush()?;
        self.request(socket, !resized)?;
        Ok(())
    }

    fn input(
        &self,
        control: &mut UnixStream,
        socket: &mut (impl Read + Write + AsRawFd),
    ) -> Result<()> {
        let command = read::<20>(control)?;
        let value = |index: usize| {
            u32::from_le_bytes(command[index * 4..index * 4 + 4].try_into().unwrap())
        };
        match value(0) {
            POINTER
                if value(1) < self.width.into()
                    && value(2) < self.height.into()
                    && value(3) <= 31 =>
            {
                let [x1, x2] = (value(1) as u16).to_be_bytes();
                let [y1, y2] = (value(2) as u16).to_be_bytes();
                socket.write_all(&[5, value(3) as u8, x1, x2, y1, y2])?;
            }
            POINTER => (), // 畫面調整大小時可收到上一幀的座標。
            KEY if value(2) <= 1 => {
                let [k1, k2, k3, k4] = value(1).to_be_bytes();
                socket.write_all(&[4, value(2) as u8, 0, 0, k1, k2, k3, k4])?;
            }
            _ => bail!("桌面送出的 VNC 事件無效"),
        }
        Ok(())
    }
}

fn skip(socket: &mut (impl Read + Write + AsRawFd), length: u32, limit: u32) -> Result<()> {
    ensure!(length <= limit, "VNC 文字超出長度限制");
    let length = u64::from(length);
    ensure!(
        io::copy(&mut socket.take(length), &mut io::sink())? == length,
        "VNC 文字不完整"
    );
    Ok(())
}

fn session(
    control: &mut UnixStream,
    output: &mut BufWriter<UnixStream>,
    socket: &mut (impl Read + Write + AsRawFd),
    #[cfg(feature = "android-reference")] mut app: Option<(&mut std::process::Child, &super::android::Diagnostics)>,
) -> Result<()> {
    let [w1, w2, h1, h2] = read(socket)?;
    let _format = read::<16>(socket)?;
    let name_len = u32::from_be_bytes(read(socket)?);
    skip(socket, name_len, 65536)?;
    let mut screen = Screen {
        width: 0,
        height: 0,
    };
    screen.resize(
        output,
        u16::from_be_bytes([w1, w2]),
        u16::from_be_bytes([h1, h2]),
    )?;
    output.flush()?;
    socket.write_all(&[
        0, 0, 0, 0, 32, 24, 0, 1, 0, 255, 0, 255, 0, 255, 16, 8, 0, 0, 0, 0,
    ])?;
    socket.write_all(&[2, 0, 0, 3, 0, 0, 0, 1, 0, 0, 0, 0, 255, 255, 255, 33])?;
    screen.request(socket, false)?;
    let mut waiters = [
        libc::pollfd {
            fd: control.as_raw_fd(),
            events: libc::POLLIN,
            revents: 0,
        },
        libc::pollfd {
            fd: socket.as_raw_fd(),
            events: libc::POLLIN,
            revents: 0,
        },
    ];
    loop {
        // poll 只在這個有獨立身分的工作程序等待。
        #[cfg(not(feature = "android-reference"))]
        let timeout = -1;
        #[cfg(feature = "android-reference")]
        let timeout = if let Some((child, errors)) = app.as_mut() {
            if let Some(event) = errors.poll(child)? {
                packet(output, event)?;
                output.flush()?;
                return Ok(());
            }
            250
        } else {
            -1
        };
        let ready = unsafe { libc::poll(waiters.as_mut_ptr(), waiters.len() as _, timeout) };
        if ready < 0 {
            let error = io::Error::last_os_error();
            if error.kind() == io::ErrorKind::Interrupted {
                continue;
            }
            return Err(error.into());
        }
        if waiters[0].revents & (libc::POLLHUP | libc::POLLERR) != 0 {
            return Ok(());
        }
        if waiters[0].revents & libc::POLLIN != 0 {
            screen.input(control, socket)?;
        }
        if waiters[1].revents != 0 {
            match read::<1>(socket)?[0] {
                0 => screen.update(socket, output)?,
                2 => (), // 遠端提示音不播放於本機。
                3 => {
                    let _padding = read::<3>(socket)?;
                    let length = u32::from_be_bytes(read(socket)?);
                    skip(socket, length, 262144)?;
                }
                _ => bail!("不支援的 VNC 伺服器事件"),
            }
        }
    }
}

pub fn run() -> Result<()> {
    ensure!(
        unsafe { libc::geteuid() } != 0,
        "VNC Viewer 須由一般帳號執行"
    );
    // 桌面使用 socketpair 啟動工作程序。複製成獨立的擁有型描述符。
    let fd = unsafe { BorrowedFd::borrow_raw(libc::STDIN_FILENO) }.try_clone_to_owned()?;
    let mut control = UnixStream::from(fd);
    let address_bytes = read::<ADDRESS_BYTES>(&mut control)?;
    let mut password = Zeroizing::new([0; PASSWORD_BYTES]);
    control.read_exact(&mut *password)?;
    let nul = |bytes: &[u8]| {
        bytes
            .iter()
            .position(|byte| *byte == 0)
            .unwrap_or(bytes.len())
    };
    let remote = std::str::from_utf8(&address_bytes[..nul(&address_bytes)])?;
    let mut socket = connect(address(remote)?)?;
    let mut output = BufWriter::with_capacity(65536, control.try_clone()?);
    let local = socket.peer_addr()?.ip().is_loopback();
    let auth = authenticate(&mut socket, &password[..nul(&*password)], local);
    password.zeroize();
    if auth.is_err() {
        packet(&mut output, [AUTH_ERROR, 0, 0, 0, 0])?;
        output.flush()?;
        return Ok(());
    }
    session(&mut control, &mut output, &mut socket, #[cfg(feature = "android-reference")] None)
}

#[cfg(feature = "android-reference")]
pub(super) fn local_display(
    mut control: UnixStream,
    mut socket: UnixStream,
    app: &mut std::process::Child,
    errors: &super::android::Diagnostics,
) -> Result<()> {
    let mut output = BufWriter::with_capacity(65536, control.try_clone()?);
    authenticate(&mut socket, &[], true)?;
    session(&mut control, &mut output, &mut socket, Some((app, errors)))
}
