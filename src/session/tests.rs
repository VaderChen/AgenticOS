use super::*;
use crate::responses::Round;
use std::{cell::RefCell, fs, os::unix::net::UnixStream, time::Duration};

type SpeechLog = std::sync::Arc<std::sync::Mutex<Vec<(String, String)>>>;
struct Speech(SpeechLog);
impl Microphone for Speech {
    fn start(&mut self, language: &str) -> Result<()> {
        self.0
            .lock()
            .unwrap()
            .push(("capture".into(), language.into()));
        Ok(())
    }
    fn speak(&mut self, text: &str, language: &str, rate: u16) -> Result<()> {
        let mut events = self.0.lock().unwrap();
        if rate != 100 {
            events.push(("rate".into(), rate.to_string()));
        }
        events.push((language.into(), text.into()));
        Ok(())
    }
    fn stop(&mut self) -> Result<String> {
        Ok("語音測試".into())
    }
}
struct Echo(RefCell<Vec<usize>>);
impl Model for Echo {
    fn round(
        &mut self,
        input: &[Value],
        _: &[Value],
        language: &str,
        delta: &mut dyn FnMut(&str) -> Result<()>,
    ) -> Result<Round> {
        assert_eq!(language, "zh-TW");
        assert_eq!(self.0.get_mut().remove(0), input.len());
        delta("臨時答覆")?;
        Ok(Round {
            text: "臨時答覆".into(),
            items: vec![],
        })
    }
}

#[test]
fn web_game_uses_the_configured_model_without_creating_a_conversation() -> Result<()> {
    struct Player;
    impl Model for Player {
        fn background(&self) -> Option<Box<dyn Model>> {
            Some(Box::new(Self))
        }
        fn round(
            &mut self,
            input: &[Value],
            tools: &[Value],
            _: &str,
            _: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            assert!(tools.is_empty());
            assert_eq!(input.len(), 1);
            let prompt = input[0]["content"].as_str().unwrap();
            assert!(prompt.contains("19x19 Go"));
            assert!(prompt.contains("[1, 360, -1]"));
            Ok(Round {
                text: "360".into(),
                items: vec![],
            })
        }
    }
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    store.seed(std::path::Path::new("."))?;
    store.update(|desktop| desktop.install("games.go", true))?;
    let messages = store.desktop.active()?.messages.len();
    let (socket, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let (frames, received) = std::sync::mpsc::channel();
    std::thread::spawn(move || {
        while let Ok(frame) = crate::wire::read_frame(&mut peer) {
            if frame.0 == crate::wire::APP_GAME && frames.send(frame.1).is_err() {
                break;
            }
        }
    });
    let mut session = Session::new(
        store,
        Api::new()?,
        Wire::new(socket)?,
        Box::new(Speech(Default::default())),
    );
    session.provider = Some(("Test".into(), Box::new(Player)));
    session.handle(&Frame(b'L', "games.go".into()))?;
    assert_eq!(received.recv_timeout(Duration::from_secs(2))?, "+");
    let request = format!("29|1{}|1,360,-1", "0".repeat(360));
    session.handle(&Frame(crate::wire::APP_GAME, request.clone()))?;
    let wait = Instant::now() + Duration::from_secs(2);
    while session.game_reply.is_some() && Instant::now() < wait {
        std::thread::sleep(Duration::from_millis(5));
        session.game_tick()?;
    }
    assert_eq!(received.recv_timeout(Duration::from_secs(2))?, "29|360");
    assert_eq!(session.store.desktop.active()?.messages.len(), messages);
    session.store.update(|desktop| {
        desktop.apps.get_mut("games.go").unwrap().manifest.revision += 1;
        Ok(())
    })?;
    session.handle(&Frame(crate::wire::APP_GAME, request))?;
    assert!(session.game_reply.is_none());
    Ok(())
}

#[test]
fn app_catalog_filters_packages_and_retains_category_after_installing() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    store.seed(std::path::Path::new("."))?;
    store.update(|desktop| {
        let mut sample = apps::parse(include_str!("../../apps/notebook.aosapp"))?;
        assert_eq!(sample.category(), apps::Category::Productivity);
        sample.category = Some(apps::Category::Media);
        for index in 0..55 {
            sample.id = format!("studio.media-{index:02}");
            desktop.design(sample.clone())?;
        }
        Ok(())
    })?;
    let (socket, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(
        store,
        Api::new()?,
        Wire::new(socket)?,
        Box::new(Speech(Default::default())),
    );
    session.handle(&Frame(b'F', "C\t1\t4\t80\t6".into()))?;
    let response = wait_frame(&mut peer, |frame| frame.0 == b'f')?.1;
    assert!(response.starts_with("C\t1\t4\t49\t32\t55\n"));
    assert!(response.contains("studio.media-54\t0\t") && !response.contains("games."));
    session.handle(&Frame(b'F', "C\t2\t5\t0\t6".into()))?;
    let response = wait_frame(&mut peer, |frame| frame.0 == b'f')?.1;
    assert!(response.starts_with("C\t2\t5\t0\t0\t3\n"));
    assert!(response.contains("games.go\t0\t") && !response.contains("studio.media-"));
    session.handle(&Frame(b'I', "games.go".into()))?;
    let response = wait_frame(&mut peer, |frame| frame.0 == b'f')?.1;
    assert!(response.starts_with("C\t2\t5\t0\t0\t3\n") && response.contains("games.go\t1\t"));
    session.handle(&Frame(b'F', "0".into()))?;
    assert_eq!(wait_frame(&mut peer, |frame| frame.0 == b'f')?.1, "1/13");
    Ok(())
}

#[test]
fn dock_shortcuts_are_ordered_localized_and_persist_until_unpinned_or_uninstalled() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    const FORM: &str = "studio.counter";
    const VIEW: &str = "system.solid";
    store.update(|d| {
        d.design(apps::parse(include_str!("../../apps/counter.aosapp"))?)?;
        d.design(apps::parse(include_str!("../../apps/solid.aosapp"))?)?;
        d.install(FORM,true)?;
        d.install(VIEW,true)?;
        Ok(())
    })?;
    let open = |store| -> Result<(Session,UnixStream)> {
        let (socket,peer) = UnixStream::pair()?;
        peer.set_read_timeout(Some(Duration::from_secs(3)))?;
        Ok((Session::new(store,Api::new()?,Wire::new(socket)?,Box::new(Speech(Default::default()))),peer))
    };
    let (mut session,mut peer) = open(store)?;
    session.handle(&Frame(b'H',String::new()))?;
    let snapshot = |peer: &mut UnixStream| -> Result<String> {
        Ok(wait_frame(peer,|f| f.0 == APP_DOCK && f.1.starts_with("list\n"))?.1)
    };
    assert_eq!(snapshot(&mut peer)?,"list\n");
    for id in [VIEW, VIEW, FORM] {
        session.handle(&Frame(APP_DOCK,format!("pin\t{id}")))?;
    }
    assert_eq!(snapshot(&mut peer)?,"list\nsystem.solid\t3D Viewer\n");
    assert_eq!(snapshot(&mut peer)?,"list\nsystem.solid\t3D Viewer\nstudio.counter\tCounter\n");
    drop(session);

    let (mut session,mut peer) = open(Store::open(dir.path())?)?;
    session.handle(&Frame(b'H',String::new()))?;
    assert_eq!(snapshot(&mut peer)?,"list\nsystem.solid\t3D Viewer\nstudio.counter\tCounter\n");
    session.handle(&Frame(b'G',"zh-TW".into()))?;
    assert_eq!(snapshot(&mut peer)?,"list\nsystem.solid\t3D 檢視器\nstudio.counter\t計數器\n");
    for (id,kind) in [(FORM,"a"),(VIEW,"c")] {
        session.handle(&Frame(b'L',id.into()))?;
        assert_eq!(wait_frame(&mut peer,|f| f.0 == APP_DOCK)?.1,format!("view\t{kind}\t{id}"));
    }
    session.handle(&Frame(APP_DOCK,format!("unpin\t{FORM}")))?;
    assert!(session.store.desktop.apps[FORM].installed);
    assert_eq!(snapshot(&mut peer)?,"list\nsystem.solid\t3D 檢視器\n");
    session.handle(&Frame(b'Z',VIEW.into()))?;
    assert_eq!(snapshot(&mut peer)?,"list\n");
    assert!(!session.store.desktop.apps[VIEW].installed);
    assert_eq!(
        status_code(&session.handle(&Frame(APP_DOCK,format!("pin\t{VIEW}"))).unwrap_err()),
        "app_error"
    );
    session.handle(&Frame(b'I',VIEW.into()))?;
    assert!(session.store.desktop.dock_apps.is_empty());
    drop(session);
    assert!(Store::open(dir.path())?.desktop.dock_apps.is_empty());
    Ok(())
}

