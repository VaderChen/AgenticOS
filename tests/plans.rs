use agenticos::{
    models::auth::Api,
    plans::{Checkpoint, Plan, Product, State, apply},
    models::responses::{Model, Responses, Round},
    session::Session,
    store::Store,
    device::voice::Voice,
    wire::{Frame, Wire, read_frame, write_frame},
};
use anyhow::{Context, Result, ensure};
use serde_json::{Value, json};
use std::{
    io::{BufRead, BufReader, Read, Write},
    net::{Shutdown, TcpListener, TcpStream},
    os::unix::net::UnixStream,
    path::Path,
    sync::mpsc,
    thread,
    time::{Duration, Instant},
};

#[derive(Clone)]
struct Example;
impl Model for Example {
    fn background(&self) -> Option<Box<dyn Model>> {
        Some(Box::new(self.clone()))
    }
    fn round(
        &mut self,
        h: &[Value],
        tools: &[Value],
        _: &str,
        _: &mut dyn FnMut(&str) -> Result<()>,
    ) -> Result<Round> {
        let context: Value = serde_json::from_str(h[1]["content"].as_str().unwrap())?;
        if context["goal"] == "跨回合預算接續" {
            let step = &context["steps"][0];
            let text = match context["round"].as_u64() {
                Some(1) => json!({"steps":["保存主機讀值並整理結論"]}),
                Some(2) => {
                    assert_eq!(context["round_limit"], 3);
                    return Ok(Round {
                        text: String::new(),
                        items: vec![json!({"type":"function_call","namespace":"cli",
                            "name":"current_identity","call_id":"budget-reading","arguments":"{}"})],
                    });
                }
                Some(3) => {
                    assert_eq!(context["round_limit"], 3);
                    assert_eq!(step["readings"][0]["command"], "cli.current_identity");
                    json!({"checkpoint":{"progress":"已保存主機讀值","next":"整理結論"}})
                }
                Some(4) => {
                    assert_eq!(context["round_limit"], 4);
                    assert_eq!(step["checkpoint"]["progress"], "已保存主機讀值");
                    assert_eq!(step["readings"].as_array().unwrap().len(), 1);
                    json!({"result":format!("沿用讀值 {}",step["readings"][0]["output"])})
                }
                _ => unreachable!("回合用量失去同步"),
            };
            return Ok(Round { text: text.to_string(), items: vec![] });
        }
        if context["goal"] == "恢復最後一回合" {
            let steps = &context["steps"];
            assert_eq!(context["step"], 2);
            assert_eq!(steps[0]["result"], "已核對設備清單");
            assert_eq!(steps[1]["checkpoint"]["progress"], "已整理初稿");
            assert_eq!(steps[1]["checkpoint"]["next"], "整合實測讀值");
            assert_eq!(steps[1]["readings"][0]["output"], "已保存的實測讀值");
            return Ok(Round {
                text: json!({"result":"已整合實測讀值"}).to_string(),
                items: vec![],
            });
        }
        if context["goal"] == "分段整理驗收報告" {
            let steps = context["steps"].as_array().unwrap();
            let text = if steps.is_empty() {
                json!({"steps":["完成驗收報告"]})
            } else {
                assert_eq!(context["step"], 1);
                assert!(steps[0]["result"].is_null());
                match steps[0]["checkpoint"]["progress"].as_str() {
                    None => json!({"checkpoint":{
                        "progress":"已核對兩項設備清單。", "next":"整理驗收條件。"
                    }}),
                    Some("已核對兩項設備清單。") => json!({
                        "checkpoint":{
                            "progress":"設備清單及驗收條件已整理。", "next":"等候使用者提供報告標題。"
                        },
                        "wait":"需要報告標題。"
                    }),
                    Some("設備清單及驗收條件已整理。") => {
                        assert_eq!(context["wait_reason"], "需要報告標題。");
                        assert_eq!(context["user_clarification"], "硬體驗收");
                        assert_eq!(steps[0]["checkpoint"]["next"], "等候使用者提供報告標題。");
                        json!({"result":"硬體驗收\n設備清單及驗收條件已整理。"})
                    }
                    _ => unreachable!("未知的步驟檢查點"),
                }
            };
            return Ok(Round {
                text: text.to_string(),
                items: vec![],
            });
        }
        if context["goal"] == "驗證背景主機診斷" || context["goal"] == "拒絕錯誤診斷"
        {
            let steps = context["steps"].as_array().unwrap();
            if steps.is_empty() {
                assert!(tools.is_empty(), "草擬階段不能執行工具");
                return Ok(Round {
                    text: json!({"steps":["讀取主機身分","讀取主機診斷"]}).to_string(),
                    items: vec![],
                });
            }
            let index = context["step"].as_u64().unwrap() as usize - 1;
            if let Some(reading) = steps[index]["readings"].as_array().unwrap().first() {
                if index == 1 {
                    assert_eq!(steps[0]["readings"][0]["command"], "cli.current_identity");
                }
                return Ok(Round {
                    text: json!({"result":reading["output"]}).to_string(),
                    items: vec![],
                });
            }
            assert_eq!(tools[0]["name"], "cli");
            let offered = tools[0]["tools"].as_array().unwrap();
            assert!(
                !offered
                    .iter()
                    .any(|tool| matches!(tool["name"].as_str(), Some("curl" | "du")))
            );
            let (name, arguments) = if context["goal"] == "拒絕錯誤診斷" {
                if let Some(issue) = context.get("host_diagnostic_issue") {
                    assert_eq!(issue["batch_dispatched"], false);
                    assert_eq!(issue["rejected_call"]["issues"]["unexpected_count"], 1);
                }
                ("current_identity", json!({"unexpected":"root"}))
            } else if index == 0 {
                ("current_identity", json!({}))
            } else if cfg!(target_os = "linux") {
                (
                    "process_identity",
                    json!({"pid":std::process::id().to_string()}),
                )
            } else {
                ("system_load", json!({}))
            };
            let schema = offered.iter().find(|tool| tool["name"] == name).unwrap();
            assert_eq!(schema["strict"], true);
            return Ok(Round {
                text: String::new(),
                items: vec![
                    json!({"type":"function_call", "namespace":"cli", "name":name,
                    "call_id":format!("inspection-{index}"), "arguments":arguments.to_string()}),
                ],
            });
        }
        let text = if context["goal"] == "讀回系統感測器" {
            if context["steps"].as_array().unwrap().is_empty() {
                json!({"steps":["讀取可用硬體指標"]})
            } else if context["steps"][0]["readings"]
                .as_array()
                .unwrap()
                .is_empty()
            {
                json!({"inspect":{"command":"metrics","path":""}})
            } else {
                json!({"result":context["steps"][0]["readings"][0]["output"]})
            }
        } else if context["steps"].as_array().unwrap().is_empty() {
            json!({"steps":["讀取架構","編寫驗收摘要"]})
        } else {
            thread::sleep(Duration::from_millis(300));
            json!({"result":format!("實測架構 {}",context["device"]["kernel"]["arch"])})
        };
        Ok(Round {
            text: text.to_string(),
            items: vec![],
        })
    }
}
fn start(path: &Path, live: bool) -> Result<(UnixStream, thread::JoinHandle<Result<()>>)> {
    start_with_provider(path, live, |_| Box::new(Example))
}

fn start_with_provider(
    path: &Path,
    live: bool,
    provider: impl FnOnce(&Api) -> Box<dyn Model>,
) -> Result<(UnixStream, thread::JoinHandle<Result<()>>)> {
    let store = Store::open(path)?;
    let api = Api::new()?;
    let stop = api.stop.clone();
    let model = (!live).then(|| provider(&api));
    let (host, mut ui) = UnixStream::pair()?;
    ui.set_read_timeout(Some(Duration::from_secs(if live { 180 } else { 4 })))?;
    let mut session = Session::new(
        store,
        api,
        Wire::new(host)?,
        Box::new(Voice::new(path, stop)),
    );
    if live {
        session.load_linux_provider()?;
        ensure!(session.provider.is_some(), "裝置憑證尚未就緒");
    } else if let Some(model) = model {
        session.provider = Some(("fixture".into(), model));
    }
    let service = thread::spawn(move || session.serve());
    write_frame(
        &mut ui,
        b'M',
        &json!({"arch":agenticos::machine::Arch::native().name()}).to_string(),
    )?;
    Ok((ui, service))
}
fn wait(ui: &mut UnixStream, kind: u8, has: &str) -> Result<String> {
    loop {
        let Frame(k, s) = read_frame(ui)?;
        if k == kind && s.contains(has) {
            return Ok(s);
        }
        ensure!(k != b'S' || !s.ends_with("_error"), "服務錯誤 {s}");
    }
}
fn stop(ui: UnixStream, s: thread::JoinHandle<Result<()>>) -> Result<()> {
    if let Err(e) = ui.shutdown(Shutdown::Both)
        && e.kind() != std::io::ErrorKind::NotConnected
    {
        return Err(e.into());
    }
    drop(ui);
    s.join().unwrap()
}

fn agenticos_cli() -> std::process::Command {
    let binary = std::env::var_os("AOS_TEST_AGENTICOS")
        .unwrap_or_else(|| env!("CARGO_BIN_EXE_agenticos").into());
    std::process::Command::new(binary)
}

