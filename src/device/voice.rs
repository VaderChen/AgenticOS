use crate::{fault, process, valid_language};
use anyhow::{Context, Result};
use opencc_fmmseg::OpenCC;
use serde::Deserialize;
use std::{
    env,
    io::{Read, Write},
    os::unix::process::CommandExt,
    path::{Path, PathBuf},
    process::{Child, Command, Stdio},
    sync::{
        Arc,
        atomic::{AtomicBool, AtomicU8, Ordering},
    },
    thread::{self, JoinHandle},
    time::{Duration, Instant},
};

#[cfg(target_os = "linux")]
mod browser_audio;
#[cfg(target_os = "linux")]
pub use browser_audio::{PcmSpeaker, run as browser_audio};

pub trait Microphone: Send {
    fn start(&mut self, lang: &str) -> Result<()>;
    fn stop(&mut self) -> Result<String>;
    fn prepare_speech(&mut self, _language: &str, _rate: u16) {}
    fn speak(&mut self, _text: &str, _language: &str, _rate: u16) -> Result<()> {
        Ok(())
    }
    fn silence(&mut self) {}
    fn playback_status(&mut self) -> Result<()> {
        Ok(())
    }
    fn playback_pending(&self) -> bool {
        false
    }
    fn level(&self) -> u8 {
        0
    }
    fn speech_ended(&self) -> bool {
        false
    }
    fn cancel(&mut self) {
        let _ = self.stop();
    }
}
#[derive(Default)]
struct Meter {
    level: AtomicU8,
    ended: AtomicBool,
}
// 每 20 毫秒取同一段送入辨識器的 PCM，計算 RMS 及說完話後的靜音。
fn read_audio(mut input: impl Read, meter: &Meter) -> std::io::Result<Vec<u8>> {
    let mut pcm = Vec::new();
    let mut block = [0u8; 640];
    // 16 kHz 單聲道，以實際樣本計算停頓，含最後一段未滿 20 毫秒的輸入。
    let (mut spoken, mut quiet) = (0usize, 0usize);
    let mut background: Option<f32> = None;
    while pcm.len() < 60 * 32000 {
        let mut used = 0;
        while used < block.len() {
            let n = input.read(&mut block[used..])?;
            if n == 0 {
                break;
            }
            used += n;
        }
        pcm.extend_from_slice(&block[..used]);
        if used < 2 {
            break;
        }
        let power = block[..used]
            .chunks_exact(2)
            .map(|b| {
                let value = i16::from_le_bytes([b[0], b[1]]) as f32;
                value * value
            })
            .sum::<f32>()
            / (used / 2) as f32;
        let db = 10.0 * (power.max(1.0) / (32768.0 * 32768.0)).log10();
        meter.level.store(
            ((db + 62.0) * 2.0).clamp(0.0, 100.0) as u8,
            Ordering::Relaxed,
        );
        let rms = power.sqrt() / 32768.0;
        let floor = background.unwrap_or_else(|| rms.min(0.01));
        let seconds = (used / 2) as f32 / 16000.0;
        let weight = (seconds / if rms < floor { 0.15 } else { 3.0 }).min(1.0);
        background = Some(floor + weight * (rms - floor));
        if rms > (floor * 2.5).max(0.00631) {
            spoken += used / 2;
            quiet = 0;
        } else {
            quiet += used / 2;
            if quiet >= 3 * 16000 && spoken >= 1920 {
                meter.ended.store(true, Ordering::Relaxed);
            }
            if quiet >= 3200 && spoken < 1920 {
                spoken = 0;
            }
        }
        if used != block.len() {
            break;
        }
    }
    Ok(pcm)
}
struct Capture {
    child: Child,
    audio: JoinHandle<std::io::Result<Vec<u8>>>,
}
#[cfg(target_os = "linux")]
pub fn alarm_cue() -> Result<()> {
    let mut player = Command::new("/opt/agenticos/voice/play");
    crate::device::audio_devices::configure_voice(&mut player, crate::device::audio_devices::Direction::Output);
    player.stderr(Stdio::null());
    let (status, _) = process::bounded_output(
        &mut player,
        include_bytes!("../../assets/voice/done.wav"),
        None,
        1024,
        Some(Instant::now() + Duration::from_secs(2)),
    )?;
    anyhow::ensure!(status.success(), "鬧鐘提示音無法播放");
    Ok(())
}

