//! 圖形桌面的 xdg-open 檔案入口。
#[path = "media_queue.rs"]
pub(super) mod media_queue;
use super::files::{FileHandler, file_handlers, recents};
use agenticos::desktop::editor_location::EditorLocation;
use serde::Serialize;
use std::{
    ffi::{OsStr, OsString},
    fs,
    io::{self, Read, Write},
    mem::{offset_of, size_of, zeroed},
    net::Shutdown,
    os::{
        fd::{AsRawFd, FromRawFd, OwnedFd},
        unix::{ffi::OsStrExt, net::UnixStream, process::CommandExt},
    },
    path::{Path, PathBuf},
    process::Command,
    time::Duration,
};
use url::Url;

const USAGE: &str = "用法  xdg-open 檔案、資料夾或 HTTP／HTTPS／file／mailto 網址\n      xdg-open --help | --manual | --version";
const HANDLER_USAGE: &str = "用法  agenticos --open-with preview|text-editor|document-editor|media-player|paint|spreadsheet|office|table 檔案";
const RESULT_USAGE: &str = "用法  agenticos --open-result open|reveal|preview|text-editor|document-editor|media-player|paint|spreadsheet|office|table 絕對路徑\n      agenticos --open-result text-editor 絕對路徑 --at 行號[:欄號] 或 起始行-結束行";
// 文字上限外另留操作、識別碼及欄位分隔字元。
const PLAN_CONTROL_REQUEST_MAX: usize = agenticos::plans::PLAN_TEXT_LIMIT + 104;

fn connect(uid: libc::uid_t) -> io::Result<UnixStream> {
    let name = format!("agenticos-open-v1-{uid}");
    let mut address: libc::sockaddr_un = unsafe { zeroed() };
    address.sun_family = libc::AF_UNIX as libc::sa_family_t;
    for (target, source) in address.sun_path[1..].iter_mut().zip(name.bytes()) {
        *target = source as libc::c_char;
    }
    let length = (offset_of!(libc::sockaddr_un, sun_path) + 1 + name.len()) as libc::socklen_t;
    let raw = unsafe {
        libc::socket(
            libc::AF_UNIX,
            libc::SOCK_STREAM | libc::SOCK_CLOEXEC | libc::SOCK_NONBLOCK,
            0,
        )
    };
    if raw < 0 {
        return Err(io::Error::last_os_error());
    }
    let socket = unsafe { OwnedFd::from_raw_fd(raw) };
    let mut credentials: libc::ucred = unsafe { zeroed() };
    let mut cred_size = size_of::<libc::ucred>() as libc::socklen_t;
    unsafe {
        if libc::connect(
            socket.as_raw_fd(),
            (&address as *const libc::sockaddr_un).cast(),
            length,
        ) != 0
        {
            return Err(io::Error::last_os_error());
        }
        if libc::getsockopt(
            socket.as_raw_fd(),
            libc::SOL_SOCKET,
            libc::SO_PEERCRED,
            (&mut credentials as *mut libc::ucred).cast(),
            &mut cred_size,
        ) != 0
        {
            return Err(io::Error::last_os_error());
        }
    }
    if cred_size as usize != size_of::<libc::ucred>()
        || (credentials.uid != 0 && credentials.uid != uid)
    {
        return Err(io::ErrorKind::PermissionDenied.into());
    }
    let stream = UnixStream::from(socket);
    stream.set_nonblocking(false)?;
    let timeout = Some(Duration::from_secs(3));
    stream.set_read_timeout(timeout)?;
    stream.set_write_timeout(timeout)?;
    Ok(stream)
}

struct FileRequest {
    path: PathBuf,
    action: u8,
    remember: bool,
}

impl FileRequest {
    fn dispatch(&self) -> Result<(), RequestFailure> {
        self.dispatch_at(None)
    }

    fn dispatch_at(&self, location: Option<EditorLocation>) -> Result<(), RequestFailure> {
        let path = self.path.as_os_str().as_bytes();
        if let Some(location) = location {
            if path.len() >= libc::PATH_MAX as usize {
                return Err(RequestFailure::Before(4, "檔案路徑過長".into()));
            }
            let mut payload = format!("#{location}\t").into_bytes();
            payload.extend_from_slice(path);
            request_with_ack(self.action, &payload)?;
        } else {
            request_with_ack(self.action, path)?;
        }
        if self.remember {
            let _ = recents::remember(&self.path);
        }
        Ok(())
    }
}

fn prepare_open(path: &Path) -> Result<FileRequest, (u8, String)> {
    let path = fs::canonicalize(path).map_err(|error| {
        let status = if error.kind() == io::ErrorKind::NotFound {
            2
        } else {
            4
        };
        (status, format!("無法開啟檔案或資料夾：{error}"))
    })?;
    let kind = fs::metadata(&path).map_err(|error| (4, error.to_string()))?;
    let action = if kind.is_dir() {
        b'r'
    } else if kind.is_file() {
        super::files::default_open_handler(&path, super::files::preferred_app(&path))
            .map_or(b'f', FileHandler::wire)
    } else {
        return Err((4, "請使用一般檔案或資料夾".into()));
    };
    Ok(FileRequest { path, action, remember: kind.is_file() && action != b'f' })
}

fn open_file(path: &Path) -> Result<(), (u8, String)> {
    prepare_open(path)?.dispatch().map_err(RequestFailure::legacy)
}

fn prepare_reveal(path: &Path) -> Result<FileRequest, (u8, String)> {
    let path = super::files::reveal_path(path)
        .map_err(|error| (4, format!("無法解析所在資料夾：{error}")))?;
    fs::symlink_metadata(&path)
        .map_err(|error| (4, format!("無法讀取要顯示的項目：{error}")))?;
    let action = if path == Path::new("/") { b'r' } else { b'v' };
    Ok(FileRequest { path, action, remember: false })
}

pub(super) fn reveal(args: &[OsString]) -> anyhow::Result<()> {
    use anyhow::{Context, bail};
    const USAGE: &str = "用法  agenticos --reveal [--follow-link] [--] 路徑";
    let (follow_link, args) = match args {
        [flag, rest @ ..] if flag == "--follow-link" => (true, rest),
        _ => (false, args),
    };
    let path = match args {
        [flag] if flag == "--help" => {
            println!("{USAGE}");
            return Ok(());
        }
        [marker, path] if marker == "--" => path,
        [path] if path != "--" => path,
        _ => bail!("{USAGE}"),
    };
    let target = if follow_link {
        super::files::resolve_link_target(Path::new(path)).context("無法解析符號連結的目標")?
    } else {
        PathBuf::from(path)
    };
    prepare_reveal(&target)
        .and_then(|request| request.dispatch().map_err(RequestFailure::legacy))
        .map_err(|(_, message)| anyhow::Error::msg(message))
}

enum RequestFailure {
    Before(u8, String),
    Rejected(u8, String),
    Unconfirmed(String),
}

impl RequestFailure {
    fn legacy(self) -> (u8, String) {
        match self {
            Self::Before(code, message) | Self::Rejected(code, message) => (code, message),
            Self::Unconfirmed(message) => (4, message),
        }
    }
}

const CLIPBOARD_TEXT_LIMIT: usize = 16 * 1024;

fn start_desktop_request(action: u8, bytes: &[u8]) -> Result<UnixStream, RequestFailure> {
    if action == b'P' {
        if bytes.len() > PLAN_CONTROL_REQUEST_MAX {
            return Err(RequestFailure::Before(4, "計畫要求過長".into()));
        }
    } else if action == b'X' {
        if bytes.len() > CLIPBOARD_TEXT_LIMIT + 1 {
            return Err(RequestFailure::Before(4, "剪貼簿文字上限為 16 KiB".into()));
        }
    } else if action == b'y' {
        if bytes.len() > super::terminal_layout::LIMIT {
            return Err(RequestFailure::Before(4, "終端機配置過長".into()));
        }
    } else if action == b't' && bytes.starts_with(b"#") {
        if bytes.len() >= libc::PATH_MAX as usize + 13 {
            return Err(RequestFailure::Before(4, "檔案定位要求過長".into()));
        }
    } else if bytes.len() >= libc::PATH_MAX as usize {
        return Err(RequestFailure::Before(4, "路徑或網址過長".into()));
    }
    let uid = unsafe { libc::geteuid() };
    if uid == 0 {
        return Err(RequestFailure::Before(4, "請從桌面的使用者帳號執行".into()));
    }
    let mut channel = connect(uid).map_err(|error| {
        let status = match error.kind() {
            io::ErrorKind::NotFound | io::ErrorKind::ConnectionRefused => 3,
            _ => 4,
        };
        RequestFailure::Before(status, format!("無法連線到圖形桌面：{error}"))
    })?;
    channel.write_all(&[action])
        .and_then(|()| channel.write_all(bytes))
        .and_then(|()| channel.shutdown(Shutdown::Write))
        .map_err(|error| RequestFailure::Unconfirmed(format!("無法確認桌面要求是否已送達：{error}")))?;
    Ok(channel)
}

pub(super) fn desktop_channel(action: u8, bytes: &[u8]) -> Result<UnixStream, (u8, String)> {
    start_desktop_request(action, bytes).map_err(RequestFailure::legacy)
}

fn request_with_ack(action: u8, bytes: &[u8]) -> Result<(), RequestFailure> {
    let mut channel = start_desktop_request(action, bytes)?;
    let mut reply = [0u8; 1];
    match channel.read_exact(&mut reply) {
        Ok(()) if reply[0] == 0 => Ok(()),
        Ok(()) if reply[0] == 3 => Err(RequestFailure::Rejected(
            3,
            if action == b'u' {
                "目前的 Chrome 套件或工作階段尚未提供網址開啟功能"
            } else {
                "請先安裝媒體播放執行元件（agenticos-media）"
            }
            .into(),
        )),
        Ok(_) => Err(RequestFailure::Rejected(4, "桌面忙碌、已鎖定或無法開啟這個項目".into())),
        Err(error) => Err(RequestFailure::Unconfirmed(format!("桌面未確認開啟要求：{error}"))),
    }
}

fn desktop_request(action: u8, bytes: &[u8]) -> Result<(), (u8, String)> {
    request_with_ack(action, bytes).map_err(RequestFailure::legacy)
}

pub(super) fn open_uart() -> anyhow::Result<()> {
    request_with_ack(b'@', b"development.uart").map_err(|error| anyhow::Error::msg(error.legacy().1))?;
    println!("{}", serde_json::json!({"app":"development.uart","requested":true}));
    Ok(())
}

pub(super) fn open_world_clock() -> anyhow::Result<()> {
    request_with_ack(b'O', &[]).map_err(|error| anyhow::Error::msg(error.legacy().1))
}

pub(super) fn system_tool_manifest() -> Option<String> {
    const LIMIT: u64 = 4096;
    let socket = desktop_channel(b'k', &[]).ok()?;
    let mut reply = Vec::new();
    socket.take(LIMIT + 1).read_to_end(&mut reply).ok()?;
    if reply.len() as u64 > LIMIT {
        return None;
    }
    let manifest = reply.strip_prefix(&[0])?.strip_suffix(&[0])?;
    if manifest.is_empty() || manifest.contains(&0) {
        return None;
    }
    std::str::from_utf8(manifest).ok().map(str::to_owned)
}

pub(super) fn terminal_directory(json: bool) -> anyhow::Result<()> {
    use anyhow::{Context, ensure};
    let mut socket = desktop_channel(b'w', &[])
        .map_err(|(_, message)| anyhow::Error::msg(message))?;
    let mut status = [0u8; 1];
    socket.read_exact(&mut status).context("終端機未回報工作資料夾")?;
    ensure!(status[0] == 0, "無法取得目前終端機分頁的工作資料夾");
    let limit = libc::PATH_MAX as u64;
    let mut bytes = Vec::new();
    socket.take(limit + 1).read_to_end(&mut bytes)?;
    ensure!(bytes.len() as u64 <= limit, "工作資料夾回覆過長");
    let bytes = bytes.strip_suffix(&[0]).context("工作資料夾回覆未完整")?;
    ensure!(bytes.first() == Some(&b'/') && !bytes.contains(&0), "工作資料夾格式不符");
    if json {
        let path = Path::new(OsStr::from_bytes(bytes));
        let path_hex = path.to_str().is_none().then(|| agenticos::monitor::process_location::hex_path(path));
        println!("{}", serde_json::json!({"directory": path.to_string_lossy(), "path_hex": path_hex}));
    } else {
        let mut stdout = io::stdout().lock();
        stdout.write_all(bytes)?;
        stdout.write_all(b"\n")?;
    }
    Ok(())
}

pub(super) fn terminal_tabs(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --terminal-tabs [--json | --status-json | reopen | focus ID|first|last|previous|next keep|1|2 [--json] | move-left ID | move-right ID | move-to ID 位置 [--json]]";
    const LIMIT: u64 = 1280;
    let (json, status_json) = match args {
        [] => (false, false),
        [flag] if flag == "--json" => (true, false),
        [flag] if flag == "--status-json" => (true, true),
        [action, id, slot, rest @ ..] if matches!(action.as_str(), "move-to" | "focus") => {
            use agenticos::desktop::terminal_tabs::{FocusReceipt, PlacementOutcome as Outcome, PlacementReceipt};
            let focus = action == "focus";
            let json = match rest {
                [] => false,
                [flag] if flag == "--json" => true,
                _ => bail!("{USAGE}"),
            };
            let target = if focus && !id.bytes().all(|c| c.is_ascii_digit()) {
                FocusReceipt::target(id).context("終端機分頁選擇無效")?
            } else {
                ensure!(id.bytes().all(|c| c.is_ascii_digit()), "{USAGE}");
                let number = id.parse::<u32>().context("終端機分頁編號無效")?;
                ensure!(number > 0, "終端機分頁編號須大於零");
                serde_json::json!(number)
            };
            let selector = target.as_str().map(str::to_owned).unwrap_or_else(|| target.to_string());
            let code = match (focus, slot.as_str()) {
                (true, "keep") => "f",
                (true, "1") => "a",
                (true, "2") => "b",
                (true, _) => bail!("窗格須為 keep、1 或 2"),
                (false, value) if matches!(value.as_bytes(), [b'1'..=b'8']) => value,
                _ => bail!("分頁位置須為 1 到 8"),
            };
            let result = start_desktop_request(b'T', format!("{code}{selector}").as_bytes())
                .and_then(|mut socket| {
                    let mut status = [0];
                    socket.read_exact(&mut status).map_err(|_| RequestFailure::Unconfirmed(
                        "請查詢分頁與窗格狀態以確認操作結果".into(),
                    ))?;
                    match status[0] {
                        0 => Ok(()),
                        6 => Err(RequestFailure::Rejected(6, "找不到指定的終端機分頁".into())),
                        7 if focus => Err(RequestFailure::Rejected(7, "指定的窗格不存在".into())),
                        7 => Err(RequestFailure::Rejected(7, "指定位置超過已開啟的分頁數".into())),
                        code => Err(RequestFailure::Rejected(code,
                            "無法操作終端機分頁，請確認桌面已解鎖且支援此操作".into())),
                    }
                });
            if !json {
                return result.map_err(|failure| anyhow::Error::msg(failure.legacy().1));
            }
            let outcome = match result {
                Ok(()) => Outcome::Acknowledged,
                Err(RequestFailure::Before(..)) => Outcome::NotDispatched,
                Err(RequestFailure::Rejected(6, _)) => Outcome::TabNotFound,
                Err(RequestFailure::Rejected(7, _)) if focus => Outcome::PaneNotFound,
                Err(RequestFailure::Rejected(7, _)) => Outcome::PositionOutOfRange,
                Err(RequestFailure::Rejected(..)) => Outcome::Rejected,
                Err(RequestFailure::Unconfirmed(_)) => Outcome::OutcomeUnknown,
            };
            let receipt = if focus {
                serde_json::to_string(&FocusReceipt { tab_id: target, pane: slot.clone(), outcome })?
            } else {
                serde_json::to_string(&PlacementReceipt { tab_id: target.as_u64().context("分頁編號無效")? as u32, position: slot.parse()?, outcome })?
            };
            println!("{receipt}");
            return Ok(());
        }
        [action, id] if matches!(action.as_str(), "move-left" | "move-right") => {
            ensure!(id.bytes().all(|c| c.is_ascii_digit()), "{USAGE}");
            let id = id.parse::<u32>().context("終端機分頁編號無效")?;
            ensure!(id > 0, "終端機分頁編號須大於零");
            let direction = if action == "move-left" { '<' } else { '>' };
            let mut socket = desktop_channel(b'T', format!("{direction}{id}").as_bytes())
                .map_err(|(_, message)| anyhow::Error::msg(message))?;
            let mut status = [0];
            socket.read_exact(&mut status).context("終端機未回報分頁移動結果")?;
            return match status[0] {
                0 => Ok(()),
                6 => bail!("找不到指定的終端機分頁"),
                7 => bail!("分頁已在該側邊界"),
                _ => bail!("無法移動分頁，請確認桌面已解鎖且終端機未在重新命名"),
            };
        }
        [flag] if flag == "reopen" => {
            let mut socket = desktop_channel(b'T', b"r")
                .map_err(|(_, message)| anyhow::Error::msg(message))?;
            let mut status = [0];
            socket.read_exact(&mut status).context("終端機未回報分頁開啟結果")?;
            return match status[0] {
                0 => Ok(()),
                5 => bail!("分頁已滿，請先關閉一個終端機分頁"),
                7 => bail!("目前沒有可重新開啟的終端機分頁"),
                _ => bail!("無法重新開啟終端機分頁，請確認桌面已解鎖"),
            };
        }
        [flag] if flag == "--help" => {
            println!("{USAGE}");
            return Ok(());
        }
        _ => bail!("{USAGE}"),
    };
    let request = |version: &[u8]| desktop_channel(b'T', version)
        .map_err(|(_, message)| anyhow::Error::msg(message));
    let mut socket = request(if status_json { b"v2" } else { b"" })?;
    let mut status = [0];
    socket.read_exact(&mut status).context("終端機未回報分頁")?;
    let v2 = status_json && status[0] == 0;
    if status_json && !v2 {
        socket = request(b"")?;
        socket.read_exact(&mut status).context("終端機未回報分頁")?;
    }
    ensure!(status[0] == 0, "桌面已鎖定或未提供終端機分頁查詢");
    let mut body = String::new();
    socket.take(LIMIT + 1).read_to_string(&mut body)?;
    ensure!(body.len() as u64 <= LIMIT && body.ends_with('\n'), "分頁回覆未完整");
    let mut lines = body.lines();
    let header = lines.next().context("分頁回覆缺少標頭")?;
    let recently_closed = if v2 {
        let count: u8 = header.strip_prefix("v2\t").context("分頁回覆格式不符")?.parse()?;
        ensure!(count <= 8, "最近關閉的分頁數量不符");
        Some(count)
    } else {
        ensure!(header == "v1", "分頁回覆格式不符");
        None
    };
    #[derive(Serialize)]
    struct Tab<'a> {
        id: u32,
        title: Option<&'a str>,
        active: bool,
        panes: u8,
        active_pane: u8,
        ended: bool,
    }
    let bit = |value| match value {
        "0" => Ok(false),
        "1" => Ok(true),
        _ => bail!("分頁狀態格式不符"),
    };
    let mut tabs = Vec::<Tab>::new();
    for line in lines {
        let fields: Vec<_> = line.split('\t').collect();
        let [id, active, panes, active_pane, ended, title] = fields.as_slice() else {
            bail!("分頁欄位格式不符");
        };
        let tab = Tab {
            id: id.parse()?,
            title: (!title.is_empty()).then_some(*title),
            active: bit(active)?,
            panes: panes.parse()?,
            active_pane: active_pane.parse()?,
            ended: bit(ended)?,
        };
        ensure!(
            tab.id > 0 && !tabs.iter().any(|other| other.id == tab.id)
                && tabs.len() < 8 && (1..=2).contains(&tab.panes)
                && (1..=tab.panes).contains(&tab.active_pane)
                && title.len() <= 96 && !title.chars().any(char::is_control),
            "分頁資料格式不符"
        );
        tabs.push(tab);
    }
    ensure!(tabs.is_empty() || tabs.iter().filter(|tab| tab.active).count() == 1, "分頁焦點格式不符");
    if status_json {
        println!("{}", serde_json::json!({"tabs": tabs, "recently_closed": recently_closed}));
    } else if json {
        println!("{}", serde_json::to_string(&tabs)?);
    } else if tabs.is_empty() {
        println!("目前沒有終端機分頁");
    } else {
        println!("編號\t分頁\t窗格\t目前\t已結束");
        let flag = |value| if value { "是" } else { "否" };
        for tab in tabs {
            print!("{}\t", tab.id);
            if let Some(title) = tab.title { print!("{title}"); }
            else { print!("終端機 {}", tab.id); }
            println!("\t{}/{}\t{}\t{}", tab.active_pane, tab.panes, flag(tab.active), flag(tab.ended));
        }
    }
    Ok(())
}

pub(super) fn terminal_panes(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};

    const USAGE: &str = "用法  agenticos --terminal-panes zoom|restore|swap\n      agenticos --terminal-panes move new|分頁識別碼\n  使用 --terminal-tabs --json 查詢分頁識別碼。";
    let request = match args {
        [flag] if flag == "--help" || flag == "-h" => {
            println!("{USAGE}");
            return Ok(());
        }
        [action] if action == "zoom" => "z".into(),
        [action] if action == "restore" => "u".into(),
        [action] if action == "swap" => "s".into(),
        [action, target] if action == "move" && target == "new" => "m".into(),
        [action, target] if action == "move" => {
            let id: u32 = target.parse().context("分頁識別碼無效")?;
            ensure!(id > 0, "分頁識別碼無效");
            format!("m{id}")
        }
        _ => bail!("{USAGE}"),
    };
    let mut socket = desktop_channel(b'T', request.as_bytes())
        .map_err(|(_, message)| anyhow::Error::msg(message))?;
    let mut status = [0];
    socket.read_exact(&mut status).context("終端機未回報窗格操作結果")?;
    match status[0] {
        0 => Ok(()),
        5 => bail!("終端機分頁已滿"),
        6 => bail!("目的地須是另一個只有一個 Shell 的分頁"),
        _ => bail!("請從已解鎖的桌面帳號操作目前的分割窗格"),
    }
}

const FILE_TAB_LIMIT: usize = 8;
const FILE_TAB_RESPONSE_LIMIT: u64 = (FILE_TAB_LIMIT * (2 * libc::PATH_MAX as usize + 96) + 64) as u64;

#[derive(Serialize)]
struct FileTabs<'a> {
    window_open: bool,
    recently_closed: usize,
    #[serde(skip_serializing_if = "Option::is_none")]
    preferred_presentation: Option<&'a str>,
    #[serde(skip_serializing_if = "Option::is_none")]
    sidebar_width: Option<u16>,
    #[serde(skip_serializing_if = "Option::is_none")]
    visible_sidebar_width: Option<u16>,
    tabs: Vec<FileTab<'a>>,
}

#[derive(Serialize)]
struct FileTab<'a> {
    #[serde(skip_serializing_if = "Option::is_none")]
    pinned: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    tab_id: Option<&'a str>,
    position: usize,
    active: bool,
    view: &'a str,
    loading: bool,
    show_hidden: bool,
    sort_by: &'a str,
    descending: bool,
    presentation: &'a str,
    directory: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    directory_hex: Option<&'a str>,
}

fn tab_directory(dir: &str) -> anyhow::Result<(Option<String>, Option<&str>)> {
    use anyhow::{Context, ensure};
    const FORMAT: &str = "分頁路徑格式不符";
    Ok(if dir.is_empty() {
        (None, None)
    } else {
        ensure!(
            dir.len() < 2 * libc::PATH_MAX as usize && dir.len() % 2 == 0,
            FORMAT
        );
        let mut bytes = Vec::with_capacity(dir.len() / 2);
        let digit = |byte: u8| (byte as char).to_digit(16).context(FORMAT);
        for pair in dir.as_bytes().chunks_exact(2) {
            bytes.push((digit(pair[0])? * 16 + digit(pair[1])?) as u8);
        }
        ensure!(bytes.starts_with(b"/") && !bytes.contains(&0), FORMAT);
        let raw = String::from_utf8_lossy(&bytes);
        let directory_hex = matches!(raw, std::borrow::Cow::Owned(_)).then_some(dir);
        (Some(raw.into_owned()), directory_hex)
    })
}

fn closed_file_tabs(json: bool) -> anyhow::Result<()> {
    use anyhow::{Context, ensure};
    const FORMAT: &str = "關閉紀錄格式不符";
    let (status, socket) = file_tabs_channel(b"h")?;
    ensure!(
        status == 0,
        "目前無法查詢關閉紀錄，請確認桌面已解鎖並支援此功能"
    );
    let mut body = String::new();
    socket
        .take(FILE_TAB_RESPONSE_LIMIT + 1)
        .read_to_string(&mut body)?;
    ensure!(
        body.len() as u64 <= FILE_TAB_RESPONSE_LIMIT && body.ends_with('\n'),
        FORMAT
    );
    let mut lines = body.lines();
    let count = lines
        .next()
        .and_then(|line| line.strip_prefix("v1\t"))
        .and_then(|s| s.parse::<usize>().ok())
        .context(FORMAT)?;
    ensure!(count <= FILE_TAB_LIMIT, FORMAT);
    let mut seen = std::collections::HashSet::new();
    let mut tabs = Vec::new();
    for line in lines {
        let mut fields = line.splitn(3, '\t');
        let id = fields.next().context(FORMAT)?;
        let view = fields.next().context(FORMAT)?;
        ensure!(
            tabs.len() < count && agenticos::desktop::desktop_controls::file_tab_id(id) && seen.insert(id),
            FORMAT
        );
        let (directory, directory_hex) = tab_directory(fields.next().context(FORMAT)?)?;
        ensure!(
            matches!(
                (view, directory.is_some()),
                ("trash", false) | ("folder", true)
            ),
            FORMAT
        );
        tabs.push(serde_json::json!({"tab_id":id, "view":view, "directory":directory, "directory_hex":directory_hex}));
    }
    ensure!(tabs.len() == count, FORMAT);
    if json {
        println!("{}", serde_json::json!({"closed_tabs":tabs}));
    } else if tabs.is_empty() {
        println!("沒有可還原的分頁");
    } else {
        for tab in tabs {
            println!(
                "{}\t{}",
                tab["tab_id"].as_str().unwrap(),
                if tab["view"] == "trash" {
                    "垃圾桶".to_string()
                } else {
                    tab["directory"].to_string()
                }
            );
        }
    }
    Ok(())
}

