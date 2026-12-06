//! 圖形桌面的 xdg-open 檔案入口。
use super::files::{FileHandler, file_handlers, recents};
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
    path::Path,
    process::Command,
    time::Duration,
};
use url::Url;

const USAGE: &str = "用法  xdg-open 檔案、資料夾或 HTTP／HTTPS／file 網址\n      xdg-open --help | --manual | --version";
const HANDLER_USAGE: &str = "用法  agenticos --open-with preview|text-editor|document-editor|media-player 檔案";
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

fn open_file(path: &Path) -> Result<(), (u8, String)> {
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
        super::files::preferred_app(&path).map_or_else(
            || super::files::associated_app(&path).unwrap_or('f') as u8,
            FileHandler::wire,
        )
    } else {
        return Err((4, "請使用一般檔案或資料夾".into()));
    };
    desktop_request(action, path.as_os_str().as_bytes())?;
    if kind.is_file() && action != b'f' {
        let _ = recents::remember(&path);
    }
    Ok(())
}

fn desktop_channel(action: u8, bytes: &[u8]) -> Result<UnixStream, (u8, String)> {
    if action == b'P' {
        if bytes.len() > PLAN_CONTROL_REQUEST_MAX {
            return Err((4, "計畫要求過長".into()));
        }
    } else if bytes.len() >= libc::PATH_MAX as usize {
        return Err((4, "路徑或網址過長".into()));
    }
    let uid = unsafe { libc::geteuid() };
    if uid == 0 {
        return Err((4, "請從桌面的使用者帳號執行".into()));
    }
    let mut channel = connect(uid).map_err(|error| {
        let status = match error.kind() {
            io::ErrorKind::NotFound | io::ErrorKind::ConnectionRefused => 3,
            _ => 4,
        };
        (status, format!("無法連線到圖形桌面：{error}"))
    })?;
    channel.write_all(&[action])
        .and_then(|()| channel.write_all(bytes))
        .and_then(|()| channel.shutdown(Shutdown::Write))
        .map_err(|error| (4, format!("無法送出桌面要求：{error}")))?;
    Ok(channel)
}

