//! Android APK 啟動入口。只把原始路徑交給已安裝的執行器，不在桌面解壓縮。
#[path = "android_wayland.rs"]
mod display_info;
#[path = "android_engines.rs"]
mod engines;
#[path = "android_manifest.rs"]
mod manifest_info;
use anyhow::{Context, Result, bail, ensure};
use serde_json::{Value, json};
use std::{
    env,
    ffi::OsString,
    fs::File,
    io::Read,
    os::unix::{fs::PermissionsExt, process::CommandExt},
    path::Path,
    process::Command,
};

const HELP: &str = "用法  agenticos --android [--check] 檔案.apk\n      agenticos --android --set-engine auto|atl|shiraz|a4l\n      agenticos --android --shiraz-inspect 檔案.apk\n      agenticos --android --apklayer 檔案.apk\n      agenticos --android --status [--json]\n      agenticos --android --check 檔案.apk --json\n      agenticos --android --desktop 檔案.apk --json";
const ADAPTER: &str = "/usr/local/libexec/agenticos-android";
fn apklayer() -> Option<&'static str> {
    ["/usr/local/bin/apklayer", "/usr/bin/apklayer"]
        .into_iter()
        .find(executable)
}
fn executable(path: &&str) -> bool {
    Path::new(path)
        .metadata()
        .is_ok_and(|m| m.is_file() && m.permissions().mode() & 0o111 != 0)
}
fn wayland() -> bool {
    ["WAYLAND_DISPLAY", "WAYLAND_SOCKET"]
        .iter()
        .any(|k| env::var_os(k).is_some_and(|v| !v.is_empty()))
}
fn runtime() -> Option<&'static str> {
    runtime_for(engines::preference())
}
fn runtime_for(name: &str) -> Option<&'static str> {
    match name {
        "auto" if executable(&ADAPTER) => Some(ADAPTER),
        "atl" | "auto" => [
            "/usr/local/bin/android-translation-layer",
            "/usr/bin/android-translation-layer",
        ]
        .into_iter()
        .find(executable),
        _ => engines::available(name),
    }
}
fn requires_wayland(engine: &str) -> bool {
    matches!(engine, engines::A4L | engines::A4L_RUN)
}
// ATL 會先正規化路徑，再比對 17 位元組的尾碼。短路徑改用私有暫存目錄，
// 保留檔名，避免影響依檔名選取的應用程式資料目錄。
fn engine_path(
    engine: &str,
    path: &Path,
) -> Result<(std::path::PathBuf, Option<tempfile::TempDir>)> {
    if matches!(
        engine,
        ADAPTER | engines::SHIRAZ_RUN | engines::SHIRAZ | engines::A4L | engines::A4L_RUN
    ) || path.as_os_str().len() >= 17
    {
        return Ok((path.to_owned(), None));
    }
    let dir = tempfile::Builder::new()
        .prefix("android-apk-")
        .permissions(std::fs::Permissions::from_mode(0o700))
        .tempdir_in("/tmp")?;
    let staged = dir
        .path()
        .join(path.file_name().context("無效的 APK 檔名")?);
    std::fs::copy(path, &staged).context("無法暫存短路徑 APK")?;
    inspect(&staged)?;
    Ok((staged, Some(dir)))
}
// ELF EI_CLASS、EI_DATA 與 e_machine。只讀標頭，不把 APK 內的程式庫載入程序。
fn elf_abi(header: &[u8; 20]) -> &'static str {
    if &header[..4] != b"\x7fELF" || header[5] != 1 {
        return "invalid";
    }
    match (header[4], u16::from_le_bytes([header[18], header[19]])) {
        (1, 3) => "x86",
        (2, 62) => "x86_64",
        (1, 40) => "armeabi-v7a",
        (2, 183) => "arm64-v8a",
        (2, 243) => "riscv64",
        _ => "unknown",
    }
}
fn inspect(path: &Path) -> Result<Value> {
    ensure!(
        path.is_file()
            && path
                .extension()
                .is_some_and(|e| e.eq_ignore_ascii_case("apk")),
        "請指定一般 APK 檔案"
    );
    let mut archive =
        zip::ZipArchive::new(File::open(path)?).context("不是 Android APK 或檔案已損毀")?;
    let mut manifest = archive
        .by_name("AndroidManifest.xml")
        .context("缺少 AndroidManifest.xml")?;
    let mut header = [0u8; 8];
    manifest.read_exact(&mut header)?;
    ensure!(
        header[..4] == [3, 0, 8, 0]
            && u32::from_le_bytes(header[4..].try_into()?) as u64 == manifest.size()
            && manifest.size() > 8,
        "無效的 Android 二進位清單"
    );
    let manifest_bytes = manifest.size();
    // 附加資訊限制在 4 MiB，避免對大型清單或壓縮異常的檔案無限配置。
    let metadata = if manifest_bytes <= 4 * 1024 * 1024 {
        let mut data = header.to_vec();
        (&mut manifest)
            .take(manifest_bytes - 7)
            .read_to_end(&mut data)?;
        ensure!(data.len() as u64 == manifest_bytes, "清單長度錯誤");
        manifest_info::metadata(&data)
    } else {
        None
    };
    drop(manifest);
    let mut abis = std::collections::BTreeMap::new();
    let mut dex = 0;
    let mut libraries = 0;
    let mut mismatches = std::collections::BTreeMap::new();
    let mut examples = Vec::new();
    for i in 0..archive.len() {
        let name = archive.name_for_index(i).context("APK 索引無效")?;
        if let Some(index) = name
            .strip_prefix("classes")
            .and_then(|v| v.strip_suffix(".dex"))
            && (index.is_empty() || index.parse::<u32>().is_ok_and(|i| i >= 2))
        {
            dex += 1;
        }
        if let Some((abi, file)) = name.strip_prefix("lib/").and_then(|s| s.split_once('/'))
            && !file.contains('/')
            && file.ends_with(".so")
            && file.len() > 3
            && (1..=32).contains(&abi.len())
            && abi
                .bytes()
                .all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'_')
        {
            libraries += 1;
            ensure!(abis.len() < 32 || abis.contains_key(abi), "APK 架構數過多");
            ensure!(libraries <= 4096, "APK 函式庫過多");
            let abi = abi.to_owned();
            let short = file.len() <= 96
                && file
                    .bytes()
                    .all(|b| b.is_ascii_alphanumeric() || b"_.+-".contains(&b));
            let label = if short {
                file.to_owned()
            } else {
                format!("#{i}")
            };
            *abis.entry(abi.clone()).or_insert(0usize) += 1;
            let mut header = [0; 20];
            let actual = match archive.by_index(i) {
                Ok(mut so) if so.size() >= 20 => {
                    if so.read_exact(&mut header).is_ok() {
                        elf_abi(&header)
                    } else {
                        "unreadable"
                    }
                }
                _ => "unreadable",
            };
            let expected = if abi == "armeabi" {
                "armeabi-v7a"
            } else {
                abi.as_str()
            };
            if actual != expected || matches!(actual, "unknown" | "invalid" | "unreadable") {
                if examples.len() < 8 {
                    examples.push(json!({"abi":abi,"file":label,"actual":actual}));
                }
                *mismatches.entry(abi).or_insert(0usize) += 1;
            }
        }
    }
    let native_match = (!abis.is_empty())
        .then(|| abis.contains_key(host_abi()) && !mismatches.contains_key(host_abi()));
    Ok(
        json!({"manifest_bytes":manifest_bytes,"manifest":metadata,"dex_files":dex,"native_libraries":libraries,
        "elf_issues_by_abi":mismatches,"elf_issue_examples":examples,"native_abis":abis.keys().collect::<Vec<_>>(),"libraries_by_abi":abis,"environment":status(false),"host_abi":host_abi(),"native_abi_matches":native_match,
        "signature_verified":false,"executed":false}),
    )
}

