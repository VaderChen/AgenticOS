use anyhow::{Context, Result, bail, ensure};
use std::{
    collections::VecDeque,
    io::{self, BufReader, Read, Write},
    net::Shutdown,
    os::unix::net::UnixStream,
    sync::mpsc::{self, Receiver, RecvTimeoutError},
    thread,
    time::{Duration, Instant},
};

const LIMIT: usize = 16384;
#[derive(Clone, Debug)]
pub struct Frame(pub u8, pub String);
pub fn read_frame(r: &mut impl Read) -> io::Result<Frame> {
    let mut b = [0];
    let mut prefix = false;
    loop {
        r.read_exact(&mut b)?;
        if prefix && b[0] == 0x5a {
            break;
        }
        prefix = b[0] == 0xa5;
    }
    let mut header = [0; 3];
    r.read_exact(&mut header)?;
    let n = u16::from_le_bytes([header[1], header[2]]) as usize;
    if n > LIMIT {
        return Err(io::Error::new(io::ErrorKind::InvalidData, "無效的封包長度"));
    }
    let mut data = vec![0; n];
    r.read_exact(&mut data)?;
    Ok(Frame(
        header[0],
        String::from_utf8(data)
            .map_err(|_| io::Error::new(io::ErrorKind::InvalidData, "無效 UTF-8"))?,
    ))
}
pub fn write_frame(w: &mut impl Write, kind: u8, text: &str) -> io::Result<()> {
    let mut end = text.len().min(LIMIT);
    while !text.is_char_boundary(end) {
        end -= 1;
    }
    let [lo, hi] = (end as u16).to_le_bytes();
    let mut data = Vec::with_capacity(5 + end);
    data.extend([0xa5, 0x5a, kind, lo, hi]);
    data.extend_from_slice(&text.as_bytes()[..end]);
    w.write_all(&data)
}
pub struct Wire {
    writer: UnixStream,
    frames: Receiver<io::Result<Frame>>,
    pending: VecDeque<Frame>,
    sequence: u64,
    clear_pending: std::sync::Arc<std::sync::atomic::AtomicBool>,
}
impl Wire {
    pub fn new(writer: UnixStream) -> io::Result<Self> {
        let mut reader = BufReader::new(writer.try_clone()?);
        let (tx, frames) = mpsc::sync_channel(64);
        let clear_pending = std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false));
        let clear_signal = clear_pending.clone();
        thread::Builder::new()
            .name("guest-uart".into())
            .spawn(move || {
                loop {
                    let frame = read_frame(&mut reader);
                    if matches!(&frame, Ok(Frame(b';',v)) if v.is_empty()) {
                        clear_signal.store(true, std::sync::atomic::Ordering::Release);
                    }
                    let end = frame.is_err();
                    if tx.send(frame).is_err() || end {
                        break;
                    }
                }
            })?;
        Ok(Self {
            writer,
            frames,
            pending: VecDeque::new(),
            sequence: 0,
            clear_pending,
        })
    }
    pub(crate) fn clear_requested(&self) -> bool {
        self.clear_pending
            .load(std::sync::atomic::Ordering::Acquire)
    }
    pub(crate) fn acknowledge_clear(&self) {
        self.clear_pending
            .store(false, std::sync::atomic::Ordering::Release);
    }
    pub fn send(&mut self, kind: u8, text: &str) -> Result<()> {
        Ok(write_frame(&mut self.writer, kind, text)?)
    }
    pub fn send_text(&mut self, first: u8, continuation: u8, mut text: &str) -> Result<()> {
        let mut kind = first;
        loop {
            let mut end = text.len().min(LIMIT);
            while !text.is_char_boundary(end) {
                end -= 1;
            }
            self.send(kind, &text[..end])?;
            text = &text[end..];
            if text.is_empty() {
                return Ok(());
            }
            kind = continuation;
        }
    }
    fn receive(&self, deadline: Option<Instant>) -> io::Result<Frame> {
        let eof = || io::Error::new(io::ErrorKind::UnexpectedEof, "客體連線已結束");
        if let Some(until) = deadline {
            self.frames
                .recv_timeout(until.saturating_duration_since(Instant::now()))
                .map_err(|e| match e {
                    RecvTimeoutError::Disconnected => eof(),
                    RecvTimeoutError::Timeout => io::ErrorKind::TimedOut.into(),
                })?
        } else {
            self.frames.recv().map_err(|_| eof())?
        }
    }
    pub fn next_frame(&mut self, deadline: Option<Instant>) -> io::Result<Frame> {
        if let Some(f) = self.pending.pop_front() {
            return Ok(f);
        }
        self.receive(deadline)
    }
    pub fn kernel_call(&mut self, name: &str, path: &str, content: &str) -> Result<String> {
        ensure!(
            path.len() < 96
                && content.len() <= 4096
                && !path.contains(['\0', '\r', '\n', '\t'])
                && !content.contains('\0'),
            "invalid_kernel_arguments"
        );
        self.sequence += 1;
        let id = self.sequence.to_string();
        self.send(b'R', &format!("{id}\t{name}\t{path}\t{content}"))?;
        let until = Instant::now() + Duration::from_secs(8);
        loop {
            let f = self
                .receive(Some(until))
                .context("kernel_reply_unavailable")?;
            if f.0 != b'r' {
                ensure!(self.pending.len() < 64, "kernel_queue_full");
                self.pending.push_back(f);
                continue;
            }
            let mut parts = f.1.splitn(3, '\t');
            if parts.next() != Some(&id) {
                continue;
            }
            let status = parts.next();
            let value = parts.next().context("invalid_kernel_reply")?;
            if status != Some("ok") {
                bail!("kernel: {value}")
            }
            return Ok(value.into());
        }
    }
}
impl Drop for Wire {
    fn drop(&mut self) {
        let _ = self.writer.shutdown(Shutdown::Both);
    }
}