#[cfg(target_os = "linux")]
#[test]
fn plan_control_cli_uses_desktop_and_confirms_committed_status() -> Result<()> {
    use std::{
        io::Write,
        os::fd::OwnedFd,
        process::{Child, Command, Output, Stdio},
        sync::{
            Arc,
            atomic::{AtomicBool, AtomicUsize, Ordering},
        },
    };

    struct DesktopProcess(Child);
    impl Drop for DesktopProcess {
        fn drop(&mut self) {
            let _ = self.0.kill();
            let _ = self.0.wait();
        }
    }
    #[derive(Clone, Default)]
    struct HeldModel {
        stop: Option<Arc<AtomicBool>>,
        interrupted: Arc<AtomicUsize>,
    }
    impl Model for HeldModel {
        fn background(&self) -> Option<Box<dyn Model>> {
            Some(Box::new(self.clone()))
        }
        fn set_cancel(&mut self, stop: Arc<AtomicBool>) {
            self.stop = Some(stop);
        }
        fn round(
            &mut self,
            messages: &[Value],
            _: &[Value],
            _: &str,
            _: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            if let Some(context) = messages.get(1).and_then(|message| message["content"].as_str())
                .and_then(|text| serde_json::from_str::<Value>(text).ok())
                && context["goal"].as_str().is_some_and(|goal| goal.starts_with("從終端機草擬"))
                && context["steps"].as_array().is_some_and(Vec::is_empty)
            {
                return Ok(Round {
                    text: json!({"steps":["等使用者核對再執行"]}).to_string(),
                    items: vec![],
                });
            }
            let stop = self.stop.as_ref().context("背景模型缺少停止訊號")?;
            let end = Instant::now() + Duration::from_secs(8);
            while !stop.load(Ordering::Acquire) && Instant::now() < end {
                thread::sleep(Duration::from_millis(10));
            }
            if stop.load(Ordering::Acquire) {
                self.interrupted.fetch_add(1, Ordering::Release);
            }
            anyhow::bail!("測試模型已退出")
        }
    }

    let Some(desktop) = std::env::var_os("AOS_PLAN_CONTROL_DESKTOP") else { return Ok(()) };
    let dir = tempfile::tempdir()?;
    let (ready, locked, delayed, shown) = (
        dir.path().join("ready"),
        dir.path().join("locked"),
        dir.path().join("delayed"),
        dir.path().join("shown"),
    );
    let mut store = Store::open(dir.path())?;
    let thread = store.desktop.current.clone();
    let mut plan = Plan::new("由命令列控制背景計畫", "", "zh-TW", false)?;
    let id = plan.id.clone();
    plan.state = State::Ready;
    let evidence = agenticos::plans::Reading {
        command: "cli.current_identity".into(),
        path: String::new(),
        arguments: Default::default(),
        output: "已保存的使用者身分".into(),
    };
    plan.steps.push(agenticos::plans::Step {
        title: "繼續驗證已保存的讀值".into(),
        readings: vec![evidence.clone()],
        result: None,
        checkpoint: Some(Checkpoint::new("已確認身分", "整理測試結果")?),
        verification: None,
    });
    let mut exhausted = Plan::new("回合用盡的計畫", "", "zh-TW", false)?;
    exhausted.state = State::Paused;
    exhausted.rounds = exhausted.round_limit();
    let exhausted_id = exhausted.id.clone();
    let mut waiting = serde_json::to_value(Plan::new("等待回答的計畫", "", "zh-TW", false)?)?;
    let question = uuid::Uuid::new_v4().to_string();
    let text_question = uuid::Uuid::new_v4().to_string();
    waiting["state"] = json!("paused");
    waiting["steps"] = serde_json::to_value(&plan.steps)?;
    waiting["questions"] = json!([{
        "id":question, "step":1, "prompt":"要保留哪個版本？",
        "options":["目前版本","上一版"]
    }]);
    let mut text_waiting = waiting.clone();
    text_waiting["id"] = json!(uuid::Uuid::new_v4().to_string());
    text_waiting["questions"][0]["id"] = json!(text_question);
    let mut text_waiting: Plan = serde_json::from_value(text_waiting)?;
    text_waiting.rounds = text_waiting.round_limit();
    let text_id = text_waiting.id.clone();
    let waiting: Plan = serde_json::from_value(waiting)?;
    let waiting_id = waiting.id.clone();
    store.update(|desktop| {
        desktop.plans.extend([plan, exhausted, waiting, text_waiting]);
        Ok(())
    })?;

    let (host, screen) = UnixStream::pair()?;
    let mut desk = DesktopProcess(
        Command::new(desktop)
            .args([&ready, &locked, &delayed, &shown])
            .stdin(Stdio::from(OwnedFd::from(screen.try_clone()?)))
            .stdout(Stdio::from(OwnedFd::from(screen)))
            .spawn()?,
    );
    let api = Api::new()?;
    let stop = api.stop.clone();
    let mut session = Session::new(
        store, api, Wire::new(host)?, Box::new(Voice::new(dir.path(), stop)),
    );
    let model = HeldModel::default();
    let interrupted = model.interrupted.clone();
    session.provider = Some(("fixture".into(), Box::new(model)));
    let service = thread::spawn(move || session.serve());
    let end = Instant::now() + Duration::from_secs(4);
    while !ready.exists() {
        ensure!(Instant::now() < end && desk.0.try_wait()?.is_none(), "桌面控制通道未啟動");
        thread::sleep(Duration::from_millis(10));
    }
    let request = |action: &str, target: &str| {
        agenticos_cli()
            .args(["--plan-control", action, target, "--json"])
            .output()
    };
    let answer = |target: &str, question: &str, flags: &[&str], line: Option<&str>| -> Result<Output> {
        let mut child = agenticos_cli()
            .args(["--plan-control", "answer", target, question])
            .args(flags)
            .arg("--json")
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped())
            .spawn()?;
        if let Some(line) = line {
            child.stdin.take().context("缺少標準輸入")?.write_all(line.as_bytes())?;
        }
        Ok(child.wait_with_output()?)
    };
    let stored = |target: &str| -> Result<Plan> {
        let file = std::fs::File::open(dir.path().join("desktop.json"))?;
        let snapshot: agenticos::store::Desktop = serde_json::from_reader(file)?;
        snapshot.plans.into_iter().find(|plan| plan.id == target).context("找不到測試計畫")
    };
    let current = || stored(&id);
    let success = |action, key| -> Result<()> {
        let result = request(action, &id)?;
        ensure!(result.status.success(), "{}", String::from_utf8_lossy(&result.stderr));
        let reply: Value = serde_json::from_slice(&result.stdout)?;
        assert_eq!(reply, json!({"id":id, "state":key}));
        assert_eq!(current()?.key(), key);
        Ok(())
    };
    let reject = |result: Output, reason: &str| -> Result<()> {
        assert!(!result.status.success() && result.stdout.is_empty());
        let stderr = String::from_utf8(result.stderr)?;
        assert!(stderr.contains(reason), "{stderr}");
        Ok(())
    };
    let rejected = |action: &str, target: &str, reason: &str| -> Result<()> {
        reject(request(action, target)?, reason)
    };

    std::fs::write(&locked, [])?;
    rejected("cancel", &id, "桌面已鎖定")?;
    reject(answer(&waiting_id, &question, &["--choice", "1"], None)?, "桌面已鎖定")?;
    assert_eq!(current()?.state, State::Ready);
    assert_eq!(stored(&waiting_id)?.key(), "question");
    std::fs::remove_file(&locked)?;
    rejected("pause", &uuid::Uuid::new_v4().to_string(), "找不到指定的計畫")?;
    rejected("resume", &exhausted_id, "增加回合上限")?;
    rejected("run", &waiting_id, "回答等候中的問題")?;
    success("run", "running")?;
    std::fs::write(&delayed, [])?;
    rejected("pause", &id, "未確認結果")?;
    assert_eq!(current()?.state, State::Running);
    std::fs::remove_file(&delayed)?;
    success("pause", "paused")?;
    let end = Instant::now() + Duration::from_secs(2);
    while interrupted.load(Ordering::Acquire) == 0 {
        ensure!(Instant::now() < end, "模型未收到暫停訊號");
        thread::sleep(Duration::from_millis(10));
    }
    let paused = current()?;
    assert!(paused.steps[0].readings == [evidence]);
    assert!(paused.steps[0].checkpoint.is_some());
    success("resume", "running")?;
    assert_eq!(current()?.rounds, paused.rounds);
    success("cancel", "cancelled")?;
    rejected("run", &id, "目前的計畫狀態")?;
    assert_eq!(current()?.state, State::Cancelled);

    let budget = |target: &str, limit: &str| {
        agenticos_cli().args(["--plan-control", "budget", target, limit, "--json"]).output()
    };
    let saved_state = |reply: Output| -> Result<Value> {
        ensure!(reply.status.success(), "{}", String::from_utf8_lossy(&reply.stderr));
        Ok(serde_json::from_slice(&reply.stdout)?)
    };
    let snapshot = agenticos_cli()
        .args(["--plan-status", &waiting_id, "--json", "--data-dir"])
        .arg(dir.path())
        .output()?;
    let snapshot = saved_state(snapshot)?;
    assert_eq!(snapshot["question"]["id"], question);
    assert_eq!(snapshot["question"]["options"], json!(["目前版本", "上一版"]));
    reject(budget(&waiting_id, "101")?, "介於 2 到 100")?;
    assert_eq!(
        saved_state(budget(&waiting_id, "25")?)?,
        json!({"id":waiting_id, "state":"question", "round_limit":25}),
    );
    assert_eq!(stored(&waiting_id)?.round_limit(), 25);
    reject(answer(&waiting_id, &text_question, &["--choice", "1"], None)?, "問題已經回答或已失效")?;
    reject(answer(&waiting_id, &question, &["--choice", "3"], None)?, "選項不存在")?;
    assert_eq!(stored(&waiting_id)?.key(), "question");
    assert_eq!(
        saved_state(answer(&waiting_id, &question, &["--choice", "2"], None)?)?,
        json!({"id":waiting_id, "state":"running"}),
    );
    let recorded = serde_json::to_value(stored(&waiting_id)?)?;
    assert_eq!(recorded["questions"][0]["answer"]["choice"], 1);
    reject(answer(&waiting_id, &question, &["--choice", "1"], None)?, "問題已經回答或已失效")?;
    assert_eq!(saved_state(request("cancel", &waiting_id)?)?["state"], "cancelled");

    reject(answer(&text_id, &text_question, &["--stdin"], Some("第一行\n第二行\n"))?, "請輸入一行")?;
    assert_eq!(stored(&text_id)?.key(), "question");
    let max_text = format!("{}OK", "測".repeat(682));
    assert_eq!(max_text.len(), agenticos::plans::PLAN_ANSWER_LIMIT);
    assert_eq!(
        saved_state(answer(&text_id, &text_question, &["--stdin"], Some(&format!("{max_text}\r\n")))?)?,
        json!({"id":text_id, "state":"paused"}),
    );
    let recorded = serde_json::to_value(stored(&text_id)?)?;
    assert_eq!(recorded["questions"][0]["answer"]["text"], max_text);
    rejected("run", &text_id, "增加回合上限")?;
    let next = stored(&text_id)?.rounds + 1;
    let updated = saved_state(budget(&text_id, &next.to_string())?)?;
    assert_eq!(updated, json!({"id":text_id, "state":"paused", "round_limit":next}));
    assert_eq!(stored(&text_id)?.round_limit(), next);
    assert_eq!(saved_state(request("run", &text_id)?)?["state"], "running");
    assert_eq!(saved_state(request("cancel", &text_id)?)?["state"], "cancelled");
    assert!(!shown.exists());

    let create_id = uuid::Uuid::new_v4().to_string();
    let create = |id: &str, goal: &str| {
        agenticos_cli().args(["--plan-control", "create", "--id", id, goal, "--json"]).output()
    };
    let mut goal = String::from("從終端機草擬計畫\n保留完整的 UTF-8 文字\n");
    goal.push_str(&"x".repeat(agenticos::plans::PLAN_TEXT_LIMIT - goal.len()));
    std::fs::write(&locked, [])?;
    reject(create(&create_id, &goal)?, "桌面已鎖定")?;
    assert!(stored(&create_id).is_err());
    std::fs::remove_file(&locked)?;
    std::fs::write(&delayed, [])?;
    reject(create(&create_id, &goal)?, &create_id)?;
    assert!(stored(&create_id).is_err());
    std::fs::remove_file(&delayed)?;

    let mut child = agenticos_cli()
        .args(["--plan-control", "create", "--id", &create_id, "--stdin", "--json"])
        .stdin(Stdio::piped()).stdout(Stdio::piped()).stderr(Stdio::piped()).spawn()?;
    child.stdin.take().context("缺少標準輸入")?.write_all(format!("{goal}\r\n").as_bytes())?;
    assert_eq!(saved_state(child.wait_with_output()?)?, json!({"id":create_id, "state":"drafting"}));
    let end = Instant::now() + Duration::from_secs(3);
    loop {
        let plan = stored(&create_id)?;
        if plan.state == State::Ready {
            assert_eq!(plan.goal, goal);
            assert_eq!(plan.thread, thread);
            assert!(!plan.autorun && !plan.steps.is_empty() && plan.completed() == 0);
            break;
        }
        ensure!(Instant::now() < end, "未產生待執行的草稿");
        thread::sleep(Duration::from_millis(10));
    }
    assert_eq!(saved_state(create(&create_id, &goal)?)?, json!({"id":create_id, "state":"ready"}));
    reject(create(&create_id, "不同目標")?, "已用於不同目標")?;
    let snapshot: agenticos::store::Desktop =
        serde_json::from_reader(std::fs::File::open(dir.path().join("desktop.json"))?)?;
    assert_eq!(snapshot.plans.iter().filter(|p| p.id == create_id).count(), 1);
    let note = "先核對資料來源\n保留測試記錄";
    assert_eq!(
        saved_state(agenticos_cli().args(["--plan-control","feedback",&create_id,note,"--json"]).output()?)?,
        json!({"id":create_id,"state":"ready"}),
    );
    assert_eq!(stored(&create_id)?.feedback, note);
    assert!(!shown.exists());
    assert_eq!(saved_state(request("show",&create_id)?)?, json!({"id":create_id,"state":"ready"}));
    let end = Instant::now() + Duration::from_secs(2);
    while !shown.exists() {
        ensure!(Instant::now() < end, "指定計畫未在桌面開啟");
        thread::sleep(Duration::from_millis(10));
    }
    assert_eq!(stored(&create_id)?.state, State::Ready);
    let auto = saved_state(agenticos_cli()
        .args(["--plan-control","create","另一份需要新識別碼的計畫","--json"]).output()?)?;
    let auto_id = auto["id"].as_str().context("建立回覆缺少識別碼")?;
    assert!(uuid::Uuid::parse_str(auto_id).is_ok() && auto_id != create_id);
    assert_eq!(stored(auto_id)?.goal, "另一份需要新識別碼的計畫");
    assert_eq!(saved_state(request("cancel", auto_id)?)?["state"], "cancelled");
    drop(desk);
    service.join().unwrap()
}

#[test]
fn plan_evidence_cli_filters_a_saved_snapshot_before_paging() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let mut plan = Plan::new("核對長輸出", "", "zh-TW", true)?;
    let mut step: agenticos::plans::Step = "讀取記錄".into();
    step.readings.push(agenticos::plans::Reading {
        command: "cli.system_load".into(),
        path: String::new(),
        arguments: Default::default(),
        output: json!({"exit_code":0, "stdout":format!("{}完成 8192", "取樣中\n".repeat(2000))}).to_string(),
    });
    plan.steps.push(step);
    store.update(|desktop| {
        desktop.plans.push(plan);
        Ok(())
    })?;
    drop(store);
    let snapshot = dir.path().join("desktop.json");
    let before = std::fs::read(&snapshot)?;
    let hits = agenticos_cli()
        .args(["--plan-status", "--query", "tool:system_load", "--json", "--data-dir"])
        .arg(dir.path()).output()?;
    ensure!(hits.status.success(), "{}", String::from_utf8_lossy(&hits.stderr));
    let rows: Value = serde_json::from_slice(&hits.stdout)?;
    let matched = &rows[0]["matched_step"];
    assert_eq!(matched["tool"], "cli.system_load");
    assert!(matched.get("failure_reference").is_none());
    let reference = matched["reading_reference"].as_str().unwrap();
    let output = agenticos_cli()
        .args(["--plan-evidence", reference, "--steps",
            r#"[{"op":"select","pointer":"/stdout"},{"op":"lines","contains":"完成"}]"#,
            "--data-dir"])
        .arg(dir.path())
        .output()?;
    ensure!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
    let page: Value = serde_json::from_slice(&output.stdout)?;
    assert_eq!(page["chunk"], "完成 8192");
    assert_eq!(page["transform_steps"], 2);
    assert!(page["next_offset"].is_null());
    assert_eq!(before, std::fs::read(snapshot)?);
    Ok(())
}