#[test]
fn desktop_plan_evidence_loads_saved_readings_without_mutating_the_plan() -> Result<()> {
    use crate::plans::{Plan, Reading, State, Step};

    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let output = format!("{}資料\n{}", "x".repeat(4095), "驗收".repeat(900));
    let id = store.update(|d| {
        let mut plan = Plan::new("檢查主機", &d.current, "zh-TW", false)?;
        plan.state = State::Paused;
        plan.steps.push(Step {
            title: "查閱證據".into(),
            readings: vec![
                Reading {
                    command: "cli.disk_usage".into(),
                    path: String::new(),
                    arguments: [("path".into(), "/丹".into())].into(),
                    output: output.clone(),
                },
                Reading {
                    command: "cli.process_identity".into(),
                    path: String::new(),
                    arguments: Default::default(),
                    output: r#"{"error":"程序已結束"}"#.into(),
                },
                Reading {
                    command: "cat".into(),
                    path: "/notes/raw.txt".into(),
                    arguments: Default::default(),
                    output: "原文\0\n下一行".into(),
                },
                Reading {
                    command: "cli.disk_latency".into(),
                    path: String::new(),
                    arguments: Default::default(),
                    output: r#"{"exit_code":1,"stderr":"device not available"}"#.into(),
                },
            ],
            result: None,
            checkpoint: None,
            verification: None,
        });
        let id = plan.id.clone();
        d.plans.push(plan);
        Ok(id)
    })?;
    drop(store);

    let (socket, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(4)))?;
    let mut session = Session::new(
        Store::open(dir.path())?,
        Api::new()?,
        Wire::new(socket)?,
        Box::new(Speech(Default::default())),
    );
    session.handle(&Frame(b'{', format!("select\t{id}")))?;
    while crate::wire::read_frame(&mut peer)?.0 != b'~' {}
    let mut query = |nonce: u32, plan: &str, reading: usize, page: usize| -> Result<String> {
        session.handle(&Frame(
            PLAN_EVIDENCE,
            format!("{nonce}\t{plan}\t0\t{reading}\t{page}"),
        ))?;
        let Frame(_, reply) = wait_frame(&mut peer, |frame| frame.0 == PLAN_EVIDENCE)?;
        Ok(reply)
    };
    assert_eq!(
        query(1, &id, 0, 0)?,
        concat!("1\tl\nr\tcli.disk_usage\nf\tcli.process_identity\n", "r\tcat\nf\tcli.disk_latency\n")
    );
    assert_eq!(query(2, "different plan", 1, 0)?, "2\te\n");
    assert_eq!(query(3, &id, 1, 3)?, "3\te\n");
    let mut restored = String::new();
    for page in 0..3 {
        let frame = query(4 + page as u32, &id, 1, page)?;
        let (header, body) = frame.split_once('\n').unwrap();
        assert_eq!(header, format!("{}\tp\t{page}\t3", 4 + page));
        let prefix = "cli.disk_usage\n{\"path\":\"/丹\"}\n";
        restored.push_str(body.strip_prefix(prefix).unwrap());
    }
    assert_eq!(restored, output);
    assert_eq!(
        query(7, &id, 3, 0)?,
        "7\tp\t0\t1\ncat\n/notes/raw.txt\n原文␀\n下一行"
    );
    assert_eq!(session.store.desktop.plans[0].state, State::Paused);
    assert_eq!(session.store.desktop.plans[0].rounds, 0);
    assert_eq!(
        session.store.desktop.plans[0].steps[0].readings[0].output,
        output
    );
    Ok(())
}

#[test]
fn desktop_tool_log_pages_only_current_conversation_metadata() -> Result<()> {
    use crate::store::{GuestOutcome, Observation};

    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let first = store.desktop.current.clone();
    let second = store.update(|desktop| {
        desktop.advanced_home = true;
        desktop.new_thread();
        let second = desktop.current.clone();
        desktop.current = first.clone();
        let record = |thread: &str, name: &str, result: &str| Observation {
            thread: thread.into(),
            run: "internal_run_id".into(),
            call: "internal_call_id".into(),
            name: name.into(),
            arguments: "cli {\"password\":\"secret_argument\"}".into(),
            result: result.into(),
            guest_outcome: None,
            not_dispatched: false,
        };
        for i in 0..50 {
            desktop.observations.push(record(
                &first,
                &format!("read_{i}"),
                "{\"exit_code\":0,\"stdout\":\"secret_result\"}",
            ));
        }
        desktop.observations.extend([
            record(&second, "other_conversation", "{}"),
            record(&first, "list_tool_results", "{}"),
            record(&first, "interrupted", "{\"exit_code\":null}"),
            record(&first, "failed", "{\"exit_code\":2}"),
            record(&first, "read\nforged", "{\"error\":\"secret_reason\"}"),
            Observation {
                guest_outcome: Some(GuestOutcome::Unconfirmed),
                ..record(&first, "write", "{}")
            },
            Observation {
                not_dispatched: true,
                ..record(&first, "not_sent", "{}")
            },
            record(
                &first,
                "verified",
                "{\"execution_state\":\"already_applied\"}",
            ),
        ]);
        Ok(second)
    })?;
    drop(store);
    let (host, mut guest) = UnixStream::pair()?;
    guest.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(
        Store::open(dir.path())?,
        Api::new()?,
        Wire::new(host)?,
        Box::new(Speech(SpeechLog::default())),
    );

    let mut request =
        |desktop: &mut Session, nonce: u32, start: usize, thread: &str| -> Result<String> {
            desktop.handle(&Frame(TOOL_LOG, format!("{nonce}\t{start}\t{thread}")))?;
            let Frame(kind, page) = crate::wire::read_frame(&mut guest)?;
            assert_eq!(kind, TOOL_LOG);
            Ok(page)
        };
    let page = request(&mut session, 1, 0, &first)?;
    assert_eq!(page.lines().count(), 49);
    assert!(page.starts_with(concat!(
        "1\t0\t56\n",
        "v\tcli\tverified\n",
        "n\tcli\tnot_sent\n",
        "u\tcli\twrite\n",
        "f\tcli\t\n",
        "f\tcli\tfailed\n",
        "f\tcli\tinterrupted\n",
        "r\tcli\tread_49\n"
    )));
    for absent in [
        "secret_",
        "forged",
        "internal_",
        "other_conversation",
        "list_tool_results",
    ] {
        assert!(!page.contains(absent));
    }
    let older = request(&mut session, 2, 48, &first)?;
    assert!(
        older.starts_with("2\t48\t56\nr\tcli\tread_7\n") && older.ends_with("r\tcli\tread_0\n")
    );
    assert_eq!(request(&mut session, 3, 0, &second)?, "3\t0\t0\n");
    session.store.select_thread(&second)?;
    assert_eq!(request(&mut session, 4, 0, &first)?, "4\t0\t0\n");
    assert_eq!(
        request(&mut session, 5, 0, &second)?,
        "5\t0\t1\nr\tcli\tother_conversation\n"
    );
    session.store.update(|desktop| {
        desktop.advanced_home = false;
        Ok(())
    })?;
    assert_eq!(request(&mut session, 6, 0, &second)?, "6\t0\t0\n");
    Ok(())
}