fn parse_file_tabs(body: &str) -> anyhow::Result<FileTabs<'_>> {
    use anyhow::{Context, bail, ensure};
    const FORMAT: &str = "檔案管理員分頁回覆格式不符";
    ensure!(body.ends_with('\n'), FORMAT);
    let bit = |value| match value {
        "0" => Ok(false),
        "1" => Ok(true),
        _ => bail!(FORMAT),
    };
    let mut lines = body.lines();
    let header: Vec<_> = lines.next().context(FORMAT)?.split('\t').collect();
    let (version,open,closed,preferences) = match header.as_slice() {
        [version @ ("v1" | "v2"), open, closed] => (*version,*open,*closed,None),
        [version @ ("v3" | "v4" | "v5"), open, closed, mode, width, visible] => {
            ensure!(matches!(*mode,"list" | "icons" | "small-icons"),FORMAT);
            let width = width.parse::<u16>().context(FORMAT)?;
            let visible = visible.parse::<u16>().context(FORMAT)?;
            ensure!((160..=460).contains(&width) && (visible == 0 || (160..=460).contains(&visible)),FORMAT);
            (*version,*open,*closed,Some((*mode,width,visible)))
        }
        _ => bail!(FORMAT),
    };
    let window_open = bit(open)?;
    let recently_closed: usize = closed.parse().context(FORMAT)?;
    ensure!(recently_closed <= FILE_TAB_LIMIT, FORMAT);
    let mut tabs = Vec::new();
    for line in lines {
        let mut fields: Vec<_> = line.split('\t').collect();
        let pinned = if version=="v5" {
            let pinned=bit(fields.pop().context(FORMAT)?)?;
            ensure!(!pinned || tabs.last().is_none_or(|t:&FileTab<'_>|t.pinned==Some(true)), FORMAT);
            Some(pinned)
        } else {None};
        let tab_id = if matches!(version,"v4"|"v5") {
            let id=fields.pop().context(FORMAT)?;
            ensure!(agenticos::desktop::desktop_controls::file_tab_id(id) &&
                !tabs.iter().any(|tab:&FileTab<'_>|tab.tab_id==Some(id)), FORMAT);
            Some(id)
        } else {None};
        let presentation = if version != "v1" {
            let mode = fields.pop().context(FORMAT)?;
            ensure!(matches!(mode, "list" | "icons" | "small-icons"), FORMAT);
            mode
        } else {
            "list"
        };
        let [active, view, loading, hidden, sort, descending, dir] = fields.as_slice() else {
            bail!(FORMAT);
        };
        ensure!(
            window_open && tabs.len() < FILE_TAB_LIMIT
                && matches!(
                    *view,
                    "trash" | "recent" | "search" | "preview" | "archive"
                        | "properties" | "default_apps" | "folder"
                )
                && matches!(*sort, "name" | "kind" | "size" | "modified"),
            FORMAT
        );
        let (directory, directory_hex) = tab_directory(dir)?;
        tabs.push(FileTab {
            pinned,
            tab_id,
            position: tabs.len() + 1,
            active: bit(active)?,
            view,
            loading: bit(loading)?,
            show_hidden: bit(hidden)?,
            sort_by: sort,
            descending: bit(descending)?,
            presentation,
            directory,
            directory_hex,
        });
    }
    ensure!(window_open || recently_closed == 0, FORMAT);
    ensure!(tabs.is_empty() || tabs.iter().filter(|tab| tab.active).count() == 1, FORMAT);
    Ok(FileTabs {
        preferred_presentation: preferences.map(|p| p.0),
        sidebar_width: preferences.map(|p| p.1),
        visible_sidebar_width: preferences.map(|p| p.2),
        window_open,
        recently_closed,
        tabs,
    })
}

pub(super) fn file_tabs(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --file-tabs [--json]\n      agenticos --file-tabs closed [--json]\n      agenticos --file-tabs focus 分頁ID|first|last|previous|next|recent [--json]\n      agenticos --file-tabs pin-id|unpin-id|duplicate-id|close-id|reopen-id 分頁ID [--json]\n      agenticos --file-tabs move-id 分頁ID 新編號|left|right|first|last [--json]\n      agenticos --file-tabs move 原編號 新編號\n      agenticos --file-tabs view list|icons|small-icons\n      agenticos --file-tabs sidebar 160..460|default\n      agenticos --file-tabs duplicate [分頁編號]\n      agenticos --file-tabs close|close-others|close-left|close-right 分頁編號\n      agenticos --file-tabs reopen";
    match args {
        [action] if action == "closed" => return closed_file_tabs(false),
        [action, flag] if action == "closed" && flag == "--json" => return closed_file_tabs(true),
        _ => {}
    }
    let position = |value: &str| -> anyhow::Result<u8> {
        let index = value.parse::<usize>().context("分頁編號必須是整數")?;
        ensure!((1..=FILE_TAB_LIMIT).contains(&index), "分頁編號須介於 1 至 {FILE_TAB_LIMIT}");
        Ok(b'0' + index as u8)
    };
    let apply = |request: &[u8]| -> anyhow::Result<()> {
        let (status, _) = file_tabs_channel(request)?;
        ensure!(status == 0, "無法執行分頁操作，請確認桌面已解鎖且指定分頁或重開紀錄可用");
        Ok(())
    };
    if args.first().is_some_and(|s|matches!(s.as_str(),"focus"|"move-id"|"pin-id"|"unpin-id"|"duplicate-id"|"close-id"|"reopen-id")) {
        use agenticos::desktop::desktop_controls::{file_tab_request,file_tab_confirmed};
        let json=args.last().is_some_and(|s|s=="--json");
        let (action,id,slot)=match &args[..args.len()-usize::from(json)] {
            [action,id] if action!="move-id" => (action.as_str(),id.as_str(),"0"),
            [action,id,slot] if action=="move-id" => (action.as_str(),id.as_str(),slot.as_str()),
            _=>bail!(USAGE),
        };
        let request=file_tab_request(action,id,slot).context("請使用分頁清單中的 ID 和有效的位置")?;
        let (status,socket)=file_tabs_channel(request.as_bytes())?;
        if status==4 && json {
            println!("{}",serde_json::json!({"error":"file_tab_rejected","dispatched":true}));
        }
        ensure!(status==0,"桌面拒絕操作，請確認已解鎖並重新查閱分頁 ID");
        let mut body=String::new();
        socket.take(65).read_to_string(&mut body)?;
        ensure!(body.len()<=64 && body.ends_with('\n'),"分頁回覆不完整");
        let fields:Vec<_>=body.trim_end().split('\t').collect();
        let mut pinned=None;
        let (actual,index,active,movement)=match fields[..] {
            ["v4",actual,index,active @ ("0"|"1"),pin @ ("0"|"1")] if matches!(action,"pin-id"|"unpin-id") => {
                pinned=Some(pin=="1");
                (actual,index,active,None)
            }
            ["v1",actual,index,active @ ("0"|"1")] => (actual,index,active,None),
            ["v3",actual,index,"1",before,count,selector] if action=="focus" && selector==id && request.starts_with('j') =>
                (actual,index,"1",Some((before.parse::<u8>()?,count.parse::<u8>()?))),
            ["v2",actual,index,active @ ("0"|"1"),before,count]
                if action=="move-id" && matches!(slot,"left"|"right"|"first"|"last") =>
                (actual,index,active,Some((before.parse::<u8>()?,count.parse::<u8>()?))),
            _ => bail!("分頁回覆格式不符"),
        };
        let mut result=serde_json::json!({"tab_id":actual,"position":index.parse::<u8>()?,
            "active":active=="1","execution_state":"state_verified","dispatched":true});
        if let Some((before,count))=movement {
            if action=="focus" { result["selector"]=id.into(); }
            result["previous_position"]=before.into();
            result["tab_count"]=count.into();
        }
        if let Some(pin)=pinned {result["pinned"]=pin.into();}
        if action=="close-id" {result["closed_tab_id"]=id.into();}
        if matches!(action,"duplicate-id"|"reopen-id") {result["source_tab_id"]=id.into();}
        ensure!(file_tab_confirmed(&result,action,id,slot),"分頁結果未確認，請查閱分頁清單");
        if json {println!("{result}");}
        else if let Some(pin)=pinned {println!("分頁 {actual} {}，位於第 {index} 個位置",if pin {"已釘選"} else {"已取消釘選"});}
        else if action=="close-id" {println!("已關閉 {id}，目前分頁 {actual} 位於第 {index} 個位置");}
        else {println!("分頁 {actual} 位於第 {index} 個位置");}
        return Ok(());
    }
    let json = match args {
        [] => false,
        [option] if option == "--json" => true,
        [option] if option == "--help" || option == "-h" => {
            println!("{USAGE}");
            return Ok(());
        }
        [action, from, to] if action == "move" => {
            let request = [b'm', position(from)?, position(to)?];
            let mut channel = desktop_channel(b'B', &request)
                .map_err(|(_, message)| anyhow::Error::msg(message))?;
            let mut status = [0];
            channel.read_exact(&mut status).context("桌面未確認分頁移動結果")?;
            ensure!(status[0] == 0, "無法移動分頁，請確認桌面已解鎖、檔案視窗和指定分頁已開啟");
            return Ok(());
        }
        [action, width] if action == "sidebar" => {
            let width = if width == "default" {
                0
            } else {
                let pixels = width.parse::<u16>().context("側欄寬度必須是整數")?;
                ensure!((160..=460).contains(&pixels), "側欄寬度須介於 160 至 460 像素");
                pixels
            };
            let [hi,lo] = width.to_be_bytes();
            let (status, _) = file_tabs_channel(&[b'w',hi,lo])?;
            ensure!(status == 0, "無法儲存側欄寬度，請確認桌面已解鎖且未拖曳側欄");
            return Ok(());
        }
        [action, mode] if action == "view" => {
            let mode = match mode.as_str() {
                "list" => b'l',
                "icons" => b'i',
                "small-icons" => b's',
                _ => bail!(USAGE),
            };
            let (status, _) = file_tabs_channel(&[b'v', mode])?;
            ensure!(status == 0, "無法切換檢視，請確認桌面已解鎖且目前分頁已載入資料夾");
            return Ok(());
        }
        [action] if action == "duplicate" => return apply(b"d0"),
        [action] if action == "reopen" => return apply(b"r"),
        [action, index] => {
            let command = match action.as_str() {
                "duplicate" => b'd',
                "close" => b'c',
                "close-others" => b'o',
                "close-left" => b'l',
                "close-right" => b't',
                _ => bail!(USAGE),
            };
            return apply(&[command, position(index)?]);
        }
        _ => bail!(USAGE),
    };
    let (status, socket) = file_tabs_channel(b"k")?;
    let (status, socket) = if status == 4 { file_tabs_channel(b"i")? } else { (status, socket) };
    let (status, socket) = if status == 4 { file_tabs_channel(b"p")? } else { (status, socket) };
    let (status, socket) = if status == 4 { file_tabs_channel(b"g")? } else { (status, socket) };
    let (status, socket) = if status == 4 { file_tabs_channel(b"")? } else { (status, socket) };
    ensure!(status == 0, "桌面已鎖定或未提供檔案管理員分頁查詢");
    let mut body = String::new();
    socket
        .take(FILE_TAB_RESPONSE_LIMIT + 1)
        .read_to_string(&mut body)?;
    ensure!(
        body.len() as u64 <= FILE_TAB_RESPONSE_LIMIT,
        "檔案管理員分頁回覆過長"
    );
    let report = parse_file_tabs(&body)?;
    if !json && let (Some(mode),Some(width),Some(visible)) =
        (report.preferred_presentation,report.sidebar_width,report.visible_sidebar_width) {
        println!("預設檢視 {mode}，側欄寬度 {width} 像素，目前顯示 {visible} 像素");
    }
    if json {
        println!("{}", serde_json::to_string(&report)?);
    } else if report.tabs.is_empty() {
        println!("目前沒有檔案管理員分頁");
    } else {
        println!("編號\t分頁 ID\t目前\t釘選\t檢視\t排列\t資料夾");
        for tab in report.tabs {
            let current = if tab.active { "*" } else { "" };
            let directory = tab
                .directory
                .as_deref()
                .map_or_else(|| "-".to_owned(), |path| format!("{path:?}"));
            let pin = match tab.pinned { Some(true) => "是", Some(false) => "否", None => "-" };
            println!("{}\t{}\t{}\t{}\t{}\t{}\t{}", tab.position, tab.tab_id.unwrap_or("-"), current, pin, tab.view, tab.presentation, directory);
        }
        println!("可重新開啟的分頁  {}", report.recently_closed);
    }
    Ok(())
}

fn file_tabs_channel(request: &[u8]) -> anyhow::Result<(u8, std::os::unix::net::UnixStream)> {
    use anyhow::Context;
    let mut socket = desktop_channel(b'B', request)
        .map_err(|(_, message)| anyhow::Error::msg(message))?;
    let mut status = [0];
    socket.read_exact(&mut status).context("檔案管理員未回報分頁")?;
    Ok((status[0], socket))
}

#[derive(Serialize)]
struct DockApp<'a> {
    position: usize,
    id: &'a str,
    name: &'a str,
}

fn dock_reply(request: &[u8]) -> anyhow::Result<String> {
    use anyhow::{Context, ensure};
    const LIMIT: u64 = 1400;
    let mut socket = desktop_channel(b'K', request)
        .map_err(|(_, message)| anyhow::Error::msg(message))?;
    let mut status = [0];
    socket.read_exact(&mut status).context("Dock 未回應")?;
    ensure!(status[0] == 0, "Dock 無法執行要求，請確認桌面已解鎖且所選程式已釘選");
    let mut body = String::new();
    socket.take(LIMIT+1).read_to_string(&mut body)?;
    ensure!(body.len() as u64 <= LIMIT, "Dock 回覆過長");
    Ok(body)
}

fn parse_dock_apps(reply: &str) -> anyhow::Result<Vec<DockApp<'_>>> {
    use anyhow::{Context, ensure};
    let mut lines = reply.lines();
    ensure!(lines.next() == Some("v1"), "Dock 回覆格式不符");
    let mut apps: Vec<DockApp<'_>> = Vec::new();
    for line in lines {
        let (id, name) = line.split_once('\t').context("Dock 項目格式不符")?;
        ensure!(apps.len() < 6 && agenticos::apps::valid_id(id) &&
                apps.iter().all(|app| app.id != id), "Dock 項目無效");
        apps.push(DockApp { position: apps.len()+1, id, name });
    }
    Ok(apps)
}

pub(super) fn dock(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{bail, ensure};
    use std::time::Instant;
    const USAGE: &str = "用法  agenticos --dock [--json]\n      agenticos --dock move 應用程式ID before|after 參照ID";
    let json = match args {
        [] => false,
        [option] if option == "--json" => true,
        [option] if option == "--help" || option == "-h" => {
            println!("{USAGE}");
            return Ok(());
        }
        [command, id, side, anchor] if command == "move" => {
            ensure!(id != anchor && agenticos::apps::valid_id(id) && agenticos::apps::valid_id(anchor),
                    "請提供兩個不同的應用程式 ID");
            let direction = match side.as_str() {
                "before" => '<',
                "after" => '>',
                _ => bail!(USAGE),
            };
            let request = format!("{direction}{id}\t{anchor}");
            ensure!(dock_reply(request.as_bytes())? == "\n", "Dock 移動回覆格式不符");
            let deadline = Instant::now() + Duration::from_secs(2);
            let (left, right) = if direction == '<' { (id,anchor) } else { (anchor,id) };
            loop {
                let reply = dock_reply(&[])?;
                let apps = parse_dock_apps(&reply)?;
                if apps.windows(2).any(|pair| pair[0].id == left && pair[1].id == right) {
                    return Ok(());
                }
                ensure!(Instant::now() < deadline, "未能確認 Dock 已保存新的順序");
                std::thread::sleep(Duration::from_millis(80));
            }
        }
        _ => bail!(USAGE),
    };
    let reply = dock_reply(&[])?;
    let apps = parse_dock_apps(&reply)?;
    if json {
        println!("{}", serde_json::json!({"pinned_apps": apps}));
    } else if apps.is_empty() {
        println!("Dock 目前沒有釘選的應用程式");
    } else {
        println!("順序\t應用程式 ID\t名稱");
        for app in apps {
            println!("{}\t{}\t{}", app.position, app.id, app.name);
        }
    }
    Ok(())
}

pub(super) fn file_transfers(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法 agenticos --file-transfers [--offset 起點] [--json]\n     agenticos --file-transfers pause|resume|cancel 作業識別碼 [--json]";
    const INVALID: &str = "檔案傳輸狀態格式無效";
    const UNAVAILABLE: &str = "請從支援檔案傳輸控制的已解鎖桌面帳號執行";
    const LIMIT: u64 = 16 * 1024;
    if matches!(args,[help] if help == "--help" || help == "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    let (args, json) = match args.split_last() {
        Some((flag, rest)) if flag == "--json" => (rest,true),
        _ => (args,false),
    };
    let ordinal = |value: &str| value.parse::<u64>().ok().filter(|number| number.to_string() == value);
    let (code, number) = match args {
        [] => ('l',0),
        [flag, offset] if flag == "--offset" => ('l',ordinal(offset).context("起點無效")?),
        [action, id] => {
            let code = match action.as_str() {
                "pause" => 'h',
                "resume" => 'r',
                "cancel" => 'c',
                _ => bail!("{USAGE}"),
            };
            (code,ordinal(id).filter(|&id| id != 0).context("作業識別碼無效")?)
        }
        _ => bail!("{USAGE}"),
    };
    let channel = desktop_channel(b'g',format!("{code}\t{number}").as_bytes())
        .map_err(|(_, message)| anyhow::Error::msg(message))?;
    if code != 'l' {
        let mut reply = [0];
        channel.take(1).read_exact(&mut reply).context("桌面未確認檔案傳輸要求")?;
        let (state, label) = match (reply[0],code) {
            (b'q','h') => ("pause_requested","已送出暫停要求"),
            (b'q','r') => ("resume_requested","已送出繼續要求"),
            (b'q','c') => ("cancel_requested","已送出取消要求"),
            (b's','h') => ("paused","傳輸已暫停"),
            (b's','r') => ("running","傳輸進行中"),
            (b's','c') => ("stopping","正在取消傳輸"),
            (b't',_) => bail!("指定作業已結束或不存在，請重新查詢"),
            (b'b',_) => bail!("傳輸狀態正在切換，請重新查詢"),
            (b'n',_) => bail!("此傳輸尚未提供暫停與繼續控制"),
            (4,_) => bail!("{UNAVAILABLE}"),
            _ => bail!("桌面目前無法送出傳輸要求"),
        };
        if json { println!("{}",serde_json::json!({"id":number.to_string(),"state":state})); }
        else { println!("{number}\t{label}"); }
        return Ok(());
    }
    let mut bytes = Vec::new();
    channel.take(LIMIT+1).read_to_end(&mut bytes)?;
    ensure!(bytes != [4], "{UNAVAILABLE}");
    ensure!(bytes.len() as u64 <= LIMIT && bytes.ends_with(b"\n"), "{INVALID}");
    let payload = String::from_utf8_lossy(&bytes);
    let mut lines = payload.lines();
    let next = lines.next().and_then(|line| line.strip_prefix("v1\t")).and_then(ordinal).context(INVALID)?;
    #[derive(Serialize)]
    struct Transfer<'a> {
        id: &'a str,
        kind: &'a str,
        state: &'a str,
        pause_supported: bool,
        items_done: u64,
        items_total: u64,
        items_failed: u64,
        bytes_copied: u64,
        bytes_total: Option<u64>,
        folders: String,
    }
    let mut transfers = Vec::new();
    for line in lines {
        let fields: Vec<_> = line.splitn(10,'\t').collect();
        let [id, kind @ ("copy" | "move" | "drop"), state, pause @ ("0" | "1"),
             done, total, failed, copied, size, folders] = fields.as_slice()
        else { bail!("{INVALID}"); };
        ensure!(ordinal(id).is_some_and(|id| id != 0)
            && matches!(*state,"preparing" | "running" | "pausing" | "paused" | "resuming" |
                        "stopping" | "cancelled" | "failed" | "completed"), "{INVALID}");
        let value = |part: &str| ordinal(part).context(INVALID);
        transfers.push(Transfer {
            id, kind, state, pause_supported: *pause == "1",
            folders: folders.chars().map(|ch| if ch.is_control() { ' ' } else { ch }).collect(),
            items_done: value(done)?, items_total: value(total)?, items_failed: value(failed)?,
            bytes_copied: value(copied)?, bytes_total: Some(value(size)?).filter(|&bytes| bytes != 0),
        });
    }
    ensure!(transfers.len() <= 16 && (next == 0 || number.checked_add(transfers.len() as u64) == Some(next)),
        "{INVALID}");
    if json {
        println!("{}",serde_json::json!({"transfers":transfers,"next_offset":(next != 0).then_some(next)}));
    } else {
        for transfer in transfers {
            let state = match transfer.state {
                "preparing" => "準備中",
                "pausing" => "正在暫停",
                "paused" => "已暫停",
                "resuming" => "正在繼續",
                "stopping" => "正在取消",
                "cancelled" => "已取消",
                "completed" => "已完成",
                "failed" => "有項目未完成",
                _ => "傳輸中",
            };
            println!("{}\t{state}\t{}/{}\t{}",transfer.id,transfer.items_done,transfer.items_total,transfer.folders);
        }
        if next != 0 { println!("後續項目可用 --offset {next} 查詢"); }
    }
    Ok(())
}

pub(super) fn selected_files(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    use serde_json::json;
    const USAGE: &str = "用法  agenticos --selected-files [續讀游標] [--json]";
    const FORMAT: &str = "檔案管理員選取清單格式不符";
    let (args, machine) = match args {
        [rest @ .., flag] if flag == "--json" => (rest, true),
        other => (other, false),
    };
    let (offset, expected) = match args {
        [] => (0, None),
        [token] if token.is_empty() => (0, None),
        [token] => {
            let (hash, pos) = token.split_once(':').context(USAGE)?;
            let index = pos.parse::<usize>().context(USAGE)?;
            ensure!(hash.len() == 16 && hash.bytes().all(|b| b.is_ascii_hexdigit())
                && (1..1024).contains(&index) && index % 32 == 0, USAGE);
            (index, Some(hash))
        }
        _ => bail!(USAGE),
    };
    let (status, socket) = file_tabs_channel(&[b'q', (offset >> 8) as u8, offset as u8])?;
    ensure!(status == 0, "請在一般資料夾等候選取完成，再從第一頁讀取");
    let mut data = Vec::new();
    socket.take(16385).read_to_end(&mut data)?;
    ensure!(data.len() <= 16384 && data.pop() == Some(0), FORMAT);
    let mut fields = data.split(|&byte| byte == 0);
    let header = std::str::from_utf8(fields.next().context(FORMAT)?)?;
    let (hash, count) = header.split_once(':').context(FORMAT)?;
    ensure!(hash.len() == 16 && hash.bytes().all(|b| b.is_ascii_hexdigit()), FORMAT);
    ensure!(expected.is_none_or(|old| hash == old), "選取內容已變更，請從第一頁重新讀取");
    let total = count.parse::<usize>().context(FORMAT)?;
    ensure!(total <= 1024 && (offset == 0 || offset < total), FORMAT);
    let directory = OsStr::from_bytes(fields.next().context(FORMAT)?);
    ensure!(directory.as_bytes().starts_with(b"/") && directory.len() < 4096, FORMAT);
    let mut items = Vec::new();
    for raw in fields {
        ensure!((1..=255).contains(&raw.len()) && !raw.contains(&b'/') && raw != b"." && raw != b"..", FORMAT);
        let name = OsStr::from_bytes(raw);
        items.push(json!({"name": name.to_str(), "name_hex": super::files::hex(name)}));
    }
    ensure!(items.len() == (total - offset).min(32), FORMAT);
    let end = offset + items.len();
    let next = (end < total).then(|| format!("{hash}:{end}"));
    if machine {
        println!("{}", json!({"directory": directory.to_str(), "directory_hex": super::files::hex(directory),
            "selected_count": total, "offset": offset, "items": items, "next_cursor": next}));
    } else {
        println!("資料夾 {directory:?}，已選 {total} 項");
        for item in items {
            if let Some(name) = item["name"].as_str() { println!("{name:?}"); }
            else { println!("原始檔名 {}", item["name_hex"]); }
        }
        if let Some(cursor) = next { println!("續讀  agenticos --selected-files {cursor}"); }
    }
    Ok(())
}

pub(super) fn file_selection(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --file-selection [status | on | off | info | all | invert | clear | same-extension | same-category | same-size | larger | smaller | newer | older | same-day | same-stem | files | folders | empty-files | no-extension | today | yesterday | this-week | last-week | this-month | last-month | hidden | links | filter 條件 | filter-add 條件 | filter-remove 條件 | filter-keep 條件] [--json]";
    let (action, json) = match args {
        [action, query, rest @ ..]
            if matches!(action.as_str(), "filter" | "filter-add" | "filter-remove" | "filter-keep")
                && (rest.is_empty() || rest == ["--json"]) => {
            ensure!(query != "--json" || !rest.is_empty() || action == "filter", USAGE);
            (action.as_str(), !rest.is_empty())
        }
        [] => ("status", false),
        [option] if option=="--help" || option=="-h" => {
            println!("{USAGE}");
            return Ok(());
        }
        [option] if option=="--json" => ("status", true),
        [action] => (action.as_str(), false),
        [action, option] if option=="--json" => (action.as_str(), true),
        _ => bail!(USAGE),
    };
    let filter;
    let wire = match action {
        "status" | "on" | "off" | "info" | "all" | "invert" | "clear" => action,
        "same-extension" => "same",
        "same-category" => "kind",
        "same-size" => "size",
        "larger" => "gt",
        "smaller" => "lt",
        "newer" => "new",
        "older" => "old",
        "same-day" => "day",
        "same-stem" => "stem",
        "files" => "files",
        "folders" => "dirs",
        "empty-files" => "empty",
        "today" => "today",
        "yesterday" => "yday",
        "this-week" => "week",
        "last-week" => "pweek",
        "this-month" => "mon",
        "last-month" => "pmon",
        "hidden" => "hidden",
        "no-extension" => "noext",
        "links" => "links",
        "filter" | "filter-add" | "filter-remove" | "filter-keep" => {
            let query = args.get(1).context(USAGE)?;
            super::files::validate_selection_filter(query.as_ref()).context("請指定目前資料夾的篩選條件，例如 ext:txt size:>0B")?;
            filter = format!("{}:{query}", action.strip_prefix("filter-").unwrap_or(action));
            &filter
        }
        _ => bail!(USAGE),
    };
    let request = format!("s{wire}");
    let mut socket = desktop_channel(b'B', request.as_bytes())
        .map_err(|(_, message)| anyhow::Error::msg(message))?;
    let mut ack = [0];
    socket.read_exact(&mut ack).context("桌面未回報勾選模式狀態")?;
    ensure!(ack[0]==0, "目前的桌面或分頁無法操作勾選模式");
    const FORMAT: &str = "檔案管理員勾選模式回覆格式不符";
    let mut body = String::new();
    socket.take(33).read_to_string(&mut body)?;
    ensure!(body.len()<=32, FORMAT);
    let mut fields = body.strip_suffix('\n').context(FORMAT)?.split('\t');
    let (Some(version), Some(mode), Some(total)) =
        (fields.next(), fields.next(), fields.next()) else { bail!(FORMAT) };
    let details = !matches!(action,"status" | "on" | "off");
    let pending = match (details, version, fields.next()) {
        (false, "v1", None) | (true, "v2", Some("0")) => false,
        (true, "v2", Some("1")) => true,
        _ => bail!(FORMAT),
    };
    ensure!(fields.next().is_none(), FORMAT);
    let selection_mode = match mode { "1" => true, "0" => false, _ => bail!(FORMAT) };
    let selected_count: usize = total.parse().context(FORMAT)?;
    if json {
        let mut result = serde_json::json!({ "selection_mode": selection_mode, "selected_count": selected_count });
        if details { result["pending"] = pending.into(); }
        println!("{result}");
    } else if pending {
        println!("正在更新選取範圍，請用 --file-selection info 查詢目前狀態");
    } else {
        println!("勾選模式 {}  已選取 {selected_count} 項", if selection_mode { "開啟" } else { "關閉" });
    }
    Ok(())
}

#[derive(Serialize)]
struct BrowserStatus {
    app: Option<&'static str>,
    state: &'static str,
    url_channel: bool,
    width: Option<u16>,
    height: Option<u16>,
    #[serde(skip)]
    label: &'static str,
}

fn read_browser_status() -> anyhow::Result<BrowserStatus> {
    let socket = desktop_channel(b'u', b"status").map_err(|(_, error)| anyhow::Error::msg(error))?;
    let mut data = Vec::new();
    socket.take(10).read_to_end(&mut data)?;
    let [0, 1, service, state, channel, wh, wl, hh, hl] = data.as_slice() else {
        anyhow::bail!("無法查詢瀏覽器，請確認桌面已解鎖且支援此功能");
    };
    let invalid = || anyhow::anyhow!("瀏覽器狀態無效");
    let app = ["Chrome", "Netflix", "Spotify"].get(*service as usize).ok_or_else(invalid)?;
    let (name, label) = [
        ("closed", "已關閉"), ("starting", "啟動中"), ("streaming", "已收到畫面"),
        ("closing", "關閉中"), ("failed", "連線失敗"),
    ].get(*state as usize).ok_or_else(invalid)?;
    let w = u16::from_be_bytes([*wh, *wl]);
    let h = u16::from_be_bytes([*hh, *hl]);
    anyhow::ensure!(*channel <= 1 && (*channel == 0 || (*service == 0 && matches!(*state, 1 | 2)))
        && if *state == 2 { w > 0 && h > 0 } else { w == 0 && h == 0 }, invalid());
    Ok(BrowserStatus {
        app: (*state != 0).then_some(*app),
        state: name,
        url_channel: *channel == 1,
        width: (w > 0).then_some(w),
        height: (h > 0).then_some(h),
        label,
    })
}

pub(super) fn browser_status(args: &[String]) -> anyhow::Result<()> {
    const HELP: &str = "用法  agenticos --browser-status [--wait] [--json]\n--wait 在啟動中等待首張畫面約 5 秒。收到畫面無法確認指定網頁已載入。";
    let (mut json, mut wait) = (false, false);
    for arg in args {
        match arg.as_str() {
            "--json" if !json => json = true,
            "--wait" if !wait => wait = true,
            "--help" if args.len() == 1 => {
                println!("{HELP}");
                return Ok(());
            }
            _ => anyhow::bail!("{HELP}"),
        }
    }
    let deadline = std::time::Instant::now() + Duration::from_secs(5);
    let mut status = read_browser_status()?;
    let original = status.app;
    let mut delay = Duration::from_millis(50);
    while wait && status.state == "starting" && status.app == original {
        let remaining = deadline.saturating_duration_since(std::time::Instant::now());
        if remaining.is_zero() {
            break;
        }
        std::thread::sleep(delay.min(remaining));
        status = read_browser_status()?;
        delay = (delay * 2).min(Duration::from_millis(400));
    }
    if json {
        println!("{}", serde_json::to_string(&status)?);
    } else {
        let size = match (status.width, status.height) {
            (Some(w), Some(h)) => format!(" · {w} × {h}"),
            _ => String::new(),
        };
        println!("{} · {}{size}", status.app.unwrap_or("瀏覽器"), status.label);
    }
    Ok(())
}

// 每個節點分別傳送全部常駐區、VRAM 與 GTT 的回報數和位元組。缺值不同於零。
fn gpu_resident(record: &[u8], minor: u8, partial: bool) -> anyhow::Result<(serde_json::Value, String)> {
    let mut counts = [0u16; 3];
    let mut bytes = [0u64; 3];
    for (index, field) in record[..30].chunks_exact(10).enumerate() {
        counts[index] = u16::from_be_bytes(field[..2].try_into()?);
        bytes[index] = u64::from_be_bytes(field[2..].try_into()?);
        anyhow::ensure!(counts[index] <= counts[0] && (counts[index] > 0 || bytes[index] == 0),
            "DRM 常駐緩衝區取樣數不符");
    }
    anyhow::ensure!(counts[0] <= 256 && bytes[1].checked_add(bytes[2]).is_some_and(|v| v <= bytes[0])
        && record[30] <= 1, "DRM 常駐緩衝區回覆格式不符");
    let incomplete = partial || record[30] == 1;
    let reported = |i: usize| (counts[i] > 0).then_some(bytes[i]);
    let mib = |i| reported(i).map(|v| format!("{:.2}", v as f64 / 1048576.0))
        .unwrap_or_else(|| "—".to_owned());
    let value = serde_json::json!({
        "node":format!("renderD{minor}"), "resident_bytes":reported(0),
        "vram_bytes":reported(1), "gtt_bytes":reported(2), "reporting_clients":counts[0],
        "vram_clients":counts[1], "gtt_clients":counts[2], "partial":incomplete
    });
    let line = format!("renderD{minor} {} MiB（VRAM {}、GTT {} MiB）{}",
        mib(0), mib(1), mib(2), if incomplete { " …" } else { "" });
    Ok((value, line))
}

pub(super) fn gpu_clients(args: &[String]) -> anyhow::Result<()> {
    const HELP: &str = "用法  agenticos --gpu-clients [--json]  列出瀏覽器、顯示服務、WebView 與本機對話開啟的 DRM 繪圖節點、引擎累計時間、最近兩次取樣的每秒引擎時間、DRM 常駐緩衝區與程序常駐記憶體（RSS）及其中的匿名頁面估計量";
    match args {
        [] => (),
        [arg] if arg == "--json" => (),
        [arg] if arg == "--help" => { println!("{HELP}"); return Ok(()); }
        _ => anyhow::bail!("{HELP}"),
    }
    let mut data = Vec::new();
    let mut version = 6;
    for _ in 0..30 {
        data.clear();
        let socket = desktop_channel(b'u', match version { 6 => b"gpu6", 5 => b"gpu5", 4 => b"gpu4", _ => b"gpu3" }).map_err(|(_, e)| anyhow::Error::msg(e))?;
        socket.take(751).read_to_end(&mut data)?;
        // 舊桌面將未知的瀏覽器通道要求視為無效網址並回傳 4。
        if version > 3 && data == [4] {
            version -= 1;
            continue;
        }
        if data != [0, 2] { break; }
        std::thread::sleep(Duration::from_millis(50));
    }
    let resident = data.starts_with(&[0, 7]);
    let rates = resident || data.starts_with(&[0, 6]);
    let with_engines = rates || data.starts_with(&[0, 5]);
    let stride = if resident { 56 } else if rates { 25 } else if with_engines { 15 } else { 4 };
    anyhow::ensure!(data.len() >= 78 && (with_engines || data.starts_with(&[0, 4])) && data[2] < 16 &&
        data[3] & !data[2] == 0 && data[4] < 3 && data[5] <= 12 &&
        data.len() == 78 + stride * data[5] as usize, "請確認桌面已解鎖且支援 GPU 程序查詢");
    let (devices, records) = data[6..].split_at(4 * data[5] as usize);
    let (memory, engines) = records.split_at(72);
    let app = ["Chrome", "Netflix", "Spotify"][data[4] as usize];
    let mut clients = serde_json::Map::new();
    let mut lines = Vec::new();
    for node in devices.chunks_exact(4) {
        anyhow::ensure!(node[0] < 4 && data[2] & (1 << node[0]) != 0 && node[1] >= 128,
            "GPU 節點回覆格式不符");
    }
    for (i, (key, title)) in [("browser", app), ("browser_display", "Xvnc"),
        ("webview", "WebView"), ("chat", "本機對話")].iter().enumerate() {
        let attached = data[2] & (1 << i) != 0;
        let partial = data[3] & (1 << i) != 0;
        let record = &memory[i * 18..][..18];
        let sampled = u16::from_be_bytes(record[..2].try_into()?);
        let bytes = u64::from_be_bytes(record[2..10].try_into()?);
        let anon = u64::from_be_bytes(record[10..].try_into()?);
        anyhow::ensure!((attached || sampled == 0) && (sampled != 0 || bytes == 0)
            && anon <= bytes && sampled <= 1024, "程序記憶體回覆格式不符");
        let rss = (sampled > 0).then_some(bytes);
        let mut nodes = Vec::new();
        let mut counters = Vec::new();
        let mut times = Vec::new();
        let mut buffers = Vec::new();
        let mut usage_lines = Vec::new();
        for (n, node) in devices.chunks_exact(4).enumerate().filter(|(_, node)| node[0] as usize == i) {
            let vendor = match u16::from_be_bytes([node[2], node[3]]) {
                0x1002 => "AMD", 0x10de => "NVIDIA", 0x8086 => "Intel",
                0x1af4 => "Virtio", _ => "unknown",
            };
            nodes.push(format!("{vendor} renderD{}", node[1]));
            if with_engines {
                let record = &engines[n * (stride - 4)..][..stride - 4];
                let count = u16::from_be_bytes(record[..2].try_into()?);
                let total = u64::from_be_bytes(record[2..10].try_into()?);
                anyhow::ensure!(count <= 256 && (count > 0 || total == 0) && record[10] <= 1,
                    "GPU 引擎回覆格式不符");
                let elapsed = (count > 0).then_some(total);
                let incomplete = record[10] != 0 || partial;
                let mut counter = serde_json::json!({
                    "node":format!("renderD{}", node[1]), "engine_time_ns":elapsed,
                    "reporting_clients":count, "partial":incomplete
                });
                let mut recent = String::new();
                if rates {
                    let ms = u16::from_be_bytes(record[11..13].try_into()?);
                    let delta = u64::from_be_bytes(record[13..21].try_into()?);
                    anyhow::ensure!((ms == 0 && delta == 0) ||
                        ((1000..=5000).contains(&ms) && count > 0 && delta <= total),
                        "GPU 引擎取樣區間不符");
                    let rate = (ms > 0).then(|| delta as f64 / (ms as f64 * 1000.0));
                    counter["interval_ms"] = serde_json::json!((ms > 0).then_some(ms));
                    counter["engine_ms_per_second"] = serde_json::json!(rate);
                    if let Some(value) = rate {
                        recent = format!("（最近 {ms} ms 平均 {value:.2} ms/s）");
                    }
                }
                if resident {
                    let (item, description) = gpu_resident(&record[21..], node[1], partial)?;
                    buffers.push(item);
                    if args.is_empty() { usage_lines.push(description); }
                }
                counters.push(counter);
                let duration = elapsed.map(|ns| format!("{:.3} ms", ns as f64 / 1e6))
                    .unwrap_or_else(|| "未知".to_owned());
                times.push(format!("renderD{} {duration}{recent}{}", node[1], if incomplete { " …" } else { "" }));
            }
        }
        let label = if !attached { "未連接".to_owned() }
            else if nodes.is_empty() { "未觀察到節點".to_owned() } else { nodes.join("、") };
        let usage = rss.map(|n| format!(" · RSS {:.1} MiB，其中匿名頁面 {:.1} MiB（{sampled} 個程序）",
            n as f64 / 1048576.0, anon as f64 / 1048576.0))
            .unwrap_or_default();
        lines.push(format!("{title} · {label}{usage}{}", if partial { "（資料不完整）" } else { "" }));
        if args.is_empty() && !times.is_empty() {
            lines.push(format!("  引擎累計時間 · {}", times.join("、")));
        }
        if !usage_lines.is_empty() {
            lines.push(format!("  DRM 常駐緩衝區 · {}", usage_lines.join("、")));
        }
        let mut client = serde_json::json!({
            "attached":attached, "partial":partial, "nodes":nodes,
            "rss_bytes":rss, "rss_anon_bytes":(sampled > 0).then_some(anon), "rss_processes":sampled
        });
        if with_engines {
            client["engine_times"] = serde_json::Value::Array(counters);
        }
        if resident {
            client["buffer_memory"] = serde_json::Value::Array(buffers);
        }
        clients.insert((*key).into(), client);
    }
    if args.is_empty() {
        println!("{}\nRSS 為程序常駐記憶體加總，共享頁面可能重複計入。匿名頁面為估計值。DRM 常駐量含 VRAM 與 GTT 等區域，不同用戶端可能共用緩衝區，不能與 RSS 相加或推算全卡用量。引擎時間為現存客戶端累計值，可能重疊或隨程序退出下降，不能直接換算為使用率。每秒引擎時間需在 1 至 5 秒內兩次取樣，且回報客戶端相同。省略號表示只含部分資料。",lines.join("\n"));
    } else {
        println!("{}",serde_json::json!({"browser_app":(data[2]&1!=0).then_some(app),"clients":clients}));
    }
    Ok(())
}

// 只有桌面明確表示不支援時才嘗試舊協定，避免把短封包解讀成較舊的統計。
fn read_render_counters<const N: usize>(
    requests: &[(&[u8], u8, usize)],
) -> anyhow::Result<Option<([u64; N], u8)>> {
    for &(name, version, count) in requests {
        let socket = desktop_channel(b'u', name).map_err(|(_, e)| anyhow::Error::msg(e))?;
        let mut data = Vec::new();
        let size = 2 + 8 * count;
        socket.take(size as u64 + 1).read_to_end(&mut data)?;
        if data == [4] { continue; }
        anyhow::ensure!(data.len() == size && data.starts_with(&[0, version]) && count <= N,
            "請確認桌面已解鎖且支援畫格取樣");
        let mut values = [0; N];
        for (value, bytes) in values.iter_mut().zip(data[2..].chunks_exact(8)) {
            *value = u64::from_be_bytes(bytes.try_into()?);
        }
        return Ok(Some((values, version)));
    }
    Ok(None)
}

#[derive(Clone, Copy)]
struct CanvasMemory {
    hidden: u64,
    reclaimed: u64,
}

impl CanvasMemory {
    fn checked(hidden: u64, reclaimed: u64, retained: u64) -> anyhow::Result<Self> {
        anyhow::ensure!(hidden % 4 == 0 && reclaimed % 4096 == 0 && reclaimed <= hidden
            && hidden - reclaimed <= retained, "背景畫布容量不符");
        Ok(Self { hidden, reclaimed })
    }

    fn reclaimed_bps(self) -> Option<u64> {
        let hidden = u128::from(self.hidden);
        (hidden != 0).then(|| ((u128::from(self.reclaimed) * 10_000 + hidden / 2) / hidden) as u64)
    }

    // 這是起訖當下尚未還原的頁面容量。切回前景會下降，不能用累計值相減。
    fn report(first: Option<Self>, last: Option<Self>, report: &mut serde_json::Value, text: bool) -> anyhow::Result<()> {
        let (a, b) = match (first, last) {
            (Some(a), Some(b)) => (a, b),
            (None, None) => return Ok(()),
            _ => anyhow::bail!("桌面工作階段已變更，請重新取樣"),
        };
        for (suffix, sample) in [("start", a), ("end", b)] {
            report[format!("hidden_canvas_bytes_{suffix}")] = sample.hidden.into();
            report[format!("reclaimed_canvas_bytes_{suffix}")] = sample.reclaimed.into();
            report[format!("retained_canvas_bytes_{suffix}")] = (sample.hidden - sample.reclaimed).into();
            report[format!("reclaimed_canvas_bps_{suffix}")] = sample.reclaimed_bps().into();
        }
        if text {
            let describe = |s: Self| match s.reclaimed_bps() {
                Some(rate) => format!("{} / {} B（{}.{:02}%），保留 {} B",
                    s.reclaimed, s.hidden, rate / 100, rate % 100, s.hidden - s.reclaimed),
                None => "無背景原始畫布".to_owned(),
            };
            println!("背景原始畫布（已回收 / 容量）  {} → {}", describe(a), describe(b));
        }
        Ok(())
    }
}

// 累計計數跨視窗保留。取樣期間關閉視窗也不會遺失已接收的畫格。
struct WebviewSample {
    fields: [u64; 13],
    transfer: Option<[u64; 3]>,
    canvas: Option<CanvasMemory>,
}

fn webview_counters() -> anyhow::Result<WebviewSample> {
    let (values, version) = read_render_counters::<18>(&[
        (b"webperf3", 3, 18), (b"webperf2", 2, 16), (b"webperf", 1, 13),
    ])?.ok_or_else(|| anyhow::anyhow!("請確認桌面已解鎖且支援 WebView 取樣"))?;
    anyhow::ensure!(values[3] <= values[2] && values[4] <= values[2], "WebView 取樣格式不符");
    Ok(WebviewSample {
        fields: values[..13].try_into()?,
        transfer: (version >= 2).then_some([values[13], values[14], values[15]]),
        canvas: if version >= 3 {
            Some(CanvasMemory::checked(values[16], values[17], values[5])?)
        } else { None },
    })
}

