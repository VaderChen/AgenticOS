use super::{BLOCK, Binaural, CHANNELS, Headroom, LFE, Profile, RATE, SPEAKERS, SurroundBlock};
use anyhow::{Context, Result, bail, ensure};
use std::io::{self, BufReader, BufWriter, Read, Write};

const HELP: &str = "用法  agenticos --audio-spatial speakers
      agenticos --audio-spatial elevation [current|高|稍高|標準|稍低|低]
      agenticos --audio-spatial filter [standard|large]
      agenticos --audio-spatial test <fl|fr|fc|lfe|bl|br|sl|sr> [standard|large]
      agenticos --audio-spatial play-test <喇叭> [standard|large]
      agenticos --audio-spatial play-system-test <喇叭> [noise|sweep|impulse]
      agenticos --audio-spatial sample <tone|voice|bass> [standard|large]
      agenticos --audio-spatial play-sample <tone|voice|bass> [standard|large]
      agenticos --audio-spatial play-system-sample <tone|voice|bass>
  filter 接收 48 kHz 交錯 f32le 7.1 PCM，輸出同取樣率的雙耳 PCM。
  test 將指定喇叭的雙耳測試音寫為 WAV。play-system 系列透過已啟用的 Linux HRTF 7.1 裝置播放。";
const TAIL_BLOCKS: usize = (RATE as usize / 10).div_ceil(BLOCK);

pub fn run(args: &[String]) -> Result<()> {
    match args {
        [] => println!("{HELP}"),
        [help] if help == "--help" => println!("{HELP}"),
        [command] if command == "speakers" => {
            let layout: Vec<_> = SPEAKERS
                .iter()
                .map(|(id, azimuth)| serde_json::json!({ "id": id, "azimuth": azimuth }))
                .collect();
            println!(
                "{}",
                serde_json::json!({ "rate": RATE, "speakers": layout })
            );
        }
        [command, rest @ ..] if command == "elevation" && rest.len() <= 1 => {
            println!("{}", elevation_setting(rest.first().map_or("current",String::as_str))?);
        }
        [option] if option == "--ui" => run_ui()?,
        [command, rest @ ..] if command == "filter" && rest.len() <= 1 => {
            let input = BufReader::new(io::stdin().lock());
            let output = BufWriter::new(io::stdout().lock());
            filter(input, output, profile(rest.first().map(String::as_str))?)?;
        }
        [command, speaker, rest @ ..]
            if matches!(command.as_str(), "test" | "play-test") && rest.len() <= 1 =>
        {
            let source = Source::test(speaker_index(speaker)?, "noise")?;
            let wav = source.stereo_wave(profile(rest.first().map(String::as_str))?)?;
            if command == "play-test" {
                play_test(&wav)?;
            } else {
                io::stdout().lock().write_all(&wav)?;
            }
        }
        [command, sample, rest @ ..]
            if matches!(command.as_str(), "sample" | "play-sample") && rest.len() <= 1 =>
        {
            let wav = Source::recording(sample)?
                .stereo_wave(profile(rest.first().map(String::as_str))?)?;
            if command == "play-sample" {
                play_test(&wav)?;
            } else {
                io::stdout().lock().write_all(&wav)?;
            }
        }
        [command, speaker, rest @ ..] if command == "play-system-test" && rest.len() <= 1 => {
            let signal = rest.first().map_or("noise", String::as_str);
            play_system(Source::test(speaker_index(speaker)?, signal)?)?;
        }
        [command, sample] if command == "play-system-sample" => {
            play_system(Source::recording(sample)?)?
        }
        _ => bail!("{HELP}"),
    }
    Ok(())
}

fn speaker_index(id: &str) -> Result<usize> {
    SPEAKERS
        .iter()
        .position(|(speaker, _)| *speaker == id)
        .context("找不到指定的 7.1 喇叭")
}

