//! Linux AirDrop。傳輸在桌面使用者帳號下執行，無線介面由 Owly 管理。
use anyhow::{Context, Result, bail, ensure};
use serde_json::{Value, json};
use std::{
    fs,
    io::{self, BufRead, BufReader, IsTerminal, Read, Write},
    path::{Path, PathBuf},
    process::{Child, Command, Stdio},
    time::Duration,
};
const ENGINE: &str = "/opt/agenticos/owly";
const HELP: &str = "agenticos --airdrop status | check | browse | receive | send 檔案… | text | png | url 網址\n文字和 PNG 從標準輸入讀取。傳送時請在終端機選擇裝置並確認。接收最多開放 10 分鐘，須逐次確認。";
fn owly(args: &[&str]) -> Command {
    use std::os::unix::process::CommandExt;
    let mut c = Command::new(ENGINE);
    // 桌面或控制程序異常終止時一併歸還無線介面。
    let parent = std::process::id();
    unsafe {
        c.pre_exec(move || {
            if libc::prctl(libc::PR_SET_PDEATHSIG, libc::SIGTERM) != 0
                || libc::getppid() as u32 != parent
            {
                return Err(io::Error::from_raw_os_error(libc::EPIPE));
            }
            Ok(())
        });
    }
    c.args(args)
        .env_remove("DBUS_SYSTEM_BUS_ADDRESS")
        .env("TOKIO_WORKER_THREADS", "2");
    c
}
fn diagnosis(v: &Value, installed: bool, allowed: bool, active: bool) -> Value {
    let missing = v["missing"].as_array();
    let mut blockers = Vec::new();
    if !installed {
        blockers.push("engine");
    } else if let Some(entries) = missing {
        for entry in entries {
            let id = match entry["id"].as_str() {
                Some("hardware") => "hardware",
                Some("backend") => "backend",
                Some("radio") => "radio",
                _ => "unknown",
            };
            if !blockers.contains(&id) {
                blockers.push(id);
            }
        }
        if offline(v) && !allowed {
            blockers.push("offline_disabled");
        }
        if blockers.is_empty() && !compatible(v, allowed) {
            blockers.push("unsupported");
        }
    } else {
        blockers.push("invalid_report");
    }
    json!({
        "engine_installed": installed, "awdl": active,
        "mode":v["mode"].as_str(), "channel":v["channel"].as_u64(),
        "driver":v["driver"].as_str(), "hardware_status":v["status"].as_str(),
        "interrupts_wifi":v["mode"].as_str().and_then(|m|match m {
            "shared"|"concurrent"=>Some(false), "exclusive"|"active-monitor"=>Some(true), _=>None
        }),
        "preflight_passed":blockers.is_empty(), "blockers":blockers,
        "discovery_tested":false, "transfer_tested":false
    })
}
fn report() -> Result<Value> {
    let active = Path::new("/sys/class/net/awdl0").exists();
    let allowed = Path::new("/etc/owly/allow-offline").is_file();
    let installed = Path::new(ENGINE).try_exists()?;
    let v = if installed {
        let out = owly(&["doctor", "--json"])
            .output()
            .context("無法執行 AirDrop 診斷")?;
        serde_json::from_slice(&out.stdout).context("無法取得無線介面狀態")?
    } else {
        Value::Null
    };
    Ok(
        json!({"engine":"owly","awdl":active,"diagnosis":diagnosis(&v,installed,allowed,active),"radio":v}),
    )
}
fn show_check(d: &Value) {
    println!("AirDrop 無線診斷\n");
    println!(
        "無線驅動    {}",
        safe(d["driver"].as_str().unwrap_or("未知"))
    );
    println!(
        "通道模式    {}",
        match d["mode"].as_str() {
            Some("shared") => "與 Wi-Fi 共用",
            Some("concurrent") => "雙頻並行，結束時可能短暫重新連線",
            Some("active-monitor" | "exclusive") => "獨占，使用時會中斷 Wi-Fi",
            _ => "未知",
        }
    );
    if let Some(ch) = d["channel"].as_u64().filter(|&n| n > 0) {
        println!("預定頻道    {ch}");
    }
    println!(
        "AWDL 介面   {}",
        if d["awdl"] == true {
            "已建立"
        } else {
            "未建立"
        }
    );
    if d["hardware_status"] == "untested" {
        println!("此硬體設定仍待實機驗證。");
    }
    if d["preflight_passed"] == true {
        println!("\n通道前置檢查通過。");
    }
    for item in d["blockers"].as_array().into_iter().flatten() {
        println!(
            "{}",
            match item.as_str() {
                Some("engine") => "尚未安裝 Owly 引擎。",
                Some("hardware") => "請檢查無線網卡與驅動是否支援所選模式。",
                Some("backend") => "請檢查 owlyd、系統服務與必要元件。",
                Some("radio") =>
                    "請檢查 Wi-Fi 開關、連線與可用頻道。共用模式需要主頻道 6、44 或 149。",
                Some("offline_disabled") => "尚未允許暫時中斷 Wi-Fi。",
                _ => "無法確認通道設定，請檢查 agenticos --airdrop status。",
            }
        );
    }
    println!("本次未搜尋裝置或測試傳輸。");
}
fn safe(s: &str) -> String {
    s.chars()
        .filter(|c| !c.is_control() && !matches!(c,'\u{202a}'..='\u{202e}'|'\u{2066}'..='\u{2069}'))
        .collect()
}
struct Session(Child);
impl Drop for Session {
    fn drop(&mut self) {
        if self.0.try_wait().ok().flatten().is_none() {
            // SAFETY: 子程序尚未回收，PID 仍屬於這次建立的工作。
            unsafe {
                libc::kill(self.0.id() as i32, libc::SIGTERM);
            }
            for _ in 0..40 {
                if self.0.try_wait().ok().flatten().is_some() {
                    return;
                }
                std::thread::sleep(Duration::from_millis(50));
            }
            let _ = self.0.kill();
            let _ = self.0.wait();
        }
    }
}
fn offline(v: &Value) -> bool {
    matches!(v["mode"].as_str(), Some("exclusive" | "active-monitor"))
}
fn compatible(v: &Value, allow_offline: bool) -> bool {
    (matches!(v["mode"].as_str(), Some("shared" | "concurrent")) || (allow_offline && offline(v)))
        && matches!(v["channel"].as_u64(), Some(6 | 44 | 149))
        && v["missing"].as_array().is_some_and(Vec::is_empty)
}
struct Lease {
    session: Session,
    exclusive: bool,
}
#[path = "airdrop_ble.rs"]
mod ble;
fn radio() -> Result<Option<Lease>> {
    radio_for(false)
}
fn radio_for(confirmed: bool) -> Result<Option<Lease>> {
    if Path::new("/sys/class/net/awdl0").exists() {
        return Ok(None);
    }
    let r = report()?;
    ensure!(
        r["diagnosis"]["engine_installed"] == true,
        "請先安裝 AirDrop 引擎 owly"
    );
    let v = &r["radio"];
    let allowed = Path::new("/etc/owly/allow-offline").is_file();
    if offline(v) && !allowed {
        bail!("尚未啟用臨時獨占 Wi-Fi 通道");
    }
    if !compatible(v, allowed) {
        if let Some(m) = v["missing"].as_array() {
            for x in m {
                if let Some(s) = x["say"].as_str() {
                    eprintln!("{}", safe(s))
                }
            }
        }
        bail!(
            "AirDrop 未就緒。請檢查 owlyd、藍牙及授權。共用模式需要主頻道 6、44 或 149，雙頻模式需要可用的第二個頻道。"
        )
    }
    if offline(v) && !confirmed {
        ensure!(
            io::stderr().is_terminal()
                && ask("這會暫時中斷 Wi-Fi 與遠端連線，結束後重新連線。繼續？[y/N] ")?
                    .eq_ignore_ascii_case("y"),
            "已取消"
        );
    }
    let mut session = Session(
        owly(&["radio", "up", "--json", "--for", "660"])
            .stdin(Stdio::null())
            .stdout(Stdio::piped())
            .spawn()?,
    );
    let mut line = String::new();
    BufReader::new(session.0.stdout.take().unwrap()).read_line(&mut line)?;
    ensure!(
        serde_json::from_str::<Value>(&line).is_ok_and(|e| e["event"] == "ready"),
        "無法啟動 AirDrop 無線介面"
    );
    Ok(Some(Lease {
        session,
        exclusive: offline(v),
    }))
}
fn devices(data: &[u8]) -> Result<Vec<(String, String)>> {
    let mut found = Vec::new();
    for line in data.lines() {
        let v: Value = serde_json::from_str(&line?)?;
        if v["event"] != "receiver" {
            continue;
        }
        let Some(id) = v["id"].as_str() else { continue };
        if id.is_empty()
            || id.len() > 128
            || !id.bytes().all(|c| c.is_ascii_alphanumeric() || c == b':')
            || found.iter().any(|(i, _)| i == id)
        {
            continue;
        }
        found.push((id.to_owned(), safe(v["name"].as_str().unwrap_or("?"))));
    }
    Ok(found)
}
fn browse() -> Result<Vec<(String, String)>> {
    eprintln!("正在尋找附近裝置，請將對方的 AirDrop 設為「開放所有人 10 分鐘」。");
    let out = owly(&["browse", "--json", "--seconds", "14"])
        .stderr(Stdio::inherit())
        .output()?;
    ensure!(out.status.success(), "AirDrop 搜尋失敗");
    devices(&out.stdout)
}
fn ask(prompt: &str) -> Result<String> {
    eprint!("{prompt}");
    io::stderr().flush()?;
    let mut line = String::new();
    BufReader::new(fs::File::open("/dev/tty")?).read_line(&mut line)?;
    Ok(line.trim().to_owned())
}
fn send(paths: &[PathBuf], url: Option<&str>) -> Result<()> {
    ensure!(
        (!paths.is_empty() || url.is_some()) && paths.len() <= 256,
        "請選擇 1 到 256 個檔案"
    );
    let mut total = 0u64;
    for p in paths {
        let info = p
            .symlink_metadata()
            .with_context(|| format!("無法讀取 {p:?}"))?;
        ensure!(info.is_file(), "只接受一般檔案 {p:?}");
        fs::File::open(p)?;
        total = total
            .checked_add(info.len())
            .context("檔案總長度超出限制")?;
        eprintln!("  {:?}  {} B", p.file_name().unwrap(), info.len());
    }
    if let Some(u) = url {
        let link = url::Url::parse(u)?;
        ensure!(
            matches!(link.scheme(), "http" | "https") && link.has_host() && safe(u) == u,
            "僅支援 HTTP 或 HTTPS 網址"
        );
        eprintln!("{u:?}");
    } else {
        eprintln!("共 {} 個檔案，{total} B", paths.len());
    }
    ensure!(io::stderr().is_terminal(), "請從互動終端機確認傳送");
    let _lease = radio()?;
    let found = browse()?;
    ensure!(!found.is_empty(), "未找到接收裝置");
    for (i, (id, name)) in found.iter().enumerate() {
        eprintln!("  {}. {}  [{}]", i + 1, name, id);
    }
    let n = ask("選擇裝置編號，直接按 Enter 取消  ")?;
    if n.is_empty() {
        return Ok(());
    }
    let (id, name) = found
        .get(n.parse::<usize>()?.wrapping_sub(1))
        .context("無效的裝置編號")?;
    if !ask(&format!("請核對接收裝置 {name} [{id}]，確認傳送？[y/N] "))?.eq_ignore_ascii_case("y")
    {
        return Ok(());
    }
    let mut c = owly(&["send", "--to", id]);
    apply_display_name(&mut c);
    if let Some(u) = url {
        c.args(["--url", u]);
    } else {
        c.arg("--").args(paths);
    }
    let result = c.output()?;
    ensure!(
        result.status.success(),
        "傳送失敗或對方已拒絕。{}",
        safe(&String::from_utf8_lossy(&result.stderr))
    );
    println!("AirDrop 傳送完成");
    Ok(())
}
fn apply_display_name(cmd: &mut Command) {
    if let Ok(name) = fs::read_to_string("/etc/owly/display-name") {
        let name = name.trim();
        if !name.is_empty() && name.len() <= 63 && safe(name) == name && !name.starts_with('-') {
            cmd.args(["--name", name]);
        }
    }
}
fn receive() -> Result<()> {
    ensure!(io::stdin().is_terminal(), "請從互動終端機接收");
    let dir = PathBuf::from(std::env::var_os("HOME").context("缺少家目錄")?)
        .join("Downloads")
        .join("AirDrop");
    fs::create_dir_all(&dir)?;
    ensure!(dir.symlink_metadata()?.is_dir(), "無效的接收目錄");
    let mut lease = radio()?;
    // 沒有收到 mDNS 公告時，Owly 會向 AWDL 鄰居的 8770 埠查詢。
    let mut cmd = owly(&["receive", "--port", "8770", "--dir"]);
    cmd.arg(&dir);
    if lease.as_ref().is_some_and(|l| l.exclusive) {
        cmd.arg("--once");
        eprintln!("完成一批傳輸後會結束接收並恢復 Wi-Fi。");
    }
    apply_display_name(&mut cmd);
    eprintln!(
        "AirDrop 接收最多開放 10 分鐘。請核對每筆要求，15 秒內輸入 y 接受，Enter 拒絕，Ctrl+C 結束。\n存放位置 {dir:?}"
    );
    let mut rx = Session(cmd.spawn()?);
    for _ in 0..6000 {
        if let Some(l) = &mut lease {
            ensure!(l.session.0.try_wait()?.is_none(), "無線通道已關閉");
        }
        if let Some(s) = rx.0.try_wait()? {
            ensure!(s.success(), "接收失敗");
            return Ok(());
        }
        std::thread::sleep(Duration::from_millis(100))
    }
    println!("已結束接收");
    Ok(())
}
fn clip(kind: &str, reader: impl Read) -> Result<()> {
    let mut data = Vec::new();
    reader.take(4194305).read_to_end(&mut data)?;
    ensure!(
        !data.is_empty() && data.len() <= 4194304,
        "剪貼簿為空或超過 4 MiB"
    );
    let name = if kind == "png" {
        ensure!(data.starts_with(b"\x89PNG\r\n\x1a\n"), "無效 PNG");
        "Clipboard.png"
    } else {
        let text = std::str::from_utf8(&data)?;
        eprintln!("文字預覽  {:?}", text.chars().take(100).collect::<String>());
        if (text.starts_with("https://") || text.starts_with("http://"))
            && !text.contains(char::is_whitespace)
        {
            return send(&[], Some(text));
        }
        "Clipboard.txt"
    };
    let dir = tempfile::Builder::new().prefix("airdrop-").tempdir()?;
    let path = dir.path().join(name);
    fs::write(&path, data)?;
    send(&[path], None)
}
pub(super) fn run(args: &[String]) -> Result<()> {
    let Some((mode, rest)) = args.split_first() else {
        println!("{HELP}");
        return Ok(());
    };
    match mode.as_str() {
        "--help" | "-h" => println!("{HELP}"),
        "ble-wait" => ble::wait()?,
        "desktop-listen" => ble::listen()?,
        "check" => show_check(&report()?["diagnosis"]),
        "status" => println!("{}", report()?),
        "browse" => {
            let _lease = radio()?;
            for (id, name) in browse()? {
                println!("{}", json!({"id":id,"name":name}));
            }
        }
        "send" => send(&rest.iter().map(PathBuf::from).collect::<Vec<_>>(), None)?,
        "url" if rest.len() == 1 => send(&[], Some(&rest[0]))?,
        "receive" => receive()?,
        "png" | "text" => clip(mode, io::stdin().lock())?,
        "desktop" if rest.len() == 1 && matches!(rest[0].as_str(), "png" | "text") => {
            clip(&rest[0], fs::File::open("/proc/self/fd/3")?)?
        }
        _ => bail!("{HELP}"),
    }
    Ok(())
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn diagnostic_does_not_claim_delivery() {
        let mut v = json!({"mode":"concurrent","channel":6,"missing":[],"status":"untested"});
        let d = diagnosis(&v, true, false, true);
        assert_eq!(d["preflight_passed"], true);
        assert_eq!(d["transfer_tested"], false);
        assert_eq!(d["discovery_tested"], false);
        v["mode"] = json!("exclusive");
        assert_eq!(
            diagnosis(&v, true, false, false)["blockers"],
            json!(["offline_disabled"])
        );
        v["missing"] = json!([{"id":"backend","say":"private"}]);
        let d = diagnosis(&v, true, true, true);
        assert_eq!(d["blockers"], json!(["backend"]));
        assert!(!d.to_string().contains("private"));
        assert_eq!(
            diagnosis(&Value::Null, false, false, false)["blockers"],
            json!(["engine"])
        );
    }
    #[test]
    fn radio_modes() {
        for (mode, ch, ok) in [
            ("shared", 44, true),
            ("concurrent", 6, true),
            ("shared", 161, false),
            ("exclusive", 6, false),
            ("active-monitor", 6, false),
            ("shared", 149, true),
        ] {
            let mut v = json!({"mode":mode,"channel":ch,"missing":[]});
            assert_eq!(compatible(&v, false), ok);
            assert_eq!(compatible(&v, true), ok || offline(&v));
            v["missing"] = json!(["backend"]);
            assert!(!compatible(&v, true));
        }
    }
    #[test]
    fn list() {
        let raw=b"{\"event\":\"receiver\",\"name\":\"a\\u001bb\",\"id\":\"0123abcdef56\"}\n{\"event\":\"receiver\",\"name\":\"other\",\"id\":\"0123abcdef56\"}\n{\"event\":\"receiver\",\"id\":\"--help\"}";
        assert_eq!(
            devices(raw).unwrap(),
            [("0123abcdef56".into(), "ab".into())]
        );
    }
}
