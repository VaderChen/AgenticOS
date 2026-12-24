use crate::process;
use anyhow::{Context, Result, ensure};
use std::{
    io::{self, Read, Write},
    os::fd::{AsRawFd, FromRawFd, OwnedFd},
    process::{Child, Command, Stdio},
    time::{Duration, Instant},
};

const STEREO_FRAME: usize = 4;
const SURROUND_FRAME: usize = 16;
// 寫入量維持在 Linux PIPE_BUF 以內。播放端忙碌時可放棄整批，保持 PCM 聲道對齊。
const PIPE_BATCH: usize = 4096;
const IDLE: Duration = Duration::from_secs(2);
const SURROUND_HEADER: &[u8; 8] = b"AOSPCM2\n";

// 舊工作階段沒有前導資訊。未收到八聲道標頭時，將預讀的位元組原樣交回 PCM 緩衝區。
fn start_stream(
    input: &mut impl Read,
    first: &mut [u8],
    requested: bool,
) -> io::Result<(bool, usize)> {
    if !requested {
        return Ok((false, 0));
    }
    let mut used = 0;
    while used < SURROUND_HEADER.len() {
        match input.read(&mut first[used..SURROUND_HEADER.len()]) {
            Ok(0) => break,
            Ok(n) => used += n,
            Err(error) if error.kind() == io::ErrorKind::Interrupted => continue,
            Err(error) => return Err(error),
        }
    }
    if &first[..used] == SURROUND_HEADER {
        Ok((true, 0))
    } else {
        Ok((false, used))
    }
}

fn write_packet(pipe: &mut dyn Write, samples: &[u8]) -> io::Result<bool> {
    match pipe.write(samples) {
        Ok(n) if n == samples.len() => Ok(true),
        Ok(_) => Err(io::ErrorKind::WriteZero.into()),
        Err(e)
            if matches!(
                e.kind(),
                io::ErrorKind::WouldBlock | io::ErrorKind::Interrupted
            ) =>
        {
            Ok(false)
        }
        Err(e) => Err(e),
    }
}

// 每次寫入不超過 PIPE_BUF，避免部分樣本落入下一批。暫時塞滿時，
// 播放器初始化期間共用同一個期限，之後依批次長度等待，最多 10 ms。
fn send_batch(
    pipe: &mut (impl Write + AsRawFd),
    samples: &[u8],
    unit: usize,
    startup: &mut Option<Instant>,
) -> io::Result<bool> {
    debug_assert!(samples.len() <= PIPE_BATCH && samples.len() % unit == 0);
    if write_packet(pipe, samples)? {
        return Ok(true);
    }
    let mut waiter = libc::pollfd {
        fd: pipe.as_raw_fd(),
        events: libc::POLLOUT,
        revents: 0,
    };
    let ms = (samples.len() / unit).div_ceil(48).min(10) as i32;
    // 第一次管線寫滿可能是 ALSA 尚在載入 HRTF。只給一次啟動寬限，
    // 等待時讓上游管線自然限流，不另外配置整秒的音訊緩衝區。
    let ms = startup.take().map_or(ms, |deadline| {
        ms.max(
            deadline
                .saturating_duration_since(Instant::now())
                .as_millis() as i32,
        )
    });
    // SAFETY: waiter 在整個呼叫期間有效，且只傳入一個描述元。
    let ready = unsafe { libc::poll(&mut waiter, 1, ms) };
    if ready < 0 {
        let error = io::Error::last_os_error();
        if error.kind() != io::ErrorKind::Interrupted {
            return Err(error);
        }
    }
    if ready <= 0 {
        return Ok(false);
    }
    write_packet(pipe, samples)
}

fn alsa_order(samples: &mut [u8]) {
    // 客體傳 FC、LFE、BL、BR，ALSA 的同一段依序為 RL、RR、FC、LFE。
    for frame in samples.chunks_exact_mut(SURROUND_FRAME) {
        frame[4..12].rotate_left(4);
    }
}

