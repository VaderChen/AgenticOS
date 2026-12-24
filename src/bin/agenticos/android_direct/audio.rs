//! Android 的短音效、PCM 串流與工作階段混音。
//! 桌面與測試共用同一套 PCM 運算。命令列只核對輸出樣本，不開啟音訊裝置。
use super::*;
use std::time::{Duration, Instant};

const RATE: u32 = 48_000;
const QUANTUM: usize = 480;
const MAX_FRAMES: usize = 4 * 1024 * 1024;
const MUSIC: usize = 3;
const PLAYBACK: &str = "Landroid/media/PlaybackParams;";
const TIMESTAMP: &str = "Landroid/media/AudioTimestamp;";
const TRACK: &str = "Landroid/media/AudioTrack;";
const CALLBACK: &str = "Landroid/media/AudioDeviceCallback;";
const DEVICE: &str = "Landroid/media/AudioDeviceInfo;";
pub(super) mod focus;
pub(super) mod router;
const MANAGER: &str = "Landroid/media/AudioManager;";
const MEDIA: &str = "Landroid/media/MediaPlayer;";
const RING: &str = "Landroid/media/Ringtone;";
const RINGS: &str = "Landroid/media/RingtoneManager;";

type Frame = [i16; 2];
struct Clip {
    samples: Vec<Frame>,
    rate: u32,
}
impl Clip {
    fn decode(data: Vec<u8>, limit: usize) -> Result<Self> {
        use symphonia::core::{
            formats::{TrackType, probe::Hint},
            io::MediaSourceStream,
        };
        let source =
            MediaSourceStream::new(Box::new(std::io::Cursor::new(data)), Default::default());
        let mut reader = symphonia::default::get_probe().probe(
            &Hint::new(),
            source,
            Default::default(),
            Default::default(),
        )?;
        let track = reader
            .default_track(TrackType::Audio)
            .context("音效沒有音軌")?;
        let params = track
            .codec_params
            .as_ref()
            .and_then(|p| p.audio())
            .context("缺少音效格式")?;
        let mut decoder =
            symphonia::default::get_codecs().make_audio_decoder(params, &Default::default())?;
        let id = track.id;
        let mut raw = Vec::<i16>::new();
        let mut rate = 0;
        let mut samples = Vec::new();
        let mut packets = 0;
        while let Some(packet) = reader.next_packet()? {
            packets += 1;
            ensure!(packets <= 32768, "音效封包過多");
            if packet.track_id != id {
                continue;
            }
            let decoded = decoder.decode(&packet)?;
            let spec = decoded.spec();
            let channels = spec.channels().count();
            ensure!(
                (1..=2).contains(&channels) && (8000..=192000).contains(&spec.rate()),
                "音效格式不符"
            );
            ensure!(rate == 0 || rate == spec.rate(), "不支援取樣率變更");
            rate = spec.rate();
            let count = decoded.samples_interleaved();
            ensure!(
                count / channels <= limit - samples.len(),
                "音效超出工作階段配額"
            );
            raw.resize(count, 0);
            decoded.copy_to_slice_interleaved(&mut raw);
            samples.extend(raw.chunks_exact(channels).map(|f| [f[0], f[channels - 1]]));
        }
        ensure!(!samples.is_empty(), "音效沒有內容");
        Ok(Self { rate, samples })
    }
}