fn desktop_request(action: u8, bytes: &[u8]) -> Result<(), (u8, String)> {
    let mut channel = desktop_channel(action, bytes)?;
    let mut reply = [0u8; 1];
    match channel.read_exact(&mut reply) {
        Ok(()) if reply[0] == 0 => Ok(()),
        Ok(()) if reply[0] == 3 => Err((
            3,
            if action == b'u' {
                "目前的 Chrome 套件或工作階段尚未提供網址開啟功能"
            } else {
                "請先安裝媒體播放執行元件（agenticos-media）"
            }
            .into(),
        )),
        Ok(_) => Err((4, "桌面忙碌、已鎖定或無法開啟這個項目".into())),
        Err(error) => Err((4, format!("桌面未確認開啟要求：{error}"))),
    }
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
    const LIMIT: u64 = 1280;
    let json = match args {
        [] => false,
        [flag] if flag == "--json" => true,
        [flag] if flag == "--help" => {
            println!("用法  agenticos --terminal-tabs [--json]");
            return Ok(());
        }
        _ => bail!("用法  agenticos --terminal-tabs [--json]"),
    };
    let mut socket = desktop_channel(b'T', &[])
        .map_err(|(_, message)| anyhow::Error::msg(message))?;
    let mut status = [0];
    socket.read_exact(&mut status).context("終端機未回報分頁")?;
    ensure!(status[0] == 0, "桌面已鎖定或未提供終端機分頁查詢");
    let mut body = String::new();
    socket.take(LIMIT + 1).read_to_string(&mut body)?;
    ensure!(body.len() as u64 <= LIMIT && body.ends_with('\n'), "分頁回覆未完整");
    let mut lines = body.lines();
    ensure!(lines.next() == Some("v1"), "分頁回覆格式不符");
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
    if json {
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

pub(super) fn show_clipboard_history() -> anyhow::Result<()> {
    desktop_request(b'c', &[]).map_err(|(_, error)| anyhow::Error::msg(error))
}
pub(super) fn character_view() -> anyhow::Result<()> {
    desktop_request(b'G', &[]).map_err(|(_, error)| anyhow::Error::msg(error))
}
pub(super) fn calculator() -> anyhow::Result<()> {
    desktop_request(b'C', &[]).map_err(|(_, error)| anyhow::Error::msg(error))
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

pub(super) fn windows(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --windows list [--all] [--json]\n      agenticos --windows pin|unpin 視窗ID\n      agenticos --windows focus|minimize|geometry 視窗ID [--json]\n      agenticos --windows tile 視窗ID 位置 [--json]\n      agenticos --windows split columns|rows 百分比 [--json]\n  加上 --all 可列出設定與對話框。\n  位置可用 left、right、top-left、top-right、bottom-left、bottom-right、maximized、floating。";
    const REPLY_LIMIT: usize = 2048;
    if matches!(args, [help] if help == "--help") {
        println!("{USAGE}");
        return Ok(());
    }
    let json = args.last().is_some_and(|flag| flag == "--json");
    let command = &args[..args.len() - usize::from(json)];
    let valid = |word: &str| {
        !word.is_empty() && word.len() <= 32
            && word.bytes().all(|b| b.is_ascii_lowercase() || b == b'-')
    };
    let request = match command {
        [] if !json => "list".into(),
        [op] if op == "list" => "list".into(),
        [op, flag] if op == "list" && flag == "--all" => "list-all".into(),
        [op, id] if matches!(op.as_str(), "geometry" | "focus" | "minimize")
            || (!json && matches!(op.as_str(), "pin" | "unpin")) => {
            ensure!(valid(id), "視窗 ID 格式不符");
            format!("{op}\t{id}")
        }
        [op, id, placement] if op == "tile" => {
            ensure!(valid(id), "視窗 ID 格式不符");
            ensure!(valid(placement), "視窗位置格式不符");
            format!("tile\t{id}\t{placement}")
        }
        [op, axis, percent] if op == "split" && matches!(axis.as_str(), "columns" | "rows") => {
            let percent: u8 = percent.parse().context(USAGE)?;
            ensure!(percent <= 100, "比例須在 0% 至 100% 之間");
            format!("split\t{axis}\t{percent}")
        }
        _ => bail!("{USAGE}"),
    };
    let mut channel = desktop_channel(b'W', request.as_bytes())
        .map_err(|(_, message)| anyhow::Error::msg(message))?;
    let mut status = [0u8; 1];
    channel.read_exact(&mut status).context("桌面未回報視窗狀態")?;
    ensure!(status[0] == 0, "桌面已鎖定或未提供視窗管理服務");
    let mut body = String::new();
    channel.take((REPLY_LIMIT + 1) as u64).read_to_string(&mut body)?;
    ensure!(
        body.len() <= REPLY_LIMIT && body.ends_with('\n'),
        "視窗回覆未完整"
    );
    let mut lines = body.lines();
    match lines.next() {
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
        Some("v1") => {}
        Some("E\tunknown") => bail!("無法識別這個視窗 ID"),
        Some("E\tclosed") => bail!("指定的視窗目前已關閉"),
        Some("E\tplacement") => bail!("無法識別指定的排列位置"),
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
        let (Some(id), Some(pinned), Some(minimized), Some(active), None) = (
            fields.next(), fields.next(), fields.next(), fields.next(), fields.next(),
        ) else {
            bail!("視窗欄位格式不符");
        };
        ensure!(valid(id), "視窗 ID 格式不符");
        rows.push(WindowReading {
            id,
            pinned: bit(pinned)?,
            minimized: bit(minimized)?,
            active: bit(active)?,
        });
    }
    if json {
        println!("{}", serde_json::to_string(&rows)?);
    } else if rows.is_empty() {
        let message = if request == "list-all" {
            "目前沒有開啟的視窗"
        } else {
            "目前沒有可置頂的視窗"
        };
        println!("{message}");
    } else {
        println!("視窗 ID\t置頂\t最小化\t作用中");
        let label = |value| if value { "是" } else { "否" };
        for row in rows {
            println!("{}\t{}\t{}\t{}",row.id,label(row.pinned),label(row.minimized),label(row.active));
        }
    }
    Ok(())
}

#[derive(Serialize)]
struct TimerReading<'a> {
    id: u64,
    duration_seconds: u32,
    remaining_ms: u64,
    state: &'a str,
    title: &'a str,
}

pub(super) fn timer(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --timer list [--json]\n      agenticos --timer start 秒數 [名稱] [--json]\n      agenticos --timer pause|resume|cancel ID [--json]";
    if matches!(args, [help] if help == "--help") {
        println!("{USAGE}");
        return Ok(());
    }
    let json = args.last().is_some_and(|option| option == "--json");
    let command = &args[..args.len() - usize::from(json)];
    let request = match command {
        [verb] if verb == "list" => "list".into(),
        [verb, value] | [verb, value, _] if verb == "start" => {
            let seconds: u32 = value.parse().context(USAGE)?;
            ensure!(
                (1..=86400).contains(&seconds),
                "請設定 1 秒到 24 小時的時間"
            );
            let title = command.get(2).map_or("", String::as_str);
            ensure!(
                title.len() <= 80 && !title.chars().any(char::is_control),
                "名稱須在 80 個位元組以內"
            );
            format!("start\t{seconds}\t{title}")
        }
        [verb, id] if matches!(verb.as_str(), "pause" | "resume" | "cancel") => {
            let id: u64 = id.parse().context(USAGE)?;
            ensure!(id > 0, "{USAGE}");
            format!("{verb}\t{id}")
        }
        _ => bail!("{USAGE}"),
    };
    let mut channel = desktop_channel(b'z', request.as_bytes())
        .map_err(|(_, message)| anyhow::Error::msg(message))?;
    let mut status = [0u8; 1];
    channel
        .read_exact(&mut status)
        .context("桌面未回報計時器狀態")?;
    ensure!(status[0] == 0, "桌面已鎖定或未提供計時器服務");
    let mut body = String::new();
    channel.take(1201).read_to_string(&mut body)?;
    ensure!(
        body.len() <= 1200 && body.ends_with('\n'),
        "計時器回覆未完整"
    );
    let mut lines = body.lines();
    match lines.next() {
        Some("v1") => {}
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
        timers.push(TimerReading {
            id: id.parse()?,
            duration_seconds: duration.parse()?,
            remaining_ms: left.parse()?,
            state,
            title,
        });
    }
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

#[derive(serde::Serialize)]
struct StopwatchLap {
    lap: usize,
    split_ms: u64,
    total_ms: u64,
}

#[derive(serde::Serialize)]
struct StopwatchReading<'a> {
    state: &'a str,
    elapsed_ms: u64,
    laps: Vec<StopwatchLap>,
}

pub(super) fn stopwatch(args: &[String]) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    const USAGE: &str = "用法  agenticos --stopwatch [status|start|pause|resume|lap|reset] [--json]";
    if matches!(args, [help] if help == "--help") {
        println!("{USAGE}");
        return Ok(());
    }
    let json = args.last().is_some_and(|option| option == "--json");
    let action = match &args[..args.len() - usize::from(json)] {
        [] => "status",
        [verb] if matches!(verb.as_str(), "status" | "start" | "pause" | "resume" | "lap" | "reset") => {
            verb.as_str()
        }
        _ => bail!("{USAGE}"),
    };
    let mut channel = desktop_channel(b'Z', action.as_bytes())
        .map_err(|(_, message)| anyhow::Error::msg(message))?;
    let mut status = [0];
    channel
        .read_exact(&mut status)
        .context("桌面未回報碼表狀態")?;
    ensure!(status[0] == 0, "桌面已鎖定或未提供碼表服務");
    let mut body = String::new();
    channel.take(4097).read_to_string(&mut body)?;
    ensure!(body.len() <= 4096 && body.ends_with('\n'), "碼表回覆未完整");
    let mut lines = body.lines();
    let head = lines.next().context("缺少碼表狀態")?;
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
    let mut reading = StopwatchReading {
        state,
        elapsed_ms,
        laps: Vec::new(),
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
            split_ms: total_ms - previous,
            total_ms,
        });
        previous = total_ms;
    }
    if json {
        println!("{}", serde_json::to_string(&reading)?);
    } else {
        println!("STATE\tELAPSED_MS\n{state}\t{elapsed_ms}");
        if !reading.laps.is_empty() {
            println!("LAP\tSPLIT_MS\tTOTAL_MS");
            for lap in reading.laps {
                println!("{}\t{}\t{}", lap.lap, lap.split_ms, lap.total_ms);
            }
        }
    }
    Ok(())
}

