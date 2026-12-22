use super::{layout_storage, open};
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{
    borrow::Cow,
    ffi::OsStr,
    io::{self, Read, Write},
    os::unix::ffi::OsStrExt,
    path::{Path, PathBuf},
};

const TABS: usize = 8;
const PATH_BYTES: usize = 4095;
const RECORD_BYTES: usize = 7;
const LIMIT: usize = 6 + TABS * (RECORD_BYTES + PATH_BYTES);
const ACTION: u8 = b'x';
const SORT: [&str; 4] = ["name", "kind", "size", "modified"];

#[derive(Serialize)]
struct Tab<'a> {
    view: &'static str,
    sort: &'static str,
    descending: bool,
    show_hidden: bool,
    scroll: u32,
    presentation: &'static str,
    pinned: bool,
    #[serde(skip_serializing_if = "Option::is_none")]
    directory: Option<Cow<'a, str>>,
    #[serde(skip_serializing_if = "Option::is_none")]
    directory_hex: Option<String>,
}

#[derive(Serialize)]
struct Layout<'a> {
    active_tab: usize,
    tabs: Vec<Tab<'a>>,
}

// AOF2 加入大圖示，AOF3 加入小圖示，AOF4 以最高位儲存釘選。舊版記錄仍可載入。
fn parse(bytes: &[u8], include_paths: bool) -> Result<Layout<'_>> {
    let (header, mut remaining) = bytes.split_at_checked(6).context("檔案分頁配置不完整")?;
    let count = usize::from(header[4]);
    let active = usize::from(header[5]);
    ensure!(
        matches!(&header[..4], b"AOF1" | b"AOF2" | b"AOF3" | b"AOF4") && (1..=TABS).contains(&count) && active < count,
        "檔案分頁配置格式不符"
    );
    let mut tabs = Vec::with_capacity(count);
    for _ in 0..count {
        let (record, tail) = remaining
            .split_at_checked(RECORD_BYTES)
            .context("檔案分頁記錄不完整")?;
        let pinned = record[0] & 128 != 0;
        ensure!(!pinned || (header[3] == b'4' && tabs.last().is_none_or(|t: &Tab<'_>| t.pinned)),
                "檔案分頁釘選順序無效");
        let flags = record[0] & 127;
        let max_flags = match header[3] {
            b'3' | b'4' => 95,
            b'2' => 63,
            _ => 31,
        };
        ensure!(flags <= max_flags, "檔案分頁設定無效");
        let trash = flags & 16 != 0;
        let length = usize::from(u16::from_le_bytes(record[1..3].try_into()?));
        let (raw, rest) = tail
            .split_at_checked(length)
            .context("檔案分頁路徑不完整")?;
        ensure!(
            length <= PATH_BYTES
                && (raw.first() == Some(&b'/') || (trash && raw.is_empty()))
                && !raw.contains(&0),
            "檔案分頁路徑無效"
        );
        remaining = rest;
        let directory =
            (include_paths && !raw.is_empty()).then(|| Path::new(OsStr::from_bytes(raw)));
        tabs.push(Tab {
            pinned,
            view: if trash { "trash" } else { "folder" },
            sort: SORT[usize::from(flags & 3)],
            descending: flags & 4 != 0,
            show_hidden: flags & 8 != 0,
            scroll: u32::from_le_bytes(record[3..7].try_into()?),
            presentation: match flags >> 5 {
                2 => "small-icons",
                1 => "icons",
                _ => "list",
            },
            directory: directory.map(Path::to_string_lossy),
            directory_hex: directory
                .filter(|p| p.to_str().is_none())
                .map(agenticos::monitor::process_location::hex_path),
        });
    }
    ensure!(remaining.is_empty(), "檔案分頁配置有額外資料");
    Ok(Layout {
        active_tab: active + 1,
        tabs,
    })
}

fn exchange(data: &[u8]) -> Result<(u8, std::os::unix::net::UnixStream)> {
    let mut channel =
        open::desktop_channel(ACTION, data).map_err(|(_, error)| anyhow::Error::msg(error))?;
    let mut status = [0];
    channel
        .read_exact(&mut status)
        .context("桌面未回覆檔案分頁要求")?;
    Ok((status[0], channel))
}

fn save(path: &Path) -> Result<()> {
    let (status, channel) = exchange(&[])?;
    ensure!(status == 0, "請先開啟檔案管理員並載入至少一個資料夾");
    let mut body = Vec::new();
    channel.take((LIMIT + 1) as u64).read_to_end(&mut body)?;
    ensure!(body.len() <= LIMIT, "檔案分頁配置過長");
    parse(&body, false)?;
    layout_storage::save(path, &body)
}

fn open_saved(path: &Path) -> Result<u8> {
    let Some(body) = layout_storage::load(path, LIMIT)? else {
        return Ok(b'm');
    };
    parse(&body, false)?;
    match exchange(&body)?.0 {
        0 => Ok(b's'),
        5 => Ok(b'b'),
        _ => bail!("無法套用配置，請確認桌面已解鎖"),
    }
}

pub(super) fn run(args: &[String]) -> Result<()> {
    const USAGE: &str = "用法  agenticos --file-layout save|open|show [--json]";
    let args: Vec<_> = args.iter().map(String::as_str).collect();
    if args.as_slice() == ["--help"] {
        println!("{USAGE}");
        return Ok(());
    }
    let path: PathBuf = layout_storage::location("file-layout")?;
    match args.as_slice() {
        ["save"] | ["save", "--ui"] => {
            save(&path)?;
            if args.len() == 2 {
                io::stdout().write_all(b"s")?;
            } else {
                println!("已儲存檔案分頁配置。");
            }
        }
        ["open"] | ["open", "--ui"] => {
            let result = open_saved(&path)?;
            if args.len() == 2 {
                io::stdout().write_all(&[result])?;
            } else {
                match result {
                    b's' => println!("已套用檔案分頁配置。"),
                    b'm' => bail!("還沒有已儲存的檔案分頁配置"),
                    _ => bail!("請先完成目前的檔案操作，並返回資料夾清單"),
                }
            }
        }
        ["show"] | ["show", "--json" | "--summary-json"] => {
            let body = layout_storage::load(&path, LIMIT)?;
            let summary = args.get(1) == Some(&"--summary-json");
            let layout = body
                .as_deref()
                .map(|data| parse(data, !summary))
                .transpose()?;
            if args.len() == 2 {
                println!("{}", serde_json::to_string(&layout)?);
            } else if let Some(layout) = layout {
                for (index, tab) in layout.tabs.iter().enumerate() {
                    let place = tab.directory.as_deref().unwrap_or("垃圾桶");
                    println!(
                        "{}{}\t{}{:?}",
                        index + 1,
                        if index + 1 == layout.active_tab {
                            "*"
                        } else {
                            ""
                        },
                        if tab.pinned { "已釘選  " } else { "" },
                        place
                    );
                }
            } else {
                println!("還沒有已儲存的檔案分頁配置");
            }
        }
        _ => bail!("{USAGE}"),
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::parse;

    #[test]
    fn pinned_layout_requires_an_ordered_prefix() {
        let mut bytes = *b"AOF4\x02\x01\xc0\x01\x00\x00\x00\x00\x00/\x00\x01\x00\x00\x00\x00\x00/";
        let report = parse(&bytes, false).unwrap();
        assert!(report.tabs[0].pinned && !report.tabs[1].pinned);
        assert_eq!(report.tabs[0].presentation, "small-icons");
        assert!(report.tabs[0].directory.is_none());
        bytes[3] = b'3';
        assert!(parse(&bytes, true).is_err());
        bytes[3] = b'4';
        bytes[6] = 224;
        assert!(parse(&bytes, true).is_err());
        bytes[6] = 0;
        bytes[14] = 128;
        assert!(parse(&bytes, true).is_err());
    }

    #[test]
    fn restores_all_file_presentations() {
        let mut record = *b"AOF1\x01\x00\x00\x01\x00\x00\x00\x00\x00/";
        for (version, flags, expected) in [(b'1', 0, "list"), (b'2', 32, "icons"), (b'3', 64, "small-icons")] {
            record[3] = version;
            record[6] = flags;
            assert_eq!(parse(&record, true).unwrap().tabs[0].presentation, expected);
        }
        record[6] = 96;
        assert!(parse(&record, true).is_err());
        record[3] = b'2';
        record[6] = 64;
        assert!(parse(&record, true).is_err());
    }
}
