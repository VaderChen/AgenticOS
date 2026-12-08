//! RFB 編碼放在低權限程序。只有桌面核對 Unix peer UID 後才傳入 Viewer 的描述符。
use anyhow::{Context, Result, bail, ensure};
use std::{
    io::{self, BufReader, BufWriter, Read, Write},
    mem::size_of,
    net::Shutdown,
    os::{
        fd::{AsRawFd, FromRawFd, OwnedFd},
        unix::net::UnixStream,
    },
    sync::{Condvar, Mutex},
    thread,
    time::Duration,
};

const FRAME_INTERVAL: Duration = Duration::from_millis(40);
const HANDSHAKE_TIMEOUT: Duration = Duration::from_secs(10);
const IO_TIMEOUT: Duration = Duration::from_secs(5);

pub fn run() -> Result<()> {
    // SAFETY: F_DUPFD_CLOEXEC 複製由桌面提供的 socket，成功時取得獨立所有權。
    let fd = unsafe { libc::fcntl(libc::STDIN_FILENO, libc::F_DUPFD_CLOEXEC, 3) };
    if fd < 0 {
        return Err(io::Error::last_os_error().into());
    }
    let desktop = UnixStream::from(unsafe { OwnedFd::from_raw_fd(fd) });
    desktop.set_read_timeout(Some(IO_TIMEOUT))?;
    desktop.set_write_timeout(Some(IO_TIMEOUT))?;
    let viewer = receive_viewer(&desktop)?;
    serve(desktop, viewer)
}