#[test]
fn temporary_voice_isolated_across_mode_switches_and_expiry() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    store.update(|d| {
        d.language = "zh-TW".into();
        d.voice = "en".into();
        Ok(())
    })?;
    let original = fs::read(dir.path().join("desktop.json"))?;
    let (sock, mut client) = UnixStream::pair()?;
    let log = SpeechLog::default();
    let mut session = Session::new(
        store,
        Api::new()?,
        Wire::new(sock)?,
        Box::new(Speech(log.clone())),
    );
    session.provider = Some(("測試".into(), Box::new(Echo(RefCell::new(vec![1, 3, 1, 1])))));
    session.voice("en", true)?;
    session.voice("stop", true)?;
    session.voice("stop", true)?;
    assert!(session.record_until.is_none());
    assert_eq!(
        log.lock().unwrap().as_slice(),
        &[
            ("capture".into(), "en".into()),
            ("zh-TW".into(), "臨時答覆".into())
        ]
    );
    assert_eq!(original, fs::read(dir.path().join("desktop.json"))?);
    let deadline = session.temporary.as_ref().unwrap().until;
    session.handle(&Frame(b'@', "advanced".into()))?;
    session.handle(&Frame(b'@', "simple".into()))?;
    session.temporary_query("下一句".into())?;
    assert_eq!(deadline, session.temporary.as_ref().unwrap().until);
    session.expire(deadline - Duration::from_millis(1))?;
    assert!(session.temporary.is_some());
    session.expire(deadline)?;
    assert!(session.temporary.is_none());
    session.temporary_query("全新對話".into())?;
    session.handle(&Frame(b';', String::new()))?;
    assert!(session.temporary.is_none());
    session.temporary_query("清除後重新提問".into())?;
    session.threads()?;
    let saved = fs::read_to_string(dir.path().join("desktop.json"))?;
    for secret in ["語音測試", "臨時答覆", "下一句", "全新對話"] {
        assert!(!saved.contains(secret));
    }
    let mut resets = 0;
    loop {
        let Frame(k, v) = crate::wire::read_frame(&mut client)?;
        if k == b';' && v.is_empty() {
            resets += 1;
        }
        if k == b'I' {
            assert!(!v.contains("語音測試"));
            break;
        }
        assert!(!matches!(k, b'u' | b'a' | b'D' | b'V'));
    }
    assert_eq!(resets, 2);
    drop(session);
    let reopened = Store::open(dir.path())?;
    assert_eq!(reopened.desktop.threads.len(), 1);
    assert!(reopened.desktop.active()?.messages.is_empty());
    Ok(())
}

#[test]
fn long_conversation_sends_a_bounded_window_and_reads_its_own_archive() -> Result<()> {
    use serde_json::json;

    struct Recall {
        round: usize,
        scope: &'static str,
    }
    impl Model for Recall {
        fn round(
            &mut self,
            input: &[Value],
            tools: &[Value],
            _: &str,
            _: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            self.round += 1;
            assert!(serde_json::to_vec(input)?.len() < 8 * 1024);
            assert!(input.iter().any(|row| row["content"] == "目前問題"));
            assert!(
                tools
                    .iter()
                    .filter_map(|group| group["tools"].as_array())
                    .flatten()
                    .any(|tool| tool["name"] == "read_conversation")
            );
            if self.round == 1 {
                assert!(input.iter().any(|row| row["content"] == "最近的問題"));
                assert!(input.iter().any(|row| row["content"] == "最近的答案"));
                return Ok(Round {
                    text: String::new(),
                    items: vec![json!({
                        "type":"function_call", "namespace":"desktop", "name":"read_conversation",
                        "arguments": r#"{"query":"項目識別","cursor":"0"}"#, "call_id":"recall"
                    })],
                });
            }
            let pair: Vec<_> = input
                .iter()
                .filter(|row| row["call_id"] == "recall")
                .collect();
            assert_eq!(pair.len(), 2);
            assert_eq!(pair[0]["type"], "function_call");
            assert_eq!(pair[1]["type"], "function_call_output");
            let page: Value = serde_json::from_str(pair[1]["output"].as_str().unwrap())?;
            assert_eq!(page["role"], "assistant");
            assert!(page["content"].as_str().unwrap().starts_with(self.scope));
            assert!(page["next_cursor"].as_str().unwrap().contains(':'));
            if self.round == 2 {
                return Err(crate::responses::context_exceeded());
            }
            assert_eq!(self.round, 3);
            assert!(!input.iter().any(|row| row["content"] == "最近的問題"));
            Ok(Round {
                text: "已讀取本次對話的舊訊息".into(),
                items: vec![],
            })
        }
    }

    let transcript = |scope| {
        [
            ("user", "舊問題".to_string()),
            (
                "assistant",
                format!("{scope} {}", "臺灣🌊\\\n".repeat(12_000)),
            ),
            ("user", "最近的問題".to_string()),
            ("assistant", "最近的答案".to_string()),
        ]
        .map(|(role, content)| Message {
            role: role.into(),
            content,
        })
        .to_vec()
    };
    let saved = "保存對話項目識別";
    let memory = "臨時對話項目識別";
    for temporary in [false, true] {
        let dir = tempfile::tempdir()?;
        let desktop_path = dir.path().join("desktop.json");
        let mut store = Store::open(dir.path())?;
        store.update(|desktop| {
            desktop.threads[0].messages = transcript(saved);
            Ok(())
        })?;
        let original = fs::read(&desktop_path)?;
        let (socket, mut peer) = UnixStream::pair()?;
        let drain = std::thread::spawn(move || std::io::copy(&mut peer, &mut std::io::sink()));
        let mut session = Session::new(
            store,
            Api::new()?,
            Wire::new(socket)?,
            Box::new(Speech(Default::default())),
        );
        let chat = TemporaryChat::new(TEMP_LIFETIME)?;
        *chat.messages.lock().unwrap() = transcript(memory);
        session.temporary = Some(chat);
        session.provider = Some((
            "測試".into(),
            Box::new(Recall {
                round: 0,
                scope: if temporary { memory } else { saved },
            }),
        ));
        if temporary {
            session.temporary_query("目前問題".into())?;
            assert_eq!(fs::read(&desktop_path)?, original);
            let messages = session.temporary.as_ref().unwrap().messages.lock().unwrap();
            assert_eq!(messages.len(), 6);
            assert_eq!(messages[1].content, transcript(memory)[1].content);
            assert_eq!(messages[5].content, "已讀取本次對話的舊訊息");
        } else {
            session.query("目前問題")?;
        }
        drop(session);
        drain.join().unwrap()?;
        if !temporary {
            let restored = Store::open(dir.path())?;
            let messages = &restored.desktop.active()?.messages;
            assert_eq!(messages.len(), 6);
            assert_eq!(messages[1].content, transcript(saved)[1].content);
            assert_eq!(messages[5].content, "已讀取本次對話的舊訊息");
            assert!(!fs::read_to_string(&desktop_path)?.contains(memory));
        }
    }
    Ok(())
}