#[test]
fn plan_status_cli_follows_atomic_snapshots_through_final_state() -> Result<()> {
    use std::process::{Child, Stdio};

    struct WatchProcess(Child);
    impl Drop for WatchProcess {
        fn drop(&mut self) {
            let _ = self.0.kill();
            let _ = self.0.wait();
        }
    }

    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let mut plan = Plan::new("盤點硬體\t並整理報告", "", "zh-TW", true)?;
    let id = plan.id.clone();
    plan.steps.push(agenticos::plans::Step {
        title: "讀取硬體".into(),
        readings: vec![],
        result: None,
        checkpoint: None,
        verification: None,
    });
    let other = Plan::new("另一份計畫", "", "zh-TW", false)?;
    store.update(|desktop| {
        desktop.plans.extend([plan, other]);
        Ok(())
    })?;

    let command = || {
        let mut cli = agenticos_cli();
        cli.args(["--plan-status", "--data-dir"]).arg(dir.path());
        cli
    };
    let list = command().arg("--json").output()?;
    ensure!(list.status.success(), "{}", String::from_utf8_lossy(&list.stderr));
    let plans: Vec<Value> = serde_json::from_slice(&list.stdout)?;
    assert_eq!(plans.len(), 2);
    assert_eq!(plans[0]["goal"], "另一份計畫");
    assert_eq!(plans[1]["id"], id);
    assert!(plans[1].get("steps").is_none());
    assert!(!command().arg("--steps").output()?.status.success());
    let details = command().args([id.as_str(), "--steps"]).output()?;
    assert!(details.status.success());
    assert!(String::from_utf8(details.stdout)?.contains(&format!("1\tpending\t0\t讀取硬體\t{id}:1\t-")));
    let text = command().arg(&id).output()?;
    assert!(text.status.success());
    assert!(String::from_utf8(text.stdout)?.ends_with("\t盤點硬體 並整理報告\n"));
    assert!(!command().arg("不存在").output()?.status.success());

    let mut watch = WatchProcess(
        command().args([id.as_str(), "--watch", "--json"])
            .stdout(Stdio::piped()).spawn()?,
    );
    let reader = BufReader::new(watch.0.stdout.take().context("缺少追蹤輸出")?);
    let (lines, next) = mpsc::channel();
    let reader = thread::spawn(move || {
        for line in reader.lines() {
            if lines.send(line).is_err() {
                return;
            }
        }
    });
    let read = || -> Result<Value> {
        let line = next.recv_timeout(Duration::from_secs(5))??;
        Ok(serde_json::from_str(&line)?)
    };
    assert_eq!(read()?["state"], "drafting");
    store.update(|desktop| {
        desktop.plans[1].state = State::Cancelled;
        Ok(())
    })?;
    assert!(matches!(next.recv_timeout(Duration::from_millis(180)), Err(mpsc::RecvTimeoutError::Timeout)));

    // 重啟寫入者後，原追蹤程序仍能讀到經原子更名發布的快照。
    drop(store);
    let mut store = Store::open(dir.path())?;
    store.update(|desktop| {
        let plan = &mut desktop.plans[0];
        plan.state = State::Running;
        plan.rounds = 2;
        Ok(())
    })?;
    let running = read()?;
    assert_eq!(running["state"], "running");
    assert_eq!(running["rounds_used"], 2);
    assert_eq!(running["current_step"], "讀取硬體");
    assert_eq!(running["steps"][0]["status"], "in_progress");
    for label in ["第一版", "第二版"] {
        store.update(|desktop| {
            desktop.plans[0].steps[0].checkpoint = Some(Checkpoint::new(label, "整理讀值")?);
            Ok(())
        })?;
        let snapshot = read()?;
        assert!(!snapshot.to_string().contains(label));
        let reference = snapshot["steps"][0]["checkpoint_reference"].as_str().unwrap();
        let lookup = agenticos_cli().args(["--plan-evidence", reference, "--data-dir"])
            .arg(dir.path()).output()?;
        assert!(lookup.status.success());
        let data: Value = serde_json::from_slice(&lookup.stdout)?;
        assert!(data["chunk"].as_str().unwrap().contains(label));
    }

    store.update(|desktop| {
        let mut value = serde_json::to_value(&desktop.plans[0])?;
        value["state"] = json!("paused");
        value["questions"] = json!([{
            "id":"fixture", "step":1, "prompt":"要包含 USB 嗎？", "options":["包含", "略過"]
        }]);
        desktop.plans[0] = serde_json::from_value(value)?;
        Ok(())
    })?;
    let question = read()?;
    assert_eq!(question["state"], "question");
    assert_eq!(question["steps"][0]["status"], "question");
    assert_eq!(question["question"]["options"], json!(["包含", "略過"]));

    store.update(|desktop| {
        let plan = &mut desktop.plans[0];
        plan.steps[0].result = Some("僅用於測試的完整成果".into());
        plan.state = State::Done;
        Ok(())
    })?;
    let done = read()?;
    assert_eq!(done["state"], "done");
    assert_eq!(done["steps_complete"], 1);
    assert_eq!(done["steps"][0]["status"], "completed");
    assert!(done["question"].is_null());
    assert!(!done.to_string().contains("僅用於測試的完整成果"));
    assert!(matches!(next.recv_timeout(Duration::from_secs(5)), Err(mpsc::RecvTimeoutError::Disconnected)));
    assert!(watch.0.wait()?.success());
    reader.join().unwrap();
    Ok(())
}

#[test]
fn notifications_follow_saved_background_states_and_keep_the_read_boundary() -> Result<()> {
    const NOTICE: u8 = 0x24;
    let dir = tempfile::tempdir()?;
    let (mut ui, service) = start(dir.path(), false)?;
    write_frame(&mut ui, NOTICE, "list")?;
    assert_eq!(wait(&mut ui, NOTICE, "list")?, "list");

    write_frame(&mut ui, b'{', "create\t通知測試：準備報告")?;
    assert!(wait(&mut ui, NOTICE, "\tready\t")?.contains("\n1\t0\tready\t"));
    let ready = wait(&mut ui, b'=', "\tready\t")?;
    let id = ready.split('\t').next().unwrap();
    write_frame(&mut ui, b'{', &format!("run\t{id}"))?;
    assert!(wait(&mut ui, NOTICE, "\tdone\t")?.contains("\n2\t0\tdone\t"));

    write_frame(&mut ui, NOTICE, "read-through\t1")?;
    let rows = wait(&mut ui, NOTICE, "\n1\t1\tready\t")?;
    assert!(rows.contains("\n2\t0\tdone\t"));
    write_frame(&mut ui, b'{', "start\t分段整理驗收報告")?;
    assert!(wait(&mut ui, NOTICE, "\tpaused\t")?.contains("\n3\t0\tpaused\t"));

    let cli = |unread| -> Result<Vec<Value>> {
        let mut command = agenticos_cli();
        command.args(["--notifications", "--json", "--data-dir"]).arg(dir.path());
        if unread { command.arg("--unread"); }
        let result = command.output()?;
        ensure!(result.status.success(), "{}", String::from_utf8_lossy(&result.stderr));
        Ok(serde_json::from_slice(&result.stdout)?)
    };
    let unread = cli(true)?;
    assert_eq!(unread.len(), 2);
    assert_eq!(unread[0]["kind"], "paused");
    assert_eq!(unread[1]["plan_id"], id);
    assert_eq!(unread[0]["title"], "分段整理驗收報告");

    write_frame(&mut ui, NOTICE, "open\t3")?;
    wait(&mut ui, NOTICE, "\n3\t1\tpaused\t")?;
    wait(&mut ui, b'{', "open")?;
    let opened = wait(&mut ui, b'=', "\tpaused\t")?;
    assert_eq!(opened.split('\t').next().unwrap(), unread[0]["plan_id"]);
    write_frame(&mut ui, NOTICE, "dismiss\t2")?;
    let rows = wait(&mut ui, NOTICE, "list")?;
    assert!(!rows.contains("\n2\t"));
    stop(ui, service)?;

    let (mut ui, service) = start(dir.path(), false)?;
    write_frame(&mut ui, b'H', "")?;
    wait(&mut ui, NOTICE, "badge\t0")?;
    write_frame(&mut ui, NOTICE, "list")?;
    let rows = wait(&mut ui, NOTICE, "\n3\t1\tpaused\t")?;
    assert_eq!(rows.lines().count(), 3);
    assert!(cli(true)?.is_empty());
    assert_eq!(cli(false)?.len(), 2);
    stop(ui, service)
}

#[test]
fn copied_plan_keeps_its_outline_but_requires_fresh_verification() -> Result<()> {
    use std::sync::{
        Arc,
        atomic::{AtomicUsize, Ordering},
    };

    #[derive(Clone)]
    struct Repeat(Arc<AtomicUsize>);
    impl Model for Repeat {
        fn background(&self) -> Option<Box<dyn Model>> {
            self.0.fetch_add(1, Ordering::SeqCst);
            Some(Box::new(self.clone()))
        }

        fn round(
            &mut self,
            history: &[Value],
            _: &[Value],
            _: &str,
            _: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            let context: Value = serde_json::from_str(history[1]["content"].as_str().unwrap())?;
            let step = &context["steps"][0];
            let readings = step["readings"].as_array().unwrap();
            assert_eq!(step["title"], "核對容量");
            assert_eq!(context["user_clarification"], "只查詢根檔案系統");
            let response = if step["verification"]["after"].is_null() {
                assert!(readings.is_empty());
                json!({"verify":true})
            } else if readings.is_empty() {
                assert!(!cfg!(target_os = "linux"));
                json!({"inspect":{"command":"metrics","path":""}})
            } else {
                assert_eq!(readings.len(), 1);
                assert!(!readings[0]["output"].to_string().contains("上次的讀值"));
                if cfg!(target_os = "linux") {
                    assert_eq!(step["check_results"][0]["state"], "matched");
                }
                json!({"result":"本次驗收完成","evidence_readings":[1]})
            };
            Ok(Round {
                text: response.to_string(),
                items: vec![],
            })
        }
    }

    let temp = tempfile::tempdir()?;
    let mut store = Store::open(temp.path())?;
    let mut source = Plan::new("檔案系統容量驗收", &store.desktop.current, "zh-TW", false)?;
    source.state = State::Done;
    source.rounds = 3;
    source.feedback = "只查詢根檔案系統".into();
    let checks = if cfg!(target_os = "linux") {
        json!([{"tool":{"name":"filesystem_capacity_for_path","arguments":{"path":"/"}},
                "pointer":"/bytes/available","operator":"gte","value":1}])
    } else {
        json!([])
    };
    let old_reading = if cfg!(target_os = "linux") {
        json!({"command":"cli.filesystem_capacity_for_path","path":"","arguments":{"path":"/"},
               "output":json!({"exit_code":0,"stdout":"{\"bytes\":{\"available\":1}}", "stderr":"上次的讀值"}).to_string()})
    } else {
        json!({"command":"metrics","path":"","output":"上次的讀值"})
    };
    source.steps.push(serde_json::from_value(json!({
        "title":"核對容量",
        "result":"先前驗收完成",
        "readings":[old_reading],
        "verification":{"criterion":"取得最新容量","after":0,"evidence":[1],"checks":checks}
    }))?);
    let source_id = source.id.clone();
    let before = serde_json::to_value(&source)?;
    store.update(|d| {
        d.language = "zh-TW".into();
        d.plans.push(source);
        Ok(())
    })?;
    drop(store);

    let started = Arc::new(AtomicUsize::new(0));
    let (mut ui, service) =
        start_with_provider(temp.path(), false, |_| Box::new(Repeat(started.clone())))?;
    write_frame(&mut ui, b'{', &format!("select\t{source_id}"))?;
    wait(&mut ui, b'=', &source_id)?;
    write_frame(&mut ui, b'{', &format!("copy\t{source_id}"))?;
    write_frame(&mut ui, b'{', &format!("copy\t{source_id}"))?;
    let ready = wait(&mut ui, b'=', "\tready\t0\t0\t")?;
    let id = ready.split('\t').next().unwrap().to_owned();
    assert_ne!(id, source_id);
    let origin = wait(&mut ui, 0x13, &format!("{id}\t{source_id}\t"))?;
    assert_eq!(origin.rsplit_once('\t').unwrap().1.len(), 16);
    let rejection = format!("e\t{source_id}");
    assert_eq!(wait(&mut ui, 0x13, &rejection)?, rejection);
    stop(ui, service)?;
    assert_eq!(started.load(Ordering::SeqCst), 0);

    let store = Store::open(temp.path())?;
    assert_eq!(store.desktop.plans.len(), 2);
    assert_eq!(serde_json::to_value(&store.desktop.plans[0])?, before);
    let copy = &store.desktop.plans[1];
    let copied = serde_json::to_value(copy)?;
    assert_eq!(copied["origin"]["id"], source_id);
    assert_eq!(
        copied["steps"][0]["verification"]["checks"],
        before["steps"][0]["verification"]["checks"]
    );
    assert!(copied["steps"][0]["verification"]["evidence"].is_null());
    assert!(copied["steps"][0]["verification"]["after"].is_null() && copy.steps[0].result.is_none());
    let report = agenticos::plans::report::render(copy, "zh-TW")?;
    assert!(report.contains("來源計畫") && report.contains("建立副本時間") && !report.contains("上次的讀值"));
    drop(store);

    let (mut ui, service) =
        start_with_provider(temp.path(), false, |_| Box::new(Repeat(started.clone())))?;
    write_frame(&mut ui, b't', "metrics\t\tRead local sensors.")?;
    write_frame(&mut ui, b'{', &format!("select\t{id}"))?;
    wait(&mut ui, b'=', "\tready\t0\t0\t")?;
    wait(&mut ui, 0x12, &format!("a\t{id}"))?;
    write_frame(&mut ui, b'{', &format!("compare\t{id}\t16"))?;
    let pending = wait(&mut ui, 0x12, "16\ts\n")?;
    assert!(pending.contains("先前驗收完成\t待執行"));
    if cfg!(target_os = "linux") {
        assert!(pending.contains("符合 · 讀值 #1 · 1\t尚待取樣"));
    }
    assert_eq!(wait(&mut ui, 0x12, "16\td\n")?, "16\td\n");
    write_frame(&mut ui, b'{', &format!("run\t{id}"))?;
    if !cfg!(target_os = "linux") {
        let request = wait(&mut ui, b'R', "\tmetrics\t")?;
        let sequence = request.split('\t').next().unwrap();
        write_frame(&mut ui, b'r', &format!("{sequence}\tok\t本次容量"))?;
    }
    wait(&mut ui, b'=', &format!("{id}\tdone\t1\t"))?;
    write_frame(&mut ui, b'{', &format!("compare\t{id}\t17"))?;
    let finished = wait(&mut ui, 0x12, "17\ts\n")?;
    assert!(finished.contains("先前驗收完成\t已完成 · 本次驗收完成"));
    if cfg!(target_os = "linux") {
        assert!(finished.contains("符合 · 讀值 #1 · 1\t符合 · 讀值 #1 · "));
    }
    assert_eq!(wait(&mut ui, 0x12, "17\td\n")?, "17\td\n");
    stop(ui, service)?;
    let store = Store::open(temp.path())?;
    assert_eq!(serde_json::to_value(&store.desktop.plans[0])?, before);
    let copy = &store.desktop.plans[1];
    assert_eq!(copy.steps[0].result.as_deref(), Some("本次驗收完成"));
    assert_eq!(copy.steps[0].readings.len(), 1);
    assert!(!copy.steps[0].readings[0].output.contains("上次的讀值"));
    assert_eq!(
        serde_json::to_value(copy)?["steps"][0]["verification"]["evidence"],
        json!([1])
    );
    Ok(())
}