fn host_abi() -> &'static str {
    match env::consts::ARCH {
        "aarch64" => "arm64-v8a",
        "arm" => "armeabi-v7a",
        arch => arch,
    }
}

const DISPLAY_BRIDGE: &str = "/usr/local/libexec/agenticos-android-display";
// Shiraz 0.372.1 的 go-wasm/manifest.go 僅接受 minSdk 不高於 27。
fn check_engine_sdk(engine: &str, details: &Value) -> Result<()> {
    if engine == engines::SHIRAZ_RUN {
        let min = &details["manifest"]["min_sdk"];
        if let Some(api) = min.as_u64().or_else(|| min.as_str()?.parse().ok()) {
            ensure!(
                api <= 27,
                "APK 至少需要 Android API {api}，Shiraz 0.372.1 僅支援至 API 27"
            );
        }
    }
    Ok(())
}

fn private_wayland(engine: &str) -> bool {
    engine != ADAPTER && executable(&DISPLAY_BRIDGE)
}

// 桌面只提供摘要。未解鎖、舊版或離線時不推測 APK 是否正在執行。
fn desktop_session() -> Value {
    let unavailable = json!({"state":"unavailable"});
    let Ok(channel) = super::open::desktop_channel(0x1d, b"status") else {
        return unavailable;
    };
    let mut data = Vec::new();
    if channel.take(513).read_to_end(&mut data).is_err() || data.len() > 512 {
        return unavailable;
    }
    let Ok(value) = serde_json::from_slice::<Value>(&data) else {
        return unavailable;
    };
    if !matches!(value["state"].as_str(), Some("idle" | "starting" | "streaming" |
        "closed" | "exited" | "failed" | "incompatible" | "crashed")) {
        return unavailable;
    }
    let reason = value["end_reason"].as_str().filter(|r| matches!(*r,
        "window_closed" | "channel_closed" | "process_exit" | "system_exit" | "runtime_abort" | "incompatible"));
    json!({"state":value["state"], "end_reason":reason, "frames":value["frames"].as_u64(),
        "width":value["width"].as_u64(), "height":value["height"].as_u64(),
        "black_frame":value["black_frame"].as_bool(), "elapsed_ms":value["elapsed_ms"].as_u64()})
}

