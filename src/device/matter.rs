// 本機 Matter 控制器的窄介面。配對碼不進入命令列或工具目錄。
use anyhow::{Context, Result, bail, ensure};
use serde_json::{Value, json};
use std::{
    collections::BTreeMap,
    io::{self, BufRead, BufReader, Read, Write},
    os::unix::net::UnixStream,
    path::PathBuf,
    time::{Duration, Instant},
};

pub(crate) const TOOLS: &[&str] = &[
    "matter_status",
    "matter_devices",
    "matter_discover",
    "matter_set_power",
    "matter_set_brightness",
];

const HELP: &str = "agenticos --matter status | list | discover
agenticos --matter mcp [--allow 工具清單]  預設僅查詢服務和裝置\nagenticos --matter pair                 從標準輸入讀取一行配對碼
agenticos --matter on|off 裝置 端點      設定指定端點的開關
agenticos --matter brightness 裝置 端點 百分比  僅調整已開啟的燈，整數 1 至 100
agenticos --matter unpair 裝置          解除本機控制器的配對";

fn socket() -> Result<PathBuf> {
    #[cfg(target_os = "macos")]
    return Ok(
        PathBuf::from(std::env::var_os("HOME").context("未設定個人目錄")?)
            .join("Library/Application Support/AgenticOS/Matter/control.sock"),
    );
    #[cfg(not(target_os = "macos"))]
    Ok("/run/agenticos-matter/control.sock".into())
}

fn connect(path: PathBuf) -> io::Result<UnixStream> {
    #[cfg(target_os = "macos")]
    if path.as_os_str().len() >= 104 {
        use std::os::unix::fs::{PermissionsExt, symlink};
        // 不切換多執行緒工具的工作目錄。透過一次性的私人短路徑連到原本的 socket。
        let temp = tempfile::Builder::new()
            .permissions(std::fs::Permissions::from_mode(0o700))
            .tempdir_in("/tmp")?;
        let link = temp.path().join("home");
        symlink(std::path::absolute(&path)?.parent().unwrap(), &link)?;
        return UnixStream::connect(link.join("control.sock"));
    }
    UnixStream::connect(path)
}

fn exchange(body: Value, until: Option<Instant>, snapshot: bool) -> Result<Value> {
    let action = body["action"].as_str().unwrap_or_default();
    let mut stream = match connect(socket()?) {
        Ok(s) => s,
        Err(err)
            if (action == "status" || snapshot)
                && matches!(
                    err.kind(),
                    io::ErrorKind::NotFound | io::ErrorKind::ConnectionRefused
                ) =>
        {
            return Ok(json!({"running":false}));
        }
        Err(err) => return Err(err).context("無法連線到本機 Matter 服務"),
    };
    let seconds = match action {
        "pair" => 90,
        "unpair" => 45,
        "status" | "list" => 3,
        _ => 12,
    };
    let mut timeout = Duration::from_secs(seconds);
    if let Some(deadline) = until {
        timeout = timeout.min(deadline.saturating_duration_since(Instant::now()));
    }
    ensure!(!timeout.is_zero(), "Matter 操作逾時");
    stream.set_write_timeout(Some(timeout))?;
    stream.set_read_timeout(Some(timeout))?;
    writeln!(stream, "{body}")?;
    let mut reply = String::new();
    BufReader::new(stream)
        .take(65538)
        .read_line(&mut reply)
        .context("Matter 操作尚未確認，請查閱裝置狀態")?;
    ensure!(
        reply.ends_with('\n') && reply.len() <= 65537,
        "Matter 回覆不完整"
    );
    let result: Value = serde_json::from_str(&reply)?;
    ensure!(result.is_object(), "Matter 回覆格式錯誤");
    Ok(result)
}

fn request(body: Value, until: Option<Instant>) -> Result<Value> {
    let result = exchange(body, until, false)?;
    if let Some(kind) = result["error"].as_str() {
        bail!(
            "{}",
            match kind {
                "offline" => "裝置尚未連線",
                "busy" => "控制器忙碌中",
                "invalid_code" => "配對碼格式錯誤",
                "unknown_device" => "找不到已配對的裝置",
                "unsupported_endpoint" => "此端點不支援開關",
                "unsupported_brightness" => "此端點不支援燈具調光",
                "light_off" => "請先確認燈具已開啟",
                "invalid_percent" => "亮度須為 1 至 100 的整數",
                "too_large" => "裝置清單超過回覆上限",
                _ => "Matter 操作未確認，請先查閱裝置狀態",
            }
        )
    }
    Ok(result)
}