#[test]
fn background_step_records_device_reply_and_stalls_on_repeated_evidence() -> Result<()> {
    use agenticos::plans::Reading;
    let temp = tempfile::tempdir()?;
    let (mut ui, service) = start(temp.path(), false)?;
    write_frame(&mut ui, b't', "metrics\t\tRead local sensors.")?;
    write_frame(&mut ui, b'Q', "/task 讀回系統感測器")?;
    let request = wait(&mut ui, b'R', "\tmetrics\t")?;
    let sequence = request.split('\t').next().unwrap();
    write_frame(
        &mut ui,
        b'r',
        &format!("{sequence}\tok\tCPU 31.2 %; GPU 4.0 %"),
    )?;
    wait(&mut ui, b']', "\tdone\t1\t1")?;
    stop(ui, service)?;
    let mut store = Store::open(temp.path())?;
    let p = &mut store.desktop.plans[0];
    assert_eq!(p.steps[0].readings.len(), 1);
    assert_eq!(p.steps[0].result.as_deref(), Some("CPU 31.2 %; GPU 4.0 %"));
    p.steps[0].result = None;
    p.state = State::Running;
    let id = p.id.clone();
    for _ in 0..2 {
        let p = &mut store.desktop.plans[0];
        assert!(p.begin());
        let generation = p.generation;
        let read = Reading {
            command: "metrics".into(),
            path: String::new(),
            arguments: Default::default(),
            output: "CPU 31.2 %; GPU 4.0 %".into(),
        };
        apply(
            &mut store.desktop,
            &id,
            generation,
            Ok(Product::Observed(read)),
        )?;
    }
    let p = &store.desktop.plans[0];
    assert_eq!(p.state, State::Paused);
    assert_eq!(p.note, "no_progress");
    Ok(())
}

#[test]
fn pending_guest_read_survives_disconnect_without_another_model_round() -> Result<()> {
    let temp = tempfile::tempdir()?;
    let (mut ui, service) = start(temp.path(), false)?;
    write_frame(&mut ui, b't', "metrics\t\tRead local sensors.")?;
    write_frame(&mut ui, b'Q', "/task 讀回系統感測器")?;
    wait(&mut ui, b'R', "\tmetrics\t")?;
    let snapshot: Value =
        serde_json::from_slice(&std::fs::read(temp.path().join("desktop.json"))?)?;
    let pending = &snapshot["Plans"][0];
    assert_eq!(pending["rounds"], 2);
    assert_eq!(
        pending["inspection"],
        json!({"target":"guest","command":"metrics","path":""})
    );
    stop(ui, service)?;

    let (mut ui, service) = start(temp.path(), false)?;
    // 恢復時即使先處理其他桌面封包，也要等客體公告工具規格後才派送。
    write_frame(&mut ui, b'g', "")?;
    wait(&mut ui, b'g', "\t")?;
    write_frame(&mut ui, b't', "metrics\t\tRead local sensors.")?;
    let request = wait(&mut ui, b'R', "\tmetrics\t")?;
    let sequence = request.split('\t').next().unwrap();
    write_frame(&mut ui, b'r', &format!("{sequence}\tok\t恢復後的實測值"))?;
    wait(&mut ui, b']', "\tdone\t1\t1")?;
    stop(ui, service)?;

    let store = Store::open(temp.path())?;
    let plan = &store.desktop.plans[0];
    assert_eq!(plan.rounds, 3, "草擬、決定查詢與整理讀值各用一回合");
    assert_eq!(plan.steps[0].readings.len(), 1);
    assert_eq!(plan.steps[0].result.as_deref(), Some("恢復後的實測值"));
    let snapshot: Value =
        serde_json::from_slice(&std::fs::read(temp.path().join("desktop.json"))?)?;
    assert!(snapshot["Plans"][0].get("inspection").is_none());
    Ok(())
}

#[test]
fn checked_step_requires_a_successful_read_after_verification_starts() -> Result<()> {
    const PLAN_EVIDENCE_FRAME: u8 = 0x17;
    #[derive(Clone)]
    struct Verifier;
    impl Model for Verifier {
        fn background(&self) -> Option<Box<dyn Model>> {
            Some(Box::new(self.clone()))
        }
        fn round(
            &mut self,
            history: &[Value],
            _: &[Value],
            _: &str,
            _: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            let context: Value = serde_json::from_str(history[1]["content"].as_str().unwrap())?;
            let step = &context["steps"][0];
            let after = &step["verification"]["after"];
            let issue = &context["verification_issue"];
            let inspection = json!({"inspect":{"command":"metrics","path":""}});
            let result = if step.is_null() {
                json!({"steps":[{"title":"核對感測器","verification":"取得即時 CPU 讀值"}]})
            } else {
                let readings = step["readings"].as_array().unwrap();
                match (after.as_u64(), readings.len(), issue.as_str()) {
                    (None, 0, None) => inspection,
                    (None, 1, None) => json!({"result":"只有先前的讀值"}),
                    (None, 1, Some("verification_required")) => json!({"verify":true}),
                    (Some(1), 1, None) => inspection,
                    (Some(1), 2, None) => {
                        json!({"result":"誤用較早的證據","evidence_readings":[1]})
                    }
                    (Some(1), 2, Some("invalid_verification_evidence")) => {
                        assert_eq!(readings[1]["succeeded"], true);
                        json!({"result":"核對後 CPU 為 31.2 %","evidence_readings":[2]})
                    }
                    _ => anyhow::bail!("非預期的驗證階段 {step} {issue}"),
                }
            };
            Ok(Round {
                text: result.to_string(),
                items: Vec::new(),
            })
        }
    }
    let provider = |_: &Api| Box::new(Verifier) as Box<dyn Model>;
    let root = tempfile::tempdir()?;
    let (mut ui, service) = start_with_provider(root.path(), false, provider)?;
    write_frame(&mut ui, b't', "metrics\t\tRead local sensors.")?;
    write_frame(&mut ui, b'Q', "/task 驗收感測器")?;
    let first = wait(&mut ui, b'R', "\tmetrics\t")?;
    let sequence = first.split('\t').next().unwrap();
    write_frame(&mut ui, b'r', &format!("{sequence}\tok\tCPU 31.2 %"))?;
    wait(&mut ui, b'~', "verification_required")?;
    wait(&mut ui, b'+', "v\t核對感測器")?;
    wait(&mut ui, b'R', "\tmetrics\t")?;
    stop(ui, service)?;
    let stored = Store::open(root.path())?;
    let plan = &stored.desktop.plans[0];
    assert_eq!(plan.completed(), 0);
    let id = plan.id.clone();
    let snapshot = serde_json::to_value(plan)?;
    assert_eq!(snapshot["steps"][0]["verification"]["after"], 1);
    assert_eq!(snapshot["inspection"]["command"], "metrics");
    drop(stored);

    let (mut ui, service) = start_with_provider(root.path(), false, provider)?;
    write_frame(&mut ui, b'{', &format!("select\t{id}"))?;
    write_frame(&mut ui, b't', "metrics\t\tRead local sensors.")?;
    let second = wait(&mut ui, b'R', "\tmetrics\t")?;
    let sequence = second.split('\t').next().unwrap();
    write_frame(&mut ui, b'r', &format!("{sequence}\tok\tCPU 31.2 %"))?;
    wait(&mut ui, b'~', "invalid_verification_evidence")?;
    wait(&mut ui, b'+', "e\t核對感測器")?;
    write_frame(
        &mut ui,
        PLAN_EVIDENCE_FRAME,
        &format!("91\t{id}\t0\t0\t0"),
    )?;
    assert_eq!(
        wait(&mut ui, PLAN_EVIDENCE_FRAME, "91\t")?,
        "91\tl\nr\tmetrics\nv\tmetrics\n"
    );
    stop(ui, service)?;
    let stored = Store::open(root.path())?;
    let plan = &stored.desktop.plans[0];
    assert_eq!(plan.state, State::Done);
    assert_eq!(plan.steps[0].readings.len(), 2);
    assert_eq!(
        plan.steps[0].readings[0].output,
        plan.steps[0].readings[1].output
    );
    assert_eq!(
        serde_json::to_value(plan)?["steps"][0]["verification"]["evidence"],
        json!([2])
    );
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn structured_plan_checks_use_actual_host_values_and_survive_reopen() -> Result<()> {
    use agenticos::plans::{Reading, work};

    #[derive(Clone)]
    struct Verifier {
        expect_match: bool,
    }

    impl Model for Verifier {
        fn background(&self) -> Option<Box<dyn Model>> {
            Some(Box::new(self.clone()))
        }

        fn round(
            &mut self,
            history: &[Value],
            _: &[Value],
            _: &str,
            _: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            let context: Value = serde_json::from_str(history[1]["content"].as_str().unwrap())?;
            let step = &context["steps"][0];
            let pid = std::process::id();
            let arguments = json!({"pid":pid.to_string()});
            let result = if step.is_null() {
                assert!(
                    context["verification_tools"]
                        .as_array()
                        .unwrap()
                        .iter()
                        .any(|tool| tool["name"] == "process_identity")
                );
                let expected = if self.expect_match { pid } else { pid + 1 };
                let tool = json!({"name":"process_identity","arguments":arguments});
                json!({"steps":[{
                    "title":"核對主機程序與磁碟","verification":"確認指定程序的 PID、啟動時間與根檔案系統空間",
                    "checks":[
                        {"tool":tool,"pointer":"/pid","operator":"eq","value":expected},
                        {"tool":tool,"pointer":"/start_ticks","operator":"gte","value":1},
                        {"tool":{"name":"filesystem_capacity_for_path","arguments":{"path":"/"}},
                         "pointer":"/bytes/available","operator":"gte","value":1}
                    ]
                }]})
            } else if step["verification"]["after"].is_null() {
                json!({"verify":true})
            } else {
                let before = step["verification"]["after"].as_u64().unwrap();
                let readings = step["readings"].as_array().unwrap();
                assert_eq!(readings.len(), before as usize + 2);
                assert_eq!(readings[before as usize]["command"], "cli.process_identity");
                assert_eq!(readings[before as usize]["arguments"], arguments);
                assert_eq!(
                    readings[before as usize + 1]["command"],
                    "cli.filesystem_capacity_for_path"
                );
                assert_eq!(
                    readings[before as usize + 1]["arguments"],
                    json!({"path":"/"})
                );
                let results = &step["check_results"];
                assert_eq!(results[0]["actual"], pid);
                assert_eq!(
                    results[0]["state"],
                    if self.expect_match {
                        "matched"
                    } else {
                        "mismatch"
                    }
                );
                assert_eq!(results[1]["state"], "matched");
                assert_eq!(results[0]["reading"], before + 1);
                assert_eq!(results[1]["reading"], before + 1);
                assert_eq!(results[2]["state"], "matched");
                assert_eq!(results[2]["reading"], before + 2);
                if self.expect_match && context["user_clarification"] == "" {
                    json!({"wait":"等待審閱已核對的讀值"})
                } else if context["verification_issue"] == "verification_check_failed" {
                    json!({"wait":"實測 PID 和驗收目標不同"})
                } else {
                    json!({"result":"已核對程序和磁碟","evidence_readings":[before + 1, before + 2]})
                }
            };
            Ok(Round {
                text: result.to_string(),
                items: Vec::new(),
            })
        }
    }

    #[derive(Clone, Copy, Debug)]
    enum Boundary {
        New,
        ReopenQueued,
        ReopenPaused,
    }

    for (expect_match, boundary, language, matched_value) in [
        (false, Boundary::New, "zh-TW", "符合 · 讀值"),
        (true, Boundary::New, "en", "Matched · Reading"),
        (
            true,
            Boundary::ReopenQueued,
            "ja",
            "条件を満たす · 測定結果",
        ),
        (true, Boundary::ReopenPaused, "ko", "조건 충족 · 측정값"),
    ] {
        let root = tempfile::tempdir()?;
        let provider = move |_: &Api| Box::new(Verifier { expect_match }) as Box<dyn Model>;
        let pending = {
            let mut store = Store::open(root.path())?;
            store.update(|desktop| {
                desktop.language = language.into();
                if matches!(boundary, Boundary::New) {
                    return Ok(None);
                }
                let mut plan = Plan::new("驗收本機程序", &desktop.current, language, true)?;
                let mut model = Verifier { expect_match };
                assert!(plan.begin());
                let id = plan.id.clone();
                let generation = plan.generation;
                let draft = work(&mut model, &plan, json!({}))?;
                desktop.plans.push(plan);
                apply(desktop, &id, generation, Ok(draft))?;
                let plan = &mut desktop.plans[0];
                plan.steps[0].readings.push(Reading {
                    command: "cli.process_identity".into(),
                    path: String::new(),
                    arguments: [("pid".into(), std::process::id().to_string())].into(),
                    output:
                        json!({"exit_code":0,"stdout":json!({"pid":0,"start_ticks":1}).to_string()})
                            .to_string(),
                });
                assert!(plan.begin());
                let generation = plan.generation;
                apply(desktop, &id, generation, Ok(Product::Verify))?;
                let plan = &mut desktop.plans[0];
                let snapshot = serde_json::to_value(&*plan)?;
                assert_eq!(snapshot["steps"][0]["verification"]["after"], 1);
                assert_eq!(snapshot["inspection"]["target"], "host_batch");
                assert_eq!(snapshot["inspection"]["calls"].as_array().unwrap().len(), 2);
                if matches!(boundary, Boundary::ReopenPaused) {
                    plan.command("pause")?;
                    assert_eq!(serde_json::to_value(&*plan)?["inspection"]["target"], "host_batch");
                }
                Ok(Some(id))
            })?
        };
        let before = usize::from(pending.is_some());
        let (mut ui, service) = start_with_provider(root.path(), false, provider)?;
        match boundary {
            Boundary::New => write_frame(&mut ui, b'Q', "/task 驗收本機程序")?,
            Boundary::ReopenQueued => (),
            Boundary::ReopenPaused => {
                write_frame(&mut ui, b'{', &format!("run\t{}", pending.unwrap()))?
            }
        }
        if !expect_match {
            wait(&mut ui, b'~', "verification_check_failed").context("未拒絕不符合條件的成果")?;
        }
        wait(&mut ui, b']', "\tpaused\t0\t1")
            .with_context(|| format!("等待驗收暫停 {boundary:?}"))?;
        stop(ui, service)?;
        let store = Store::open(root.path())?;
        let plan = &store.desktop.plans[0];
        let id = plan.id.clone();
        assert_eq!(plan.state, State::Paused);
        assert!(plan.steps[0].result.is_none());
        assert_eq!(plan.steps[0].readings.len(), before + 2);
        assert_eq!(plan.rounds, if expect_match { 3 } else { 4 });
        let snapshot = serde_json::to_value(plan)?;
        assert_eq!(
            snapshot["steps"][0]["verification"]["checks"]
                .as_array()
                .unwrap()
                .len(),
            3
        );
        if !expect_match {
            assert_eq!(plan.note, "實測 PID 和驗收目標不同");
            drop(store);
            let (mut ui, service) = start_with_provider(root.path(), false, provider)?;
            write_frame(&mut ui, b'{', &format!("result\t{id}\t0"))?;
            let details =
                wait(&mut ui, b'%', "未符合 · 讀值 #1").context("未顯示繁體中文的未達標讀值")?;
            assert!(details.contains(&format!("未符合 · 讀值 #1 · {}", std::process::id())));
            assert!(details.contains("符合 · 讀值 #2"));
            stop(ui, service)?;
            continue;
        }
        drop(store);

        let (mut ui, service) = start_with_provider(root.path(), false, provider)?;
        write_frame(&mut ui, b'{', &format!("result\t{id}\t0"))?;
        let details = wait(&mut ui, b'%', "/start_ticks ≥ 1")?;
        assert!(details.contains("cli.process_identity") && details.contains("/pid = "));
        assert!(details.contains(&format!(
            "{matched_value} #{} · {}",
            before + 1,
            std::process::id()
        )));
        assert!(details.contains(&format!("{matched_value} #{} ·", before + 2)));
        write_frame(&mut ui, b'{', &format!("feedback\t{id}\t已審閱，繼續"))?;
        write_frame(&mut ui, b'{', &format!("run\t{id}"))?;
        wait(&mut ui, b']', "\tdone\t1\t1")?;
        stop(ui, service)?;
        let store = Store::open(root.path())?;
        let plan = &store.desktop.plans[0];
        assert_eq!(plan.state, State::Done);
        assert_eq!(
            plan.rounds, 4,
            "資料保存後接續審閱無須重新取樣或要求模型派送診斷"
        );
        assert_eq!(plan.steps[0].readings.len(), before + 2);
        assert_eq!(
            serde_json::to_value(plan)?["steps"][0]["verification"]["evidence"],
            json!([before + 1, before + 2])
        );
    }
    Ok(())
}

#[test]
fn waiting_for_guest_read_keeps_desktop_responsive_and_discards_paused_reply() -> Result<()> {
    let temp = tempfile::tempdir()?;
    let (mut ui, service) = start(temp.path(), false)?;
    write_frame(&mut ui, b't', "metrics\t\tRead local sensors.")?;
    write_frame(&mut ui, b'Q', "/task 讀回系統感測器")?;
    let id = wait(&mut ui, b']', "\trunning\t0\t1")?
        .split('\t')
        .next()
        .unwrap()
        .to_owned();
    let request = wait(&mut ui, b'R', "\tmetrics\t")?;
    let previous = request.split('\t').next().unwrap();
    write_frame(&mut ui, b'g', "")?;
    wait(&mut ui, b'g', "\t")?;
    write_frame(&mut ui, b'{', &format!("pause\t{id}"))?;
    wait(&mut ui, b']', "\tpaused\t0\t1")?;
    write_frame(
        &mut ui,
        b'r',
        &format!("{previous}\tok\t暫停後才抵達的讀值"),
    )?;
    write_frame(&mut ui, b'{', &format!("run\t{id}"))?;
    let request = wait(&mut ui, b'R', "\tmetrics\t")?;
    let current = request.split('\t').next().unwrap();
    assert_ne!(previous, current);
    write_frame(&mut ui, b'r', &format!("{current}\tok\t繼續後的實測值"))?;
    wait(&mut ui, b']', "\tdone\t1\t1")?;
    stop(ui, service)?;

    let store = Store::open(temp.path())?;
    let plan = &store.desktop.plans[0];
    assert_eq!(plan.rounds, 3, "暫停後沿用原先派送的唯讀查詢");
    let step = &plan.steps[0];
    assert_eq!(step.readings.len(), 1);
    assert_eq!(step.readings[0].output, "繼續後的實測值");
    Ok(())
}

#[test]
fn background_diagnostics_persist_real_results_and_resume() -> Result<()> {
    let temp = tempfile::tempdir()?;
    let (mut ui, service) = start(temp.path(), false)?;
    write_frame(&mut ui, b'Q', "/task 驗證背景主機診斷")?;
    wait(&mut ui, b']', "\trunning\t1\t2")?;
    stop(ui, service)?;
    let (mut ui, service) = start(temp.path(), false)?;
    wait(&mut ui, b']', "\tdone\t2\t2")?;
    stop(ui, service)?;

    let store = Store::open(temp.path())?;
    let plan = &store.desktop.plans[0];
    let identity = &plan.steps[0].readings[0];
    let host = &plan.steps[1].readings[0];
    assert_eq!(identity.command, "cli.current_identity");
    let identity: Value = serde_json::from_str(&identity.output)?;
    assert!(identity["stdout"].as_str().unwrap().contains("uid="));
    if cfg!(target_os = "linux") {
        assert_eq!(host.command, "cli.process_identity");
        assert_eq!(host.arguments["pid"], std::process::id().to_string());
        let output: Value = serde_json::from_str(&host.output)?;
        let report: Value = serde_json::from_str(output["stdout"].as_str().unwrap())?;
        assert_eq!(report["pid"], std::process::id());
    } else {
        assert_eq!(host.command, "cli.system_load");
        assert!(host.output.contains("load average"));
    }
    assert_eq!(plan.steps[1].result.as_deref(), Some(host.output.as_str()));
    Ok(())
}

#[test]
fn background_plans_take_turns_even_when_a_worker_exits_early() -> Result<()> {
    use std::sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
    };

    #[derive(Clone)]
    struct Scheduled {
        order: mpsc::Sender<String>,
        panic_once: Arc<AtomicBool>,
    }
    impl Model for Scheduled {
        fn background(&self) -> Option<Box<dyn Model>> {
            Some(Box::new(self.clone()))
        }
        fn round(
            &mut self,
            history: &[Value],
            _: &[Value],
            _: &str,
            _: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            let context: Value = serde_json::from_str(history[1]["content"].as_str().unwrap())?;
            let goal = context["goal"].as_str().unwrap();
            self.order.send(goal.into())?;
            assert!(
                goal != "計畫甲" || !self.panic_once.swap(false, Ordering::AcqRel),
                "模擬第一次背景工作中斷"
            );
            let product = if context["steps"].as_array().unwrap().is_empty() {
                json!({"steps":["驗收"]})
            } else {
                json!({"result":goal})
            };
            Ok(Round {
                text: product.to_string(),
                items: vec![],
            })
        }
    }

    let temp = tempfile::tempdir()?;
    let id = {
        let mut store = Store::open(temp.path())?;
        store.update(|d| {
            for goal in ["計畫甲", "計畫乙"] {
                d.plans
                    .push(Plan::new(goal, &d.current, &d.language, true)?);
            }
            Ok(d.plans[0].id.clone())
        })?
    };
    let (sender, receiver) = mpsc::channel();
    let (mut ui, service) = start_with_provider(temp.path(), false, |_| {
        Box::new(Scheduled {
            order: sender,
            panic_once: Arc::new(AtomicBool::new(true)),
        })
    })?;
    wait(&mut ui, b']', &format!("{id}\tdone\t1\t1"))?;
    stop(ui, service)?;
    let order: Vec<_> = receiver.try_iter().collect();
    assert_eq!(order, ["計畫甲", "計畫乙", "計畫甲", "計畫乙", "計畫甲"]);
    let store = Store::open(temp.path())?;
    assert!(store.desktop.plans.iter().all(|p| p.state == State::Done));
    assert_eq!(store.desktop.plans[0].rounds, 3);
    assert_eq!(store.desktop.plans[1].rounds, 2);
    Ok(())
}