fn status(probe_display: bool) -> Value {
    let server = Path::new(XVNC)
        .metadata()
        .is_ok_and(|m| m.is_file() && m.permissions().mode() & 0o111 != 0);
    let engine = runtime();
    let direct = engine.is_some_and(private_wayland);
    let mut info = json!({"preference":engines::preference(),"optional_engines":engines::inventory(),"private_wayland":direct,"runtime":engine,"apklayer_path":apklayer(),"wayland_environment":wayland(),"host_abi":host_abi(),"xvnc_installed":server,
        "desktop_components_present":direct || server && engine.is_some_and(|e| !requires_wayland(e))});
    if probe_display { info["session"] = desktop_session(); }
    if probe_display && engine.is_some_and(requires_wayland) {
        info["a4l_external_display"] = match display_info::registry() {
            Ok(r) => r.info(),
            Err(e) => json!({"unavailable":e.to_string()}),
        };
        info["a4l_private_shm_only"] = json!(direct);
    }
    info
}

fn report(args: &[OsString]) -> Result<Value> {
    match args {
        [opt] if opt == "--status" => Ok(status(true)),
        [opt, file] if opt == "--check" || opt == "--desktop" => {
            let path = Path::new(file).canonicalize().context("無法讀取 APK")?;
            let details = inspect(&path)?;
            if opt == "--check" {
                return Ok(details);
            }
            ensure!(
                unsafe { libc::geteuid() } != 0,
                "請使用一般桌面帳號開啟 APK"
            );
            ensure!(
                details["environment"]["desktop_components_present"] == true,
                "缺少 Android 執行器或桌面顯示介面"
            );
            check_engine_sdk(runtime().context("尚未安裝 Android 執行器")?, &details)?;
            Ok(super::open::android_request(&path))
        }
        _ => bail!("{HELP}"),
    }
}
pub(super) fn run(args: Vec<OsString>) -> Result<()> {
    if let Some((flag, rest)) = args.split_last()
        && flag == "--json"
    {
        let reply=report(rest).unwrap_or_else(|error|json!({"error":error.to_string(),"execution_state":"not_dispatched","dispatched":false}));
        println!("{reply}");
        ensure!(reply.get("error").is_none(), "Android 要求未完成");
        return Ok(());
    }
    let (file, check, layer) = match args.as_slice() {
        [opt] if opt == "--help" => {
            println!("{HELP}");
            return Ok(());
        }
        [opt, name] if opt == "--set-engine" => {
            return engines::select(name.to_str().context("無效的引擎名稱")?);
        }
        [opt, file] if opt == "--shiraz-inspect" => {
            ensure!(unsafe { libc::geteuid() } != 0, "請使用一般桌面帳號");
            let apk = Path::new(file).canonicalize()?;
            inspect(&apk)?;
            ensure!(Path::new(engines::SHIRAZ).is_file(), "尚未安裝 Shiraz");
            return Err(engines::shiraz("inspect", &apk).exec()).context("Shiraz 分析失敗");
        }
        [opt] if opt == "--status" => {
            let info = status(true);
            println!("Android 視窗  {}", info["session"]);
            if let Some(display) = info.get("a4l_external_display") {
                println!("a4l 外部顯示  {display}");
            }
            println!("偏好執行器  {}", engines::preference());
            println!("選裝元件  {}", engines::inventory());
            println!("Android 桌面執行器  {}", runtime().unwrap_or("未安裝"));
            println!("apklayer  {}", apklayer().unwrap_or("未安裝"));
            return Ok(());
        }
        [opt, file] if opt == "--check" => (file, true, false),
        [opt, file] if opt == "--apklayer" => (file, false, true),
        [file] => (file, false, false),
        _ => bail!("{HELP}"),
    };
    let path = Path::new(file).canonicalize().context("無法讀取 APK")?;
    let details = inspect(&path)?;
    if check {
        println!(
            "DEX {}，主機架構 {}，各架構函式庫數 {}",
            details["dex_files"],
            host_abi(),
            details["libraries_by_abi"]
        );
        if details["elf_issue_examples"]
            .as_array()
            .is_some_and(|a| !a.is_empty())
        {
            println!("原生函式庫架構異常 {}", details["elf_issues_by_abi"]);
        }
        if !details["manifest"].is_null() {
            println!("套件資訊 {}", details["manifest"]);
        }
        println!("已辨識 Android APK，未執行");
        return Ok(());
    }
    ensure!(
        unsafe { libc::geteuid() } != 0,
        "請使用一般桌面帳號開啟 APK"
    );
    // apklayer 需要 Wayland，不可將它送往只提供 X11 的桌面工作程序。
    if layer {
        let bin = apklayer().context("未安裝 apklayer")?;
        ensure!(wayland(), "apklayer 需要 Wayland 工作階段");
        return Err(Command::new(bin).arg("run").arg(&path).exec()).context("apklayer 啟動失敗");
    }
    let engine = runtime().context("尚未安裝 Android 執行器，無法啟動 APK")?;
    check_engine_sdk(engine, &details)?;
    if engine != ADAPTER && !wayland() && env::var_os("DISPLAY").is_none_or(|v| v.is_empty()) {
        ensure!(
            private_wayland(engine) || !requires_wayland(engine) && Path::new(XVNC).is_file(),
            "缺少 Android 桌面顯示介面"
        );
        return super::open::android(&path);
    }
    if engine != ADAPTER && env::var_os("ANDROID_APP_DATA_DIR").is_none() {
        let home = env::var_os("HOME").context("缺少使用者家目錄")?;
        ensure!(Path::new(&home).is_absolute(), "家目錄必須是絕對路徑");
        std::fs::create_dir_all(Path::new(&home).join(".local/share"))
            .context("無法建立應用程式資料目錄")?;
    }
    let (file, staging) = engine_path(engine, &path)?;
    if staging.is_some() {
        let status = Process::start(Command::new(engine).arg(file))?.0.wait()?;
        ensure!(status.success(), "Android 執行器異常結束");
        return Ok(());
    }
    if requires_wayland(engine) && env::var_os("WAYLAND_SOCKET").is_none() {
        let registry = display_info::registry().context("無法查詢外部 Wayland 介面")?;
        ensure!(
            registry.supported(),
            "a4l 需要 wl_compositor、xdg_wm_base 及 DMA-BUF v2 以上，無法顯示此應用程式"
        );
    }
    Err(engines::launch(engine, &file, false).exec()).context("Android 執行器啟動失敗")
}