pub(super) fn webview_performance(args: &[String]) -> anyhow::Result<()> {
    const HELP: &str = "用法  agenticos --webview-performance [--json]  取樣一秒的 WebView 畫格傳輸，非螢幕 FPS";
    match args {
        [] => (),
        [arg] if arg == "--json" => (),
        [arg] if arg == "--help" => { println!("{HELP}"); return Ok(()); }
        _ => anyhow::bail!("{HELP}"),
    }
    let start = webview_counters()?;
    std::thread::sleep(Duration::from_secs(1));
    let end = webview_counters()?;
    let report = webview_report(start, end, args.is_empty())?;
    if !args.is_empty() { println!("{report}"); }
    Ok(())
}

fn webview_report(first: WebviewSample, last: WebviewSample, text: bool) -> anyhow::Result<serde_json::Value> {
    let (start, end) = (first.fields, last.fields);
    anyhow::ensure!(start[0] == end[0] && end[1] > start[1] &&
        (6..13).all(|i| end[i] >= start[i]), "桌面工作階段已變更，請重新取樣");
    let elapsed = end[1] - start[1];
    let [_, _, attached, visible, dma_active, buffers, ..] = end;
    let delta = |i: usize| end[i] - start[i];
    let [dma, refused, raw, rle, patches, unchanged, bytes] = [6,7,8,9,10,11,12].map(delta);
    if text {
        println!("WebView · {elapsed} ms · 已連接 {attached} · 可見 {visible} · DMA-BUF {dma_active}\n匯入 {dma} · 拒絕 {refused} · 原始 {raw} · 色段 {rle} · 差分 {patches} · 軟體畫格未變 {unchanged}\n軟體畫格傳輸 {bytes} B · 目前解碼緩衝區 {buffers} B");
    }
    let mut report = serde_json::json!({
            "elapsed_ms":elapsed, "attached_end":attached, "visible_end":visible,
            "dma_active_end":dma_active, "decode_buffer_bytes_end":buffers,
            "dma_imports":dma, "dma_rejections":refused, "raw_frames":raw,
            "rle_frames":rle, "delta_frames":patches, "unchanged_cpu_frames":unchanged,
            "cpu_payload_bytes":bytes
    });
    match (first.transfer, last.transfer) {
        (Some(a), Some(b)) => {
            anyhow::ensure!((0..3).all(|i| b[i] >= a[i]), "桌面工作階段已變更，請重新取樣");
            let [canvas, rows, payload] = [0,1,2].map(|i| b[i] - a[i]);
            anyhow::ensure!(canvas >= bytes && rows <= patches && payload <= bytes,
                "WebView 畫格統計不符");
            report["cpu_full_frame_bytes"] = canvas.into();
            report["cpu_saved_bytes"] = (canvas - bytes).into();
            report["row_delta_frames"] = rows.into();
            report["row_delta_bytes"] = payload.into();
            if text {
                println!("跨列差分 {rows} 幀 · {payload} B · 同批軟體畫格完整傳輸 {canvas} B · 少傳 {} B", canvas - bytes);
            }
        }
        (None, None) => {}
        _ => anyhow::bail!("桌面工作階段已變更，請重新取樣"),
    }
    CanvasMemory::report(first.canvas, last.canvas, &mut report, text)?;
    Ok(report)
}

// 兩次短查詢之間由 CLI 等待，避免占用桌面事件迴圈。
struct BrowserSample {
    fields: [u64; 11],
    canvas: Option<CanvasMemory>,
}

fn browser_counters() -> anyhow::Result<Option<BrowserSample>> {
    let Some((values, version)) = read_render_counters::<13>(&[
        (b"perf3", 3, 13), (b"perf2", 2, 11),
    ])? else { return Ok(None); };
    const LIMIT: u64 = 1920 * 1200 * 4;
    anyhow::ensure!(values[0] <= 2 && values[3] <= 1 &&
        values[8..11].iter().all(|n| *n <= LIMIT && n % 4 == 0), "瀏覽器取樣格式不符");
    let canvas = if version >= 3 {
        let c = CanvasMemory::checked(values[11], values[12], values[8])?;
        anyhow::ensure!(c.hidden <= LIMIT &&
            if values[3] == 0 { c.hidden > 0 && c.hidden - c.reclaimed == values[8] }
            else { c.hidden == 0 && values[8] > 0 }, "瀏覽器背景畫布容量不符");
        Some(c)
    } else {
        anyhow::ensure!(values[8] > 0, "瀏覽器取樣格式不符");
        None
    };
    Ok(Some(BrowserSample { fields: values[..11].try_into()?, canvas }))
}

pub(super) fn browser_performance(args: &[String]) -> anyhow::Result<()> {
    const HELP: &str = "用法  agenticos --browser-performance [--json]  取樣一秒的影像更新、桌面重繪通知及接收端緩衝區容量，非螢幕 FPS";
    let json = match args {
        [] => false,
        [flag] if flag == "--json" => true,
        [flag] if flag == "--help" => {
            println!("{HELP}");
            return Ok(());
        }
        _ => anyhow::bail!("{HELP}"),
    };
    let start = browser_counters()?.ok_or_else(|| anyhow::anyhow!("請先開啟瀏覽器並等候首張畫面"))?;
    std::thread::sleep(Duration::from_secs(1));
    let end = browser_counters()?.ok_or_else(|| anyhow::anyhow!("請先開啟瀏覽器並等候首張畫面"))?;
    let report = browser_report(start, end, !json)?;
    if json { println!("{report}"); }
    Ok(())
}

fn browser_report(first: BrowserSample, last: BrowserSample, text: bool) -> anyhow::Result<serde_json::Value> {
    let (start, end) = (first.fields, last.fields);
    anyhow::ensure!(start[..2] == end[..2] && end[2] > start[2]
        && (4..8).all(|i| end[i] >= start[i]), "瀏覽器工作階段已變更，請重新取樣");
    let app = ["Chrome", "Netflix", "Spotify"][end[0] as usize];
    let elapsed = end[2] - start[2];
    let batches = end[4] - start[4];
    let rectangles = end[5] - start[5];
    let pixels = end[6] - start[6];
    let redraws = end[7] - start[7];
    if text {
        let visibility = match (start[3], end[3]) {
            (0, 0) => "起訖皆隱藏",
            (1, 1) => "起訖皆可見",
            _ => "可見狀態變更",
        };
        println!("{app} · {elapsed} ms · {visibility}\n影像更新 {batches} 批 · {rectangles} 個矩形 · {pixels} 像素 · 桌面處理重繪通知 {redraws} 次");
        let mib = |v: u64| v as f64 / 1048576.0;
        println!("接收端緩衝區（MiB）  畫布 {:.2} → {:.2} · 前幀 {:.2} → {:.2} · 解碼暫存 {:.2} → {:.2}",
            mib(start[8]), mib(end[8]), mib(start[9]), mib(end[9]), mib(start[10]), mib(end[10]));
    }
    let mut report = serde_json::json!({
            "app": app, "elapsed_ms": elapsed,
            "visible_start": start[3] == 1, "visible_end": end[3] == 1,
            "update_batches": batches, "rectangles": rectangles,
            "updated_pixels": pixels, "redraw_notifications": redraws,
            "frame_buffer_bytes_start": start[8], "frame_buffer_bytes_end": end[8],
            "previous_frame_bytes_start": start[9], "previous_frame_bytes_end": end[9],
            "scratch_bytes_start": start[10], "scratch_bytes_end": end[10]
    });
    CanvasMemory::report(first.canvas, last.canvas, &mut report, text)?;
    Ok(report)
}

// 兩組計數共用等待時間，依各自的單調時鐘計算區間，不跨工作階段相減。
pub(super) fn render_performance(args: &[String]) -> anyhow::Result<()> {
    const HELP: &str = "用法  agenticos --render-performance [--json]  同時取樣 WebView 與瀏覽器一秒的畫格傳輸及緩衝區";
    let text = match args {
        [] => true,
        [flag] if flag == "--json" => false,
        [flag] if flag == "--help" => { println!("{HELP}"); return Ok(()); }
        _ => anyhow::bail!("{HELP}"),
    };
    let web_start = webview_counters()?;
    let browser_start = browser_counters()?;
    std::thread::sleep(Duration::from_secs(1));
    let browser_end = browser_counters()?;
    let web_end = webview_counters()?;
    let webview = webview_report(web_start, web_end, text)?;
    let (state, browser) = match (browser_start, browser_end) {
        (Some(a), Some(b)) if a.fields[..2] == b.fields[..2] => ("sampled", Some(browser_report(a, b, text)?)),
        (None, None) => ("unavailable", None),
        _ => ("changed", None),
    };
    if text {
        if browser.is_none() {
            println!("{}", if state == "changed" { "瀏覽器工作階段已變更，請重新取樣" } else { "瀏覽器尚無可取樣的畫面" });
        }
    } else {
        println!("{}", serde_json::json!({"webview":webview,"browser_state":state,"browser":browser}));
    }
    Ok(())
}

fn browser_url(raw: &str) -> anyhow::Result<Url> {
    let invalid = "請提供單一完整的 HTTP 或 HTTPS 網址，長度上限 4095 位元組，請勿夾帶帳號或密碼";
    anyhow::ensure!(raw.len() <= 4095 && !raw.contains(['\\', ' '])
        && !raw.chars().any(char::is_control) && raw.trim() == raw, invalid);
    let url = Url::parse(raw).map_err(|_| anyhow::anyhow!(invalid))?;
    anyhow::ensure!(matches!(url.scheme(), "https" | "http") && url.has_host()
        && raw.get(url.scheme().len()..).is_some_and(|tail| tail.starts_with("://") && !tail.starts_with(":///"))
        && url.username().is_empty() && url.password().is_none() && url.as_str().len() <= 4095, invalid);
    Ok(url)
}

pub(super) fn browser_open(args: &[String]) -> anyhow::Result<()> {
    const HELP: &str = "用法  agenticos --browser-open 網址 | --stdin | --tabs\n--tabs 從標準輸入讀取，每行一個 HTTP 或 HTTPS 網址，最多 16 筆、共 16384 位元組。accepted 只表示桌面已受理。";
    let mut input = String::new();
    let [arg] = args else { anyhow::bail!("{HELP}") };
    let raw = match arg.as_str() {
        "--help" => {
            println!("{HELP}");
            return Ok(());
        }
        "--tabs" => {
            io::stdin().take(16385).read_to_string(&mut input)?;
            anyhow::ensure!(input.len() <= 16384, "整批網址超過 16384 位元組");
            &input
        }
        "--stdin" => {
            io::stdin().take(4098).read_to_string(&mut input)?;
            input.strip_suffix("\r\n").or_else(|| input.strip_suffix('\n')).unwrap_or(&input)
        }
        other => other,
    };
    if arg == "--tabs" {
        let urls = raw.lines().map(browser_url).collect::<anyhow::Result<Vec<_>>>()?;
        anyhow::ensure!((1..=16).contains(&urls.len()), "每批限 1 至 16 個網址");
        // 整批檢查完才送出。桌面逐筆回覆，遇到拒絕就停，避免重試已開啟的分頁。
        let mut accepted = 0;
        for url in &urls {
            if desktop_request(b'u', url.as_str().as_bytes()).is_err() {
                break;
            }
            accepted += 1;
        }
        println!("{}", serde_json::json!({
            "accepted": accepted == urls.len(), "accepted_count": accepted, "requested": urls.len()
        }));
        return Ok(());
    }
    let url = browser_url(raw)?;
    desktop_request(b'u', url.as_str().as_bytes()).map_err(|(_, detail)| anyhow::anyhow!(detail))?;
    println!("{}", serde_json::json!({"accepted":true}));
    Ok(())
}

pub(super) fn clipboard_history(args: &[String]) -> anyhow::Result<()> {
    use agenticos::desktop::desktop_controls::{CLIPBOARD_PAUSES, CLIPBOARD_VIEWS, ClipboardHistoryStatus, clipboard_separator};
    const USAGE: &str = "用法  agenticos --clipboard-history [all | pinned | unpinned] [--separator line|paragraph|tab|space|comma|none]
      agenticos --clipboard-history clear | clear-unpinned
      agenticos --clipboard-history pause [manual | 5m | 15m | 60m] [--json]
      agenticos --clipboard-history resume [--json]
      agenticos --clipboard-history status [--json]
指定分隔方式只會開啟視窗。按 F8 勾選，F9 切換分隔方式，Shift+F8 反轉順序，Enter 複製。
暫停時保留原記錄和一般複製貼上，預設手動恢復。F5 暫停或恢復，Shift+F5 輪切時長。
查詢只顯示狀態、剩餘時間、筆數與容量上限。暫停及恢復都不會啟用已關閉的記錄。";
    let args: Vec<_> = args.iter().map(String::as_str).collect();
    let prepared;
    let action = match args.as_slice() {
        ["--help"] => { println!("{USAGE}"); return Ok(()); }
        [] => "",
        [action] if CLIPBOARD_VIEWS.contains(action) || matches!(*action, "clear" | "clear-unpinned") => *action,
        [prefix @ .., "--separator", separator] => {
            let scope = match prefix {
                [] => "all",
                [scope] if CLIPBOARD_VIEWS.contains(scope) => *scope,
                _ => anyhow::bail!("{USAGE}"),
            };
            clipboard_separator(separator)?;
            prepared = format!("{scope}\t{separator}");
            &prepared
        }
        ["status" | "pause" | "resume", ..] => {
            let json = args.last() == Some(&"--json");
            let command = &args[..args.len() - usize::from(json)];
            let request = match command {
                ["status"] => "status2".to_owned(),
                ["resume"] => "resume".to_owned(),
                ["pause"] => "pause:manual".to_owned(),
                ["pause", duration] if CLIPBOARD_PAUSES.contains(duration) => format!("pause:{duration}"),
                _ => anyhow::bail!("{USAGE}"),
            };
            let exchange = |action: &str| -> anyhow::Result<Vec<u8>> {
                let socket = desktop_channel(b'c', action.as_bytes())
                    .map_err(|(_, error)| anyhow::Error::msg(error))?;
                let mut data = Vec::new();
                socket.take(10).read_to_end(&mut data)?;
                Ok(data)
            };
            let mut data = exchange(&request)?;
            // 只有明確拒絕新版唯讀要求時才改查舊版。變更命令一律不重送。
            if request == "status2" && data == [4] {
                data = exchange("status")?;
            }
            anyhow::ensure!(data.len() > 1, "無法取得記錄狀態，請確認桌面已解鎖、已開啟記錄並支援此操作");
            let status = ClipboardHistoryStatus::decode(&data)?;
            if request != "status2" {
                anyhow::ensure!(data[1] == 2 && status.enabled && status.pause == request.strip_prefix("pause:"),
                    "記錄狀態與要求不符，請先查詢狀態");
            }
            if json {
                println!("{}", serde_json::to_string(&status)?);
            } else {
                let state = if !status.enabled { "已關閉".into() }
                    else if let Some(s) = status.remaining_seconds { format!("已暫停 · 剩餘 {}:{:02}", s/60, s%60) }
                    else if status.paused { "已暫停 · 等候手動恢復".into() }
                    else { "已啟用".into() };
                println!("剪貼簿記錄{state} · {} / {} 筆 · 已釘選 {} 筆", status.count, status.limit, status.pinned);
            }
            return Ok(());
        }
        _ => anyhow::bail!("{USAGE}"),
    };
    desktop_request(b'c', action.as_bytes()).map_err(|(_, error)| anyhow::Error::msg(error))
}
pub(super) fn show_recent_files() -> anyhow::Result<()> {
    desktop_request(b'R', &[]).map_err(|(_, error)| anyhow::Error::msg(error))
}
pub(super) fn print_center(args: &[OsString]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法 agenticos --print open [[--] 路徑]";
    let path = match args {
        [] => None,
        [flag] if flag == "--help" => {
            println!("{USAGE}");
            return Ok(());
        }
        [separator, path] if separator == "--" => Some(path),
        [path] if path != "--" => Some(path),
        _ => bail!("{USAGE}"),
    };
    let path = if let Some(path) = path {
        let path = super::files::reveal_path(Path::new(path)).context("無法解析列印檔案的路徑")?;
        let metadata = fs::metadata(&path).context("無法讀取列印檔案")?;
        ensure!(metadata.is_file(), "請選擇一般檔案");
        path
    } else {
        std::path::PathBuf::new()
    };
    desktop_request(b'H', path.as_os_str().as_bytes())
        .map_err(|(_, error)| anyhow::Error::msg(error))
}
pub(super) fn character_view() -> anyhow::Result<()> {
    desktop_request(b'G', &[]).map_err(|(_, error)| anyhow::Error::msg(error))
}
pub(super) fn calculator() -> anyhow::Result<()> {
    desktop_request(b'C', &[]).map_err(|(_, error)| anyhow::Error::msg(error))
}
pub(super) fn mail(args: &[OsString]) -> anyhow::Result<()> {
    const USAGE: &str = "用法  agenticos --mail [--compose]\n  --compose 從標準輸入讀取 JSON 草稿（to、cc、subject、body）。收件者及副本以逗號分隔，合計最多 20 個不重複地址。密件副本請在郵件視窗填入，確認後才會寄送。";
    if matches!(args,[arg] if arg=="--compose") {
        use serde_json::json;
        let mut raw = String::new();
        io::stdin().lock().take(32769).read_to_string(&mut raw)?;
        let uri = agenticos::workspace::mailto::link(&raw)?;
        let response = match request_with_ack(b'l',uri.as_bytes()) {
            Ok(()) => json!({"desktop_acknowledged":true,"sent":false,
                "hint":"桌面已接受開啟草稿要求，可能仍需解鎖或確認捨棄舊稿，請在郵件視窗核對。"}),
            Err(RequestFailure::Before(..)) => json!({"error":"desktop_mail_unavailable",
                "execution_state":"not_dispatched","dispatched":false,"sent":false}),
            Err(RequestFailure::Rejected(..)) => json!({"error":"desktop_mail_rejected",
                "execution_state":"rejected","sent":false}),
            Err(RequestFailure::Unconfirmed(_)) => json!({"error":"desktop_mail_request_unconfirmed",
                "execution_state":"outcome_unknown","sent":false,"hint":"請先檢查郵件視窗，不要自動重送。"}),
        };
        println!("{response}");
        return Ok(());
    }
    if matches!(args, [arg] if arg == "--help" || arg == "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    anyhow::ensure!(args.is_empty(), "{USAGE}");
    desktop_request(b'l', &[]).map_err(|(_, error)| anyhow::Error::msg(error))
}
pub(super) fn streaming(service: &str, args: &[OsString]) -> anyhow::Result<()> {
    let usage = format!("用法  agenticos {service}");
    if matches!(args, [arg] if arg == "--help" || arg == "-h") {
        println!("{usage}");
        return Ok(());
    }
    anyhow::ensure!(args.is_empty(), "{usage}");
    desktop_request(b'o', if service == "--spotify" { b"spotify" } else { b"" }).map_err(|(status, error)| {
        anyhow::Error::msg(if status == 3 { "影音 WebView 套件未安裝或圖形桌面未就緒".into() } else { error })
    })
}

pub(super) fn color_meter(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --color-meter [--json | --open]\n  --open 開啟原生取色器。省略參數會讀取已確認的 HEX 色值。";
    let json = match args {
        [] => false,
        [mode] if mode == "--json" => true,
        [mode] if mode == "--open" => {
            return desktop_request(b'q', &[]).map_err(|(_, error)| anyhow::Error::msg(error));
        }
        [mode] if mode == "--help" || mode == "-h" => {
            println!("{USAGE}");
            return Ok(());
        }
        _ => bail!("{USAGE}"),
    };
    let channel = desktop_channel(b'Q', &[]).map_err(|(_, error)| anyhow::Error::msg(error))?;
    let mut reply = String::new();
    channel.take(73).read_to_string(&mut reply)?;
    let reply = reply.strip_prefix('\0').context("桌面目前無法提供色值")?;
    const INVALID: &str = "桌面的色值回覆格式不符";
    let line = reply.strip_suffix('\n').context(INVALID)?;
    if line == "E\tempty" {
        bail!("目前沒有已選取的色值。請從螢幕取色器確認取色。");
    }
    let mut fields = line.split('\t');
    let (Some("v1"), Some(x), Some(y), Some(hex), None) = (
        fields.next(), fields.next(), fields.next(), fields.next(), fields.next()
    ) else {
        bail!("{INVALID}");
    };
    ensure!(hex.len() == 6 && hex.bytes().all(|b| b.is_ascii_hexdigit()), "{INVALID}");
    let color = u32::from_str_radix(hex,16).context(INVALID)?;
    let hex = format!("#{color:06X}");
    let x = x.parse::<u32>().context(INVALID)?;
    let y = y.parse::<u32>().context(INVALID)?;
    if json {
        println!("{}", serde_json::json!({
            "x":x, "y":y, "hex":hex,
            "rgb":{"r":color>>16, "g":(color>>8)&255, "b":color&255}
        }));
    } else {
        println!("{hex}");
    }
    Ok(())
}

fn read_plan_text(value: &str) -> anyhow::Result<String> {
    use agenticos::plans::{PLAN_TEXT_LIMIT, plan_text};
    use anyhow::{Context, ensure};
    let mut input = String::new();
    let value = if value == "--stdin" {
        io::stdin()
            .take((PLAN_TEXT_LIMIT + 3) as u64)
            .read_to_string(&mut input)
            .context("無法讀取 UTF-8 計畫文字")?;
        ensure!(input.len() <= PLAN_TEXT_LIMIT + 2, "計畫文字過長");
        input.as_str()
    } else {
        value
    };
    Ok(plan_text(value)
        .with_context(|| format!("計畫文字須有效且非空白，最多 {PLAN_TEXT_LIMIT} 個 UTF-8 位元組"))?
        .to_owned())
}

pub(super) fn reply_question(args: &[String]) -> anyhow::Result<()> {
    use agenticos::wire::{REPLY_TEXT_LIMIT, valid_reply_instruction};
    use anyhow::{Context, bail, ensure};
    use base64::{Engine, engine::general_purpose::STANDARD};
    use zeroize::Zeroizing;

    const USAGE: &str = "用法  agenticos --reply-question [--json]\n\
          agenticos --reply-question --show [--json]\n\
          agenticos --reply-question 問題識別碼 --choice 序號 [--json]\n\
          agenticos --reply-question 問題識別碼 --stdin|--skip [--json]";
    if matches!(args, [help] if help == "--help" || help == "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    let (args, json) = match args.split_last() {
        Some((flag, rest)) if flag == "--json" => (rest, true),
        _ => (args, false),
    };
    let showing = matches!(args, [flag] if flag == "--show");
    let valid_id = |value: &str| value.parse::<u64>().is_ok_and(|id| id.to_string() == value);
    let command = Zeroizing::new(match args {
        [] => String::new(),
        [_] if showing => "show".into(),
        [id, flag, choice] if valid_id(id) && flag == "--choice" => {
            let index = choice.parse::<u8>().context("選項序號須介於 1 至 4")?;
            ensure!((1..=4).contains(&index), "選項序號須介於 1 至 4");
            format!("{id}\tchoice\t{}",index-1)
        }
        [id, flag] if valid_id(id) && flag == "--skip" => format!("{id}\tskip"),
        [id, flag] if valid_id(id) && flag == "--stdin" => {
            let mut input = Zeroizing::new(String::new());
            io::stdin().take((REPLY_TEXT_LIMIT+3) as u64)
                .read_to_string(&mut input).context("無法讀取 UTF-8 回答")?;
            let text = input.trim();
            ensure!(input.len() <= REPLY_TEXT_LIMIT+2 && valid_reply_instruction(text),
                "回答須為非空白文字，最多 {REPLY_TEXT_LIMIT} 個 UTF-8 位元組");
            let mut encoded = format!("{id}\tbase64\t");
            STANDARD.encode_string(text,&mut encoded);
            encoded
        }
        _ => bail!("{USAGE}"),
    });
    let channel = desktop_channel(b'A', command.as_bytes()).map_err(|(_, error)| anyhow::Error::msg(error))?;
    let mut reply = String::new();
    let unconfirmed = "服務尚未確認已保存回答，請用 --reply-question 或 --reply-status 查詢";
    channel.take(1101).read_to_string(&mut reply).context(if args.is_empty() {
        "無法讀取目前的 Agent 提問"
    } else if showing {
        "桌面尚未確認已開啟提問"
    } else { unconfirmed })?;
    if args.is_empty() {
        if reply == "n" {
            if json { println!("{}", serde_json::json!({"state":"idle"})); }
            else { println!("目前沒有等待回答的 Agent 提問"); }
            return Ok(());
        }
        let mut fields = reply.split('\t');
        if let (Some("s"), Some(state @ ("waiting" | "submitting")), Some(id), Some(prompt)) =
            (fields.next(), fields.next(), fields.next(), fields.next())
        {
            let options: Vec<_> = fields.collect();
            ensure!(valid_id(id) && !prompt.is_empty() && prompt.len() <= 384 && !prompt.chars().any(char::is_control)
                && options.len() <= 4 && options.iter().all(|text| !text.is_empty() && text.len() <= 160
                    && !text.chars().any(char::is_control)), "桌面的提問格式不符");
            if json {
                println!("{}", serde_json::json!({"id":id, "state":state, "prompt":prompt, "options":options}));
            } else {
                println!("{id}\t{prompt}");
                for (index, option) in options.iter().enumerate() { println!("{}. {option}",index+1); }
                if state == "submitting" { println!("正在保存回答"); }
            }
            return Ok(());
        }
    } else if reply == "s" {
        if showing {
            if json { println!("{}", serde_json::json!({"state":"shown"})); }
            else { println!("已開啟 Agent 提問"); }
        } else if json { println!("{}", serde_json::json!({"id":args[0], "state":"saved"})); }
        else { println!("已保存回答\t{}",args[0]); }
        return Ok(());
    }
    let message = match reply.as_str() {
        "t" if showing => "目前沒有可重新開啟的 Agent 提問",
        "t" => "這個提問已失效，請重新查詢目前的 Agent 提問",
        "b" => "正在保存另一個回答，請查詢目前的 Agent 提問",
        "a" => "回答格式不符或選項不存在",
        "\x04" => "請從已解鎖且可操作的桌面帳號執行",
        _ if showing => "桌面未確認已開啟 Agent 提問",
        _ if args.is_empty() => "桌面目前無法提供 Agent 提問",
        _ => unconfirmed,
    };
    bail!("{message}")
}

pub(super) fn reply_activity(args: &[String], stop: bool) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const STATUS: &str = "用法 agenticos --reply-live [--json]";
    const STOP: &str = "用法 agenticos --reply-stop 執行識別碼 [--json]";
    let usage = if stop { STOP } else { STATUS };
    if matches!(args, [help] if help == "--help" || help == "-h") {
        println!("{usage}");
        return Ok(());
    }
    let (args, json) = match args.split_last() {
        Some((flag, rest)) if flag == "--json" => (rest, true),
        _ => (args, false),
    };
    let uuid = |value: &str| uuid::Uuid::parse_str(value).is_ok_and(|id| id.to_string() == value);
    let target = match (stop, args) {
        (false, []) => "",
        (true, [run]) if uuid(run) => run,
        _ => bail!("{usage}"),
    };
    let read_reply = |request: &str| -> anyhow::Result<String> {
        let channel = desktop_channel(b'Y', request.as_bytes()).map_err(|(_, error)| anyhow::Error::msg(error))?;
        let mut reply = String::new();
        channel.take(513).read_to_string(&mut reply).context("桌面未確認要求，請用 --reply-live 查詢")?;
        Ok(reply)
    };
    let mut reply = read_reply(if stop { target } else { "v2" })?;
    if !stop && reply == "\x04" { reply = read_reply("")?; }
    if reply == "\x04" {
        bail!("請從已解鎖且可操作的桌面帳號執行，並確認桌面已連線");
    }
    if stop {
        match reply.as_str() {
            "s" if json => println!("{}", serde_json::json!({"run_id":target,"state":"stop_requested"})),
            "s" => println!("已送出停止要求\t{target}"),
            "t" => bail!("指定回覆已結束或已切換，請用 --reply-live 查詢"),
            _ => bail!("桌面未確認停止要求，請用 --reply-live 查詢"),
        }
        return Ok(());
    }
    if reply == "n" {
        if json { println!("{}", serde_json::json!({"state":"idle","tools":[]})); }
        else { println!("目前沒有執行中的前景回覆"); }
        return Ok(());
    }
    if reply == "u" {
        bail!("目前的 Agent 服務尚未提供即時回覆識別碼");
    }
    const INVALID: &str = "桌面回報的即時回覆格式無效";
    ensure!(reply.len() <= 512 && reply.ends_with('\n'), "{INVALID}");
    let mut lines = reply.lines();
    let mut fields = lines.next().context(INVALID)?.split('\t');
    let (Some("s"), Some(run), Some(thread), Some(elapsed), Some(state @ ("running" | "stopping"))) =
        (fields.next(), fields.next(), fields.next(), fields.next(), fields.next())
    else { bail!("{INVALID}"); };
    ensure!(uuid(run) && (thread.is_empty() || agenticos::session::valid_conversation_id(thread)), "{INVALID}");
    let elapsed_ms: u64 = elapsed.parse().context(INVALID)?;
    let question = match (fields.next(), fields.next(), fields.next()) {
        (None, None, None) => None,
        (Some(phase @ ("waiting" | "submitting")), Some(wait), None) if state == "running" => {
            Some((phase, wait.parse::<u64>().context(INVALID)?))
        }
        _ => bail!("{INVALID}"),
    };
    let token = |value: &str, limit| !value.is_empty() && value.len() <= limit
        && value.bytes().all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b"_.-".contains(&b));
    let tools: Vec<_> = lines.map(|line| -> anyhow::Result<_> {
        let (namespace, name) = line.split_once('\t').context(INVALID)?;
        ensure!(token(namespace,7) && token(name,64), "{INVALID}");
        Ok((namespace,name))
    }).collect::<anyhow::Result<_>>()?;
    ensure!(tools.len() <= 4, "{INVALID}");
    if json {
        let tools: Vec<_> = tools.into_iter().map(|(namespace,name)|
            serde_json::json!({"namespace":namespace,"name":name})).collect();
        let mut output = serde_json::json!({
            "run_id":run,"thread_id":(!thread.is_empty()).then_some(thread),
            "state":state,"elapsed_ms":elapsed_ms,"tools":tools
        });
        if let Some((phase, wait)) = question {
            output["waiting_for"] = serde_json::json!({"type":"user_input","state":phase,"elapsed_ms":wait});
        }
        println!("{output}");
    } else {
        let label = match (state, question) {
            ("stopping", _) => "正在停止",
            (_, Some(("submitting", _))) => "正在儲存回答",
            (_, Some(_)) => "等待你的回答",
            _ => "執行中",
        };
        let scope = if thread.is_empty() { "臨時對話" } else { thread };
        println!("{run}\t{label}\t{scope}\t{elapsed_ms} ms");
        if let Some((_, wait)) = question { println!("提問經過時間\t{wait} ms"); }
        for (namespace,name) in tools { println!("{namespace}.{name}"); }
    }
    Ok(())
}

pub(super) fn reply_send(args: &[String]) -> anyhow::Result<()> {
    use agenticos::wire::{REPLY_TEXT_LIMIT, valid_reply_instruction};
    use anyhow::{Context, bail, ensure};
    use zeroize::Zeroizing;

    const USAGE: &str = "用法 agenticos --reply-send 對話識別碼|--new --stdin [--effort none|on|low|medium|high|xhigh] [--wait 秒] [--json]\n  或 agenticos --reply-send --fork 來源對話 --at 訊息序號 --stdin [--wait 秒] [--json]\n  --fork 從原提問之前建立分支並送出 stdin 中的新提問。\n  --output-schema 規格檔  需搭配 --wait。規格隨提問送至目前的供應商並存入對話，僅輸出驗證通過的 JSON。\n  --native-output-schema 規格檔  需搭配 --wait。將規格透過 Responses 的 text.format 傳送，並在本機驗證。與 --output-schema 擇一。\n  -o 或 --output-last-message 新檔案  需搭配 --wait，另存最終回覆，保留標準輸出。";
    if matches!(args, [help] if help == "--help" || help == "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    let (destination, fork, options) = match args {
        [flag, source, at, index, input, options @ ..] if flag == "--fork" && at == "--at" && input == "--stdin" => {
            ensure!(agenticos::session::valid_conversation_id(source), "來源對話識別碼無效");
            let index = index.parse::<usize>().ok().filter(|index| *index != 0).context("訊息序號須為正整數")?;
            (flag, Some((source, index)), options)
        }
        [destination, input, options @ ..] if input == "--stdin" => (destination, None, options),
        _ => bail!("{USAGE}"),
    };
    let mut json = false;
    let mut effort = None;
    let mut schema = None;
    let mut native = false;
    let mut answer_file = None;
    let mut wait = None;
    let mut options = options.iter();
    while let Some(option) = options.next() {
        match option.as_str() {
            "--json" if !json => json = true,
            "-o" | "--output-last-message" if answer_file.is_none() => {
                answer_file = Some(agenticos::session::ReplyFile::prepare(std::path::Path::new(options.next().context(USAGE)?))?);
            }
            "--output-schema" | "--native-output-schema" if schema.is_none() => {
                native = option == "--native-output-schema";
                schema = Some(agenticos::session::ReplySchema::read(std::path::Path::new(options.next().context(USAGE)?))?);
            }
            "--effort" if effort.is_none() && fork.is_none() => {
                let value = options.next().context(USAGE)?.as_str();
                ensure!(matches!(value, "none" | "on" | "low" | "medium" | "high" | "xhigh"), "{USAGE}");
                effort = Some(value);
            }
            "--wait" if wait.is_none() => {
                let seconds = options.next().and_then(|value| value.parse().ok())
                    .filter(|seconds| (1..=600).contains(seconds)).context("等待時間須在 1 至 600 秒之間")?;
                wait = Some(Duration::from_secs(seconds));
            }
            _ => bail!("{USAGE}"),
        }
    }
    ensure!(answer_file.is_none() || wait.is_some(), "--output-last-message 需指定 --wait 秒數");
    ensure!(schema.is_none() || wait.is_some(), "{} 需指定 --wait 秒數",
        if native { "--native-output-schema" } else { "--output-schema" });
    let new = destination == "--new" || fork.is_some();
    let thread = if new {
        agenticos::store::Desktop::new_thread_id()
    } else {
        ensure!(agenticos::session::valid_conversation_id(destination), "對話識別碼無效");
        destination.to_owned()
    };
    let mut bytes = Zeroizing::new(Vec::new());
    io::stdin().take((REPLY_TEXT_LIMIT + 1) as u64).read_to_end(&mut bytes)
        .context("無法讀取提問")?;
    ensure!(bytes.len() <= REPLY_TEXT_LIMIT, "提問最多 {REPLY_TEXT_LIMIT} 個 UTF-8 位元組");
    let prompt = std::str::from_utf8(&bytes).context("提問須使用 UTF-8 編碼")?;
    ensure!(valid_reply_instruction(prompt), "提問須含非空白文字，並使用可顯示的字元");

    let structured = schema.as_ref().filter(|_| !native)
        .map(|spec| spec.instruction(prompt).map(Zeroizing::new)).transpose()?;
    let prompt = structured.as_ref().map_or(prompt, |text| text.as_str());
    let action = if new { "start-new-reply" } else { "start-reply" };
    let (kind, prefix) = if let Some((source, index)) = fork {
        ("start-fork-reply", format!("{source}\t{index}\t"))
    } else if let Some(level) = effort {
        ("start-effort-reply", format!("{action}\t{level}\t"))
    } else {
        (action, String::new())
    };
    let request = Zeroizing::new(if let Some(spec) = schema.as_ref().filter(|_| native) {
        let format = Zeroizing::new(spec.native_json()?);
        format!("start-schema-reply\t{thread}\t{}\t{kind}\t{prefix}{prompt}", format.as_str())
    } else {
        format!("{kind}\t{thread}\t{prefix}{prompt}")
    });
    ensure!(request.len() <= PLAN_CONTROL_REQUEST_MAX, "提問與規格超過桌面通道上限，請精簡後再送出");
    let unconfirmed = || format!("尚未確認已保存提問，請用 --reply-history --thread {thread} 查詢");
    let channel = start_desktop_request(b'P', request.as_bytes()).map_err(|failure| match failure {
        RequestFailure::Unconfirmed(error) => anyhow::anyhow!("{error}。{}", unconfirmed()),
        _ => anyhow::Error::msg(failure.legacy().1),
    })?;
    channel.set_read_timeout(Some(Duration::from_secs(4))).with_context(unconfirmed)?;
    let mut reply = String::new();
    channel.take(128).read_to_string(&mut reply).with_context(unconfirmed)?;
    if let Some((target, run)) = reply.strip_prefix("s\t").and_then(|value| value.split_once('\t')) {
        ensure!(target == thread && uuid::Uuid::parse_str(run).is_ok_and(|id| id.to_string() == run), "{}", unconfirmed());
        if let Some(timeout) = wait {
            return agenticos::session::follow_reply_output(target, run, timeout, json, schema, answer_file, reply_follow_channel);
        }
        if json {
            println!("{}", serde_json::json!({"thread_id": target, "run_id": run, "state": "accepted"}));
        } else if fork.is_some() {
            println!("已建立分支並保存修改後的提問\t{thread}\t{run}");
        } else if new {
            println!("已建立對話並保存提問\t{thread}\t{run}");
        } else {
            println!("已保存提問\t{run}");
        }
        return Ok(());
    }
    let message = match reply.as_str() {
        "m" => "找不到指定序號的使用者提問，請用 --conversation-search 查詢",
        "t" if fork.is_some() => "找不到可建立分支的來源對話",
        "t" if new => "無法使用這個新對話識別碼",
        "t" => "找不到可送出新提問的對話，請用 --conversation-search 查詢",
        "l" => "請先在桌面登入或設定 AI 供應商",
        "b" => "桌面正在處理其他工作，請用 --reply-live 確認狀態",
        "unsupported-schema" => "這個供應商或提問類型不支援原生 JSON 規格",
        "i" => "服務拒絕提問格式",
        "x" => "提問要求已到期",
        "\x04" => "請從已解鎖的桌面帳號執行，並確認桌面支援從終端送出提問",
        _ => bail!("{}", unconfirmed()),
    };
    bail!("{message}")
}