#[test]
fn interrupted_final_model_round_resumes_after_reopen() -> Result<()> {
    use agenticos::plans::{Reading, Step};

    let temp = tempfile::tempdir()?;
    let initial_generation = Store::open(temp.path())?.update(|desktop| {
        let mut plan = Plan::new("恢復最後一回合", &desktop.current, "zh-TW", true)?;
        plan.state = State::Running;
        plan.rounds = 19;
        plan.steps = vec![
            Step {
                title: "核對設備".into(),
                readings: vec![],
                result: Some("已核對設備清單".into()),
                checkpoint: None,
                verification: None,
            },
            Step {
                title: "整理報告".into(),
                readings: vec![Reading {
                    command: "metrics".into(),
                    path: String::new(),
                    arguments: Default::default(),
                    output: "已保存的實測讀值".into(),
                }],
                result: None,
                checkpoint: Some(Checkpoint::new("已整理初稿", "整合實測讀值")?),
                verification: None,
            },
        ];
        // 模擬派送後、模型結果尚未提交時的服務中斷。
        assert!(plan.begin());
        let generation = plan.generation;
        desktop.plans.push(plan);
        Ok(generation)
    })?;
    let (mut ui, service) = start(temp.path(), false)?;
    loop {
        let Frame(kind, row) = read_frame(&mut ui)?;
        if kind == b']' && (row.contains("\tdone\t") || row.contains("\tpaused\t")) {
            break;
        }
    }
    stop(ui, service)?;
    let store = Store::open(temp.path())?;
    let plan = &store.desktop.plans[0];
    assert_eq!(plan.state, State::Done, "{}", plan.note);
    assert_eq!(plan.rounds, 20);
    assert!(plan.generation > initial_generation);
    assert_eq!(plan.steps[1].result.as_deref(), Some("已整合實測讀值"));
    assert_eq!(plan.steps[1].readings.len(), 1);
    assert!(plan.steps[1].checkpoint.is_none());
    assert!(
        serde_json::to_value(plan)?
            .get("model_round_pending")
            .is_none()
    );
    Ok(())
}

#[test]
fn pending_host_read_executes_after_reopen() -> Result<()> {
    use agenticos::plans::Inspection;
    let temp = tempfile::tempdir()?;
    {
        let mut store = Store::open(temp.path())?;
        store.update(|desktop| {
            let mut plan = Plan::new("驗證背景主機診斷", &desktop.current, "zh-TW", true)?;
            let id = plan.id.clone();
            assert!(plan.begin());
            let generation = plan.generation;
            desktop.plans.push(plan);
            apply(
                desktop,
                &id,
                generation,
                Ok(Product::Outline(vec![
                    "讀取主機身分".into(),
                    "讀取主機診斷".into(),
                ])),
            )?;
            assert!(desktop.plans[0].begin());
            let generation = desktop.plans[0].generation;
            let request: Inspection = serde_json::from_value(
                json!({"target":"host","name":"current_identity","arguments":{}}),
            )?;
            apply(desktop, &id, generation, Ok(Product::Inspect(request)))
        })?;
    }
    let (mut ui, service) = start(temp.path(), false)?;
    wait(&mut ui, b']', "\tdone\t2\t2")?;
    stop(ui, service)?;
    let store = Store::open(temp.path())?;
    let plan = &store.desktop.plans[0];
    assert_eq!(plan.rounds, 5);
    assert_eq!(plan.steps[0].readings.len(), 1);
    assert_eq!(plan.steps[0].readings[0].command, "cli.current_identity");
    assert!(plan.steps[0].readings[0].output.contains("uid="));
    Ok(())
}

#[derive(Clone)]
struct BatchDiagnostics(usize);

impl BatchDiagnostics {
    fn requests() -> Vec<(&'static str, Value)> {
        let mut requests = vec![
            ("current_identity", json!({})),
            ("system_load", json!({})),
            ("filesystem_usage", json!({})),
        ];
        if cfg!(target_os = "linux") {
            requests.push((
                "process_identity",
                json!({"pid":std::process::id().to_string()}),
            ));
        }
        requests
    }
}

impl Model for BatchDiagnostics {
    fn background(&self) -> Option<Box<dyn Model>> {
        Some(Box::new(self.clone()))
    }

    fn round(
        &mut self,
        history: &[Value],
        _: &[Value],
        _: &str,
        _: &mut dyn FnMut(&str) -> Result<()>,
    ) -> Result<Round> {
        let data: Value = serde_json::from_str(history[1]["content"].as_str().unwrap())?;
        let Some(readings) = data["steps"][0]["readings"].as_array() else {
            return Ok(Round {
                text: json!({"steps":["核對主機狀態"]}).to_string(),
                items: vec![],
            });
        };
        let requests = Self::requests();
        for (reading, (name, args)) in readings.iter().zip(&requests) {
            assert_eq!(reading["command"], format!("cli.{name}"));
            assert_eq!(&reading["arguments"], args);
            let output: Value = serde_json::from_str(reading["output"].as_str().unwrap())?;
            assert_eq!(output["exit_code"], 0);
            assert!(!output["stdout"].as_str().unwrap().is_empty());
        }
        if readings.len() == requests.len() {
            return Ok(Round {
                text: json!({"result":"已核對主機診斷。"}).to_string(),
                items: vec![],
            });
        }
        assert_eq!(data["max_host_diagnostics"], 4);
        let items = requests
            .into_iter()
            .enumerate()
            .skip(readings.len())
            .take(self.0)
            .map(|(i, (name, args))| {
                json!({"type":"function_call","namespace":"cli","name":name,
                       "call_id":format!("host-reading-{i}"),"arguments":args.to_string()})
            })
            .collect();
        Ok(Round {
            text: String::new(),
            items,
        })
    }
}