pub struct Voice {
    root: PathBuf,
    lang: String,
    capture: Option<Capture>,
    playback: Option<Child>,
    prepared: Option<(String, u16)>,
    stop: Arc<AtomicBool>,
    meter: Arc<Meter>,
}
impl Voice {
    pub fn new(root: &Path, stop: Arc<AtomicBool>) -> Self {
        Self {
            root: root.into(),
            lang: String::new(),
            capture: None,
            playback: None,
            prepared: None,
            stop,
            meter: Arc::default(),
        }
    }
    fn spawn_speaker(&self, language: &str, rate: u16) -> Result<Child> {
        let mut command = if cfg!(target_os = "macos") {
            let mut cmd = Command::new("/usr/bin/say");
            let name = match language {
                "zh-TW" => "Mei-Jia",
                "ja" => "Kyoko",
                "ko" => "Yuna",
                _ => "Samantha",
            };
            cmd.args(["-v", name, "-f", "-"]);
            if rate != 100 {
                cmd.arg("-r").arg((175 * u32::from(rate) / 100).to_string());
            }
            cmd
        } else {
            let mut cmd = Command::new(self.root.join("voice/speak"));
            cmd.arg(language)
                .env("AGENTICOS_SPEECH_RATE", rate.to_string());
            cmd
        };
        #[cfg(target_os = "linux")]
        crate::device::audio_devices::configure_voice(&mut command, crate::device::audio_devices::Direction::Output);
        command
            .process_group(0)
            .stdin(Stdio::piped())
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .spawn()
            .map_err(|_| fault("playback_error"))
    }
    fn microphone_cue(&self, start: bool) {
        let wav: &[u8] = if start {
            include_bytes!("../../assets/voice/listen.wav")
        } else {
            include_bytes!("../../assets/voice/done.wav")
        };
        let _ = self.play_cue(wav);
    }
    fn play_cue(&self, wav: &[u8]) -> std::io::Result<()> {
        // afplay 需要可定位的音檔。兩平台都等輸出結束後才開啟收音。
        let mut file = tempfile::NamedTempFile::new()?;
        file.write_all(wav)?;
        let mut cmd = if cfg!(target_os = "macos") {
            let mut cmd = Command::new("/usr/bin/afplay");
            cmd.arg(file.path());
            cmd
        } else {
            let mut cmd = Command::new(self.root.join("voice/play"));
            cmd.stdin(file.reopen()?);
            cmd
        };
        #[cfg(target_os = "linux")]
        crate::device::audio_devices::configure_voice(&mut cmd, crate::device::audio_devices::Direction::Output);
        let mut child = cmd.stdout(Stdio::null()).stderr(Stdio::null()).spawn()?;
        let until = Instant::now() + Duration::from_secs(2);
        while child.try_wait()?.is_none() {
            if Instant::now() >= until {
                let _ = child.kill();
                child.wait()?;
                break;
            }
            thread::sleep(Duration::from_millis(10));
        }
        Ok(())
    }
    fn finish(&mut self) -> Result<Vec<u8>> {
        let Some(mut c) = self.capture.take() else {
            return Err(fault("no_speech"));
        };
        if c.child.try_wait()?.is_none() {
            // FFmpeg 收到 SIGINT 會先寫完最後一段 PCM。
            unsafe {
                libc::kill(c.child.id() as libc::pid_t, libc::SIGINT);
            }
            let deadline = Instant::now() + Duration::from_secs(2);
            while c.child.try_wait()?.is_none() {
                if Instant::now() >= deadline {
                    c.child.kill()?;
                    break;
                }
                thread::sleep(Duration::from_millis(20));
            }
        }
        c.child.wait()?;
        Ok(c.audio.join().map_err(|_| fault("voice_error"))??)
    }
}
impl Drop for Voice {
    fn drop(&mut self) {
        self.silence();
        if self.capture.is_some() {
            let _ = self.finish();
        }
    }
}
impl Microphone for Voice {
    fn prepare_speech(&mut self, language: &str, rate: u16) {
        if cfg!(target_os = "linux") && language == "zh-TW" {
            self.silence();
            if let Ok(child) = self.spawn_speaker(language, rate) {
                self.playback = Some(child);
                self.prepared = Some((language.to_owned(), rate));
            }
        }
    }
    fn speak(&mut self, text: &str, language: &str, rate: u16) -> Result<()> {
        if text.trim().is_empty() {
            self.silence();
            return Ok(());
        }
        let reuse = self
            .prepared
            .take()
            .is_some_and(|(lang, r)| lang == language && r == rate);
        let mut child = if reuse {
            self.playback.take().expect("預載程序已啟動")
        } else {
            self.silence();
            self.spawn_speaker(language, rate)?
        };
        let mut input = child.stdin.take().expect("朗讀使用獨立輸入管線");
        self.playback = Some(child);
        let spoken = if language == "zh-TW" && cfg!(target_os = "linux") {
            OpenCC::new().s2tw(text, false)
        } else {
            text.to_owned()
        };
        // 長答覆由背景管線送入合成器，畫面可隨時打斷朗讀。
        if thread::Builder::new()
            .name("speech-input".into())
            .spawn(move || {
                let _ = input.write_all(spoken.as_bytes());
            })
            .is_err()
        {
            self.silence();
            return Err(fault("playback_error"));
        }
        Ok(())
    }
    fn silence(&mut self) {
        self.prepared = None;
        if let Some(mut child) = self.playback.take()
            && !matches!(child.try_wait(), Ok(Some(_)))
        {
            // 合成與播放屬於同一個程序群組，收音前一併停止。
            unsafe {
                libc::kill(-(child.id() as libc::pid_t), libc::SIGKILL);
            }
            let _ = child.wait();
        }
    }
    fn playback_status(&mut self) -> Result<()> {
        if let Some(child) = &mut self.playback
            && let Some(exit) = child.try_wait()?
        {
            self.playback = None;
            self.prepared = None;
            if !exit.success() {
                return Err(fault("playback_error"));
            }
        }
        Ok(())
    }
    fn playback_pending(&self) -> bool {
        self.playback.is_some() && self.prepared.is_none()
    }
    fn level(&self) -> u8 {
        self.meter.level.load(Ordering::Relaxed)
    }
    fn speech_ended(&self) -> bool {
        self.meter.ended.load(Ordering::Relaxed)
            || self.capture.as_ref().is_some_and(|c| c.audio.is_finished())
    }
    fn cancel(&mut self) {
        if self.finish().is_ok() {
            self.microphone_cue(false);
        }
    }
    fn start(&mut self, lang: &str) -> Result<()> {
        if self.capture.is_some()
            || !valid_language(lang)
            || !voice_dir(&self.root)
                .join(lang)
                .join("am/final.mdl")
                .is_file()
        {
            return Err(fault("voice_error"));
        }
        let (format, default) = if cfg!(target_os = "macos") {
            ("avfoundation", ":default")
        } else {
            ("pulse", "default")
        };
        let device = env::var("AGENTICOS_AUDIO_INPUT").unwrap_or_else(|_| default.into());
        let capture = voice_dir(&self.root).join("capture");
        let bundled_capture = capture.is_file();
        let mut cmd = if bundled_capture {
            Command::new(capture)
        } else {
            let mut cmd = Command::new("ffmpeg");
            cmd.args([
                "-nostdin",
                "-loglevel",
                "error",
                "-f",
                format,
                "-i",
                &device,
                "-t",
                "60",
                "-ac",
                "1",
                "-ar",
                "16000",
                "-f",
                "s16le",
                "pipe:1",
            ]);
            cmd
        };
        #[cfg(target_os = "linux")]
        if bundled_capture {
            crate::device::audio_devices::configure_voice(&mut cmd, crate::device::audio_devices::Direction::Input);
        }
        self.silence();
        self.microphone_cue(true);
        let mut child = cmd
            .stdin(Stdio::null())
            .stdout(Stdio::piped())
            .stderr(Stdio::null())
            .spawn()
            .map_err(|_| fault("mic_unavailable"))?;
        let pcm = child.stdout.take().context("無法取得錄音管線")?;
        self.meter = Arc::default();
        let meter = self.meter.clone();
        let audio = thread::spawn(move || read_audio(pcm, &meter));
        self.capture = Some(Capture { child, audio });
        self.lang = lang.into();
        thread::sleep(Duration::from_millis(150));
        if self
            .capture
            .as_mut()
            .expect("已啟動")
            .child
            .try_wait()?
            .is_some()
        {
            let _ = self.finish();
            return Err(fault("mic_unavailable"));
        }
        Ok(())
    }
    fn stop(&mut self) -> Result<String> {
        let pcm = self.finish()?;
        self.microphone_cue(false);
        transcribe(&self.root, &self.lang, &pcm, &self.stop)
    }
}
pub fn library_name() -> &'static str {
    if cfg!(target_os = "macos") {
        "libvosk.dylib"
    } else {
        "libvosk.so"
    }
}
fn voice_dir(root: &Path) -> PathBuf {
    if cfg!(target_os = "linux") && root.join("voice/decode").is_file() {
        root.join("voice")
    } else {
        root.join("build/voice")
    }
}
pub fn transcribe(root: &Path, lang: &str, pcm: &[u8], stop: &AtomicBool) -> Result<String> {
    if pcm.is_empty() {
        return Err(fault("no_speech"));
    }
    if !valid_language(lang) {
        return Err(fault("voice_error"));
    }
    let dir = voice_dir(root);
    let decoder = if dir.join("decode").is_file() {
        dir.join("decode")
    } else {
        root.join("dist/dictate")
    };
    let (status, stdout) = process::output(
        Command::new(decoder)
            .arg(dir.join(library_name()))
            .arg(dir.join(lang)),
        pcm,
        stop,
    )?;
    if !status.success() {
        return Err(fault("voice_error"));
    }
    #[derive(Deserialize)]
    struct Segment {
        #[serde(default)]
        text: String,
    }
    let mut parts = vec![];
    for part in serde_json::Deserializer::from_slice(&stdout).into_iter::<Segment>() {
        let text = part?.text;
        if !text.trim().is_empty() {
            parts.push(text);
        }
    }
    let mut text = parts.join(" ");
    if text.is_empty() {
        return Err(fault("no_speech"));
    }
    if lang == "zh-TW" {
        text = OpenCC::new().s2tw(&text.replace(' ', ""), false);
    }
    Ok(text)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn actual_pcm_controls_motion_and_silence_endpoint() {
        let meter = Meter::default();
        let samples = |level: i16, blocks: usize| level.to_le_bytes().repeat(320 * blocks);
        let sample = samples(0, 20);
        assert_eq!(read_audio(sample.as_slice(), &meter).unwrap(), sample);
        assert_eq!(meter.level.load(Ordering::Relaxed), 0);
        assert!(!meter.ended.load(Ordering::Relaxed));
        let sample = samples(1500, 10);
        read_audio(sample.as_slice(), &meter).unwrap();
        let quiet = meter.level.load(Ordering::Relaxed);
        read_audio(samples(15000, 8).as_slice(), &meter).unwrap();
        assert!(quiet > 0 && meter.level.load(Ordering::Relaxed) > quiet);
        let mut phrase = samples(245, 240);
        read_audio(phrase.as_slice(), &meter).unwrap();
        assert!(!meter.ended.load(Ordering::Relaxed));
        phrase.extend(sample);
        phrase.extend(samples(245, 149));
        read_audio(phrase.as_slice(), &meter).unwrap();
        assert!(!meter.ended.load(Ordering::Relaxed));
        phrase.extend(samples(1500, 1));
        phrase.extend(samples(245, 149));
        read_audio(phrase.as_slice(), &meter).unwrap();
        assert!(!meter.ended.load(Ordering::Relaxed));
        phrase.extend(samples(245, 1));
        read_audio(phrase.as_slice(), &meter).unwrap();
        assert!(meter.ended.load(Ordering::Relaxed));
    }
}
