//! Android 同步與非同步解碼介面。只列出隔離程序可用的格式，硬體畫格依實際輸出統計。
use super::decoder::{Decoder, Frame};
use super::*;
use std::collections::VecDeque;
pub(super) const CODEC: &str = "Landroid/media/MediaCodec;";
pub(super) const LIST: &str = "Landroid/media/MediaCodecList;";
pub(super) const INFO: &str = "Landroid/media/MediaCodecInfo;";
pub(super) const CAPS: &str = "Landroid/media/MediaCodecInfo$CodecCapabilities;";
pub(super) const VIDEO: &str = "Landroid/media/MediaCodecInfo$VideoCapabilities;";
pub(super) const AUDIO: &str = "Landroid/media/MediaCodecInfo$AudioCapabilities;";
const LEVEL: &str = "Landroid/media/MediaCodecInfo$CodecProfileLevel;";
const MIME: [&str; 4] = [
    "video/avc",
    "video/x-vnd.on2.vp9",
    "audio/mp4a-latm",
    "audio/opus",
];
const NAME: [&str; 4] = [
    "c2.agenticos.avc.decoder",
    "c2.agenticos.vp9.decoder",
    "c2.agenticos.aac.decoder",
    "c2.agenticos.opus.decoder",
];
const RATES: &[u32] = &[
    8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 64000, 88200, 96000,
];
const INVALID: &str = "Ljava/lang/IllegalArgumentException;";
const STATE: &str = "Ljava/lang/IllegalStateException;";
fn available() -> impl Iterator<Item = usize> {
    (0..4).filter(|i| Decoder::present() & (1 << i) != 0)
}
fn supported(w: u32, h: u32) -> bool {
    w > 0 && h > 0 && w <= 4096 && h <= 4096 && w * h <= 4194304
}
#[derive(Default)]
pub(super) struct Codecs {
    open: HashMap<u32, Session>,
    started: [u64; 4],
    packets: [u64; 4],
    decoded: [u64; 2],
    hardware: [u64; 2],
    hardware_rendered: u64,
    pub(super) rendered: u64,
    first_pts: Option<i64>,
    last_pts: Option<i64>,
}
impl Codecs {
    pub(super) fn stats(&self) -> Value {
        let streams = MIME
            .iter()
            .enumerate()
            .filter(|(i, _)| self.started[*i] != 0)
            .map(
                |(i, mime)| json!({"mime":mime,"starts":self.started[i],"packets":self.packets[i]}),
            )
            .collect::<Vec<_>>();
        json!({"streams":streams,"hardware_video_frames":self.hardware.iter().sum::<u64>(),"hardware_rendered":self.hardware_rendered,"videotoolbox":{"avc":self.hardware[0],"vp9":self.hardware[1]},"video_frames":self.decoded[0],"audio_frames":self.decoded[1],"rendered":self.rendered,"first_render_us":self.first_pts,"last_render_us":self.last_pts})
    }
}
#[derive(Default)]
struct Session {
    index: usize,
    format: u32,
    output: u32,
    surface: u32,
    started: bool,
    handler: u32,
    callback: u32,
    generation: u32,
    posted: bool,
    suspended: bool,
    changed: bool,
    eos: bool,
    input: u32,
    pcm: u32,
    writing: bool,
    reading: bool,
    process: Option<Decoder>,
    queue: VecDeque<Frame>,
    operating_rate: Option<f32>,
    pending_config: Vec<u8>,
}
impl Session {
    fn queue_limit(&self) -> usize {
        // 影片以約 1/4 秒為預取目標。operating-rate 是吞吐量提示，不能改變畫格時間戳。
        if self.index < 2
            && let Some(rate) = self.operating_rate
        {
            return ((rate * 0.25).ceil() as usize).clamp(2, 8);
        }
        8
    }
}
impl App {
    fn format_field(&self, format: u32, name: &str) -> Result<u32> {
        Ok(self
            .obj(format)?
            .fields
            .iter()
            .find(|(k, _)| k.name == name)
            .map_or(0, |(_, v)| *v as u32))
    }
    fn format_supported(&self, index: usize, fmt: u32) -> Result<bool> {
        let mime = self.format_field(fmt, "mime")?;
        if mime == 0 || !self.obj(mime)?.text.eq_ignore_ascii_case(MIME[index]) {
            return Ok(false);
        }
        if index < 2 {
            let w = self.format_field(fmt, "width")?;
            let h = self.format_field(fmt, "height")?;
            Ok((w == 0 || h == 0 || supported(w, h))
                && self.format_field(fmt, "feature-secure-playback")? == 0)
        } else {
            let rate = self.format_field(fmt, "sample-rate")?;
            Ok(self.format_field(fmt, "channel-count")? <= 2
                && (rate == 0 || RATES.contains(&rate)))
        }
    }
    fn codec_info(&mut self, ty: &str, index: usize) -> Result<u32> {
        let obj = self.named(ty, "")?;
        self.obj_mut(obj)?.scalar = index as u64;
        if ty == CAPS {
            let profiles: &[(u32, u32)] = match index {
                0 => &[(1, 4096), (2, 4096), (8, 4096)],
                1 => &[(1, 128)],
                2 => &[(2, 0)],
                _ => &[],
            };
            let list = self.array(&format!("[{LEVEL}"), profiles.len())?;
            for (i, &(p, l)) in profiles.iter().enumerate() {
                let item = self.named(LEVEL, "")?;
                self.put_instance_field(item, &Member::new(LEVEL, "profile", "I"), p.into())?;
                self.put_instance_field(item, &Member::new(LEVEL, "level", "I"), l.into())?;
                self.obj_mut(list)?.items[i] = item;
            }
            self.put_instance_field(
                obj,
                &Member::new(CAPS, "profileLevels", &format!("[{LEVEL}")),
                list.into(),
            )?;
            let colors = self.array("[I", usize::from(index < 2))?;
            if index < 2 {
                self.obj_mut(colors)?.items[0] = 0x7f000789;
            }
            self.put_instance_field(obj, &Member::new(CAPS, "colorFormats", "[I"), colors.into())?;
        }
        Ok(obj)
    }
    fn codec_range(&mut self, lo: u32, hi: u32, rate: bool) -> Result<u32> {
        let out = self.named(range::RANGE, "")?;
        for n in [lo, hi] {
            let value = if rate {
                self.box_result("D", (n as f64).to_bits())?
            } else {
                self.box_result("I", n as u64)?
            };
            self.obj_mut(out)?.items.push(value);
        }
        Ok(out)
    }
    pub(super) fn media_codec(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let op = m.name.as_str();
        let ty = m.owner.as_str();
        if ty == LIST {
            return match (op, args) {
                ("<init>", [id, kind]) => {
                    self.obj_mut(*id)?.id = *kind;
                    Ok(0)
                }
                ("getCodecCount", []) => Ok(available().count() as u32),
                ("getCodecInfoAt", [i]) => match available().nth(*i as usize) {
                    Some(k) => self.codec_info(INFO, k),
                    None => self.exception(INVALID, "沒有指定的編解碼器"),
                },
                ("getCodecInfos", [_]) => {
                    let out = self.array("[Landroid/media/MediaCodecInfo;", available().count())?;
                    for (i, index) in available().enumerate() {
                        let info = self.codec_info(INFO, index)?;
                        self.obj_mut(out)?.items[i] = info;
                    }
                    Ok(out)
                }
                ("findDecoderForFormat", [_, format]) => {
                    for index in available() {
                        if self.format_supported(index, *format)? {
                            return self.string(NAME[index]);
                        }
                    }
                    Ok(0)
                }
                ("findEncoderForFormat", [_, _]) => Ok(0),
                _ => bail!("未支援的編解碼器清單查詢"),
            };
        }
        let (&id, rest) = args.split_first().context("缺少解碼器參數")?;
        if ty == CODEC {
            if matches!(
                op,
                "createByCodecName" | "createDecoderByType" | "createEncoderByType"
            ) {
                let value = &self.obj(id)?.text;
                let Some(index) = available().find(|&i| match op {
                    "createByCodecName" => value == NAME[i],
                    "createDecoderByType" => value.eq_ignore_ascii_case(MIME[i]),
                    _ => false,
                }) else {
                    return self.exception("Ljava/io/IOException;", "沒有可用的解碼器");
                };
                if self.codecs.open.len() >= 4 {
                    return self.exception("Ljava/io/IOException;", "同時使用的解碼器過多");
                }
                let key = self.named(CODEC, "")?;
                self.codecs.open.insert(
                    key,
                    Session {
                        index,
                        ..Default::default()
                    },
                );
                return Ok(key);
            }
            if op == "release" {
                self.codecs.open.remove(&id);
                return Ok(0);
            }
            let Some(mut state) = self.codecs.open.remove(&id) else {
                return self.exception(STATE, "解碼器已釋放");
            };
            let result = if state.callback != 0
                && matches!(
                    op,
                    "dequeueInputBuffer"
                        | "dequeueOutputBuffer"
                        | "getInputBuffers"
                        | "getOutputBuffers"
                ) {
                self.exception(STATE, "非同步解碼請使用回呼交付的緩衝區")
            } else {
                self.codec_command(&mut state, op, rest)
            };
            self.codecs.open.insert(id, state);
            if result.is_ok() {
                self.post_codec(id)?;
            }
            return result;
        }
        let i = self.obj(id)?.scalar as usize;
        ensure!(i < 4, "無效的解碼器序號");
        match (op, rest) {
            ("getName" | "getCanonicalName", []) => self.string(NAME[i]),
            ("getSupportedTypes", []) => {
                let array = self.array("[Ljava/lang/String;", 1)?;
                let mime = self.string(MIME[i])?;
                self.obj_mut(array)?.items[0] = mime;
                Ok(array)
            }
            ("getCapabilitiesForType", [s]) => {
                if self.obj(*s)?.text.eq_ignore_ascii_case(MIME[i]) {
                    self.codec_info(CAPS, i)
                } else {
                    self.exception(INVALID, "解碼器不支援指定格式")
                }
            }
            ("isAlias" | "isEncoder" | "isVendor" | "getEncoderCapabilities", []) => Ok(0),
            ("isHardwareAccelerated", []) => Ok(Decoder::hardware(i).into()),
            ("isSoftwareOnly", []) => Ok((!Decoder::hardware(i)).into()),
            ("isFeatureRequired" | "isFeatureSupported", [_]) => Ok(0),
            ("isFormatSupported", [fmt]) => Ok(self.format_supported(i, *fmt)?.into()),
            ("getVideoCapabilities", []) => {
                if i < 2 {
                    self.codec_info(VIDEO, i)
                } else {
                    Ok(0)
                }
            }
            ("getAudioCapabilities", []) => {
                if i >= 2 {
                    self.codec_info(AUDIO, i)
                } else {
                    Ok(0)
                }
            }
            ("getMaxSupportedInstances", []) => Ok(4),
            ("getMaxInputChannelCount", []) => Ok(2),
            ("getMinInputChannelCount" | "getWidthAlignment" | "getHeightAlignment", []) => Ok(1),
            ("getBitrateRange", []) => {
                self.codec_range(1, if i < 2 { 50000000 } else { 512000 }, false)
            }
            ("getSupportedHeights" | "getSupportedWidths", []) => self.codec_range(1, 4096, false),
            ("getSupportedHeightsFor" | "getSupportedWidthsFor", [n]) if (1..=4096).contains(n) => {
                self.codec_range(1, (4194304 / n).min(4096), false)
            }
            ("getSupportedFrameRates", []) => self.codec_range(1, 60, false),
            ("getSupportedFrameRatesFor", [w, h]) if supported(*w, *h) => {
                self.codec_range(1, 60, true)
            }
            // 解碼器沒有裝置廠商公布的效能測量或保證，不可由尺寸上限推導。
            ("getAchievableFrameRatesFor", [_, _]) | ("getSupportedPerformancePoints", []) => Ok(0),
            ("isSizeSupported", [w, h]) => Ok(supported(*w, *h).into()),
            ("areSizeAndRateSupported", [w, h, _, _]) => Ok((supported(*w, *h)
                && (1.0..=60.).contains(&f64::from_bits(api::pair(rest, 2)?)))
            .into()),
            ("isSampleRateSupported", [rate]) => Ok(RATES.contains(rate).into()),
            ("getSupportedSampleRates", []) => {
                let out = self.array("[I", RATES.len())?;
                self.obj_mut(out)?.items.copy_from_slice(RATES);
                Ok(out)
            }
            ("getSupportedSampleRateRanges", []) => {
                let out = self.array("[Landroid/util/Range;", RATES.len())?;
                for (i, &rate) in RATES.iter().enumerate() {
                    let range = self.codec_range(rate, rate, false)?;
                    self.obj_mut(out)?.items[i] = range;
                }
                Ok(out)
            }
            _ => bail!("尚未支援此解碼能力查詢"),
        }
    }
    fn decoder_input(&mut self, n: u32) -> Result<u32> {
        Ok(self.byte_buffer(
            &Member::new(
                byte_buffer::TYPE,
                "allocateDirect",
                "(I)Ljava/nio/ByteBuffer;",
            ),
            &[n],
        )? as u32)
    }
    fn decoder_out(&mut self, s: &Session, a: u32, b: u32) -> Result<u32> {
        let video = s.index < 2;
        let id = self.named(codec::FORMAT, "")?;
        let mime = self.string(if video { "video/raw" } else { "audio/raw" })?;
        for (k, ty, n) in [
            ("mime", "Ljava/lang/String;", mime),
            (if video { "width" } else { "sample-rate" }, "I", a),
            (if video { "height" } else { "channel-count" }, "I", b),
            (
                if video {
                    "color-format"
                } else {
                    "pcm-encoding"
                },
                "I",
                if video { 0x7f000789 } else { 2 },
            ),
        ] {
            self.bundle_put(id, Member::new(codec::FORMAT, k, ty), n.into())?;
        }
        Ok(id)
    }
    fn post_codec(&mut self, id: u32) -> Result<()> {
        if let Some(s) = self.codecs.open.get_mut(&id)
            && s.callback != 0
            && s.started
            && !s.suspended
            && !s.posted
            && ((!s.reading && !s.queue.is_empty())
                || (!s.eos
                    && !s.writing
                    && s.queue.len() < s.queue_limit()
                    && s.queue.iter().map(|f| f.data.len()).sum::<usize>() < 16 * 1024 * 1024))
        {
            let task = concurrent::Task::Codec(s.handler, id, s.generation);
            self.enqueue_main(task, 0, false)?;
            self.codecs
                .open
                .get_mut(&id)
                .context("解碼器已關閉")?
                .posted = true;
        }
        Ok(())
    }
    pub(super) fn codec_callback(&mut self, id: u32, generation: u32) -> Result<()> {
        let Some(mut s) = self.codecs.open.remove(&id) else {
            return Ok(());
        };
        if generation != s.generation || !s.started || s.suspended || s.callback == 0 {
            self.codecs.open.insert(id, s);
            return Ok(());
        }
        s.posted = false;
        let callback = s.callback;
        let next = (|| -> Result<Option<(&'static str, &'static str, Vec<u32>)>> {
            let event = if !s.reading && !s.queue.is_empty() {
                let info = self.named(codec::BUFFER, "")?;
                let slot = self.codec_command(&mut s, "dequeueOutputBuffer", &[info, 0, 0])?;
                if slot == (-2i32) as u32 {
                    (
                        "onOutputFormatChanged",
                        "(Landroid/media/MediaCodec;Landroid/media/MediaFormat;)V",
                        vec![callback, id, s.output],
                    )
                } else {
                    ensure!(slot == 0, "輸出緩衝區不可用");
                    (
                        "onOutputBufferAvailable",
                        "(Landroid/media/MediaCodec;ILandroid/media/MediaCodec$BufferInfo;)V",
                        vec![callback, id, slot, info],
                    )
                }
            } else {
                let slot = self.codec_command(&mut s, "dequeueInputBuffer", &[0, 0])?;
                if slot != 0 {
                    return Ok(None);
                }
                (
                    "onInputBufferAvailable",
                    "(Landroid/media/MediaCodec;I)V",
                    vec![callback, id, slot],
                )
            };
            Ok(Some(event))
        })();
        self.codecs.open.insert(id, s);
        let Some(event) = next? else {
            return Ok(());
        };
        self.invoke(
            &Member::new(codec::CALLBACK, event.0, event.1),
            &event.2,
            0x6e,
        )?;
        self.post_codec(id)
    }
    fn codec_command(&mut self, s: &mut Session, op: &str, a: &[u32]) -> Result<u32> {
        let index = s.index;
        let video = index < 2;
        match (op, a) {
            ("getName" | "getCanonicalName", []) => return self.string(NAME[index]),
            ("getCodecInfo", []) => return self.codec_info(INFO, index),
            ("configure", [fmt, out, crypto, flags]) if !s.started => {
                if *crypto != 0 || *flags != 0 || !self.format_supported(index, *fmt)? {
                    return self.exception(INVALID, "不支援編碼、受保護內容或此媒體格式");
                }
                if video
                    && (*out == 0
                        || !self
                            .graphics
                            .textures
                            .contains_key(&self.obj(*out)?.listener))
                {
                    return self.exception(INVALID, "影片需要有效的輸出畫面");
                }
                s.format = *fmt;
                s.surface = *out;
                return Ok(0);
            }
            ("start", []) if s.started && s.suspended => {
                s.suspended = false;
                return Ok(0);
            }
            ("start", []) if s.format != 0 && !s.started => {
                let mut csd = Vec::new();
                for key in ["csd-0", "csd-1", "csd-2"] {
                    let buf = self.format_field(s.format, key)?;
                    if buf == 0 {
                        continue;
                    }
                    if index == 3 && key != "csd-0" {
                        continue;
                    }
                    csd.extend(self.codec_bytes(buf, None)?);
                    ensure!(csd.len() <= 1048576, "初始解碼資料過大");
                }
                let a = self.format_field(s.format, if video { "width" } else { "sample-rate" })?;
                let b =
                    self.format_field(s.format, if video { "height" } else { "channel-count" })?;
                s.process = Some(match Decoder::configure(index as u32, a, b, &csd) {
                    Ok(d) => d,
                    Err(_) => return self.exception(STATE, "無法初始化解碼器"),
                });
                s.output = self.decoder_out(s, a, b)?;
                let n = self
                    .format_field(s.format, "max-input-size")?
                    .clamp(if video { 1048576 } else { 65536 }, 4194304);
                s.input = self.decoder_input(n)?;
                if !video {
                    s.pcm = self.decoder_input(262144)?;
                }
                self.codecs.started[index] += 1;
                s.started = true;
                s.changed = true;
                return Ok(0);
            }
            ("stop" | "reset", []) => {
                *s = Session {
                    index,
                    generation: s.generation.wrapping_add(1),
                    ..Default::default()
                };
                return Ok(0);
            }
            ("setVideoScalingMode", [1 | 2]) if video => return Ok(0),
            ("setOutputSurface", [out]) if video => {
                if *out == 0
                    || !self
                        .graphics
                        .textures
                        .contains_key(&self.obj(*out)?.listener)
                {
                    return self.exception(INVALID, "畫面無效");
                }
                s.surface = *out;
                return Ok(0);
            }
            ("setCallback", [cb] | [cb, _]) if !s.started && s.format == 0 => {
                s.callback = *cb;
                s.handler = a.get(1).copied().unwrap_or(0);
                s.generation = s.generation.wrapping_add(1);
                s.posted = false;
                return Ok(0);
            }
            ("setCallback", _) => return self.exception(STATE, "請在配置解碼器前設定回呼"),
            _ if !s.started => return self.exception(STATE, "解碼器尚未啟動"),
            _ => {}
        }
        match (op, a) {
            ("setParameters", [bundle]) => {
                if *bundle != 0 {
                    let settings = self.obj(*bundle)?;
                    if settings.ty != bundle::BUNDLE {
                        return self.exception(INVALID, "解碼提示需要 Bundle");
                    }
                    for (key, &value) in settings.fields.iter() {
                        if key.name == "operating-rate" {
                            let n = match key.sig.as_str() {
                                "F" => f32::from_bits(value as u32),
                                "I" => value as i32 as f32,
                                _ => continue,
                            };
                            s.operating_rate = (n.is_finite() && n > 0.).then_some(n);
                        }
                    }
                }
            }
            ("getInputFormat", []) => return Ok(s.format),
            ("getOutputFormat", [] | [0]) => return Ok(s.output),
            ("getInputBuffers" | "getOutputBuffers", []) => {
                let array = self.array("[Ljava/nio/ByteBuffer;", 1)?;
                self.obj_mut(array)?.items[0] = if op == "getInputBuffers" {
                    s.input
                } else {
                    s.pcm
                };
                return Ok(array);
            }
            ("getInputBuffer", [0]) if s.writing => return Ok(s.input),
            ("getOutputBuffer", [0]) if s.reading => return Ok(s.pcm),
            ("dequeueInputBuffer", [_, _]) => {
                if s.writing
                    || s.eos
                    || s.queue.len() >= s.queue_limit()
                    || s.queue.iter().map(|f| f.data.len()).sum::<usize>() >= 16 * 1024 * 1024
                {
                    return Ok(u32::MAX);
                }
                self.codec_buffer(s.input, None)?;
                s.writing = true;
            }
            ("flush", []) => {
                s.process
                    .as_mut()
                    .context("解碼程序不存在")?
                    .submit(3, &[], 0)?;
                s.queue.clear();
                s.pending_config.clear();
                s.reading = false;
                s.writing = false;
                s.eos = false;
                // 非同步 flush 會使已排程的回呼失效，直到下一次 start。
                s.generation = s.generation.wrapping_add(1);
                s.posted = false;
                s.suspended = s.callback != 0;
            }
            ("queueSecureInputBuffer", _) => {
                return self.exception(
                    "Ljava/lang/UnsupportedOperationException;",
                    "未支援受保護的媒體",
                );
            }
            ("queueInputBuffer", [0, off, size, _, _, flags]) if s.writing => {
                let packet = self.codec_bytes(s.input, Some((*off, *size)))?;
                let pts = api::pair(a, 3)?;
                s.writing = false;
                if flags & 2 != 0 {
                    ensure!(
                        s.pending_config.len() + packet.len() <= 1048576,
                        "解碼參數過大"
                    );
                    if index == 0 {
                        s.pending_config.extend(packet);
                    }
                    return Ok(0);
                }
                let decoder = s.process.as_mut().context("解碼程序不存在")?;
                if !packet.is_empty() {
                    let mut data = std::mem::take(&mut s.pending_config);
                    data.extend(packet);
                    self.codecs.packets[index] += 1;
                    let Ok(frames) = decoder.submit(1, &data, pts) else {
                        return self.exception(STATE, "媒體封包解碼失敗");
                    };
                    s.queue.extend(frames);
                }
                if flags & 4 != 0 {
                    s.queue.extend(decoder.submit(2, &[], 0)?);
                    s.queue.push_back(Frame {
                        tag: 0,
                        hardware: false,
                        a: 0,
                        b: 0,
                        pts,
                        data: vec![],
                    });
                    s.eos = true;
                }
            }
            ("dequeueOutputBuffer", [info, _, _]) => {
                if s.reading {
                    return Ok(u32::MAX);
                }
                let Some(f) = s.queue.front() else {
                    return Ok(u32::MAX);
                };
                if f.tag != 0 {
                    ensure!(f.tag == if video { 1 } else { 2 }, "解碼輸出類型錯誤");
                    if self.format_field(s.output, if video { "width" } else { "sample-rate" })?
                        != f.a
                        || self.format_field(
                            s.output,
                            if video { "height" } else { "channel-count" },
                        )? != f.b
                    {
                        s.output = self.decoder_out(s, f.a, f.b)?;
                        s.changed = true;
                    }
                    if std::mem::take(&mut s.changed) {
                        return Ok((-2i32) as u32);
                    }
                    self.codecs.decoded[usize::from(!video)] += 1;
                    if f.hardware && video {
                        self.codecs.hardware[index] += 1;
                    }
                }
                if !video {
                    self.codec_buffer(s.pcm, Some(&f.data))?;
                }
                self.codec_data(
                    &Member::new(codec::BUFFER, "set", "(IIJI)V"),
                    &[
                        *info,
                        0,
                        f.data.len() as u32,
                        f.pts as u32,
                        (f.pts >> 32) as u32,
                        if f.tag == 0 { 4 } else { 0 },
                    ],
                )?;
                s.reading = true;
            }
            ("releaseOutputBuffer", [0, _] | [0, _, _]) if s.reading => {
                let frame = s.queue.pop_front().context("無可用畫格")?;
                s.reading = false;
                if frame.tag == 1 && (a.len() == 3 || a[1] != 0) {
                    self.decoded_surface(s.surface, frame.a, frame.b, frame.data)?;
                    self.codecs.rendered += 1;
                    self.codecs.hardware_rendered += u64::from(frame.hardware);
                    self.codecs.first_pts.get_or_insert(frame.pts as i64);
                    self.codecs.last_pts = Some(frame.pts as i64);
                }
            }
            (
                "getInputBuffer" | "getOutputBuffer" | "releaseOutputBuffer" | "queueInputBuffer",
                _,
            ) => return self.exception(STATE, "未取得該緩衝區"),
            _ => bail!("未實作的解碼器操作"),
        }
        Ok(0)
    }
}