pub(crate) fn elevation_setting(value: &str) -> Result<serde_json::Value> {
    let degrees = if value == "current" {
        super::elevation()
    } else {
        let degrees = super::HEIGHT_LEVELS.iter()
            .find_map(|&(label, degrees)| (value == label).then_some(degrees))
            .or_else(|| value.parse::<i16>().ok())
            .filter(|degrees| super::ELEVATIONS.contains(degrees))
            .context("聲場高度請選擇高、稍高、標準、稍低或低")?;
        let path = super::elevation_path().context("無法取得音訊設定目錄")?;
        let parent = path.parent().context("無法取得音訊設定目錄")?;
        std::fs::create_dir_all(parent)?;
        let mut file = tempfile::NamedTempFile::new_in(parent)?;
        writeln!(file, "{degrees}")?;
        file.persist(path)?;
        degrees
    };
    let levels = super::HEIGHT_LEVELS;
    let label = levels.iter().find_map(|&(name, angle)| (angle == degrees).then_some(name))
        .context("無效的聲場高度")?;
    Ok(serde_json::json!({
        "elevation": degrees, "label": label, "levels": levels.map(|(name, _)| name),
        "available": levels.map(|(_, angle)| angle).into_iter().rev().collect::<Vec<_>>()
    }))
}

fn profile(value: Option<&str>) -> Result<Profile> {
    match value {
        None | Some("standard") => Ok(Profile::STANDARD.configured()),
        Some("large") => Ok(Profile::LARGE.configured()),
        _ => bail!("耳廓模型請指定 standard 或 large"),
    }
}

fn run_ui() -> Result<()> {
    let mut input = Vec::new();
    io::stdin().take(513).read_to_end(&mut input)?;
    ensure!(input.len() <= 512, "音訊要求過長");
    let request: serde_json::Value = serde_json::from_slice(&input)?;
    if request["op"] == "elevation" {
        let result = elevation_setting(request["degrees"].as_str().context("缺少聲場高度")?)?;
        serde_json::to_writer(io::stdout().lock(), &result)?;
        return Ok(());
    }
    if request["op"] == "head" {
        use base64::{Engine, engine::general_purpose::STANDARD};
        let packed = include_bytes!("../../../assets/audio/listener-head.mesh.z");
        let mut mesh = Vec::new();
        flate2::read::ZlibDecoder::new(packed.as_slice()).read_to_end(&mut mesh)?;
        serde_json::to_writer(
            io::stdout().lock(),
            &serde_json::json!({"mesh":STANDARD.encode(mesh)}),
        )?;
        return Ok(());
    }
    let speaker = speaker_index(request["speaker"].as_str().context("需要喇叭識別碼")?)?;
    let system = request["route"] == "system";
    let system_profile = system.then(system_profile).transpose()?;
    let output = &mut io::stdout().lock();
    if matches!(system_profile, Some("off" | "unsupported")) {
        serde_json::to_writer(
            output,
            &serde_json::json!({"system_profile": system_profile,"elevation":super::elevation()}),
        )?;
        return Ok(());
    }
    let selected = profile(system_profile.or_else(|| request["profile"].as_str()))?;
    let mut result = match request["op"].as_str() {
        Some("measure") => measure(selected, speaker),
        Some("play" | "audition" | "web-audition") => {
            let signal = request["signal"].as_str().unwrap_or("noise");
            let source = if let Some(sample) = signal.strip_prefix("sample-") {
                Source::recording(sample)?
            } else {
                Source::test(speaker, signal)?
            };
            if request["op"] != "play" {
                let web = request["op"] == "web-audition" || std::fs::read_to_string("/proc/asound/cards")
                    .is_ok_and(|cards| cards.contains("]: AppleAudio - "));
                let mut info = source.analysis(selected, web)?;
                info["elevation"] = serde_json::json!(selected.degrees());
                info["system_profile"] = serde_json::json!(system_profile);
                if web {
                    serde_json::to_writer(output, &info)?;
                    return Ok(());
                }
                #[cfg(target_os = "linux")]
                {
                    let pcm = if system { source.alsa_pcm()? } else { source.stereo_wave(selected)? };
                    // 先完成濾波才開始計時。桌面將第一行轉交給圖表，結束狀態另行回報。
                    writeln!(output, "AOS-AUDIO {}", info)?;
                    output.flush()?;
                    if system {
                        play_buffer(crate::device::audio_devices::alsa_player("agenticos_spatial_7_1", CHANNELS),
                                    &pcm, source.frames())?;
                    } else {
                        play_test(&pcm)?;
                    }
                }
                #[cfg(not(target_os = "linux"))]
                bail!("需要音訊輸出裝置");
            } else if system {
                play_system(source)?;
            } else {
                play_test(&source.stereo_wave(selected)?)?;
            }
            serde_json::json!({ "ok": true })
        }
        _ => bail!("未知的音訊操作"),
    };
    result["elevation"] = serde_json::json!(selected.degrees());
    if let Some(name) = system_profile {
        result["system_profile"] = serde_json::json!(name);
    }
    serde_json::to_writer(output, &result)?;
    Ok(())
}