fn receive_viewer(desktop: &UnixStream) -> Result<UnixStream> {
    let mut byte = 0u8;
    let mut payload = libc::iovec {
        iov_base: (&mut byte as *mut u8).cast(),
        iov_len: 1,
    };
    // usize 陣列提供 cmsghdr 所需對齊，並保有足夠的 CMSG_SPACE。
    let mut control = [0usize; 4];
    // SAFETY: 附屬緩衝區與 iovec 在 recvmsg 完成前皆有效，檔案描述符由核心填入。
    unsafe {
        let mut msg: libc::msghdr = std::mem::zeroed();
        msg.msg_iov = &mut payload;
        msg.msg_iovlen = 1;
        msg.msg_control = control.as_mut_ptr().cast();
        msg.msg_controllen = size_of::<[usize; 4]>() as _;
        let count = libc::recvmsg(desktop.as_raw_fd(), &mut msg, libc::MSG_CMSG_CLOEXEC);
        if count < 0 {
            return Err(io::Error::last_os_error().into());
        }
        let header = libc::CMSG_FIRSTHDR(&msg);
        ensure!(count == 1 && !header.is_null(), "缺少 VNC 連線描述符");
        ensure!(
            (*header).cmsg_level == libc::SOL_SOCKET
                && (*header).cmsg_type == libc::SCM_RIGHTS
                && (*header).cmsg_len as usize >= libc::CMSG_LEN(size_of::<i32>() as _) as usize,
            "無效的 VNC 連線描述符"
        );
        let viewer = OwnedFd::from_raw_fd(libc::CMSG_DATA(header).cast::<i32>().read_unaligned());
        ensure!(
            byte == b'V' && msg.msg_flags & libc::MSG_CTRUNC == 0,
            "無效的 VNC 連線交接"
        );
        Ok(viewer.into())
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct Rect {
    x: usize,
    y: usize,
    w: usize,
    h: usize,
}
impl Rect {
    fn union(self, other: Self) -> Self {
        let x = self.x.min(other.x);
        let y = self.y.min(other.y);
        Self {
            x,
            y,
            w: (self.x + self.w).max(other.x + other.w) - x,
            h: (self.y + self.h).max(other.y + other.h) - y,
        }
    }
}

#[derive(Clone, Copy)]
struct PixelFormat {
    bits: u8,
    big_endian: bool,
    max: [u16; 3],
    shift: [u8; 3],
}
impl PixelFormat {
    const DEFAULT: Self = Self {
        bits: 32,
        big_endian: false,
        max: [255; 3],
        shift: [16, 8, 0],
    };
    fn parse(bytes: &[u8]) -> Result<Self> {
        let bits = bytes[0];
        ensure!(
            matches!(bits, 8 | 16 | 32)
                && bytes[1] > 0
                && bytes[1] <= bits
                && bytes[2] <= 1
                && bytes[3] == 1,
            "不支援的 VNC 像素格式"
        );
        let max = [be16(&bytes[4..6]), be16(&bytes[6..8]), be16(&bytes[8..10])];
        let shift = [bytes[10], bytes[11], bytes[12]];
        let mut occupied = 0u64;
        for (&max, &shift) in max.iter().zip(&shift) {
            ensure!(
                max != 0 && (u32::from(max) + 1).is_power_of_two() && shift < bits,
                "無效的 VNC 色彩通道"
            );
            let mask = u64::from(max) << shift;
            ensure!(
                mask < (1u64 << bits) && occupied & mask == 0,
                "重疊或超出範圍的 VNC 色彩通道"
            );
            occupied |= mask;
        }
        ensure!(
            occupied.count_ones() <= u32::from(bytes[1]),
            "VNC 色彩通道超出深度"
        );
        Ok(Self {
            bits,
            big_endian: bytes[2] != 0,
            max,
            shift,
        })
    }
    fn write_pixel(self, rgb: &[u8], row: &mut Vec<u8>) {
        if self.bits == 32 && !self.big_endian && self.max == [255; 3] && self.shift == [16, 8, 0] {
            row.extend_from_slice(&[rgb[2], rgb[1], rgb[0], 0]);
            return;
        }
        let mut value = 0u32;
        for (index, &channel) in rgb.iter().enumerate() {
            let scaled = (u32::from(channel) * u32::from(self.max[index]) + 127) / 255;
            value |= scaled << self.shift[index];
        }
        let bytes = usize::from(self.bits / 8);
        if self.big_endian {
            row.extend_from_slice(&value.to_be_bytes()[4 - bytes..]);
        } else {
            row.extend_from_slice(&value.to_le_bytes()[..bytes]);
        }
    }
}

fn be16(bytes: &[u8]) -> u16 {
    u16::from_be_bytes([bytes[0], bytes[1]])
}
fn send_packet(desktop: &Mutex<UnixStream>, packet: [u8; 8]) -> Result<()> {
    desktop.lock().unwrap().write_all(&packet)?;
    Ok(())
}

#[derive(Default)]
struct Frame {
    width: usize,
    height: usize,
    rgb: Vec<u8>,
}
impl Frame {
    fn capture(&mut self, reader: &mut impl Read, desktop: &Mutex<UnixStream>) -> Result<bool> {
        // 舊桌面會忽略第二個位元組，仍回傳完整畫面或無變更通知。
        send_packet(desktop, *b"F\x01\0\0\0\0\0\0")?;
        let mut header = [0; 8];
        reader.read_exact(&mut header)?;
        let width = usize::from(u16::from_le_bytes([header[2], header[3]]));
        let height = usize::from(u16::from_le_bytes([header[4], header[5]]));
        ensure!(
            width > 0 && height > 0 && width <= 4096 && height <= 4096,
            "畫面尺寸超出 VNC 範圍"
        );
        if self.width != 0 {
            ensure!(
                (self.width, self.height) == (width, height),
                "顯示器尺寸已變更，請重新連線"
            );
        }
        self.width = width;
        self.height = height;
        match header[0] {
            b'N' if !self.rgb.is_empty() => Ok(false),
            b'F' => {
                self.rgb.resize(width * height * 3, 0);
                reader.read_exact(&mut self.rgb)?;
                Ok(true)
            }
            b'D' if !self.rgb.is_empty() && (1..=4).contains(&header[1]) => {
                for _ in 0..header[1] {
                    self.read_patch(reader)?;
                }
                Ok(true)
            }
            _ => bail!("無效的桌面影格"),
        }
    }

    fn read_patch(&mut self, reader: &mut impl Read) -> Result<()> {
        let mut bounds = [0; 8];
        reader.read_exact(&mut bounds)?;
        let [x, y, w, h] = std::array::from_fn(|i| {
            usize::from(u16::from_le_bytes([bounds[i * 2], bounds[i * 2 + 1]]))
        });
        ensure!(
            w > 0 && h > 0 && x + w <= self.width && y + h <= self.height,
            "桌面更新區域超出畫面"
        );
        for line in y..y + h {
            let start = (line * self.width + x) * 3;
            reader.read_exact(&mut self.rgb[start..start + w * 3])?;
        }
        Ok(())
    }

    fn clamp(&self, rect: Rect) -> Option<Rect> {
        let w = rect.w.min(self.width.saturating_sub(rect.x));
        let h = rect.h.min(self.height.saturating_sub(rect.y));
        (w > 0 && h > 0).then_some(Rect { w, h, ..rect })
    }
}

fn handshake(viewer: &mut UnixStream, frame: &Frame) -> Result<()> {
    viewer.write_all(b"RFB 003.008\n")?;
    let mut version = [0; 12];
    viewer.read_exact(&mut version)?;
    match &version {
        b"RFB 003.003\n" => viewer.write_all(&1u32.to_be_bytes())?,
        b"RFB 003.007\n" | b"RFB 003.008\n" => {
            // Viewer 已經由 SSH 驗證。None 只會出現在 UID 限制的 Unix 連線中。
            viewer.write_all(&[1, 1])?;
            let mut choice = [0];
            viewer.read_exact(&mut choice)?;
            ensure!(choice[0] == 1, "VNC Viewer 未選擇支援的安全類型");
            if &version == b"RFB 003.008\n" {
                viewer.write_all(&0u32.to_be_bytes())?;
            }
        }
        _ => bail!("不支援的 VNC 版本"),
    }
    let mut shared = [0];
    viewer.read_exact(&mut shared)?;
    let title = b"AgenticOS VNC Screen Sharing";
    let mut init = Vec::with_capacity(24 + title.len());
    init.extend((frame.width as u16).to_be_bytes());
    init.extend((frame.height as u16).to_be_bytes());
    init.extend([32, 24, 0, 1, 0, 255, 0, 255, 0, 255, 16, 8, 0, 0, 0, 0]);
    init.extend((title.len() as u32).to_be_bytes());
    init.extend(title);
    viewer.write_all(&init)?;
    Ok(())
}

#[cfg(test)]
mod handshake_tests {
    use super::*;

    #[test]
    fn advertises_vnc_screen_sharing_to_standard_viewers() -> Result<()> {
        let frame = Frame { width: 800, height: 600, rgb: Vec::new() };
        for (version, start, requested) in [
            (b"RFB 003.003\n", &[0, 0, 0, 1][..], &[1][..]),
            (b"RFB 003.007\n", &[1, 1][..], &[1, 1][..]),
            (b"RFB 003.008\n", &[1, 1, 0, 0, 0, 0][..], &[1, 1][..]),
        ] {
            let (mut server, mut client) = UnixStream::pair()?;
            client.write_all(version)?;
            client.write_all(requested)?;
            handshake(&mut server, &frame)?;
            drop(server);
            let mut reply = Vec::new();
            client.read_to_end(&mut reply)?;
            assert_eq!(&reply[..12], b"RFB 003.008\n");
            assert_eq!(&reply[12..12+start.len()], start);
            let init = &reply[12+start.len()..];
            assert_eq!(be16(&init[..2]), 800);
            assert_eq!(be16(&init[2..4]), 600);
            assert_eq!(&init[24..], b"AgenticOS VNC Screen Sharing");
        }
        Ok(())
    }
}

#[derive(Clone, Copy)]
struct Update {
    rect: Rect,
    incremental: bool,
    pixel: PixelFormat,
}
struct State {
    pending: Option<Update>,
    stopped: bool,
}
struct Updates {
    state: Mutex<State>,
    awake: Condvar,
}
impl Updates {
    fn request(&self, mut update: Update) {
        let mut state = self.state.lock().unwrap();
        if let Some(older) = state.pending {
            update.rect = older.rect.union(update.rect);
            update.incremental &= older.incremental;
        }
        state.pending = Some(update);
        self.awake.notify_one();
    }
}

fn serve(desktop: UnixStream, mut viewer: UnixStream) -> Result<()> {
    let mut capture = BufReader::new(desktop.try_clone()?);
    let desktop_writer = Mutex::new(desktop);
    let mut frame = Frame::default();
    frame.capture(&mut capture, &desktop_writer)?;
    viewer.set_read_timeout(Some(HANDSHAKE_TIMEOUT))?;
    viewer.set_write_timeout(Some(IO_TIMEOUT))?;
    handshake(&mut viewer, &frame)?;
    viewer.set_read_timeout(None)?;
    send_packet(&desktop_writer, *b"A\0\0\0\0\0\0\0")?;

    let updates = Updates {
        state: Mutex::new(State {
            pending: None,
            stopped: false,
        }),
        awake: Condvar::new(),
    };
    let mut output = BufWriter::with_capacity(64 * 1024, viewer.try_clone()?);
    let (width, height) = (frame.width, frame.height);
    thread::scope(|scope| {
        let sender = scope.spawn(|| {
            let result = send_updates(
                &updates,
                &mut frame,
                &mut capture,
                &desktop_writer,
                &mut output,
            );
            let _ = output.get_ref().shutdown(Shutdown::Both);
            result
        });
        let input = read_viewer(&mut viewer, &desktop_writer, &updates, width, height);
        {
            let mut state = updates.state.lock().unwrap();
            state.stopped = true;
            updates.awake.notify_one();
        }
        let _ = viewer.shutdown(Shutdown::Both);
        let _ = desktop_writer.lock().unwrap().shutdown(Shutdown::Both);
        let sent = sender.join().expect("VNC 影格執行緒異常");
        if let Err(error) = &sent {
            if error.downcast_ref::<io::Error>().is_none_or(|error| {
                !matches!(
                    error.kind(),
                    io::ErrorKind::Interrupted
                        | io::ErrorKind::UnexpectedEof
                        | io::ErrorKind::BrokenPipe
                )
            }) {
                return sent;
            }
        }
        input
    })
}

fn read_viewer(
    viewer: &mut UnixStream,
    desktop: &Mutex<UnixStream>,
    updates: &Updates,
    width: usize,
    height: usize,
) -> Result<()> {
    let mut pixel = PixelFormat::DEFAULT;
    let mut packet = [0; 19];
    loop {
        match viewer.read(&mut packet[..1]) {
            Ok(0) => return Ok(()),
            Err(error) if error.kind() == io::ErrorKind::Interrupted => continue,
            Err(error) => return Err(error.into()),
            Ok(_) => {}
        }
        match packet[0] {
            0 => {
                viewer.read_exact(&mut packet)?;
                pixel = PixelFormat::parse(&packet[3..])?;
            }
            2 => {
                viewer.read_exact(&mut packet[..3])?;
                let len = u64::from(be16(&packet[1..3])) * 4;
                ensure!(len <= 4096, "VNC 編碼清單過長");
                discard(viewer, len)?;
            }
            3 => {
                viewer.read_exact(&mut packet[..9])?;
                let rect = Rect {
                    x: be16(&packet[1..3]).into(),
                    y: be16(&packet[3..5]).into(),
                    w: be16(&packet[5..7]).into(),
                    h: be16(&packet[7..9]).into(),
                };
                updates.request(Update {
                    rect,
                    incremental: packet[0] != 0,
                    pixel,
                });
            }
            4 => {
                viewer.read_exact(&mut packet[..7])?;
                let keysym = u32::from_be_bytes(packet[3..7].try_into()?);
                if let Some(key) = scan_code(keysym) {
                    send_packet(
                        desktop,
                        [b'K', u8::from(packet[0] != 0), key, 0, 0, 0, 0, 0],
                    )?;
                }
            }
            5 => {
                viewer.read_exact(&mut packet[..5])?;
                let x = be16(&packet[1..3]).min((width - 1) as u16).to_le_bytes();
                let y = be16(&packet[3..5]).min((height - 1) as u16).to_le_bytes();
                send_packet(desktop, [b'P', packet[0], x[0], x[1], y[0], y[1], 0, 0])?;
            }
            6 => {
                viewer.read_exact(&mut packet[..7])?;
                let len = u64::from(u32::from_be_bytes(packet[3..7].try_into()?));
                ensure!(len <= 1024 * 1024, "VNC 剪貼簿內容超出限制");
                discard(viewer, len)?;
            }
            _ => bail!("不支援的 VNC 用戶端訊息"),
        }
    }
}

fn discard(reader: &mut UnixStream, len: u64) -> Result<()> {
    ensure!(
        io::copy(&mut reader.take(len), &mut io::sink())? == len,
        "VNC 訊息中斷"
    );
    Ok(())
}

fn send_updates(
    updates: &Updates,
    frame: &mut Frame,
    capture: &mut impl Read,
    desktop: &Mutex<UnixStream>,
    output: &mut impl Write,
) -> Result<()> {
    let mut previous = vec![0; frame.rgb.len()];
    let mut row = Vec::new();
    let mut pending: Option<Update> = None;
    let mut empty_area = None;
    let mut first = true;
    loop {
        let mut state = updates.state.lock().unwrap();
        while !state.stopped && state.pending.is_none() && pending.is_none() {
            state = updates.awake.wait(state).unwrap();
        }
        if state.stopped {
            return Ok(());
        }
        if let Some(new) = state.pending.take() {
            pending = Some(match pending {
                Some(old) => Update {
                    rect: new.rect.union(old.rect),
                    incremental: new.incremental && old.incremental,
                    pixel: new.pixel,
                },
                None => new,
            });
        }
        drop(state);
        let mut update = pending.context("缺少 VNC 影格請求")?;
        update.incremental &= !first;
        let area = frame.clamp(update.rect);
        let changed = area.is_some() && frame.capture(capture, desktop)?;
        if changed || !update.incremental || area.is_none() || empty_area != area {
            if write_update(output, frame, &mut previous, &mut row, update, area)? {
                pending = None;
                empty_area = None;
                first &= area.is_none();
            } else {
                empty_area = area;
            }
        }
        let state = updates.state.lock().unwrap();
        // 限制擷取頻率，鍵鼠輸入仍走獨立的接收執行緒。
        let _ = updates
            .awake
            .wait_timeout_while(state, FRAME_INTERVAL, |state| !state.stopped)
            .unwrap();
    }
}

fn write_update(
    output: &mut impl Write,
    frame: &Frame,
    previous: &mut [u8],
    row: &mut Vec<u8>,
    update: Update,
    area: Option<Rect>,
) -> Result<bool> {
    const TILE: usize = 64;
    let mut rectangles = Vec::new();
    if let Some(area) = area {
        if update.incremental {
            for y in (area.y..area.y + area.h).step_by(TILE) {
                for x in (area.x..area.x + area.w).step_by(TILE) {
                    let tile = Rect {
                        x,
                        y,
                        w: TILE.min(area.x + area.w - x),
                        h: TILE.min(area.y + area.h - y),
                    };
                    if (y..y + tile.h).any(|line| {
                        let offset = (line * frame.width + x) * 3;
                        frame.rgb[offset..offset + tile.w * 3]
                            != previous[offset..offset + tile.w * 3]
                    }) {
                        rectangles.push(tile);
                    }
                }
            }
            if rectangles.is_empty() {
                return Ok(false);
            }
        } else {
            rectangles.push(area);
        }
    }
    output.write_all(&[0, 0])?;
    output.write_all(&(rectangles.len() as u16).to_be_bytes())?;
    for rect in rectangles {
        for value in [rect.x, rect.y, rect.w, rect.h] {
            output.write_all(&(value as u16).to_be_bytes())?;
        }
        output.write_all(&0u32.to_be_bytes())?;
        for y in rect.y..rect.y + rect.h {
            let offset = (y * frame.width + rect.x) * 3;
            let range = offset..offset + rect.w * 3;
            let rgb = &frame.rgb[range.clone()];
            row.clear();
            for pixel in rgb.chunks_exact(3) {
                update.pixel.write_pixel(pixel, row);
            }
            output.write_all(row)?;
            previous[range].copy_from_slice(rgb);
        }
    }
    output.flush()?;
    Ok(true)
}

fn scan_code(keysym: u32) -> Option<u8> {
    if let Ok(ascii) = u8::try_from(keysym) {
        for (scan, keys) in [
            (2, b"1234567890".as_slice()),
            (16, b"qwertyuiop"),
            (30, b"asdfghjkl"),
            (44, b"zxcvbnm"),
        ] {
            if let Some(index) = keys
                .iter()
                .position(|&key| key == ascii.to_ascii_lowercase())
            {
                return Some(scan + index as u8);
            }
        }
    }
    Some(match keysym {
        0x20 => 57,
        0x21 => 2,
        0x22 => 40,
        0x23 => 4,
        0x24 => 5,
        0x25 => 6,
        0x26 => 8,
        0x27 => 40,
        0x28 => 10,
        0x29 => 11,
        0x2a => 9,
        0x2b => 13,
        0x2c => 51,
        0x2d => 12,
        0x2e => 52,
        0x2f => 53,
        0x3a | 0x3b => 39,
        0x3c => 51,
        0x3d => 13,
        0x3e => 52,
        0x3f => 53,
        0x40 => 3,
        0x5b | 0x7b => 26,
        0x5c | 0x7c => 43,
        0x5d | 0x7d => 27,
        0x5e => 7,
        0x5f => 12,
        0x60 | 0x7e => 41,
        0xff08 => 14,
        0xff09 | 0xfe20 => 15,
        0xff0d => 28,
        0xff1b => 1,
        0xff50 => 102,
        0xff51 => 105,
        0xff52 => 103,
        0xff53 => 106,
        0xff54 => 108,
        0xff55 => 104,
        0xff56 => 109,
        0xff57 => 107,
        0xff63 => 110,
        0xffff => 111,
        0xff8d => 96,
        0xffaa => 55,
        0xffab => 78,
        0xffad => 74,
        0xffae => 83,
        0xffaf => 98,
        0xffb0 => 82,
        0xffb1 => 79,
        0xffb2 => 80,
        0xffb3 => 81,
        0xffb4 => 75,
        0xffb5 => 76,
        0xffb6 => 77,
        0xffb7 => 71,
        0xffb8 => 72,
        0xffb9 => 73,
        0xffbe..=0xffc7 => 59 + (keysym - 0xffbe) as u8,
        0xffc8 => 87,
        0xffc9 => 88,
        0xffe1 => 42,
        0xffe2 => 54,
        0xffe3 => 29,
        0xffe4 => 97,
        0xffe5 => 58,
        0xffe7 | 0xffeb => 125,
        0xffe8 | 0xffec => 126,
        0xffe9 => 56,
        0xffea => 100,
        _ => return None,
    })
}