use std::{
    io::{BufRead, BufReader, Write},
    os::{fd::BorrowedFd, unix::net::UnixStream},
    process::{Child, Stdio},
    time::Duration,
};
const XVNC: &str = "/usr/bin/Xvnc";

struct Process(Child);
impl Process {
    fn start(cmd: &mut Command) -> Result<Self> {
        Self::with_input(cmd, Stdio::null())
    }
    fn with_input(cmd: &mut Command, input: Stdio) -> Result<Self> {
        let parent = std::process::id();
        cmd.stdin(input);
        unsafe {
            cmd.pre_exec(move || {
                if libc::prctl(libc::PR_SET_PDEATHSIG, libc::SIGTERM) != 0
                    || libc::getppid() as u32 != parent
                {
                    return Err(std::io::Error::last_os_error());
                }
                Ok(())
            });
        }
        Ok(Self(cmd.spawn()?))
    }
}
impl Drop for Process {
    fn drop(&mut self) {
        if self.0.try_wait().ok().flatten().is_none() {
            unsafe {
                libc::kill(self.0.id() as i32, libc::SIGTERM);
            }
            for _ in 0..20 {
                if self.0.try_wait().ok().flatten().is_some() {
                    return;
                }
                std::thread::sleep(Duration::from_millis(10));
            }
            let _ = self.0.kill();
            let _ = self.0.wait();
        }
    }
}