#[cfg(target_os = "linux")]
fn system_profile() -> Result<&'static str> {
    crate::device::audio_devices::system_spatial_profile()
}

#[cfg(not(target_os = "linux"))]
fn system_profile() -> Result<&'static str> {
    Ok("unsupported")
}

fn measure(profile: Profile, channel: usize) -> serde_json::Value {
    let response = super::channel_response(profile, channel).expect("聲道已由喇叭清單驗證");
    let frequencies: Vec<_> = (0..96)
        .map(|i| 20. * 1000f64.powf(i as f64 / 95.))
        .collect();
    let curves = response.each_ref().map(|samples| {
        frequencies
            .iter()
            .map(|hz| {
                let step = -std::f64::consts::TAU * hz / RATE as f64;
                let (sin,cos) = step.sin_cos();
                let (mut x,mut y) = (0.,0.);
                for &v in samples.iter().rev() {
                    (x,y) = (v as f64+x*cos-y*sin, x*sin+y*cos);
                }
                (20. * x.hypot(y).max(0.00001).log10() * 100.).round() / 100.
            })
            .collect::<Vec<_>>()
    });
    let energies = response
        .each_ref()
        .map(|samples| samples.iter().map(|x| x * x).sum::<f32>());
    let delay = if channel == LFE {
        0
    } else {
        (-36i32..=36)
            .max_by(|a, b| {
                let correlation = |lag: i32| {
                    (0..144usize)
                        .map(|i| {
                            let delayed = (i as i32 + lag) as usize;
                            response[0][i] * response[1].get(delayed).copied().unwrap_or(0.)
                        })
                        .sum::<f32>()
                };
                correlation(*a).total_cmp(&correlation(*b))
            })
            .unwrap_or(0)
    };
    serde_json::json!({
        "frequency": frequencies, "left": curves[0], "right": curves[1],
        "azimuth": SPEAKERS[channel].1, "itdUs": (delay as f32 * 1_000_000. / RATE as f32).round(),
        "ildDb": (100. * (energies[0] as f64 / energies[1] as f64).log10()).round() / 10.
    })
}

fn filter(mut input: impl Read, mut output: impl Write, profile: Profile) -> Result<()> {
    let mut render = Binaural::new(profile);
    let mut limiter = Headroom::default();
    let mut source = [[0.; CHANNELS]; BLOCK];
    let mut stereo = [[0.; 2]; BLOCK];
    let mut raw = [0; BLOCK * CHANNELS * 4];
    let mut result = [0; BLOCK * 2 * 4];
    let mut write_block = |source: &super::SurroundBlock| -> io::Result<()> {
        render.process(source, &mut stereo);
        limiter.process(&mut stereo);
        for (bytes, sample) in result.chunks_exact_mut(4).zip(stereo.iter().flatten()) {
            bytes.copy_from_slice(&sample.to_le_bytes());
        }
        output.write_all(&result)
    };
    let mut active = false;
    loop {
        let mut filled = 0;
        while filled < raw.len() {
            match input.read(&mut raw[filled..]) {
                Ok(0) => break,
                Ok(n) => filled += n,
                Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                Err(e) => return Err(e.into()),
            }
        }
        if filled == 0 {
            break;
        }
        ensure!(
            filled % (CHANNELS * 4) == 0,
            "輸入包含不完整的 7.1 PCM 畫格"
        );
        raw[filled..].fill(0);
        for (sample, bytes) in source.iter_mut().flatten().zip(raw.chunks_exact(4)) {
            let value = f32::from_le_bytes(bytes.try_into().unwrap());
            *sample = if value.is_finite() {
                value.clamp(-8., 8.)
            } else {
                0.
            };
        }
        write_block(&source)?;
        active = true;
    }
    if active {
        source.fill([0.; CHANNELS]);
        for _ in 0..TAIL_BLOCKS {
            write_block(&source)?;
        }
    }
    output.flush()?;
    Ok(())
}