pub(super) fn reply_followup(args: &[String]) -> anyhow::Result<()> {
    use agenticos::wire::{REPLY_TEXT_LIMIT, valid_reply_instruction};
    use anyhow::{Context, bail, ensure};
    use zeroize::Zeroizing;

    const USAGE: &str = "用法 agenticos --reply-followup enqueue 對話識別碼 目前執行識別碼 --stdin [--json]\n\
                         \x20    agenticos --reply-followup list [--thread 對話識別碼] [--json] [--data-dir 目錄]\n\
                         \x20    agenticos --reply-followup edit 排入的執行識別碼 版本碼 --stdin [--json]\n\
                         \x20    agenticos --reply-followup move 排入的執行識別碼 before|after 參照執行識別碼 [--json]\n\
                         \x20    agenticos --reply-followup cancel 排入的執行識別碼 [--json]";
    match args {
        [help] if help == "--help" || help == "-h" => { println!("{USAGE}"); return Ok(()); }
        [list, options @ ..] if list == "list" => return agenticos::session::reply_followup_list_cli(options),
        _ => {}
    }
    let valid_run = |run: &str| uuid::Uuid::parse_str(run).is_ok_and(|id| id.to_string() == run);
    let (args, json) = args.split_last().filter(|(last, _)| *last == "--json")
        .map_or((args, false), |(_, args)| (args, true));
    let prompt = || -> anyhow::Result<Zeroizing<String>> {
        let mut bytes = Zeroizing::new(Vec::new());
        io::stdin().take((REPLY_TEXT_LIMIT + 1) as u64).read_to_end(&mut bytes).context("無法讀取提問")?;
        let text = std::str::from_utf8(&bytes).context("提問須使用 UTF-8 編碼")?;
        ensure!(valid_reply_instruction(text), "提問須含非空白文字，且最多 {REPLY_TEXT_LIMIT} 個 UTF-8 位元組");
        Ok(Zeroizing::new(text.to_owned()))
    };
    let (request, success, target) = match args {
        [operation, thread, run, input] if operation == "enqueue" && input == "--stdin" => {
            ensure!(agenticos::session::valid_conversation_id(thread) && valid_run(run),
                "請使用 --reply-live 取得有效的對話及執行識別碼");
            (Zeroizing::new(format!("followup-add\t{thread}\t{run}\t{}", &*prompt()?)), "queued", None)
        }
        [operation, id, revision, input] if operation == "edit" && input == "--stdin" && valid_run(id) => {
            ensure!(revision.len() == 64 && revision.bytes().all(|ch| ch.is_ascii_hexdigit()),
                "請使用 --reply-followup list --json 取得提問版本碼");
            let revision = revision.to_ascii_lowercase();
            (Zeroizing::new(format!("followup-edit\t{id}\t{revision}\t{}", &*prompt()?)), "edited", Some(id.as_str()))
        }
        [operation, id, order, anchor] if operation == "move" && valid_run(id) && valid_run(anchor)
            && id != anchor && matches!(order.as_str(), "before" | "after") => {
            (Zeroizing::new(format!("followup-move\t{id}\t{order}\t{anchor}")), "moved", Some(id.as_str()))
        }
        [operation, id] if operation == "cancel" && valid_run(id) => {
            (Zeroizing::new(format!("followup-cancel\t{id}")), "cancelled", Some(id.as_str()))
        }
        _ => bail!("{USAGE}"),
    };
    const UNCONFIRMED: &str = "尚未確認佇列是否已更新，請用 --reply-followup list 查詢";
    let channel = start_desktop_request(b'P', request.as_bytes()).map_err(|failure| match failure {
        RequestFailure::Unconfirmed(error) => anyhow::anyhow!("{error}。{UNCONFIRMED}"),
        _ => anyhow::Error::msg(failure.legacy().1),
    })?;
    channel.set_read_timeout(Some(Duration::from_secs(4))).context(UNCONFIRMED)?;
    let mut reply = String::new();
    channel.take(128).read_to_string(&mut reply).context(UNCONFIRMED)?;
    let id = match (reply.as_str(), target) {
        ("s", Some(id)) => id,
        (receipt, None) if receipt.strip_prefix("s\t").is_some_and(valid_run) => &receipt[2..],
        ("f", _) => bail!("後續提問佇列已滿"),
        ("r", _) => bail!("提問內容已變更，請重新讀取佇列與版本碼"),
        ("t", Some(_)) => bail!("指定提問已變更或不在同一對話，請重新讀取佇列"),
        ("t", None) => bail!("指定回覆已結束或已切換，請用 --reply-live 查詢"),
        ("x", _) => bail!("佇列要求已到期"),
        ("i", _) => bail!("服務拒絕後續提問格式"),
        ("b", _) => bail!("桌面正在處理另一個控制要求"),
        ("\x04", _) => bail!("請從已解鎖的桌面帳號執行"),
        _ => bail!("{UNCONFIRMED}"),
    };
    if json {
        println!("{}", serde_json::json!({"state": success, "run_id": id}));
    } else {
        let message = match success {
            "queued" => "已排入後續提問",
            "edited" => "已更新後續提問",
            "moved" => "已調整後續提問順序",
            _ => "已移除後續提問",
        };
        println!("{message}\t{id}");
    }
    Ok(())
}

pub(super) fn reply_follow_channel(run: &str, thread: Option<&str>, timeout: Duration) -> anyhow::Result<UnixStream> {
    let request = format!("follow\t{run}\t{}\t{}", thread.unwrap_or(""), timeout.as_secs());
    let stream = desktop_channel(b'Y', request.as_bytes()).map_err(|(_, error)| anyhow::Error::msg(error))?;
    stream.set_read_timeout(Some(timeout + Duration::from_secs(3)))?;
    Ok(stream)
}

pub(super) fn reply_steer(args: &[String]) -> anyhow::Result<()> {
    use agenticos::wire::{REPLY_TEXT_LIMIT, valid_reply_instruction};
    use anyhow::{Context, bail, ensure};
    use zeroize::Zeroizing;

    const USAGE: &str = "用法 agenticos --reply-steer 執行識別碼 --stdin [--json]";
    if matches!(args, [help] if help == "--help" || help == "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    let (run, json) = match args {
        [run, input] if input == "--stdin" => (run, false),
        [run, input, json] if input == "--stdin" && json == "--json" => (run, true),
        _ => bail!("{USAGE}"),
    };
    ensure!(uuid::Uuid::parse_str(run).is_ok_and(|id| id.to_string() == *run),
        "執行識別碼無效，請用 --reply-live 查詢");
    let mut input = Zeroizing::new(String::new());
    io::stdin().take((REPLY_TEXT_LIMIT+3) as u64)
        .read_to_string(&mut input).context("無法讀取 UTF-8 補充指示")?;
    let text = input.trim();
    ensure!(input.len() <= REPLY_TEXT_LIMIT+2 && valid_reply_instruction(text),
        "補充指示須為非空白文字，最多 {REPLY_TEXT_LIMIT} 個 UTF-8 位元組");
    let request = Zeroizing::new(format!("{run}\t{text}"));
    let channel = desktop_channel(b'Y', request.as_bytes()).map_err(|(_, error)| anyhow::Error::msg(error))?;
    let unconfirmed = "尚未確認已保存補充指示，請用 --reply-history --run 查詢這次執行";
    channel.set_read_timeout(Some(Duration::from_secs(17))).context(unconfirmed)?;
    let mut status = [0];
    channel.take(1).read_exact(&mut status).context(unconfirmed)?;
    match status[0] {
        b's' if json => println!("{}", serde_json::json!({"run_id":run,"state":"saved"})),
        b's' => println!("已保存補充指示\t{run}"),
        b't' => bail!("指定回覆已結束或已切換，請用 --reply-live 查詢"),
        b'n' => bail!("臨時對話無法補充前景回覆"),
        b'b' => bail!("目前無法提交補充指示，請用 --reply-live 確認執行狀態"),
        b'a' => bail!("補充指示格式無效"),
        4 => bail!("請從已解鎖的桌面帳號執行，並確認桌面支援補充指示"),
        _ => bail!("{unconfirmed}"),
    }
    Ok(())
}

pub(super) fn reply_resume(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法 agenticos --reply-resume [對話識別碼 上次執行識別碼] [--json]\n     agenticos --reply-resume --open 對話識別碼 上次執行識別碼 [--json]\n  --open 會開啟指定對話並接續回覆。用 --conversation-search --resumable --json 查詢各對話的待接續回覆。";
    if matches!(args, [help] if help == "--help" || help == "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    let (args, json) = match args.split_last() {
        Some((flag, rest)) if flag == "--json" => (rest, true),
        _ => (args, false),
    };
    let (args, open) = match args.split_first() {
        Some((flag, rest)) if flag == "--open" => (rest, true),
        _ => (args, false),
    };
    let target = match args {
        [] if !open => None,
        [thread, run] => {
            ensure!(agenticos::session::valid_conversation_id(thread), "對話識別碼無效");
            Some((thread, uuid::Uuid::parse_str(run).context("執行識別碼無效")?))
        }
        _ => bail!("{USAGE}"),
    };
    let request = target.map_or_else(|| "resume-current".to_owned(), |(thread, source)| {
        let mode = if open { "\topen" } else { "" };
        format!("resume-reply\t{thread}\t{source}{mode}")
    });
    let channel = desktop_channel(b'P', request.as_bytes()).map_err(|(_, error)| anyhow::Error::msg(error))?;
    let unconfirmed = "服務尚未確認接續要求，請用 --reply-status 查詢";
    let mut reply = String::new();
    channel.take(129).read_to_string(&mut reply).context(unconfirmed)?;
    if let Some(payload) = reply.strip_prefix("s\t") {
        let mut fields = payload.split('\t');
        let (Some(thread), Some(previous), Some(run), None) = (fields.next(), fields.next(), fields.next(), fields.next()) else {
            bail!("{unconfirmed}");
        };
        let source = uuid::Uuid::parse_str(previous).context(unconfirmed)?;
        let attempt = uuid::Uuid::parse_str(run).context(unconfirmed)?;
        ensure!(agenticos::session::valid_conversation_id(thread) && attempt != source && attempt.to_string() == run
            && target.is_none_or(|(id, prior)| id == thread && prior == source), "{unconfirmed}");
        if json {
            println!("{}", serde_json::json!({"thread_id":thread,"previous_run_id":previous,"run_id":run,"state":"accepted"}));
        } else {
            println!("已接受接續要求\t{run}");
        }
        return Ok(());
    }
    let message = match reply.as_str() {
        "c" => "指定對話已切換，請用 --reply-status 查詢目前對話",
        "t" => "指定回覆已完成或已有更新的嘗試，請用 --reply-status 查詢",
        "l" => "請先在桌面登入或設定 AI 供應商",
        "b" => "桌面正在處理其他工作",
        "x" => "接續要求已到期，請用 --reply-status 查詢",
        "\x04" => "請從已解鎖且可操作的桌面帳號執行",
        _ => unconfirmed,
    };
    bail!("{message}")
}

pub(super) fn reply_queue(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法 agenticos --reply-queue park|restore 對話識別碼 執行識別碼 [--json]";
    if matches!(args, [help] if help == "--help" || help == "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    let (args, json) = match args.split_last() {
        Some((flag, rest)) if flag == "--json" => (rest, true),
        _ => (args, false),
    };
    let [action, thread, run] = args else { bail!("{USAGE}"); };
    let (command, state, message) = match action.as_str() {
        "park" => ("park-reply", "parked", "已移出待接續"),
        "restore" => ("restore-reply", "resumable", "已加回待接續"),
        _ => bail!("{USAGE}"),
    };
    ensure!(agenticos::session::valid_conversation_id(thread), "對話識別碼無效");
    let run = uuid::Uuid::parse_str(run).context("執行識別碼無效")?.to_string();
    let request = format!("{command}\t{thread}\t{run}");
    let channel = desktop_channel(b'P', request.as_bytes()).map_err(|(_, error)| anyhow::Error::msg(error))?;
    let unconfirmed = "服務尚未確認要求，請用 --reply-status 或 --reply-status --parked 查詢";
    let mut reply = String::new();
    channel.take(16).read_to_string(&mut reply).context(unconfirmed)?;
    match reply.as_str() {
        "s" if json => println!("{}", serde_json::json!({"thread_id":thread,"run_id":run,"state":state})),
        "s" => println!("{message}\t{run}"),
        "t" => bail!("指定回覆已完成或已有更新的嘗試"),
        "b" => bail!("桌面正在處理其他工作"),
        "\x04" => bail!("請從已解鎖且可操作的桌面帳號執行"),
        _ => bail!("{unconfirmed}"),
    }
    Ok(())
}

pub(super) fn clipboard_text(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --clipboard-text get\n      指令 | agenticos --clipboard-text set\n      指令 | agenticos --clipboard-text join line|paragraph|tab|space|comma|none\njoin 從標準輸入接收 1 至 20 個字串的 JSON 陣列，合併後寫入桌面剪貼簿，上限 16 KiB。";
    let [action, options @ ..] = args else { bail!("{USAGE}"); };
    ensure!(options.is_empty() || action == "join", "{USAGE}");
    let mut request = Vec::new();
    match action.as_str() {
        "--help" | "-h" => {
            println!("{USAGE}");
            return Ok(());
        }
        "get" => request.push(b'r'),
        "join" => {
            let [name] = options else { bail!("{USAGE}"); };
            let separator = agenticos::desktop::desktop_controls::clipboard_separator(name)?;
            let mut raw = Vec::new();
            io::stdin().take(65537).read_to_end(&mut raw)?;
            ensure!(raw.len() <= 65536, "輸入 JSON 上限為 64 KiB");
            let parts: Vec<String> = serde_json::from_slice(&raw)
                .map_err(|_| anyhow::anyhow!("請提供字串陣列"))?;
            ensure!((1..=20).contains(&parts.len()), "請提供 1 至 20 段文字");
            request.push(b'w');
            for (index, text) in parts.iter().enumerate() {
                if index > 0 { request.extend_from_slice(separator.as_bytes()); }
                // 各段先統一換行，避免相接處的 CR 和 LF 被當成同一個換行。
                let mut previous_cr = false;
                for byte in text.bytes() {
                    ensure!(matches!(byte, b'\n' | b'\r' | b'\t' | 32..=126 | 128..=255),
                            "文字含有不支援的控制字元");
                    if byte != b'\n' || !previous_cr {
                        request.push(if byte == b'\r' { b'\n' } else { byte });
                    }
                    previous_cr = byte == b'\r';
                }
            }
            ensure!(request.len() > 1, "合併結果不可為空");
            ensure!(request.len() <= CLIPBOARD_TEXT_LIMIT + 1, "剪貼簿文字上限為 16 KiB");
        }
        "set" => {
            request.push(b'w');
            io::stdin().take((CLIPBOARD_TEXT_LIMIT + 1) as u64).read_to_end(&mut request)?;
            let text = &request[1..];
            ensure!(text.len() <= CLIPBOARD_TEXT_LIMIT, "剪貼簿文字上限為 16 KiB");
            ensure!(!text.is_empty(), "請從標準輸入提供文字");
            ensure!(!text.contains(&0), "剪貼簿文字不可包含 NUL 字元");
            std::str::from_utf8(text).context("剪貼簿文字須為有效的 UTF-8")?;
        }
        _ => bail!("{USAGE}"),
    }
    let channel = desktop_channel(b'X', &request).map_err(|(_, error)| anyhow::Error::msg(error))?;
    let mut result = Vec::new();
    channel.take((CLIPBOARD_TEXT_LIMIT + 2) as u64).read_to_end(&mut result)?;
    match result.as_slice() {
        [0, text @ ..] if action == "get" && !text.is_empty() && text.len() <= CLIPBOARD_TEXT_LIMIT => {
            std::str::from_utf8(text).context("桌面回傳的剪貼簿文字格式有誤")?;
            io::stdout().lock().write_all(text)?;
        }
        [0] if action == "set" || action == "join" => {}
        [b't'] if action == "get" => bail!("剪貼簿沒有可貼上的文字"),
        [b't'] => bail!("無法複製提供的文字"),
        [4] => bail!("請從已解鎖且可操作的桌面帳號執行"),
        _ => bail!("未收到有效的剪貼簿回覆"),
    }
    Ok(())
}

pub(super) fn conversation_edit(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法 agenticos --conversation-edit rename 對話識別碼 --stdin [--json] 或 delete 對話識別碼 --confirm [--json]";
    if matches!(args, [help] if help == "--help") { println!("{USAGE}"); return Ok(()); }
    let [action, id, flag, rest @ ..] = args else { bail!("{USAGE}") };
    ensure!(rest.is_empty() || matches!(rest,[s] if s == "--json"), "{USAGE}");
    ensure!(agenticos::session::valid_conversation_id(id), "對話識別碼無效");
    let request = match (action.as_str(), flag.as_str()) {
        ("delete", "--confirm") => format!("delete-thread\t{id}"),
        ("rename", "--stdin") => {
            let mut name = String::new();
            io::stdin().take(131).read_to_string(&mut name)?;
            let title = name.trim();
            ensure!(name.len() < 131 && !title.is_empty() && title.len() <= 128 && !title.chars().any(char::is_control), "{USAGE}");
            format!("rename-thread\t{id}\t{title}")
        }
        _ => bail!("{USAGE}"),
    };
    let channel = desktop_channel(b'P', request.as_bytes()).map_err(|(_, e)| anyhow::Error::msg(e))?;
    let mut reply = String::new();
    channel.take(16).read_to_string(&mut reply).context("無法確認對話更新")?;
    match reply.as_str() {
        "s" if !rest.is_empty() => println!("{}", serde_json::json!({"thread_id":id,"action":action})),
        "s" => println!("已更新對話 {id}"),
        "b" => bail!("桌面正在處理其他工作"),
        "t" => bail!("找不到對話"),
        _ => bail!("無法確認對話更新，請重新整理"),
    }
    Ok(())
}

pub(super) fn conversation_archive(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法 agenticos --conversation-archive archive|restore 對話識別碼 [--json]";
    if matches!(args, [help] if help == "--help" || help == "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    let (args, json) = match args.split_last() {
        Some((flag, rest)) if flag == "--json" => (rest, true),
        _ => (args, false),
    };
    let [action, id] = args else { bail!("{USAGE}"); };
    let archived = match action.as_str() {
        "archive" => true,
        "restore" => false,
        _ => bail!("{USAGE}"),
    };
    ensure!(agenticos::session::valid_conversation_id(id), "對話識別碼無效");
    let command = if archived { "archive-thread" } else { "restore-thread" };
    let channel = desktop_channel(b'P', format!("{command}\t{id}").as_bytes())
        .map_err(|(_, error)| anyhow::Error::msg(error))?;
    let unconfirmed = "服務尚未確認要求，請用 --conversation-search --archived 查詢";
    let mut reply = String::new();
    channel.take(16).read_to_string(&mut reply).context(unconfirmed)?;
    match reply.as_str() {
        "s" if json => println!("{}", serde_json::json!({"thread_id":id,"archived":archived})),
        "s" => println!("{}\t{id}", if archived { "已封存對話" } else { "已還原對話" }),
        "t" => bail!("找不到對話"),
        "e" => bail!("無法儲存對話設定"),
        "b" => bail!("桌面正在處理其他工作"),
        "\x04" => bail!("請從已解鎖且可操作的桌面帳號執行"),
        _ => bail!("{unconfirmed}"),
    }
    Ok(())
}

pub(super) fn conversation_open(args: &[String]) -> anyhow::Result<()> {
    use agenticos::session::{conversation_message_reference, valid_conversation_id};
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --conversation-open 對話識別碼 [--at 訊息索引] [--json]\n\
          agenticos --conversation-open --reference 訊息參照 [--json]";
    if matches!(args, [help] if help == "--help" || help == "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    let (args, json) = match args.split_last() {
        Some((flag, rest)) if flag == "--json" => (rest, true),
        _ => (args, false),
    };
    let (id, message) = match args {
        [id] if !id.starts_with("--") => (id.as_str(), None),
        [id, flag, index] if flag == "--at" && !id.starts_with("--") => {
            let index = index.parse::<usize>().context("訊息索引從 1 開始")?;
            ensure!(index > 0, "訊息索引從 1 開始");
            (id.as_str(), Some(index))
        }
        [flag, reference] if flag == "--reference" => {
            let (id, index) = conversation_message_reference(reference).context("訊息參照格式有誤")?;
            (id, Some(index))
        }
        _ => bail!("{USAGE}"),
    };
    ensure!(valid_conversation_id(id), "對話識別碼無效");
    let position = message.map_or_else(|| "latest".into(), |index| index.to_string());
    let request = format!("open-thread\t{id}\t{position}");
    let channel = desktop_channel(b'P', request.as_bytes()).map_err(|(_, error)| anyhow::Error::msg(error))?;
    const UNCONFIRMED: &str = "尚未確認對話已開啟，請先查看桌面";
    let mut response = String::new();
    channel.take(64).read_to_string(&mut response).context(UNCONFIRMED)?;
    match response.as_str() {
        "t" => bail!("找不到對話"),
        "a" => bail!("請先還原已封存的對話"),
        "m" => bail!("找不到可顯示的指定訊息"),
        "b" => bail!("目前有工作進行中，請稍後再試"),
        "x" => bail!("開啟對話的要求已逾期"),
        "e" => bail!("無法開啟對話"),
        "\x04" => bail!("請從已解鎖且可操作的桌面帳號執行"),
        _ => {}
    }
    ensure!(response == format!("s\t{id}\t{}",message.unwrap_or_default()), "{UNCONFIRMED}");
    if json {
        println!("{}", serde_json::json!({"thread_id":id,"message_index":message,"opened":true}));
    } else if let Some(index) = message {
        println!("已開啟對話 {id} 的第 {index} 則訊息");
    } else {
        println!("已開啟對話 {id}");
    }
    Ok(())
}

pub(super) fn conversation_read_state(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    let Some(action) = args.first().filter(|action| matches!(action.as_str(), "read" | "unread")) else {
        return agenticos::session::conversation_read_state_cli(args.iter().cloned());
    };
    const USAGE: &str = "用法  agenticos --conversation-read-state read|unread 對話識別碼 版本 [--json]";
    let (id, revision, json) = match args {
        [_, id, revision] => (id, revision, false),
        [_, id, revision, flag] if flag == "--json" => (id, revision, true),
        _ => bail!("{USAGE}"),
    };
    ensure!(agenticos::session::valid_conversation_id(id), "對話識別碼無效");
    let revision = revision.parse::<u32>().context(USAGE)?;
    let request = format!("thread-read-state\t{id}\t{revision}\t{action}");
    let channel = desktop_channel(b'P', request.as_bytes()).map_err(|(_, error)| anyhow::Error::msg(error))?;
    const UNCONFIRMED: &str = "服務尚未確認變更，請先查閱對話的已讀狀態";
    let mut response = String::new();
    channel.take(64).read_to_string(&mut response).context(UNCONFIRMED)?;
    match response.as_str() {
        "t" => bail!("找不到可更新的對話"),
        "e" => bail!("無法儲存對話的已讀狀態"),
        "x" => bail!("更新要求已逾期"),
        "\x04" => bail!("請從已解鎖且可操作的桌面帳號執行"),
        _ => {}
    }
    let mut fields = response.split('\t');
    let (Some(status @ ("s" | "c")), Some(revision), Some(position), None) =
        (fields.next(), fields.next(), fields.next(), fields.next()) else { bail!("{UNCONFIRMED}"); };
    let revision = revision.parse::<u32>().context(UNCONFIRMED)?;
    let first_unread = if position == "-" { None } else { Some(position.parse::<usize>().context(UNCONFIRMED)?) };
    if json {
        println!("{}", serde_json::json!({"thread_id":id,"updated":status=="s",
            "read_state":{"revision":revision,"first_unread":first_unread}}));
    } else if status == "s" {
        println!("{id}\t{revision}\t{position}");
    }
    ensure!(status == "s", "對話的已讀狀態已變更，請先重新查詢");
    Ok(())
}

pub(super) fn conversation_fork(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --conversation-fork 對話識別碼 [--at 訊息索引] [--title 標題] [--open] [--json]";
    if matches!(args, [help] if help == "--help" || help == "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    let mut args = args.iter().map(String::as_str);
    let source = args.next().context(USAGE)?;
    ensure!(agenticos::session::valid_conversation_id(source), "對話識別碼無效");
    let (mut at, mut title, mut open, mut json) = (None, None, false, false);
    while let Some(option) = args.next() {
        match option {
            "--at" if at.is_none() => {
                let index = args.next().context(USAGE)?.parse::<usize>().context("訊息索引從 1 開始")?;
                ensure!(index > 0, "訊息索引從 1 開始");
                at = Some(index);
            }
            "--title" if title.is_none() => {
                let name = args.next().context(USAGE)?.trim();
                ensure!(!name.is_empty() && name.len() <= 128 && !name.chars().any(char::is_control),
                        "分支標題需為 1 至 128 個 UTF-8 位元組，且不得含控制字元");
                title = Some(name);
            }
            "--open" if !open => open = true,
            "--json" if !json => json = true,
            _ => bail!("{USAGE}"),
        }
    }
    let position = at.map_or_else(|| "latest".into(), |index| index.to_string());
    let request = format!("fork-thread\t{source}\t{position}\t{}\t{}", u8::from(open), title.unwrap_or(""));
    let channel = desktop_channel(b'P', request.as_bytes()).map_err(|(_, error)| anyhow::Error::msg(error))?;
    const UNCONFIRMED: &str = "尚未確認分支是否已建立，請先查閱對話清單";
    let mut response = String::new();
    channel.take(96).read_to_string(&mut response).context(UNCONFIRMED)?;
    match response.as_str() {
        "t" => bail!("找不到來源對話"),
        "m" => bail!("找不到可分支的來源訊息"),
        "a" => bail!("請先還原已封存的來源對話"),
        "i" => bail!("分支要求的參數不符"),
        "b" => bail!("目前有工作進行中，請稍後再試"),
        "x" => bail!("分支要求已逾期"),
        "e" => bail!("無法儲存對話分支"),
        "\x04" => bail!("請從已解鎖且可操作的桌面帳號執行"),
        _ => {}
    }
    let (status, rest) = response.split_once('\t').context(UNCONFIRMED)?;
    let (id, message) = rest.split_once('\t').context(UNCONFIRMED)?;
    let message = message.parse::<usize>().context(UNCONFIRMED)?;
    ensure!(
        matches!(status,"s" | "u") && message != 0 && at.is_none_or(|at| at == message) &&
        id != source && agenticos::session::valid_conversation_id(id), "{UNCONFIRMED}"
    );
    ensure!(status == "s", "未能確認分支已儲存，請用新對話識別碼 {id} 查閱");
    if json {
        println!("{}", serde_json::json!({
            "thread_id": id, "origin": {"thread_id": source, "message_index": message}, "opened": open,
        }));
    } else {
        println!("已建立分支 {id}（來源 {source}，訊息 {message}）");
    }
    Ok(())
}

pub(super) fn plan_control(args: &[String]) -> anyhow::Result<()> {
    use agenticos::plans::PLAN_ANSWER_LIMIT;
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --plan-control create [--id 計畫識別碼] 目標|--stdin [--json]\n\
      agenticos --plan-control show|pause|run|resume|cancel 計畫識別碼 [--json]\n\
      agenticos --plan-control feedback 計畫識別碼 指示|--stdin [--json]\n\
      agenticos --plan-control answer 計畫識別碼 問題識別碼 --choice 序號 [--json]\n\
      agenticos --plan-control answer 計畫識別碼 問題識別碼 --stdin [--json]\n\
      agenticos --plan-control budget 計畫識別碼 回合上限 [--json]\n\
  以 --plan-status 計畫識別碼 --json 查問題識別碼及選項。選項序號從 1 起算。\n\
  --stdin 從標準輸入讀取文字。問題回答限單行。\n\
  create 草擬步驟，show 在桌面開啟計畫，run 或 resume 開始或接續執行。\n\
  建立結果尚未確認時，用同一識別碼與目標重送可避免重複建立。";
    if matches!(args, [help] if help == "--help" || help == "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    let (args, json) = match args.split_last() {
        Some((flag, rest)) if flag == "--json" => (rest, true),
        _ => (args, false),
    };
    let [action, arguments @ ..] = args else {
        bail!("{USAGE}");
    };
    let action = match action.as_str() {
        "run" | "resume" => "run",
        other => other,
    };
    let parse_id = |text: &str| uuid::Uuid::parse_str(text).context("計畫識別碼格式不符");
    let (id, options) = match (action, arguments) {
        ("create", [goal]) => (uuid::Uuid::new_v4(), std::slice::from_ref(goal)),
        ("create", [flag, id, goal]) if flag == "--id" => (parse_id(id)?, std::slice::from_ref(goal)),
        ("create", _) => bail!("{USAGE}"),
        (_, [id, options @ ..]) => (parse_id(id)?, options),
        _ => bail!("{USAGE}"),
    };
    let mut limit = None;
    let request = match (action, options) {
        ("create" | "feedback", [text]) => format!("{action}\t{id}\t{}", read_plan_text(text)?),
        ("show" | "run" | "pause" | "cancel", []) => format!("{action}\t{id}"),
        ("budget", [rounds]) => {
            let rounds = rounds.parse::<u8>().context("回合上限必須是整數")?;
            limit = Some(rounds);
            format!("budget\t{id}\t{rounds}")
        }
        ("answer", [question, method @ ..]) => {
            let question = uuid::Uuid::parse_str(question).context("問題識別碼格式不符")?;
            let (kind, value) = match method {
                [flag, choice] if flag == "--choice" => {
                    let choice = choice
                        .parse::<usize>()
                        .ok()
                        .and_then(|number| number.checked_sub(1))
                        .context("選項序號必須從 1 起算")?;
                    ("choice", choice.to_string())
                }
                [flag] if flag == "--stdin" => {
                    let mut input = String::new();
                    // 留出行尾 CRLF 和一個位元組以偵測超限。
                    io::stdin()
                        .take((PLAN_ANSWER_LIMIT + 3) as u64)
                        .read_to_string(&mut input)
                        .context("無法讀取 UTF-8 回答")?;
                    let line = input.trim();
                    ensure!(
                        input.len() <= PLAN_ANSWER_LIMIT + 2
                            && !line.is_empty()
                            && line.len() <= PLAN_ANSWER_LIMIT
                            && !line.chars().any(char::is_control),
                        "請輸入一行有效的非空白回答，最多 {PLAN_ANSWER_LIMIT} 個 UTF-8 位元組"
                    );
                    ("text", line.to_owned())
                }
                _ => bail!("{USAGE}"),
            };
            format!("answer\t{id}\t{question}\t{kind}\t{value}")
        }
        _ => bail!("{USAGE}"),
    };
    let channel = desktop_channel(b'P', request.as_bytes())
        .map_err(|(_, message)| {
            if action == "create" {
                anyhow::anyhow!("{message}（計畫識別碼 {id}）")
            } else {
                anyhow::Error::msg(message)
            }
        })?;
    let unconfirmed = format!("服務未確認結果，請使用 --plan-status {id} 查詢");
    let mut reply = String::new();
    channel.take(33).read_to_string(&mut reply)
        .with_context(|| unconfirmed.clone())?;
    if let Some(payload) = reply.strip_prefix("s\t") {
        let (state, confirmed) = payload
            .split_once('\t')
            .map_or((payload, None), |(state, value)| (state, Some(value)));
        ensure!(
            matches!((action, state),
                ("create" | "show", "drafting" | "ready" | "running" | "paused" | "question" | "done" | "cancelled") |
                ("run", "running" | "drafting") | ("pause", "paused") | ("cancel", "cancelled")
                | ("answer", "running" | "drafting" | "paused")
                | ("budget" | "feedback", "ready" | "paused" | "question"))
                && limit.map(|number| number.to_string()).as_deref() == confirmed,
            "服務回覆的狀態不符，請使用 --plan-status {id} 查詢"
        );
        if json {
            let mut result = serde_json::json!({"id": id.to_string(), "state": state});
            if let Some(limit) = limit {
                result["round_limit"] = serde_json::json!(limit);
            }
            println!("{result}");
        } else if let Some(limit) = limit {
            println!("{id}\t{state}\t{limit}");
        } else {
            println!("{id}\t{state}");
        }
        return Ok(());
    }
    let message = match reply.as_str() {
        "m" => "找不到指定的計畫",
        "t" => "目前的計畫狀態無法執行這項操作",
        "q" => "請先用 --plan-control answer 回答等候中的問題",
        "r" => "請先用 --plan-control budget 增加回合上限",
        "j" => "這個問題已經回答或已失效，請使用 --plan-status 查詢",
        "a" => "回答格式不符或選項不存在",
        "l" => "回合上限須大於已使用回合數，且介於 2 到 100",
        "g" => "計畫文字格式不符或超過大小上限",
        "d" => "計畫識別碼已用於不同目標",
        "x" => "要求已到期，請重新執行",
        "\x04" => "桌面已鎖定、正在關機或未提供計畫控制",
        "b" => "桌面正在處理另一個計畫控制要求",
        _ => &unconfirmed,
    };
    bail!("{message}")
}

#[derive(Serialize)]
struct WindowReading<'a> {
    id: &'a str,
    #[serde(skip_serializing_if = "Option::is_none")]
    app_id: Option<&'a str>,
    #[serde(skip_serializing_if = "Option::is_none")]
    title: Option<&'a str>,
    #[serde(skip_serializing_if = "Option::is_none")]
    desktop: Option<u8>,
    pinned: bool,
    minimized: bool,
    active: bool,
}