pub(super) fn worker(file: OsString) -> Result<()> {
    ensure!(
        unsafe { libc::geteuid() } != 0,
        "請使用一般桌面帳號開啟 APK"
    );
    let fd = unsafe { BorrowedFd::borrow_raw(libc::STDIN_FILENO) }.try_clone_to_owned()?;
    let control = UnixStream::from(fd);
    control.peer_addr()?;
    let path = Path::new(&file).canonicalize()?;
    let engine = runtime().context("尚未安裝 Android 執行器")?;
    check_engine_sdk(engine, &inspect(&path)?)?;
    let home = env::var_os("HOME").context("缺少使用者家目錄")?;
    ensure!(Path::new(&home).is_absolute(), "無效的家目錄");
    std::fs::create_dir_all(Path::new(&home).join(".local/share"))?;
    let dir = tempfile::Builder::new()
        .prefix("atl-")
        .permissions(std::fs::Permissions::from_mode(0o700))
        .tempdir_in("/tmp")?;
    if private_wayland(engine) {
        return wayland_worker(control, engine, &path, dir.path());
    }
    ensure!(!requires_wayland(engine), "a4l 需要私有 Wayland 顯示介面");
    let auth = dir.path().join("auth");
    let socket = dir.path().join("display");
    // displayfd 由伺服器選擇空閒編號，私有授權檔使用通配的本機顯示編號。
    let mut record = File::create_new(&auth)?;
    record.write_all(b"\xff\xff\0\0\0\0\0\x12MIT-MAGIC-COOKIE-1\0\x10")?;
    record.write_all(&rand::random::<[u8; 16]>())?;
    drop(record);
    let mut server = Process::start(
        Command::new(XVNC)
            .args([
                "-displayfd",
                "1",
                "-geometry",
                "960x540",
                "-depth",
                "24",
                "-nolisten",
                "tcp",
                "-auth",
            ])
            .arg(&auth)
            .args(["-rfbport", "-1", "-rfbunixpath"])
            .arg(&socket)
            .args([
                "-rfbunixmode",
                "0600",
                "-SecurityTypes",
                "None",
                "-AcceptCutText=0",
                "-SendCutText=0",
                "-noreset",
            ])
            .stdout(Stdio::piped()),
    )?;
    let mut display = String::new();
    BufReader::new(server.0.stdout.take().unwrap()).read_line(&mut display)?;
    let number = display
        .trim()
        .parse::<u16>()
        .context("無法啟動 Android 顯示介面")?;
    let rfb = UnixStream::connect(socket)?;
    rfb.set_read_timeout(Some(Duration::from_secs(5)))?;
    let (file, _staging) = engine_path(engine, &path)?;
    let mut app = Process::start(
        engines::launch(engine, &file, false)
            .env("DISPLAY", format!(":{number}"))
            .env("XAUTHORITY", auth)
            .env("GDK_BACKEND", "x11")
            .env_remove("WAYLAND_DISPLAY")
            .env("XDG_RUNTIME_DIR", dir.path())
            .stderr(Stdio::piped())
            .stdout(Stdio::null()),
    )?;
    let rx = diagnostics(&mut app.0)?;
    super::vnc_viewer::local_display(control, rfb, &mut app.0, &rx)
}

pub(super) struct Diagnostics {
    fatal: std::sync::mpsc::Receiver<u32>,
    system_exit: std::sync::Arc<std::sync::atomic::AtomicBool>,
}