fn validate_id(id: &str) -> Result<()> {
    ensure!(
        (1..=64).contains(&id.len())
            && id
                .bytes()
                .all(|b| b.is_ascii_alphanumeric() || b"_-".contains(&b)),
        "無效的裝置代號"
    );
    Ok(())
}

fn target(id: &str, endpoint: &str) -> Result<u16> {
    validate_id(id)?;
    let endpoint = endpoint.parse::<u16>().context("請提供數字端點")?;
    ensure!((1..=65534).contains(&endpoint), "端點超出範圍");
    Ok(endpoint)
}

fn control(action: &str, id: &str, endpoint: &str) -> Result<Value> {
    ensure!(matches!(action, "on" | "off"), "開關只接受 on 或 off");
    let endpoint = target(id, endpoint)?;
    Ok(json!({"action":action,"id":id,"endpoint":endpoint}))
}

fn brightness(id: &str, endpoint: &str, percent: &str) -> Result<Value> {
    let endpoint = target(id, endpoint)?;
    let percent = percent
        .parse::<u8>()
        .ok()
        .filter(|n| (1..=100).contains(n))
        .context("亮度須為 1 至 100 的整數")?;
    Ok(json!({"action":"brightness","id":id,"endpoint":endpoint,"percent":percent}))
}

fn pairing(code: &str) -> Result<Value> {
    let code = code.trim();
    ensure!(code.len() <= 259 && code.is_ascii(), "請輸入配對碼");
    let code = if let Some(payload) = code.strip_prefix("MT:") {
        ensure!(
            payload.len() >= 8
                && payload
                    .bytes()
                    .all(|c| c.is_ascii_uppercase() || c.is_ascii_digit() || b".- ".contains(&c)),
            "無效的配對碼"
        );
        code.to_owned()
    } else {
        let digits = code.replace([' ', '-'], "");
        ensure!(
            matches!(digits.len(), 11 | 21) && digits.bytes().all(|c| c.is_ascii_digit()),
            "無效的配對碼"
        );
        digits
    };
    Ok(json!({"action":"pair","code":code}))
}

#[derive(serde::Deserialize)]
#[serde(tag = "action", rename_all = "lowercase", deny_unknown_fields)]
enum DesktopCommand {
    List {},
    Discover {},
    Pair {
        code: String,
    },
    Unpair {
        id: String,
    },
    Power {
        id: String,
        endpoint: u16,
        on: bool,
    },
    Brightness {
        id: String,
        endpoint: u16,
        percent: u8,
    },
}
fn desktop_command(data: &[u8]) -> Result<Value> {
    ensure!(data.len() <= 1024, "要求過大");
    Ok(match serde_json::from_slice(data)? {
        DesktopCommand::List {} => json!({"action":"list"}),
        DesktopCommand::Discover {} => json!({"action":"discover"}),
        DesktopCommand::Pair { code } => pairing(&code)?,
        DesktopCommand::Unpair { id } => {
            validate_id(&id)?;
            json!({"action":"unpair","id":id})
        }
        DesktopCommand::Brightness {
            id,
            endpoint,
            percent,
        } => brightness(&id, &endpoint.to_string(), &percent.to_string())?,
        DesktopCommand::Power { id, endpoint, on } => {
            control(if on { "on" } else { "off" }, &id, &endpoint.to_string())?
        }
    })
}

fn dispatch_page(data: &[u8]) {
    let result = match desktop_command(data) {
        Ok(body) => {
            let snapshot = body["action"] == "list";
            exchange(body, None, snapshot)
                .unwrap_or_else(|_| json!({"error":"operation_unconfirmed"}))
        }
        Err(_) => json!({"error":"invalid_request"}),
    };
    println!("{result}");
}

pub fn desktop() -> Result<()> {
    let mut data = Vec::new();
    io::stdin().lock().take(1025).read_to_end(&mut data)?;
    dispatch_page(&data);
    Ok(())
}

// Mac 只接受與編譯時完全相同的頁面和程式。客體傳來的應用程式名稱不能作為授權依據。
fn verified_request(input: &[u8]) -> Result<&[u8]> {
    input
        .strip_prefix(&include_bytes!("../../apps/matter/index.html")[..])
        .and_then(|v| v.strip_prefix(&[0]))
        .and_then(|v| v.strip_prefix(&include_bytes!("../../apps/matter/app.js")[..]))
        .and_then(|v| v.strip_prefix(&[0]))
        .context("智慧家庭頁面不相符")
}
pub fn apple_page() -> Result<()> {
    let mut data = Vec::new();
    io::stdin()
        .lock()
        .take(256 * 1024 + 1)
        .read_to_end(&mut data)?;
    ensure!(data.len() <= 256 * 1024, "要求過大");
    dispatch_page(verified_request(&data)?);
    Ok(())
}