fn wave_header(frames: usize) -> Vec<u8> {
    let size = (frames * 4) as u32;
    let mut wav = Vec::with_capacity(44 + size as usize);
    wav.extend(b"RIFF");
    wav.extend((size + 36).to_le_bytes());
    wav.extend(b"WAVEfmt \x10\x00\x00\x00\x01\x00\x02\x00");
    wav.extend(RATE.to_le_bytes());
    wav.extend((RATE * 4).to_le_bytes());
    wav.extend(b"\x04\x00\x10\x00data");
    wav.extend(size.to_le_bytes());
    wav
}

fn append_pcm(wav: &mut Vec<u8>, output: &super::StereoBlock) {
    for &sample in output.iter().flatten() {
        wav.extend(((sample * i16::MAX as f32).round() as i16).to_le_bytes());
    }
}

fn active_frames(signal: &str) -> usize {
    if signal == "noise" { RATE as usize * 5 } else { RATE as usize * 3 / 4 }
}

fn test_block_count(signal: &str) -> usize {
    active_frames(signal).div_ceil(BLOCK) + TAIL_BLOCKS
}

enum Source<'a> {
    Speaker {
        channel: usize,
        signal: &'a str,
    },
    Recording {
        compressed: &'static [u8],
        blocks: usize,
    },
}

impl<'a> Source<'a> {
    fn test(channel: usize, signal: &'a str) -> Result<Self> {
        ensure!(
            matches!(signal, "noise" | "sweep" | "impulse"),
            "未知的測試訊號"
        );
        Ok(Self::Speaker { channel, signal })
    }

    fn recording(kind: &str) -> Result<Self> {
        let (compressed, seconds): (&[u8], usize) = match kind {
            "tone" => (
                include_bytes!("../../../assets/audio/speaker-eject-tone.pcm.z"),
                16,
            ),
            "voice" => (
                include_bytes!("../../../assets/audio/speaker-eject-voice.pcm.z"),
                24,
            ),
            "bass" => (
                include_bytes!("../../../assets/audio/speaker-eject-bass.pcm.z"),
                8,
            ),
            _ => bail!("找不到這個多聲道樣品"),
        };
        Ok(Self::Recording {
            compressed,
            blocks: seconds * RATE as usize / BLOCK,
        })
    }

    fn frames(&self) -> usize {
        BLOCK
            * match self {
                Self::Speaker { signal, .. } => test_block_count(signal),
                Self::Recording { blocks, .. } => blocks + TAIL_BLOCKS,
            }
    }

    fn write_blocks(&self, mut write: impl FnMut(&SurroundBlock)) -> Result<()> {
        match *self {
            Self::Speaker { channel, signal } => test_blocks(channel, signal, write),
            Self::Recording { compressed, blocks } => {
                let mut decoder = flate2::read::ZlibDecoder::new(compressed);
                let mut raw = [0; BLOCK * CHANNELS * 2];
                let mut input = [[0.; CHANNELS]; BLOCK];
                for _ in 0..blocks {
                    decoder.read_exact(&mut raw)?;
                    for (sample, bytes) in input.iter_mut().flatten().zip(raw.chunks_exact(2)) {
                        *sample = f32::from(i16::from_le_bytes([bytes[0], bytes[1]])) / 32768.;
                    }
                    write(&input);
                }
                ensure!(decoder.read(&mut [0; 1])? == 0, "多聲道樣品長度不符");
                input.fill([0.; CHANNELS]);
                for _ in 0..TAIL_BLOCKS {
                    write(&input);
                }
            }
        }
        Ok(())
    }