#[test]
fn background_host_batch_reduces_model_rounds() -> Result<()> {
    let count = BatchDiagnostics::requests().len();
    for (batch_size, expected_rounds) in [(1, count + 2), (4, 3)] {
        let temp = tempfile::tempdir()?;
        let (mut ui, service) = start_with_provider(temp.path(), false, |_| {
            Box::new(BatchDiagnostics(batch_size))
        })?;
        write_frame(&mut ui, b'Q', "/task 核對主機診斷")?;
        if batch_size > 1 {
            for received in 0..=count {
                wait(&mut ui, 0x15, &format!("\t{received}\t{count}"))?;
            }
        }
        wait(&mut ui, b']', "\tdone\t1\t1")?;
        stop(ui, service)?;
        let store = Store::open(temp.path())?;
        let plan = &store.desktop.plans[0];
        assert_eq!(usize::from(plan.rounds), expected_rounds);
        assert_eq!(plan.steps[0].readings.len(), count);
        println!("主機診斷 {count} 項，每回合容納 {batch_size} 項，模型回合 {expected_rounds}");
    }
    Ok(())
}

#[test]
fn saved_host_batch_resumes_and_rejects_reordered_results() -> Result<()> {
    verify_saved_batch_resume(false)
}

#[test]
fn manually_paused_batch_resumes_only_unfinished_samples_after_reopen() -> Result<()> {
    verify_saved_batch_resume(true)
}

fn verify_saved_batch_resume(paused: bool) -> Result<()> {
    use agenticos::plans::{Inspection, Reading, record_host_sample};
    let temp = tempfile::tempdir()?;
    let requests = BatchDiagnostics::requests();
    let saved = json!({"exit_code":0,"stdout":"已保存的第二項讀值"}).to_string();
    let id = {
        let mut store = Store::open(temp.path())?;
        store.update(|desktop| {
            let mut plan = Plan::new("恢復同一批主機診斷", &desktop.current, "zh-TW", true)?;
            let id = plan.id.clone();
            assert!(plan.begin());
            let generation = plan.generation;
            desktop.plans.push(plan);
            apply(
                desktop,
                &id,
                generation,
                Ok(Product::Outline(vec!["核對主機狀態".into()])),
            )?;
            assert!(desktop.plans[0].begin());
            let generation = desktop.plans[0].generation;
            let calls: Vec<_> = requests
                .iter()
                .map(|(name, args)| json!({"name":name,"arguments":args}))
                .collect();
            let checkpoint: Inspection =
                serde_json::from_value(json!({"target":"host_batch","calls":calls}))?;
            apply(desktop, &id, generation, Ok(Product::Inspect(checkpoint)))?;
            let wrong: Vec<_> = requests
                .iter()
                .rev()
                .map(|(name, args)| {
                    Ok(Reading {
                        command: format!("cli.{name}"),
                        path: String::new(),
                        arguments: serde_json::from_value(args.clone())?,
                        output: "不同順序的讀值".into(),
                    })
                })
                .collect::<Result<_>>()?;
            assert_eq!(
                apply(desktop, &id, generation, Ok(Product::ObservedBatch(wrong)))
                    .unwrap_err()
                    .to_string(),
                "invalid_inspection_result"
            );
            assert!(desktop.plans[0].steps[0].readings.is_empty());
            let second = Reading {
                command: format!("cli.{}", requests[1].0),
                path: String::new(),
                arguments: serde_json::from_value(requests[1].1.clone())?,
                output: saved.clone(),
            };
            assert_eq!(
                record_host_sample(desktop, &id, generation, 0, second.clone())
                    .unwrap_err()
                    .to_string(),
                "invalid_inspection_result"
            );
            assert_eq!(
                record_host_sample(desktop, &id, generation, 1, second.clone())?,
                Some((1, requests.len()))
            );
            assert_eq!(
                record_host_sample(desktop, &id, generation, 1, second)?,
                None
            );
            if paused {
                desktop.plans[0].command("pause")?;
            }
            Ok(id)
        })?
    };
    let restored = Store::open(temp.path())?;
    let snapshot = serde_json::to_value(&restored.desktop.plans[0])?;
    assert_eq!(snapshot["inspection"]["readings"][1]["output"], saved);
    assert!(snapshot["inspection"]["readings"][0].is_null());
    assert!(restored.desktop.plans[0].steps[0].readings.is_empty());
    drop(restored);
    let (mut ui, service) =
        start_with_provider(temp.path(), false, |_| Box::new(BatchDiagnostics(4)))?;
    let mut live_reference = None;
    if paused {
        write_frame(&mut ui, b'{', &format!("select\t{id}"))?;
        wait(&mut ui, b'=', &format!("{id}\tpaused\t"))?;
        let frame = wait(&mut ui, 0x15, &format!("{id}\t1\t{}", requests.len()))?;
        assert_eq!(frame, format!("{id}\t1\t{}", requests.len()));
        write_frame(&mut ui, 0x17, &format!("1\t{id}\t0\t0\t0"))?;
        assert_eq!(
            wait(&mut ui, 0x17, "1\tl\n")?,
            "1\tl\nr\tcli.system_load\n"
        );
        write_frame(&mut ui, 0x17, &format!("2\t{id}\t0\t1\t0"))?;
        assert!(wait(&mut ui, 0x17, "2\tp\t0\t1\n")?.ends_with(&saved));
        write_frame(&mut ui, 0x17, &format!("3\t{id}\t0\tlist\t0"))?;
        let list = wait(&mut ui, 0x17, "3\tL\n")?;
        let lines: Vec<_> = list.lines().skip(1).collect();
        assert_eq!(lines.len(), requests.len());
        assert_eq!(lines[0], "p\t-\tcli.current_identity");
        let reference = lines[1].strip_prefix("r\t").unwrap()
            .strip_suffix("\tcli.system_load").unwrap();
        assert!(reference.starts_with('r') && reference.len() == 65);
        assert_eq!(lines[2], "p\t-\tcli.filesystem_usage");
        live_reference = Some(reference.to_owned());
        write_frame(&mut ui, b'{', &format!("run\t{id}"))?;
    }
    wait(&mut ui, b']', "\tdone\t1\t1")?;
    if let Some(reference) = live_reference {
        write_frame(&mut ui, 0x17, &format!("4\t{id}\t0\t{reference}\t0"))?;
        assert!(wait(&mut ui, 0x17, "4\tp\t0\t1\n")?.ends_with(&saved));
    }
    stop(ui, service)?;
    let store = Store::open(temp.path())?;
    let plan = &store.desktop.plans[0];
    assert_eq!(plan.rounds, 3, "重啟後只需一次模型回合整理同一批結果");
    assert_eq!(plan.steps[0].readings.len(), requests.len());
    assert_eq!(
        plan.steps[0].readings[1].output, saved,
        "第二項已有存檔，恢復時不能再取樣"
    );
    assert!(serde_json::to_value(plan)?["inspection"].is_null());
    Ok(())
}

#[test]
fn pause_and_cancel_keep_received_samples_and_reject_late_samples() -> Result<()> {
    use agenticos::plans::{Inspection, Reading, record_host_sample};
    let temp = tempfile::tempdir()?;
    let requests = BatchDiagnostics::requests();
    for (command, state) in [("pause", State::Paused), ("cancel", State::Cancelled)] {
        let mut store = Store::open(temp.path())?;
        store.update(|desktop| {
            let mut plan = Plan::new("保存已回傳的診斷", &desktop.current, "zh-TW", true)?;
            let id = plan.id.clone();
            assert!(plan.begin());
            let generation = plan.generation;
            desktop.plans.push(plan);
            apply(
                desktop,
                &id,
                generation,
                Ok(Product::Outline(vec!["核對主機".into()])),
            )?;
            let plan = desktop.plans.last_mut().unwrap();
            assert!(plan.begin());
            let generation = plan.generation;
            let calls: Vec<_> = requests
                .iter()
                .map(|(name, args)| json!({"name":name,"arguments":args}))
                .collect();
            let inspection: Inspection =
                serde_json::from_value(json!({"target":"host_batch","calls":calls}))?;
            apply(desktop, &id, generation, Ok(Product::Inspect(inspection)))?;
            let reading = |index: usize| -> Result<Reading> {
                Ok(Reading {
                    command: format!("cli.{}", requests[index].0),
                    path: String::new(),
                    arguments: serde_json::from_value(requests[index].1.clone())?,
                    output: json!({"exit_code":0,"stdout":format!("讀值 {index}")}).to_string(),
                })
            };
            for (received, index) in [2, 1].into_iter().enumerate() {
                assert_eq!(
                    record_host_sample(desktop, &id, generation, index, reading(index)?)?,
                    Some((received + 1, requests.len()))
                );
            }
            desktop.plans.last_mut().unwrap().command(command)?;
            assert!(record_host_sample(desktop, &id, generation, 0, reading(0)?)?.is_none());
            Ok(())
        })?;
        drop(store);
        let reopened = Store::open(temp.path())?;
        let plan = reopened.desktop.plans.last().unwrap();
        assert_eq!(plan.state, state);
        if state == State::Paused {
            assert!(plan.steps[0].readings.is_empty());
            let inspection = serde_json::to_value(plan)?["inspection"].clone();
            assert!(inspection["readings"][0].is_null());
            for index in [1, 2] {
                assert!(inspection["readings"][index]["output"]
                    .as_str()
                    .unwrap()
                    .contains(&format!("讀值 {index}")));
            }
        } else {
            assert_eq!(plan.steps[0].readings.len(), 2);
            assert!(plan.steps[0].readings[0].output.contains("讀值 1"));
            assert!(plan.steps[0].readings[1].output.contains("讀值 2"));
            assert!(serde_json::to_value(plan)?["inspection"].is_null());
        }
    }
    Ok(())
}

#[test]
fn background_diagnostic_with_extra_arguments_never_runs() -> Result<()> {
    let temp = tempfile::tempdir()?;
    let (mut ui, service) = start(temp.path(), false)?;
    write_frame(&mut ui, b'Q', "/task 拒絕錯誤診斷")?;
    wait(&mut ui, b']', "\tpaused\t0\t2")?;
    stop(ui, service)?;

    let store = Store::open(temp.path())?;
    let plan = &store.desktop.plans[0];
    assert_eq!(plan.note, "host_diagnostic_invalid");
    let diagnostic = &serde_json::to_value(plan)?["host_diagnostic_issue"];
    assert_eq!(diagnostic["code"], "invalid_arguments");
    assert_eq!(diagnostic["call"], 1);
    assert!(!diagnostic.to_string().contains("root"));
    assert!(plan.steps[0].readings.is_empty());
    assert!(plan.steps[0].result.is_none());
    Ok(())
}

#[test]
fn background_task_survives_disconnect_and_resumes_at_checkpoint() -> Result<()> {
    let temp = tempfile::tempdir()?;
    let (mut ui, service) = start(temp.path(), false)?;
    write_frame(&mut ui, b'Q', "/plan 驗證機型並撰寫簡短報告")?;
    let id = wait(&mut ui, b']', "\tready\t")?
        .split('\t')
        .next()
        .unwrap()
        .to_owned();
    write_frame(&mut ui, b'{', &format!("run\t{id}"))?;
    wait(&mut ui, b']', "\trunning\t")?;
    write_frame(&mut ui, b'g', "")?;
    wait(&mut ui, b'g', "\t")?;
    wait(&mut ui, b']', "\trunning\t1\t2")?;
    stop(ui, service)?;
    let (mut ui, service) = start(temp.path(), false)?;
    wait(&mut ui, b']', "\tdone\t2\t2")?;
    write_frame(&mut ui, b'{', &format!("result\t{id}\t1"))?;
    assert!(wait(&mut ui, b'%', agenticos::machine::Arch::native().name())?.contains("實測架構"));
    stop(ui, service)?;
    let s = Store::open(temp.path())?;
    assert_eq!(s.desktop.plans[0].completed(), 2);
    Ok(())
}

#[test]
fn partial_work_is_visible_and_resumes_after_reopening_the_service() -> Result<()> {
    let temp = tempfile::tempdir()?;
    let (mut ui, service) = start(temp.path(), false)?;
    write_frame(&mut ui, b'Q', "/task 分段整理驗收報告")?;
    let id = wait(&mut ui, b']', "\tpaused\t0\t1")?
        .split('\t')
        .next()
        .unwrap()
        .to_owned();
    wait(&mut ui, b'~', "需要報告標題。")?;
    stop(ui, service)?;

    let snapshot: Value =
        serde_json::from_slice(&std::fs::read(temp.path().join("desktop.json"))?)?;
    let paused = &snapshot["Plans"][0];
    assert_eq!(paused["rounds"], 3);
    assert_eq!(paused["wait_reason"], "需要報告標題。");
    assert_eq!(
        paused["steps"][0]["checkpoint"]["progress"],
        "設備清單及驗收條件已整理。"
    );
    assert!(paused["steps"][0]["result"].is_null());

    let (mut ui, service) = start(temp.path(), false)?;
    write_frame(&mut ui, b'{', &format!("result\t{id}\t0"))?;
    let preview = wait(&mut ui, b'%', "設備清單及驗收條件已整理。")?;
    assert!(preview.contains("等候使用者提供報告標題。"));
    write_frame(&mut ui, b'{', &format!("feedback\t{id}\t硬體驗收"))?;
    write_frame(&mut ui, b'{', &format!("run\t{id}"))?;
    wait(&mut ui, b']', "\tdone\t1\t1")?;
    write_frame(&mut ui, b'{', &format!("result\t{id}\t0"))?;
    assert_eq!(
        wait(&mut ui, b'%', "硬體驗收")?,
        "硬體驗收\n設備清單及驗收條件已整理。"
    );
    stop(ui, service)?;
    let store = Store::open(temp.path())?;
    let plan = &store.desktop.plans[0];
    assert_eq!(plan.rounds, 4);
    assert!(plan.steps[0].checkpoint.is_none());
    assert!(serde_json::to_value(plan)?.get("wait_reason").is_none());
    Ok(())
}