#[derive(Serialize)]
struct WindowGeometry<'a> {
    id: &'a str,
    placement: &'a str,
    x: i32,
    y: i32,
    width: u32,
    height: u32,
}

fn desktop_id(word: &str) -> bool {
    !word.is_empty() && word.len() <= 32
        && word.bytes().all(|byte| byte.is_ascii_lowercase() || byte == b'-')
}

#[derive(Serialize)]
struct SettingsPage<'a> {
    id: &'a str,
    group: &'a str,
    title: &'a str,
}

pub(super) fn settings(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --settings [頁面ID]\n      agenticos --settings list [--json]\n      agenticos --settings search 關鍵字 [--json]";
    const LIMIT: usize = 2048;
    let json = args.last().is_some_and(|option| option == "--json");
    let (request, lists_pages) = match &args[..args.len() - usize::from(json)] {
        [help] if !json && matches!(help.as_str(), "--help" | "-h") => {
            println!("{USAGE}");
            return Ok(());
        }
        [] if !json => ("open\tsettings".into(), false),
        [list] if list == "list" => ("list".into(), true),
        [action, query] if action == "search" => {
            ensure!(query.len() <= 2048 && !query.contains('\0'), "設定搜尋關鍵字超過 2048 位元組或含無效字元");
            (format!("search\t{query}"), true)
        }
        [id] if !json && desktop_id(id) => (format!("open\t{id}"), false),
        _ => bail!("{USAGE}"),
    };

    let mut socket = desktop_channel(b'S', request.as_bytes())
        .map_err(|(_, message)| anyhow::Error::msg(message))?;
    let mut status = [0];
    socket.read_exact(&mut status).context("桌面未回報系統設定結果")?;
    ensure!(status[0] == 0, "桌面已鎖定或未提供系統設定入口");
    let mut body = String::new();
    socket.take((LIMIT + 1) as u64).read_to_string(&mut body)?;
    ensure!(body.len() <= LIMIT && body.ends_with('\n'), "系統設定回覆未完整");
    match body.as_str() {
        "ok\n" if !lists_pages => return Ok(()),
        "E\tunknown\n" => bail!("找不到指定的設定頁面，請用 --settings search 或 --settings list 查詢"),
        "E\tbusy\n" => bail!("請先完成或關閉目前的安裝精靈或檔案選擇器"),
        "E\tlimit\n" => bail!("請先關閉一個檔案管理員分頁"),
        _ => {}
    }
    let mut lines = body.lines();
    ensure!(lists_pages && lines.next() == Some("v1"), "系統設定回覆格式不符");
    let mut pages = Vec::new();
    for line in lines {
        let (group, fields) = line.split_once('\t').context("設定分類欄位不符")?;
        let (id, title) = fields.split_once('\t').context("設定頁面欄位不符")?;
        ensure!(
            desktop_id(group) && desktop_id(id) && !title.is_empty() && !title.contains('\t'),
            "設定頁面格式不符"
        );
        pages.push(SettingsPage { id, group, title });
    }
    if json {
        println!("{}", serde_json::json!({"pages": pages}));
    } else {
        for page in pages {
            println!("{}\t{}\t{}", page.group, page.id, page.title);
        }
    }
    Ok(())
}

#[cfg(target_os = "linux")]
pub(super) fn startup_apps(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --startup-apps [--json]\n      agenticos --startup-apps set APP_ID on|off";
    const LIMIT: usize = 1024;
    let request = match args {
        [] => String::new(),
        [flag] if flag == "--json" => String::new(),
        [help] if matches!(help.as_str(), "--help" | "-h") => {
            println!("{USAGE}");
            return Ok(());
        }
        [action, id, enabled] if action == "set" && desktop_id(id) && matches!(enabled.as_str(), "on" | "off") => {
            format!("set\t{id}\t{}", u8::from(enabled == "on"))
        }
        _ => bail!("{USAGE}"),
    };
    let mut socket = desktop_channel(b'b', request.as_bytes())
        .map_err(|(_, message)| anyhow::Error::msg(message))?;
    let mut status = [0];
    socket.read_exact(&mut status).context("桌面未回報啟動應用程式")?;
    ensure!(status[0] == 0, "桌面無法查詢或儲存。請確認桌面已解鎖，並用 --startup-apps 核對應用程式 ID");
    let mut body = String::new();
    socket.take((LIMIT + 1) as u64).read_to_string(&mut body)?;
    ensure!(body.len() <= LIMIT && body.ends_with('\n'), "啟動應用程式回覆未完整");
    let mut lines = body.lines();
    let valid = match lines.next() {
        Some("v1\t0") => true,
        Some("v1\t1") => false,
        _ => bail!("啟動應用程式回覆格式不符"),
    };
    let mut apps = std::collections::BTreeMap::new();
    for line in lines {
        let mut fields = line.split('\t');
        let (Some(id), Some(enabled), Some(title), None) = (fields.next(), fields.next(), fields.next(), fields.next())
        else { bail!("啟動應用程式回覆欄位不符"); };
        ensure!(desktop_id(id) && matches!(enabled, "0" | "1") && !title.is_empty(), "啟動應用程式資料無效");
        ensure!(apps.insert(id, (enabled == "1", title)).is_none(), "啟動應用程式識別碼重複");
    }
    ensure!(!apps.is_empty(), "桌面未提供可設定的應用程式");
    if args == ["--json"] {
        let apps: Vec<_> = apps.into_iter().map(|(id, (enabled, title))| {
            serde_json::json!({"id":id,"title":title,"enabled":enabled})
        }).collect();
        println!("{}", serde_json::json!({"configuration_valid":valid,"apps":apps}));
    } else {
        if !valid { eprintln!("無法讀取啟動設定。可使用 set 儲存新設定。"); }
        for (id, (enabled, title)) in apps {
            println!("{id}\t{}\t{title}", if enabled { "on" } else { "off" });
        }
    }
    Ok(())
}

#[derive(Serialize)]
struct Shortcut<'a> {
    id: &'a str,
    group: &'a str,
    category: &'a str,
    title: &'a str,
    keys: &'a str,
}

pub(super) fn shortcuts(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --shortcuts [list] [--json]\n      agenticos --shortcuts search 關鍵字 [--json]";
    const LIMIT: usize = 16384;
    let json = args.last().is_some_and(|option| option == "--json");
    let request = match &args[..args.len() - usize::from(json)] {
        [help] if !json && matches!(help.as_str(), "--help" | "-h") => {
            println!("{USAGE}");
            return Ok(());
        }
        [] => "list".into(),
        [list] if list == "list" => "list".into(),
        [action, query] if action == "search" => {
            ensure!(query.len() <= 2048 && !query.contains('\0'), "快捷鍵搜尋詞超過 2048 位元組或含無效字元");
            format!("search\t{query}")
        }
        _ => bail!("{USAGE}"),
    };
    let mut socket = desktop_channel(b'N', request.as_bytes())
        .map_err(|(_, message)| anyhow::Error::msg(message))?;
    let mut status = [0];
    socket.read_exact(&mut status).context("桌面未回報快捷鍵結果")?;
    ensure!(status[0] == 0, "桌面已鎖定或未提供快捷鍵查詢");
    let mut body = String::new();
    socket.take((LIMIT + 1) as u64).read_to_string(&mut body)?;
    ensure!(body.len() <= LIMIT && body.ends_with('\n'), "快捷鍵回覆未完整");
    let mut lines = body.lines();
    ensure!(lines.next() == Some("v1"), "快捷鍵回覆格式不符");
    let mut shortcuts = Vec::new();
    for line in lines {
        let [id, group, category, title, keys] = line.split('\t').collect::<Vec<_>>().try_into()
            .map_err(|_| anyhow::anyhow!("快捷鍵欄位不符"))?;
        ensure!(desktop_id(id) && desktop_id(group) && !category.is_empty() && !title.is_empty()
                && !keys.is_empty(), "快捷鍵資料不符");
        shortcuts.push(Shortcut { id, group, category, title, keys });
    }
    if json {
        println!("{}", serde_json::json!({ "shortcuts": shortcuts }));
    } else {
        for shortcut in shortcuts {
            println!("{}\t{}\t{}", shortcut.category, shortcut.title, shortcut.keys);
        }
    }
    Ok(())
}

pub(super) fn device_levels(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --device-levels [--json]\n      agenticos --device-levels volume|brightness 百分比 [--json]\n      agenticos --device-levels mute|unmute [--json]";
    if matches!(args, [help] if help == "--help") {
        println!("{USAGE}");
        return Ok(());
    }
    let json = args.last().is_some_and(|flag| flag == "--json");
    let request = match &args[..args.len() - usize::from(json)] {
        [] => "status".to_owned(),
        [action] if matches!(action.as_str(), "mute" | "unmute") => action.clone(),
        [kind, raw] if matches!(kind.as_str(), "volume" | "brightness") => {
            let min = u8::from(kind == "brightness");
            ensure!(raw.bytes().all(|byte| byte.is_ascii_digit()), "{USAGE}");
            let value: u8 = raw.parse().context("百分比須為整數")?;
            ensure!((min..=100).contains(&value), "百分比須介於 {min} 與 100");
            format!("{kind}\t{value}")
        }
        _ => bail!("{USAGE}"),
    };
    let mut socket = desktop_channel(b'V', request.as_bytes())
        .map_err(|(_, message)| anyhow::Error::msg(message))?;
    let mut status = [0];
    socket.read_exact(&mut status).context("桌面未回報音量與亮度")?;
    ensure!(status[0] == 0, "桌面已鎖定或未提供音量與亮度控制");
    let mut body = String::new();
    socket.take(65).read_to_string(&mut body)?;
    ensure!(body.len() <= 64, "音量與亮度回覆過長");
    let row = body.strip_suffix('\n').context("音量與亮度回覆未完整")?;
    match row {
        "E\tinvalid" => bail!("音量與亮度參數不符"),
        "E\tunavailable" => bail!("此桌面未偵測到這項裝置控制"),
        "E\tfailed" => bail!("桌面無法套用指定的音量或亮度"),
        _ => {}
    }
    let mut fields = row.split('\t');
    let (Some("v1"), Some(volume), Some(brightness), Some(pending), None) =
        (fields.next(), fields.next(), fields.next(), fields.next(), fields.next())
    else {
        bail!("音量與亮度回覆格式不符");
    };
    let percent = |value: &str, min: u8| -> anyhow::Result<Option<u8>> {
        if value == "-1" {
            return Ok(None);
        }
        let value: u8 = value.parse().context("百分比格式不符")?;
        ensure!((min..=100).contains(&value), "百分比超出裝置範圍");
        Ok(Some(value))
    };
    let volume = percent(volume, 0)?;
    let brightness = percent(brightness, 1)?;
    ensure!(pending == "0" || (pending == "1" && brightness.is_some()), "亮度更新狀態不符");
    if json {
        println!("{}", serde_json::json!({
            "volume_percent": volume,
            "muted": volume.map(|value| value == 0),
            "brightness_percent": brightness,
            "brightness_pending": pending == "1",
        }));
    } else {
        let level = |value: Option<u8>| value.map_or_else(|| "不支援".into(), |v| format!("{v}%"));
        println!("音量\t{}", level(volume));
        println!("亮度\t{}{}", level(brightness), if pending == "1" { "（套用中）" } else { "" });
    }
    Ok(())
}

pub(super) fn mouse(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --mouse [--json | speed 百分比 | scroll normal|natural | reset]\n      速度為 25% 至 300%，每次調整 25 個百分點。";
    let valid_speed = |speed: u16| (25..=300).contains(&speed) && speed % 25 == 0;
    let request = match args {
        [] => "status".to_owned(),
        [flag] if flag == "--json" => "status".to_owned(),
        [flag] if flag == "--help" => {
            println!("{USAGE}");
            return Ok(());
        }
        [action] if action == "reset" => action.clone(),
        [action, value] if action == "speed" => {
            let speed: u16 = value.parse().context("指標速度須為整數")?;
            ensure!(valid_speed(speed), "{USAGE}");
            format!("speed\t{speed}")
        }
        [action, value] if action == "scroll" && matches!(value.as_str(), "normal" | "natural") => {
            format!("scroll\t{value}")
        }
        _ => bail!("{USAGE}"),
    };
    let mut socket = desktop_channel(b'M', request.as_bytes())
        .map_err(|(_, error)| anyhow::Error::msg(error))?;
    let mut status = [0];
    socket.read_exact(&mut status).context("桌面未回報滑鼠設定")?;
    ensure!(status[0] == 0, "桌面已鎖定或未提供滑鼠設定");
    let mut reply = String::new();
    socket.take(32).read_to_string(&mut reply)?;
    let body = reply.strip_suffix('\n').context("滑鼠設定回覆未完整")?;
    match body {
        "E\tinvalid" => bail!("桌面拒絕滑鼠設定參數"),
        "E\tsave" => bail!("未能確認滑鼠設定已儲存"),
        _ => {}
    }
    let (speed, direction) = body.strip_prefix("v1\t")
        .and_then(|fields| fields.split_once('\t'))
        .context("滑鼠設定回覆格式不符")?;
    let speed: u16 = speed.parse().context("指標速度回覆無效")?;
    ensure!(valid_speed(speed) && matches!(direction, "normal" | "natural"), "滑鼠設定回覆無效");
    if args == ["--json"] {
        println!("{}", serde_json::json!({ "speed_percent": speed, "scroll_direction": direction }));
    } else {
        let scroll = if direction == "natural" { "開啟" } else { "關閉" };
        println!("指標速度\t{speed}%\n自然捲動\t{scroll}");
    }
    Ok(())
}

pub(super) fn touchpad(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --touchpad [--json | reset]\n      agenticos --touchpad tap|secondary|typing-guard|workspace-swipe on|off [--json]";
    let (args, json) = match args.split_last() {
        Some((flag, rest)) if flag == "--json" => (rest,true),
        _ => (args,false),
    };
    let command = match args {
        [] => "status".into(),
        [flag] if flag == "--help" => {
            println!("{USAGE}");
            return Ok(());
        }
        [action] if action == "reset" => action.clone(),
        [action, value] if matches!(action.as_str(), "tap" | "secondary" | "typing-guard" | "workspace-swipe")
            && matches!(value.as_str(), "on" | "off") => format!("{action}\t{value}"),
        _ => bail!("{USAGE}"),
    };
    let query = |request: &str| -> anyhow::Result<String> {
        let mut socket = desktop_channel(b'M', request.as_bytes())
            .map_err(|(_, error)| anyhow::Error::msg(error))?;
        let mut status = [0];
        socket.read_exact(&mut status).context("桌面未回報觸控板設定")?;
        ensure!(status[0] == 0, "桌面已鎖定或未提供觸控板設定");
        let mut reply = String::new();
        socket.take(32).read_to_string(&mut reply)?;
        Ok(reply)
    };
    let mut reply = query(&format!("touchpad\tv2\t{command}"))?;
    if reply == "E\tinvalid\n" {
        ensure!(!command.starts_with("workspace-swipe\t"), "目前的桌面尚未提供多指桌面手勢設定");
        reply = query(&format!("touchpad\t{command}"))?;
    }
    let body = reply.strip_suffix('\n').context("觸控板設定回覆未完整")?;
    match body {
        "E\tinvalid" => bail!("桌面拒絕觸控板設定參數"),
        "E\tsave" => bail!("未能確認觸控板設定已儲存"),
        _ => {}
    }
    let enabled = |value| match value {
        "0" => Ok(false),
        "1" => Ok(true),
        _ => bail!("觸控板開關回覆無效"),
    };
    let count = |value: &str| value.parse::<u8>().context("觸控板數量回覆無效");
    let fields: Vec<_> = body.split('\t').collect();
    let (tap, secondary, typing, devices, swipe, swipe_devices) = match fields.as_slice() {
        ["v1", tap, secondary, typing, devices] => (*tap,*secondary,*typing,count(devices)?,None,None),
        ["v2", tap, secondary, typing, swipe, devices, compatible] => {
            let (devices, compatible) = (count(devices)?,count(compatible)?);
            ensure!(compatible <= devices, "支援手勢的觸控板數量回覆無效");
            (*tap,*secondary,*typing,devices,Some(enabled(*swipe)?),Some(compatible))
        }
        _ => bail!("觸控板設定回覆格式不符"),
    };
    let (tap, secondary, typing) = (enabled(tap)?, enabled(secondary)?, enabled(typing)?);
    if json {
        println!("{}", serde_json::json!({
            "tap_to_click": tap, "two_finger_secondary": secondary,
            "typing_guard": typing, "detected_devices": devices,
            "workspace_swipe": swipe, "workspace_swipe_devices": swipe_devices,
        }));
    } else {
        let state = |enabled| if enabled { "開啟" } else { "關閉" };
        println!("已偵測的觸控板\t{devices}\n輕點即點按\t{}\n兩指按右鍵\t{}\n打字時防止誤觸\t{}",
                 state(tap), state(secondary), state(typing));
        if let (Some(swipe), Some(compatible)) = (swipe, swipe_devices) {
            println!("三指或四指滑動管理桌面\t{}\n支援多指桌面手勢的觸控板\t{compatible}", state(swipe));
        }
    }
    Ok(())
}

pub(super) fn mouse_keys(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --mouse-keys [--json | on | off | layout keypad|compact]";
    let request = match args {
        [] => "keys\tstatus".to_owned(),
        [flag] if flag == "--json" => "keys\tstatus".to_owned(),
        [flag] if flag == "--help" => {
            println!("{USAGE}");
            return Ok(());
        }
        [action] if matches!(action.as_str(), "on" | "off") => format!("keys\t{action}"),
        [action, layout] if action == "layout" && matches!(layout.as_str(), "keypad" | "compact") => {
            format!("keys\tlayout\t{layout}")
        }
        _ => bail!("{USAGE}"),
    };
    let mut socket = desktop_channel(b'M', request.as_bytes())
        .map_err(|(_, error)| anyhow::Error::msg(error))?;
    let mut status = [0];
    socket.read_exact(&mut status).context("桌面未回報滑鼠鍵設定")?;
    ensure!(status[0] == 0, "桌面已鎖定或未提供滑鼠鍵設定");
    let mut reply = String::new();
    socket.take(32).read_to_string(&mut reply)?;
    let body = reply.strip_suffix('\n').context("滑鼠鍵設定回覆未完整")?;
    ensure!(body != "E\tsave", "無法儲存滑鼠鍵設定");
    let (enabled, layout) = body.strip_prefix("v1\t").and_then(|body| body.split_once('\t'))
        .context("滑鼠鍵設定回覆格式不符")?;
    ensure!(matches!(enabled, "0" | "1") && matches!(layout, "keypad" | "compact"),
            "滑鼠鍵設定回覆無效");
    if args == ["--json"] {
        println!("{}", serde_json::json!({"enabled": enabled == "1", "layout": layout}));
    } else {
        let state = if enabled == "1" { "開啟" } else { "關閉" };
        let title = if layout == "keypad" { "數字鍵盤" } else { "精簡鍵盤" };
        println!("滑鼠鍵\t{state}\n配置\t{title}");
    }
    Ok(())
}

pub(super) fn key_repeat(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --key-repeat [--json | device | off | custom DELAY_MS RATE_HZ]\n      延遲 250 至 2000 毫秒，每次 250 毫秒。速率每秒 5 至 30 次，每次 5 次。";
    let valid = |delay: u16, rate: u8| {
        (250..=2000).contains(&delay) && delay % 250 == 0
            && (5..=30).contains(&rate) && rate % 5 == 0
    };
    let request = match args {
        [] => "status".to_owned(),
        [flag] if flag == "--json" => "status".to_owned(),
        [flag] if flag == "--help" => {
            println!("{USAGE}");
            return Ok(());
        }
        [action] if matches!(action.as_str(), "device" | "off") => action.clone(),
        [action, delay, rate] if action == "custom" => {
            let delay: u16 = delay.parse().context("延遲須為毫秒整數")?;
            let rate: u8 = rate.parse().context("速率須為每秒次數的整數")?;
            ensure!(valid(delay, rate), "{USAGE}");
            format!("custom\t{delay}\t{rate}")
        }
        _ => bail!("{USAGE}"),
    };
    let mut socket = desktop_channel(b'j', request.as_bytes())
        .map_err(|(_, error)| anyhow::Error::msg(error))?;
    let mut status = [0];
    socket.read_exact(&mut status).context("桌面未回報鍵盤重複設定")?;
    ensure!(status[0] == 0, "桌面已鎖定或未提供鍵盤重複設定");
    let mut reply = String::new();
    socket.take(40).read_to_string(&mut reply)?;
    let body = reply.strip_suffix('\n').context("鍵盤重複設定回覆未完整")?;
    let mut fields = body.split('\t');
    let (Some("v1"), Some(mode @ ("device" | "custom" | "off")), Some(delay), Some(rate), None) =
        (fields.next(), fields.next(), fields.next(), fields.next(), fields.next())
    else {
        if body == "E\tsave" {
            bail!("未能確認鍵盤重複設定已儲存");
        }
        bail!("鍵盤重複設定回覆格式不符");
    };
    let delay: u16 = delay.parse().context("延遲回覆無效")?;
    let rate: u8 = rate.parse().context("速率回覆無效")?;
    ensure!(valid(delay, rate), "鍵盤重複設定回覆無效");
    if args == ["--json"] {
        println!("{}", serde_json::json!({"mode":mode,"delay_ms":delay,"rate_hz":rate}));
    } else {
        let title = match mode { "custom" => "自訂", "off" => "關閉", _ => "裝置預設" };
        println!("按鍵重複\t{title}\n自訂延遲\t{delay} ms\n自訂速率\t{rate} Hz");
    }
    Ok(())
}

pub(super) fn keyboard_filter(args: &[String], bounce: bool) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    let (command, label, interval, prefix) = if bounce {
        ("--bounce-keys", "防連按", "重按間隔", "bounce\t")
    } else {
        ("--slow-keys", "慢速鍵", "按鍵接受延遲", "")
    };
    let usage = format!("用法  agenticos {command} [--json | on | off | set DELAY_MS]\n      100 至 1000 毫秒，每次 100 毫秒。");
    let valid_delay = |delay: u16| (100..=1000).contains(&delay) && delay % 100 == 0;
    let request = match args {
        [] => "status".to_owned(),
        [flag] if flag == "--json" => "status".to_owned(),
        [flag] if flag == "--help" => {
            println!("{usage}");
            return Ok(());
        }
        [action] if matches!(action.as_str(), "on" | "off") => action.clone(),
        [action, delay] if action == "set" => {
            let delay: u16 = delay.parse().context("延遲須為毫秒整數")?;
            ensure!(valid_delay(delay), "{usage}");
            format!("set\t{delay}")
        }
        _ => bail!("{usage}"),
    };
    let mut socket = desktop_channel(b'I', format!("{prefix}{request}").as_bytes())
        .map_err(|(_, error)| anyhow::Error::msg(error))?;
    let mut status = [0];
    socket.read_exact(&mut status).with_context(|| format!("桌面未回報{label}設定"))?;
    ensure!(status[0] == 0, "桌面已鎖定或未提供{label}設定");
    let mut reply = String::new();
    socket.take(24).read_to_string(&mut reply)?;
    let body = reply.strip_suffix('\n').with_context(|| format!("{label}設定回覆未完整"))?;
    ensure!(body != "E\tsave", "無法儲存{label}設定");
    ensure!(body != "E\tinvalid", "目前的桌面未提供{label}設定");
    let (enabled, delay) = body.strip_prefix("v1\t").and_then(|entry| entry.split_once('\t'))
        .with_context(|| format!("{label}設定回覆格式不符"))?;
    let delay: u16 = delay.parse().context("延遲回覆無效")?;
    ensure!(matches!(enabled, "0" | "1") && valid_delay(delay), "{label}設定回覆無效");
    let enabled = enabled == "1";
    if args == ["--json"] {
        println!("{}", serde_json::json!({"enabled": enabled, "delay_ms": delay}));
    } else {
        let title = if enabled { "開啟" } else { "關閉" };
        println!("{label}\t{title}\n{interval}\t{delay} ms");
    }
    Ok(())
}

pub(super) fn sticky_keys(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --sticky-keys [--json | on | off | shift on | shift off]";
    let request = match args {
        [] => "sticky\tstatus".to_owned(),
        [flag] if flag == "--json" => "sticky\tstatus".to_owned(),
        [flag] if flag == "--help" => {
            println!("{USAGE}");
            return Ok(());
        }
        [action] if matches!(action.as_str(), "on" | "off") => format!("sticky\t{action}"),
        [shift, action] if shift == "shift" && matches!(action.as_str(), "on" | "off") => {
            format!("sticky\tshift\t{action}")
        }
        _ => bail!("{USAGE}"),
    };
    let mut socket = desktop_channel(b'I', request.as_bytes())
        .map_err(|(_, error)| anyhow::Error::msg(error))?;
    let mut status = [0];
    socket.read_exact(&mut status).context("桌面未回報暫留按鍵設定")?;
    ensure!(status[0] == 0, "桌面已鎖定或未提供暫留按鍵設定");
    let mut reply = String::new();
    socket.take(24).read_to_string(&mut reply)?;
    let (enabled, include_shift) = match reply.as_str() {
        "v1\t0\t0\n" => (false, false),
        "v1\t0\t1\n" => (false, true),
        "v1\t1\t0\n" => (true, false),
        "v1\t1\t1\n" => (true, true),
        "E\tsave\n" => bail!("無法儲存暫留按鍵設定"),
        "E\tinvalid\n" => bail!("目前的桌面未提供暫留按鍵設定"),
        _ => bail!("暫留按鍵設定回覆格式不符"),
    };
    if args == ["--json"] {
        println!("{}", serde_json::json!({"enabled":enabled, "include_shift":include_shift}));
    } else {
        let state = |active| if active { "開啟" } else { "關閉" };
        println!("暫留按鍵\t{}\n暫留 Shift 鍵\t{}", state(enabled), state(include_shift));
    }
    Ok(())
}

pub(super) fn language_settings(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    let usage = format!(
        "用法  agenticos --language-settings [--json | set {} | set-input {} [--json]]",
        agenticos::LANGUAGES.join("|"), agenticos::INPUT_METHODS.join("|")
    );
    let json = match args {
        [] => false,
        [flag] if flag == "--json" => true,
        [flag] if flag == "--help" => {
            println!("{usage}");
            return Ok(());
        }
        [action, language] if action == "set" => {
            ensure!(agenticos::LANGUAGES.contains(&language.as_str()), "不支援的系統語言 {language}");
            let request = format!("\t{language}");
            desktop_request(b'L', request.as_bytes())
                .map_err(|(_, error)| anyhow::Error::msg(error))?;
            println!("系統語言\t{language}");
            return Ok(());
        }
        [action, method, tail @ ..] if action == "set-input"
            && (tail.is_empty() || matches!(tail, [flag] if flag == "--json")) => {
            ensure!(agenticos::INPUT_METHODS.contains(&method.as_str()), "不支援的輸入法 {method}");
            desktop_request(b'L', format!("\tinput\t{method}").as_bytes())
                .map_err(|(_, error)| anyhow::Error::msg(error))?;
            if tail.is_empty() {
                println!("輸入法\t{method}");
                return Ok(());
            }
            true
        }
        _ => bail!("{usage}"),
    };
    let mut socket = desktop_channel(b'L', &[])
        .map_err(|(_, message)| anyhow::Error::msg(message))?;
    let mut status = [0];
    socket.read_exact(&mut status).context("桌面未回報語言與輸入設定")?;
    ensure!(status[0] == 0, "桌面已鎖定或未提供語言設定查詢");
    let mut body = String::new();
    socket.take(257).read_to_string(&mut body)?;
    ensure!(body.len() <= 256, "語言設定回覆過長");
    let row = body.strip_suffix('\n').context("語言設定回覆未完整")?;
    let fields: Vec<_> = row.split('\t').collect();
    let ["v1", language, input, name, recognition, follow, rate] = fields.as_slice() else {
        bail!("語言設定回覆格式不符");
    };
    let tag = |value: &str| {
        !value.is_empty() && value.len() <= 24 &&
            value.bytes().all(|byte| byte.is_ascii_alphanumeric() || byte == b'-')
    };
    let follows = match *follow {
        "0" => false,
        "1" if language == recognition => true,
        _ => bail!("語音辨識語言狀態不符"),
    };
    let rate: u16 = rate.parse().context("朗讀語速格式不符")?;
    ensure!(
        tag(language) && tag(recognition) && desktop_id(input) &&
            !name.is_empty() && !name.chars().any(char::is_control) && (50..=150).contains(&rate),
        "語言、輸入法或朗讀語速回覆格式不符"
    );
    if let [action, method, _] = args && action == "set-input" {
        ensure!(*input == method.as_str(), "桌面回報的輸入法與指定項目不同");
    }
    if json {
        println!("{}", serde_json::json!({
            "system_language": language,
            "input_method": {"id":input,"name":name},
            "available_input_methods": agenticos::INPUT_METHODS,
            "speech_recognition_language": recognition,
            "speech_recognition_follows_system": follows,
            "speech_output_language": language,
            "speech_rate_percent": rate,
        }));
    } else {
        println!("系統語言\t{language}");
        println!("輸入方式\t{name} ({input})");
        println!("語音辨識語言\t{recognition}{}", if follows { "（跟隨系統語言）" } else { "" });
        println!("朗讀語言\t{language}");
        println!("朗讀語速\t{}.{:02}×",rate/100,rate%100);
    }
    Ok(())
}

fn window_response(request: &str) -> anyhow::Result<String> {
    use anyhow::{Context, ensure};
    const REPLY_LIMIT: usize = 8192;
    let mut channel = desktop_channel(b'W', request.as_bytes())
        .map_err(|(_, message)| anyhow::Error::msg(message))?;
    let mut status = [0u8; 1];
    channel
        .read_exact(&mut status)
        .context("桌面未回報視窗狀態")?;
    ensure!(status[0] == 0, "桌面已鎖定或未提供視窗管理服務");
    let mut body = String::new();
    channel
        .take((REPLY_LIMIT + 1) as u64)
        .read_to_string(&mut body)?;
    ensure!(
        body.len() <= REPLY_LIMIT && body.ends_with('\n'),
        "視窗回覆未完整"
    );
    Ok(body)
}

#[cfg(target_os = "linux")]
fn workspace_header<'a>(fields: &[&'a str]) -> anyhow::Result<(&'a str, &'a str, &'a str, &'a str, Vec<&'a str>)> {
    use agenticos::desktop::window_layout::{valid_workspace_revision, workspace_ids, workspace_name};
    use anyhow::{Context, bail, ensure};
    let ["d3", current, count, order, revision, names @ ..] = fields else {
        bail!("桌面服務未提供名稱和版本，請重新查詢");
    };
    let ids = workspace_ids(order).context("桌面順序不符")?;
    ensure!(
        valid_workspace_revision(revision) && revision.starts_with(ids[0])
            && count.parse::<usize>().ok() == Some(ids.len()) && ids.len() == names.len()
            && names.iter().all(|label| workspace_name::valid(label.as_bytes())),
        "桌面清單、名稱或版本不符"
    );
    Ok((current, count, order, revision, names.to_vec()))
}