pub(crate) fn tool(
    name: &str,
    args: &BTreeMap<String, String>,
    until: Option<Instant>,
) -> Result<Value> {
    let body = match name {
        "matter_status" => json!({"action":"status"}),
        "matter_devices" => json!({"action":"list"}),
        "matter_discover" => json!({"action":"discover"}),
        "matter_set_power" => control(&args["power"], &args["id"], &args["endpoint"])?,
        "matter_set_brightness" => brightness(&args["id"], &args["endpoint"], &args["percent"])?,
        _ => bail!("未知的 Matter 工具"),
    };
    request(body, until)
}

pub fn cli(args: &[String]) -> Result<()> {
    if let [mode, rest @ ..] = args
        && mode == "mcp"
    {
        return crate::agent::local_tools::matter_mcp(rest);
    }
    let body = match args {
        [] => {
            println!("{HELP}");
            return Ok(());
        }
        [s] if s == "--help" => {
            println!("{HELP}");
            return Ok(());
        }
        [s] if matches!(s.as_str(), "status" | "list" | "discover") => json!({"action":s}),
        [s] if s == "pair" => {
            let mut code = String::new();
            io::stdin().lock().take(300).read_line(&mut code)?;
            pairing(&code)?
        }
        [s, id] if s == "unpair" => {
            validate_id(id)?;
            json!({"action":"unpair","id":id})
        }
        [s, id, ep, percent] if s == "brightness" => brightness(id, ep, percent)?,
        [s, id, ep] => control(s, id, ep)?,
        _ => bail!("{HELP}"),
    };
    println!("{}", request(body, None)?);
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn page_and_command_both_checked() {
        use crate::{apps::AppView, workspace::workbench_apps};
        let manifest = workbench_apps::manifest(workbench_apps::MATTER).unwrap();
        let Some(AppView::Web { html, script }) = manifest.view else {
            panic!()
        };
        let mut input = format!("{html}\0{script}\0").into_bytes();
        input.extend_from_slice(br#"{"action":"list"}"#);
        assert_eq!(
            desktop_command(verified_request(&input).unwrap()).unwrap()["action"],
            "list"
        );
        for pos in [0, html.len() + 1] {
            input[pos] ^= 1;
            assert!(verified_request(&input).is_err());
            input[pos] ^= 1;
        }
        for invalid in [
            r#"{"action":"toggle"}"#,
            r#"{"action":"power","id":"peer1","endpoint":0,"on":true}"#,
            r#"{"action":"list","code":"sensitive"}"#,
            r#"{"action":"unpair","id":"*"}"#,
            r#"{"action":"pair","code":"abc"}"#,
        ] {
            assert!(desktop_command(invalid.as_bytes()).is_err());
        }
        assert_eq!(
            desktop_command(br#"{"action":"power","id":"peer1","endpoint":2,"on":false}"#).unwrap(),
            json!({"id":"peer1","action":"off","endpoint":2})
        );
    }
    #[test]
    fn brightness_requires_an_explicit_valid_target_and_percent() {
        for value in ["0", "101", "1.1", "25%", "1e2", "", "-10", "30\n"] {
            assert!(brightness("light", "1", value).is_err());
        }
        for value in [1, 50, 100] {
            let req = json!({"action":"brightness","id":"light","endpoint":1,"percent":value});
            assert_eq!(desktop_command(req.to_string().as_bytes()).unwrap(), req);
            assert_eq!(brightness("light", "1", &value.to_string()).unwrap(), req);
        }
        for invalid in [
            r#"{"action":"brightness","id":"light","endpoint":1,"percent":45,"on":true}"#,
            r#"{"action":"brightness","id":"light","endpoint":0,"percent":45}"#,
            r#"{"action":"brightness","id":"light","endpoint":1,"percent":0}"#,
            r#"{"action":"brightness","id":"*","endpoint":1,"percent":45}"#,
        ] {
            assert!(desktop_command(invalid.as_bytes()).is_err());
        }
    }
    #[test]
    fn only_explicit_power_commands_for_valid_endpoints() {
        assert_eq!(control("off", "peer1", "2").unwrap()["endpoint"], 2);
        for invalid in ["0", "65535", "-1", "1.3", "1\n"] {
            assert!(control("off", "peer1", invalid).is_err());
        }
        for op in ["pair", "toggle", "unpair", ""] {
            assert!(control(op, "peer1", "1").is_err());
        }
        assert!(control("on", "*", "1").is_err());
    }
}