pub(super) fn capture(request: &[u8], clipboard: bool) -> anyhow::Result<()> {
    use anyhow::{Context, bail, ensure};
    let mut channel =
        desktop_channel(b's', request).map_err(|(_, error)| anyhow::Error::msg(error))?;
    channel.set_read_timeout(Some(Duration::from_secs(30)))?;
    let mut status = [0u8; 1];
    channel.read_exact(&mut status).context("桌面未回報截圖結果")?;
    if clipboard && status[0] == 5 {
        bail!("截圖超過圖片剪貼簿上限，請擷取較小的區域");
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
        println!("{}", if mode == "manual" { "勿擾" } else { "正常" });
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
}

#[derive(Serialize)]
struct Composition<'a> {
    state: &'a str,
    device_type: Option<&'a str>,
    device_name: Option<&'a str>,
    last_frame: Option<&'a str>,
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
    let fields: Vec<_> = line.split('\t').collect();
    let ["v1", w, h, dw, dh, bits, rotation, awake, state, kind, frame, device, driver] = fields.as_slice()
    else {
        anyhow::bail!("畫面狀態回覆格式不符");
    };
    ensure!(matches!(*state, "vulkan" | "software" | "starting" | "retrying")
        && matches!(*kind, "integrated_gpu" | "discrete_gpu" | "virtual_gpu" | "cpu" | "unknown")
        && matches!(*frame, "vulkan" | "software" | "none") && matches!(*awake, "0" | "1")
        && !device.chars().any(char::is_control) && !driver.chars().any(char::is_control),
        "畫面狀態回覆無效");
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
            interface: "fbdev", driver: (!driver.is_empty()).then_some(*driver),
        },
        composition: Composition {
            state,
            device_type: (*state == "vulkan").then_some(*kind),
            device_name: (*state == "vulkan" && !device.is_empty()).then_some(*device),
            last_frame: (*frame != "none").then_some(*frame),
        },
    })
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