pub fn run(requested: Option<&str>) -> Result<()> {
    ensure!(
        matches!(requested, None | Some("standard" | "large")),
        "未知的耳機空間音訊設定"
    );
    let descriptor = unsafe { libc::fcntl(libc::STDIN_FILENO, libc::F_DUPFD_CLOEXEC, 3) };
    if descriptor < 0 {
        return Err(io::Error::last_os_error().into());
    }
    let mut input = std::fs::File::from(unsafe { OwnedFd::from_raw_fd(descriptor) });
    let mut waiter = libc::pollfd {
        fd: input.as_raw_fd(),
        events: libc::POLLIN,
        revents: 0,
    };
    let mut speaker: Option<Child> = None;
    let mut packet = [0u8; PIPE_BATCH];
    let mut audible = Instant::now();
    let mut retry = audible;
    let mut startup = None;
    let result = (|| -> io::Result<()> {
        let (surround, mut carry) = start_stream(&mut input, &mut packet, requested.is_some())?;
        let unit = if surround {
            SURROUND_FRAME
        } else {
            STEREO_FRAME
        };
        let mut initial = carry >= unit;
        loop {
            let used = if initial {
                initial = false;
                carry
            } else {
                let ready = unsafe { libc::poll(&mut waiter, 1, 250) };
                if ready < 0 {
                    let error = io::Error::last_os_error();
                    if error.kind() == io::ErrorKind::Interrupted {
                        continue;
                    }
                    return Err(error);
                }
                if ready == 0 {
                    if audible.elapsed() >= IDLE {
                        close_browser_speaker(&mut speaker);
                    }
                    continue;
                }
                match input.read(&mut packet[carry..]) {
                    Ok(0) => return Ok(()),
                    Ok(n) => carry + n,
                    Err(error) if error.kind() == io::ErrorKind::Interrupted => continue,
                    Err(error) => return Err(error),
                }
            };
            let complete = used - used % unit;
            if complete > 0 {
                let samples = &mut packet[..complete];
                if samples.iter().any(|byte| *byte != 0) {
                    audible = Instant::now();
                    if speaker.is_none() && audible >= retry {
                        speaker = open_browser_speaker(surround).ok();
                        retry = audible + Duration::from_secs(1);
                        startup = Some(retry);
                    }
                } else if audible.elapsed() >= IDLE {
                    close_browser_speaker(&mut speaker);
                }
                if let Some(pipe) = speaker.as_mut().and_then(|child| child.stdin.as_mut()) {
                    if surround {
                        alsa_order(samples);
                    }
                    if send_batch(pipe, samples, unit, &mut startup).is_err() {
                        close_browser_speaker(&mut speaker);
                    }
                }
            }
            packet.copy_within(complete..used, 0);
            carry = used - complete;
        }
    })();
    // 正常 EOF 先關閉寫端，讓播放器送完剩餘樣本。故障與長時間閒置直接釋放。
    if result.is_ok()
        && let Some(child) = speaker.as_mut()
    {
        drop(child.stdin.take());
        if process::wait_until(child, Instant::now() + Duration::from_secs(1)).is_ok() {
            speaker = None;
        }
    }
    close_browser_speaker(&mut speaker);
    result.context("瀏覽器音訊傳輸中斷")
}

/// 與瀏覽器共用裝置選擇、空間音訊和程序生命週期。接受 48 kHz、雙聲道 S16_LE。
pub struct PcmSpeaker {
    child: Option<Child>,
}
impl PcmSpeaker {
    pub fn open() -> io::Result<Self> {
        Ok(Self {
            child: Some(open_browser_speaker(false)?),
        })
    }
    /// 桌面計時器不能等待裝置，塞滿時保留聲道對齊並丟棄整批。
    pub fn send(&mut self, pcm: &[u8]) -> io::Result<bool> {
        if pcm.len() > PIPE_BATCH || pcm.len() % STEREO_FRAME != 0 {
            return Err(io::ErrorKind::InvalidInput.into());
        }
        let pipe = self
            .child
            .as_mut()
            .and_then(|c| c.stdin.as_mut())
            .ok_or(io::ErrorKind::BrokenPipe)?;
        write_packet(pipe, pcm)
    }
}
impl Drop for PcmSpeaker {
    fn drop(&mut self) {
        close_browser_speaker(&mut self.child);
    }
}

