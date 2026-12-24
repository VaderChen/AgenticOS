//! 共用圖形桌面的播放佇列。編號從 1 開始，查詢只揭露檔名。
use super::{FileHandler, desktop_channel, prepare_with};
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{io::Read, path::Path};

const USAGE: &str = "agenticos --media-queue [list] [--json]
agenticos --media-queue audio [--json]
agenticos --media-queue visual [--json | cover | spectrum | waveform | both | colors on | colors off]
agenticos --media-queue visual set cover|spectrum|waveform|both|keep on|off|keep [--json]
agenticos --media-queue modes set on|off|keep off|all|one|keep [--json]
agenticos --media-queue shuffle [--json | on | off]
agenticos --media-queue repeat [--json | off | all | one]
agenticos --media-queue volume [0..100|mute|unmute] [--json]
agenticos --media-queue fullscreen [on|off] [--json]
agenticos --media-queue fullscreen set on|off --json
agenticos --media-queue status [--json]
agenticos --media-queue speed [--json] | speed 倍速 [--json]（0.5 至 2，每次 0.25）
agenticos --media-queue tracks [--json]
agenticos --media-queue track 音軌編號
agenticos --media-queue subtitles [--json]
agenticos --media-queue subtitle 字幕編號 | subtitle off
agenticos --media-queue seek-time M:SS[.fff] | H:MM:SS[.fff] [--json]
agenticos --media-queue pause [--json] | resume [--json] | toggle | seek-ms 毫秒 [--json] | skip-ms 正負毫秒 | seek-percent 百分比 [--json]
agenticos --media-queue show | next | previous | keep-current | clear
agenticos --media-queue append 檔案
agenticos --media-queue play 編號 | remove 編號 | move 原編號 新編號
編號從 1 開始。加入空佇列會啟動播放，移動項目保留目前播放進度。keep-current 只保留目前項目，不中斷播放。clear 只清空佇列，保留檔案。";
const MAX: usize = 64;

#[derive(Serialize)]
struct Queue<'a> {
    current: Option<u8>,
    items: Vec<&'a str>,
}

fn parse(data: &[u8]) -> Result<Queue<'_>> {
    let [1, count, current, rest @ ..] = data else {
        bail!("播放佇列版本不符")
    };
    ensure!(
        usize::from(*count) <= MAX && current <= count,
        "播放佇列索引錯誤"
    );
    let mut rest = rest;
    let mut items = Vec::new();
    for _ in 0..*count {
        let end = rest
            .iter()
            .position(|b| *b == 0)
            .context("播放佇列不完整")?;
        let name = std::str::from_utf8(&rest[..end])?;
        ensure!(
            (1..=255).contains(&end) && !name.contains('/'),
            "播放項目名稱錯誤"
        );
        items.push(name);
        rest = &rest[end + 1..];
    }
    ensure!(rest.is_empty(), "播放佇列回覆長度錯誤");
    Ok(Queue {
        current: (*current != 0).then_some(*current),
        items,
    })
}

fn index(value: &str) -> Result<u8> {
    let n: u8 = value.parse().context("請輸入播放項目編號")?;
    ensure!((1..=MAX as u8).contains(&n), "編號須在 1 到 {MAX} 之間");
    Ok(n)
}

fn print_audio(data: &[u8], json: bool) -> Result<()> {
    let [1, source, route, channels, a, b, c, d] = *data else {
        bail!("播放音訊回覆格式錯誤")
    };
    let rate = u32::from_le_bytes([a, b, c, d]);
    ensure!(channels <= 32 && rate <= 768000, "音軌資料超出範圍");
    let (source_id, title) = match source {
        0 if route == 0 && channels == 0 && rate == 0 => (None, "目前沒有可用的播放音訊資訊"),
        1 => (Some("player"), "媒體播放"),
        2 => (Some("netflix"), "Netflix"),
        3 => (Some("spotify"), "Spotify"),
        _ => bail!("未知的音訊來源"),
    };
    let (route_id, label) = match route {
        0 => (None, "輸出未確認"),
        1 => (Some("direct"), "直接播放"),
        2 if matches!(source, 2 | 3) => (Some("protected_direct"), "受保護 · 直接播放"),
        3 if matches!(source, 2 | 3) => (Some("hrtf"), "HRTF 處理中"),
        4 if source == 1 => (Some("hrtf_device"), "HRTF 裝置"),
        _ => bail!("未知的播放路徑"),
    };
    if json {
        println!(
            "{}",
            serde_json::json!({
                "source": source_id, "route": route_id,
                "channels": (channels != 0).then_some(channels),
                "sample_rate_hz": (rate != 0).then_some(rate),
            })
        );
    } else if source == 0 {
        println!("{title}");
    } else {
        print!("{title}");
        if channels > 0 {
            print!(" · {channels} 聲道");
        }
        if rate > 0 {
            print!(" · {rate} Hz");
        }
        println!(" · {label}");
    }
    Ok(())
}