impl Diagnostics {
    // 兩個顯示後端共用封包。單靠日誌不能認定程序已結束。
    pub(super) fn poll(&self, app: &mut Child) -> std::io::Result<Option<[u32; 5]>> {
        if let Ok(code) = self.fatal.try_recv() {
            return Ok(Some([7, code, 0, 0, 0]));
        }
        let Some(status) = app.try_wait()? else { return Ok(None) };
        // 等待 stderr 排空，避免錯過程序結束前的最後一筆訊息。
        let code = self.fatal.recv_timeout(Duration::from_millis(50)).ok();
        if let Some(reason) = code {
            return Ok(Some([7, reason, 0, 0, 0]));
        }
        if status.code().is_some() && self.system_exit.load(std::sync::atomic::Ordering::Acquire) {
            return Ok(Some([8, 1, 0, 0, 0]));
        }
        Ok(Some(if status.success() { [8, 0, 0, 0, 0] } else { [7, 1, 0, 0, 0] }))
    }
}

fn diagnostics(app: &mut Child) -> Result<Diagnostics> {
    let system_exit = std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false));
    let observed = system_exit.clone();
    let mut stderr = app.stderr.take().context("無法取得 Android 執行狀態")?;
    let (tx, rx) = std::sync::mpsc::sync_channel(1);
    // ART 在終止前可能長時間傾印執行緒。只辨認終止訊息，不儲存應用程式輸出。
    std::thread::Builder::new()
        .name("android-diagnostics".into())
        .spawn(move || {
            let mut block = [0u8; 8192];
            let mut carry = 0;
            let mut linkage = false;
            while let Ok(n) = stderr.read(&mut block[carry..]) {
                if n == 0 {
                    break;
                }
                let end = carry + n;
                let text = String::from_utf8_lossy(&block[..end]);
                if text.contains("System.exit called, status: ") {
                    observed.store(true, std::sync::atomic::Ordering::Release);
                }
                linkage |= [
                    "NoSuchMethodError:",
                    "NoSuchFieldError:",
                    "NoClassDefFoundError:",
                    "UnsatisfiedLinkError:",
                ]
                .iter()
                .any(|marker| text.contains(marker));
                if text.contains("Runtime aborting...")
                    || text.contains("Fatal signal ") && text.contains("(SIGABRT)")
                {
                    let _ = tx.send(if linkage { 2 } else { 1 });
                    break;
                }
                carry = end.min(96);
                block.copy_within(end - carry..end, 0);
            }
        })?;
    Ok(Diagnostics { fatal: rx, system_exit })
}

// 先綁定私有 socket 再啟動應用，避免冷啟動時第一個連線早於顯示程序。
fn wayland_worker(mut control: UnixStream, engine: &str, path: &Path, dir: &Path) -> Result<()> {
    use std::os::unix::{io::OwnedFd, net::UnixListener};
    let (file, _staging) = engine_path(engine, path)?;
    let name = "wayland-0";
    let socket = UnixListener::bind(dir.join(name))?;
    let mut display = Process::with_input(
        Command::new(DISPLAY_BRIDGE).stdout(Stdio::from(OwnedFd::from(socket))),
        Stdio::from(OwnedFd::from(control.try_clone()?)),
    )?;
    let mut launch = engines::launch(engine, &file, true);
    if engine == engines::SHIRAZ_RUN {
        launch.env("TMPDIR", dir);
    }
    let mut app = Process::start(
        launch
            .env_remove("DISPLAY")
            .env_remove("WAYLAND_SOCKET")
            .env("WAYLAND_DISPLAY", name)
            .env("XDG_RUNTIME_DIR", dir)
            .env("GDK_BACKEND", "wayland")
            .env("GSK_RENDERER", "cairo")
            .env("ATL_DISABLE_WINDOW_DECORATIONS", "1")
            .env("ATL_FORCE_FULLSCREEN", "1")
            .stderr(Stdio::piped())
            .stdout(Stdio::null()),
    )?;
    let errors = diagnostics(&mut app.0)?;
    let packet = loop {
        if let Some(packet) = errors.poll(&mut app.0)? {
            break packet;
        }
        if display.0.try_wait()?.is_some() {
            return Ok(());
        }
        std::thread::sleep(Duration::from_millis(60));
    };
    drop(display);
    control.set_write_timeout(Some(Duration::from_millis(100)))?;
    for value in packet {
        control.write_all(&value.to_le_bytes())?;
    }
    Ok(())
}