fn virtual_desktops(command: &[String], json: bool) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --windows desktop list|new|new-background [--json]\n      agenticos --windows desktop switch|close 桌面編號 [--json]\n      agenticos --windows desktop rename 桌面編號 名稱 [--revision 清單版本] [--json]\n      使用單行名稱，至多 96 UTF-8 位元組。空字串清除自訂名稱。清單版本取自 list --json 的 revision。\n      agenticos --windows desktop reorder 原編號 新編號 [--order 清單順序] [--json]\n      移到指定的最終位置，保留原桌面的焦點。可用 list --json 取得 order，避免編號過期。\n      agenticos --windows desktop move 視窗ID[,視窗ID...]|focused 桌面編號|new [--json]\n      agenticos --windows desktop open 視窗ID[,視窗ID...] 背景桌面編號|new [--json]\n      open 支援 terminal、files、monitor、hardware、calculator、clock、text-editor、development，保留已開啟的視窗位置。\n      最多 8 個桌面。new 會切換至新桌面，new-background 會留在原桌面。move 搭配 new 會建立背景桌面並移入視窗，保留目前桌面。";
    const LIMIT: u8 = 8;
    if matches!(command, [help] if help == "--help") {
        println!("{USAGE}");
        return Ok(());
    }
    let number = |value: &str| -> anyhow::Result<u8> {
        let number: u8 = value.parse().with_context(|| format!("桌面編號須為 1 至 {LIMIT}"))?;
        ensure!((1..=LIMIT).contains(&number), "桌面編號須為 1 至 {LIMIT}");
        Ok(number)
    };
    let mut expected = None;
    let mut rename = None;
    let request = match command {
        [] => "desktop\tlist".to_owned(),
        [op, target, name, rest @ ..] if op == "rename" => {
            let target = number(target)?;
            ensure!(agenticos::desktop::window_layout::workspace_name::valid(name.as_bytes()),
                "桌面名稱須為單行，不含頭尾空白或控制字元，至多 96 UTF-8 位元組");
            let body;
            let revision = match rest {
                [] => {
                    body = window_response("desktop\tv3\tlist")?;
                    let fields: Vec<_> = body.lines().next().unwrap_or("").split('\t').collect();
                    let (_, _, _, version, labels) = workspace_header(&fields)?;
                    ensure!(usize::from(target) <= labels.len(), "找不到指定的桌面");
                    version
                }
                [flag, value] if flag == "--revision" => value,
                _ => bail!("{USAGE}"),
            };
            ensure!(agenticos::desktop::window_layout::valid_workspace_revision(revision), "桌面清單版本格式不符");
            rename = Some((usize::from(target) - 1, name.as_str()));
            format!("desktop\trename\t{target}\t{revision}\t{name}")
        }
        [op, source, target, rest @ ..] if op == "reorder" => {
            number(source)?;
            number(target)?;
            let body;
            let order = match rest {
                [] => {
                    body = window_response("desktop\tv2\tlist")?;
                    let fields: Vec<_> = body.lines().next().unwrap_or("").split('\t').collect();
                    let ["d2", _, count, order] = fields.as_slice() else {
                        bail!("桌面服務未提供順序，請先查詢桌面清單");
                    };
                    ensure!(order.split(',').count() == number(count)? as usize, "桌面數量不符");
                    *order
                }
                [flag, value] if flag == "--order" => value,
                _ => bail!("{USAGE}"),
            };
            expected = Some(agenticos::desktop::window_layout::reordered_workspaces(order, source, target)
                .context("請核對桌面順序與編號")?);
            format!("desktop\treorder\t{source}\t{target}\t{order}")
        }
        [op] if matches!(op.as_str(), "list" | "new" | "new-background") => format!("desktop\t{op}"),
        [op, value] if matches!(op.as_str(), "switch" | "close") => {
            format!("desktop\t{op}\t{}", number(value)?)
        }
        [op, id, value] if matches!(op.as_str(), "move" | "open") => {
            if op == "open" || id.contains(',') {
                let mut seen = std::collections::HashSet::new();
                ensure!(id.len() <= 128 && id.split(',').all(|key| agenticos::desktop::window_layout::valid_id(key) && key != "focused" && seen.insert(key)),
                    "請以逗號分隔不同的視窗 ID");
            } else {
                ensure!(agenticos::desktop::window_layout::valid_id(id), "視窗 ID 格式不符");
            }
            if value == "new" {
                format!("desktop\t{op}\t{id}\tnew")
            } else {
                format!("desktop\t{op}\t{id}\t{}", number(value)?)
            }
        }
        _ => bail!("{USAGE}"),
    };
    let mut body = window_response(&request.replacen("desktop\t", "desktop\tv3\t", 1))?;
    // 只有舊桌面明確拒絕版本指令時才使用舊格式。逾時及不完整回覆一律不重送。
    if body == "E\tdesktop-command\n" && rename.is_none() {
        body = window_response(&request.replacen("desktop\t", "desktop\tv2\t", 1))?;
        if body == "E\tdesktop-command\n" && expected.is_none() {
            body = window_response(&request)?;
        }
    }
    let mut rows = body.lines();
    let header = rows.next().context("桌面回覆未完整")?;
    match header {
        "E\tunsupported" => bail!("此程式不支援背景開啟"),
        "E\tforeground" => bail!("請指定其他桌面或 new"),
        "E\talready-open" => bail!("視窗已在其他桌面，請先查詢桌面清單"),
        "E\tdesktop-command" if rename.is_some() => {
            if json {
                println!("{}", serde_json::json!({"error":"desktop_rename_unsupported","execution_state":"not_dispatched","dispatched":false}));
            }
            bail!("目前的桌面服務不支援改名");
        }
        "E\tdesktop-changed" | "E\tdesktop-number" if rename.is_some() => {
            if json {
                println!("{}", serde_json::json!({"error":"desktop_list_changed","execution_state":"not_dispatched","dispatched":false}));
            }
            bail!("桌面清單已變更或編號超出範圍，請重新取得清單");
        }
        "E\tdesktop-order" => {
            if json {
                println!("{}", serde_json::json!({"error":"desktop_order_changed","execution_state":"not_dispatched","dispatched":false}));
            }
            bail!("桌面順序已變更，請重新取得清單");
        }
        "E\tdesktop-limit" => bail!("已建立最多 {LIMIT} 個虛擬桌面"),
        "E\tdesktop-number" => bail!("找不到指定的桌面"),
        "E\tlast-desktop" => bail!("至少需要保留一個桌面"),
        "E\tunknown" => bail!("找不到指定的視窗"),
        "E\tclosed" => bail!("指定的視窗目前已關閉"),
        "E\tunavailable" => bail!("目前無法執行這項桌面操作"),
        _ => {}
    }
    let fields: Vec<_> = header.split('\t').collect();
    let mut names = Vec::new();
    let mut revision = None;
    let (current, count, order) = match fields.as_slice() {
        ["d1", current, count] if expected.is_none() && rename.is_none() => (*current, *count, None),
        ["d2", current, count, order] if rename.is_none() => (*current, *count, Some(*order)),
        ["d3", ..] => {
            let (current, count, order, stamp, labels) = workspace_header(&fields)?;
            if let Some((index, name)) = rename {
                ensure!(labels.get(index) == Some(&name), "未確認桌面名稱，請重新查詢");
            }
            revision = Some(stamp);
            names = labels;
            (current, count, Some(order))
        }
        _ => bail!("虛擬桌面回覆格式不符"),
    };
    if let Some(order) = order {
        let ids = agenticos::desktop::window_layout::workspace_ids(order).context("桌面順序不符")?;
        ensure!(ids.len() == number(count)? as usize, "桌面清單數量不符");
        ensure!(expected.as_deref().is_none_or(|value| value == order), "未確認桌面順序，請重新查詢");
    }
    let (current, count) = (number(current)?, number(count)?);
    ensure!(current <= count, "目前的桌面編號超出範圍");
    #[derive(Serialize)]
    struct DesktopWindow<'a> {
        id: &'a str,
        minimized: bool,
    }
    #[derive(Serialize)]
    struct Desktop<'a> {
        number: u8,
        #[serde(skip_serializing_if = "Option::is_none")]
        name: Option<&'a str>,
        windows: Vec<DesktopWindow<'a>>,
    }
    let mut desktops: Vec<_> = (1..=count)
        .map(|number| Desktop {
            number,
            name: names.get(usize::from(number - 1)).copied().filter(|name| !name.is_empty()),
            windows: Vec::new(),
        })
        .collect();
    for row in rows {
        let mut fields = row.split('\t');
        let (Some(index), Some(id), Some(minimized), None) =
            (fields.next(), fields.next(), fields.next(), fields.next())
        else {
            bail!("桌面視窗欄位不符");
        };
        let index = number(index)?;
        ensure!(
            index <= count && agenticos::desktop::window_layout::valid_id(id) && matches!(minimized, "0" | "1"),
            "桌面視窗欄位不符"
        );
        desktops[usize::from(index - 1)]
            .windows
            .push(DesktopWindow {
                id,
                minimized: minimized == "1",
            });
    }
    if json {
        let mut result = serde_json::json!({"current":current,"desktops":desktops});
        if let Some(stamp) = revision {
            result["revision"] = stamp.into();
        }
        if let Some(order) = order {
            result["order"] = order.into();
        }
        println!("{result}");
    } else {
        for desktop in desktops {
            println!(
                "桌面 {}{}{}",
                desktop.number,
                desktop.name.map(|name| format!(" · {name}")).unwrap_or_default(),
                if desktop.number == current {
                    "（目前）"
                } else {
                    ""
                }
            );
            for window in desktop.windows {
                println!(
                    "  {}{}",
                    window.id,
                    if window.minimized {
                        "（已最小化）"
                    } else {
                        ""
                    }
                );
            }
        }
    }
    Ok(())
}

pub(super) fn windows(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --windows list [--all|--details] [--json]\n      agenticos --windows pin|unpin 視窗ID [--json]\n      agenticos --windows focus|minimize|minimize-others|restore-others|undo-layout|redo-layout|layout-history|geometry 視窗ID [--json]\n      agenticos --windows tile 視窗ID 位置 [--json]\n      agenticos --windows arrange left-main|right-main|top-main|bottom-main|thirds|rows|left-stack|right-stack|top-stack|bottom-stack|grid 視窗ID清單 [--json]\n      ID 用逗號分隔。雙窗 main 格局第一窗在指定方向占三分之二，第二窗占其餘三分之一。thirds 左中右、rows 上中下、各 stack 格局第一窗在指定方向，另兩窗由上到下或由左到右、grid 由上而下每列從左到右。\n      agenticos --windows swap 第一個視窗ID 第二個視窗ID [--json]  交換同桌面兩個未最小化視窗的位置與尺寸，保留焦點。\n      agenticos --windows pair columns|rows 第一個視窗ID 第二個視窗ID [比例百分比] [--json]\n      agenticos --windows split columns|rows 百分比 [--json]\n      agenticos --windows desktop --help\n  加上 --all 可列出設定與對話框。--details 另顯示桌面編號、WebView 應用程式 ID 和視窗標題。\n  位置可用 left、right、top、bottom、top-left、top-right、bottom-left、bottom-right、left-third、center-third、right-third、left-two-thirds、right-two-thirds、top-third、middle-third、bottom-third、top-two-thirds、bottom-two-thirds、center、maximized、floating。三欄貼齊使用 left-third、center-third、right-third。跨兩欄可用 left-two-thirds 或 right-two-thirds。center 以浮動尺寸置中，floating 還原原位置。tile 可依視窗 ID 排列其他桌面的視窗，保留目前桌面、焦點及最小化狀態。\n  同一桌面的兩個視窗可並排，第一個位於左側或上方。背景並排不會切換桌面。";
    if matches!(args, [help] if help == "--help") {
        println!("{USAGE}");
        return Ok(());
    }
    let json = args.last().is_some_and(|flag| flag == "--json");
    let command = &args[..args.len() - usize::from(json)];
    if let [mode, rest @ ..] = command && mode == "desktop" {
        return virtual_desktops(rest,json);
    }
    let valid = agenticos::desktop::window_layout::valid_id;
    let request = match command {
        [] if !json => "list".into(),
        [op] if op == "list" => "list".into(),
        [op, flag] if op == "list" && flag == "--all" => "list-all".into(),
        [op, flag] if op == "list" && flag == "--details" => "list-details".into(),
        [op, id] if matches!(op.as_str(), "geometry" | "layout-history" | "undo-layout" | "redo-layout" | "focus" | "minimize" | "minimize-others" | "restore-others" | "pin" | "unpin") => {
            ensure!(valid(id) && (id != "focused" || !matches!(op.as_str(), "layout-history" | "undo-layout" | "redo-layout")), "視窗 ID 格式不符");
            format!("{op}\t{id}")
        }
        [op, first, second] if op == "swap" => {
            ensure!(agenticos::desktop::window_layout::valid_swap(first, second), "請指定兩個不同的視窗 ID");
            format!("swap\t{first}\t{second}")
        }
        [op, layout, ids] if op == "arrange" => {
            ensure!(agenticos::desktop::window_layout::placements(layout,ids).is_some(), "請依格局指定兩至四個不同的視窗 ID");
            format!("arrange\t{layout}\t{ids}")
        }
        [op, id, placement] if op == "tile" => {
            ensure!(valid(id), "視窗 ID 格式不符");
            ensure!(valid(placement), "視窗位置格式不符");
            format!("tile\t{id}\t{placement}")
        }
        [op, axis, first, second, ratio @ ..] if op == "pair" && ratio.len() <= 1 && matches!(axis.as_str(), "columns" | "rows") => {
            ensure!(valid(first) && valid(second) && first != second, "請指定兩個不同的視窗 ID");
            let mut pair = format!("pair\t{axis}\t{first}\t{second}");
            if let [value] = ratio {
                let percent: u8 = value.parse().context(USAGE)?;
                ensure!(percent <= 100, "比例須在 0% 至 100% 之間");
                pair.push_str(&format!("\t{percent}"));
            }
            pair
        }
        [op, axis, percent] if op == "split" && matches!(axis.as_str(), "columns" | "rows") => {
            let percent: u8 = percent.parse().context(USAGE)?;
            ensure!(percent <= 100, "比例須在 0% 至 100% 之間");
            format!("split\t{axis}\t{percent}")
        }
        _ => bail!("{USAGE}"),
    };
    let body = window_response(&request)?;
    let mut lines = body.lines();
    if let [op, first, second] = command && op == "swap" && !body.starts_with("E\t") {
        use agenticos::desktop::window_layout::{Geometry, Swap};
        let desktop = lines.next().and_then(|line| line.strip_prefix("swap\t"))
            .context("缺少交換結果")?.parse()?;
        let mut row = || -> anyhow::Result<Geometry> {
            let fields: Vec<_> = lines.next().context("缺少視窗位置")?.split('\t').collect();
            ensure!(fields.len() == 6, "視窗欄位不符");
            Ok(Geometry { id: fields[0].into(), placement: fields[1].into(),
                x: fields[2].parse()?, y: fields[3].parse()?,
                width: fields[4].parse()?, height: fields[5].parse()? })
        };
        let swap = Swap { desktop, before: [row()?, row()?], windows: [row()?, row()?] };
        ensure!(lines.next().is_none() && swap.verified(first, second), "交換結果不符，請先核對視窗位置");
        if json {
            println!("{}", serde_json::to_string(&swap)?);
        } else {
            println!("桌面 {desktop}");
            for w in swap.windows {
                println!("{}\t{}\t{},{}\t{}×{}", w.id, w.placement, w.x, w.y, w.width, w.height);
            }
        }
        return Ok(());
    }
    if matches!(command, [op, _] if op=="layout-history") {
        let h=agenticos::desktop::window_layout::history(&body).context("無法讀取這個視窗所屬桌面的排列紀錄")?;
        if json {
            println!("{}", serde_json::to_string(&h)?);
        } else {
            println!("桌面 {}，上限 {} 步",h.desktop,h.limit);
            for (name, direction) in [("復原",h.undo),("重做",h.redo)] {
                let status=if direction.available { "可執行" } else { "無法執行" };
                println!("{name}\t{} 步\t{status}\t{}",direction.steps,direction.ids.join(","));
            }
        }
        return Ok(());
    }
    match lines.next() {
        Some(line) if line.starts_with("undo\t") || line.starts_with("redo\t") => {
            let [action, id] = command else { bail!("未要求復原或重做視窗排列") };
            let (desktop, count) = line[5..].split_once('\t').context("缺少排列視窗數量")?;
            let desktop: u8 = desktop.parse()?;
            let count: usize = count.parse()?;
            let mut windows = Vec::new();
            let mut seen = std::collections::BTreeSet::new();
            let expected = if line.starts_with("redo") { "redo-layout" } else { "undo-layout" };
            ensure!(action == expected && (1..=8).contains(&desktop), "視窗排列回覆不符");
            for row in lines {
                let fields: Vec<_> = row.split('\t').collect();
                ensure!(fields.len() == 6 && valid(fields[0]) && fields[0] != "focused"
                    && seen.insert(fields[0]) && agenticos::desktop::window_layout::WINDOW_POSITIONS.contains(&fields[1]),
                    "排列視窗資料無效");
                let g = WindowGeometry { id:fields[0], placement:fields[1], x:fields[2].parse()?,
                    y:fields[3].parse()?, width:fields[4].parse()?, height:fields[5].parse()? };
                ensure!(g.width > 0 && g.height > 0, "排列尺寸無效");
                windows.push(g);
            }
            ensure!(windows.len() == count && seen.contains(id.as_str()), "排列清單不符，請先核對視窗位置");
            if json {
                println!("{}", serde_json::json!({"action":action,"id":id,"desktop":desktop,"windows":windows}));
            } else {
                println!("桌面 {desktop}");
                for g in windows {
                    println!("{}\t{}\t{},{}\t{}×{}", g.id,g.placement,g.x,g.y,g.width,g.height);
                }
            }
            return Ok(());
        }
        Some("E\thistory") => bail!("這個視窗沒有可執行的排列紀錄，請用 layout-history 核對參與視窗與可用狀態"),
        Some(line) if line.starts_with("others\t") => {
            let [action, id] = command else { bail!("未要求管理其他視窗") };
            ensure!(matches!(action.as_str(), "minimize-others" | "restore-others")
                && line[7..] == request, "視窗回覆與要求不符");
            let changed: Vec<_> = lines.collect();
            let mut unique = std::collections::BTreeSet::new();
            ensure!(changed.iter().all(|&key| valid(key) && key != id && unique.insert(key)),
                    "其他視窗清單無效");
            if json {
                println!("{}", serde_json::json!({"action":action,"window":{"id":id,"active":true},
                                                   "changed":changed}));
            } else {
                println!("{action}\t{id}\t{}", changed.len());
                for key in changed { println!("{key}"); }
            }
            return Ok(());
        }
        Some(line) if line.starts_with("layout\t") => {
            let [_, layout, ids] = command else { bail!("未要求群組排列") };
            let slots = agenticos::desktop::window_layout::placements(layout,ids).context(USAGE)?;
            let desktop: u8 = line[7..].parse()?;
            ensure!((1..=8).contains(&desktop), "桌面編號無效");
            let mut windows = Vec::with_capacity(slots.len());
            for (id, &placement) in ids.split(',').zip(slots) {
                let fields: Vec<_> = lines.next().context("缺少排列結果")?.split('\t').collect();
                ensure!(fields.len()==6 && fields[0]==id && fields[1]==placement, "視窗排列結果不符");
                let g = WindowGeometry { id, placement, x:fields[2].parse()?, y:fields[3].parse()?,
                    width:fields[4].parse()?, height:fields[5].parse()? };
                ensure!(g.width>0 && g.height>0, "視窗尺寸無效");
                windows.push(g);
            }
            ensure!(lines.next().is_none(), "視窗排列數量不符");
            if json {
                println!("{}", serde_json::json!({"desktop":desktop,"layout":layout,"ids":ids,"windows":windows}));
            } else {
                for g in windows {
                    println!("{}\t{}\t{}\t{}\t{}\t{}",g.id,g.placement,g.x,g.y,g.width,g.height);
                }
            }
            return Ok(());
        }
        Some("E\tlayout") => bail!("請依格局指定兩至四個不同的視窗 ID"),
        Some(line) if line.starts_with("g\t") => {
            let fields: Vec<_> = line[2..].split('\t').collect();
            let [id, placement, x, y, width, height] = fields.as_slice() else {
                bail!("視窗位置欄位格式不符");
            };
            ensure!(lines.next().is_none() && valid(id) && valid(placement), "視窗位置回覆格式不符");
            let geometry = WindowGeometry {
                id, placement, x: x.parse()?, y: y.parse()?,
                width: width.parse()?, height: height.parse()?,
            };
            ensure!(geometry.width > 0 && geometry.height > 0, "視窗尺寸格式不符");
            if json {
                println!("{}", serde_json::to_string(&geometry)?);
            } else {
                println!("{id}\t{placement}\t{x}\t{y}\t{width}\t{height}");
            }
            return Ok(());
        }
        Some(line) if line.starts_with("s\t") => {
            let (axis, position) = line[2..].split_once('\t').context("分隔線回覆欄位不符")?;
            ensure!(matches!(axis, "columns" | "rows") && lines.next().is_none(), "分隔線回覆格式不符");
            let position: u32 = position.parse()?;
            if json {
                println!("{}", serde_json::json!({"axis":axis,"position":position}));
            } else {
                println!("{axis}\t{position}");
            }
            return Ok(());
        }
        Some(line) if line.starts_with("a\t") => {
            let fields: Vec<_> = line[2..].split('\t').collect();
            let [axis, first, second, position] = fields.as_slice() else {
                bail!("視窗並排回覆格式不符");
            };
            ensure!(matches!(*axis,"columns" | "rows") && valid(first) && valid(second)
                && first != second && lines.next().is_none(), "視窗並排回覆格式不符");
            let position: u32 = position.parse()?;
            if json {
                println!("{}", serde_json::json!({"axis":axis,"first":first,"second":second,"position":position}));
            } else {
                println!("{axis}\t{first}\t{second}\t{position}");
            }
            return Ok(());
        }
        Some("v1") => {}
        Some("E\tunknown") => bail!("無法識別這個視窗 ID"),
        Some("E\tclosed") => bail!("指定的視窗目前已關閉"),
        Some("E\tplacement") => bail!("無法識別指定的排列位置"),
        Some("E\tpair") => bail!("請選擇有效的並排方向與兩個不同的視窗 ID"),
        Some("E\tsplit") => bail!("分隔線方向或比例不符"),
        Some("E\tadjacent") => bail!("目前沒有可調整分隔線的相鄰貼齊視窗"),
        Some("E\tsize") => bail!("目前的工作區無法容納這個視窗的最小尺寸"),
        Some("E\tunavailable") => bail!("桌面暫時無法執行這項視窗操作"),
        _ => bail!("視窗回覆格式不符"),
    }
    let bit = |value| match value {
        "0" => Ok(false),
        "1" => Ok(true),
        _ => bail!("視窗狀態格式不符"),
    };
    let mut rows = Vec::new();
    for line in lines {
        let mut fields = line.split('\t');
        let (Some(id), Some(pinned), Some(minimized), Some(active)) = (
            fields.next(), fields.next(), fields.next(), fields.next(),
        ) else {
            bail!("視窗欄位格式不符");
        };
        ensure!(valid(id), "視窗 ID 格式不符");
        let (desktop, app_id, title) = if request == "list-details" {
            let number: u8 = fields.next().context("缺少桌面編號")?.parse()?;
            ensure!(number <= 8, "桌面編號無效");
            let app = fields.next().context("缺少應用程式欄位")?;
            let title = fields.next().context("缺少標題欄位")?;
            ((number != 0).then_some(number), (!app.is_empty()).then_some(app), (!title.is_empty()).then_some(title))
        } else { (None,None,None) };
        ensure!(fields.next().is_none(), "視窗欄位格式不符");
        rows.push(WindowReading {
            id, desktop, app_id, title,
            pinned: bit(pinned)?,
            minimized: bit(minimized)?,
            active: bit(active)?,
        });
    }
    if json {
        println!("{}", serde_json::to_string(&rows)?);
    } else if rows.is_empty() {
        let message = if matches!(request.as_str(),"list-all" | "list-details") {
            "目前沒有開啟的視窗"
        } else {
            "目前沒有可置頂的視窗"
        };
        println!("{message}");
    } else {
        let details = request == "list-details";
        println!("視窗 ID\t置頂\t最小化\t作用中{}",if details {"\t桌面\t應用程式\t標題"} else {""});
        let label = |value| if value { "是" } else { "否" };
        for row in rows {
            print!("{}\t{}\t{}\t{}",row.id,label(row.pinned),label(row.minimized),label(row.active));
            if details {
                print!("\t{}\t{}\t{}",row.desktop.map(|n|n.to_string()).unwrap_or_default(),row.app_id.unwrap_or_default(),row.title.unwrap_or_default());
            }
            println!();
        }
    }
    Ok(())
}

pub(super) fn timer(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    use agenticos::desktop::timer_control::{Reading, Receipt, valid_title};
    let receipt = args.first().is_some_and(|v| v == "--receipt-json");
    let args = &args[usize::from(receipt)..];
    let report = |result: Receipt| -> anyhow::Result<()> {
        println!("{}", serde_json::to_string(&result)?);
        Ok(())
    };
    const USAGE: &str = "用法  agenticos --timer presets [--json]\n      agenticos --timer save-preset 格號 秒數 [名稱] [--json]\n      agenticos --timer start-preset|reset-preset 格號 [--json]\n      agenticos --timer list|pause-all|resume-all|reset-paused|restart-finished|clear-finished [--json]\n      agenticos --timer start 秒數 [名稱] [--json]\n      agenticos --timer rename ID 名稱 [--json]\n      agenticos --timer pause|resume|reset|restart|add-minute|subtract-minute|duplicate|cancel ID [--json]";
    if matches!(args, [help] if help == "--help") {
        println!("{USAGE}");
        return Ok(());
    }
    let json = !receipt && args.last().is_some_and(|option| option == "--json");
    let command = &args[..args.len() - usize::from(json)];
    let preset = agenticos::desktop::timer_control::presets::Request::parse(command);
    let request = match command {
        [verb] if verb == "list" || agenticos::desktop::timer_control::GROUP_ACTIONS.contains(&verb.as_str()) => verb.clone(),
        [verb, value] | [verb, value, _] if verb == "start" => {
            let seconds: u32 = value.parse().context(USAGE)?;
            ensure!(
                (1..=86400).contains(&seconds),
                "請設定 1 秒到 24 小時的時間"
            );
            let title = command.get(2).map_or("", String::as_str);
            ensure!(
                valid_title(title),
                "名稱須在 80 個位元組以內"
            );
            format!("start\t{seconds}\t{title}")
        }
        [verb, id, title] if verb == "rename" => {
            let id: u64 = id.parse().context(USAGE)?;
            ensure!(id > 0 && valid_title(title), "{USAGE}");
            format!("rename\t{id}\t{title}")
        }
        [verb, id] if agenticos::desktop::timer_control::ACTIONS.contains(&verb.as_str()) => {
            let id: u64 = id.parse().context(USAGE)?;
            ensure!(id > 0, "{USAGE}");
            format!("{verb}\t{id}")
        }
        _ => preset.as_ref().context(USAGE)?.wire(),
    };
    let mut channel = match start_desktop_request(b'z', request.as_bytes()) {
        Ok(channel) => channel,
        Err(RequestFailure::Before(..)) if receipt => return report(Receipt::NotDispatched),
        Err(error) => return Err(anyhow::Error::msg(error.legacy().1)),
    };
    let mut status = [0u8; 1];
    channel
        .read_exact(&mut status)
        .context("桌面未回報計時器狀態")?;
    if receipt && status[0] != 0 {
        return report(Receipt::Rejected("desktop_locked_or_unavailable".into()));
    }
    ensure!(status[0] == 0, "桌面已鎖定或未提供計時器服務");
    let mut body = String::new();
    channel.take(1201).read_to_string(&mut body)?;
    ensure!(
        body.len() <= 1200 && body.ends_with('\n'),
        "計時器回覆未完整"
    );
    let mut lines = body.lines();
    match lines.next() {
        Some("presets-v1") => {
            let rows = preset.context("未要求常用時間")?.rows(lines)?;
            if receipt {
                println!("{}", serde_json::to_string(&Receipt::Applied(rows))?);
            } else if json {
                println!("{}", serde_json::to_string(&rows)?);
            } else {
                println!("SLOT\tDURATION_S\tCUSTOM\tTIMER_ID\tTITLE");
                for row in rows {
                    let id = row.timer_id.map(|n| n.to_string()).unwrap_or_default();
                    println!("{}\t{}\t{}\t{}\t{}",row.slot,row.duration_seconds,row.custom,id,row.title);
                }
            }
            return Ok(());
        }
        Some("v1") if preset.is_none() => {}
        Some(line) if receipt && matches!(line, "E\tfull" | "E\tinvalid" | "E\tstate" | "E\tio") => {
            return report(Receipt::Rejected(line[2..].to_owned()));
        }
        Some("E\tfull") => bail!("請先移除一個計時器"),
        Some("E\tinvalid") => bail!("計時器參數無效"),
        Some("E\tstate") => bail!("指定的計時器不存在或狀態已變更"),
        Some("E\tio") => bail!("無法儲存計時器"),
        _ => bail!("計時器回覆格式不符"),
    }
    let mut timers = Vec::new();
    for line in lines {
        let fields: Vec<_> = line.split('\t').collect();
        let [id, duration, left, state, title] = fields.as_slice() else {
            bail!("計時器欄位不符");
        };
        ensure!(
            matches!(*state, "running" | "paused" | "finished"),
            "計時器狀態不符"
        );
        timers.push(Reading {
            id: id.parse()?,
            duration_seconds: duration.parse()?,
            remaining_ms: left.parse()?,
            state: (*state).to_owned(),
            title: (*title).to_owned(),
        });
    }
    if receipt { return report(Receipt::Applied(timers)); }
    if json {
        println!("{}", serde_json::to_string(&timers)?);
    } else {
        println!("ID\tSTATE\tREMAINING_MS\tDURATION_S\tTITLE");
        for timer in timers {
            println!(
                "{}\t{}\t{}\t{}\t{}",
                timer.id, timer.state, timer.remaining_ms, timer.duration_seconds, timer.title
            );
        }
    }
    Ok(())
}

use agenticos::desktop::alarm_control::{ALARM_DAYS, AlarmReading, alarm_schedule, clock_minutes};

pub(super) fn alarm(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    use agenticos::desktop::timer_control::Receipt;
    let receipt = args.first().is_some_and(|v| v == "--receipt-json");
    let args = &args[usize::from(receipt)..];
    let report = |result: Receipt<AlarmReading>| -> anyhow::Result<()> {
        println!("{}", serde_json::to_string(&result)?);
        Ok(())
    };
    const USAGE: &str = "用法  agenticos --alarm [list|open] [--json]\n\
          agenticos --alarm add HH:MM once|daily|weekdays|weekends|mon,wed [名稱] [--json]\n\
          agenticos --alarm edit ID HH:MM once|daily|weekdays|weekends|mon,wed [名稱] [--json]\n\
          agenticos --alarm enable|disable|remove|snooze|snooze-5|snooze-15|snooze-30|cancel-snooze|dismiss|skip|unskip ID [--json]";
    if matches!(args, [help] if help == "--help" || help == "-h") {
        writeln!(io::stdout().lock(), "{USAGE}")?;
        return Ok(());
    }
    let (args, json) = match args.split_last() {
        Some((flag, rest)) if !receipt && flag == "--json" => (rest, true),
        _ => (args, false),
    };
    let positive_id = |value: &str| -> anyhow::Result<u64> {
        let id = value.parse().context("鬧鐘 ID 無效")?;
        ensure!(id > 0, "鬧鐘 ID 無效");
        Ok(id)
    };
    let schedule = |id, time: &str, repeat: &str, title: &[String]| -> anyhow::Result<String> {
        ensure!(title.len() <= 1, "{USAGE}");
        let title = title.first().map_or("", String::as_str);
        ensure!(
            title.len() <= 80 && !title.chars().any(char::is_control),
            "名稱最多 80 個 UTF-8 位元組"
        );
        let (minute, weekdays) = alarm_schedule(time, repeat)?;
        Ok(format!("set\t{id}\t{minute}\t{weekdays}\t{title}"))
    };
    let request = match args {
        [] => "list".into(),
        [verb] if matches!(verb.as_str(), "list" | "open") => verb.clone(),
        [verb, time, repeat, title @ ..] if verb == "add" => schedule(0, time, repeat, title)?,
        [verb, id, time, repeat, title @ ..] if verb == "edit" => {
            schedule(positive_id(id)?, time, repeat, title)?
        }
        [verb, id] if agenticos::desktop::alarm_control::ACTIONS.contains(&verb.as_str()) => {
            format!("{verb}\t{}", positive_id(id)?)
        }
        _ => bail!("{USAGE}"),
    };
    let mut channel = match start_desktop_request(b'a', request.as_bytes()) {
        Ok(channel) => channel,
        Err(RequestFailure::Before(..)) if receipt => return report(Receipt::NotDispatched),
        Err(error) => return Err(anyhow::Error::msg(error.legacy().1)),
    };
    let mut status = [0u8; 1];
    channel
        .read_exact(&mut status)
        .context("桌面未回報鬧鐘狀態")?;
    if receipt && status[0] != 0 {
        return report(Receipt::Rejected("desktop_locked_or_unavailable".into()));
    }
    ensure!(status[0] == 0, "請從已解鎖且支援鬧鐘的桌面帳號執行");
    let mut body = String::new();
    channel.take(2305).read_to_string(&mut body)?;
    ensure!(body.len() <= 2304 && body.ends_with('\n'), "鬧鐘回覆未完整");
    let mut lines = body.lines();
    match lines.next() {
        Some("v1") => {}
        Some(line) if receipt && matches!(line, "E\tfull" | "E\tinvalid" | "E\tstate" | "E\tio") => {
            return report(Receipt::Rejected(line[2..].to_owned()));
        }
        Some("E\tinvalid") => bail!("請確認鬧鐘時間及名稱長度"),
        Some("E\tfull") => bail!("請先移除一個鬧鐘"),
        Some("E\tstate") => bail!("鬧鐘不存在或狀態已變更"),
        Some("E\tio") => bail!("無法讀取或儲存鬧鐘"),
        _ => bail!("鬧鐘回覆格式不符"),
    }
    let mut alarms = Vec::new();
    for row in lines {
        let fields: Vec<_> = row.split('\t').collect();
        let [id, minute, weekdays, next, snooze, ringing, title, extra @ ..] = fields.as_slice() else {
            bail!("鬧鐘欄位不符");
        };
        let id = positive_id(id)?;
        let minute: u16 = minute.parse()?;
        let weekdays: u8 = weekdays.parse()?;
        let next: u64 = next.parse()?;
        let snooze: u64 = snooze.parse()?;
        let skipped = match extra {
            [] => None,
            [value] => {
                let at: u64 = value.parse()?;
                ensure!(at > 0 && at < next && weekdays != 0 && snooze == 0 && *ringing == "0", "略過鬧鐘時間不符");
                Some(at)
            }
            _ => bail!("鬧鐘欄位不符"),
        };
        ensure!(
            minute < 1440
                && weekdays <= 127
                && matches!(*ringing, "0" | "1")
                && title.len() <= 80
                && !title.chars().any(char::is_control),
            "鬧鐘狀態不符"
        );
        alarms.push(AlarmReading {
            id,
            time: format!("{:02}:{:02}", minute / 60, minute % 60),
            weekdays: ALARM_DAYS
                .iter()
                .enumerate()
                .filter_map(|(i, day)| (weekdays & (1 << i) != 0).then(|| (*day).to_owned()))
                .collect(),
            enabled: next != 0,
            next_unix_seconds: (next != 0).then_some(next),
            skipped_unix_seconds: skipped,
            snoozed_until_unix_seconds: (snooze != 0).then_some(snooze),
            ringing: *ringing == "1",
            title: (*title).to_owned(),
        });
    }
    if receipt { return report(Receipt::Applied(alarms)); }
    let mut output = io::BufWriter::new(io::stdout().lock());
    if json {
        writeln!(output, "{}", serde_json::to_string(&alarms)?)?;
    } else if request == "open" {
        writeln!(output, "已開啟鬧鐘")?;
    } else {
        writeln!(output, "ID\t時間\t重複\t狀態\t下次響鈴\t名稱")?;
        for alarm in alarms {
            let status = if alarm.ringing {
                "響鈴中"
            } else if alarm.snoozed_until_unix_seconds.is_some() {
                "稍後提醒"
            } else if alarm.skipped_unix_seconds.is_some() {
                "略過一次"
            } else if alarm.enabled {
                "開啟"
            } else {
                "關閉"
            };
            let next = alarm
                .next_unix_seconds
                .into_iter()
                .chain(alarm.snoozed_until_unix_seconds)
                .min()
                .map_or_else(|| "—".to_owned(), |seconds| seconds.to_string());
            let repeat = if alarm.weekdays.is_empty() {
                "單次".to_owned()
            } else {
                alarm.weekdays.join(",")
            };
            writeln!(
                output,
                "{}\t{}\t{}\t{status}\t{next}\t{}",
                alarm.id, alarm.time, repeat, alarm.title
            )?;
        }
    }
    if let Err(error) = output.flush()
        && error.kind() != io::ErrorKind::BrokenPipe
    {
        return Err(error.into());
    }
    Ok(())
}

pub(super) fn stopwatch(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    use agenticos::{desktop::stopwatch_control::{ACTIONS, StopwatchLap, StopwatchReading, lap_summary}, desktop::timer_control::Receipt};
    let receipt = args.first().is_some_and(|v| v == "--receipt-json");
    let args = &args[usize::from(receipt)..];
    let report = |result: Receipt<StopwatchReading>| -> anyhow::Result<()> {
        println!("{}", serde_json::to_string(&result)?);
        Ok(())
    };
    const USAGE: &str = "用法  agenticos --stopwatch [status|start|pause|resume|lap|undo|reset] [--json]\n      agenticos --stopwatch [status] --csv\nundo 撤銷最後一圈，保留總時間及計時狀態。";
    if matches!(args, [help] if help == "--help") {
        println!("{USAGE}");
        return Ok(());
    }
    let json = args.last().is_some_and(|option| option == "--json");
    let csv = args.last().is_some_and(|option| option == "--csv");
    let action = match &args[..args.len() - usize::from(json || csv)] {
        [] => "status",
        [verb] if verb == "status" || ACTIONS.contains(&verb.as_str()) => {
            verb.as_str()
        }
        _ => bail!("{USAGE}"),
    };
    ensure!(!csv || action == "status", "{USAGE}");
    ensure!(!receipt || (!csv && !json && action != "status"), "{USAGE}");
    let mut channel = match start_desktop_request(b'Z', action.as_bytes()) {
        Ok(channel) => channel,
        Err(RequestFailure::Before(..)) if receipt => return report(Receipt::NotDispatched),
        Err(error) => return Err(anyhow::Error::msg(error.legacy().1)),
    };
    let mut status = [0];
    channel
        .read_exact(&mut status)
        .context("桌面未回報碼表狀態")?;
    if receipt && status[0] != 0 {
        return report(Receipt::Rejected("desktop_locked_or_unavailable".into()));
    }
    ensure!(status[0] == 0, "桌面已鎖定或未提供碼表服務");
    let mut body = String::new();
    channel.take(4097).read_to_string(&mut body)?;
    ensure!(body.len() <= 4096 && body.ends_with('\n'), "碼表回覆未完整");
    let mut lines = body.lines();
    let head = lines.next().context("缺少碼表狀態")?;
    if receipt && matches!(head, "E\tstate" | "E\tfull") && lines.clone().next().is_none() {
        return report(Receipt::Rejected(head[2..].into()));
    }
    if head == "E\tstate" {
        bail!("碼表目前無法執行這個操作");
    }
    if head == "E\tfull" {
        bail!("碼表最多可記錄 64 圈");
    }
    let mut fields = head.split('\t');
    let (Some("v1"), Some(state @ ("idle" | "running" | "paused")), Some(elapsed), None) =
        (fields.next(), fields.next(), fields.next(), fields.next())
    else {
        bail!("碼表回覆格式不符");
    };
    let elapsed_ms = elapsed.parse()?;
    ensure!(elapsed_ms <= i64::MAX as u64, "碼表時間超出範圍");
    let mut reading = StopwatchReading {
        state: state.into(),
        elapsed_ms,
        laps: Vec::new(),
        summary: None,
    };
    let mut previous = 0;
    for (index, line) in lines.enumerate() {
        let total_ms: u64 = line.parse()?;
        ensure!(
            index < 64 && total_ms >= previous && total_ms <= elapsed_ms,
            "碼表分圈資料不符"
        );
        reading.laps.push(StopwatchLap {
            lap: index + 1,
            delta_ms: agenticos::desktop::stopwatch_control::lap_delta(reading.laps.last(), total_ms - previous),
            split_ms: total_ms - previous,
            total_ms,
        });
        previous = total_ms;
    }
    if csv {
        let mut output = io::BufWriter::new(io::stdout().lock());
        writeln!(output, "lap,split_ms,total_ms")?;
        for lap in reading.laps {
            writeln!(output, "{},{},{}", lap.lap, lap.split_ms, lap.total_ms)?;
        }
        output.flush()?;
    } else if json || receipt {
        reading.summary = lap_summary(&reading.laps);
        if receipt { return report(Receipt::Applied(vec![reading])); }
        println!("{}", serde_json::to_string(&reading)?);
    } else {
        println!("STATE\tELAPSED_MS\n{state}\t{elapsed_ms}");
        if !reading.laps.is_empty() {
            println!("LAP\tSPLIT_MS\tTOTAL_MS\tDELTA_MS");
            for lap in reading.laps {
                println!("{}\t{}\t{}\t{}", lap.lap, lap.split_ms, lap.total_ms, lap.delta_ms.map_or_else(|| "-".to_owned(), |d| format!("{d:+}")));
            }
        }
    }
    Ok(())
}