fn print_tracks(data: &[u8], json: bool, subtitles: bool) -> Result<()> {
    let kind = if subtitles { "字幕" } else { "音軌" };
    let [1, count, current, rows @ ..] = data else {
        bail!("{kind}清單回覆格式錯誤")
    };
    ensure!(
        *count <= 32 && current <= count && rows.len() == usize::from(*count) * 17,
        "{kind}清單長度或編號錯誤"
    );
    #[derive(Serialize)]
    struct Track<'a> {
        index: usize,
        language: Option<&'a str>,
        #[serde(skip_serializing_if = "Option::is_none")]
        channels: Option<Option<u8>>,
    }
    let mut tracks = Vec::new();
    for (i, row) in rows.chunks_exact(17).enumerate() {
        let end = row[1..]
            .iter()
            .position(|&b| b == 0)
            .context("語言代碼格式錯誤")?;
        let lang = std::str::from_utf8(&row[1..1 + end])?;
        ensure!(
            row[0] <= 32 && lang.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-'),
            "{kind}資料錯誤"
        );
        tracks.push(Track {
            index: i + 1,
            language: (!lang.is_empty()).then_some(lang),
            channels: (!subtitles).then_some((row[0] > 0).then_some(row[0])),
        });
    }
    let selected = (*current > 0).then_some(usize::from(*current));
    if json {
        println!(
            "{}",
            serde_json::json!({"current":selected,"tracks":tracks})
        );
    } else if tracks.is_empty() {
        println!("目前沒有可查詢的影片{kind}");
    } else {
        if subtitles && selected.is_none() {
            println!("字幕已關閉");
        }
        for track in tracks {
            let marker = if Some(track.index) == selected {
                "✓"
            } else {
                " "
            };
            print!(
                "{marker} {:2}  {}",
                track.index,
                track.language.unwrap_or("語言未標示")
            );
            if let Some(Some(ch)) = track.channels {
                print!(" · {ch} 聲道");
            }
            println!();
        }
    }
    Ok(())
}

fn print_status(data: &[u8], json: bool) -> Result<()> {
    let [1, state, seekable, kind, a, b, c, d, e, f, g, h] = *data else {
        bail!("播放狀態回覆格式錯誤")
    };
    let (id, title) = match state {
        0 => ("idle", "閒置"),
        1 => ("loading", "載入中"),
        2 => ("playing", "播放中"),
        3 => ("paused", "已暫停"),
        4 => ("buffering", "緩衝中"),
        5 => ("ended", "已播畢"),
        6 => ("external", "宿主未回報播放進度"),
        7 => ("failed", "播放失敗"),
        _ => bail!("未知的播放狀態"),
    };
    let media = match kind {
        0 => None,
        1 => Some("audio"),
        2 => Some("video"),
        _ => bail!("未知的媒體種類"),
    };
    let position = u32::from_le_bytes([a, b, c, d]);
    let duration = u32::from_le_bytes([e, f, g, h]);
    ensure!(
        seekable <= 1 && (seekable == 0 || duration > 0),
        "播放狀態資料錯誤"
    );
    if json {
        println!(
            "{}",
            serde_json::json!({
                "state":id,"media":media,"seekable":seekable!=0,
                "position_ms":media.map(|_|position),"duration_ms":(duration>0).then_some(duration)
            })
        );
    } else {
        print!("{title}");
        if media.is_some() {
            let clock = |ms: u32| {
                format!(
                    "{}:{:02}:{:02}",
                    ms / 3600000,
                    ms / 60000 % 60,
                    ms / 1000 % 60
                )
            };
            print!(" · {}", clock(position));
            if duration > 0 {
                print!(" / {}", clock(duration));
            }
            if seekable != 0 {
                print!(" · 可跳轉");
            }
        }
        println!();
    }
    Ok(())
}

