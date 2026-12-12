use anyhow::{Context, Result, bail, ensure};
use rustix::fs::{FlockOperation, Mode, OFlags, flock};
use serde::Serialize;
use std::{
    collections::BTreeMap,
    fs::{self, File, OpenOptions},
    io::{self, Read, Write},
    os::unix::fs::{MetadataExt, OpenOptionsExt, PermissionsExt},
    path::Path,
};

const SOUND: &str = "/proc/asound";
const SOUND_CLASS: &str = "/sys/class/sound";
const PREFS: &str = "/etc/agenticos/audio-devices";
mod pcm;
mod spatial;

pub(crate) fn system_spatial_enabled() -> bool {
    system_spatial_profile().is_ok_and(|mode| mode != "off")
}

pub(crate) fn system_spatial_profile() -> Result<&'static str> {
    spatial::setting()
}

pub(crate) fn alsa_player(pcm: &str, channels: usize) -> std::process::Command {
    let mut player = std::process::Command::new("/usr/bin/aplay");
    player
        .args([
            "-q", "-D", pcm, "-t", "raw", "-f", "S16_LE", "-r", "48000", "-c",
        ])
        .arg(channels.to_string());
    player
}
const LIMIT: usize = 192;
const USAGE: &str = "用法 agenticos-monitor audio-devices [--json]\n      agenticos-monitor audio-devices set <output|input> <auto|聲卡ID:裝置號碼>\n      agenticos-monitor audio-devices set spatial <off|standard|large>";

fn read_preference(path: &Path, limit: usize) -> Result<Option<String>> {
    let file = match OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(path)
    {
        Ok(file) => file,
        Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(None),
        Err(error) => return Err(error.into()),
    };
    let meta = file.metadata()?;
    ensure!(
        meta.is_file() && meta.uid() == 0 && meta.mode() & 0o022 == 0,
        "音訊設定權限無效"
    );
    let mut contents = String::new();
    file.take((limit + 1) as u64)
        .read_to_string(&mut contents)?;
    ensure!(contents.len() <= limit, "音訊設定過大");
    Ok(Some(contents))
}

fn system_preference_dir(path: &Path) -> Result<&Path> {
    ensure!(
        rustix::process::geteuid().is_root(),
        "修改系統音訊設定需要管理員權限"
    );
    let dir = path.parent().context("缺少系統音訊設定目錄")?;
    fs::create_dir_all(dir)?;
    Ok(dir)
}

fn write_preference(path: &Path, dir: &Path, value: &str) -> Result<()> {
    let mut file = tempfile::NamedTempFile::new_in(dir)?;
    file.write_all(value.as_bytes())?;
    file.as_file()
        .set_permissions(fs::Permissions::from_mode(0o644))?;
    file.as_file().sync_all()?;
    file.persist(path)?;
    File::open(dir)?.sync_all()?;
    Ok(())
}

fn lock_settings(dir: &Path) -> Result<std::os::fd::OwnedFd> {
    let lock = rustix::fs::open(
        dir.join(".audio-devices.lock"),
        OFlags::CREATE | OFlags::RDWR | OFlags::NONBLOCK | OFlags::NOFOLLOW | OFlags::CLOEXEC,
        Mode::RUSR | Mode::WUSR,
    )?;
    let meta = rustix::fs::fstat(&lock)?;
    ensure!(
        rustix::fs::FileType::from_raw_mode(meta.st_mode) == rustix::fs::FileType::RegularFile
            && meta.st_uid == 0
            && meta.st_mode & 0o077 == 0,
        "音訊設定鎖定檔權限無效"
    );
    flock(&lock, FlockOperation::NonBlockingLockExclusive).context("正在更新音訊設定，請重試")?;
    Ok(lock)
}

#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Serialize)]
#[serde(rename_all = "lowercase")]
pub(crate) enum Direction {
    Output,
    Input,
}