#[test]
fn timer_releases_messages_even_while_session_is_busy() -> Result<()> {
    let chat = TemporaryChat::new(Duration::from_millis(40))?;
    let messages = chat.messages.clone();
    messages.lock().unwrap().push(Message {
        role: "user".into(),
        content: "測試".into(),
    });
    let wait = Instant::now() + Duration::from_secs(2);
    while !messages.lock().unwrap().is_empty() && Instant::now() < wait {
        std::thread::sleep(Duration::from_millis(5));
    }
    assert!(messages.lock().unwrap().is_empty());
    Ok(())
}

#[test]
fn stops_a_stream_and_preserves_the_next_answer() -> Result<()> {
    use crate::{
        responses::Responses,
        wire::{ANSWER_CONTROL, write_frame},
    };
    use std::{
        io::{BufRead, BufReader, Write},
        net::TcpListener,
        sync::mpsc,
    };

    for temporary in [false, true] {
        let listener = TcpListener::bind((std::net::Ipv4Addr::LOCALHOST, 0))?;
        let base = format!("http://{}", listener.local_addr()?);
        let (resume, wait) = mpsc::channel();
        let (closed, disconnect) = mpsc::channel();
        let server = std::thread::spawn(move || -> Result<()> {
            for first in [true, false] {
                let (mut client, _) = listener.accept()?;
                client.set_read_timeout(Some(Duration::from_secs(5)))?;
                let mut request = BufReader::new(&client);
                let mut line = String::new();
                request.read_line(&mut line)?;
                assert!(line.starts_with("POST /responses "));
                let mut size = None;
                loop {
                    line.clear();
                    assert!(request.read_line(&mut line)? > 0);
                    if line == "\r\n" {
                        break;
                    }
                    if let Some(value) = line.to_ascii_lowercase().strip_prefix("content-length:") {
                        size = Some(value.trim().parse::<u64>()?);
                    }
                }
                io::copy(
                    &mut request.take(size.context("缺少內容長度")?),
                    &mut io::sink(),
                )?;
                if !first {
                    wait.recv_timeout(Duration::from_secs(4))?;
                }
                client.write_all(b"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n")?;
                if first {
                    client.write_all("data: {\"type\":\"response.output_text.delta\",\"delta\":\"尚未完成\"}\n\n".as_bytes())?;
                    match client.read(&mut [0]) {
                        Ok(0) => {}
                        Err(error) if error.kind() == io::ErrorKind::ConnectionReset => {}
                        result => anyhow::bail!("未收到取消後的連線關閉：{result:?}"),
                    }
                    closed.send(())?;
                } else {
                    client.write_all(concat!(
                        "data: {\"type\":\"response.output_text.delta\",\"delta\":\"下一則答覆\"}\n\n",
                        "data: {\"type\":\"response.completed\",\"response\":{\"status\":\"completed\"}}\n\n",
                    ).as_bytes())?;
                }
            }
            Ok(())
        });

        let dir = tempfile::tempdir()?;
        let (host, mut peer) = UnixStream::pair()?;
        peer.set_read_timeout(Some(Duration::from_secs(4)))?;
        let api = Api::new()?;
        let model = Responses::new(
            api.client.loopback()?,
            &base,
            "fixture".into(),
            "test".into(),
        );
        let log = SpeechLog::default();
        let mut session = Session::new(
            Store::open(dir.path())?,
            api,
            Wire::new(host)?,
            Box::new(Speech(log.clone())),
        );
        session.provider = Some(("測試".into(), Box::new(model)));
        let service = std::thread::spawn(move || session.serve());
        if temporary {
            write_frame(&mut peer, b'?', "zh-TW")?;
            wait_frame(&mut peer, |frame| frame.0 == b'P' && frame.1 == "R")?;
            write_frame(&mut peer, b'?', "stop")?;
        } else {
            write_frame(&mut peer, b'Q', "應保留的草稿")?;
        }
        let id = wait_frame(&mut peer, |frame| {
            frame.0 == ANSWER_CONTROL && !frame.1.is_empty()
        })?
        .1;
        let kind = if temporary { b')' } else { b'D' };
        assert_eq!(
            wait_frame(&mut peer, |frame| frame.0 == kind)?.1,
            "尚未完成"
        );
        let stopped = Instant::now();
        if temporary {
            write_frame(&mut peer, b';', "")?;
            wait_frame(&mut peer, |frame| frame.0 == b';' && frame.1.is_empty())?;
        } else {
            write_frame(&mut peer, ANSWER_CONTROL, &id)?;
            let end = wait_frame(&mut peer, |frame| {
                frame.0 == b'K' || (frame.0 == b'S' && frame.1 == "reply_stopped")
            })?;
            assert_eq!(end.0, b'S');
        }
        disconnect.recv_timeout(Duration::from_secs(2))?;
        assert!(stopped.elapsed() < Duration::from_secs(2));
        assert!(
            log.lock()
                .unwrap()
                .iter()
                .all(|(kind, _)| kind == "capture")
        );

        write_frame(&mut peer, b'Q', "新的提問")?;
        let next = wait_frame(&mut peer, |frame| {
            frame.0 == ANSWER_CONTROL && !frame.1.is_empty()
        })?;
        assert_ne!(next.1, id);
        write_frame(&mut peer, ANSWER_CONTROL, &id)?;
        resume.send(())?;
        let reply = wait_frame(&mut peer, |frame| {
            frame.0 == b'D' || frame.1 == "reply_stopped"
        })?;
        assert_eq!(reply.1, "下一則答覆");
        wait_frame(&mut peer, |frame| frame.0 == b'K')?;
        drop(peer);
        service.join().unwrap()?;
        server.join().unwrap()?;
        let store = Store::open(dir.path())?;
        let messages = &store.desktop.active()?.messages;
        assert_eq!(messages.len(), 2);
        assert_eq!(messages[0].content, "新的提問");
        assert_eq!(messages[1].content, "下一則答覆");
    }
    Ok(())
}