// 指令只傳一次。回讀使用桌面簽發的識別碼，避免把下一首的狀態當成確認。
fn set_playback(packet: &[u8]) -> agenticos::desktop::media_speed::Receipt {
    use agenticos::desktop::media_speed::{Receipt, Seek, reported};
    let socket = match super::start_desktop_request(b'm', packet) {
        Ok(socket) => socket,
        Err(super::RequestFailure::Before(..)) => return Receipt::NotDispatched {},
        Err(_) => return Receipt::OutcomeUnknown {},
    };
    let mut data = Vec::new();
    if socket.take(15).read_to_end(&mut data).is_err() {
        return Receipt::OutcomeUnknown {};
    }
    let seek = match packet {
        [b'@', b'T', b'j', ms @ ..] => std::str::from_utf8(ms)
            .ok()
            .and_then(|v| v.parse().ok())
            .map(Seek::Milliseconds),
        [b'@', b'T', b'P', pct @ ..] => std::str::from_utf8(pct)
            .ok()
            .and_then(|v| v.parse().ok())
            .map(Seek::Percent),
        _ => None,
    };
    let mut query = *b"@I00000000";
    let mut duration_ms = None;
    match data.as_slice() {
        [0, 1, rest @ ..] if rest.len() >= 8 && rest[..8].iter().any(|v| *v != 0) => {
            query[2..].copy_from_slice(&rest[..8]);
            match (seek, &rest[8..]) {
                (Some(Seek::Percent(_)), [a, b, c, d]) => {
                    duration_ms = Some(u32::from_le_bytes([*a, *b, *c, *d]));
                }
                (None | Some(Seek::Milliseconds(_)), []) => (),
                _ => return Receipt::OutcomeUnknown {},
            }
        }
        [4 | 8 | 9] => return Receipt::Rejected {},
        _ => return Receipt::OutcomeUnknown {},
    }
    let target = seek.and_then(|s| s.target(duration_ms));
    if seek.is_some() {
        if target.is_none() {
            return Receipt::OutcomeUnknown {};
        }
        query[1] = b'B';
    }
    for i in 0..9 {
        if i > 0 {
            std::thread::sleep(std::time::Duration::from_millis(75));
        }
        let Ok(socket) = desktop_channel(b'm', &query) else {
            break;
        };
        data.clear();
        if let Some(target) = target {
            if socket.take(8).read_to_end(&mut data).is_err() {
                break;
            }
            let [0, 1, status, a, b, c, d] = data[..] else {
                break;
            };
            let state = match status {
                0 => continue,
                2 => "playing",
                3 => "paused",
                _ => break,
            };
            let position_ms = u32::from_le_bytes([a, b, c, d]);
            if duration_ms.is_none_or(|length| position_ms <= length)
                && agenticos::desktop::media_speed::at_position(target, position_ms, state)
            {
                return Receipt::Position {
                    duration_ms,
                    position_ms,
                    state: state.to_owned(),
                };
            }
            continue;
        }
        if socket.take(5).read_to_end(&mut data).is_err() {
            break;
        }
        let [0, 1, state @ 0..=3, rate] = data.as_slice() else {
            break;
        };
        let Some(percent) = reported(&[1, *rate]) else {
            break;
        };
        if *state == 0 {
            continue;
        }
        let result = match packet {
            [b'@', b'T', b'h'] if *state == 3 => Some("paused"),
            [b'@', b'T', b'g'] if *state == 2 => Some("playing"),
            [b'@', b'T', b'R', speed] if *speed == percent => {
                return Receipt::Observed {
                    speed: Some(f64::from(percent) / 100.0),
                    state: None,
                };
            }
            _ => None,
        };
        if let Some(name) = result {
            return Receipt::Observed {
                speed: None,
                state: Some(name.to_owned()),
            };
        }
    }
    Receipt::Accepted {}
}