pub(super) fn stop_recording() -> anyhow::Result<()> {
    use anyhow::{Context, ensure};
    let mut channel = desktop_channel(b's', b"stop-recording")
        .map_err(|(_, error)| anyhow::Error::msg(error))?;
    let mut status = [0u8; 1];
    channel.read_exact(&mut status).context("桌面未回報錄影狀態")?;
    ensure!(status[0] == 0, "目前沒有可停止的錄影");
    Ok(())
}

pub(super) fn capture(request: &[u8], clipboard: bool, wait: Option<Duration>) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    let mut channel =
        desktop_channel(b's', request).map_err(|(_, error)| anyhow::Error::msg(error))?;
    channel.set_read_timeout(wait)?;
    let mut status = [0u8; 1];
    channel.read_exact(&mut status).context("桌面未回報螢幕擷取結果")?;
    if clipboard && status[0] == 5 {
        bail!("截圖超過圖片剪貼簿上限，請擷取較小的區域");
    }
    if status[0] == 6 {
        bail!("螢幕擷取已取消");
    }
    ensure!(status[0] == 0, "無法擷取畫面，請確認桌面狀態、擷取範圍與輸出路徑");
    if clipboard {
        ensure!(channel.read(&mut [0])? == 0, "剪貼簿回覆格式不符");
        return Ok(());
    }
    let limit = libc::PATH_MAX as u64;
    let mut bytes = Vec::new();
    channel.take(limit + 1).read_to_end(&mut bytes)?;
    ensure!(bytes.len() as u64 <= limit, "截圖路徑回覆過長");
    let path = bytes.strip_suffix(&[0]).context("截圖路徑回覆未完整")?;
    ensure!(path.first() == Some(&b'/') && !path.contains(&0), "截圖路徑格式不符");
    let mut out = io::stdout().lock();
    out.write_all(path)?;
    out.write_all(b"\n")?;
    Ok(())
}

pub(super) fn notification_mode(json: bool) -> anyhow::Result<()> {
    use anyhow::{Context, ensure};
    use chrono::{DateTime, Local, Utc};

    let mut socket = desktop_channel(b'n', &[])
        .map_err(|(_, error)| anyhow::Error::msg(error))?;
    let mut status = [0u8; 1];
    socket.read_exact(&mut status).context("桌面未回報通知模式")?;
    ensure!(status[0] == 0, "目前無法取得桌面的通知模式");
    let mut body = String::new();
    socket.take(65).read_to_string(&mut body)?;
    ensure!(body.len() <= 64, "通知模式回覆過長");
    let line = body.strip_suffix('\n').context("通知模式回覆未完整")?;
    let mut fields = line.split('\t');
    let (mode, until) = match (fields.next(), fields.next(), fields.next(), fields.next()) {
        (Some("v1"), Some("0"), Some("0"), None) => ("off", None),
        (Some("v1"), Some("1"), Some("0"), None) => ("manual", None),
        (Some("v1"), Some("3"), Some("0"), None) => ("scheduled", None),
        (Some("v1"), Some("2"), Some(stamp), None) => {
            let time = stamp.parse::<i64>()?;
            ensure!(time > 0, "通知模式的時間不符");
            let date = DateTime::<Utc>::from_timestamp(time, 0).context("通知模式的時間不符")?;
            ("until", Some(date))
        }
        _ => anyhow::bail!("通知模式回覆格式不符"),
    };
    if json {
        println!("{}", serde_json::json!({
            "enabled": mode != "off",
            "mode": mode,
            "until_unix_seconds": until.map(|date| date.timestamp()),
        }));
    } else if let Some(until) = until {
        println!("勿擾至 {}", until.with_timezone(&Local).format("%Y-%m-%d %H:%M"));
    } else {
        println!("{}", match mode {
            "manual" => "勿擾",
            "scheduled" => "按排程勿擾",
            _ => "正常",
        });
    }
    Ok(())
}

pub(super) fn notification_schedule(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};

    const USAGE: &str = "用法  agenticos --notification-schedule [--json]\n\
          agenticos --notification-schedule set HH:MM HH:MM [daily|weekdays|weekends|mon,wed] [--json]\n\
          agenticos --notification-schedule clear [--json]";
    const DAYS: [&str; 7] = ["mon", "tue", "wed", "thu", "fri", "sat", "sun"];
    let (json, args) = match args.split_last() {
        Some((option, rest)) if option == "--json" => (true, rest),
        _ => (false, args),
    };
    let args = args.iter().map(String::as_str).collect::<Vec<_>>();
    let change = match args.as_slice() {
        ["--help"] if !json => {
            println!("{USAGE}");
            return Ok(());
        }
        [] => None,
        ["clear"] => Some("s\t0\t0\t0".into()),
        ["set", start, end] | ["set", start, end, _] => {
            let (start, end) = (clock_minutes(start)?, clock_minutes(end)?);
            ensure!(start != end, "開始與結束時間必須不同");
            let days = match args.get(3).copied().unwrap_or("daily") {
                "daily" => 127,
                "weekdays" => 31,
                "weekends" => 96,
                list => {
                    let mut mask = 0;
                    for day in list.split(',') {
                        let index = DAYS.iter().position(|value| *value == day)
                            .context("請指定 daily、weekdays、weekends 或以逗號分隔的星期")?;
                        mask |= 1 << index;
                    }
                    mask
                }
            };
            Some(format!("s\t{start}\t{end}\t{days}"))
        }
        _ => bail!("{USAGE}"),
    };
    let request = |value: &[u8]| desktop_channel(b'n', value).map_err(|(_, error)| anyhow::Error::msg(error));
    if let Some(change) = change {
        let mut result = [0];
        request(change.as_bytes())?.read_exact(&mut result)
            .context("尚未確認排程是否儲存，請稍後查詢")?;
        match result[0] {
            b's' => {}
            b'b' => bail!("有另一筆勿擾排程正在儲存"),
            b'r' => bail!("未能儲存勿擾排程"),
            b'u' => bail!("尚未確認排程是否儲存，請稍後查詢"),
            _ => bail!("目前無法修改桌面的勿擾排程"),
        }
    }
    let mut socket = request(b"s")?;
    let mut status = [0];
    socket.read_exact(&mut status).context("桌面未回報勿擾排程")?;
    ensure!(status[0] == 0, "目前無法取得桌面的勿擾排程");
    let mut body = String::new();
    socket.take(81).read_to_string(&mut body)?;
    ensure!(body.len() <= 80, "勿擾排程回覆過長");
    let line = body.strip_suffix('\n').context("勿擾排程回覆未完整")?;
    let fields = line.split('\t').collect::<Vec<_>>();
    let ["v1", start, end, days, active @ ("0" | "1")] = fields.as_slice() else {
        bail!("勿擾排程回覆格式不符");
    };
    let (start, end, days, active) = (start.parse::<u16>()?, end.parse::<u16>()?, days.parse::<u8>()?, *active == "1");
    ensure!(
        (days == 0 && start == 0 && end == 0 && !active) ||
        ((1..=127).contains(&days) && start < 1440 && end < 1440 && start != end),
        "勿擾排程回覆格式不符"
    );
    let weekdays = DAYS.iter().enumerate().filter_map(|(i, day)| (days & (1 << i) != 0).then_some(day)).collect::<Vec<_>>();
    let format_time = |value| format!("{:02}:{:02}", value / 60, value % 60);
    if json {
        println!("{}", serde_json::json!({
            "enabled": days != 0,
            "active": active,
            "start": (days != 0).then(|| format_time(start)),
            "end": (days != 0).then(|| format_time(end)),
            "weekdays": weekdays,
        }));
    } else if days == 0 {
        println!("勿擾排程未設定");
    } else {
        println!("{}–{}  {}  {}", format_time(start), format_time(end), weekdays.into_iter().copied().collect::<Vec<_>>().join(","),
                 if active { "按排程勿擾" } else { "排程待命" });
    }
    Ok(())
}

#[derive(Serialize)]
struct DisplaySize {
    width: u32,
    height: u32,
}

#[derive(Serialize)]
struct DisplayOutput<'a> {
    resolution: DisplaySize,
    bits_per_pixel: u32,
    rotation_degrees: u32,
    awake: bool,
    interface: &'static str,
    driver: Option<&'a str>,
    nominal_refresh_hz: Option<f64>,
}

#[derive(Serialize)]
struct CompositionDetails {
    cpu_color_adjustment: bool,
    vulkan_fallback: bool,
    cpu_magnifier: bool,
}

#[derive(Serialize)]
struct DisplayFrameWork {
    updated_regions: u32,
    updated_pixels: u64,
    vulkan_requests: u64,
    vulkan_input_bytes: u64,
    vulkan_output_bytes: u64,
    #[serde(skip_serializing_if = "Option::is_none")]
    direct_panel_bytes: Option<u64>,
    #[serde(skip_serializing_if = "Option::is_none")]
    vulkan_reused_pixels: Option<u64>,
}

#[derive(Serialize)]
struct DisplayScanoutStats {
    presented_frames: u64,
    reused_frames: u64,
    reused_pixels: u64,
}

#[derive(Serialize)]
struct SubmitHistory {
    samples: u32,
    p50_us: u64,
    p95_us: u64,
    max_us: u64,
    over_refresh_period: Option<u32>,
}

#[derive(Serialize)]
struct Composition<'a> {
    #[serde(skip_serializing_if = "Option::is_none")]
    submit_history: Option<SubmitHistory>,
    state: &'a str,
    device_type: Option<&'a str>,
    device_name: Option<&'a str>,
    last_frame: Option<&'a str>,
    last_submit_us: Option<u64>,
    #[serde(skip_serializing_if = "Option::is_none")]
    last_frame_details: Option<CompositionDetails>,
    #[serde(skip_serializing_if = "Option::is_none")]
    last_frame_work: Option<DisplayFrameWork>,
    #[serde(skip_serializing_if = "Option::is_none")]
    scanout_stats: Option<DisplayScanoutStats>,
}

#[derive(Serialize)]
struct DisplayStatus<'a> {
    desktop_resolution: DisplaySize,
    output: DisplayOutput<'a>,
    composition: Composition<'a>,
}

fn parse_display_status(text: &str) -> anyhow::Result<DisplayStatus<'_>> {
    use anyhow::{Context, ensure};
    let line = text.strip_suffix('\n').context("畫面狀態回覆未完整")?;
    let mut fields: Vec<_> = line.split('\t').collect();
    // v8 將直接寫入 framebuffer 的資料量和共享區回傳量分開。
    let direct_panel_bytes = if fields.first() == Some(&"v8") {
        ensure!(fields.len() == 31, "面板直寫統計欄位數無效");
        let bytes = fields.pop().context("缺少面板直寫量")?.parse::<u64>()?;
        fields[0] = "v7";
        Some(bytes)
    } else {
        None
    };
    // v7 保留 v6 全部欄位，尾端加上最近 120 次有效送出耗時統計。
    let mut submit_history = None;
    if fields.first() == Some(&"v7") {
        ensure!(fields.len() == 30, "合成統計欄位數無效");
        let samples = fields[25].parse::<u32>()?;
        let p50_us = fields[26].parse::<u64>()?;
        let p95_us = fields[27].parse::<u64>()?;
        let max_us = fields[28].parse::<u64>()?;
        let over = fields[29].parse::<u32>()?;
        let refresh = fields[14].parse::<u64>()?;
        ensure!(samples <= 120 && over <= samples && (refresh > 0 || over == 0)
            && p50_us <= p95_us && p95_us <= max_us && (samples > 0 || max_us == 0),
            "合成耗時統計無效");
        if samples > 0 {
            submit_history = Some(SubmitHistory {
                samples, p50_us, p95_us, max_us,
                over_refresh_period: (refresh > 0).then_some(over),
            });
        }
        fields.truncate(25);
        fields[0] = "v6";
    }
    let (frame_fields, reused, scanout_stats) = match fields.as_slice() {
        ["v6", .., reused, frames, reused_frames, reused_pixels] => {
            let stats = DisplayScanoutStats {
                presented_frames: frames.parse()?,
                reused_frames: reused_frames.parse()?,
                reused_pixels: reused_pixels.parse()?,
            };
            ensure!(
                stats.reused_frames <= stats.presented_frames
                    && stats.reused_pixels >= stats.reused_frames
                    && (stats.reused_frames == 0) == (stats.reused_pixels == 0),
                "掃描輸出累計無效"
            );
            (&fields[..fields.len() - 4], Some(reused.parse::<u64>()?), Some(stats))
        }
        other => (other, None, None),
    };
    let (metadata, work) = match frame_fields {
        ["v4" | "v5" | "v6", .., regions, pixels, requests, input, output] => {
            let work = DisplayFrameWork {
                updated_regions: regions.parse()?,
                updated_pixels: pixels.parse()?,
                vulkan_requests: requests.parse()?,
                vulkan_input_bytes: input.parse()?,
                vulkan_output_bytes: output.parse()?,
                direct_panel_bytes,
                vulkan_reused_pixels: reused,
            };
            (&frame_fields[..frame_fields.len() - 5], Some(work))
        }
        other => (other, None),
    };
    let (fields, flags, refresh, submit) = match metadata {
        ["v1", fields @ ..] => (fields, None, 0, None),
        ["v2", fields @ .., flags] => (fields, Some(flags.parse::<u8>()?), 0, None),
        ["v3" | "v4" | "v5" | "v6", fields @ .., flags, refresh, submit] => {
            let submit = if *submit == "-" { None } else { Some(submit.parse::<u64>()?) };
            (fields, Some(flags.parse::<u8>()?), refresh.parse::<u64>()?, submit)
        }
        _ => anyhow::bail!("畫面狀態回覆版本不符"),
    };
    let [w, h, dw, dh, bits, rotation, awake, state, kind, frame, device, driver] = fields
    else {
        anyhow::bail!("畫面狀態回覆格式不符");
    };
    ensure!(matches!(*state, "vulkan" | "software" | "starting" | "retrying")
        && matches!(*kind, "integrated_gpu" | "discrete_gpu" | "virtual_gpu" | "cpu" | "unknown")
        && matches!(*frame, "vulkan" | "software" | "none") && matches!(*awake, "0" | "1")
        && !device.chars().any(char::is_control) && !driver.chars().any(char::is_control),
        "畫面狀態回覆無效");
    let kms = flags.is_some_and(|flags| flags & 8 != 0);
    ensure!(
        flags.is_none_or(|flags| flags <= 7 && (*frame != "none" || flags == 0)
            || flags == 8 && *frame == "vulkan" && matches!(metadata.first(), Some(&"v5") | Some(&"v6"))),
        "畫面合成詳細狀態無效"
    );
    ensure!(*frame != "none" || submit.is_none(), "畫面合成送出耗時無效");
    if let Some(work) = &work {
        let direct = work.direct_panel_bytes.unwrap_or_default();
        let valid_transfer = if direct > 0 {
            !kms && *bits == "32" && work.vulkan_requests > 0 && work.updated_regions > 0
                && direct % 4 == 0 && direct / 4 <= work.updated_pixels
                && (*frame == "vulkan" || flags.is_some_and(|value| value & 2 != 0))
        } else if kms {
            work.vulkan_requests > 0 && work.vulkan_output_bytes == 0
        } else {
            (work.vulkan_requests == 0) == (work.vulkan_output_bytes == 0)
        };
        ensure!(
            (*frame != "none" || (work.updated_regions == 0 && work.updated_pixels == 0 && work.vulkan_requests == 0))
                && valid_transfer
                && work.vulkan_reused_pixels.is_none_or(|pixels| pixels == 0 || (kms && pixels <= work.updated_pixels))
                && (work.vulkan_requests > 0 || work.vulkan_input_bytes == 0),
            "畫面工作量無效"
        );
    }
    let desktop_resolution = DisplaySize { width: w.parse()?, height: h.parse()? };
    let resolution = DisplaySize { width: dw.parse()?, height: dh.parse()? };
    let rotation_degrees = rotation.parse()?;
    let bits_per_pixel = bits.parse()?;
    ensure!(desktop_resolution.width > 0 && desktop_resolution.height > 0
        && resolution.width > 0 && resolution.height > 0 && bits_per_pixel > 0
        && matches!(rotation_degrees, 0 | 90 | 180 | 270),
        "桌面尚未取得有效的輸出資訊");
    Ok(DisplayStatus {
        desktop_resolution,
        output: DisplayOutput {
            resolution, bits_per_pixel, rotation_degrees, awake: *awake == "1",
            interface: if kms { "drm-kms" } else { "fbdev" },
            driver: (!driver.is_empty()).then_some(*driver),
            nominal_refresh_hz: (refresh != 0).then_some(refresh as f64 / 1000.0),
        },
        composition: Composition {
            submit_history,
            state,
            device_type: (*state == "vulkan").then_some(*kind),
            device_name: (*state == "vulkan" && !device.is_empty()).then_some(*device),
            last_frame: (*frame != "none").then_some(*frame),
            last_submit_us: submit,
            last_frame_work: work.filter(|_| *frame != "none"),
            scanout_stats,
            last_frame_details: flags.filter(|_| *frame != "none").map(|flags| CompositionDetails {
                cpu_color_adjustment: flags & 1 != 0,
                vulkan_fallback: flags & 2 != 0,
                cpu_magnifier: flags & 4 != 0,
            }),
        },
    })
}

#[cfg(test)]
mod display_status_tests {
    use super::*;

    #[test]
    fn accepts_display_versions_and_reports_frame_details() -> anyhow::Result<()> {
        let fields = "960\t600\t1280\t800\t16\t90\t1\tvulkan\tintegrated_gpu\tvulkan\tAdreno\tfb0";
        let reply = format!("v1\t{fields}\n");
        let legacy = parse_display_status(&reply)?;
        assert!(legacy.composition.last_frame_details.is_none() && legacy.composition.last_frame_work.is_none());
        assert!(legacy.output.nominal_refresh_hz.is_none() && legacy.composition.last_submit_us.is_none());
        let reply = format!("v2\t{fields}\t5\n");
        let status = parse_display_status(&reply)?;
        let details = status.composition.last_frame_details.unwrap();
        assert!(details.cpu_color_adjustment && details.cpu_magnifier && !details.vulkan_fallback);
        assert_eq!(status.output.bits_per_pixel, 16);
        assert!(parse_display_status(&format!("v2\t{fields}\t8\n")).is_err());
        let fallback = fields.replace("\tvulkan\tAdreno\t", "\tsoftware\tAdreno\t");
        let reply = format!("v2\t{fallback}\t2\n");
        let status = parse_display_status(&reply)?;
        assert_eq!(status.composition.last_frame, Some("software"));
        assert!(status.composition.last_frame_details.unwrap().vulkan_fallback);
        let reply = format!("v3\t{fields}\t5\t59940\t231\n");
        let status = parse_display_status(&reply)?;
        assert_eq!(status.output.nominal_refresh_hz, Some(59.94));
        assert_eq!(status.composition.last_submit_us, Some(231));
        let reply = format!("v3\t{fields}\t5\t0\t0\n");
        let status = parse_display_status(&reply)?;
        assert_eq!(status.output.nominal_refresh_hz, None);
        assert_eq!(status.composition.last_submit_us, Some(0));
        let no_frame = fields.replace("\tvulkan\tAdreno\t", "\tnone\tAdreno\t");
        let reply = format!("v3\t{no_frame}\t0\t0\t-\n");
        assert!(parse_display_status(&reply)?.composition.last_submit_us.is_none());
        assert!(parse_display_status(&format!("v3\t{no_frame}\t0\t0\t231\n")).is_err());
        assert!(parse_display_status(&format!("v3\t{fields}\t5\t59940\tinvalid\n")).is_err());
        let reply = format!("v4\t{fields}\t0\t60000\t231\t2\t1500\t1\t8192\t3000\n");
        let status = serde_json::to_value(parse_display_status(&reply)?)?;
        assert_eq!(status["composition"]["last_frame_work"], serde_json::json!({
            "updated_regions": 2, "updated_pixels": 1500, "vulkan_requests": 1,
            "vulkan_input_bytes": 8192, "vulkan_output_bytes": 3000
        }));
        let reply = format!("v4\t{no_frame}\t0\t0\t-\t0\t0\t0\t0\t0\n");
        assert!(parse_display_status(&reply)?.composition.last_frame_work.is_none());
        assert!(parse_display_status(&format!("v4\t{fields}\t0\t60000\t231\t2\t1500\t0\t8192\t3000\n")).is_err());
        let reply = format!("v5\t{fields}\t8\t60000\t231\t2\t1500\t1\t8192\t0\n");
        let direct = parse_display_status(&reply)?;
        assert_eq!(direct.output.interface, "drm-kms");
        let work = direct.composition.last_frame_work.unwrap();
        assert_eq!(work.vulkan_output_bytes, 0);
        assert!(work.vulkan_reused_pixels.is_none() && direct.composition.scanout_stats.is_none());
        assert!(parse_display_status(&reply.replace("v5", "v4")).is_err());
        assert!(parse_display_status(&reply.replace("\t0\n", "\t2048\n")).is_err());
        let reply = format!("v6\t{fields}\t8\t60000\t231\t2\t18432\t1\t36864\t0\t9216\t25\t3\t27648\n");
        let status = serde_json::to_value(parse_display_status(&reply)?)?;
        assert_eq!(status["output"]["interface"], "drm-kms");
        assert_eq!(status["composition"]["last_frame_work"]["vulkan_reused_pixels"], 9216);
        assert_eq!(status["composition"]["scanout_stats"], serde_json::json!({
            "presented_frames": 25, "reused_frames": 3, "reused_pixels": 27648
        }));
        let recent = format!("{}\t120\t2000\t17000\t21000\t7\n", reply.trim_end().replace("v6", "v7"));
        let stats = parse_display_status(&recent)?.composition.submit_history.unwrap();
        assert_eq!((stats.p50_us, stats.p95_us, stats.over_refresh_period), (2000, 17000, Some(7)));
        assert!(parse_display_status(&recent.replace("17000", "22000")).is_err());
        assert!(parse_display_status(&recent.replace("120", "121")).is_err());
        assert!(parse_display_status(&recent.replace("60000", "0")).is_err());
        assert!(parse_display_status(&reply.replace("\t9216\t", "\t18433\t")).is_err());
        assert!(parse_display_status(&reply.replace("\t25\t3\t", "\t2\t3\t")).is_err());
        assert!(parse_display_status(&reply.replace("\t25\t3\t", "\t25\t0\t")).is_err());
        let reply = format!("v6\t{fields}\t0\t60000\t231\t2\t1500\t1\t8192\t3000\t0\t25\t3\t27648\n");
        let status = serde_json::to_value(parse_display_status(&reply)?)?;
        assert_eq!(status["output"]["interface"], "fbdev");
        assert_eq!(status["composition"]["scanout_stats"]["presented_frames"], 25);
        assert!(parse_display_status(&reply.replace("\t3000\t0\t", "\t3000\t1\t")).is_err());
        let header = fields.replace("\t16\t", "\t32\t");
        let direct = format!("v8\t{header}\t0\t60000\t231\t2\t1500\t1\t8192\t0\t0\t0\t0\t0\t1\t231\t231\t231\t0\t6000\n");
        let status = serde_json::to_value(parse_display_status(&direct)?)?;
        assert_eq!(status["output"]["interface"], "fbdev");
        assert_eq!(status["composition"]["last_frame_work"]["direct_panel_bytes"], 6000);
        assert_eq!(status["composition"]["last_frame_work"]["vulkan_output_bytes"], 0);
        assert_eq!(status["composition"]["submit_history"]["samples"], 1);
        let mixed = direct.replace("\t1\t8192\t0\t", "\t2\t8192\t400\t").replace("\t6000\n", "\t5600\n");
        assert_eq!(parse_display_status(&mixed)?.composition.last_frame_work.unwrap().vulkan_output_bytes, 400);
        for invalid in ["0", "3", "6004"] {
            assert!(parse_display_status(&direct.replace("\t6000\n", &format!("\t{invalid}\n"))).is_err());
        }
        assert!(parse_display_status(&direct.replace("\t32\t", "\t24\t")).is_err());
        assert!(parse_display_status(&direct.replace("\t0\t60000\t", "\t8\t60000\t")).is_err());
        assert!(parse_display_status(&direct.replace("\t6000\n", "\n")).is_err());
        Ok(())
    }
}

#[derive(Serialize)]
struct KeepAwakeStatus<'a> {
    mode: &'a str,
    remaining_seconds: Option<u32>,
    command_requests: u8,
    active: bool,
}

pub(super) fn keep_awake(args: &[OsString]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    use std::os::unix::process::ExitStatusExt;
    const USAGE: &str = "用法  agenticos --keep-awake [--json]\n\
          agenticos --keep-awake on|off [--json]\n\
          agenticos --keep-awake for 分鐘 [--json]\n\
          agenticos --keep-awake run -- 命令 [參數…]";
    let open = |request: &[u8]| -> anyhow::Result<UnixStream> {
        let mut socket = desktop_channel(b'e', request)
            .map_err(|(_, error)| anyhow::Error::msg(error))?;
        let mut code = [0u8];
        socket.read_exact(&mut code).context("桌面未確認保持螢幕開啟的要求")?;
        ensure!(code[0] == 0, "桌面已鎖定、目前無法接受要求，或此版本尚未支援保持螢幕開啟");
        Ok(socket)
    };
    if let [run, separator, command, rest @ ..] = args {
        if run == "run" && separator == "--" {
            let hold = open(b"awake\thold")?;
            let status = Command::new(command).args(rest).status().context("無法執行指定命令")?;
            drop(hold);
            std::process::exit(status.code().unwrap_or_else(|| 128 + status.signal().unwrap_or(0)));
        }
    }
    let (json, args) = match args.split_last() {
        Some((flag, tail)) if flag == "--json" => (true, tail),
        _ => (false, args),
    };
    let request = match args {
        [flag] if flag == "--help" && !json => {
            println!("{USAGE}");
            return Ok(());
        }
        [] => "awake\tstatus".into(),
        [flag] if flag == "off" => "awake\toff".into(),
        [flag] if flag == "on" => "awake\tsession".into(),
        [flag, minutes] if flag == "for" => {
            let minutes = minutes.to_str().and_then(|value| value.parse::<u32>().ok())
                .filter(|value| (1..=1440).contains(value)).context("保持開啟時間為 1 至 1440 分鐘")?;
            format!("awake\tfor\t{}", minutes * 60)
        }
        _ => bail!("{USAGE}"),
    };
    let mut text = String::new();
    open(request.as_bytes())?.take(81).read_to_string(&mut text)?;
    ensure!(text.len() <= 80, "保持螢幕開啟的回覆過長");
    let row = text.strip_suffix('\n').context("保持螢幕開啟的回覆未完整")?;
    let fields = row.split('\t').collect::<Vec<_>>();
    let ["v1", mode @ ("off" | "session" | "timed"), remaining, commands, active @ ("0" | "1")] = fields.as_slice() else {
        bail!("保持螢幕開啟的回覆格式不符");
    };
    let (remaining, command_requests) = (remaining.parse::<u32>()?, commands.parse::<u8>()?);
    ensure!(
        (*mode == "timed" && (1..=86400).contains(&remaining) || *mode != "timed" && remaining == 0) &&
        (*active == "0" || *mode != "off" || command_requests != 0),
        "保持螢幕開啟的回覆無效"
    );
    let status = KeepAwakeStatus {
        mode,
        remaining_seconds: (*mode == "timed").then_some(remaining),
        command_requests,
        active: *active == "1",
    };
    if json {
        println!("{}", serde_json::to_string(&status)?);
    } else {
        println!("{}", if status.active { "正在保持螢幕開啟" } else { "保持螢幕開啟目前未生效" });
        if let Some(seconds) = status.remaining_seconds { println!("剩餘 {seconds} 秒"); }
        if status.command_requests != 0 { println!("執行中的命令要求 {}", status.command_requests); }
    }
    Ok(())
}

#[derive(Serialize)]
struct IdleDisplay<'a> {
    timeout_minutes: Option<u32>,
    lock_on_timeout: bool,
    inhibited: bool,
    last_error: Option<&'a str>,
}

fn parse_idle_display(text: &str) -> anyhow::Result<IdleDisplay<'_>> {
    use anyhow::{Context, ensure};
    let mut fields = text.strip_suffix('\n').context("閒置設定回覆未完整")?.split('\t');
    let (Some("v1"), Some(minutes), Some(lock), Some(inhibited), Some(error), None) =
        (fields.next(), fields.next(), fields.next(), fields.next(), fields.next(), fields.next())
    else { anyhow::bail!("閒置設定回覆格式不符"); };
    ensure!(matches!(minutes,"0" | "1" | "5" | "10" | "15" | "30") &&
        matches!(lock,"0" | "1") && matches!(inhibited,"0" | "1") &&
        matches!(error,"none" | "no_account" | "lock_failed" | "blank_failed"), "閒置設定回覆無效");
    Ok(IdleDisplay {
        timeout_minutes: if minutes == "0" { None } else { Some(minutes.parse()?) },
        lock_on_timeout: lock == "1", inhibited: inhibited == "1",
        last_error: (error != "none").then_some(error),
    })
}

pub(super) fn screen_saver(args: &[String]) -> anyhow::Result<()> {
    use anyhow::ensure;
    const HELP: &str = "agenticos --screen-saver [--json | set off|freshwater|marine|day-cycle keep|1|5|10|15|30 | wallpaper off|freshwater|marine|day-cycle | preview off|freshwater|marine|day-cycle]";
    let receipt = args.first().is_some_and(|arg| arg == "--receipt-json");
    let args = &args[usize::from(receipt)..];
    let request = match args {
        [] => "status".into(),
        [one] if one == "--json" => "status".into(),
        [one] if one == "--help" => { println!("{HELP}"); return Ok(()); }
        [op, scene] if matches!(op.as_str(),"wallpaper"|"preview") &&
            matches!(scene.as_str(),"off"|"freshwater"|"marine"|"day-cycle") => format!("{op}\t{scene}"),
        [op,scene,minutes] if op=="set" && matches!(scene.as_str(),"off"|"freshwater"|"marine"|"day-cycle") &&
            matches!(minutes.as_str(),"keep"|"1"|"5"|"10"|"15"|"30") => format!("set\t{scene}\t{minutes}"),
        _ => anyhow::bail!("{HELP}"),
    };
    let mut channel = match start_desktop_request(b'e', format!("saver\t{request}").as_bytes()) {
        Ok(channel) => channel,
        Err(RequestFailure::Before(..)) if receipt => {
            println!("{}", serde_json::json!({"execution_state":"not_dispatched",
                "dispatched":false,"error":"desktop_unavailable"}));
            return Ok(());
        }
        Err(error) => return Err(anyhow::Error::msg(error.legacy().1)),
    };
    let mut code=[0u8];
    channel.read_exact(&mut code)?;
    if receipt && code[0] != 0 {
        println!("{}", serde_json::json!({"execution_state":"rejected","error":"screen_saver_rejected",
            "hint":"請確認桌面已解鎖、場景已安裝且可儲存設定。"}));
        return Ok(());
    }
    ensure!(code[0]==0,"請確認已安裝場景且桌面可用");
    let mut text=String::new();
    channel.take(512).read_to_string(&mut text)?;
    let result:serde_json::Value=serde_json::from_str(&text)?;
    println!("{result}");
    Ok(())
}

pub(super) fn screen_idle(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, ensure};
    const USAGE: &str = "用法  agenticos --screen-idle [--json | set off|1|5|10|15|30 [--lock]]";
    let request = match args {
        [] => String::new(),
        [flag] if flag == "--json" => String::new(),
        [flag] if flag == "--help" => { println!("{USAGE}"); return Ok(()); }
        [op, minutes, rest @ ..] if op == "set" && (rest.is_empty() || rest == ["--lock"]) => {
            ensure!(matches!(minutes.as_str(),"off" | "1" | "5" | "10" | "15" | "30"),"{USAGE}");
            format!("{}\t{}",if minutes == "off" {"0"} else {minutes},u8::from(!rest.is_empty()))
        }
        _ => anyhow::bail!("{USAGE}"),
    };
    let mut channel = desktop_channel(b'e', request.as_bytes()).map_err(|(_, error)| anyhow::Error::msg(error))?;
    let mut reply = [0u8;1];
    channel.read_exact(&mut reply).context("桌面尚未回報閒置設定")?;
    ensure!(reply[0] == 0,"桌面無法讀取或確認閒置設定");
    let mut text = String::new();
    channel.take(81).read_to_string(&mut text)?;
    ensure!(text.len() <= 80,"閒置設定超出回覆上限");
    let status = parse_idle_display(&text)?;
    if args == ["--json"] {
        println!("{}",serde_json::to_string(&status)?);
    } else {
        let timeout = status.timeout_minutes.map_or_else(|| "永不".into(),|n| format!("{n} 分鐘"));
        println!("閒置熄屏\t{timeout}\n自動鎖定\t{}",if status.lock_on_timeout {"開啟"} else {"關閉"});
        if status.inhibited { println!("閒置計時已暫停"); }
        if let Some(error) = status.last_error {
            println!("最近的錯誤\t{}",match error {
                "no_account" => "缺少可解鎖的本機帳號",
                "lock_failed" => "無法鎖定螢幕",
                _ => "無法關閉螢幕",
            });
        }
    }
    Ok(())
}

pub(super) fn display_color(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --display-color [--json | toggle | set off|grayscale|invert|grayscale-invert]";
    let caption = |mode: &str| match mode {
        "off" => Some("關閉"),
        "grayscale" => Some("灰階"),
        "invert" => Some("色彩反相"),
        "grayscale-invert" => Some("灰階反相"),
        _ => None,
    };
    let request = match args {
        [] => "status".into(),
        [flag] if flag == "--json" => "status".into(),
        [flag] if flag == "--help" => {
            println!("{USAGE}");
            return Ok(());
        }
        [op] if op == "toggle" => "toggle".into(),
        [op, mode] if op == "set" && caption(mode).is_some() => format!("set\t{mode}"),
        _ => bail!("{USAGE}"),
    };
    let mut socket = desktop_channel(b'F', request.as_bytes())
        .map_err(|(_, error)| anyhow::Error::msg(error))?;
    let mut status = [0u8; 1];
    socket.read_exact(&mut status).context("桌面尚未回報色彩濾鏡")?;
    ensure!(status[0] == 0, "桌面已鎖定或未提供色彩濾鏡設定");
    let mut reply = String::new();
    socket.take(80).read_to_string(&mut reply)?;
    let body = reply.strip_suffix('\n').context("色彩濾鏡回覆未完整")?;
    if body == "E\tsave" {
        bail!("未能確認色彩濾鏡已儲存");
    }
    let (mode, preferred) = body.strip_prefix("v1\t")
        .and_then(|value| value.split_once('\t'))
        .context("色彩濾鏡回覆格式不符")?;
    let active = caption(mode).context("色彩濾鏡模式無效")?;
    let next = caption(preferred).context("偏好的色彩濾鏡無效")?;
    ensure!(preferred != "off" && (mode == "off" || mode == preferred), "色彩濾鏡狀態不符");
    if args == ["--json"] {
        println!("{}", serde_json::json!({"mode": mode, "preferred": preferred}));
    } else {
        println!("色彩濾鏡\t{active}\n快捷鍵偏好\t{next}");
    }
    Ok(())
}