fn wait_frame(peer: &mut UnixStream, wanted: impl Fn(&Frame) -> bool) -> Result<Frame> {
    for _ in 0..256 {
        let frame = crate::wire::read_frame(peer)?;
        if wanted(&frame) {
            return Ok(frame);
        }
    }
    anyhow::bail!("未收到預期的桌面封包")
}

#[test]
fn disconnected_foreground_reply_restores_the_question_and_links_tool_evidence() -> Result<()> {
    use crate::wire::write_frame;
    use serde_json::json;
    use std::sync::mpsc;

    struct DropConnection(bool, mpsc::Receiver<()>);
    impl Model for DropConnection {
        fn round(
            &mut self,
            input: &[Value],
            _: &[Value],
            _: &str,
            delta: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            let asked = input.iter().filter(|entry| {
                entry["role"] == "user" && entry["content"] == "請查系統資訊"
            });
            assert_eq!(asked.count(), 1);
            if !self.0 {
                self.0 = true;
                return Ok(Round {
                    text: String::new(),
                    items: vec![json!({"namespace":"desktop","type":"function_call",
                        "name":"system_info","call_id":"inspected","arguments":"{}"})],
                });
            }
            delta("未完成的串流")?;
            self.1.recv_timeout(Duration::from_secs(4))?;
            Ok(Round {
                text: "尚未保存的回覆".into(),
                items: vec![],
            })
        }
    }

    let dir = tempfile::tempdir()?;
    let (host, mut peer) = UnixStream::pair()?;
    let (closed, resume) = mpsc::channel();
    peer.set_read_timeout(Some(Duration::from_secs(4)))?;
    let mut session = Session::new(
        Store::open(dir.path())?,
        Api::new()?,
        Wire::new(host)?,
        Box::new(Speech(Default::default())),
    );
    session.device = json!({"fixture":"已確認的系統資訊"});
    session.provider = Some(("測試".into(), Box::new(DropConnection(false, resume))));
    let service = std::thread::spawn(move || session.serve());
    write_frame(&mut peer, b'Q', "請查系統資訊")?;
    assert_eq!(
        wait_frame(&mut peer, |frame| frame.0 == b'D')?.1,
        "未完成的串流"
    );
    let journal: Value = serde_json::from_slice(&fs::read(dir.path().join("pending-reply.json"))?)?;
    drop(peer);
    closed.send(())?;
    service.join().unwrap()?;

    let store = Store::open(dir.path())?;
    assert_eq!(store.desktop.observations.len(), 1);
    let evidence = &store.desktop.observations[0];
    assert_eq!(journal["run"], evidence.run);
    assert!(evidence.result.contains("已確認的系統資訊"));
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(4)))?;
    let mut session = Session::new(
        store,
        Api::new()?,
        Wire::new(host)?,
        Box::new(Speech(Default::default())),
    );
    session.open_thread()?;
    assert_eq!(wait_frame(&mut peer, |frame| frame.0 == b'u')?.1, "請查系統資訊");
    assert_eq!(session.store.desktop.active()?.messages.len(), 1);
    Ok(())
}