// 多讀一個位元組以辨識超長回覆。只有送出之前的失敗能確定未執行。
fn desktop_receipt<T>(
    packet: &[u8],
    max: u64,
    before: T,
    unknown: T,
    parse: impl FnOnce(&[u8]) -> T,
) -> T {
    match super::start_desktop_request(b'm', packet) {
        Ok(socket) => {
            let mut data = Vec::new();
            match socket.take(max + 1).read_to_end(&mut data) {
                Ok(_) if data.len() as u64 <= max => parse(&data),
                _ => unknown,
            }
        }
        Err(super::RequestFailure::Before(..)) => before,
        Err(_) => unknown,
    }
}

pub(crate) fn run(args: &[String]) -> Result<()> {
    let args: Vec<_> = args.iter().map(String::as_str).collect();
    let request = match args.as_slice() {
        ["--help"] => {
            println!("{USAGE}");
            return Ok(());
        }
        [] | ["list"] | ["--json"] | ["list", "--json"] => b"@l".to_vec(),
        ["audio"] | ["audio", "--json"] => b"@i".to_vec(),
        ["volume"] | ["volume", "--json"] => b"@U".to_vec(),
        ["volume", "set", value, "--json"] => {
            use agenticos::desktop::media_volume::{Receipt, request};
            let packet = request(value).context(USAGE)?;
            let result = desktop_receipt(&packet, 3, Receipt::NotDispatched {},
                Receipt::OutcomeUnknown {}, |data| Receipt::from_reply(data, value));
            println!("{}", serde_json::to_string(&result)?);
            return Ok(());
        }
        ["volume", value, rest @ ..] if matches!(rest, [] | ["--json"]) => {
            agenticos::desktop::media_volume::request(value).context(USAGE)?.to_vec()
        }
        ["fullscreen"] | ["fullscreen", "--json"] => b"@F".to_vec(),
        ["fullscreen", "set", mode, "--json"] => {
            use agenticos::desktop::media_fullscreen::{Receipt, request};
            let packet = request(mode).context(USAGE)?;
            let result = desktop_receipt(
                &packet,
                3,
                Receipt::NotDispatched {},
                Receipt::OutcomeUnknown {},
                |data| Receipt::from_reply(data, mode),
            );
            println!("{}", serde_json::to_string(&result)?);
            return Ok(());
        }
        ["fullscreen", mode, rest @ ..] if matches!(rest, [] | ["--json"]) => {
            agenticos::desktop::media_fullscreen::request(mode)
                .context(USAGE)?
                .to_vec()
        }
        ["status"] | ["status", "--json"] => b"@q".to_vec(),
        ["tracks"] | ["tracks", "--json"] => b"@k".to_vec(),
        ["subtitles"] | ["subtitles", "--json"] => b"@z".to_vec(),
        ["subtitle", "off"] => b"@x".to_vec(),
        ["subtitle", value] => {
            let n: u8 = value.parse().context("請輸入字幕編號或 off")?;
            ensure!((1..=32).contains(&n), "字幕編號須在 1 到 32 之間");
            vec![b'@', b'v', n]
        }
        ["track", value] => {
            let n: u8 = value.parse().context("請輸入音軌編號")?;
            ensure!((1..=32).contains(&n), "音軌編號須在 1 到 32 之間");
            vec![b'@', b'u', n]
        }
        ["visual", "set", mode, colors, rest @ ..] if matches!(rest, [] | ["--json"]) => {
            use agenticos::desktop::media_visual::{Receipt, request};
            let packet = request(mode, colors)
                .context("請指定有效的視覺模式和色彩循環，至少一項須有變更目標")?;
            let receipt = desktop_receipt(
                &packet,
                4,
                Receipt::NotDispatched {},
                Receipt::OutcomeUnknown {},
                Receipt::from_reply,
            );
            if !rest.is_empty() {
                println!("{}", serde_json::to_string(&receipt)?);
            } else {
                match receipt {
                    Receipt::Acknowledged { .. } => (),
                    Receipt::NotDispatched {} => bail!("無法連線到桌面"),
                    Receipt::Rejected {} => bail!("請確認桌面已解鎖且支援視覺設定"),
                    Receipt::OutcomeUnknown {} => bail!("結果未確認，請用 visual --json 核對設定"),
                }
            }
            return Ok(());
        }
        ["visual"] | ["visual", "--json"] => b"@V".to_vec(),
        ["visual", "spectrum"] => b"@V0".to_vec(),
        ["visual", "waveform"] => b"@V1".to_vec(),
        ["visual", "both"] => b"@V2".to_vec(),
        ["visual", "cover"] => b"@V3".to_vec(),
        ["visual", "colors", "on"] => b"@V+".to_vec(),
        ["visual", "colors", "off"] => b"@V-".to_vec(),
        ["modes", "set", shuffle, repeat, rest @ ..] if matches!(rest, [] | ["--json"]) => {
            use agenticos::desktop::media_modes::{Receipt, request};
            let packet =
                request(shuffle, repeat).context("請指定隨機或重複模式，兩者不能同時保留")?;
            let receipt = desktop_receipt(
                &packet,
                4,
                Receipt::NotDispatched {},
                Receipt::OutcomeUnknown {},
                |data| Receipt::from_reply(data, shuffle, repeat),
            );
            if !rest.is_empty() {
                println!("{}", serde_json::to_string(&receipt)?);
            } else {
                match receipt {
                    Receipt::Acknowledged { .. } => (),
                    Receipt::NotDispatched {} => bail!("無法連線到桌面"),
                    Receipt::Rejected {} => bail!("桌面拒絕設定播放清單模式"),
                    Receipt::OutcomeUnknown {} => bail!("結果未確認，請查詢 shuffle 與 repeat"),
                }
            }
            return Ok(());
        }
        ["shuffle"] | ["shuffle", "--json"] => b"@f".to_vec(),
        ["shuffle", "off"] => b"@f0".to_vec(),
        ["shuffle", "on"] => b"@f1".to_vec(),
        ["repeat"] | ["repeat", "--json"] => b"@d".to_vec(),
        ["repeat", "off"] => b"@d0".to_vec(),
        ["repeat", "all"] => b"@d1".to_vec(),
        ["repeat", "one"] => b"@d2".to_vec(),
        [action @ ("pause" | "resume"), "--json"] => {
            let packet = if *action == "pause" { b"@Th" } else { b"@Tg" };
            println!("{}", serde_json::to_string(&set_playback(packet))?);
            return Ok(());
        }
        ["pause"] => b"@h".to_vec(),
        ["resume"] => b"@g".to_vec(),
        ["toggle"] => b"@t".to_vec(),
        ["speed"] | ["speed", "--json"] => b"@Q".to_vec(),
        ["speed", value, rest @ ..] if matches!(rest, [] | ["--json"]) => {
            let target = agenticos::desktop::media_speed::percent(value)
                .context("播放倍速須為 0.5 至 2，間隔 0.25")?;
            let packet = [b'@', b'R', target];
            if !rest.is_empty() {
                println!(
                    "{}",
                    serde_json::to_string(&set_playback(&[b'@', b'T', b'R', target]))?
                );
                return Ok(());
            }
            packet.to_vec()
        }
        ["skip-ms", value] => {
            let delta: i64 = value.parse().context("請輸入相對跳轉的正負毫秒數")?;
            ensure!(
                (1..=u64::from(u32::MAX)).contains(&delta.unsigned_abs()),
                "跳轉幅度須為 1 至 4294967295 毫秒"
            );
            format!("@J{delta:+}").into_bytes()
        }
        ["seek-percent", value] | ["seek-percent", value, "--json"] => {
            let percent: u8 = value.parse().context("請輸入整數百分比")?;
            ensure!(percent <= 100, "播放位置須為 0 至 100");
            if args.len() == 3 {
                let result = set_playback(format!("@TP{percent}").as_bytes());
                println!("{}", serde_json::to_string(&result)?);
                return Ok(());
            }
            format!("@P{percent}").into_bytes()
        }
        [kind @ ("seek-ms" | "seek-time"), value, rest @ ..] if matches!(rest, [] | ["--json"]) => {
            let ms: u32 = if *kind == "seek-time" {
                agenticos::desktop::media_speed::parse_timecode(value).context("請輸入分:秒或時:分:秒，可加至多三位小數")?
            } else {
                value.parse().context("請輸入非負整數毫秒")?
            };
            if !rest.is_empty() {
                let result = set_playback(format!("@Tj{ms}").as_bytes());
                println!("{}", serde_json::to_string(&result)?);
                return Ok(());
            }
            format!("@j{ms}").into_bytes()
        }
        ["show"] => b"@s".to_vec(),
        ["next"] => b"@n".to_vec(),
        ["previous"] => b"@b".to_vec(),
        ["keep-current"] => b"@K".to_vec(),
        ["clear"] => b"@c".to_vec(),
        ["play", n] => vec![b'@', b'p', index(n)?],
        ["remove", n] => vec![b'@', b'r', index(n)?],
        ["move", from, to] => vec![b'@', b'm', index(from)?, index(to)?],
        ["append", path] => {
            let file = prepare_with(Path::new(path), FileHandler::Media)
                .map_err(|(_, msg)| anyhow::Error::msg(msg))?;
            let mut request = b"@a".to_vec();
            request.extend_from_slice(file.path.to_str().context("檔名需要 UTF-8")?.as_bytes());
            request
        }
        _ => bail!("{USAGE}"),
    };
    let mut socket = desktop_channel(b'm', &request).map_err(|(_, msg)| anyhow::Error::msg(msg))?;
    let mut status = [0];
    socket.read_exact(&mut status).context("播放器未回應")?;
    match status[0] {
        0 => (),
        3 => bail!("請先安裝媒體播放元件"),
        5 => bail!("播放項目不存在，或已到達佇列邊界"),
        6 => bail!("播放器正在串流或安裝，請稍後再試"),
        7 => bail!("播放佇列已滿"),
        8 => bail!("原生播放器尚未就緒或無法控制"),
        12 => bail!("請先將已就緒的播放器切換至前景，並關閉選檔視窗"),
        11 => bail!("目前影片沒有此字幕"),
        10 => bail!("目前影片沒有此音軌"),
        9 => bail!("無法跳轉，請確認媒體支援定位且時間未超出長度"),
        _ => bail!("無法操作播放佇列，請確認桌面已解鎖且支援此功能"),
    }
    if matches!(request[1], b'k' | b'z') {
        let mut data = Vec::new();
        socket.take(4 + 17 * 32).read_to_end(&mut data)?;
        return print_tracks(&data, args.ends_with(&["--json"]), request[1] == b'z');
    }
    if request[1] == b'U' {
        let mut data = Vec::new();
        socket.take(3).read_to_end(&mut data)?;
        let [1, volume @ 0..=100] = data[..] else {
            bail!("播放器音量回覆無效")
        };
        if let Some(value) = args.get(1).filter(|v| **v != "--json") {
            ensure!(agenticos::desktop::media_volume::matches_target(value, volume), "播放器未套用指定音量");
        }
        if args.ends_with(&["--json"]) {
            println!("{}", serde_json::json!({"volume":volume,"muted":volume==0}));
        } else {
            println!("播放器音量 {volume}%");
        }
        return Ok(());
    }
    if request[1] == b'F' {
        let mut data = Vec::new();
        socket.take(3).read_to_end(&mut data)?;
        let [1, state @ 0..=1] = data[..] else {
            bail!("播放器全螢幕回覆無效")
        };
        if let Some(&target) = request.get(2) {
            ensure!(state + b'0' == target, "播放器未切換到指定模式");
        }
        if args.ends_with(&["--json"]) {
            println!("{}", serde_json::json!({"fullscreen": state == 1}));
        } else if state == 1 {
            println!("播放器已全螢幕顯示");
        } else {
            println!("播放器未全螢幕顯示");
        }
        return Ok(());
    }
    if request == b"@Q" {
        let mut data = Vec::new();
        socket.take(3).read_to_end(&mut data)?;
        let percent = agenticos::desktop::media_speed::reported(&data).context("播放器回傳的倍速無效")?;
        let speed = (percent != 0).then_some(f64::from(percent) / 100.0);
        if args.ends_with(&["--json"]) {
            println!("{}", serde_json::json!({"speed":speed}));
        } else if let Some(rate) = speed {
            println!("{rate}×");
        } else {
            println!("目前無法取得播放倍速");
        }
        return Ok(());
    }
    if request == b"@V" {
        let mut data = Vec::new();
        socket.take(4).read_to_end(&mut data)?;
        let [1, mode, colors @ 0..=1] = data.as_slice() else {
            bail!("播放器回傳的視覺設定無效")
        };
        let (visual, label) = match *mode {
            0 => ("spectrum", "頻譜"),
            1 => ("waveform", "波形"),
            2 => ("both", "頻譜與波形"),
            3 => ("cover", "封面"),
            _ => bail!("未知的音訊視覺模式"),
        };
        let colors = *colors == 1;
        if args.ends_with(&["--json"]) {
            println!("{}", serde_json::json!({"visual":visual,"colors":colors}));
        } else {
            println!("{label} · 色彩循環{}", if colors { "開啟" } else { "關閉" });
        }
        return Ok(());
    }
    if request == b"@f" {
        let mut data = Vec::new();
        socket.take((MAX + 4) as u64).read_to_end(&mut data)?;
        let [1, enabled, count, order @ ..] = data.as_slice() else {
            bail!("播放器回傳的隨機播放資訊不完整")
        };
        ensure!(
            *enabled <= 1 && order.len() == usize::from(*count) && order.len() <= MAX,
            "隨機播放資訊無效"
        );
        let mut seen = [false; MAX + 1];
        for &item in order {
            ensure!(
                item > 0 && item <= *count && !seen[item as usize],
                "播放順序無效"
            );
            seen[item as usize] = true;
        }
        if args.ends_with(&["--json"]) {
            println!(
                "{}",
                serde_json::json!({"shuffle": *enabled == 1, "order": order})
            );
        } else {
            println!(
                "{}",
                if *enabled == 1 {
                    "隨機播放"
                } else {
                    "依序播放"
                }
            );
            if !order.is_empty() {
                println!(
                    "{}",
                    order
                        .iter()
                        .map(u8::to_string)
                        .collect::<Vec<_>>()
                        .join(" → ")
                );
            }
        }
        return Ok(());
    }
    if request == b"@d" {
        let mut data = Vec::new();
        socket.take(3).read_to_end(&mut data)?;
        let (mode, label) = match data.as_slice() {
            [1, 0] => ("off", "不重複"),
            [1, 1] => ("all", "全部重複"),
            [1, 2] => ("one", "單曲重複"),
            _ => bail!("播放器回傳的重複模式無效"),
        };
        if args.ends_with(&["--json"]) {
            println!("{}", serde_json::json!({"repeat": mode}));
        } else {
            println!("{label}");
        }
        return Ok(());
    }
    if request[1] == b'q' {
        let mut data = Vec::new();
        socket.take(13).read_to_end(&mut data)?;
        return print_status(&data, args.ends_with(&["--json"]));
    }
    if request[1] == b'i' {
        let mut data = Vec::new();
        socket.take(9).read_to_end(&mut data)?;
        return print_audio(&data, args.ends_with(&["--json"]));
    }
    if request[1] == b'l' {
        let mut bytes = Vec::new();
        socket
            .take((4 + MAX * 256) as u64)
            .read_to_end(&mut bytes)?;
        let queue = parse(&bytes)?;
        if args.ends_with(&["--json"]) {
            println!("{}", serde_json::to_string(&queue)?);
        } else if queue.items.is_empty() {
            println!("播放佇列是空的");
        } else {
            for (i, name) in queue.items.iter().enumerate() {
                let mark = if queue.current == Some((i + 1) as u8) {
                    "▶"
                } else {
                    " "
                };
                println!(
                    "{mark} {:2}  {}",
                    i + 1,
                    name.replace(char::is_control, "�")
                );
            }
        }
    }
    Ok(())
}