impl Direction {
    fn name(self) -> &'static str {
        match self {
            Self::Output => "output",
            Self::Input => "input",
        }
    }

    fn suffix(self) -> char {
        match self {
            Self::Output => 'p',
            Self::Input => 'c',
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
struct Choice {
    card: String,
    device: u16,
}

fn valid_card(id: &str) -> bool {
    !id.is_empty()
        && id.len() <= 15
        && id
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || matches!(byte, b'_' | b'-'))
}

impl Choice {
    fn parse(text: &str) -> Result<Self> {
        let (card, device) = text.split_once(':').context("請使用聲卡 ID 與裝置號碼")?;
        ensure!(valid_card(card), "聲卡 ID 無效");
        let number = device.parse::<u16>().context("音訊裝置號碼無效")?;
        ensure!(device == number.to_string(), "請使用標準的十進位裝置號碼");
        Ok(Self {
            card: card.into(),
            device: number,
        })
    }

    fn id(&self) -> String {
        format!("{}:{}", self.card, self.device)
    }

    fn pcm(&self, direction: Direction) -> Option<String> {
        let link = fs::read_link(Path::new(SOUND).join(&self.card)).ok()?;
        let index = link.to_str()?.strip_prefix("card")?.parse::<u16>().ok()?;
        let node = format!("pcmC{index}D{}{}", self.device, direction.suffix());
        if !Path::new(SOUND_CLASS).join(node).is_dir() {
            return None;
        }
        // P10 的內建裝置沿用聲道路由與只在錄音時啟用的收音路由。
        if self.device == 0 && Path::new("/run/agenticos-audio-route").exists() && index == 0 {
            return Some(
                match direction {
                    Direction::Output => "speaker",
                    Direction::Input => "mic",
                }
                .into(),
            );
        }
        Some(format!(
            "agenticos_device:CARD={},DEV={}",
            self.card, self.device
        ))
    }
}

#[derive(Default)]
struct Settings {
    output: Option<Choice>,
    input: Option<Choice>,
}

impl Settings {
    fn get(&self, direction: Direction) -> &Option<Choice> {
        match direction {
            Direction::Output => &self.output,
            Direction::Input => &self.input,
        }
    }

    fn load(path: &Path) -> Result<Self> {
        let Some(contents) = read_preference(path, LIMIT)? else {
            return Ok(Self::default());
        };
        let mut lines = contents.lines();
        let option = |line: Option<&str>, prefix: &str| -> Result<Option<Choice>> {
            let value = line
                .and_then(|line| line.strip_prefix(prefix))
                .context("音訊設定無效")?;
            (value != "auto").then(|| Choice::parse(value)).transpose()
        };
        let output = option(lines.next(), "output ")?;
        let input = option(lines.next(), "input ")?;
        ensure!(lines.next().is_none(), "音訊設定無效");
        Ok(Self { output, input })
    }

    fn save(&self, path: &Path, dir: &Path) -> Result<()> {
        let id = |value: &Option<Choice>| value.as_ref().map_or("auto".to_owned(), Choice::id);
        let value = format!("output {}\ninput {}\n", id(&self.output), id(&self.input));
        write_preference(path, dir, &value)
    }

    fn set(path: &Path, direction: Direction, choice: Option<Choice>) -> Result<Self> {
        let dir = system_preference_dir(path)?;
        let _lock = lock_settings(dir)?;
        let mut settings = Self::load(path)?;
        match direction {
            Direction::Output => settings.output = choice,
            Direction::Input => settings.input = choice,
        }
        settings.save(path, dir)?;
        Ok(settings)
    }
}

pub(crate) fn configure_voice(command: &mut std::process::Command, direction: Direction) {
    let variable = match direction {
        Direction::Output => "AGENTICOS_ALSA_OUTPUT",
        Direction::Input => "AGENTICOS_ALSA_INPUT",
    };
    if std::env::var_os(variable).is_some() {
        return;
    }
    if let Ok(settings) = Settings::load(Path::new(PREFS))
        && let Some(choice) = settings.get(direction)
        && let Some(device) = choice.pcm(direction)
    {
        command.env(variable, device);
        return;
    }
    // 沒有第 0 張聲卡時，內建 ALSA 播放器仍可使用現有裝置。音訊伺服器維持優先。
    let default_node = format!("pcmC0D0{}", direction.suffix());
    if !Path::new("/run/agenticos-audio-route").exists()
        && !Path::new(SOUND_CLASS).join(default_node).exists()
        && let Ok(devices) = list()
        && let Some(endpoint) = devices.iter().find(|device| device.direction == direction)
        && let Ok(choice) = Choice::parse(&endpoint.id)
        && let Some(device) = choice.pcm(direction)
    {
        command.env("AGENTICOS_ALSA_FALLBACK", device);
    }
}

#[derive(Serialize)]
struct Endpoint {
    id: String,
    name: String,
    direction: Direction,
    card_index: u16,
    device: u16,
    pcm: Option<pcm::Activity>,
}

fn small_text(path: &Path, limit: u64) -> Option<String> {
    let mut bytes = Vec::new();
    File::open(path)
        .ok()?
        .take(limit)
        .read_to_end(&mut bytes)
        .ok()?;
    Some(String::from_utf8_lossy(&bytes).into_owned())
}

fn pcm_name(name: &str) -> String {
    let end = crate::agent::utf8_prefix_len(name, 120);
    name[..end]
        .chars()
        .map(|ch| {
            if ch.is_control() || matches!(ch, '\u{202a}'..='\u{202e}' | '\u{2066}'..='\u{2069}') {
                ' '
            } else {
                ch
            }
        })
        .collect()
}

fn pcm_indices(name: &str, separator: char) -> Option<(u16, u16)> {
    let (card, device) = name.split_once(separator)?;
    Some((card.parse().ok()?, device.parse().ok()?))
}

fn list() -> Result<Vec<Endpoint>> {
    let mut endpoints = Vec::new();
    let class = Path::new(SOUND_CLASS);
    let nodes = match fs::read_dir(class) {
        Ok(nodes) => nodes,
        Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(endpoints),
        Err(error) => return Err(error.into()),
    };
    // 只依賴基礎 PCM 資訊，發行版核心可以關閉詳細 procfs 條目。
    let pcm = small_text(&Path::new(SOUND).join("pcm"), 256 * 1024).unwrap_or_default();
    let names: BTreeMap<_, _> = pcm
        .lines()
        .filter_map(|line| {
            let mut fields = line.split(':');
            let address = pcm_indices(fields.next()?.trim(), '-')?;
            let name = fields.next()?.trim();
            (!name.is_empty()).then_some((address, name))
        })
        .collect();
    let mut ids = BTreeMap::new();
    for node in nodes.flatten() {
        let filename = node.file_name();
        let Some(token) = filename.to_str().and_then(|name| name.strip_prefix("pcmC")) else {
            continue;
        };
        let direction = match token.as_bytes().last() {
            Some(b'p') => Direction::Output,
            Some(b'c') => Direction::Input,
            _ => continue,
        };
        let Some((card, device)) = pcm_indices(&token[..token.len() - 1], 'D') else {
            continue;
        };
        let id = ids.entry(card).or_insert_with(|| {
            small_text(&class.join(format!("card{card}/id")), 64)
                .or_else(|| small_text(&Path::new(SOUND).join(format!("card{card}/id")), 64))
                .map(|id| id.trim().to_owned())
                .filter(|id| valid_card(id))
        });
        let Some(id) = id.as_deref() else {
            continue;
        };
        endpoints.push(Endpoint {
            id: format!("{id}:{device}"),
            name: pcm_name(names.get(&(card, device)).copied().unwrap_or(id)),
            direction,
            card_index: card,
            device,
            pcm: None,
        });
    }
    endpoints.sort_unstable_by_key(|item| (item.direction, item.card_index, item.device));
    Ok(endpoints)
}

#[derive(Serialize)]
struct Selection {
    mode: &'static str,
    preferred: Option<String>,
    connected: bool,
}

fn selection(settings: &Settings, endpoints: &[Endpoint], direction: Direction) -> Selection {
    let preferred = settings.get(direction).as_ref().map(Choice::id);
    let connected = preferred.as_ref().is_some_and(|id| {
        endpoints
            .iter()
            .any(|device| &device.id == id && device.direction == direction)
    });
    Selection {
        mode: match (&preferred, connected) {
            (None, _) => "automatic",
            (Some(_), true) => "preferred",
            (Some(_), false) => "fallback",
        },
        preferred,
        connected,
    }
}

pub fn command(args: &[String]) -> Result<()> {
    if args == ["--help"] {
        println!("{USAGE}");
        return Ok(());
    }
    let (options, format) = match args.split_last() {
        Some((last, tail)) if last == "--json" || last == "--ui" => (tail, last.as_str()),
        _ => (args, ""),
    };
    let path = Path::new(PREFS);
    if options == ["migrate-spatial"] {
        let _lock = lock_settings(system_preference_dir(path)?)?;
        return spatial::migrate();
    }
    let mut endpoints = list()?;
    let settings = match options {
        [] => Settings::load(path)?,
        [set, kind, mode] if set == "set" && kind == "spatial" => {
            let _lock = lock_settings(system_preference_dir(path)?)?;
            let current = Settings::load(path)?;
            spatial::apply(mode)?;
            current
        }
        [set, direction, choice] if set == "set" => {
            let direction = match direction.as_str() {
                "output" => Direction::Output,
                "input" => Direction::Input,
                _ => bail!(USAGE),
            };
            let choice = (choice != "auto")
                .then(|| Choice::parse(choice))
                .transpose()?;
            if let Some(choice) = &choice {
                let id = choice.id();
                ensure!(
                    endpoints
                        .iter()
                        .any(|item| item.direction == direction && item.id == id),
                    "找不到所選方向的音訊裝置"
                );
            }
            Settings::set(path, direction, choice)?
        }
        _ => bail!(USAGE),
    };
    if format != "--ui" {
        pcm::sample(&mut endpoints);
    }
    let output = selection(&settings, &endpoints, Direction::Output);
    let input = selection(&settings, &endpoints, Direction::Input);
    let spatial = spatial::setting()?;
    let virtual_output = (spatial != "off").then(|| {
        serde_json::json!({
            "id": "agenticos_spatial_7_1", "name": "AgenticOS HRTF 7.1",
            "default": true, "channels": 8, "sample_rate": 48000,
        })
    });
    let mut out = io::BufWriter::new(io::stdout().lock());
    if format == "--json" {
        serde_json::to_writer(
            &mut out,
            &serde_json::json!({
                "output": output, "input": input, "devices": endpoints, "spatial": spatial,
                "virtual_output": virtual_output,
            }),
        )?;
        writeln!(out)?;
    } else if format == "--ui" {
        writeln!(
            out,
            "v2\t{}\t{}\t{spatial}",
            output.preferred.as_deref().unwrap_or("auto"),
            input.preferred.as_deref().unwrap_or("auto")
        )?;
        for endpoint in &endpoints {
            writeln!(
                out,
                "{}\t{}\t{}",
                endpoint.direction.name(),
                endpoint.id,
                endpoint.name
            )?;
        }
    } else {
        let label = match spatial {
            "standard" => "標準耳廓",
            "large" => "大耳廓",
            _ => "關閉",
        };
        writeln!(out, "耳機空間音訊\t{label}")?;
        if spatial != "off" {
            writeln!(out, "預設虛擬輸出\tAgenticOS HRTF 7.1（8 聲道，48000 Hz）")?;
        }
        for (direction, selected) in [("輸出", &output), ("輸入", &input)] {
            match &selected.preferred {
                Some(id) if !selected.connected => {
                    writeln!(out, "{direction}\t{id}（已斷開，使用自動選擇）")?
                }
                Some(id) => writeln!(out, "{direction}\t{id}")?,
                None => writeln!(out, "{direction}\t自動選擇")?,
            }
        }
        for endpoint in &endpoints {
            let direction = if endpoint.direction == Direction::Output {
                "輸出"
            } else {
                "輸入"
            };
            write!(out, "{direction}\t{}\t{}", endpoint.id, endpoint.name)?;
            match endpoint.pcm.as_ref().and_then(|v| v.open_substreams) {
                Some(0) => writeln!(out, "\t閒置")?,
                Some(n) => writeln!(out, "\t已開啟 {n} 個硬體串流")?,
                None => writeln!(out, "\t無法取得硬體狀態")?,
            }
            if let Some(streams) = endpoint.pcm.as_ref().and_then(|v| v.streams.as_ref()) {
                for stream in streams {
                    write!(out, "  {}", stream.state)?;
                    if let Some(n) = stream.channels {
                        write!(out, " · {n} 聲道")?;
                    }
                    if let Some(rate) = stream.sample_rate {
                        write!(out, " · {rate} Hz")?;
                    }
                    if let Some(format) = &stream.format {
                        write!(out, " · {format}")?;
                    }
                    writeln!(out)?;
                }
            }
        }
    }
    out.flush()?;
    Ok(())
}
