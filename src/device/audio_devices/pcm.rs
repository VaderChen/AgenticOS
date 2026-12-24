//! 只讀取 ALSA 控制節點和核心統計，不開啟播放或錄音串流。
use super::{Direction, Endpoint, SOUND, small_text};
use serde::Serialize;
use std::{
    fs,
    os::unix::{fs::OpenOptionsExt, io::AsRawFd},
    path::Path,
};

#[derive(Serialize)]
pub(super) struct Activity {
    pub open_substreams: Option<u32>,
    pub streams: Option<Vec<Stream>>,
}

#[derive(Serialize)]
pub(super) struct Stream {
    subdevice: u32,
    pub state: String,
    pub channels: Option<u32>,
    pub sample_rate: Option<u32>,
    pub format: Option<String>,
}

// Linux UAPI sound/asound.h 的 snd_pcm_info。只需讀取開啟數量。
#[repr(C)]
struct PcmInfo {
    device: u32,
    subdevice: u32,
    stream: i32,
    card: i32,
    names: [u8; 64 + 80 + 32],
    class: i32,
    subclass: i32,
    count: u32,
    available: u32,
    reserved: [u8; 16 + 64],
}
const _: () = assert!(size_of::<PcmInfo>() == 288 && std::mem::offset_of!(PcmInfo, count) == 200);

// Linux UAPI snd_ctl_card_info。熱插拔可能讓不同聲卡沿用同一個索引。
#[repr(C)]
struct CardInfo {
    card: i32,
    pad: i32,
    id: [u8; 16],
    rest: [u8; 352],
}
const _: () = assert!(size_of::<CardInfo>() == 376);

impl CardInfo {
    fn matches(&self, index: u16, id: &str) -> bool {
        self.card == i32::from(index) && self.id.split(|&b| b == 0).next() == Some(id.as_bytes())
    }
}

enum Control {
    Ready(fs::File),
    Unavailable,
    Changed,
}

fn control(index: u16, id: &str) -> Control {
    let Ok(file) = fs::OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NONBLOCK | libc::O_NOFOLLOW)
        .open(format!("/dev/snd/controlC{index}"))
    else {
        return Control::Unavailable;
    };
    let mut info = CardInfo {
        card: -1,
        pad: 0,
        id: [0; 16],
        rest: [0; 352],
    };
    let request = libc::_IOR::<CardInfo>(b'U' as _, 1);
    // SAFETY: 核心只寫入符合 SNDRV_CTL_IOCTL_CARD_INFO 的固定大小緩衝區。
    if unsafe { libc::ioctl(file.as_raw_fd(), request, &mut info) } != 0 {
        Control::Unavailable
    } else if info.matches(index, id) {
        Control::Ready(file)
    } else {
        Control::Changed
    }
}

fn opened(file: &fs::File, endpoint: &Endpoint) -> Option<u32> {
    let mut info = PcmInfo {
        device: endpoint.device.into(),
        subdevice: 0,
        stream: i32::from(endpoint.direction == Direction::Input),
        card: 0,
        names: [0; 176],
        class: 0,
        subclass: 0,
        count: 0,
        available: 0,
        reserved: [0; 80],
    };
    let request = libc::_IOWR::<PcmInfo>(b'U' as _, 0x31);
    // SAFETY: 呼叫期間 info 為可寫、已初始化且符合 SNDRV_CTL_IOCTL_PCM_INFO 的結構。
    if unsafe { libc::ioctl(file.as_raw_fd(), request, &mut info) } != 0
        || info.card != i32::from(endpoint.card_index)
        || info.count == 0
    {
        return None;
    }
    info.count.checked_sub(info.available)
}

fn field<'a>(text: &'a str, key: &str) -> Option<&'a str> {
    text.lines().find_map(|line| {
        let (name, value) = line.split_once(':')?;
        (name == key).then_some(value.trim())
    })
}

fn details(path: &Path) -> Option<Vec<Stream>> {
    let mut result = Vec::new();
    let mut seen = false;
    for entry in fs::read_dir(path).ok()? {
        let entry = entry.ok()?;
        let Some(subdevice) = entry
            .file_name()
            .to_str()?
            .strip_prefix("sub")
            .and_then(|v| v.parse::<u32>().ok())
        else {
            continue;
        };
        seen = true;
        let status = small_text(&entry.path().join("status"), 4096)?;
        if status.trim() == "closed" {
            continue;
        }
        let state = field(&status, "state")?;
        if state.is_empty() || !state.bytes().all(|b| b.is_ascii_uppercase() || b == b'_') {
            return None;
        }
        let params = small_text(&entry.path().join("hw_params"), 4096).unwrap_or_default();
        let number = |key| {
            field(&params, key)?
                .split_whitespace()
                .next()?
                .parse::<u32>()
                .ok()
                .filter(|v| *v > 0)
        };
        result.push(Stream {
            subdevice,
            state: state.into(),
            channels: number("channels"),
            sample_rate: number("rate"),
            format: field(&params, "format")
                .filter(|s| !s.is_empty())
                .map(str::to_owned),
        });
    }
    result.sort_unstable_by_key(|s| s.subdevice);
    seen.then_some(result)
}

