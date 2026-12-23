//! 固定格式的影音封包。子程序只能透過工作階段的本機 socket 傳回已解碼資料。
use super::*;
use std::{
    io::{Read, Write},
    os::{fd::OwnedFd, unix::net::UnixStream},
    process::{Child, Command, Stdio},
    time::Duration,
};

pub(super) struct Frame {
    pub(super) tag: u32,
    pub(super) hardware: bool,
    pub(super) a: u32,
    pub(super) b: u32,
    pub(super) pts: u64,
    pub(super) data: Vec<u8>,
}
pub(super) struct Decoder {
    process: Child,
    io: UnixStream,
    hardware: bool,
}
impl Drop for Decoder {
    fn drop(&mut self) {
        let _ = self.process.kill();
        let _ = self.process.wait();
    }
}
impl Decoder {
    fn open(video: bool) -> Result<(Self, u32)> {
        let path = package::native_path().with_file_name("agenticos-android-codec");
        let (io, peer) = UnixStream::pair()?;
        let timeout = Some(Duration::from_secs(3));
        io.set_read_timeout(timeout)?;
        io.set_write_timeout(timeout)?;
        let mut command = Command::new(path);
        if video && cfg!(target_os = "macos") {
            command.arg("--video-accel");
        }
        let child = command
            .env_clear()
            .current_dir("/")
            .stdin(Stdio::from(OwnedFd::from(peer)))
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .spawn()?;
        let mut decoder = Self {
            process: child,
            io,
            hardware: false,
        };
        let [version, mask] = decoder.read::<2>()?;
        ensure!(
            version == 0x31434441 && mask & !0x30f == 0 && (mask >> 8) & !mask == 0,
            "解碼器版本不符"
        );
        Ok((decoder, mask))
    }
    pub(super) fn present() -> u32 {
        static MASK: std::sync::OnceLock<u32> = std::sync::OnceLock::new();
        *MASK.get_or_init(|| {
            Self::open(true)
                .or_else(|_| Self::open(false))
                .map_or(0, |(_, m)| m)
        })
    }
    pub(super) fn hardware(index: usize) -> bool {
        index < 2 && Self::present() & (1 << (index + 8)) != 0
    }
    pub(super) fn configure(index: u32, a: u32, b: u32, csd: &[u8]) -> Result<Self> {
        let video = index < 2 && Self::hardware(index as usize);
        let (mut decoder, mask) = if video {
            Self::open(true).or_else(|_| Self::open(false))?
        } else {
            Self::open(false)?
        };
        ensure!(
            index < 4 && mask & (1 << index) != 0 && csd.len() <= 1048576,
            "此格式沒有可用的解碼器"
        );
        decoder.hardware = index < 2 && mask & (1 << (8 + index)) != 0;
        decoder.send([index, a, b, csd.len() as u32], csd)?;
        ensure!(decoder.read::<6>()? == [0; 6], "解碼器無法接受格式");
        Ok(decoder)
    }
    fn read<const N: usize>(&mut self) -> Result<[u32; N]> {
        let mut words = [0; N];
        for word in &mut words {
            let mut bytes = [0; 4];
            self.io.read_exact(&mut bytes)?;
            *word = u32::from_le_bytes(bytes);
        }
        Ok(words)
    }
    fn send(&mut self, words: [u32; 4], data: &[u8]) -> Result<()> {
        let mut header = [0; 16];
        for (dest, n) in header.chunks_exact_mut(4).zip(words) {
            dest.copy_from_slice(&n.to_le_bytes());
        }
        self.io.write_all(&header)?;
        self.io.write_all(data)?;
        Ok(())
    }
    pub(super) fn submit(&mut self, op: u32, data: &[u8], time: u64) -> Result<Vec<Frame>> {
        ensure!(data.len() <= 4194304, "壓縮封包過大");
        self.send(
            [op, data.len() as u32, time as u32, (time >> 32) as u32],
            data,
        )?;
        let mut frames = Vec::new();
        let mut bytes = 0;
        loop {
            let [tag, a, b, lo, hi, size] = self.read::<6>()?;
            if tag == 0 {
                ensure!([a, b, lo, hi, size] == [0; 5], "解碼器回應不符");
                return Ok(frames);
            }
            let hardware = tag == 3 && self.hardware;
            let tag = if hardware { 1 } else { tag };
            ensure!(
                match tag {
                    1 =>
                        (1..=4096).contains(&a)
                            && (1..=4096).contains(&b)
                            && a * b <= 4194304
                            && size == a * b * 4,
                    2 =>
                        (8000..=192000).contains(&a)
                            && (1..=2).contains(&b)
                            && (1..=65536 * b * 2).contains(&size)
                            && size % (b * 2) == 0,
                    _ => false,
                },
                "解碼畫格尺寸不符"
            );
            bytes += size;
            ensure!(
                frames.len() < 32 && bytes <= 32 * 1024 * 1024,
                "解碼輸出超限"
            );
            let mut data = vec![0; size as usize];
            self.io.read_exact(&mut data)?;
            frames.push(Frame {
                tag,
                hardware,
                a,
                b,
                pts: lo as u64 | ((hi as u64) << 32),
                data,
            });
        }
    }
}