    fn analysis(&self, profile: Profile, web: bool) -> Result<serde_json::Value> {
        use base64::{Engine, engine::general_purpose::STANDARD};
        let mut report = serde_json::json!({"rate":RATE,"frames":self.frames()});
        if matches!(self,Self::Recording{..}) {
            report["responses"] = (0..CHANNELS).map(|i| measure(profile,i)).collect();
        }
        if web {
            let mut filters=Vec::new();
            let mut sizes=Vec::new();
            for i in 0..CHANNELS {
                let pair=super::channel_response(profile,i).context("缺少雙耳響應")?;
                sizes.push(pair[0].len());
                for sample in pair.iter().flatten() { filters.extend(sample.to_le_bytes()); }
            }
            report["filters"]=serde_json::json!(STANDARD.encode(filters));
            report["sizes"]=serde_json::json!(sizes);
            match self {
                Self::Recording{compressed,..} => report["deflate"]=serde_json::json!(STANDARD.encode(compressed)),
                Self::Speaker{channel,..} => {
                    let mut mono=Vec::with_capacity(self.frames()*2);
                    self.write_blocks(|block| for frame in block {
                        mono.extend(((frame[*channel]*32768.).round() as i16).to_le_bytes());
                    })?;
                    report["mono"]=serde_json::json!(STANDARD.encode(mono));
                    report["channel"]=serde_json::json!(channel);
                }
            }
        } else {
            // 每 50 毫秒保留八個輸入聲道各自的峰值，短脈衝也能顯示。
            let mut peaks=vec![[0u16;CHANNELS];self.frames().div_ceil(RATE as usize/20)];
            let mut n=0;
            self.write_blocks(|block| for frame in block {
                let row=&mut peaks[n/(RATE as usize/20)];
                for (peak,v) in row.iter_mut().zip(frame) { *peak=(*peak).max((v.abs()*32768.) as u16); }
                n+=1;
            })?;
            report["peaks"]=serde_json::json!(peaks);
        }
        Ok(report)
    }

    fn stereo_wave(&self, profile: Profile) -> Result<Vec<u8>> {
        let mut wav = wave_header(self.frames());
        let mut render = Binaural::new(profile);
        let mut limiter = Headroom::default();
        let mut output = [[0.; 2]; BLOCK];
        self.write_blocks(|input| {
            render.process(input, &mut output);
            limiter.process(&mut output);
            append_pcm(&mut wav, &output);
        })?;
        Ok(wav)
    }

    #[cfg(target_os = "linux")]
    fn alsa_pcm(&self) -> Result<Vec<u8>> {
        // DSP 使用 FL FR FC LFE BL BR SL SR，ALSA 將後置排在中置及 LFE 之前。
        const ORDER: [usize; CHANNELS] = [0, 1, 4, 5, 2, 3, 6, 7];
        let mut pcm = Vec::with_capacity(self.frames() * CHANNELS * 2);
        self.write_blocks(|block| {
            for frame in block {
                for index in ORDER {
                    pcm.extend(((frame[index] * 32768.).round() as i16).to_le_bytes());
                }
            }
        })?;
        Ok(pcm)
    }
}

