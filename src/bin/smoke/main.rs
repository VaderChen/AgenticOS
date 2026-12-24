mod qmp;
use agenticos::{
    device::voice::Microphone,
    machine::{Arch, Guest},
    models::auth::Api,
    models::responses::{Model, Responses, Round},
    session::Session,
    store::{Desktop, Store},
    wire::{Frame, Wire, read_frame, write_frame},
};
use anyhow::{Context, Result, bail, ensure};
use qmp::{Qmp, pause};
use serde_json::{Value, json};
use std::{
    env,
    fs::{self, File},
    io::BufReader,
    path::{Path, PathBuf},
    sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
        mpsc::{self, Receiver},
    },
    thread::{self, JoinHandle},
    time::{Duration, Instant},
};
use tempfile::tempdir;
use url::Url;

struct SampleMic;
impl Microphone for SampleMic {
    fn start(&mut self, _: &str) -> Result<()> {
        Ok(())
    }
    fn stop(&mut self) -> Result<String> {
        Ok("voice".into())
    }
}
struct Fixture(Arch);
impl Model for Fixture {
    fn round(
        &mut self,
        history: &[Value],
        tools: &[Value],
        language: &str,
        delta: &mut dyn FnMut(&str) -> Result<()>,
    ) -> Result<Round> {
        ensure!(
            tools.iter().any(|ns| ns["name"] == "system"),
            "缺少核心工具庫"
        );
        if language == "en"
            && history
                .iter()
                .any(|v| v["role"] == "user" && v["content"] == "voice")
        {
            if history
                .last()
                .is_some_and(|v| v["type"] == "function_call_output")
            {
                delta("Voice answer.")?;
                return Ok(Round {
                    text: "Voice answer.".into(),
                    items: vec![],
                });
            }
            return Ok(Round {
                text: String::new(),
                items: vec![
                    json!({"type":"function_call","namespace":"desktop","name":"local_time","arguments":"{}","call_id":"temporary-clock"}),
                ],
            });
        }
        if history
            .last()
            .is_some_and(|v| v["type"] == "function_call_output")
        {
            let v = history.last().unwrap()["output"]
                .as_str()
                .context("缺少工具結果")?;
            ensure!(
                v.contains("online_cpus") && v.contains(self.0.name()),
                "CPU 架構資訊不符"
            );
            delta("Package ready.")?;
            return Ok(Round {
                text: "Package ready.".into(),
                items: vec![],
            });
        }
        let mut manifest: Value =
            serde_json::from_str(include_str!("../../../apps/counter.aosapp"))?;
        manifest["id"] = json!("agent.check");
        manifest["name"] = json!({"en":"Event tally","zh-TW":"活動計數"});
        let call = |ns: &str, name: &str, args: Value, id: &str| json!({"type":"function_call","namespace":ns,"name":name,"arguments":args.to_string(),"call_id":id});
        Ok(Round {
            text: String::new(),
            items: vec![
                call(
                    "desktop",
                    "design_app",
                    json!({"manifest":manifest.to_string()}),
                    "c1",
                ),
                call("desktop", "system_info", json!({}), "c2"),
                call(
                    "system",
                    "write",
                    json!({"path":"/logs/agent","content":"跨架構保存"}),
                    "c3",
                ),
                call("system", "cpuinfo", json!({}), "c4"),
            ],
        })
    }
}
struct Probe {
    q: Qmp,
    transport: std::os::unix::net::UnixStream,
    events: Receiver<Frame>,
    dir: PathBuf,
    shots: PathBuf,
    guest: Guest,
    worker: Option<JoinHandle<Result<()>>>,
    stop: Arc<AtomicBool>,
}
impl Drop for Probe {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Release);
        let _ = self.guest.child.kill();
        let _ = self.guest.child.wait();
        if let Some(w) = self.worker.take() {
            let _ = w.join();
        }
    }
}
impl Probe {
    fn boot(root: &Path, arch: Arch, dir: &Path, live: bool) -> Result<Self> {
        let mut store = Store::open(dir)?;
        store.seed(root)?;
        let api = Api::new()?;
        let stop = api.stop.clone();
        let provider: (String, Box<dyn Model>) = if live {
            let base = Url::parse(
                &env::var("AGENTICOS_TEST_BASE").context("請指定金鑰所屬的 HTTPS API 端點")?,
            )?;
            ensure!(
                base.scheme() == "https"
                    && base.has_host()
                    && base.username().is_empty()
                    && base.password().is_none()
                    && base.query().is_none()
                    && base.fragment().is_none(),
                "測試 API 端點不符"
            );
            let key =
                env::var(env::var("AGENTICOS_TEST_KEY_ENV").context("請指定金鑰的環境變數名稱")?)
                    .context("本機測試金鑰尚未設定")?;
            let model = env::var("AGENTICOS_TEST_MODEL")?;
            ensure!(!key.is_empty() && !model.is_empty(), "未設定測試金鑰或模型");
            (
                "API".into(),
                Box::new(Responses::new(
                    api.client.clone(),
                    base.as_str(),
                    key,
                    model,
                )),
            )
        } else {
            ("Smoke".into(), Box::new(Fixture(arch)))
        };
        // UEFI 桌面以帳號事件開放對話。在測試行程中標示已注入的模型。
        store.identity.subject = "Smoke".into();
        store.identity.tokens.access_token = "smoke-provider".into();
        let (mut guest, socket) = Guest::start(root, arch, dir, true)?;
        let q = Qmp::attach(&mut guest.child)?;
        let transport = socket.try_clone()?;
        let mut session = Session::new(store, api, Wire::new(socket)?, Box::new(SampleMic));
        let (tx, events) = mpsc::channel();
        session.observer = Some(tx);
        session.provider = Some(provider);
        let worker = Some(thread::spawn(move || session.serve()));
        let shots = root.join("build/smoke").join(arch.name());
        fs::create_dir_all(&shots)?;
        let mut p = Self {
            guest,
            q,
            transport,
            events,
            dir: dir.into(),
            shots,
            worker,
            stop,
        };
        p.wait(b'M', arch.name())?;
        p.wait(b't', "cpuinfo")?;
        p.shot("boot")?;
        p.wait(b'^', "desktop-ready")?;
        Ok(p)
    }
    fn wait_until(&self, k: u8, contains: &str, timeout: Duration) -> Result<Frame> {
        let until = Instant::now() + timeout;
        loop {
            let f = self
                .events
                .recv_timeout(until.saturating_duration_since(Instant::now()))
                .with_context(|| format!("等待客體訊框 {} 逾時", char::from(k)))?;
            ensure!(f.0 != b'!', "主機服務回報 {}", f.1);
            if f.0 == k {
                ensure!(
                    f.1.contains(contains),
                    "客體訊框 {} 回傳 {:?}，預期包含 {:?}",
                    char::from(k),
                    f.1,
                    contains
                );
                return Ok(f);
            }
        }
    }
    fn wait(&self, k: u8, contains: &str) -> Result<Frame> {
        self.wait_until(k, contains, Duration::from_secs(30))
    }
    fn desktop(&self) -> Result<Desktop> {
        Ok(serde_json::from_reader(File::open(
            self.dir.join("desktop.json"),
        )?)?)
    }
    fn console(&mut self, input: &str, expect: &str) -> Result<()> {
        self.q.line(input)?;
        self.wait(b'c', expect)
            .with_context(|| format!("主控台指令 {input}"))?;
        Ok(())
    }
    fn shot(&mut self, name: &str) -> Result<()> {
        pause(350);
        self.q.screenshot(&self.shots.join(name))
    }
    fn key_event(&mut self, key: &str, k: u8, text: &str) -> Result<()> {
        self.q.key(key)?;
        self.wait(k, text)?;
        if matches!(k, b'F' | b'I' | b'L' | b'W' | b'Z' | b'?' | b'V') {
            // 客體依序處理串列資料。讀回 uptime 後，才送出依賴錄音狀態或選單的下一個按鍵。
            write_frame(&mut self.transport, b'R', "smoke-ui\tuptime\t\t")?;
            self.wait(b'r', "smoke-ui\tok\t")?;
        } else {
            pause(450);
        }
        Ok(())
    }
    fn offline(&mut self, arch: Arch) -> Result<()> {
        ensure!(!self.desktop()?.advanced_home, "初次啟動應顯示簡易主畫面");
        self.shot("simple")?;
        self.key_event("f3", b'?', "en")?;
        self.q.key("f3")?;
        self.wait(b'p', "idle")?;
        ensure!(
            self.desktop()?.active()?.messages.is_empty()
                && self.desktop()?.observations.is_empty(),
            "臨時對話或工具呼叫被保存到桌面模式的對話紀錄"
        );
        self.shot("temporary")?;
        self.enter_advanced()?;
        self.shot("en")?;
        self.q.key("f9")?;
        for (input, want) in [
            ("help", "cpuinfo"),
            ("uname", arch.name()),
            ("cpuinfo", "online_cpus=1"),
            ("uptime", "uptime_ms="),
            ("ps", "transport"),
            ("free", "page_bytes=4096"),
            ("memtest", "released_pages=2"),
            ("lsblk", "mount=/"),
            ("df", "free_entries=64"),
            ("mkdir /logs", "OK"),
            ("write /logs/test hello guest", "OK"),
            ("cat /logs/test", "hello guest"),
            ("file_search /logs hello guest", "/logs/test\t1\t1"),
            ("stat /logs/test", "bytes=11"),
            ("ls /logs", "test"),
            ("rm /logs", "directory_not_empty"),
            ("rm /logs/test", "OK"),
            ("cat /logs/test", "not_file"),
            ("lsblk", "nvme0n1"),
        ] {
            self.console(input, want)?;
        }
        self.shot("console")?;
        self.q.key("f9")?;
        self.q.language_button()?;
        self.wait(b'G', "zh-TW")?;
        ensure!(self.desktop()?.language == "zh-TW", "語言設定未保存");
        self.shot("zh-TW")?;
        for key in ["f2", "a", "spc", "f2", "h", "i", "ret"] {
            self.q.key(key)?;
        }
        self.wait(b'p', "idle")?;
        let d = self.desktop()?;
        let msgs = &d.active()?.messages;
        ensure!(
            msgs.len() == 2 && msgs[0].content == "日hi" && d.observations.len() == 4,
            "中文輸入或工具回合未保存"
        );
        self.key_event("f8", b'F', "")?;
        // 初始分類為已安裝，切換到全部後才能選到剛建立的套件。
        self.key_event("left", b'F', "\t0\t0\t")?;
        self.key_event("ret", b'I', "agent.check")?;
        self.key_event("ret", b'L', "agent.check")?;
        self.key_event("ret", b'W', "up")?;
        ensure!(
            self.desktop()?.apps["agent.check"].values["count"].number == 1,
            "App 計數不符"
        );
        self.shot("app")?;
        self.key_event("esc", b'F', "")?;
        self.shot("apps")?;
        self.key_event("delete", b'Z', "agent.check")?;
        ensure!(!self.desktop()?.apps["agent.check"].installed, "仍為已安裝");
        self.key_event("ret", b'I', "agent.check")?;
        let d = self.desktop()?;
        let p = &d.apps["agent.check"];
        ensure!(
            p.installed && p.values["count"].number == 1,
            "重裝後資料不符"
        );
        self.q.key("f8")?;
        self.key_event("f3", b'V', "zh-TW")?;
        self.q.key("f3")?;
        self.wait(b'p', "idle")?;
        self.q.key("ret")?;
        self.wait(b'p', "idle")?;
        let d = self.desktop()?;
        let msgs = &d.active()?.messages;
        ensure!(
            msgs.len() == 4 && msgs[2].content == "voice",
            "語音草稿不符"
        );
        self.key_event("f6", b'J', "en")?;
        ensure!(self.desktop()?.voice == "en", "手動選取的辨識語言未保存");
        let original = self.desktop()?.current;
        self.q.click_at(192, 170)?;
        self.shot("delete-dialog")?;
        self.q.key("ret")?;
        ensure!(self.desktop()?.current == original, "預設確認鍵應取消刪除");
        self.q.click_at(192, 170)?;
        self.q.key("right")?;
        self.key_event("ret", b'z', &original)?;
        let fresh = self.desktop()?;
        ensure!(
            fresh.current != original
                && fresh.threads.len() == 1
                && fresh.active()?.messages.is_empty(),
            "刪除後未開啟新的空白對話"
        );
        Ok(())
    }
    fn enter_advanced(&mut self) -> Result<()> {
        self.q.key("f10")?;
        // 選單開啟時焦點在目前的外觀，第一個外觀的上一列為助理模式。
        self.q.key("up")?;
        self.key_event("ret", b'@', "advanced")?;
        ensure!(self.desktop()?.advanced_home, "未記住桌面模式");
        Ok(())
    }
    fn live(&mut self, mode: &str, arch: Arch) -> Result<()> {
        self.enter_advanced()?;
        let prompt = match mode {
            "--live-app" => {
                "use your tools to design and install demo.tally with a number field score and one action that adds one"
            }
            "--live-system" => {
                "call cpuinfo free and lsblk then use write to save osverified to /proof and cat to read it back"
            }
            _ => "reply with only agenticosok",
        };
        self.q.line(prompt)?;
        self.wait_until(b'p', "idle", Duration::from_secs(240))?;
        let d = self.desktop()?;
        ensure!(d.active()?.messages.len() == 2, "串流回合未保存");
        match mode {
            "--live-app" => {
                let id = "demo.tally";
                let p = d.apps.get(id).context("找不到設計的 App")?;
                ensure!(
                    p.installed
                        && ["design_app", "install_app"]
                            .iter()
                            .all(|&n| d.observations.iter().any(|o| o.name == n)),
                    "未完成 App 設計與安裝"
                );
                self.shot("live-design")?;
                self.key_event("f8", b'F', "")?;
                self.key_event("ret", b'L', id)?;
                self.key_event("ret", b'W', "")?;
                ensure!(
                    self.desktop()?.apps[id]
                        .values
                        .get("score")
                        .is_some_and(|v| v.number == 1),
                    "計數未更新"
                );
                self.shot("live-app")?;
                println!(
                    "{} 真實模型已建立並安裝計數 App，桌面 score = 1。",
                    arch.name()
                );
            }
            "--live-system" => {
                for (name, want) in [
                    ("cpuinfo", arch.name()),
                    ("free", "page_bytes=4096"),
                    ("lsblk", "nvme0n1"),
                    ("write", "\"command\":\"write\""),
                    ("cat", "osverified"),
                ] {
                    ensure!(
                        d.observations.iter().any(|o| o.name == name
                            && o.arguments.starts_with("system ")
                            && o.result.contains(want)),
                        "缺少成功的核心工具 {name}"
                    );
                }
                self.q.key("f9")?;
                self.console("cat /proof", "osverified")?;
                self.shot("live-system")?;
                println!(
                    "{} 真實模型完成五項核心工具呼叫，主控台讀回 osverified。",
                    arch.name()
                );
            }
            _ => {
                ensure!(
                    d.active()?.messages[1]
                        .content
                        .trim()
                        .eq_ignore_ascii_case("agenticosok"),
                    "回覆驗證失敗"
                );
                self.shot("live")?;
                println!("{} 真實模型串流回覆通過。", arch.name());
            }
        }
        Ok(())
    }
}
fn reboot(root: &Path, arch: Arch, dir: &Path) -> Result<()> {
    let (mut guest, mut conn) = Guest::start(root, arch, dir, true)?;
    let _q = Qmp::attach(&mut guest.child)?;
    conn.set_read_timeout(Some(Duration::from_secs(40)))?;
    let mut reader = BufReader::new(conn.try_clone()?);
    loop {
        if read_frame(&mut reader)?.0 == b't' {
            break;
        }
    }
    write_frame(&mut conn, b'R', "1\tcat\t/logs/agent\t")?;
    loop {
        let f = read_frame(&mut reader)?;
        if f.0 == b'r' {
            ensure!(f.1 == "1\tok\t跨架構保存", "冷開機讀回不符");
            break;
        }
    }
    Ok(())
}
fn main() -> Result<()> {
    let root = env::current_dir()?;
    let mut args = env::args().skip(1).peekable();
    let mode = if args.peek().is_some_and(|s| s.starts_with("--")) {
        args.next().unwrap()
    } else {
        String::new()
    };
    if mode == "--help" {
        println!("smoke [X64|ARM64] 或 smoke --live|--live-app|--live-system X64|ARM64");
        return Ok(());
    }
    ensure!(
        matches!(
            mode.as_str(),
            "" | "--live" | "--live-app" | "--live-system"
        ),
        "未知測試模式"
    );
    let mut arches = args.map(|s| s.parse()).collect::<Result<Vec<Arch>>>()?;
    if !mode.is_empty() && arches.len() != 1 {
        bail!("真實測試需指定一種架構")
    }
    if arches.is_empty() {
        arches.extend(Arch::BOTH);
    }
    for arch in arches {
        let dir = tempdir()?;
        let mut p = Probe::boot(&root, arch, dir.path(), !mode.is_empty())?;
        let result = if mode.is_empty() {
            p.offline(arch)
        } else {
            p.live(&mode, arch)
        };
        if result.is_err() {
            let _ = p.shot("failure");
        }
        result?;
        drop(p);
        if mode.is_empty() {
            reboot(&root, arch.other(), dir.path())?;
            println!(
                "{} 通過桌面、Apps、語音草稿及核心工具測試，{} 冷開機讀回同卷的繁中檔案。",
                arch.name(),
                arch.other().name()
            );
        }
    }
    Ok(())
}
