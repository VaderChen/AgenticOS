//! 終端機配置在桌面帳號的狀態目錄保存，工作資料夾以 Linux 原始位元組記錄。
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{
    env,
    ffi::OsStr,
    fs::{self, File, OpenOptions},
    io::{self, Read, Write},
    os::unix::{
        ffi::OsStrExt,
        fs::{MetadataExt, OpenOptionsExt},
    },
    path::{Path, PathBuf},
};

const TABS: usize = 8;
const PANES: usize = 2;
const PATH_BYTES: usize = 4095;
pub(super) const LIMIT: usize = 6 + TABS * (102 + PANES * (3 + PATH_BYTES));

#[derive(Serialize)]
struct Pane<'a> {
    font_step: i8,
    #[serde(skip_serializing_if = "Option::is_none")]
    directory: Option<std::borrow::Cow<'a, str>>,
    #[serde(skip_serializing_if = "Option::is_none")]
    path_hex: Option<String>,
}

#[derive(Serialize)]
struct Tab<'a> {
    title: &'a str,
    active_pane: usize,
    split: Option<&'static str>,
    split_ratio: u16,
    panes: Vec<Pane<'a>>,
}

#[derive(Serialize)]
struct Layout<'a> {
    active_tab: usize,
    tabs: Vec<Tab<'a>>,
}

fn parse(mut bytes: &[u8], include_paths: bool) -> Result<Layout<'_>> {
    fn take<'a>(body: &mut &'a [u8], size: usize) -> Result<&'a [u8]> {
        let (field, remaining) = body.split_at_checked(size).context("終端機配置不完整")?;
        *body = remaining;
        Ok(field)
    }
    let header = take(&mut bytes, 6)?;
    ensure!(
        &header[..4] == b"AOT1"
            && (1..=TABS).contains(&(header[4] as usize))
            && header[5] < header[4],
        "終端機配置格式不符"
    );
    let mut tabs = Vec::with_capacity(header[4] as usize);
    for _ in 0..header[4] {
        let data = take(&mut bytes, 6)?;
        let [length, count, focus, direction, lo, hi] = <[u8; 6]>::try_from(data)?;
        let ratio = u16::from_le_bytes([lo, hi]);
        ensure!(
            length <= 96
                && (1..=PANES).contains(&(count as usize))
                && focus < count
                && direction <= 1
                && ratio <= 1000
                && (count == 2 || (direction == 0 && ratio == 500)),
            "終端機分頁配置不符"
        );
        let title = std::str::from_utf8(take(&mut bytes, length as usize)?)?;
        ensure!(!title.chars().any(char::is_control), "終端機分頁名稱無效");
        let mut panes = Vec::with_capacity(count as usize);
        for _ in 0..count {
            let data = take(&mut bytes, 3)?;
            ensure!(data[0] <= 6, "終端機窗格字級無效");
            let length = u16::from_le_bytes([data[1], data[2]]) as usize;
            let raw = take(&mut bytes, length)?;
            ensure!(
                length <= PATH_BYTES && (raw.is_empty() || (raw[0] == b'/' && !raw.contains(&0))),
                "終端機工作資料夾無效"
            );
            let path =
                (include_paths && !raw.is_empty()).then(|| Path::new(OsStr::from_bytes(raw)));
            panes.push(Pane {
                font_step: data[0] as i8 - 2,
                directory: path.map(Path::to_string_lossy),
                path_hex: path
                    .filter(|p| p.to_str().is_none())
                    .map(agenticos::monitor::process_location::hex_path),
            });
        }
        tabs.push(Tab {
            title,
            active_pane: usize::from(focus) + 1,
            split: (count == 2).then_some(if direction == 0 { "columns" } else { "rows" }),
            split_ratio: ratio,
            panes,
        });
    }
    ensure!(bytes.is_empty(), "終端機配置有額外資料");
    Ok(Layout {
        active_tab: usize::from(header[5]) + 1,
        tabs,
    })
}