fn open_browser_speaker(surround: bool) -> std::io::Result<Child> {
    let mut player = if surround || crate::device::audio_devices::system_spatial_enabled() {
        let mut cmd =
            crate::device::audio_devices::alsa_player("default", if surround { 8 } else { 2 });
        // 八聲道每 5 ms 為 3840 位元組，單一週期可放進一個管線頁面。
        cmd.args(["--period-time=5000", "--buffer-time=100000"]);
        cmd
    } else {
        let mut player = Command::new("/opt/agenticos/voice/play");
        crate::device::audio_devices::configure_voice(
            &mut player,
            crate::device::audio_devices::Direction::Output,
        );
        player.arg("--pcm");
        player
    };
    process::stop_with_parent(&mut player);
    player
        .stdin(Stdio::piped())
        .stdout(Stdio::null())
        .stderr(Stdio::null());
    let child = player.spawn()?;
    let fd = child.stdin.as_ref().map(AsRawFd::as_raw_fd);
    // 喇叭暫時忙碌時丟棄整批取樣，避免阻塞瀏覽器或破壞聲道對齊。
    if fd.is_some_and(|fd| unsafe { libc::fcntl(fd, libc::F_SETFL, libc::O_NONBLOCK) } == 0) {
        return Ok(child);
    }
    close_browser_speaker(&mut Some(child));
    Err(io::Error::other("無法開啟音訊播放管線"))
}

fn close_browser_speaker(speaker: &mut Option<Child>) {
    if let Some(mut child) = speaker.take() {
        let _ = child.kill();
        let _ = child.wait();
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn surround_frames_preserve_channel_identity() {
        let mut samples = [0u8; 32];
        for (i, byte) in samples.iter_mut().enumerate() {
            *byte = i as u8;
        }
        alsa_order(&mut samples);
        for (index, frame) in samples.chunks_exact(16).enumerate() {
            for (sample, channel) in frame.chunks_exact(2).zip([0, 1, 4, 5, 2, 3, 6, 7]) {
                let start = (16 * index + 2 * channel) as u8;
                assert_eq!(sample, [start, start + 1]);
            }
        }
    }

    #[test]
    fn full_pipe_drops_only_complete_batches_and_recovers() {
        let (mut reader, mut sink) = io::pipe().unwrap();
        assert_eq!(
            unsafe { libc::fcntl(sink.as_raw_fd(), libc::F_SETFL, libc::O_NONBLOCK) },
            0
        );
        let data = [42; PIPE_BATCH];
        let mut used = 0;
        while let Ok(n) = sink.write(&data) {
            used += n;
        }
        assert!(!send_batch(&mut sink, &data, SURROUND_FRAME, &mut None).unwrap());
        // 延遲讀取超過一般批次的等待時間，驗證啟動寬限只使用一次。
        let consumer = std::thread::spawn(move || {
            std::thread::sleep(Duration::from_millis(30));
            let mut received = Vec::new();
            reader.read_to_end(&mut received).unwrap();
            received
        });
        let mut startup = Some(Instant::now() + Duration::from_secs(1));
        assert!(send_batch(&mut sink, &[17; PIPE_BATCH], STEREO_FRAME, &mut startup).unwrap());
        drop(sink);
        let received = consumer.join().unwrap();
        assert_eq!(received.len(), used + PIPE_BATCH);
        assert!(received[..used].iter().all(|v| *v == 42));
        assert_eq!(received[used..], [17; PIPE_BATCH]);
    }

    #[test]
    fn surround_is_explicit_and_legacy_pcm_is_unchanged() {
        struct Fragmented<'a>(&'a [u8]);
        impl Read for Fragmented<'_> {
            fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
                let size = buf.len().min(3);
                self.0.read(&mut buf[..size])
            }
        }
        let mut prefix = [0; 8];
        let mut input = Fragmented(b"AOSPCM2\n\x01\x02\x03\x04");
        assert!(matches!(
            start_stream(&mut input, &mut prefix, true),
            Ok((true, 0))
        ));
        assert_eq!(input.0, b"\x01\x02\x03\x04");

        let stereo = b"\x11\xff\x99\x00";
        let mut input = Fragmented(stereo);
        assert!(matches!(
            start_stream(&mut input, &mut prefix, true),
            Ok((false, 4))
        ));
        assert_eq!(&prefix[..4], stereo);
        assert!(matches!(
            start_stream(&mut Fragmented(stereo), &mut prefix, false),
            Ok((false, 0))
        ));
    }
}