struct Player {
    clip: Clip,
    stream: usize,
    gains: [f32; 2],
    started: Option<Instant>,
    // 絕對播放進度，包含已完成的迴圈。每個來源取樣細分成 RATE 個單位。
    offset: u64,
    repeat: Option<(usize, usize, i32)>,
    stopped: bool,
    capacity: usize,
    channels: usize,
    streaming: bool,
    session: u32,
    retired: u64,
    underruns: u32,
    speed: f32,
    fallback: u32,
}
impl Player {
    fn new(clip: Clip, stream: usize) -> Self {
        Self {
            capacity: clip.samples.len(),
            clip,
            stream,
            started: None,
            offset: 0,
            gains: [1.; 2],
            repeat: None,
            stopped: true,
            channels: 2,
            streaming: false,
            session: 0,
            retired: 0,
            underruns: 0,
            speed: 1.0,
            fallback: 0,
        }
    }
    fn playback_rate(&self) -> u32 {
        (self.clip.rate as f64 * self.speed as f64).round() as u32
    }
    fn position(&self, now: Instant) -> u64 {
        let nanos = self
            .started
            .map_or(0, |t| now.saturating_duration_since(t).as_nanos());
        self.offset.saturating_add(
            (nanos * u128::from(self.playback_rate()) * u128::from(RATE) / 1_000_000_000)
                .min(u128::from(u64::MAX)) as u64,
        )
    }
    fn index(&self, mut frame: u64) -> usize {
        if let Some((start, end, n)) = self.repeat
            && frame >= end as u64
        {
            let width = (end - start) as u64;
            let repeats = if n < 0 { u64::MAX } else { n as u64 };
            let played = (frame - start as u64) / width;
            frame -= played.min(repeats) * width;
        }
        frame.min(self.clip.samples.len() as u64) as usize
    }
    fn head(&self, now: Instant) -> usize {
        self.index(self.position(now) / u64::from(RATE))
    }
    fn active(&self, now: Instant) -> bool {
        self.started.is_some() && self.head(now) < self.clip.samples.len()
    }
    fn write_room(&mut self, now: Instant) -> usize {
        if !self.streaming {
            return self.capacity;
        }
        let pos = self.position(now);
        let used = self.index(pos / u64::from(RATE));
        if used > 0 {
            let empty = used == self.clip.samples.len();
            self.clip.samples.drain(..used);
            self.retired += used as u64;
            self.offset = if empty { 0 } else { pos % u64::from(RATE) };
            if empty && self.started.is_some() {
                self.underruns = self.underruns.saturating_add(1);
            }
        }
        if self.started.is_some() && (used > 0 || self.clip.samples.is_empty()) {
            self.started = Some(now);
        }
        self.capacity - self.clip.samples.len()
    }
    fn play(&mut self, now: Instant) {
        if self.streaming {
            if self.started.is_none() {
                self.started = Some(now);
            }
            self.stopped = false;
            return;
        }
        if !self.active(now) {
            if self.head(now) == self.clip.samples.len() {
                self.offset = 0;
            }
            self.started = Some(now);
        }
        self.stopped = false;
    }
    fn pause(&mut self, now: Instant) {
        self.offset = self.position(now);
        self.started = None;
    }
    fn stop(&mut self) {
        if self.streaming {
            self.clip.samples.clear();
            self.retired = 0;
        }
        self.offset = 0;
        self.started = None;
        self.stopped = true;
    }
    fn mix(&self, at: Instant, volume: f32, out: &mut [[f32; 2]]) {
        let Some(started) = self.started else { return };
        let skip = (started.saturating_duration_since(at).as_nanos() * u128::from(RATE))
            .div_ceil(1_000_000_000);
        if skip >= out.len() as u128 {
            return;
        }
        let mut phase = self.position(at);
        for dst in &mut out[skip as usize..] {
            let pos = phase / u64::from(RATE);
            let idx = self.index(pos);
            let Some(sample) = self.clip.samples.get(idx) else {
                break;
            };
            let following = self.clip.samples.get(self.index(pos + 1)).unwrap_or(sample);
            let fraction = (phase % u64::from(RATE)) as f32 / RATE as f32;
            for c in 0..2 {
                let v = f32::from(sample[c]);
                dst[c] += (v + (f32::from(following[c]) - v) * fraction) * volume * self.gains[c];
            }
            phase = phase.saturating_add(u64::from(self.playback_rate()));
        }
    }
}
pub(super) struct Audio {
    routes: router::Routes,
    focus: Vec<focus::Owner>,
    manager: u32,
    last_session: u32,
    output: u32,
    callbacks: HashMap<u32, u32>,
    selected: i32,
    volumes: [u32; 11],
    players: std::collections::BTreeMap<u32, Player>,
    next: Option<Instant>,
    #[cfg(target_os = "linux")]
    speaker: Option<agenticos::device::voice::PcmSpeaker>,
    #[cfg(target_os = "linux")]
    retry: Option<Instant>,
    #[cfg(target_os = "linux")]
    drain: Option<Instant>,
}
impl Default for Audio {
    fn default() -> Self {
        Self {
            routes: Default::default(),
            focus: Vec::new(),
            manager: 0,
            last_session: 0,
            output: 0,
            callbacks: HashMap::new(),
            selected: i32::MIN,
            volumes: [10; 11],
            players: Default::default(),
            next: None,
            #[cfg(target_os = "linux")]
            speaker: None,
            #[cfg(target_os = "linux")]
            retry: None,
            #[cfg(target_os = "linux")]
            drain: None,
        }
    }
}
impl Audio {
    fn room(&self) -> Result<usize> {
        ensure!(self.players.len() < 32, "音效數量超限");
        let used: usize = self.players.values().map(|p| p.capacity).sum();
        MAX_FRAMES
            .checked_sub(used)
            .context("工作階段的音效容量已滿")
    }
    fn mix(&self, at: Instant) -> [u8; QUANTUM * 4] {
        let mut frames = [[0f32; 2]; QUANTUM];
        for player in self.players.values() {
            player.mix(at, self.volumes[player.stream] as f32 / 15.0, &mut frames);
        }
        let mut pcm = [0; QUANTUM * 4];
        for (pair, n) in pcm.chunks_exact_mut(2).zip(frames.as_flattened()) {
            pair.copy_from_slice(&(*n as i16).to_le_bytes());
        }
        pcm
    }
    pub(super) fn report(&self) -> Value {
        let now = Instant::now();
        let active = self.players.values().filter(|p| p.active(now)).count();
        let pcm = self.mix(now);
        json!({"sources":self.players.len(),"playing":active,"output_hz":RATE,
            "peak":pcm.chunks_exact(2).map(|b|i16::from_le_bytes([b[0],b[1]]).unsigned_abs()).max().unwrap_or(0),
            "pcm_crc32":crc32fast::hash(&pcm)})
    }
    // 繪圖與解碼可能超過 10 毫秒。桌面端預先排入已有的樣本，保留相同的播放時鐘。
    // 最多先送 100 毫秒。串流尾端尚未寫入的區間留到下一次喚醒，避免預先填入靜音。
    fn stream_pcm(&mut self, output: &mut impl Write, now: Instant) -> Result<Option<Instant>> {
        const STEP: Duration = Duration::from_millis(10);
        const AHEAD: Duration = Duration::from_millis(100);
        let mut at = self
            .next
            .filter(|&t| now.saturating_duration_since(t) < STEP * 3)
            .unwrap_or(now);
        if !self.players.values().any(|p| p.active(now)) {
            self.next = (at > now).then_some(at);
            return Ok(self.next);
        }
        let header = [8u32, RATE, 2, QUANTUM as u32, 2].map(u32::to_le_bytes);
        while at + STEP <= now + AHEAD {
            if at > now
                && (!self.players.values().any(|p| p.active(at))
                    || self.players.values().any(|p| {
                        p.streaming
                            && p.started.is_some()
                            && !p.active(at + STEP - Duration::from_nanos(1))
                    }))
            {
                break;
            }
            let data = self.mix(at);
            output.write_all(header.as_flattened())?;
            output.write_all(&data)?;
            at += STEP;
        }
        self.next = Some(at);
        Ok(Some(at.min(now + STEP)))
    }
    // 和畫格共用單調時鐘。音訊期限只送 PCM，不產生額外的桌面畫面。
    pub(super) fn pump(&mut self, output: Option<&mut UnixStream>) -> Result<Option<Instant>> {
        let now = Instant::now();
        if let Some(output) = output {
            return self.stream_pcm(output, now);
        }
        if self.next.is_some_and(|d| d > now) {
            return Ok(self.next);
        }
        if !self.players.values().any(|p| p.active(now)) {
            self.next = None;
            #[cfg(target_os = "linux")]
            if self.speaker.is_some() {
                let due = *self.drain.get_or_insert(now + Duration::from_millis(500));
                if now < due {
                    return Ok(Some(due));
                }
                self.speaker = None;
                self.retry = None;
                self.drain = None;
            }
            return Ok(None);
        }
        let at = self
            .next
            .filter(|&t| now.duration_since(t) < Duration::from_millis(30))
            .unwrap_or(now);
        #[cfg(target_os = "linux")]
        {
            self.drain = None;
            if self.speaker.is_none() && self.retry.is_none_or(|t| t <= now) {
                self.speaker = agenticos::device::voice::PcmSpeaker::open()
                    .map_err(|e| eprintln!("Android 音訊輸出不可用，{e}"))
                    .ok();
                self.retry = self
                    .speaker
                    .is_none()
                    .then_some(now + Duration::from_secs(1));
            }
            if self.speaker.is_some() {
                let pcm = self.mix(at);
                if let Some(speaker) = &mut self.speaker
                    && speaker.send(&pcm).is_err()
                {
                    self.speaker = None;
                    self.retry = Some(now + Duration::from_secs(1));
                }
            }
        }
        self.next = Some(at + Duration::from_millis(10));
        Ok(self.next)
    }
}

impl App {
    pub(super) fn audio_manager(&mut self) -> Result<u32> {
        if self.audio.manager == 0 {
            self.audio.manager = self.named(MANAGER, "")?;
        }
        Ok(self.audio.manager)
    }
    // 僅列舉工作階段混音器的固定輸出端，不開放主機的錄音裝置。
    fn audio_devices(&mut self, flags: u32) -> Result<u32> {
        let output = flags & 2 != 0;
        let devices = self.array("[Landroid/media/AudioDeviceInfo;", usize::from(output))?;
        if output {
            if self.audio.output == 0 {
                self.audio.output = self.named(DEVICE, "")?;
            }
            self.obj_mut(devices)?.items[0] = self.audio.output;
        }
        Ok(devices)
    }

    pub(super) fn audio_added(&mut self, listener: u32, devices: u32) -> Result<()> {
        if self.audio.callbacks.get(&listener) == Some(&devices) {
            self.invoke(
                &Member::new(
                    CALLBACK,
                    "onAudioDevicesAdded",
                    "([Landroid/media/AudioDeviceInfo;)V",
                ),
                &[listener, devices],
                0x6e,
            )?;
        }
        Ok(())
    }