fn test_blocks(speaker: usize, kind: &str, mut write: impl FnMut(&SurroundBlock)) {
    let active = active_frames(kind);
    const FADE: usize = RATE as usize / 32;
    let mut noise = 0x992f_7d91u32;
    let mut upper = 0.;
    let mut lower = 0.;
    for first in (0..test_block_count(kind) * BLOCK).step_by(BLOCK) {
        let input = std::array::from_fn(|offset| {
            let mut frame = [0.; CHANNELS];
            let n = first + offset;
            if n < active {
                let fade = n.min(active - 1 - n).min(FADE) as f32 / FADE as f32;
                if kind == "impulse" {
                    if n % (RATE as usize / 4) == RATE as usize / 20 {
                        frame[speaker] = 0.32;
                    }
                    return frame;
                }
                let signal = if kind == "sweep" {
                    let length = active as f32 / RATE as f32;
                    let time = n as f32 / RATE as f32;
                    let ratio = if speaker == LFE { 5f32 } else { 1000f32 };
                    let phase =
                        std::f32::consts::TAU * 20. * length * (ratio.powf(time / length) - 1.)
                            / ratio.ln();
                    0.25 * phase.sin()
                } else if speaker == LFE {
                    0.55 * (std::f32::consts::TAU * 65. * n as f32 / RATE as f32).sin()
                } else {
                    noise ^= noise << 13;
                    noise ^= noise >> 17;
                    noise ^= noise << 5;
                    let white = noise as i32 as f32 / i32::MAX as f32;
                    upper += 0.43 * (white - upper);
                    lower += 0.035 * (upper - lower);
                    0.72 * (upper - lower)
                };
                frame[speaker] = signal * fade * fade;
            }
            frame
        });
        write(&input);
    }
}

#[cfg(target_os = "linux")]
fn play_system(source: Source<'_>) -> Result<()> {
    ensure!(
        system_profile()? != "off",
        "請先在音訊裝置開啟系統 HRTF 7.1"
    );
    let player = crate::device::audio_devices::alsa_player("agenticos_spatial_7_1", CHANNELS);
    play_buffer(player, &source.alsa_pcm()?, source.frames())
}

#[cfg(not(target_os = "linux"))]
fn play_system(_: Source<'_>) -> Result<()> {
    bail!("系統 HRTF 7.1 播放需要 AgenticOS Linux")
}

#[cfg(target_os = "linux")]
fn play_test(wav: &[u8]) -> Result<()> {
    if !std::path::Path::new("/opt/agenticos/voice/play").is_file() {
        return play_buffer(crate::device::audio_devices::alsa_player("default", 2), &wav[44..], (wav.len() - 44) / 4);
    }
    let mut player = std::process::Command::new("/opt/agenticos/voice/play");
    crate::device::audio_devices::configure_voice(&mut player, crate::device::audio_devices::Direction::Output);
    play_buffer(player, wav, (wav.len() - 44) / 4)
}

#[cfg(target_os = "linux")]
fn play_buffer(mut player: std::process::Command, bytes: &[u8], frames: usize) -> Result<()> {
    use std::time::{Duration, Instant};
    crate::process::stop_with_parent(&mut player);
    let (status, _) = crate::process::bounded_output(
        &mut player,
        bytes,
        None,
        1024,
        Some(Instant::now() + Duration::from_secs(6 + (frames / RATE as usize) as u64)),
    )?;
    ensure!(status.success(), "無法播放喇叭測試音");
    Ok(())
}

#[cfg(not(target_os = "linux"))]
fn play_test(_: &[u8]) -> Result<()> {
    bail!("此平台請使用 test 輸出 WAV")
}

#[test]
fn positioning_noise_has_five_seconds_of_signal_before_tail() -> Result<()> {
    for channel in [0, LFE] {
        let source = Source::test(channel, "noise")?;
        let mut frames = Vec::new();
        source.write_blocks(|block| frames.extend(block.iter().map(|f| f[channel])))?;
        assert_eq!(frames.len(), source.frames());
        let end = 5 * RATE as usize;
        assert!(frames[..end].chunks(RATE as usize / 10).all(|chunk| {
            chunk.iter().any(|x| x.abs() > 0.001)
        }));
        assert!(frames[end..].iter().all(|x| *x == 0.0));
    }
    assert_eq!(active_frames("sweep"), RATE as usize * 3 / 4);
    assert_eq!(active_frames("impulse"), RATE as usize * 3 / 4);
    Ok(())
}