fn activity(endpoint: &Endpoint, id: &str, card: &Control, root: &Path) -> Activity {
    let unknown = Activity {
        open_substreams: None,
        streams: None,
    };
    let open = match card {
        Control::Changed => return unknown,
        Control::Ready(file) => opened(file, endpoint),
        Control::Unavailable => None,
    };
    let dir = root.join(format!("card{}", endpoint.card_index));
    let path = dir.join(format!(
        "pcm{}{}",
        endpoint.device,
        endpoint.direction.suffix()
    ));
    let streams = details(&path);
    // 控制節點綁定已開啟的聲卡，procfs 路徑卻可能已指向替換的裝置。
    if streams.is_some() && small_text(&dir.join("id"), 64).as_deref().map(str::trim) != Some(id) {
        return unknown;
    }
    let streams = streams.filter(|s| open.is_none_or(|n| n as usize == s.len()));
    Activity {
        open_substreams: open.or_else(|| streams.as_ref().map(|s| s.len() as u32)),
        streams,
    }
}

pub(super) fn sample(endpoints: &mut [Endpoint]) {
    // 只在本輪查詢共用控制節點，完成後即釋放。
    let mut cards = std::collections::BTreeMap::new();
    for endpoint in endpoints {
        let Some((id, _)) = endpoint.id.split_once(':') else {
            continue;
        };
        let index = endpoint.card_index;
        let card = cards
            .entry((index, id))
            .or_insert_with(|| control(index, id));
        endpoint.pcm = Some(activity(endpoint, id, card, Path::new(SOUND)));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reused_index_cannot_report_another_cards_streams() -> std::io::Result<()> {
        let mut info = CardInfo {
            card: 1,
            pad: 0,
            id: [0; 16],
            rest: [0; 352],
        };
        info.id[..5].copy_from_slice(b"Audio");
        assert!(info.matches(1, "Audio"));
        assert!(!info.matches(1, "Aud"));
        assert!(!info.matches(0, "Audio"));
        let root = tempfile::tempdir()?;
        let dir = root.path().join("card1");
        fs::create_dir_all(dir.join("pcm0p/sub0"))?;
        fs::write(dir.join("pcm0p/sub0/status"), "state: RUNNING\n")?;
        let endpoint = Endpoint {
            id: "Audio:0".into(),
            name: String::new(),
            direction: Direction::Output,
            card_index: 1,
            device: 0,
            pcm: None,
        };
        let read = |card| activity(&endpoint, "Audio", card, root.path());
        fs::write(dir.join("id"), "Audio\n")?;
        assert_eq!(read(&Control::Unavailable).open_substreams, Some(1));
        assert!(read(&Control::Changed).streams.is_none());
        fs::write(dir.join("id"), "Audio_1\n")?;
        let result = read(&Control::Unavailable);
        assert!(result.streams.is_none() && result.open_substreams.is_none());
        Ok(())
    }

    #[test]
    fn report_unknown_closed_and_open_streams_separately() -> std::io::Result<()> {
        let dir = tempfile::tempdir()?;
        let root = dir.path();
        assert!(details(root).is_none());
        let sub = root.join("sub0");
        fs::create_dir(&sub)?;
        assert!(details(root).is_none());
        fs::write(sub.join("status"), "closed\n")?;
        assert!(details(root).unwrap().is_empty());
        let second = root.join("sub2");
        fs::create_dir(&second)?;
        fs::write(second.join("status"), "state: RUNNING\nowner_pid: 501\n")?;
        fs::write(
            second.join("hw_params"),
            "format: S24_LE\nchannels: 6\nrate: 48000 (48000/1)\n",
        )?;
        fs::write(sub.join("status"), "state: PREPARED\n")?;
        fs::write(sub.join("hw_params"), "no setup\n")?;
        let streams = details(root).unwrap();
        assert_eq!(streams.len(), 2);
        assert_eq!(streams[0].state, "PREPARED");
        assert_eq!(streams[0].channels, None);
        assert_eq!(streams[1].subdevice, 2);
        assert_eq!(streams[1].state, "RUNNING");
        assert_eq!(streams[1].channels, Some(6));
        assert_eq!(streams[1].sample_rate, Some(48000));
        assert_eq!(streams[1].format.as_deref(), Some("S24_LE"));
        assert!(!serde_json::to_string(&streams)?.contains("owner_pid"));
        fs::write(second.join("status"), "error -19\n")?;
        assert!(details(root).is_none());
        Ok(())
    }
}