pub(super) fn night_light(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --night-light [--json | on | off | set 1..100 | schedule on|off | schedule HH:MM HH:MM]";
    let request = match args {
        [] => "schedule-status".into(),
        [flag] if flag == "--json" => "schedule-status".into(),
        [flag] if flag == "--help" => {
            println!("{USAGE}");
            return Ok(());
        }
        [op] if matches!(op.as_str(), "on" | "off") => op.to_owned(),
        [op, value] if op == "set" => {
            let strength: u8 = value.parse().context(USAGE)?;
            ensure!((1..=100).contains(&strength), "{USAGE}");
            format!("set\t{strength}")
        }
        [op, value] if op == "schedule" && matches!(value.as_str(), "on" | "off") => {
            format!("schedule-{value}")
        }
        [op, start, end] if op == "schedule" => {
            ensure!(clock_minutes(start)? != clock_minutes(end)?, "開啟與關閉時間必須不同");
            format!("schedule\t{start}\t{end}")
        }
        _ => bail!("{USAGE}"),
    };
    let fetch = |request: &str| -> anyhow::Result<String> {
        let mut socket = desktop_channel(b'F', format!("night\t{request}").as_bytes())
            .map_err(|(_, error)| anyhow::Error::msg(error))?;
        let mut status = [0u8; 1];
        socket.read_exact(&mut status).context("桌面尚未回報夜間暖色")?;
        ensure!(status[0] == 0, "桌面已鎖定或未提供夜間暖色設定");
        let mut reply = String::new();
        socket.take(64).read_to_string(&mut reply)?;
        Ok(reply)
    };
    let mut reply = fetch(&request)?;
    if request == "schedule-status" && reply == "E\tinvalid\n" {
        reply = fetch("status")?;
    }
    if reply == "E\tsave\n" {
        bail!("未能確認夜間暖色設定已儲存");
    }
    if reply == "E\tinvalid\n" && request.starts_with("schedule") {
        bail!("此桌面版本尚未支援夜間暖色排程");
    }
    let mut fields = reply.strip_suffix('\n').context("夜間暖色回覆格式不符")?.split('\t');
    let version = fields.next();
    let enabled = match fields.next() {
        Some("0") => false,
        Some("1") => true,
        _ => bail!("夜間暖色狀態無效"),
    };
    let strength = fields.next().context("暖色強度無效")?.parse::<u8>()?;
    ensure!((1..=100).contains(&strength), "暖色強度無效");
    let schedule = match version {
        Some("v1") => None,
        Some("v2") => {
            let scheduled = match fields.next() {
                Some("0") => false,
                Some("1") => true,
                _ => bail!("夜間暖色排程狀態無效"),
            };
            let start = fields.next().context("夜間暖色開啟時間無效")?;
            let end = fields.next().context("夜間暖色關閉時間無效")?;
            ensure!(clock_minutes(start)? != clock_minutes(end)?, "夜間暖色時段無效");
            Some((scheduled, start, end))
        }
        _ => bail!("夜間暖色回覆格式不符"),
    };
    ensure!(fields.next().is_none(), "夜間暖色回覆格式不符");
    if args == ["--json"] {
        let schedule = schedule.map(|(enabled, start, end)| {
            serde_json::json!({"enabled": enabled, "start": start, "end": end})
        });
        println!(
            "{}",
            serde_json::json!({"enabled": enabled, "strength": strength, "schedule": schedule})
        );
    } else {
        println!(
            "夜間暖色\t{}\n暖色強度\t{strength}%",
            if enabled { "開啟" } else { "關閉" }
        );
        if let Some((scheduled, start, end)) = schedule {
            println!("每日排程\t{}\n開啟時間\t{start}\n關閉時間\t{end}",
                     if scheduled { "開啟" } else { "關閉" });
        }
    }
    Ok(())
}

pub(super) fn display_motion(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --display-motion [--json | set on|off]";
    let request = match args {
        [] => "status",
        [flag] if flag == "--json" => "status",
        [flag] if flag == "--help" => {
            println!("{USAGE}");
            return Ok(());
        }
        [op, value] if op == "set" && matches!(value.as_str(), "on" | "off") => value,
        _ => bail!("{USAGE}"),
    };
    let mut channel = desktop_channel(b'D', request.as_bytes())
        .map_err(|(_, error)| anyhow::Error::msg(error))?;
    let mut status = [0u8; 1];
    channel.read_exact(&mut status).context("桌面尚未回報動態效果")?;
    ensure!(status[0] == 0, "桌面已鎖定或未提供動態效果設定");
    let mut body = String::new();
    channel.take(24).read_to_string(&mut body)?;
    let reduced = match body.as_str() {
        "v1\t0\n" => false,
        "v1\t1\n" => true,
        "E\tsave\n" => bail!("未能確認動態效果已儲存"),
        _ => bail!("動態效果回覆格式不符"),
    };
    if args == ["--json"] {
        println!("{}", serde_json::json!({"reduced": reduced}));
    } else {
        println!("減少動態效果\t{}", if reduced { "開啟" } else { "關閉" });
    }
    Ok(())
}

pub(super) fn magnifier(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --magnifier [--json | toggle | set off|2|3|4]";
    let request = match args {
        [] => "status".into(),
        [flag] if flag == "--json" => "status".into(),
        [flag] if flag == "--help" => {
            println!("{USAGE}");
            return Ok(());
        }
        [op] if op == "toggle" => "toggle".into(),
        [op, value] if op == "set" && matches!(value.as_str(), "off" | "2" | "3" | "4") => {
            format!("set\t{value}")
        }
        _ => bail!("{USAGE}"),
    };
    let mut socket = desktop_channel(b'J', request.as_bytes())
        .map_err(|(_, error)| anyhow::Error::msg(error))?;
    let mut status = [0u8; 1];
    socket.read_exact(&mut status).context("桌面尚未回報放大鏡狀態")?;
    ensure!(status[0] == 0, "桌面已鎖定或未提供放大鏡");
    let mut reply = String::new();
    socket.take(48).read_to_string(&mut reply)?;
    let (zoom, preferred) = reply.strip_prefix("v1\t").and_then(|value| value.strip_suffix('\n'))
        .and_then(|value| value.split_once('\t')).context("放大鏡回覆格式不符")?;
    let (zoom, preferred): (u8, u8) = (zoom.parse()?, preferred.parse()?);
    ensure!((2..=4).contains(&preferred) && (zoom == 1 || zoom == preferred), "放大鏡倍率不符");
    if args == ["--json"] {
        println!("{}", serde_json::json!({"active": zoom > 1, "zoom": zoom, "preferred": preferred}));
    } else if zoom == 1 {
        println!("放大鏡\t關閉\n偏好倍率\t{preferred}×");
    } else {
        println!("放大鏡\t{zoom}×\n偏好倍率\t{preferred}×");
    }
    Ok(())
}

pub(super) fn frame_report() -> anyhow::Result<()> {
    use anyhow::{Context, ensure};
    let mut channel = desktop_channel(b'i', b"samples").map_err(|(_, error)| anyhow::Error::msg(error))?;
    let mut reply = [0u8; 1];
    channel.read_exact(&mut reply).context("桌面未回報畫格資訊")?;
    ensure!(reply[0] == 0, "桌面未提供畫格取樣，請確認桌面版本及登入狀態");
    let mut body = String::new();
    channel.take(3073).read_to_string(&mut body)?;
    ensure!(body.len() <= 3072, "畫格資訊超出回覆上限");
    println!("{}", agenticos::data::frame_report::calculate(&body)?);
    Ok(())
}

fn display_info_reply(request: &[u8]) -> anyhow::Result<(u8, String)> {
    use anyhow::{Context, ensure};
    let mut channel = desktop_channel(b'i', request).map_err(|(_, error)| anyhow::Error::msg(error))?;
    let mut reply = [0u8; 1];
    channel.read_exact(&mut reply).context("桌面尚未回報顯示資訊")?;
    let mut body = String::new();
    if reply[0] == 0 {
        channel.take(1025).read_to_string(&mut body)?;
        ensure!(body.len() <= 1024, "顯示資訊超出回覆上限");
    }
    Ok((reply[0], body))
}

pub(super) fn retry_graphics(json: bool) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    let (reply, body) = display_info_reply(b"r")?;
    ensure!(reply == 0, "桌面目前無法接受 Vulkan 重試要求");
    let state = body.strip_prefix("v1\t").and_then(|body| body.strip_suffix('\n'))
        .context("Vulkan 重試回覆格式不符")?;
    let message = match state {
        "started" => "已開始重試 Vulkan",
        "starting" => "Vulkan 正在啟動",
        "active" => "Vulkan 已在運作",
        "unavailable" => "Vulkan 目前無法啟動",
        _ => bail!("無法辨識 Vulkan 重試狀態"),
    };
    if json {
        println!("{}", serde_json::json!({"retry": state}));
    } else {
        println!("{message}");
    }
    Ok(())
}

pub(super) fn display_info(json: bool) -> anyhow::Result<()> {
    use anyhow::ensure;
    // 救援 USB 可單獨更新程式，舊桌面仍接受原版查詢。
    let mut body = String::new();
    for request in [b"v8".as_slice(), b"v7", b"v6", b"v5", b"v4", b"v3", b"v2", b""] {
        let (reply, response) = display_info_reply(request)?;
        if reply == 4 && !request.is_empty() { continue; }
        ensure!(reply == 0, "目前的桌面未提供顯示資訊");
        body = response;
        break;
    }
    let status = parse_display_status(&body)?;
    if json {
        println!("{}", serde_json::to_string(&status)?);
    } else {
        let composition = match status.composition.state {
            "starting" => "軟體合成，正在啟動 Vulkan",
            "retrying" => "軟體合成，等待重新連線 Vulkan",
            "vulkan" => match status.composition.device_type {
                Some("integrated_gpu") => "Vulkan · 整合式 GPU",
                Some("discrete_gpu") => "Vulkan · 獨立 GPU",
                Some("virtual_gpu") => "Vulkan · 虛擬 GPU",
                Some("cpu") => "Vulkan · CPU 驅動",
                _ => "Vulkan · 裝置類型未知",
            },
            _ => "軟體合成",
        };
        println!("桌面解析度\t{} × {}", status.desktop_resolution.width, status.desktop_resolution.height);
        println!("輸出解析度\t{} × {}\n色彩深度\t{} bpp\n旋轉\t{}°",
            status.output.resolution.width, status.output.resolution.height, status.output.bits_per_pixel,
            status.output.rotation_degrees);
        println!("螢幕輸出\t{} {}", status.output.interface, status.output.driver.unwrap_or(""));
        let refresh = status.output.nominal_refresh_hz.map_or_else(|| "—".into(), |hz| format!("{hz:.3} Hz"));
        println!("標稱更新率\t{refresh}");
        println!("桌面合成器\t{composition}");
        if let Some(device) = status.composition.device_name {
            println!("Vulkan 裝置\t{device}");
        }
        if let Some(path) = status.composition.last_frame {
            println!("上次畫面合成\t{}", if path == "vulkan" { "Vulkan" } else { "軟體合成" });
        }
        if let Some(us) = status.composition.last_submit_us {
            println!("合成送出耗時\t{}.{:03} ms", us / 1000, us % 1000);
        }
        if let Some(stats) = status.composition.submit_history {
            println!("最近 {} 次送出\tP50 {} µs，P95 {} µs，最高 {} µs",
                stats.samples, stats.p50_us, stats.p95_us, stats.max_us);
            if let Some(over) = stats.over_refresh_period {
                println!("超過更新週期\t{over} / {}", stats.samples);
            }
        }
        if let Some(work) = status.composition.last_frame_work {
            println!("上次畫面更新\t{} 區，{} 像素", work.updated_regions, work.updated_pixels);
            println!("Vulkan 工作程序\t{} 次，送出 {} B，回傳 {} B",
                     work.vulkan_requests, work.vulkan_input_bytes, work.vulkan_output_bytes);
            if let Some(bytes) = work.direct_panel_bytes {
                println!("上次面板直寫\t{bytes} B");
            }
            if let Some(pixels) = work.vulkan_reused_pixels {
                println!("上次 Vulkan 重用\t{pixels} 像素");
            }
        }
        if let Some(stats) = status.composition.scanout_stats {
            println!("DRM/KMS 累計\t{} 幀已顯示，{} 幀重用 {} 像素",
                     stats.presented_frames, stats.reused_frames, stats.reused_pixels);
        }
        if let Some(details) = status.composition.last_frame_details {
            if details.cpu_color_adjustment { println!("上次調色\tCPU"); }
            if details.cpu_magnifier { println!("上次放大鏡繪製\tCPU"); }
            if details.vulkan_fallback { println!("上次回退\tVulkan 合成未完成"); }
        }
    }
    Ok(())
}

fn open(args: &[OsString]) -> Result<(), (u8, String)> {
    let input = match args {
        [option] if option == "--version" => {
            println!(
                "AgenticOS xdg-open {}",
                include_str!("../../../VERSION").trim()
            );
            return Ok(());
        }
        [option] if option == "--help" || option == "--manual" => {
            println!("{USAGE}");
            return Ok(());
        }
        [input] if !input.as_bytes().starts_with(b"-") && !input.is_empty() => input,
        [flag, input] if flag == "--" && !input.is_empty() => input,
        _ => return Err((1, USAGE.into())),
    };
    if let Some(url) = input.to_str().and_then(|text| Url::parse(text).ok()) {
        if url.scheme() != "file" {
            if Path::new(input).exists() {
                return open_file(Path::new(input));
            }
            if url.scheme() == "mailto" {
                let raw = input
                    .to_str()
                    .filter(|raw| agenticos::workspace::mailto::parse(raw).is_some())
                    .ok_or_else(|| (1, "郵件連結格式錯誤，或包含不支援的郵件欄位".into()))?;
                return desktop_request(b'l', raw.as_bytes());
            }
            let fallback = Path::new("/usr/bin/xdg-open");
            if matches!(url.scheme(), "http" | "https") {
                let result = desktop_request(b'u', url.as_str().as_bytes());
                if !matches!(result, Err((3, _))) || !fallback.is_file() {
                    return result;
                }
            }
            // 若系統另有完整的 xdg-utils，將其他 URI 交給該工具。
            let error = Command::new(fallback).arg(input).exec();
            let status = if error.kind() == io::ErrorKind::NotFound {
                3
            } else {
                4
            };
            return Err((status, format!("這個網址需要系統的網址處理程式：{error}")));
        }
        if url.query().is_some() || url.fragment().is_some() {
            return Err((1, "file 網址不可帶查詢字串或片段".into()));
        }
        let path = url
            .to_file_path()
            .map_err(|_| (1, "請輸入本機的 file 網址".into()))?;
        open_file(&path)
    } else {
        open_file(Path::new(input))
    }
}

pub(super) fn run(args: Vec<OsString>) -> ! {
    let status = match open(&args) {
        Ok(()) => 0,
        Err((status, error)) => {
            eprintln!("xdg-open：{error}");
            status
        }
    };
    std::process::exit(i32::from(status));
}

fn prepare_with(path: &Path, handler: FileHandler) -> Result<FileRequest, (u8, String)> {
    let (path, choices) = file_handlers(path).map_err(|error| {
        let status = if error.kind() == io::ErrorKind::NotFound { 2 } else { 4 };
        (status, format!("無法讀取檔案：{error}"))
    })?;
    if !choices.contains(&handler) {
        return Err((4, "這個應用程式無法開啟指定的檔案".into()));
    }
    Ok(FileRequest { path, action: handler.wire(), remember: true })
}

pub(super) fn run_with(args: &[OsString]) -> ! {
    let result = (|| {
        let (handler, path) = match args {
            [option] if option == "--help" => {
                println!("{HANDLER_USAGE}");
                return Ok(());
            }
            [handler, path] => (handler, Path::new(path)),
            _ => return Err((1, HANDLER_USAGE.into())),
        };
        let handler = FileHandler::from_name(handler).ok_or_else(|| (1, HANDLER_USAGE.to_owned()))?;
        prepare_with(path, handler)?.dispatch().map_err(RequestFailure::legacy)
    })();
    let status = match result {
        Ok(()) => 0,
        Err((status, error)) => {
            eprintln!("agenticos --open-with：{error}");
            status
        }
    };
    std::process::exit(i32::from(status));
}

pub(super) fn run_result(args: &[OsString]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    use serde_json::json;

    let [mode, path, options @ ..] = args else {
        if matches!(args, [option] if option == "--help") {
            println!("{RESULT_USAGE}");
            return Ok(());
        }
        bail!("{RESULT_USAGE}");
    };
    let mode = mode.to_str().context(RESULT_USAGE)?;
    let path = Path::new(path);
    ensure!(path.is_absolute(), "{RESULT_USAGE}");
    let location: Option<EditorLocation> = match options {
        [] => None,
        [flag, value] if flag == "--at" && mode == "text-editor" => {
            Some(value.to_str().context(RESULT_USAGE)?.parse()?)
        }
        _ => bail!("{RESULT_USAGE}"),
    };
    let prepared = match mode {
        "open" => prepare_open(path),
        "reveal" => prepare_reveal(path),
        _ => prepare_with(path, FileHandler::from_name(OsStr::new(mode)).context(RESULT_USAGE)?),
    };
    let resolved = location.and_then(|_| prepared.as_ref().ok().map(|request| request.path.clone()));
    let result = prepared
        .map_err(|(code, detail)| RequestFailure::Before(code, detail))
        .and_then(|request| request.dispatch_at(location));
    let mut reply = match result {
        Ok(()) => json!({"desktop_acknowledged": true}),
        Err(RequestFailure::Before(_, detail)) => json!({
            "error":"desktop_file_request_not_dispatched", "detail":detail,
            "execution_state":"not_dispatched", "dispatched":false
        }),
        Err(RequestFailure::Rejected(_, detail)) => json!({
            "error":"desktop_file_request_rejected", "detail":detail, "dispatched":true
        }),
        Err(RequestFailure::Unconfirmed(detail)) => json!({
            "error":"desktop_file_request_unconfirmed", "detail":detail,
            "execution_state":"outcome_unknown"
        }),
    };
    reply["action"] = json!(mode);
    reply["path"] = json!(path.to_string_lossy());
    if let Some(location) = location {
        reply["location"] = json!(location.to_string());
        reply["resolved_path"] = json!(resolved.as_deref().map(Path::to_string_lossy));
    }
    println!("{reply}");
    Ok(())
}

pub(super) fn yourdesk(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{bail, ensure};
    const HELP: &str = "用法  agenticos --yourdesk device-id|status|benchmark|fit|native|fullscreen|windowed|refresh|display 編號|sites [關鍵字]|save 位址 名稱|group 位址 群組|ungroup 位址|first 位址|remove 位址";
    // 裝置 ID 與一般狀態分開，只有明確查詢才啟動離線識別程序。
    let action = match args {
        [arg] if matches!(arg.as_str(), "device-id" | "benchmark") => "status".to_owned(),
        [arg] if arg == "--help" => { println!("{HELP}"); return Ok(()); }
        [arg] if matches!(arg.as_str(), "status" | "fit" | "native" | "fullscreen" | "windowed" | "refresh") => arg.clone(),
        [arg] if arg == "sites" => arg.clone(),
        [arg, query] if arg == "sites" => {
            ensure!(!query.contains(char::is_control), "{HELP}");
            let query = query.trim();
            ensure!(!query.is_empty() && query.len() < 64, "{HELP}");
            format!("sites\t{query}")
        }
        [arg, address, label] if arg == "save" || arg == "group" => {
            ensure!(!address.contains(char::is_control) && !label.contains(char::is_control), "{HELP}");
            format!("{arg}\t{}\t{}", address.trim(), label.trim())
        }
        [arg, address] if matches!(arg.as_str(), "remove" | "first" | "ungroup") => {
            ensure!(!address.contains(char::is_control), "{HELP}");
            format!("{arg}\t{}", address.trim())
        }
        [arg, id] if arg == "display" => {
            let Ok(n) = id.parse::<u16>() else { bail!("{HELP}"); };
            ensure!(n > 0 && n.to_string() == *id, "{HELP}");
            format!("display:{n}")
        }
        _ => bail!("{HELP}"),
    };
    let mut channel = desktop_channel(b'h', format!("yourdesk\t{action}").as_bytes())
        .map_err(|(_, detail)| anyhow::Error::msg(detail))?;
    let mut status = [0];
    channel.read_exact(&mut status)?;
    ensure!(status[0] == 0, "請確認桌面已解鎖、站台位址與名稱有效、設定檔可用，或檢查目前連線和螢幕編號");
    let mut response = Vec::new();
    channel.take(8193).read_to_end(&mut response)?;
    ensure!(response.len() <= 8192, "YourDesk 回覆過長");
    let state: serde_json::Value = serde_json::from_slice(&response)?;
    ensure!(state["state"].is_string() || state["sites"].is_array(), "YourDesk 狀態格式不符");
    if args == ["benchmark"] {
        let output = Command::new("/usr/local/libexec/agenticos-yourdesk-video")
            .arg("--benchmark-h264")
            .output()
            .map_err(|_| anyhow::anyhow!("請安裝或更新系統媒體套件"))?;
        ensure!(output.status.success(), "H.264 編解碼測試未完成，請檢查媒體套件");
        let report: serde_json::Value = serde_json::from_slice(&output.stdout)?;
        ensure!(report["codec"] == "H.264" && report["frames"] == 30, "編解碼測試回覆格式不符");
        println!("{report}");
    } else if args == ["device-id"] {
        let output = Command::new("/opt/agenticos/yourdesk/agenticos-yourdesk")
            .arg("--device-id")
            .output()
            .map_err(|_| anyhow::anyhow!("請先安裝 YourDesk 引擎"))?;
        ensure!(output.status.success(), "無法取得裝置 ID，請確認已更新 YourDesk 引擎並使用一般桌面帳號");
        let id = std::str::from_utf8(&output.stdout)?.trim();
        ensure!(
            id.len() == 27 && id.starts_with("YD-") &&
            id.bytes().enumerate().skip(3).all(|(i, b)| {
                if i % 5 == 2 { b == b'-' } else { matches!(b, b'A'..=b'Z' | b'2'..=b'7') }
            }),
            "YourDesk 裝置 ID 格式無效"
        );
        println!("{}", serde_json::json!({"device_id": id}));
    } else {
        println!("{state}");
    }
    Ok(())
}

pub(super) fn slide_show(args: &[String]) -> anyhow::Result<()> {
    use agenticos::desktop::editor_location::SHOW_ACTIONS;
    use anyhow::{bail, ensure};
    let usage = format!("用法  agenticos --slide-show {}\n      agenticos --slide-show goto 頁碼\n      agenticos --slide-show range 起始頁 結束頁", SHOW_ACTIONS.join("|"));
    if args == ["--help"] { println!("{usage}"); return Ok(()); }
    let page = |text: &str| -> anyhow::Result<u32> {
        let Ok(n) = text.parse::<u32>() else { bail!("{usage}"); };
        ensure!((1..=999999).contains(&n) && n.to_string() == text, "{usage}");
        Ok(n)
    };
    let action = match args {
        [action] if SHOW_ACTIONS.contains(&action.as_str()) => action.clone(),
        [verb, target] if verb == "goto" => format!("goto:{}", page(target)?),
        [verb, first, last] if verb == "range" => {
            ensure!(page(first)? <= page(last)?, "{usage}");
            format!("range:{first}:{last}")
        }
        _ => bail!("{usage}"),
    };
    let request = format!("slides\t{action}");
    let mut channel = desktop_channel(b'h', request.as_bytes()).map_err(|(_, detail)| anyhow::Error::msg(detail))?;
    let mut status = [0];
    channel.read_exact(&mut status)?;
    ensure!(status[0] == 0, "請確認桌面已解鎖且前景為支援放映控制的簡報視窗");
    println!("{}", serde_json::json!({"action":action,"dispatched":true,"execution_state":"dispatched"}));
    Ok(())
}

pub(super) fn editor_lines(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{bail, ensure};
    use agenticos::desktop::editor_location::LINE_ACTIONS;
    let usage = format!("用法  agenticos --editor-lines {} 編輯代碼", LINE_ACTIONS.join("|"));
    if args == ["--help"] { println!("{usage}"); return Ok(()); }
    let [action, token] = args else { bail!("{usage}"); };
    ensure!(LINE_ACTIONS.contains(&action.as_str()), "{usage}");
    ensure!(editor_token(token), "請先查詢前景編輯器的 edit_token");
    let request = format!("!{token}\t{action}");
    let mut channel = desktop_channel(b't', request.as_bytes()).map_err(|(_, detail)| anyhow::Error::msg(detail))?;
    let mut status = [0];
    channel.read_exact(&mut status)?;
    ensure!(status[0] == 0, "未執行行操作，請確認前景文件、選取範圍與操作是否可用");
    editor_reply(channel, true)
}

fn editor_token(token: &str) -> bool {
    token.len() == 32 && token.bytes().all(|b| b.is_ascii_hexdigit())
}

pub(super) fn editor_position(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --editor-position [--json]";
    let json = match args {
        [] => false,
        [flag] if flag == "--json" => true,
        [flag] if flag == "--help" => { println!("{USAGE}"); return Ok(()); }
        _ => bail!("{USAGE}"),
    };
    // 僅在桌面明確回報不認得請求時降版，保留舊版可用的行欄資訊。
    let mut queries = [b"?4".as_slice(), b"?3", b"?2", b"?"].into_iter();
    let mut status = [0];
    let channel = loop {
        let query = queries.next().context("桌面不支援編輯器位置查詢")?;
        let mut channel = desktop_channel(b't', query).map_err(|(_, detail)| anyhow::Error::msg(detail))?;
        channel.read_exact(&mut status)?;
        if status[0] != 4 { break channel; }
    };
    ensure!(status[0] == 0, "目前無法查閱文字編輯器的位置");
    editor_reply(channel, json)
}

fn editor_reply(channel: UnixStream, json: bool) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    use serde_json::json;
    let mut body = String::new();
    channel.take(8449).read_to_string(&mut body)?;
    ensure!(body.len() < 8448, "文字編輯器位置回覆過長");
    let fields: Vec<_> = body.strip_suffix('\n').context("文字編輯器位置回覆不完整")?.split('\t').collect();
    let (edit_token, fields) = match fields.as_slice() {
        ["v4", token, rest @ ..] if *token == "-" || editor_token(token) => {
            ((*token != "-").then_some(*token), rest)
        }
        rest => (None, rest),
    };
    let mut stats = None;
    let (base, anchor) = match fields {
        ["v3", row, col, lines, bytes, selected, chars, rest @ ..] => {
            let counts = [lines, bytes, selected, chars].map(|v| v.parse::<usize>());
            let [lines, bytes, selected, chars] = counts;
            stats = Some((lines?, bytes?, selected?, chars?));
            (rest, Some((row.parse::<usize>()?, col.parse::<usize>()?)))
        }
        ["v1", rest @ ..] => (rest, None),
        ["v2", row, col, rest @ ..] => (rest, Some((row.parse::<usize>()?, col.parse::<usize>()?))),
        _ => bail!("文字編輯器位置回覆版本不符"),
    };
    let [open, dirty, busy, confirming, line, column, encoded] = base else {
        bail!("文字編輯器位置回覆格式不符");
    };
    let flag = |value: &str| match value {
        "0" => Ok(false), "1" => Ok(true), _ => bail!("文字編輯器狀態格式不符"),
    };
    let (open, dirty, busy, confirming) = (flag(open)?, flag(dirty)?, flag(busy)?, flag(confirming)?);
    let (line, column): (usize, usize) = (line.parse()?, column.parse()?);
    ensure!((line == 0) == (column == 0) && line <= 65_537 && column <= 65_537,
        "文字編輯器行欄格式不符");
    if let Some((row,col)) = anchor {
        ensure!((row == 0) == (line == 0) && (col == 0) == (line == 0) && row <= 65_537 && col <= 65_537,
            "文字編輯器選取位置格式不符");
    }
    let anchor = anchor.filter(|_| line != 0);
    let selected_lines = anchor.map(|a| {
        let cursor = (line, column);
        let (start, end) = (a.min(cursor), a.max(cursor));
        if start == end { 0 } else { end.0 - start.0 + usize::from(end.1 != 1) }
    });
    if let Some((lines, bytes, selected, chars)) = stats {
        ensure!(bytes <= 65_536 && lines <= bytes+1 && lines >= line
            && lines >= anchor.map_or(0, |a| a.0) && (lines == 0) == (line == 0)
            && chars <= selected && selected <= bytes && selected <= chars*4
            && (chars != 0) == (selected_lines.unwrap_or(0) != 0),
            "文字編輯器統計數值不符");
    }
    let stats = stats.filter(|_| line != 0);
    ensure!(encoded.len() % 2 == 0 && encoded.bytes().all(|byte| byte.is_ascii_hexdigit()), "文字編輯器路徑格式不符");
    let bytes = (0..encoded.len()).step_by(2)
        .map(|i| u8::from_str_radix(&encoded[i..i+2], 16)).collect::<Result<Vec<_>, _>>()?;
    let path = Path::new(OsStr::from_bytes(&bytes));
    ensure!(bytes.is_empty() || (path.is_absolute() && !bytes.contains(&0)), "文字編輯器路徑無效");
    let path = (!bytes.is_empty()).then_some(path);
    if json {
        println!("{}", json!({"edit_token":edit_token, "open":open, "dirty":dirty, "busy":busy, "awaiting_confirmation":confirming,
            "line":(line != 0).then_some(line), "column":(column != 0).then_some(column),
            "anchor_line":anchor.map(|a| a.0), "anchor_column":anchor.map(|a| a.1),
            "selected":anchor.map(|a| a != (line,column)),
            "selected_lines":selected_lines, "selected_characters":stats.map(|s| s.3),
            "selected_bytes":stats.map(|s| s.2), "document_lines":stats.map(|s| s.0),
            "document_bytes":stats.map(|s| s.1),
            "path":path.map(Path::to_string_lossy),
            "path_hex":path.filter(|path| path.to_str().is_none()).map(agenticos::monitor::process_location::hex_path)}));
    } else if !open { println!("文字編輯器已關閉"); }
    else if confirming { println!("文字編輯器正在等待確認"); }
    else if busy { println!("文字編輯器正在處理檔案"); }
    else if let Some((row,col)) = anchor.filter(|&a| a != (line,column)) {
        print!("{}  選取範圍 {row}:{col} → {line}:{column}",path.map(Path::to_string_lossy).unwrap_or("未命名".into()));
        if let Some((_, _, bytes, chars)) = stats {
            print!("  已選取 {} 行，{chars} 個字元，{bytes} 位元組", selected_lines.unwrap_or(0));
        }
        println!();
    }
    else if line != 0 { println!("{}  第 {line} 行，第 {column} 欄", path.map(Path::to_string_lossy).unwrap_or("未命名".into())); }
    else { println!("目前沒有開啟的文件"); }
    Ok(())
}

pub(super) fn conversation_compact(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法 agenticos --conversation-compact start|reset|auto-on|auto-off 對話識別碼 [--json]";
    if matches!(args, [help] if help == "--help" || help == "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    let (args, json) = match args.split_last() {
        Some((flag, rest)) if flag == "--json" => (rest, true),
        _ => (args, false),
    };
    let [action, id] = args else { bail!("{USAGE}"); };
    let (command, state, message) = match action.as_str() {
        "auto-on" => ("auto-context-on", "auto-on", "已啟用自動摘要，額外推論會使用目前模型"),
        "auto-off" => ("auto-context-off", "auto-off", "已關閉自動摘要，保留現有摘要"),
        "start" => ("compact-thread", "accepted", "已接受上下文壓縮要求"),
        "reset" => ("reset-thread-context", "reset", "已清除上下文摘要"),
        _ => bail!("{USAGE}"),
    };
    ensure!(agenticos::session::valid_conversation_id(id), "對話識別碼無效");
    let channel = desktop_channel(b'P', format!("{command}\t{id}").as_bytes())
        .map_err(|(_, error)| anyhow::Error::msg(error))?;
    let unconfirmed = "尚未收到桌面確認，可用 --conversation-context --thread 查閱摘要";
    let mut response = String::new();
    channel.take(16).read_to_string(&mut response).context(unconfirmed)?;
    match response.as_str() {
        "s" if json => println!("{}", serde_json::json!({"thread_id":id,"state":state})),
        "s" => println!("{message}\t{id}"),
        "n" => bail!("沒有更早的完整回覆可壓縮"),
        "b" => bail!("桌面正在處理其他工作"),
        "l" => bail!("請先在桌面設定 AI 供應商"),
        "t" => bail!("找不到一般對話"),
        "e" => bail!("無法處理上下文摘要"),
        "\x04" => bail!("請從已解鎖且可操作的桌面帳號執行"),
        _ => bail!("{unconfirmed}"),
    }
    Ok(())
}

pub(super) fn android(path: &Path) -> anyhow::Result<()> {
    desktop_request(0x1d, path.as_os_str().as_bytes()).map_err(|(_, error)| anyhow::Error::msg(error))
}

pub(super) fn android_request(path: &Path) -> serde_json::Value {
    match request_with_ack(0x1d, path.as_os_str().as_bytes()) {
        Ok(()) => serde_json::json!({"accepted":true,"dispatched":true,"window":"android","ready":null}),
        Err(RequestFailure::Unconfirmed(_)) => serde_json::json!({
            "error":"android_request_unconfirmed","execution_state":"outcome_unknown",
            "hint":"請先用 desktop_windows 核對 Android 視窗，勿重複送出。"
        }),
        Err(error) => serde_json::json!({"error":error.legacy().1,"execution_state":"not_dispatched","dispatched":false}),
    }
}

// 從標準輸入讀取草稿，避免命令內容出現在程序參數及桌面回執。
pub(super) fn terminal_open(args: &[String]) -> anyhow::Result<()> {
    let mut data = vec![b'n'];
    match args {
        [] => {}
        [arg] if arg == "-" => {
            io::stdin().take(1025).read_to_end(&mut data)?;
        }
        _ => anyhow::bail!("用法  agenticos --terminal-open [-]"),
    }
    anyhow::ensure!(agenticos::desktop::terminal_draft::valid(&data[1..]), "請使用單行指令，最多 1024 位元組");
    let outcome = match start_desktop_request(b'T', &data) {
        Err(RequestFailure::Before(..)) => "not_dispatched",
        Err(_) => "outcome_unknown",
        Ok(mut channel) => {
            let mut reply = [0; 1];
            match channel.read_exact(&mut reply) {
                Ok(()) => match reply[0] {
                    0 => "opened",
                    5 => "tab_limit",
                    6 => "shell_unavailable",
                    _ => "rejected",
                },
                Err(_) => "outcome_unknown",
            }
        }
    };
    println!("{}", serde_json::json!({"outcome":outcome,"executed":false,
        "draft_queued":outcome=="opened" && data.len()>1}));
    Ok(())
}