#[test]
fn consecutive_model_failures_keep_the_questions_and_verify_a_completed_change() -> Result<()> {
    use crate::wire::write_frame;
    use serde_json::json;

    #[derive(Default)]
    struct Resume(u8);
    impl Model for Resume {
        fn round(
            &mut self,
            input: &[Value],
            _: &[Value],
            _: &str,
            delta: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            self.0 += 1;
            let call_id = match self.0 {
                1 => return Err(fault("interrupted")),
                2 => "first",
                3 => {
                    assert!(input.iter().any(|v| {
                        v["call_id"] == "first"
                            && v["output"]
                                .as_str()
                                .is_some_and(|out| out.contains("/project"))
                    }));
                    delta("未完成的回覆")?;
                    return Err(fault("interrupted"));
                }
                4 => {
                    let questions = input
                        .iter()
                        .filter(|item| item["role"] == "user")
                        .map(|item| item["content"].as_str().unwrap())
                        .collect::<Vec<_>>();
                    assert_eq!(questions, ["建立工作區資料夾", "請繼續"]);
                    assert!(input.iter().any(|v| {
                        v["role"] == "developer"
                            && v["content"]
                                .as_str()
                                .is_some_and(|msg| msg.contains("list_tool_results"))
                    }));
                    return Ok(Round {
                        text: String::new(),
                        items: vec![
                            json!({"type":"function_call","namespace":"system","name":"stat",
                                "call_id":"check","arguments":r#"{"path":"/project"}"#}),
                        ],
                    });
                }
                5 => return Err(fault("interrupted")),
                6 => {
                    let questions = input
                        .iter()
                        .filter(|item| item["role"] == "user")
                        .map(|item| item["content"].as_str().unwrap())
                        .collect::<Vec<_>>();
                    assert_eq!(questions, ["建立工作區資料夾", "請繼續", "請再接續"]);
                    "retry"
                }
                7 => {
                    assert!(input.iter().any(|v| {
                        v["call_id"] == "retry"
                            && v["output"]
                                .as_str()
                                .is_some_and(|out| out.contains("already_applied"))
                    }));
                    return Ok(Round {
                        text: "已查驗資料夾。".into(),
                        items: vec![],
                    });
                }
                _ => unreachable!(),
            };
            Ok(Round {
                text: String::new(),
                items: vec![
                    json!({"type":"function_call","namespace":"system","name":"mkdir",
                    "call_id":call_id,"arguments":r#"{"path":"/project"}"#}),
                ],
            })
        }
    }

    let dir = tempfile::tempdir()?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(4)))?;
    let mut session = Session::new(
        Store::open(dir.path())?,
        Api::new()?,
        Wire::new(host)?,
        Box::new(Speech(Default::default())),
    );
    session.provider = Some(("測試".into(), Box::new(Resume::default())));
    session.kernel = kernel_tools("mkdir\tpath\tCreate one directory\nstat\tpath\tRead metadata")?;
    let service = std::thread::spawn(move || session.serve());

    // 一開始就中斷時，輸入欄位保留草稿。
    write_frame(&mut peer, b'Q', "尚未開始的提問")?;
    assert_eq!(
        wait_frame(&mut peer, |f| f.0 == b'K' || f.1 == "interrupted")?.0,
        b'S'
    );
    assert!(!dir.path().join("pending-reply.json").exists());

    write_frame(&mut peer, b'Q', "建立工作區資料夾")?;
    let sent = wait_frame(&mut peer, |f| f.0 == b'R')?.1;
    let (id, command) = sent.split_once('\t').unwrap();
    assert_eq!(command, "mkdir\t/project\t");
    write_frame(
        &mut peer,
        b'r',
        &format!("{id}\tok\tdirectory /project bytes=0"),
    )?;
    assert_eq!(wait_frame(&mut peer, |f| f.0 == b'D')?.1, "未完成的回覆");
    wait_frame(&mut peer, |f| f.0 == b'C')?;
    let restored = wait_frame(&mut peer, |f| f.0 == b'u' || f.1 == "interrupted")?;
    assert_eq!(
        (restored.0, restored.1.as_str()),
        (b'u', "建立工作區資料夾")
    );
    assert_eq!(
        wait_frame(&mut peer, |f| f.0 == b'K' || f.1 == "interrupted")?.0,
        b'K'
    );
    wait_frame(&mut peer, |f| f.0 == b'S' && f.1 == "interrupted")?;
    assert!(!dir.path().join("pending-reply.json").exists());

    write_frame(&mut peer, b'Q', "請繼續")?;
    let sent = wait_frame(&mut peer, |f| f.0 == b'R')?.1;
    let (id, command) = sent.split_once('\t').unwrap();
    assert_eq!(command, "stat\t/project\t");
    write_frame(
        &mut peer,
        b'r',
        &format!("{id}\tok\tdirectory /project bytes=0"),
    )?;
    wait_frame(&mut peer, |f| f.0 == b'S' && f.1 == "interrupted")?;
    assert!(!dir.path().join("pending-reply.json").exists());

    write_frame(&mut peer, b'Q', "請再接續")?;
    let sent = wait_frame(&mut peer, |f| f.0 == b'R')?.1;
    let (id, command) = sent.split_once('\t').unwrap();
    assert_eq!(command, "stat\t/project\t");
    write_frame(
        &mut peer,
        b'r',
        &format!("{id}\tok\tdirectory /project bytes=0"),
    )?;
    assert_eq!(
        wait_frame(&mut peer, |f| f.0 == b'R' || f.0 == b'K')?.0,
        b'K'
    );
    drop(peer);
    service.join().unwrap()?;

    for _ in 0..2 {
        let store = Store::open(dir.path())?;
        assert_eq!(store.desktop.observations.len(), 2);
        assert_eq!(store.desktop.observations[0].call, "first");
        assert_eq!(store.desktop.observations[1].call, "check");
        assert!(store.desktop.active()?.unanswered_runs().is_empty());
        let messages = &store.desktop.active()?.messages;
        assert_eq!(
            messages
                .iter()
                .map(|m| (m.role.as_str(), m.content.as_str()))
                .collect::<Vec<_>>(),
            [
                ("user", "建立工作區資料夾"),
                ("user", "請繼續"),
                ("user", "請再接續"),
                ("assistant", "已查驗資料夾。")
            ]
        );
    }
    Ok(())
}

#[test]
fn stopping_a_batch_preserves_completed_unknown_and_unstarted_calls() -> Result<()> {
    use crate::{
        store::GuestOutcome,
        wire::{ANSWER_CONTROL, write_frame},
    };
    use serde_json::json;

    struct Batch(bool);
    impl Model for Batch {
        fn round(
            &mut self,
            _: &[Value],
            _: &[Value],
            _: &str,
            _: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            assert!(!self.0, "取消後仍向模型發出請求");
            self.0 = true;
            Ok(Round {
                text: String::new(),
                items: vec![
                    json!({"namespace":"system","type":"function_call","name":"stat",
                           "call_id":"checked","arguments":r#"{"path":"/"}"#}),
                    json!({"namespace":"system","type":"function_call","name":"mkdir",
                           "call_id":"first","arguments":r#"{"path":"/first"}"#}),
                    json!({"namespace":"system","type":"function_call","name":"mkdir",
                           "call_id":"second","arguments":r#"{"path":"/second"}"#}),
                    json!({"namespace":"desktop","type":"function_call","name":"set_language",
                           "call_id":"language","arguments":r#"{"language":"ko"}"#}),
                ],
            })
        }
    }
    let dir = tempfile::tempdir()?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(
        Store::open(dir.path())?,
        Api::new()?,
        Wire::new(host)?,
        Box::new(Speech(Default::default())),
    );
    session.provider = Some(("測試".into(), Box::new(Batch(false))));
    session.kernel = kernel_tools("mkdir\tpath\tCreate one directory\nstat\tpath\tRead metadata")?;
    let service = std::thread::spawn(move || session.serve());
    write_frame(&mut peer, b'Q', "建立兩個資料夾")?;
    let id = wait_frame(&mut peer, |frame| frame.0 == ANSWER_CONTROL)?.1;
    let checked = wait_frame(&mut peer, |frame| frame.0 == b'R')?.1;
    let (request_id, arguments) = checked.split_once('\t').unwrap();
    assert_eq!(arguments, "stat\t/\t");
    write_frame(
        &mut peer,
        b'r',
        &format!("{request_id}\tok\tdirectory / bytes=0"),
    )?;
    let sent = wait_frame(&mut peer, |frame| frame.0 == b'R')?.1;
    let (request_id, arguments) = sent.split_once('\t').unwrap();
    assert_eq!(arguments, "mkdir\t/first\t");
    write_frame(&mut peer, ANSWER_CONTROL, &id)?;
    let end = wait_frame(&mut peer, |frame| {
        frame.0 == b'R' || frame.1 == "reply_stopped"
    })?;
    assert_eq!(end.0, b'S');
    write_frame(
        &mut peer,
        b'r',
        &format!("{request_id}\tok\tdirectory /first bytes=0"),
    )?;
    drop(peer);
    service.join().unwrap()?;
    let store = Store::open(dir.path())?;
    let records = &store.desktop.observations;
    assert_eq!(
        records
            .iter()
            .map(|record| record.call.as_str())
            .collect::<Vec<_>>(),
        ["checked", "first", "second", "language"]
    );
    assert!(records[0].result.contains("directory / bytes=0"));
    assert!(matches!(
        records[1].guest_outcome,
        Some(GuestOutcome::Unconfirmed)
    ));
    for record in &records[2..] {
        assert!(record.not_dispatched && record.guest_outcome.is_none());
        assert_eq!(
            serde_json::from_str::<serde_json::Value>(&record.result)?,
            json!({"error":"reply_stopped","execution_state":"not_dispatched","dispatched":false})
        );
    }
    assert_ne!(store.desktop.language, "ko");
    assert!(store.desktop.active()?.messages.is_empty());
    Ok(())
}

#[test]
fn desktop_handshake_keeps_microphone_closed() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let (sock, _client) = UnixStream::pair()?;
    let history = SpeechLog::default();
    let mut session = Session::new(
        Store::open(dir.path())?,
        Api::new()?,
        Wire::new(sock)?,
        Box::new(Speech(history.clone())),
    );
    session.handle(&Frame(b'H', String::new()))?;
    assert!(session.record_until.is_none() && history.lock().unwrap().is_empty());
    Ok(())
}

#[test]
fn logging_out_stops_the_plan_worker_and_rejects_its_late_result() -> Result<()> {
    use crate::plans::{Plan, Product, State};

    let dir = tempfile::tempdir()?;
    let (host, _peer) = UnixStream::pair()?;
    let mut store = Store::open(dir.path())?;
    let plan = Plan::new("盤點系統", &store.desktop.current, "zh-TW", true)?;
    let (id, generation) = (plan.id.clone(), plan.generation);
    store.update(|desktop| {
        desktop.plans.push(plan);
        Ok(())
    })?;
    let mut session = Session::new(
        store,
        Api::new()?,
        Wire::new(host)?,
        Box::new(Speech(Default::default())),
    );
    let (started, wait) = std::sync::mpsc::channel();
    session.start_plan_worker(id, generation, move |stop, _| {
        started.send(())?;
        let deadline = Instant::now() + Duration::from_secs(2);
        while !stop.load(Ordering::Acquire) {
            ensure!(Instant::now() < deadline, "計畫工作未收到停止訊號");
            std::thread::park_timeout(Duration::from_millis(5));
        }
        Ok(Some(Product::Outline(vec!["晚到的工作結果".into()])))
    })?;
    wait.recv_timeout(Duration::from_secs(2))?;
    session.handle(&Frame(b'X', String::new()))?;
    assert!(matches!(
        session
            .wire
            .next_input(Some(Instant::now() + Duration::from_secs(1)))?,
        Input::PlanReady
    ));
    assert!(
        session
            .plan_worker
            .as_ref()
            .unwrap()
            .stop
            .load(Ordering::Acquire)
    );
    session.plan_worker_ready()?;
    assert!(session.plan_worker.is_none());
    drop(session);
    let store = Store::open(dir.path())?;
    assert_eq!(store.desktop.plans[0].state, State::Paused);
    assert!(store.desktop.plans[0].steps.is_empty());
    Ok(())
}

#[test]
fn plan_sample_reaches_desktop_and_disk_before_the_batch_finishes() -> Result<()> {
    verify_plan_sample_progress(false)
}

#[test]
fn planned_samples_arriving_after_pause_are_ignored_and_feedback_keeps_earlier_reads() -> Result<()> {
    verify_plan_sample_progress(true)
}

fn verify_plan_sample_progress(paused: bool) -> Result<()> {
    use crate::plans::{Inspection, Plan, Product, Reading, apply};
    use serde_json::json;

    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let (id, generation) = store.update(|desktop| {
        let mut plan = Plan::new("核對主機診斷", &desktop.current, "zh-TW", true)?;
        assert!(plan.begin());
        let id = plan.id.clone();
        let generation = plan.generation;
        desktop.plans.push(plan);
        apply(
            desktop,
            &id,
            generation,
            Ok(Product::Outline(vec!["收集兩項讀值".into()])),
        )?;
        assert!(desktop.plans[0].begin());
        let generation = desktop.plans[0].generation;
        let request: Inspection = serde_json::from_value(json!({"target":"host_batch","calls":[
            {"name":"current_identity","arguments":{}},
            {"name":"system_load","arguments":{}}
        ]}))?;
        apply(desktop, &id, generation, Ok(Product::Inspect(request)))?;
        Ok((id, generation))
    })?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(
        store,
        Api::new()?,
        Wire::new(host)?,
        Box::new(Speech(Default::default())),
    );
    session.plan_selected = id.clone();
    let (release, gate) = std::sync::mpsc::channel();
    session.start_plan_worker(id.clone(), generation, move |_, report| {
        let read = |name: &str| Reading {
            command: format!("cli.{name}"),
            path: String::new(),
            arguments: Default::default(),
            output: json!({"exit_code":0,"stdout":name}).to_string(),
        };
        report(1, read("system_load"))?;
        gate.recv_timeout(Duration::from_secs(4))?;
        report(0, read("current_identity"))?;
        Ok(None)
    })?;
    let receive = |session: &mut Session| -> Result<()> {
        assert!(matches!(
            session.wire.next_input(Some(Instant::now() + Duration::from_secs(3)))?,
            Input::PlanReady
        ));
        session.plan_worker_ready()
    };
    receive(&mut session)?;
    let frame = wait_frame(&mut peer, |f| f.0 == PLAN_BATCH_PROGRESS)?;
    assert_eq!(frame.1, format!("{id}\t1\t2"));
    let snapshot: Value = serde_json::from_slice(&fs::read(dir.path().join("desktop.json"))?)?;
    let plan = &snapshot["Plans"][0];
    assert!(plan["inspection"]["readings"][0].is_null());
    assert_eq!(plan["inspection"]["readings"][1]["command"], "cli.system_load");
    assert!(session.plan_worker.is_some());
    if paused {
        session.handle(&Frame(b'{', format!("pause\t{id}")))?;
        let worker = session.plan_worker.as_ref().context("背景工作應等舊程序收尾")?;
        assert!(worker.stop.load(Ordering::Acquire));
        let progress = wait_frame(&mut peer, |frame| frame.0 == PLAN_BATCH_PROGRESS)?;
        assert_eq!(progress.1, format!("{id}\t1\t2"));
        assert_eq!(session.store.desktop.plans[0].state, crate::plans::State::Paused);
    }
    release.send(())?;
    receive(&mut session)?;
    receive(&mut session)?;
    assert!(session.plan_worker.is_none());
    if paused {
        let plan = &session.store.desktop.plans[0];
        assert_eq!(plan.batch_progress(), Some((1, 2)));
        assert!(plan.steps[0].readings.is_empty());
        session.handle(&Frame(b'{', format!("feedback\t{id}\t依已取得的資料重新規劃")))?;
        let plan = &session.store.desktop.plans[0];
        assert!(plan.inspection.is_none());
        assert_eq!(plan.feedback, "依已取得的資料重新規劃");
        assert_eq!(plan.steps[0].readings.len(), 1);
        assert_eq!(plan.steps[0].readings[0].command, "cli.system_load");
        return Ok(());
    }
    let frame = wait_frame(&mut peer, |f| f.0 == PLAN_BATCH_PROGRESS)?;
    assert_eq!(frame.1, format!("{id}\t2\t2"));
    let plan = &session.store.desktop.plans[0];
    assert!(plan.inspection.is_none());
    assert_eq!(plan.steps[0].readings[0].command, "cli.current_identity");
    assert_eq!(plan.steps[0].readings[1].command, "cli.system_load");
    Ok(())
}

#[test]
fn completing_an_idle_background_round_wakes_the_session_without_polling() -> Result<()> {
    use crate::plans::{Plan, State, Step};
    use std::sync::{Mutex, atomic::AtomicUsize, mpsc};

    struct Meter(Arc<AtomicUsize>);
    impl Microphone for Meter {
        fn start(&mut self, _: &str) -> Result<()> {
            Ok(())
        }
        fn stop(&mut self) -> Result<String> {
            Ok(String::new())
        }
        fn playback_status(&mut self) -> Result<()> {
            self.0.fetch_add(1, Ordering::Relaxed);
            Ok(())
        }
    }

    #[derive(Clone)]
    struct Gated {
        started: mpsc::Sender<()>,
        permit: Arc<Mutex<mpsc::Receiver<()>>>,
    }
    impl Model for Gated {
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
            assert_eq!(context["round"], 1);
            assert_eq!(context["round_limit"], 20);
            assert_eq!(context["remaining_steps"], 1);
            self.started.send(())?;
            self.permit
                .lock()
                .unwrap()
                .recv_timeout(Duration::from_secs(4))?;
            Ok(Round {
                text: r#"{"result":"背景已完成"}"#.into(),
                items: vec![],
            })
        }
    }

    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    store.update(|d| {
        let mut p = Plan::new("背景排程測試", &d.current, &d.language, true)?;
        p.state = State::Running;
        p.steps.push(Step {
            title: "完成計畫".into(),
            readings: vec![],
            result: None,
            checkpoint: None,
            verification: None,
        });
        d.plans.push(p);
        Ok(())
    })?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(4)))?;
    let (started, waiting) = mpsc::channel();
    let (permit, gated) = mpsc::channel();
    let ticks = Arc::new(AtomicUsize::new(0));
    let mut session = Session::new(
        store,
        Api::new()?,
        Wire::new(host)?,
        Box::new(Meter(ticks.clone())),
    );
    session.device = serde_json::json!({"arch":"fixture"});
    session.provider = Some((
        "測試".into(),
        Box::new(Gated {
            started,
            permit: Arc::new(Mutex::new(gated)),
        }),
    ));
    let service = std::thread::spawn(move || session.serve());
    waiting.recv_timeout(Duration::from_secs(4))?;
    let before = ticks.load(Ordering::Relaxed);
    std::thread::sleep(Duration::from_millis(385));
    let idle_ticks = ticks.load(Ordering::Relaxed) - before;
    let finished = Instant::now();
    permit.send(())?;
    loop {
        let Frame(kind, value) = crate::wire::read_frame(&mut peer)?;
        if kind == b']' && value.contains("\tdone\t1\t1") {
            println!(
                "385 ms 閒置檢查 {idle_ticks} 次，工作完成到桌面通知 {:.3} ms",
                finished.elapsed().as_secs_f64() * 1000.0
            );
            break;
        }
    }
    drop(peer);
    service.join().unwrap()?;
    assert_eq!(idle_ticks, 0);
    Ok(())
}

#[test]
fn spoken_replies_use_live_interface_language() -> Result<()> {
    struct Reply;
    impl Model for Reply {
        fn round(
            &mut self,
            _: &[Value],
            _: &[Value],
            lang: &str,
            _: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            Ok(Round {
                text: format!("reply {lang}"),
                items: vec![],
            })
        }
    }
    let dir = tempfile::tempdir()?;
    let (socket, _peer) = UnixStream::pair()?;
    let log = SpeechLog::default();
    let mut session = Session::new(
        Store::open(dir.path())?,
        Api::new()?,
        Wire::new(socket)?,
        Box::new(Speech(log.clone())),
    );
    session.provider = Some(("test".into(), Box::new(Reply)));
    session.handle(&Frame(b'J', "ko".into()))?;
    for lang in ["en", "zh-TW", "ja", "ko", "en"] {
        session.handle(&Frame(b'G', lang.into()))?;
        session.temporary_query("hello".into())?;
        assert_eq!(
            log.lock().unwrap().last().unwrap(),
            &(lang.to_string(), format!("reply {lang}"))
        );
        assert_eq!(session.store.desktop.voice, "ko");
    }
    session.handle(&Frame(b'>', "125".into()))?;
    session.temporary_query("hello".into())?;
    let events = log.lock().unwrap();
    assert_eq!(events[events.len() - 2], ("rate".into(), "125".into()));
    Ok(())
}

#[test]
fn deleting_conversations_survives_reopen_and_retries() -> Result<()> {
    use crate::store::Observation;
    let dir = tempfile::tempdir()?;
    let (socket, _peer) = UnixStream::pair()?;
    let mut session = Session::new(
        Store::open(dir.path())?,
        Api::new()?,
        Wire::new(socket)?,
        Box::new(Speech(Default::default())),
    );
    let first = session.store.desktop.current.clone();
    session.handle(&Frame(b'N', String::new()))?;
    let second = session.store.desktop.current.clone();
    session.store.update(|d| {
        d.threads[0].messages.push(Message {
            role: "user".into(),
            content: "刪除測試訊息".into(),
        });
        d.observations.push(Observation {
            thread: first.clone(),
            run: "r".into(),
            call: "c".into(),
            name: "cat".into(),
            arguments: "刪除測試參數".into(),
            result: "刪除測試結果".into(),
            guest_outcome: None,
            not_dispatched: false,
        });
        d.plans
            .push(crate::plans::Plan::new("獨立計畫", &first, "zh-TW", false)?);
        Ok(())
    })?;
    session.handle(&Frame(b'z', first.clone()))?;
    assert_eq!(session.store.desktop.current, second);
    assert_eq!(session.store.desktop.plans.len(), 1);
    assert!(session.store.desktop.plans[0].thread.is_empty());
    session.handle(&Frame(b'z', second.clone()))?;
    let fresh = session.store.desktop.current.clone();
    session.handle(&Frame(b'z', first.clone()))?;
    session.handle(&Frame(b'z', second.clone()))?;
    assert!(fresh != first && fresh != second && fresh.len() < 23);
    drop(session);
    let store = Store::open(dir.path())?;
    assert_eq!(store.desktop.current, fresh);
    assert_eq!(store.desktop.threads.len(), 1);
    assert!(store.desktop.active()?.messages.is_empty());
    assert!(!fs::read_to_string(dir.path().join("desktop.json"))?.contains("刪除測試"));
    Ok(())
}

#[test]
fn older_conversations_can_be_paged_and_deleted() -> Result<()> {
    use crate::wire::read_frame;
    let dir = tempfile::tempdir()?;
    let (socket, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut store = Store::open(dir.path())?;
    for _ in 0..11 {
        store.desktop.new_thread();
    }
    let ids: Vec<_> = store
        .desktop
        .threads
        .iter()
        .rev()
        .map(|t| t.id.clone())
        .collect();
    let mut session = Session::new(
        store,
        Api::new()?,
        Wire::new(socket)?,
        Box::new(Speech(Default::default())),
    );
    let mut expect_page = |flags: &str, visible: &[String]| -> Result<()> {
        assert_eq!(read_frame(&mut peer)?.0, b'T');
        let Frame(kind, value) = read_frame(&mut peer)?;
        assert_eq!((kind, value.as_str()), (b'<', flags));
        for id in visible {
            let Frame(kind, row) = read_frame(&mut peer)?;
            assert_eq!(kind, b'I');
            assert_eq!(row.split_once('\t').unwrap().0, id);
        }
        Ok(())
    };
    session.handle(&Frame(b'<', "5".into()))?;
    expect_page("01", &ids[..5])?;
    session.handle(&Frame(b'<', "next".into()))?;
    expect_page("11", &ids[5..10])?;
    session.handle(&Frame(b'<', "next".into()))?;
    expect_page("10", &ids[10..])?;
    session.handle(&Frame(b'z', ids[10].clone()))?;
    expect_page("10", &ids[11..])?;
    session.handle(&Frame(b'z', ids[11].clone()))?;
    expect_page("10", &ids[5..10])?;
    session.handle(&Frame(b'<', "prev".into()))?;
    expect_page("01", &ids[..5])?;
    Ok(())
}

#[test]
fn speech_rate_persists_and_legacy_profiles_use_normal_speed() -> Result<()> {
    let dir = tempfile::tempdir()?;
    fs::write(dir.path().join("desktop.json"), r#"{"Language":"zh-TW"}"#)?;
    let (socket, _peer) = UnixStream::pair()?;
    let mut session = Session::new(
        Store::open(dir.path())?,
        Api::new()?,
        Wire::new(socket)?,
        Box::new(Speech(Default::default())),
    );
    assert_eq!(session.store.desktop.speech_rate, 100);
    for (value, expected) in [
        ("50", 50),
        ("150", 150),
        ("151", 150),
        ("0", 150),
        ("invalid", 150),
        ("115", 115),
    ] {
        session.handle(&Frame(b'>', value.to_owned()))?;
        assert_eq!(session.store.desktop.speech_rate, expected);
    }
    drop(session);
    assert_eq!(Store::open(dir.path())?.desktop.speech_rate, 115);
    Ok(())
}