#[test]
fn a_user_can_extend_an_exhausted_round_budget_without_restarting_work() -> Result<()> {
    const BUDGET: u8 = 0x1a;
    let temp = tempfile::tempdir()?;
    let (mut ui, service) = start(temp.path(), false)?;
    write_frame(&mut ui, b'{', "create\t跨回合預算接續")?;
    let detail = wait(&mut ui, b'=', "\tready\t0\t1\t跨回合預算接續")?;
    let id = detail.split('\t').next().unwrap().to_owned();
    assert_eq!(wait(&mut ui, BUDGET, &id)?, format!("{id}\t20\t2\t100\t1"));
    write_frame(&mut ui, b'{', &format!("budget\t{id}\t1\t3"))?;
    assert_eq!(wait(&mut ui, BUDGET, &format!("s\t{id}\t1"))?, format!("s\t{id}\t1"));
    write_frame(&mut ui, b'{', &format!("run\t{id}"))?;
    wait(&mut ui, b'~', "round_limit")?;
    assert_eq!(wait(&mut ui, BUDGET, &id)?, format!("{id}\t3\t4\t100\t0"));

    for (nonce, rejected) in [(2, 3), (3, 101)] {
        write_frame(&mut ui, b'{', &format!("budget\t{id}\t{nonce}\t{rejected}"))?;
        wait(&mut ui, BUDGET, &format!("e\t{id}\t{nonce}"))?;
    }
    write_frame(&mut ui, b'{', &format!("budget\t{id}\t4\t4"))?;
    assert_eq!(wait(&mut ui, b'=', "\tpaused\t0\t3\t")?, format!("{id}\tpaused\t0\t3\t跨回合預算接續"));
    wait(&mut ui, BUDGET, &format!("s\t{id}\t4"))?;
    stop(ui, service)?;

    let (mut ui, service) = start(temp.path(), false)?;
    write_frame(&mut ui, b'{', &format!("select\t{id}"))?;
    assert_eq!(wait(&mut ui, BUDGET, &id)?, format!("{id}\t4\t4\t100\t1"));
    write_frame(&mut ui, b'{', &format!("run\t{id}"))?;
    wait(&mut ui, b'=', "\tdone\t1\t4\t")?;
    stop(ui, service)?;
    let store = Store::open(temp.path())?;
    let plan = &store.desktop.plans[0];
    assert_eq!((plan.state, plan.rounds, plan.round_limit()), (State::Done, 4, 4));
    assert_eq!(plan.steps[0].readings.len(), 1);
    assert!(plan.steps[0].result.as_deref().unwrap().contains("沿用讀值"));
    assert!(agenticos::plans::report::render(plan,"zh-TW")?.contains("回合 · 4 / 4"));
    Ok(())
}

#[test]
fn running_partial_step_continues_automatically_after_reopening() -> Result<()> {
    let temp = tempfile::tempdir()?;
    {
        let mut store = Store::open(temp.path())?;
        store.update(|desktop| {
            let mut plan = Plan::new("分段整理驗收報告", &desktop.current, "zh-TW", true)?;
            let id = plan.id.clone();
            assert!(plan.begin());
            let generation = plan.generation;
            desktop.plans.push(plan);
            apply(
                desktop,
                &id,
                generation,
                Ok(Product::Outline(vec!["完成驗收報告".into()])),
            )?;
            assert!(desktop.plans[0].begin());
            let generation = desktop.plans[0].generation;
            apply(
                desktop,
                &id,
                generation,
                Ok(Product::Checkpoint {
                    checkpoint: Checkpoint::new("已核對兩項設備清單。", "整理驗收條件。")?,
                    wait: None,
                }),
            )
        })?;
    }

    let (mut ui, service) = start(temp.path(), false)?;
    wait(&mut ui, b']', "\tpaused\t0\t1")?;
    stop(ui, service)?;
    let store = Store::open(temp.path())?;
    let plan = &store.desktop.plans[0];
    assert_eq!(plan.rounds, 3);
    assert_eq!(plan.completed(), 0);
    assert_eq!(plan.note, "需要報告標題。");
    Ok(())
}

#[test]
fn repeating_a_checkpoint_only_with_a_new_intention_does_not_advance_the_step() -> Result<()> {
    let mut desktop = agenticos::store::Desktop::default();
    let plan = Plan::new("測試空轉", "1", "zh-TW", true)?;
    let id = plan.id.clone();
    desktop.plans.push(plan);
    assert!(desktop.plans[0].begin());
    let generation = desktop.plans[0].generation;
    apply(
        &mut desktop,
        &id,
        generation,
        Ok(Product::Outline(vec!["整理報告".into()])),
    )?;

    for (progress, next) in [
        ("已完成 第一部分", "整理第二部分"),
        ("已完成\n 第一部分", "先看第三部分"),
        ("已完成   第一部分", "再次調整順序"),
    ] {
        assert!(desktop.plans[0].begin());
        let generation = desktop.plans[0].generation;
        apply(
            &mut desktop,
            &id,
            generation,
            Ok(Product::Checkpoint {
                checkpoint: Checkpoint::new(progress, next)?,
                wait: None,
            }),
        )?;
    }
    let plan = &desktop.plans[0];
    assert_eq!(plan.state, State::Paused);
    assert_eq!(plan.note, "no_progress");
    assert_eq!(plan.completed(), 0);
    assert_eq!(
        serde_json::to_value(&plan.steps[0])?["checkpoint"]["next"],
        "整理第二部分"
    );
    assert!(Checkpoint::new("", "下一步").is_err());
    assert!(Checkpoint::new("已有進度", &"重".repeat(350)).is_err());
    Ok(())
}

#[test]
fn model_checkpoint_or_evidence_cannot_double_as_another_outcome() -> Result<()> {
    struct Reply(Value);
    impl Model for Reply {
        fn round(
            &mut self,
            _: &[Value],
            _: &[Value],
            _: &str,
            _: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            Ok(Round {
                text: self.0.to_string(),
                items: vec![],
            })
        }
    }

    let mut desktop = agenticos::store::Desktop::default();
    let plan = Plan::new("驗證檢查點格式", "1", "zh-TW", true)?;
    let id = plan.id.clone();
    desktop.plans.push(plan);
    assert!(desktop.plans[0].begin());
    let generation = desktop.plans[0].generation;
    apply(
        &mut desktop,
        &id,
        generation,
        Ok(Product::Outline(vec!["整理階段成果".into()])),
    )?;
    desktop.plans[0].steps[0]
        .readings
        .push(agenticos::plans::Reading {
            command: "metrics".into(),
            path: String::new(),
            arguments: Default::default(),
            output: "臺灣🌊".into(),
        });

    let checkpoint = json!({"progress":"已整理初稿", "next":"核對資料"});
    let evidence = json!({"step":1,"reading":1,"offset":0});
    for reply in [
        json!({"checkpoint":checkpoint,"result":"已完成"}),
        json!({"checkpoint":checkpoint,"inspect":{"command":"metrics"}}),
        json!({"checkpoint":checkpoint,"app":{"id":"fixture"},"install":true}),
        json!({"checkpoint":checkpoint,"wait":false}),
        json!({"checkpoint":{"progress":4,"next":"核對資料"}}),
        json!({"evidence":evidence,"result":"已完成"}),
        json!({"evidence":evidence,"inspect":{"command":"metrics"}}),
        json!({"evidence":{"step":1,"reading":1,"offset":1}}),
        json!({"evidence":{"step":2,"reading":1,"offset":0}}),
        json!({"evidence":{"step":1,"reading":0,"offset":0}}),
    ] {
        assert!(agenticos::plans::work(&mut Reply(reply), &desktop.plans[0], json!({})).is_err());
    }
    Ok(())
}

#[test]
fn paused_or_cancelled_work_cannot_commit_a_stale_result() -> Result<()> {
    let mut d = agenticos::store::Desktop::default();
    let p = Plan::new("測試暫停", "1", "zh-TW", true)?;
    let id = p.id.clone();
    d.plans.push(p);
    d.plans[0].begin();
    let initial = d.plans[0].generation;
    apply(
        &mut d,
        &id,
        initial,
        Ok(Product::Outline(vec!["證據".into()])),
    )?;
    d.plans[0].rounds = 19;
    assert!(d.plans[0].begin());
    let generation = d.plans[0].generation;
    d.plans[0].command("pause")?;
    d.plans[0].command("run")?;
    assert!(d.plans[0].begin());
    let resumed_generation = d.plans[0].generation;
    assert_eq!(d.plans[0].rounds, 20);
    apply(
        &mut d,
        &id,
        generation,
        Ok(Product::Checkpoint {
            checkpoint: Checkpoint::new("晚到的部分成果", "接續整理")?,
            wait: None,
        }),
    )?;
    assert_eq!(d.plans[0].completed(), 0);
    assert!(d.plans[0].steps[0].checkpoint.is_none());
    d.plans[0].command("cancel")?;
    apply(
        &mut d,
        &id,
        resumed_generation,
        Ok(Product::Step {
            text: "重播".into(),
            app: None,
            evidence: Vec::new(),
        }),
    )?;
    assert_eq!(d.plans[0].state, State::Cancelled);
    assert_eq!(d.plans[0].completed(), 0);
    Ok(())
}

fn fixture_model_request(listener: &TcpListener) -> Result<(TcpStream, Value)> {
    fixture_model_request_before(listener, Instant::now() + Duration::from_secs(4))
}

fn fixture_model_request_before(
    listener: &TcpListener,
    until: Instant,
) -> Result<(TcpStream, Value)> {
    let mut stream = loop {
        match listener.accept() {
            Ok((stream, _)) => break stream,
            Err(e) if e.kind() == std::io::ErrorKind::WouldBlock && Instant::now() < until => {
                thread::sleep(Duration::from_millis(5));
            }
            Err(e) => return Err(e.into()),
        }
    };
    stream.set_nonblocking(false)?;
    stream.set_read_timeout(Some(Duration::from_secs(4)))?;
    stream.set_write_timeout(Some(Duration::from_secs(4)))?;
    let mut read = BufReader::new(&mut stream);
    let mut line = String::new();
    read.read_line(&mut line)?;
    assert!(line.starts_with("POST /v1/responses "));
    let mut bytes = None;
    loop {
        line.clear();
        ensure!(read.read_line(&mut line)? > 0, "模型請求缺少 HTTP 標頭結尾");
        if line == "\r\n" {
            break;
        }
        if let Some((name, value)) = line.split_once(':')
            && name.eq_ignore_ascii_case("content-length")
        {
            bytes = Some(value.trim().parse::<usize>()?);
        }
    }
    let mut body = vec![0; bytes.expect("Responses 請求需帶完整 JSON")];
    read.read_exact(&mut body)?;
    let body: Value = serde_json::from_slice(&body)?;
    assert_eq!(body["model"], "fixture");
    Ok((stream, body))
}

fn fixture_model_reply(mut stream: TcpStream, reply: Value) -> Result<()> {
    let item = json!({"type":"response.output_text.delta","delta":reply.to_string()});
    let body = format!(
        "data: {item}\n\ndata: {{\"type\":\"response.completed\",\"response\":{{\"output\":[]}}}}\n\n"
    );
    write!(
        stream,
        "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}",
        body.len()
    )?;
    Ok(())
}

#[test]
fn a_deferred_provider_retry_survives_restart_and_releases_the_worker() -> Result<()> {
    use agenticos::plans::{Reading, Step};

    let root = tempfile::tempdir()?;
    let (retry_id, other_id) = Store::open(root.path())?.update(|d| {
        for goal in ["整理驗收報告", "盤點工具"] {
            let mut plan = Plan::new(goal, &d.current, "zh-TW", true)?;
            plan.state = State::Running;
            plan.steps.push(Step {
                title: "完成報告".into(),
                readings: vec![Reading {
                    command: "metrics".into(),
                    path: String::new(),
                    arguments: Default::default(),
                    output: "保存的量測資料".into(),
                }],
                result: None,
                checkpoint: Some(Checkpoint::new("大綱已完成", "填入量測資料")?),
                verification: None,
            });
            d.plans.push(plan);
        }
        d.plans[0].rounds = 19;
        Ok((d.plans[0].id.clone(), d.plans[1].id.clone()))
    })?;

    let listener = TcpListener::bind("127.0.0.1:0")?;
    listener.set_nonblocking(true)?;
    let endpoint = format!("http://{}/v1", listener.local_addr()?);
    let server = thread::spawn(move || -> Result<()> {
        let context = |body: &Value| -> Result<Value> {
            Ok(serde_json::from_str(
                body["input"][1]["content"].as_str().unwrap(),
            )?)
        };
        let (mut socket, body) = fixture_model_request(&listener)?;
        let initial = context(&body)?;
        assert_eq!(initial["goal"], "整理驗收報告");
        assert_eq!(initial["round"], 20);
        let limited_at = Instant::now();
        let payload = r#"{"error":{"code":"rate_limit_exceeded"}}"#;
        write!(
            socket,
            "HTTP/1.1 429 Too Many Requests\r\nRetry-After: 6\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{payload}",
            payload.len()
        )?;
        drop(socket);

        let (socket, body) = fixture_model_request(&listener)?;
        assert_eq!(context(&body)?["goal"], "盤點工具");
        fixture_model_reply(socket, json!({"result":"已盤點工具"}))?;

        let (socket, body) =
            fixture_model_request_before(&listener, limited_at + Duration::from_secs(10))?;
        assert!(limited_at.elapsed() >= Duration::from_millis(5990));
        let resumed = context(&body)?;
        assert_eq!(resumed["goal"], initial["goal"]);
        assert_eq!(resumed["round"], initial["round"]);
        assert_eq!(resumed["steps"], initial["steps"]);
        fixture_model_reply(socket, json!({"result":"已由保存的量測資料完成報告"}))
    });
    let provider = |api: &Api| {
        Box::new(Responses::new(
            api.client.clone(),
            &endpoint,
            "local-test-key".into(),
            "fixture".into(),
        )) as Box<dyn Model>
    };
    let (mut ui, service) = start_with_provider(root.path(), false, provider)?;
    let retry_prefix = format!("{retry_id}\t");
    let wait_frame = wait(&mut ui, 0x16, &retry_prefix)?;
    wait(&mut ui, b']', &format!("{other_id}\tdone\t1\t1"))?;
    stop(ui, service)?;
    {
        let store = Store::open(root.path())?;
        let pending = serde_json::to_value(&store.desktop.plans[0])?;
        assert_eq!(pending["rounds"], 20);
        assert_eq!(pending["model_round_pending"], true);
        assert_eq!(pending["provider_retry"]["attempts"], 1);
        assert!(
            pending["provider_retry"]["at_ms"].as_i64().unwrap()
                > chrono::Utc::now().timestamp_millis()
        );
    }
    let (mut ui, service) = start_with_provider(root.path(), false, provider)?;
    ui.set_read_timeout(Some(Duration::from_secs(10)))?;
    write_frame(&mut ui, b'{', &format!("select\t{retry_id}"))?;
    assert_eq!(wait(&mut ui, 0x16, &retry_prefix)?, wait_frame);
    wait(&mut ui, b']', &format!("{retry_id}\tdone\t1\t1"))?;
    stop(ui, service)?;
    server.join().unwrap()?;
    let store = Store::open(root.path())?;
    let plan = &store.desktop.plans[0];
    assert_eq!(plan.rounds, 20);
    assert_eq!(
        plan.steps[0].result.as_deref(),
        Some("已由保存的量測資料完成報告")
    );
    assert!(serde_json::to_value(plan)?.get("provider_retry").is_none());
    Ok(())
}