    fn audio_source(&mut self, kind: &str, stream: usize, data: Vec<u8>) -> Result<u32> {
        let room = self.audio.room()?;
        let clip = match Clip::decode(data, room) {
            Ok(clip) => clip,
            Err(e) => {
                if self.diagnostics.len() < 128 {
                    self.diagnostics.push(format!("音效解碼失敗，{e}"));
                }
                return Ok(0);
            }
        };
        let id = self.named(kind, "")?;
        self.audio.players.insert(id, Player::new(clip, stream));
        Ok(id)
    }
    pub(super) fn audio_call(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (ty, name, sig) = (m.owner.as_str(), m.name.as_str(), m.sig.as_str());
        let arg = |i: usize| args.get(i).copied().context("音訊方法缺少參數");
        let id = args.first().copied().unwrap_or(0);
        let now = Instant::now();
        match (ty, name, sig) {
            (_, "setVolumeControlStream", "(I)V") => self.audio.selected = arg(1)? as i32,
            (_, "getVolumeControlStream", "()I") => return Ok(self.audio.selected as u32),
            (
                MANAGER,
                "getStreamVolume" | "getStreamMaxVolume" | "getStreamMinVolume" | "isStreamMute",
                "(I)I" | "(I)Z",
            )
            | (MANAGER, "setStreamVolume", "(III)V") => {
                let stream = arg(1)? as usize;
                let Some(v) = self.audio.volumes.get_mut(stream) else {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "音訊串流編號不符");
                };
                return Ok(match name {
                    "getStreamMaxVolume" => 15,
                    "getStreamMinVolume" => 0,
                    "isStreamMute" => u32::from(*v == 0),
                    "getStreamVolume" => *v,
                    _ => {
                        *v = (arg(2)? as i32).clamp(0, 15) as u32;
                        0
                    }
                });
            }
            (focus::REQUEST | focus::BUILDER, _, _)
            | (
                MANAGER,
                "requestAudioFocus" | "abandonAudioFocus" | "abandonAudioFocusRequest",
                _,
            ) => return self.focus_api(m, args),
            (MANAGER, "generateAudioSessionId", "()I") => {
                // 編號僅在本次混音器工作階段內使用。零保留給系統配置，負數表示錯誤。
                if self.audio.last_session >= i32::MAX as u32 {
                    return Ok(u32::MAX);
                }
                self.audio.last_session += 1;
                return Ok(self.audio.last_session);
            }
            (MANAGER, "isMusicActive", "()Z") => {
                return Ok(self
                    .audio
                    .players
                    .values()
                    .any(|p| p.stream == MUSIC && p.active(now))
                    .into());
            }
            (CALLBACK, "<init>", "()V")
            | (
                CALLBACK,
                "onAudioDevicesAdded" | "onAudioDevicesRemoved",
                "([Landroid/media/AudioDeviceInfo;)V",
            ) => return Ok(0),
            (DEVICE, "getId", "()I") | (DEVICE, "isSink", "()Z") => return Ok(1),
            (DEVICE, "getType", "()I") => return Ok(2),
            (DEVICE, "isSource", "()Z") => return Ok(0),
            (DEVICE, "getProductName", "()Ljava/lang/CharSequence;") => {
                return self.string("AgenticOS");
            }
            (DEVICE, "getAddress", "()Ljava/lang/String;") => return self.string(""),
            (
                DEVICE,
                "getSampleRates"
                | "getEncodings"
                | "getChannelCounts"
                | "getChannelMasks"
                | "getChannelIndexMasks",
                "()[I",
            ) => {
                let values = match name {
                    "getSampleRates" => vec![RATE],
                    "getChannelMasks" => vec![12],
                    "getChannelIndexMasks" => Vec::new(),
                    _ => vec![2],
                };
                let data = self.array("[I", values.len())?;
                self.obj_mut(data)?.items = values;
                return Ok(data);
            }
            (MANAGER, "getDevices", "(I)[Landroid/media/AudioDeviceInfo;") => {
                return self.audio_devices(arg(1)?);
            }
            (
                MANAGER,
                "registerAudioDeviceCallback",
                "(Landroid/media/AudioDeviceCallback;Landroid/os/Handler;)V",
            ) => {
                let listener = arg(1)?;
                if listener != 0 && !self.audio.callbacks.contains_key(&listener) {
                    let devices = self.audio_devices(3)?;
                    self.enqueue_main(
                        concurrent::Task::AudioAdded(arg(2)?, listener, devices),
                        0,
                        false,
                    )?;
                    self.audio.callbacks.insert(listener, devices);
                }
                return Ok(0);
            }
            (
                MANAGER,
                "unregisterAudioDeviceCallback",
                "(Landroid/media/AudioDeviceCallback;)V",
            ) => {
                self.audio.callbacks.remove(&arg(1)?);
                return Ok(0);
            }
            (
                MANAGER,
                "isVolumeFixed" | "isBluetoothA2dpOn" | "isBluetoothScoOn" | "isWiredHeadsetOn"
                | "isSpeakerphoneOn",
                "()Z",
            ) => return Ok(0),
            // 工作階段混音器只收 PCM，沒有廠商 HAL 參數、硬體直通或壓縮音訊卸載。
            (MANAGER, "getParameters", "(Ljava/lang/String;)Ljava/lang/String;") => {
                if arg(1)? == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少音訊參數名稱");
                }
                return self.string("");
            }
            (
                MANAGER,
                "getPlaybackOffloadSupport" | "getDirectPlaybackSupport",
                "(Landroid/media/AudioFormat;Landroid/media/AudioAttributes;)I",
            )
            | (
                MANAGER,
                "isOffloadedPlaybackSupported",
                "(Landroid/media/AudioFormat;Landroid/media/AudioAttributes;)Z",
            ) => {
                if arg(0)? == 0 || arg(1)? == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "缺少音訊格式或屬性");
                }
                return Ok(0);
            }
            (MANAGER, "getProperty", "(Ljava/lang/String;)Ljava/lang/String;") => {
                return match self.obj(arg(1)?)?.text.as_str() {
                    "android.media.property.OUTPUT_SAMPLE_RATE" => self.string("48000"),
                    "android.media.property.OUTPUT_FRAMES_PER_BUFFER" => self.string("480"),
                    _ => Ok(0),
                };
            }
            (RINGS, "getDefaultUri", "(I)Landroid/net/Uri;") => {
                let key = match id {
                    1 => "ringtone",
                    2 => "notification_sound",
                    4 => "alarm_alert",
                    _ => return Ok(0),
                };
                return self.settings_uri(settings::SYSTEM, key);
            }
            (
                RINGS,
                "getRingtone",
                "(Landroid/content/Context;Landroid/net/Uri;)Landroid/media/Ringtone;",
            ) => {
                self.obj(id)?;
                let uri = arg(1)?;
                if uri == 0 {
                    return Ok(0);
                }
                let (stream, wav): (usize, &[u8]) = match self.obj(uri)?.text.as_str() {
                    "content://settings/system/ringtone" => {
                        (2, include_bytes!("../../../../assets/voice/listen.wav"))
                    }
                    "content://settings/system/alarm_alert" => {
                        (4, include_bytes!("../../../../assets/voice/done.wav"))
                    }
                    "content://settings/system/notification_sound" => {
                        (5, include_bytes!("../../../../assets/voice/done.wav"))
                    }
                    _ => return Ok(0),
                };
                return self.audio_source(RING, stream, wav.to_vec());
            }
            (MEDIA, "create", "(Landroid/content/Context;I)Landroid/media/MediaPlayer;") => {
                self.obj(id)?;
                let path = self.res_text(arg(1)?)?;
                let data = self.file(&path)?;
                return self.audio_source(MEDIA, MUSIC, data);
            }
            (MEDIA | TRACK, "release", "()V") => {
                self.audio.players.remove(&id);
            }
            (MEDIA | RING | TRACK, _, _)
                if matches!(
                    name,
                    "start"
                        | "play"
                        | "stop"
                        | "pause"
                        | "isPlaying"
                        | "isLooping"
                        | "setLooping"
                        | "getCurrentPosition"
                        | "getDuration"
                        | "seekTo"
                        | "setVolume"
                        | "setStereoVolume"
                ) =>
            {
                let Some(player) = self.audio.players.get_mut(&id) else {
                    return self
                        .exception("Ljava/lang/IllegalStateException;", "音效未建立或已釋放");
                };
                match (name, sig) {
                    ("start" | "play", "()V") => {
                        if !player.streaming && player.clip.samples.is_empty() {
                            return self
                                .exception("Ljava/lang/IllegalStateException;", "尚未寫入音效");
                        }
                        player.play(now);
                    }
                    ("pause", "()V") => player.pause(now),
                    ("stop", "()V") => player.stop(),
                    ("isPlaying", "()Z") => return Ok(player.active(now).into()),
                    ("getCurrentPosition", "()I") => {
                        return Ok((player.head(now) * 1000 / player.clip.rate as usize) as u32);
                    }
                    ("getDuration", "()I") => {
                        return Ok(
                            (player.clip.samples.len() * 1000 / player.clip.rate as usize) as u32,
                        );
                    }
                    ("seekTo", "(I)V") => {
                        let n = (u64::from((arg(1)? as i32).max(0) as u32)
                            * u64::from(player.clip.rate)
                            / 1000)
                            .min(player.clip.samples.len() as u64);
                        player.offset = n * u64::from(RATE);
                        if player.started.is_some() {
                            player.started = Some(now);
                        }
                    }
                    ("setLooping", "(Z)V") => {
                        let pos = player.head(now);
                        player.offset = pos as u64 * u64::from(RATE);
                        if player.started.is_some() {
                            player.started = Some(now);
                        }
                        player.repeat =
                            (arg(1)? != 0).then_some((0, player.clip.samples.len(), -1));
                    }
                    ("isLooping", "()Z") => return Ok(player.repeat.is_some().into()),
                    ("setVolume" | "setStereoVolume", "(FF)V" | "(FF)I" | "(F)I" | "(F)V") => {
                        let left = f32::from_bits(arg(1)?);
                        let right = f32::from_bits(args.get(2).copied().unwrap_or(arg(1)?));
                        if !left.is_finite() || !right.is_finite() {
                            return self.exception(
                                "Ljava/lang/IllegalArgumentException;",
                                "音量必須為有限值",
                            );
                        }
                        player.gains = [left.clamp(0., 1.), right.clamp(0., 1.)];
                    }
                    _ => bail!("不支援此播放操作"),
                }
            }
            (PLAYBACK, "<init>", "()V") => {
                self.obj(id)?;
            }
            (PLAYBACK, "allowDefaults", "()Landroid/media/PlaybackParams;") => {
                for (key, value) in [
                    ("Speed", 1f32.to_bits()),
                    ("Pitch", 1f32.to_bits()),
                    ("AudioFallbackMode", 0),
                ] {
                    self.obj_mut(id)?
                        .fields
                        .entry(Member::new(PLAYBACK, key, "I").into())
                        .or_insert(value.into());
                }
                return Ok(id);
            }
            (PLAYBACK, "setPitch" | "setSpeed", "(F)Landroid/media/PlaybackParams;")
            | (PLAYBACK, "setAudioFallbackMode", "(I)Landroid/media/PlaybackParams;") => {
                let value = arg(1)?;
                if name == "setPitch" && f32::from_bits(value) < 0.0 {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "音高不可為負");
                }
                self.obj_mut(id)?
                    .fields
                    .insert(Member::new(PLAYBACK, &name[3..], "I"), value.into());
                return Ok(id);
            }
            (PLAYBACK, "getPitch" | "getSpeed", "()F")
            | (PLAYBACK, "getAudioFallbackMode", "()I") => {
                let Some(&bits) = self
                    .obj(id)?
                    .fields
                    .get(&Member::new(PLAYBACK, &name[3..], "I"))
                else {
                    return self
                        .exception("Ljava/lang/IllegalStateException;", "尚未設定此播放參數");
                };
                return Ok(bits as u32);
            }
            (TIMESTAMP, "<init>", "()V") => {}
            (
                TRACK,
                "<init>",
                "(IIIIII)V"
                | "(IIIIIII)V"
                | "(Landroid/media/AudioAttributes;Landroid/media/AudioFormat;III)V",
            ) => {
                let config = self.named(TRACK_BUILDER, "")?;
                let (legacy, attrs, format, size, mode, session) = match args {
                    [_, attrs, fmt, bytes, mode, session] => {
                        (None, *attrs, *fmt, *bytes, *mode, *session)
                    }
                    [_, stream, rate, mask, enc, bytes, mode, ..] if *stream < 11 => {
                        let fmt = self.named(FORMAT, "")?;
                        for (key, v) in [
                            ("SampleRate", rate),
                            ("ChannelMask", mask),
                            ("Encoding", enc),
                        ] {
                            self.obj_mut(fmt)?
                                .fields
                                .insert(Member::new(FORMAT, key, "I"), u64::from(*v));
                        }
                        (
                            Some(*stream as usize),
                            0,
                            fmt,
                            *bytes,
                            *mode,
                            args.get(7).copied().unwrap_or(0),
                        )
                    }
                    _ => {
                        return self
                            .exception("Ljava/lang/IllegalArgumentException;", "無效的音軌參數");
                    }
                };
                for (key, v) in [
                    ("BufferSizeInBytes", size),
                    ("AudioAttributes", attrs),
                    ("AudioFormat", format),
                    ("SessionId", session),
                    ("TransferMode", mode),
                ] {
                    self.obj_mut(config)?
                        .fields
                        .insert(Member::new(TRACK_BUILDER, key, "I"), u64::from(v));
                }
                self.init_track(config, id, legacy)?;
            }
            (TRACK, "getPlaybackParams", "()Landroid/media/PlaybackParams;") => {
                let Some(p) = self.audio.players.get(&id) else {
                    return self.exception("Ljava/lang/IllegalStateException;", "音軌已釋放");
                };
                let (speed, fallback) = (p.speed.to_bits(), p.fallback);
                let out = self.named(PLAYBACK, "")?;
                for (key, value) in [
                    ("Speed", speed),
                    ("Pitch", speed),
                    ("AudioFallbackMode", fallback),
                ] {
                    self.obj_mut(out)?
                        .fields
                        .insert(Member::new(PLAYBACK, key, "I"), value.into());
                }
                return Ok(out);
            }
            (TRACK, "setPlaybackParams", "(Landroid/media/PlaybackParams;)V") => {
                let params = arg(1)?;
                if params == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "未提供播放參數");
                }
                let speed = f32::from_bits(self.audio_option(params, "Speed", 1f32.to_bits())?);
                let pitch = f32::from_bits(self.audio_option(params, "Pitch", 1f32.to_bits())?);
                let fallback = self.audio_option(params, "AudioFallbackMode", 0)?;
                if !(0.25..=4.).contains(&speed) || speed != pitch || fallback > 2 {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "目前只支援音高與速度等比例調整",
                    );
                }
                let Some(p) = self.audio.players.get_mut(&id) else {
                    return self.exception("Ljava/lang/IllegalStateException;", "音軌已釋放");
                };
                if p.started.is_some() {
                    p.offset = p.position(now);
                    p.started = Some(now)
                }
                p.speed = speed;
                p.fallback = fallback;
            }
            (TRACK, "getTimestamp", "(Landroid/media/AudioTimestamp;)Z") => {
                let Some(p) = self.audio.players.get(&id) else {
                    return Ok(0);
                };
                if p.started.is_none() {
                    return Ok(0);
                }
                let frames = p.retired + p.head(now) as u64;
                if frames == 0 {
                    return Ok(0);
                }
                let nanos =
                    self.api_wide(&Member::new("Ljava/lang/System;", "nanoTime", "()J"), &[])?;
                let ts = self.obj_mut(arg(1)?)?;
                ts.fields
                    .insert(Member::new(TIMESTAMP, "framePosition", "J"), frames);
                ts.fields
                    .insert(Member::new(TIMESTAMP, "nanoTime", "J"), nanos);
                return Ok(1);
            }
            (TRACK, _, _) => return self.track_call(name, sig, args),
            (FORMAT | ATTRIBUTES | FORMAT_BUILDER | ATTR_BUILDER | TRACK_BUILDER, _, _) => {
                return self.audio_builder(m, args);
            }
            _ => bail!("尚未支援此音訊操作"),
        }
        Ok(0)
    }
}