pub(super) fn display_info(json: bool) -> anyhow::Result<()> {
    use anyhow::{Context, ensure};
    let mut channel = desktop_channel(b'i', &[]).map_err(|(_, error)| anyhow::Error::msg(error))?;
    let mut reply = [0u8; 1];
    channel.read_exact(&mut reply).context("桌面尚未回報顯示資訊")?;
    ensure!(reply[0] == 0, "目前的桌面未提供顯示資訊");
    let mut body = String::new();
    channel.take(1025).read_to_string(&mut body)?;
    ensure!(body.len() <= 1024, "顯示資訊超出回覆上限");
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
        println!("螢幕輸出\tfbdev {}", status.output.driver.unwrap_or(""));
        println!("桌面合成器\t{composition}");
        if let Some(device) = status.composition.device_name {
            println!("Vulkan 裝置\t{device}");
        }
        if let Some(path) = status.composition.last_frame {
            println!("上次畫面合成\t{}", if path == "vulkan" { "Vulkan" } else { "軟體合成" });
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
        let (path, choices) = file_handlers(path).map_err(|error| {
            let status = if error.kind() == io::ErrorKind::NotFound {
                2
            } else {
                4
            };
            (status, format!("無法讀取檔案：{error}"))
        })?;
        if !choices.contains(&handler) {
            return Err((4, "這個應用程式無法開啟指定的檔案".into()));
        }
        desktop_request(handler.wire(), path.as_os_str().as_bytes())?;
        let _ = recents::remember(&path);
        Ok(())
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