#[test]
fn a_background_plan_recovers_original_evidence_after_a_context_limit_and_reopen() -> Result<()> {
    use agenticos::plans::{Reading, Step};

    let root = tempfile::tempdir()?;
    let reading = format!("{}原始讀值尾端", "臺灣🌊".repeat(570));
    let result = format!("{}原始成果尾端", "設備已驗證。".repeat(350));
    {
        let mut store = Store::open(root.path())?;
        store.update(|desktop| {
            let mut plan = Plan::new("續讀已保存的驗收資料", &desktop.current, "zh-TW", true)?;
            plan.feedback = "保留原有驗收條件".into();
            plan.state = State::Running;
            plan.steps = vec![
                Step {
                    title: "已完成設備盤點".into(),
                    readings: vec![Reading {
                        command: "metrics".into(),
                        path: String::new(),
                        arguments: Default::default(),
                        output: reading.clone(),
                    }],
                    result: Some(result.clone()),
                    checkpoint: None,
                    verification: None,
                },
                Step {
                    title: "整理驗收報告".into(),
                    readings: vec![],
                    result: None,
                    checkpoint: Some(Checkpoint::new("已整理報告大綱", "核對原始證據")?),
                    verification: None,
                },
            ];
            desktop.plans.push(plan);
            Ok(())
        })?;
    }

    let listener = TcpListener::bind("127.0.0.1:0")?;
    listener.set_nonblocking(true)?;
    let endpoint = format!("http://{}/v1", listener.local_addr()?);
    let (page_ready, first_page_received) = mpsc::channel();
    let expected_reading = reading.clone();
    let expected_result = result.clone();
    let server = thread::spawn(move || -> Result<()> {
        let request = || -> Result<(TcpStream, Value, usize)> {
            let (socket, body) = fixture_model_request(&listener)?;
            let content = body["input"][1]["content"].as_str().unwrap();
            let context: Value = serde_json::from_str(content)?;
            assert_eq!(context["step"], 2);
            assert_eq!(
                context["steps"][1]["checkpoint"]["progress"],
                "已整理報告大綱"
            );
            assert_eq!(context["user_clarification"], "保留原有驗收條件");
            Ok((socket, context, content.len()))
        };
        let (mut socket, normal, before) = request()?;
        let preview = &normal["steps"][0]["readings"][0];
        assert_eq!(preview["total_bytes"], expected_reading.len());
        assert!(preview["output"].as_str().unwrap().len() > 1000);
        let error = r#"{"error":{"code":"context_length_exceeded"}}"#;
        write!(
            socket,
            "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{error}",
            error.len()
        )?;
        drop(socket);

        let (socket, compact, after) = request()?;
        assert!(after * 2 < before);
        assert_eq!(compact["steps"][0]["readings"][0]["output"], "");
        assert_eq!(
            compact["steps"][0]["result_total_bytes"],
            expected_result.len()
        );
        println!("背景計畫上下文 JSON {before} → {after} 位元組");
        fixture_model_reply(
            socket,
            json!({"evidence":{"step":1,"reading":1,"offset":0}}),
        )?;

        let (mut socket, before_reopen, _) = request()?;
        let first = &before_reopen["evidence_page"];
        let next = first["next_offset"].as_u64().unwrap() as usize;
        assert_eq!(first["chunk"], &expected_reading[..next]);
        assert!(expected_reading.is_char_boundary(next));
        page_ready.send(())?;
        let mut byte = [0];
        ensure!(socket.read(&mut byte)? == 0, "背景計畫重啟前的請求仍開著");

        let (socket, after_reopen, _) = request()?;
        assert_eq!(after_reopen["evidence_page"], *first);
        assert_eq!(after_reopen["steps"][0]["readings"][0]["output"], "");
        fixture_model_reply(
            socket,
            json!({"evidence":{"step":1,"reading":1,"offset":next}}),
        )?;

        let (socket, following, _) = request()?;
        assert_eq!(
            following["evidence_page"]["chunk"],
            &expected_reading[next..]
        );
        assert!(following["evidence_page"]["next_offset"].is_null());
        let end_marker = "原始成果尾端";
        let offset = expected_result.len() - end_marker.len();
        fixture_model_reply(
            socket,
            json!({"evidence":{"step":1,"reading":0,"offset":offset}}),
        )?;

        let (socket, final_context, _) = request()?;
        assert_eq!(final_context["evidence_page"]["chunk"], end_marker);
        fixture_model_reply(socket, json!({"result":"已核對原始讀值與已完成成果"}))
    });
    let provider = |api: &Api| {
        Box::new(Responses::new(
            api.client.clone(),
            &endpoint,
            "local-test-key".into(),
            "fixture".into(),
        )) as Box<dyn Model>
    };
    let (ui, service) = start_with_provider(root.path(), false, provider)?;
    first_page_received.recv_timeout(Duration::from_secs(4))?;
    stop(ui, service)?;
    let stored: Value = serde_json::from_slice(&std::fs::read(root.path().join("desktop.json"))?)?;
    assert_eq!(stored["Plans"][0]["compact_context"], true);
    assert_eq!(stored["Plans"][0]["rounds"], 3);
    assert_eq!(stored["Plans"][0]["model_round_pending"], true);
    assert_eq!(
        stored["Plans"][0]["evidence_cursor"],
        json!({"step":1,"reading":1,"offset":0})
    );
    assert!(stored["Plans"][0].get("evidence_page").is_none());

    let (mut ui, service) = start_with_provider(root.path(), false, provider)?;
    wait(&mut ui, b']', "\tdone\t2\t2")?;
    stop(ui, service)?;
    server.join().unwrap()?;
    let store = Store::open(root.path())?;
    let plan = &store.desktop.plans[0];
    assert_eq!(plan.rounds, 5, "重新讀取同一頁沿用中斷的模型回合");
    assert_eq!(plan.steps[0].readings[0].output, reading);
    assert_eq!(plan.steps[0].result.as_deref(), Some(result.as_str()));
    assert_eq!(
        plan.steps[1].result.as_deref(),
        Some("已核對原始讀值與已完成成果")
    );
    Ok(())
}

#[test]
fn stopping_a_plan_closes_its_model_request_and_releases_the_next_round() -> Result<()> {
    for (command, state, send_headers) in
        [("pause", "paused", false), ("cancel", "cancelled", true)]
    {
        let root = tempfile::tempdir()?;
        let listener = TcpListener::bind("127.0.0.1:0")?;
        listener.set_nonblocking(true)?;
        let endpoint = format!("http://{}/v1", listener.local_addr()?);
        let (waiting, ready) = mpsc::channel();
        let (closed, disconnected) = mpsc::channel();
        let server = thread::spawn(move || -> Result<()> {
            let (mut pending, _) = fixture_model_request(&listener)?;
            if send_headers {
                pending.write_all(
                    b"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nContent-Length: 8192\r\n\r\n: still processing\r\n\r\n",
                )?;
            }
            waiting.send(())?;
            let mut byte = [0];
            let read = loop {
                match pending.read(&mut byte) {
                    Err(error) if error.kind() == std::io::ErrorKind::Interrupted => continue,
                    Err(error) if error.kind() == std::io::ErrorKind::ConnectionReset => {
                        break Ok(0);
                    }
                    result => break result,
                }
            };
            let disconnected = matches!(read, Ok(0));
            closed.send(read)?;
            if !disconnected {
                return Ok(());
            }

            for reply in [
                json!({"steps":["產出驗收結果"]}),
                json!({"result":"新回合已完成"}),
            ] {
                let (stream, _) = fixture_model_request(&listener)?;
                fixture_model_reply(stream, reply)?;
            }
            Ok(())
        });
        let (mut ui, service) = start_with_provider(root.path(), false, move |api| {
            Box::new(Responses::new(
                api.client.clone(),
                &endpoint,
                "local-test-key".into(),
                "fixture".into(),
            ))
        })?;
        write_frame(&mut ui, b'Q', "/task 取消測試")?;
        let row = wait(&mut ui, b']', "\tdrafting\t")?;
        let id = row.split('\t').next().unwrap();
        ready
            .recv_timeout(Duration::from_secs(2))
            .with_context(|| format!("{command} 的模型請求未啟動"))?;
        let requested = Instant::now();
        write_frame(&mut ui, b'{', &format!("{command}\t{id}"))?;
        wait(&mut ui, b']', &format!("{id}\t{state}\t0\t0"))?;
        let read = disconnected
            .recv_timeout(Duration::from_secs(2))
            .with_context(|| format!("{command} 後模型連線未關閉"))??;
        ensure!(read == 0, "停止後模型連線仍開著");
        println!(
            "{command} 後模型連線於 {} ms 關閉",
            requested.elapsed().as_millis()
        );
        if command == "pause" {
            write_frame(&mut ui, b'{', &format!("run\t{id}"))?;
        } else {
            write_frame(&mut ui, b'Q', "/task 接續測試")?;
        }
        wait(&mut ui, b']', "\tdone\t1\t1")?;
        stop(ui, service)?;
        server.join().unwrap()?;
        let store = Store::open(root.path())?;
        let d = &store.desktop;
        assert_eq!(
            d.plans.last().unwrap().steps[0].result.as_deref(),
            Some("新回合已完成")
        );
        if command == "cancel" {
            assert_eq!(d.plans[0].state, State::Cancelled);
            assert!(d.plans[0].steps.is_empty());
        } else {
            assert_eq!(d.plans[0].state, State::Done);
            assert_eq!(d.plans[0].rounds, 2, "暫停後沿用尚未提交的回合");
        }
    }
    Ok(())
}

#[test]
#[ignore = "需於有 Wi-Fi 與 API 憑證的實機測試"]
fn live_plan_on_device() -> Result<()> {
    let temp = tempfile::tempdir()?;
    let (mut ui, s) = start(temp.path(), true)?;
    write_frame(
        &mut ui,
        b'Q',
        "/task Write a two-step checklist about this desktop. Exactly two steps: identify its reported CPU architecture, then write a one-line operator note containing P10-PLAN-OK. No external changes.",
    )?;
    let id = wait(&mut ui, b']', "\tdone\t")?
        .split('\t')
        .next()
        .unwrap()
        .to_owned();
    stop(ui, s)?;
    let store = Store::open(temp.path())?;
    let p = store.desktop.plans.iter().find(|p| p.id == id).unwrap();
    ensure!(
        p.completed() == 2
            && p.steps
                .iter()
                .any(|s| s.result.as_deref().unwrap_or("").contains("P10-PLAN-OK"))
    );
    println!(
        "實機背景計畫完成 {} 步，合計 {} 回合。",
        p.completed(),
        p.rounds
    );
    Ok(())
}

#[test]
#[ignore = "需在 Linux 裝置同一測試資料夾的重新開機前後各執行一次"]
fn device_reboot_checkpoint() -> Result<()> {
    use std::{env, fs};
    let path = std::path::PathBuf::from(env::var("AGENTICOS_REBOOT_STORE")?);
    let boot = fs::read_to_string("/proc/sys/kernel/random/boot_id")?;
    fs::create_dir_all(&path)?;
    let stage = path.join("previous-boot");
    let restoring = stage.exists();
    if restoring {
        ensure!(fs::read_to_string(&stage)? != boot, "裝置尚未重新開機");
    }
    let (mut ui, service) = start(&path, false)?;
    if restoring {
        wait(&mut ui, b']', "\tdone\t2\t2")?;
    } else {
        write_frame(&mut ui, b'Q', "/task 驗證重新開機後接續未完成的步驟")?;
        wait(&mut ui, b']', "\trunning\t1\t2")?;
    }
    stop(ui, service)?;
    let store = Store::open(&path)?;
    ensure!(store.desktop.plans.len() == 1);
    let p = &store.desktop.plans[0];
    if restoring {
        ensure!(p.completed() == 2 && p.state == State::Done);
        println!("重新開機後讀回檢查點，第二步已完成。");
    } else {
        ensure!(p.completed() == 1 && p.state == State::Running);
        fs::write(stage, boot)?;
        println!("第一步已落盤。");
    }
    Ok(())
}