const FORMAT: &str = "Landroid/media/AudioFormat;";
const ATTRIBUTES: &str = "Landroid/media/AudioAttributes;";
const FORMAT_BUILDER: &str = "Landroid/media/AudioFormat$Builder;";
const ATTR_BUILDER: &str = "Landroid/media/AudioAttributes$Builder;";
const TRACK_BUILDER: &str = "Landroid/media/AudioTrack$Builder;";
const INVALID: u32 = (-2i32) as u32;
const WRONG_STATE: u32 = (-3i32) as u32;

impl App {
    fn audio_option(&self, id: u32, name: &str, default: u32) -> Result<u32> {
        if id == 0 {
            return Ok(default);
        }
        let obj = self.obj(id)?;
        Ok(obj
            .fields
            .get(&Member::new(&obj.ty, name, "I"))
            .copied()
            .unwrap_or(default as u64) as u32)
    }
    fn build_audio(&mut self, ty: &str, id: u32) -> Result<u32> {
        if ty != TRACK_BUILDER {
            let class = if ty == ATTR_BUILDER {
                ATTRIBUTES
            } else {
                FORMAT
            };
            let result = self.named(class, "")?;
            let values = self
                .obj(id)?
                .fields
                .iter()
                .map(|(k, &v)| (Member::new(class, &k.name, &k.sig), v))
                .collect();
            self.obj_mut(result)?.fields = values;
            return Ok(result);
        }
        if self.audio_option(id, "OffloadedPlayback", 0)? != 0 {
            return self.exception(
                "Ljava/lang/UnsupportedOperationException;",
                "音訊裝置沒有硬體卸載",
            );
        }
        let audio = self.named(TRACK, "")?;
        self.init_track(id, audio, None)?;
        Ok(audio)
    }
    fn init_track(&mut self, id: u32, audio: u32, legacy: Option<usize>) -> Result<()> {
        let mode = self.audio_option(id, "TransferMode", 1)?;
        if mode > 1 {
            return self.exception("Ljava/lang/IllegalArgumentException;", "音軌模式無效");
        }
        let streaming = mode == 1;
        let format = self.audio_option(id, "AudioFormat", 0)?;
        let attrs = self.audio_option(id, "AudioAttributes", 0)?;
        let stream = legacy.unwrap_or(match self.audio_option(attrs, "Usage", 1)? {
            2 => 0,
            3 => 8,
            4 => 4,
            5 | 7..=10 => 5,
            6 => 2,
            13 => 1,
            _ => MUSIC,
        });
        let rate = self.audio_option(format, "SampleRate", RATE)?;
        let channels = match self.audio_option(format, "ChannelMask", 12)? {
            4 | 2 => 1,
            12 | 3 => 2,
            _ => bail!("尚未支援此 AudioTrack 聲道配置"),
        };
        let default_size = if streaming {
            rate.div_ceil(25) * (channels as u32) * 2
        } else {
            0
        };
        let bytes = self.audio_option(id, "BufferSizeInBytes", default_size)? as usize;
        if bytes == 0 || bytes % (channels * 2) != 0 || !(4000..=192000).contains(&rate) {
            return self.exception(
                "Ljava/lang/IllegalArgumentException;",
                "無效的音訊緩衝區或取樣率",
            );
        }
        ensure!(
            matches!(self.audio_option(format, "Encoding", 2)?, 1 | 2),
            "目前 AudioTrack 僅支援 16 位元 PCM"
        );
        let capacity = bytes / (channels * 2);
        ensure!(capacity <= self.audio.room()?, "音軌超出工作階段配額");
        let mut player = Player::new(
            Clip {
                rate,
                samples: Vec::with_capacity(capacity),
            },
            stream,
        );
        player.channels = channels;
        player.streaming = streaming;
        player.session = self.audio_option(id, "SessionId", 0)?;
        if player.session == 0 {
            self.audio.last_session = self
                .audio
                .last_session
                .checked_add(1)
                .context("音訊工作階段編號已滿")?;
            player.session = self.audio.last_session;
        }
        player.capacity = capacity;
        self.audio.players.insert(audio, player);
        Ok(())
    }
    fn audio_builder(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let ty = m.owner.as_str();
        let id = *args.first().context("缺少音訊建構物件")?;
        let name = m.name.as_str();
        let sig = m.sig.as_str();
        ensure!(self.obj(id)?.ty == ty, "音訊建構物件型別不符");
        if name == "<init>" && sig == "()V" {
            return Ok(0);
        }
        if name == "build" && sig == format!("(){};", ty.trim_end_matches("$Builder;")) {
            return self.build_audio(ty, id);
        }
        if (ty, name, sig)
            == (
                ATTR_BUILDER,
                "setLegacyStreamType",
                "(I)Landroid/media/AudioAttributes$Builder;",
            )
        {
            let (usage, kind, flags) = match args.get(1).copied() {
                Some(0) => (2, 1, 0),
                Some(1) => (13, 4, 0),
                Some(2) => (6, 4, 0),
                Some(3) => (1, 2, 0),
                Some(4) => (4, 4, 0),
                Some(5) => (5, 4, 0),
                Some(6) => (2, 1, 4),
                Some(7) => (13, 4, 1),
                Some(8) => (3, 4, 0),
                Some(9) => (0, 1, 0),
                _ => {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "不支援此舊式音訊串流",
                    );
                }
            };
            let flags = self.audio_option(id, "Flags", 0)? | flags;
            for (key, val) in [("Usage", usage), ("ContentType", kind), ("Flags", flags)] {
                self.obj_mut(id)?
                    .fields
                    .insert(Member::new(ty, key, "I"), u64::from(val));
            }
            return Ok(id);
        }
        if let Some(key) = name.strip_prefix("set") {
            let input = match (ty, key) {
                (
                    ATTR_BUILDER,
                    "ContentType"
                    | "Usage"
                    | "Flags"
                    | "AllowedCapturePolicy"
                    | "SpatializationBehavior",
                )
                | (FORMAT_BUILDER, "Encoding" | "SampleRate" | "ChannelMask")
                | (
                    TRACK_BUILDER,
                    "TransferMode" | "BufferSizeInBytes" | "SessionId" | "PerformanceMode",
                ) => "I",
                (ATTR_BUILDER, "HapticChannelsMuted" | "IsContentSpatialized")
                | (TRACK_BUILDER, "OffloadedPlayback") => "Z",
                (TRACK_BUILDER, "AudioFormat") => FORMAT,
                (TRACK_BUILDER, "AudioAttributes") => ATTRIBUTES,
                _ => bail!("尚未支援此音訊建構參數"),
            };
            ensure!(sig == format!("({input}){ty}"), "音訊建構方法簽章不符");
            let value = *args.get(1).context("缺少建構參數")?;
            if key == "AllowedCapturePolicy" && !(1..=3).contains(&value)
                || key == "SpatializationBehavior" && value > 1
            {
                return self.exception("Ljava/lang/IllegalArgumentException;", "無效音訊屬性");
            }
            let value = if key == "Flags" {
                self.audio_option(id, key, 0)? | value
            } else {
                value
            };
            if !matches!(input, "I" | "Z") {
                ensure!(self.obj(value)?.ty == input, "音訊設定物件型別不符");
            }
            self.obj_mut(id)?
                .fields
                .insert(Member::new(ty, key, "I"), value.into());
            return Ok(id);
        }
        if let Some(key) = name.strip_prefix("get")
            && sig == "()I"
        {
            let default = match (ty, key) {
                (ATTRIBUTES, "AllowedCapturePolicy") => 1,
                (ATTRIBUTES, "ContentType" | "Usage" | "Flags" | "SpatializationBehavior")
                | (FORMAT, "Encoding" | "SampleRate" | "ChannelMask" | "ChannelIndexMask") => 0,
                (FORMAT, "ChannelCount") => {
                    return Ok(self.audio_option(id, "ChannelMask", 0)?.count_ones());
                }
                _ => bail!("尚未支援此音訊參數"),
            };
            return self.audio_option(id, key, default);
        }
        match (ty, name, sig) {
            (ATTRIBUTES, "areHapticChannelsMuted", "()Z") => {
                self.audio_option(id, "HapticChannelsMuted", 1)
            }
            (ATTRIBUTES, "isContentSpatialized", "()Z") => {
                self.audio_option(id, "IsContentSpatialized", 0)
            }
            _ => bail!("尚未支援此音訊建構方法"),
        }
    }

    // MODE_STATIC 每次從緩衝區開頭載入資料。範圍先按輸入陣列單位檢查，再截到完整聲道框。
    fn write_track(&mut self, id: u32, byte_input: bool, args: &[u32]) -> Result<u32> {
        let [_, array, offset, count] = *args else {
            return Ok(INVALID);
        };
        let Some(player) = self.audio.players.get_mut(&id) else {
            return Ok(WRONG_STATE);
        };
        let Some(src) = self.objects.get(array as usize) else {
            return Ok(INVALID);
        };
        if src.ty != if byte_input { "[B" } else { "[S" } {
            return Ok(INVALID);
        }
        let (offset, count) = (offset as usize, count as usize);
        if offset.saturating_add(count) > src.array_len() {
            return Ok(INVALID);
        }
        let width = if byte_input { 2 } else { 1 };
        let stride = width * player.channels;
        let n = (count / stride).min(player.write_room(Instant::now()));
        if n == 0 {
            return Ok(0);
        }
        if !player.streaming {
            player.clip.samples.clear();
        }
        for i in 0..n {
            let sample = |channel: usize| {
                let at = offset + i * stride + channel;
                if byte_input {
                    i16::from_le_bytes([src.bytes[at], src.bytes[at + 1]])
                } else {
                    src.items[at] as i16
                }
            };
            player
                .clip
                .samples
                .push([sample(0), sample(stride - width)]);
        }
        if player.repeat.is_some_and(|(_, end, _)| end > n) {
            player.repeat = None;
        }
        Ok((n * stride) as u32)
    }
    fn track_call(&mut self, name: &str, sig: &str, args: &[u32]) -> Result<u32> {
        if let ("getMinBufferSize", "(III)I", [rate, mask, encoding]) = (name, sig, args) {
            let channels = match mask {
                4 | 2 => 1,
                12 | 3 => 2,
                _ => return Ok(INVALID),
            };
            return Ok(
                if (4000..=192000).contains(rate) && matches!(encoding, 1 | 2) {
                    rate.div_ceil(25) * channels * 2
                } else {
                    INVALID
                },
            );
        }
        if (name, sig)
            == (
                "isDirectPlaybackSupported",
                "(Landroid/media/AudioFormat;Landroid/media/AudioAttributes;)Z",
            )
        {
            if args.contains(&0) {
                return self.exception("Ljava/lang/NullPointerException;", "缺少音訊格式或屬性");
            }
            return Ok(0);
        }
        if (name, sig) == ("getMaxVolume", "()F") {
            return Ok(1f32.to_bits());
        }
        if (name, sig) == ("getNativeOutputSampleRate", "(I)I") {
            return Ok(RATE);
        }
        let arg = |i: usize| args.get(i).copied().context("缺少音軌參數");
        let id = arg(0)?;
        if let ("write", "(Ljava/nio/ByteBuffer;II)I", [_, buf, size, mode]) = (name, sig, args) {
            if *mode > 1 {
                return Ok(INVALID);
            }
            let Some(p) = self.audio.players.get_mut(&id) else {
                return Ok(WRONG_STATE);
            };
            let stride = p.channels * 2;
            let limit = p.write_room(Instant::now()) * stride;
            let Some(bytes) = self.pcm_bytes(*buf, *size as usize, limit, stride)? else {
                return Ok(INVALID);
            };
            let p = self.audio.players.get_mut(&id).unwrap();
            if !p.streaming && !bytes.is_empty() {
                p.clip.samples.clear();
                p.repeat = None;
            }
            p.clip.samples.extend(bytes.chunks_exact(stride).map(|v| {
                [
                    i16::from_le_bytes([v[0], v[1]]),
                    i16::from_le_bytes([v[stride - 2], v[stride - 1]]),
                ]
            }));
            return Ok(bytes.len() as u32);
        }
        if name == "write" && matches!(sig, "([SII)I" | "([BII)I") {
            return self.write_track(id, sig == "([BII)I", args);
        }
        let Some(player) = self.audio.players.get_mut(&id) else {
            return Ok(if name == "getState" { 0 } else { WRONG_STATE });
        };
        let now = Instant::now();
        Ok(match (name, sig) {
            ("getState", "()I") => {
                if !player.streaming && player.clip.samples.is_empty() {
                    2
                } else {
                    1
                }
            }
            ("getPlayState", "()I") => {
                if player.active(now) || player.streaming && player.started.is_some() {
                    3
                } else if player.stopped || player.started.is_some() {
                    1
                } else {
                    2
                }
            }
            ("isOffloadedPlayback", "()Z") => 0,
            ("getSampleRate", "()I") => player.clip.rate,
            ("getChannelCount", "()I") => player.channels as u32,
            ("getBufferSizeInFrames" | "getBufferCapacityInFrames", "()I") => {
                player.capacity as u32
            }
            ("getPlaybackHeadPosition", "()I") => (player.retired + player.head(now) as u64) as u32,
            ("getAudioSessionId", "()I") => player.session,
            ("getUnderrunCount", "()I") => player.underruns,
            ("setPlaybackHeadPosition" | "setLoopPoints" | "reloadStaticData", _)
                if player.streaming =>
            {
                WRONG_STATE
            }
            ("setPlaybackHeadPosition", "(I)I") => {
                let frame = arg(1)? as usize;
                if player.active(now) {
                    return Ok(WRONG_STATE);
                }
                if frame > player.clip.samples.len() {
                    return Ok(INVALID);
                }
                player.started = None;
                player.offset = frame as u64 * u64::from(RATE);
                0
            }
            ("setLoopPoints", "(III)I") => {
                if player.active(now) {
                    return Ok(WRONG_STATE);
                }
                let (start, end, count) = (arg(1)? as usize, arg(2)? as usize, arg(3)? as i32);
                if count < -1 || (count != 0 && (start >= end || end > player.clip.samples.len())) {
                    return Ok(INVALID);
                }
                player.repeat = (count != 0).then_some((start, end, count));
                0
            }
            ("reloadStaticData", "()I") => {
                if player.active(now) {
                    return Ok(WRONG_STATE);
                }
                player.stop();
                0
            }
            // Android 的 flush 只對串流模式有效，靜態音軌保留原始內容。
            ("flush", "()V") => {
                if player.streaming && player.started.is_none() {
                    player.clip.samples.clear();
                    player.offset = 0;
                    player.retired = 0;
                }
                0
            }
            _ => bail!("尚未支援此靜態音軌操作"),
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fixture() -> Result<App> {
        let root = std::env::var_os("AOS_ANDROID_FIXTURES")
            .unwrap_or_else(|| "build/android-direct/fixtures".into());
        App::load(&Path::new(&root).join("control.apk"))
    }
    #[test]
    fn desktop_pcm_follows_sample_clock() -> Result<()> {
        let t = Instant::now();
        let mut audio = Audio::default();
        let mut player = Player::new(
            Clip {
                rate: RATE,
                samples: (0..QUANTUM * 16).map(|v| [v as i16, -(v as i16)]).collect(),
            },
            MUSIC,
        );
        player.streaming = true;
        player.play(t);
        audio.players.insert(1, player);
        audio.volumes[MUSIC] = 15;
        let mut tx = Vec::new();
        for (elapsed, start, end) in [(0, 0, 10), (35, 10, 13), (76, 13, 16)] {
            tx.clear();
            let now = t + Duration::from_millis(elapsed);
            audio.players.get_mut(&1).unwrap().write_room(now);
            assert!(audio.stream_pcm(&mut tx, now)?.unwrap() > now);
            assert_eq!(audio.next, Some(t + Duration::from_millis(end * 10)));
            assert_eq!(tx.len(), (end - start) as usize * (20 + QUANTUM * 4));
            let mut rx = tx.as_slice();
            for n in start..end {
                let mut data = [0; 20 + QUANTUM * 4];
                rx.read_exact(&mut data)?;
                assert_eq!(u32at(&data, 0)?, 8);
                for (i, frame) in data[20..].chunks_exact(4).enumerate() {
                    let v = (n as usize * QUANTUM + i) as i16;
                    assert_eq!(frame, [v.to_le_bytes(), (-v).to_le_bytes()].as_flattened());
                }
            }
        }
        assert_eq!(
            audio.stream_pcm(&mut tx, t + Duration::from_millis(160))?,
            None
        );
        Ok(())
    }
    #[test]
    fn mix_and_seek() {
        let t = Instant::now();
        let mut player = Player::new(
            Clip {
                rate: 24000,
                samples: vec![[0, 200], [100, -200], [200, 0], [300, 200]],
            },
            MUSIC,
        );
        player.gains = [1., 0.5];
        player.play(t);
        let mut out = [[0.; 2]; 9];
        player.mix(t, 1., &mut out);
        assert_eq!(
            out,
            [
                [0., 100.],
                [50., 0.],
                [100., -100.],
                [150., -50.],
                [200., 0.],
                [250., 50.],
                [300., 100.],
                [300., 100.],
                [0., 0.]
            ]
        );
        let later = t + Duration::from_millis(1);
        assert!(!player.active(later));
        player.repeat = Some((1, 3, 2));
        assert_eq!(
            (0..9).map(|i| player.index(i)).collect::<Vec<_>>(),
            [0, 1, 2, 1, 2, 1, 2, 3, 4]
        );
        player.repeat = Some((1, 3, -1));
        player.play(later);
        player.pause(later + Duration::from_millis(2));
        assert_eq!(player.head(later + Duration::from_secs(1)), 2);
        player.stop();
        assert!(player.stopped);
        assert_eq!(player.offset, 0);
    }
    #[test]
    #[ignore = "需先產生 control.apk"]
    fn fixture_playback() -> Result<()> {
        let mut app = fixture()?;
        let obj = app.named("Landroid/app/Activity;", "")?;
        let sound = app.api(
            &Member::new(RINGS, "getDefaultUri", "(I)Landroid/net/Uri;"),
            &[1],
        )?;
        let ring = app.api(
            &Member::new(
                RINGS,
                "getRingtone",
                "(Landroid/content/Context;Landroid/net/Uri;)Landroid/media/Ringtone;",
            ),
            &[obj, sound],
        )?;
        assert_ne!(ring, 0);
        app.api(&Member::new(RING, "play", "()V"), &[ring])?;
        let t = app.audio.players[&ring].started.unwrap();
        let loud = (0..10)
            .map(|i| app.audio.mix(t + Duration::from_millis(10 * i)))
            .flatten()
            .any(|b| b != 0);
        assert!(loud);
        let mixer = app.audio_manager()?;
        app.api(
            &Member::new(MANAGER, "setStreamVolume", "(III)V"),
            &[mixer, 2, 0, 0],
        )?;
        assert!(app.audio.mix(t).iter().all(|&b| b == 0));
        app.api(&Member::new(RING, "stop", "()V"), &[ring])?;
        assert_eq!(app.api(&Member::new(RING, "isPlaying", "()Z"), &[ring])?, 0);
        let path = app.named(settings::URI, "file:///etc/passwd")?;
        assert_eq!(
            app.api(
                &Member::new(
                    RINGS,
                    "getRingtone",
                    "(Landroid/content/Context;Landroid/net/Uri;)Landroid/media/Ringtone;"
                ),
                &[obj, path]
            )?,
            0
        );

        let b = app.named(FORMAT_BUILDER, "")?;
        for (name, n) in [
            ("setEncoding", 2),
            ("setChannelMask", 12),
            ("setSampleRate", RATE),
        ] {
            assert_eq!(
                app.api(
                    &Member::new(FORMAT_BUILDER, name, &format!("(I){FORMAT_BUILDER}")),
                    &[b, n]
                )?,
                b
            );
        }
        let fmt = app.api(
            &Member::new(FORMAT_BUILDER, "build", &format!("(){FORMAT}")),
            &[b],
        )?;
        let b = app.named(TRACK_BUILDER, "")?;
        for (name, kind, n) in [
            ("setAudioFormat", FORMAT, fmt),
            ("setTransferMode", "I", 0),
            ("setBufferSizeInBytes", "I", 8),
        ] {
            assert_eq!(
                app.api(
                    &Member::new(TRACK_BUILDER, name, &format!("({kind}){TRACK_BUILDER}")),
                    &[b, n]
                )?,
                b
            );
        }
        let track = app.api(
            &Member::new(TRACK_BUILDER, "build", &format!("(){TRACK}")),
            &[b],
        )?;
        let state = Member::new(TRACK, "getState", "()I");
        assert_eq!(app.api(&state, &[track])?, 2);
        let data = app.array("[S", 6)?;
        app.obj_mut(data)?.items = vec![0, 1500, (-3000i32) as u32, 4500, 7500, 0];
        let write = Member::new(TRACK, "write", "([SII)I");
        assert_eq!(app.api(&write, &[track, data, 4, 4])?, INVALID);
        assert_eq!(app.api(&write, &[track, data, 1, 4])?, 4);
        let bytes = app.array("[B", 10)?;
        app.obj_mut(bytes)?.bytes[1..9]
            .copy_from_slice(&[0xdc, 0x05, 0x48, 0xf4, 0x94, 0x11, 0x4c, 0x1d]);
        assert_eq!(
            app.api(
                &Member::new(TRACK, "write", "([BII)I"),
                &[track, bytes, 1, 8]
            )?,
            8
        );
        assert_eq!(app.audio.players[&track].clip.samples[0], [1500, -3000]);
        assert_eq!(app.api(&state, &[track])?, 1);
        let loops = Member::new(TRACK, "setLoopPoints", "(III)I");
        assert_eq!(app.api(&loops, &[track, 0, 3, u32::MAX])?, INVALID);
        assert_eq!(app.api(&loops, &[track, 0, 2, u32::MAX])?, 0);
        app.api(&Member::new(TRACK, "play", "()V"), &[track])?;
        let t = app.audio.players[&track].started.unwrap();
        let pcm = app.audio.mix(t);
        assert_eq!(&pcm[0..8], &pcm[8..16]);
        assert_eq!(
            pcm[..8]
                .chunks_exact(2)
                .map(|pair| i16::from_le_bytes(pair.try_into().unwrap()))
                .collect::<Vec<_>>(),
            [1000, -2000, 3000, 5000]
        );
        let mut packet = Vec::new();
        assert!(app.audio.stream_pcm(&mut packet, Instant::now())?.is_some());
        assert_eq!(
            &packet[..20],
            [8u32, RATE, 2, QUANTUM as u32, 2]
                .map(u32::to_le_bytes)
                .as_flattened()
        );
        assert!(packet[20..].iter().any(|v| *v != 0));
        assert_eq!(app.api(&loops, &[track, 0, 0, 0])?, WRONG_STATE);
        app.api(&Member::new(TRACK, "pause", "()V"), &[track])?;
        app.api(
            &Member::new(TRACK, "setPlaybackHeadPosition", "(I)I"),
            &[track, 1],
        )?;
        assert_eq!(
            app.api(
                &Member::new(TRACK, "getPlaybackHeadPosition", "()I"),
                &[track]
            )?,
            1
        );
        app.api(&Member::new(TRACK, "release", "()V"), &[track])?;
        assert_eq!(app.api(&state, &[track])?, 0);
        Ok(())
    }

    #[test]
    #[ignore = "需下載固定 SHA-256 樣本，僅讀取音訊，無須執行外部程式"]
    fn downloaded_audio() -> Result<()> {
        use sha2::{Digest, Sha256};
        let samples = std::env::var_os("AOS_ANDROID_SAMPLES")
            .unwrap_or_else(|| "build/android-direct/samples".into());
        let mut total = 0;
        let mut failures = Vec::new();
        for line in include_str!("../../../../tests/android_samples.tsv").lines() {
            let mut parts = line.split('\t');
            let name = parts.next().unwrap();
            let path = Path::new(&samples).join(name);
            let mut file = std::fs::File::open(&path)?;
            let mut hash = Sha256::new();
            std::io::copy(&mut file, &mut hash)?;
            ensure!(
                format!("{:x}", hash.finalize()) == parts.next().unwrap(),
                "雜湊不符 {name}"
            );
            let mut package = package::Package::open(&path)?;
            for archive in std::iter::once(&mut package.archive)
                .chain(package.splits.iter_mut().map(|(_, a)| a))
            {
                let files = archive
                    .file_names()
                    .filter(|key| {
                        key.starts_with("res/")
                            && [".mp3", ".ogg", ".wav"]
                                .iter()
                                .any(|ext| key.to_ascii_lowercase().ends_with(ext))
                    })
                    .map(str::to_owned)
                    .collect::<Vec<_>>();
                for key in files {
                    let buf = package::read(archive, &key, 4 * 1024 * 1024)?;
                    let clip = match Clip::decode(buf, MAX_FRAMES) {
                        Ok(clip) => clip,
                        Err(e) => {
                            failures.push(format!("{name} {key} {e}"));
                            continue;
                        }
                    };
                    let len = clip.samples.len() as u64;
                    let rate = clip.rate;
                    let frames = (len * u64::from(RATE)).div_ceil(u64::from(rate));
                    let mut p = Player::new(clip, MUSIC);
                    let t = Instant::now();
                    p.play(t);
                    let mut peak = 0f32;
                    // 依桌面的 10 毫秒批次比對，不為整首重新取樣的音效配置暫存區。
                    for offset in (0..=frames).step_by(QUANTUM) {
                        let mut out = [[0.; 2]; QUANTUM];
                        p.mix(
                            t + Duration::from_millis(10 * (offset / QUANTUM as u64)),
                            1.,
                            &mut out,
                        );
                        peak = out.iter().flatten().map(|v| v.abs()).fold(peak, f32::max);
                        if frames - offset < QUANTUM as u64 {
                            assert!(
                                out[(frames - offset) as usize..]
                                    .iter()
                                    .all(|v| *v == [0.; 2])
                            );
                        }
                    }
                    ensure!(peak > 0., "音效輸出為空 {name} {key}");
                    let finish =
                        t + Duration::from_nanos((len * 1_000_000_000).div_ceil(u64::from(rate)));
                    assert!(p.active(finish - Duration::from_nanos(1)));
                    assert!(!p.active(finish));
                    eprintln!("PCM\t{name}\t{key}\t{rate}\t{len}\t{frames}\t{peak}");
                    total += 1;
                }
            }
        }
        eprintln!(
            "音效解碼及混音通過 {total} 個，未通過 {} 個",
            failures.len()
        );
        ensure!(total > 0 && failures.is_empty(), "音效未通過 {failures:?}");
        Ok(())
    }
}