fn location() -> Result<PathBuf> {
    let home = PathBuf::from(env::var_os("HOME").context("找不到個人資料夾")?);
    ensure!(home.is_absolute(), "個人資料夾路徑無效");
    Ok(home.join(".local/state/agenticos/terminal-layout"))
}

fn load(path: &Path) -> Result<Option<Vec<u8>>> {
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
        meta.is_file() && meta.uid() == unsafe { libc::geteuid() } && meta.mode() & 0o077 == 0,
        "終端機配置的檔案權限不符"
    );
    let mut body = Vec::new();
    file.take((LIMIT + 1) as u64).read_to_end(&mut body)?;
    ensure!(body.len() <= LIMIT, "終端機配置過長");
    Ok(Some(body))
}

fn save(path: &Path) -> Result<()> {
    let mut channel =
        super::open::desktop_channel(b'y', &[]).map_err(|(_, msg)| anyhow::anyhow!(msg))?;
    let mut status = [0];
    channel.read_exact(&mut status)?;
    ensure!(
        status[0] == 0,
        "目前無法擷取配置，請確認終端機已開啟且桌面已解鎖"
    );
    let mut body = Vec::new();
    channel.take((LIMIT + 1) as u64).read_to_end(&mut body)?;
    ensure!(body.len() <= LIMIT, "終端機配置過長");
    parse(&body, false)?;
    let directory = path.parent().context("找不到配置資料夾")?;
    fs::create_dir_all(directory)?;
    let mut temporary = tempfile::NamedTempFile::new_in(directory)?;
    temporary.write_all(&body)?;
    temporary.as_file().sync_all()?;
    temporary.persist(path)?;
    File::open(directory)?.sync_all()?;
    Ok(())
}

pub(super) fn run(args: &[String]) -> Result<()> {
    const USAGE: &str = "用法  agenticos --terminal-layout save|open|show [--json]";
    let args: Vec<_> = args.iter().map(String::as_str).collect();
    if args.as_slice() == ["--help"] {
        println!("{USAGE}");
        return Ok(());
    }
    let path = location()?;
    match args.as_slice() {
        ["save"] | ["save", "--ui"] => {
            save(&path)?;
            if args.len() == 2 {
                io::stdout().write_all(b"s")?;
            } else {
                println!("已儲存終端機配置。");
            }
        }
        ["open"] | ["open", "--ui"] => {
            let ui = args.len() == 2;
            let Some(body) = load(&path)? else {
                if ui {
                    io::stdout().write_all(b"m")?;
                    return Ok(());
                }
                bail!("還沒有已儲存的終端機配置");
            };
            parse(&body, false)?;
            let mut channel = super::open::desktop_channel(b'y', &body)
                .map_err(|(_, msg)| anyhow::anyhow!(msg))?;
            let mut status = [0];
            channel.read_exact(&mut status)?;
            if status[0] == 5 {
                if ui {
                    io::stdout().write_all(b"c")?;
                    return Ok(());
                }
                bail!("終端機分頁數不足以開啟這份配置");
            }
            ensure!(status[0] == 0, "無法開啟終端機配置，請確認桌面已解鎖");
            if ui {
                io::stdout().write_all(b"s")?;
            } else {
                println!("已開啟終端機配置。");
            }
        }
        ["show"] | ["show", "--json" | "--summary-json"] => {
            let body = load(&path)?;
            let summary = args.get(1) == Some(&"--summary-json");
            let layout = body
                .as_deref()
                .map(|data| parse(data, !summary))
                .transpose()?;
            if args.len() == 2 {
                println!("{}", serde_json::to_string(&layout)?);
            } else if let Some(layout) = layout {
                for (index, tab) in layout.tabs.iter().enumerate() {
                    println!(
                        "{}\t{}\t{} 窗格{}",
                        index + 1,
                        tab.title,
                        tab.panes.len(),
                        if index + 1 == layout.active_tab {
                            "（目前分頁）"
                        } else {
                            ""
                        }
                    );
                }
            } else {
                println!("還沒有已儲存的終端機配置");
            }
        }
        _ => bail!("{USAGE}"),
    }
    Ok(())
}
