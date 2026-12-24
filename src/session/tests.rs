use super::*;
use crate::models::responses::Round;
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
fn plan_list_ranges_keep_order_and_fit_the_wire() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    store.update(|desktop| {
        for index in 0..127 {
            let goal = format!("計畫 {index:03}\t跨行\n{}", "讀值".repeat(70));
            let mut plan = crate::plans::Plan::new(&goal, &desktop.current, "zh-TW", false)?;
            plan.state = match index % 3 {
                0 => crate::plans::State::Running,
                1 => crate::plans::State::Done,
                _ => crate::plans::State::Paused,
            };
            desktop.plans.push(plan);
        }
        Ok(())
    })?;
    let (host,mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store,Api::new()?,Wire::new(host)?,Box::new(Speech(Default::default())));
    session.handle(&Frame(b'{',"list\t0".into()))?;
    let header = wait_frame(&mut peer, |frame| frame.0 == b'[')?;
    assert!(header.1.starts_with("1\t22\t") && header.1.split('\t').skip(3).eq(["127", "1", "43", "42", "42"]));
    for index in (121..=126).rev() {
        let row = crate::wire::read_frame(&mut peer)?;
        assert_eq!(row.0,b']');
        assert!(row.1.contains(&format!("\t計畫 {index:03} 跨行 ")));
    }
    for (offset,first) in [(0,0),(51,51),(126,79)] {
        let page = std::thread::scope(|scope| -> Result<Frame> {
            let read = scope.spawn(|| crate::wire::read_frame(&mut peer));
            session.handle(&Frame(b'{',format!("range\t9\t{offset}")))?;
            Ok(read.join().expect("讀取計畫清單的執行緒")?)
        })?;
        assert_eq!(page.0,b'[');
        let mut lines = page.1.lines();
        assert_eq!(lines.next().unwrap(),format!("r\t9\t{first}\t127"));
        let rows: Vec<_> = lines.collect();
        assert_eq!(rows.len(),48);
        for (i,row) in rows.iter().enumerate() {
            let index = 126-first-i;
            let fields: Vec<_> = row.split('\t').collect();
            assert_eq!(fields.len(),7);
            assert_eq!(fields[0],session.store.desktop.plans[index].id);
            assert!(fields[6].starts_with(&format!("計畫 {index:03} 跨行 ")) && fields[6].ends_with('…'));
        }
    }
    assert_eq!(session.store.desktop.plans.len(),127);
    assert!(session.plan_selected.is_empty());
    Ok(())
}

#[test]
fn plan_search_pages_only_matches_and_rejects_invalid_filters() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    store.update(|desktop| {
        for i in 0..132 {
            let goal = if i % 2 == 0 { format!("磁碟 Disk\n檢查 {i:03}") } else { "網路".into() };
            let mut plan = crate::plans::Plan::new(&goal, &desktop.current, "zh-TW", false)?;
            plan.state = if i == 0 { crate::plans::State::Done } else { crate::plans::State::Paused };
            if i == 131 {
                plan.rounds = plan.round_limit();
                plan.steps = vec!["準備".into(), "測量\tGPU\n負載".into(), "測量 GPU 負載趨勢".into()];
                for (name, code) in [("system_load", 0), ("current_identity", 1)] {
                    plan.steps[1].readings.push(crate::plans::Reading {
                        command: format!("cli.{name}"), path: String::new(), arguments: Default::default(),
                        output: format!(r#"{{"exit_code":{code},"stdout":"私有輸出"}}"#),
                    });
                }
            }
            desktop.plans.push(plan);
        }
        Ok(())
    })?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    session.handle(&Frame(b'{', "search-range\t41\t59\tattention\tDISK 檢查".into()))?;
    let reply = crate::wire::read_frame(&mut peer)?;
    assert_eq!(reply.0, b'[');
    let mut lines = reply.1.lines();
    assert_eq!(lines.next(), Some("r\t41\t17\t65"));
    let rows: Vec<_> = lines.collect();
    assert_eq!(rows.len(), 48);
    assert!(rows[0].ends_with("磁碟 Disk 檢查 096"));
    assert!(rows[47].ends_with("磁碟 Disk 檢查 002"));
    session.handle(&Frame(b'{', "search-range\t42\t0\tfinished\t不存在".into()))?;
    assert_eq!(crate::wire::read_frame(&mut peer)?.1, "r\t42\t0\t0\n");
    session.handle(&Frame(b'{', "search-range\t43\t0\tunknown\t".into()))?;
    assert_eq!(crate::wire::read_frame(&mut peer)?.1, "f\t43");
    session.handle(&Frame(b'{', "search-range\t44\t0\tattention\tgpu  負載".into()))?;
    let rows = crate::wire::read_frame(&mut peer)?.1;
    assert!(rows.starts_with("r\t44\t0\t1\n"));
    assert_eq!(rows.lines().count(), 2);
    assert!(rows.ends_with("\t#2 · 測量 GPU 負載 — 網路\n"));
    assert!(rows.contains("\tlimited\t"));
    for (state, query, count) in [
        ("all", "tool:SYSTEM_LOAD", 1), ("all", "tool:load", 0),
        ("unresolved", "tool:current_identity", 1),
        ("failures", "tool:system_load", 0), ("failures", "tool:current_identity", 1),
    ] {
        session.handle(&Frame(b'{', format!("search-range\t46\t0\t{state}\t{query}")))?;
        let page = crate::wire::read_frame(&mut peer)?.1;
        assert!(page.starts_with(&format!("r\t46\t0\t{count}\n")));
        assert!(!page.contains("私有輸出"));
        if count == 1 {
            assert!(page.contains("#2 · cli."));
        }
    }
    for (state, count) in [("limited", 1), ("resumable", 0), ("paused", 1)] {
        session.handle(&Frame(b'{', format!("search-range\t45\t0\t{state}\tGPU 負載")))?;
        let page = crate::wire::read_frame(&mut peer)?.1;
        assert_eq!(page.lines().count(), count + 1);
        assert!(page.starts_with(&format!("r\t45\t0\t{count}\n")));
    }
    Ok(())
}

#[test]
fn pending_reply_search_opens_another_thread_without_starting_a_reply() -> Result<()> {
    use crate::wire::APP_LAUNCHER;
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let interrupted = store.desktop.current.clone();
    let reply = store.begin_reply(interrupted.clone(), Message {
        role: "user".into(), content: "繼續核對顯示效能".into(),
    })?;
    store.recover_reply()?;
    store.update(|desktop| { desktop.new_thread(); Ok(()) })?;
    let before = store.desktop.current.clone();
    let (host,mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store,Api::new()?,Wire::new(host)?,Box::new(Speech(Default::default())));
    session.handle(&Frame(APP_LAUNCHER,"pending-chats\t11\t0\t顯示".into()))?;
    let found = wait_frame(&mut peer, |frame| frame.0 == APP_LAUNCHER)?;
    let mut lines = found.1.lines();
    assert_eq!(lines.next(),Some("chat-results\t11\t0"));
    assert!(lines.next().is_some_and(|line| {
        line.starts_with(&format!("{interrupted}\t0\t")) && line.ends_with("\t繼續核對顯示效能")
    }));
    assert!(lines.next().is_none());
    assert_eq!(session.store.desktop.current,before);
    session.handle(&Frame(APP_LAUNCHER,format!("open-chat\t{interrupted}\t0")))?;
    assert_eq!(session.store.desktop.current,interrupted);
    let resume = wait_frame(&mut peer, |frame| frame.0 == REPLY_RESUME)?;
    assert_eq!(resume.1,format!("{interrupted}\t{}",reply.run));
    assert_eq!(session.store.desktop.active()?.resumable_run(),Some(reply.run.as_str()));
    Ok(())
}

#[test]
fn archived_conversation_survives_reopen_and_returns_to_reply_queue_on_restore() -> Result<()> {
    use crate::wire::{APP_LAUNCHER, DESKTOP_PLAN_CONTROL as CONTROL};
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let id = store.desktop.current.clone();
    store.update(|desktop| {
        desktop.threads[0].pinned = true;
        desktop.threads[0].title = "顯示測試".into();
        Ok(())
    })?;
    let pending = store.begin_reply(id.clone(), Message {
        role: "user".into(), content: "保存原始問題".into(),
    })?;
    store.recover_reply()?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store,Api::new()?,Wire::new(host)?,Box::new(Speech(Default::default())));
    session.handle(&Frame(CONVERSATION_EDIT,format!("1\t{id}\tarchive\t")))?;
    assert_eq!(wait_frame(&mut peer, |f| f.0 == CONVERSATION_EDIT)?.1, "done\t1\tok");
    let current = session.store.desktop.current.clone();
    assert_ne!(current, id);
    assert_eq!(session.store.desktop.sidebar_threads().count(), 1);
    assert!(session.store.select_thread(&id).is_err());
    assert!(session.store.begin_reply_resume(&id, &pending.run)?.is_none());
    for mode in ["chats", "pending-chats"] {
        session.handle(&Frame(APP_LAUNCHER, format!("{mode}\t2\t0\t顯示測試")))?;
        assert_eq!(wait_frame(&mut peer, |f| f.0 == APP_LAUNCHER)?.1, "chat-results\t2\t0\n");
    }
    session.handle(&Frame(APP_LAUNCHER, "archived-chats\t3\t0\t保存原始問題".into()))?;
    let results = wait_frame(&mut peer, |f| f.0 == APP_LAUNCHER)?.1;
    assert!(results.contains(&format!("\n{id}\t1\t顯示測試\t保存原始問題")));
    drop(session);
    let store = Store::open(dir.path())?;
    assert_eq!(store.desktop.current, current);
    assert!(store.desktop.threads[0].archived);
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store,Api::new()?,Wire::new(host)?,Box::new(Speech(Default::default())));
    let deadline = retention_clock().as_millis() + 2000;
    session.handle(&Frame(CONTROL,format!("4\t{deadline}\tarchive-thread\t{id}")))?;
    assert_eq!(wait_frame(&mut peer, |f| f.0 == CONTROL)?.1, "4\ts");
    assert_eq!(session.store.desktop.threads.len(), 2);
    session.handle(&Frame(APP_LAUNCHER,format!("restore-chat\t5\t{id}")))?;
    assert_eq!(wait_frame(&mut peer, |f| f.0 == APP_LAUNCHER)?.1, "restore-result\t5\tok");
    assert_eq!(session.store.desktop.current, current);
    let restored = session.store.desktop.sidebar_threads().next().unwrap();
    assert_eq!(restored.id, id);
    assert!(restored.pinned);
    assert_eq!(restored.resumable_run(), Some(pending.run.as_str()));
    assert_eq!(restored.messages[0].content, "保存原始問題");
    Ok(())
}

#[test]
fn editing_an_old_user_message_opens_a_branch_with_a_durable_draft() -> Result<()> {
    let directory = tempfile::tempdir()?;
    let mut store = Store::open(directory.path())?;
    let source = store.desktop.current.clone();
    let message = |role: &str, content: &str| Message { role: role.into(), content: content.into() };
    let prompt = "  要修改的提問\n\t第二行\n";
    store.update(|desktop| {
        desktop.threads[0].messages = vec![message("user", "第一個問題"), message("assistant", "前一個回答"),
                                          message("tool", "工具記錄"), message("user", prompt),
                                          message("assistant", "原回答")];
        Ok(())
    })?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    session.native_provider = true;
    session.open_thread()?;
    let revision = session.conversation_revision;
    for (nonce, selection, result) in [(1, format!("{revision}:2"), "missing"), (2, "0:4".into(), "stale")] {
        session.edit_thread(&format!("{nonce}\t{source}\tedit-branch\t{selection}"))?;
        assert_eq!(wait_frame(&mut peer, |f| f.0 == CONVERSATION_EDIT && f.1.starts_with("done\t"))?.1,
                   format!("done\t{nonce}\t{result}"));
        assert_eq!(session.store.desktop.threads.len(), 1);
    }
    session.edit_thread(&format!("3\t{source}\tedit-branch\t{revision}:4"))?;
    let id = session.store.desktop.current.clone();
    let expected = format!("fork-draft\t{id}\t{prompt}");
    assert_eq!(wait_frame(&mut peer, |f| f.0 == CONVERSATION_EDIT && f.1.starts_with("fork-draft\t"))?.1, expected);
    assert_eq!(wait_frame(&mut peer, |f| f.0 == CONVERSATION_EDIT && f.1.starts_with("done\t"))?.1, "done\t3\tok");
    let branch = session.store.desktop.active()?;
    assert_eq!(branch.messages.len(), 2);
    assert_eq!(branch.messages[1].content, "前一個回答");
    assert_eq!(branch.origin.as_ref().unwrap().message_index, 4);
    assert_eq!(session.store.desktop.threads[0].messages.len(), 5);
    drop(session);
    let store = Store::open(directory.path())?;
    assert_eq!(store.desktop.active()?.fork_draft.as_deref(), Some(prompt));
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    session.native_provider = true;
    session.open_thread()?;
    assert_eq!(wait_frame(&mut peer, |f| f.0 == CONVERSATION_EDIT && f.1.starts_with("fork-draft\t"))?.1, expected);
    session.edit_thread(&format!("fork-draft-saved\t{source}"))?;
    assert!(session.store.desktop.active()?.fork_draft.is_some());
    session.edit_thread(&format!("fork-draft-saved\t{id}"))?;
    assert!(session.store.desktop.active()?.fork_draft.is_none());
    Ok(())
}

#[test]
fn desktop_fork_control_returns_the_saved_branch_without_switching_unless_requested() -> Result<()> {
    use crate::wire::DESKTOP_PLAN_CONTROL as CONTROL;
    let directory = tempfile::tempdir()?;
    let mut store = Store::open(directory.path())?;
    let source = store.desktop.current.clone();
    let message = |role: &str, content: &str| Message { role: role.into(), content: content.into() };
    store.update(|desktop| {
        let thread = &mut desktop.threads[0];
        thread.title = "案源".into();
        thread.pinned = true;
        thread.messages = vec![message("user","最初需求"),message("tool","只留在來源"),
                               message("assistant","保留的回答"),message("user","之後的討論")];
        desktop.new_thread();
        desktop.set_home_mode(HomeMode::Desktop);
        Ok(())
    })?;
    let before = store.desktop.current.clone();
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store,Api::new()?,Wire::new(host)?,Box::new(Speech(Default::default())));
    let call = |session: &mut Session, peer: &mut UnixStream, nonce: u32, request: &str| -> Result<String> {
        let deadline = retention_clock().as_millis()+2000;
        session.handle(&Frame(CONTROL,format!("{nonce}\t{deadline}\tfork-thread\t{request}")))?;
        let prefix = format!("{nonce}\t");
        let frame = wait_frame(peer, |f| f.0 == CONTROL && f.1.starts_with(&prefix))?;
        Ok(frame.1[prefix.len()..].into())
    };
    let result = call(&mut session,&mut peer,1,&format!("{source}\t3\t0\t歷史分支"))?;
    let fields = result.split('\t').collect::<Vec<_>>();
    let ["s", branch_id, "3"] = fields.as_slice() else { anyhow::bail!("分支回執格式不符"); };
    assert_eq!(session.store.desktop.current, before);
    assert_eq!(session.store.desktop.home_mode(), HomeMode::Desktop);
    let branch = session.store.desktop.threads.last().unwrap();
    assert_eq!(branch.id, *branch_id);
    assert_eq!(branch.title, "歷史分支");
    assert_eq!(branch.messages.len(), 2);
    assert_eq!(branch.messages[1].content, "保留的回答");
    assert_eq!(branch.origin.as_ref().unwrap().message_index, 3);
    assert_eq!(session.store.desktop.threads[0].messages.len(), 4);
    assert!(!branch.pinned && !branch.archived);
    assert_eq!(call(&mut session,&mut peer,2,&format!("{source}\t2\t0\t"))?, "m");
    assert_eq!(call(&mut session,&mut peer,3,&format!("{source}\t90\t0\t"))?, "m");
    let expired = retention_clock().as_millis();
    session.handle(&Frame(CONTROL,format!("4\t{expired}\tfork-thread\t{source}\tlatest\t0\t")))?;
    assert_eq!(wait_frame(&mut peer, |f| f.0 == CONTROL && f.1.starts_with("4\t"))?.1, "4\tx");
    let reply = call(&mut session,&mut peer,5,&format!("{source}\tlatest\t1\t"))?;
    let window_id = reply.strip_prefix("s\t").and_then(|part| part.strip_suffix("\t4")).unwrap();
    assert_eq!(session.store.desktop.current, window_id);
    assert_eq!(session.store.desktop.home_mode(), HomeMode::Agent);
    wait_frame(&mut peer, |f| f.0 == CONVERSATION_EDIT && f.1 == "reveal-branch")?;
    session.store.set_thread_archived(&source,true)?;
    assert_eq!(call(&mut session,&mut peer,6,&format!("{source}\tlatest\t0\t"))?, "a");
    assert_eq!(session.store.desktop.threads.len(), 4);
    drop(session);
    let disk = Store::open(directory.path())?;
    assert_eq!(disk.desktop.current, window_id);
    assert_eq!(disk.desktop.active()?.origin.as_ref().unwrap().thread_id, source);
    assert!(disk.desktop.threads.iter().any(|thread| thread.id == *branch_id && thread.messages.len() == 2));
    Ok(())
}

#[test]
fn parked_replies_keep_preview_and_history_without_remaining_in_the_resume_queue() -> Result<()> {
    use crate::wire::{APP_LAUNCHER, DESKTOP_PLAN_CONTROL as CONTROL};
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let thread = store.desktop.current.clone();
    let previous = store.begin_reply(thread.clone(), Message {
        role: "user".into(), content: "核對磁碟狀態".into(),
    })?;
    crate::store::ReplyPreviewWriter::default().append("正在整理磁碟清單", &store, &previous.run);
    store.append_observations([crate::store::Observation {
        thread: thread.clone(),
        run: previous.run.clone(),
        call: "disk-summary".into(),
        name: "disk_usage".into(),
        arguments: "cli {}".into(),
        result: r#"{"used_bytes":4096}"#.into(),
        duration_ms: Some(12),
        recorded_at_ms: None,
        guest_outcome: None,
        not_dispatched: false,
    }])?;
    store.recover_reply()?;
    let selection = format!("{thread}\t{}", previous.run);
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    session.handle(&Frame(REPLY_RESUME, format!("park\t{selection}")))?;
    let parked = format!("{selection}\tparked");
    assert_eq!(wait_frame(&mut peer, |frame| frame.0 == REPLY_RESUME)?.1, parked);
    let saved = session.store.desktop.active()?;
    assert!(saved.resumable_run().is_none() && saved.unanswered_runs().is_empty());
    assert_eq!(saved.question_runs(1).unwrap(), &[previous.run.clone()]);
    assert_eq!(saved.incomplete_reply().unwrap().text, "正在整理磁碟清單");
    session.handle(&Frame(APP_LAUNCHER, "pending-chats\t11\t0\t磁碟".into()))?;
    assert_eq!(wait_frame(&mut peer, |frame| frame.0 == APP_LAUNCHER)?.1, "chat-results\t11\t0\n");
    session.handle(&Frame(APP_LAUNCHER, "parked-chats\t12\t0\t磁碟".into()))?;
    let hits = wait_frame(&mut peer, |frame| frame.0 == APP_LAUNCHER)?.1;
    assert!(hits.starts_with(&format!("chat-results\t12\t0\n{thread}\t0\t")));
    assert!(hits.ends_with("\t核對磁碟狀態\n"));
    assert!(session.store.begin_reply_resume(&thread, &previous.run)?.is_none());
    drop(session);

    let store = Store::open(dir.path())?;
    assert_eq!(store.desktop.active()?.parked_reply_run(), Some(previous.run.as_str()));
    assert_eq!(store.desktop.observations.last().unwrap().result, r#"{"used_bytes":4096}"#);
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    session.open_thread()?;
    assert_eq!(wait_frame(&mut peer, |frame| frame.0 == REPLY_RESUME)?.1, parked);
    let preview = wait_frame(&mut peer, |frame| frame.0 == REPLY_PREVIEW)?;
    assert_eq!(preview.1, format!("{}\t0\t正在整理磁碟清單", previous.run));

    let deadline = retention_clock().as_millis() + 2400;
    let wrong = uuid::Uuid::new_v4();
    session.handle(&Frame(CONTROL, format!("1\t{deadline}\trestore-reply\t{thread}\t{wrong}")))?;
    assert_eq!(wait_frame(&mut peer, |frame| frame.0 == CONTROL)?.1, "1\tt");
    assert!(session.store.desktop.active()?.resumable_run().is_none());
    session.handle(&Frame(CONTROL, format!("2\t{deadline}\trestore-reply\t{selection}")))?;
    assert_eq!(wait_frame(&mut peer, |frame| frame.0 == CONTROL)?.1, "2\ts");
    assert_eq!(wait_frame(&mut peer, |frame| frame.0 == REPLY_RESUME)?.1, selection);
    assert_eq!(session.store.desktop.active()?.resumable_run(), Some(previous.run.as_str()));

    session.store.set_reply_parked(&thread, &previous.run, true)?;
    let next = session.store.begin_reply(thread.clone(), Message {
        role: "user".into(), content: "另查網路".into(),
    })?;
    session.store.recover_reply()?;
    let saved = session.store.desktop.active()?;
    assert_eq!(saved.unanswered_runs(), &[next.run]);
    assert!(saved.parked_reply_run().is_none() && saved.incomplete_reply().is_none());
    assert_eq!(saved.question_runs(1).unwrap(), &[previous.run.clone()]);
    assert!(!session.store.set_reply_parked(&thread, &previous.run, false)?);
    Ok(())
}

#[test]
fn cli_opens_and_resumes_only_the_matching_saved_attempt() -> Result<()> {
    use crate::wire::{DESKTOP_PLAN_CONTROL as CONTROL, read_frame};

    struct ResumeModel;
    impl Model for ResumeModel {
        fn round(&mut self, input: &[Value], _: &[Value], _: &str,
                 _: &mut dyn FnMut(&str) -> Result<()>) -> Result<Round> {
            let messages = serde_json::to_string(input)?;
            assert!(messages.contains("繼續磁碟核對"));
            assert!(!messages.contains("另一則對話的內容"));
            Ok(Round { text: "已接續磁碟核對".into(), items: vec![] })
        }
    }

    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let target = store.desktop.current.clone();
    let previous = store.begin_reply(target.clone(), Message {
        role: "user".into(), content: "繼續磁碟核對".into(),
    })?;
    store.recover_reply()?;
    store.update(|desktop| {
        desktop.new_thread();
        desktop.advanced_home = false;
        desktop.threads.last_mut().unwrap().messages.push(Message {
            role: "user".into(), content: "另一則對話的內容".into(),
        });
        Ok(())
    })?;
    let home = store.desktop.current.clone();
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    let request = |serial: u32, run: &str, suffix: &str| Frame(CONTROL,
        format!("{serial}\t{}\tresume-reply\t{target}\t{run}{suffix}", retention_clock().as_millis()+2400));
    let wrong_run = uuid::Uuid::new_v4().to_string();
    for (serial, run, suffix, response) in [
        (1, previous.run.as_str(), "", "1\tc"),
        (2, wrong_run.as_str(), "\topen", "2\tt"),
        (3, previous.run.as_str(), "\topen", "3\tl"),
    ] {
        session.handle(&request(serial, run, suffix))?;
        let Frame(kind, payload) = read_frame(&mut peer)?;
        assert_eq!((kind, payload.as_str()), (CONTROL, response));
        assert_eq!(session.store.desktop.current, home);
        assert!(!session.store.desktop.advanced_home);
        assert!(!dir.path().join("pending-reply.json").exists());
    }
    session.provider = Some(("測試".into(), Box::new(ResumeModel)));
    let snapshot = dir.path().join("desktop.json");
    let backup = dir.path().join("desktop-test.json");
    fs::rename(&snapshot, &backup)?;
    fs::create_dir(&snapshot)?;
    session.handle(&request(4, &previous.run, "\topen"))?;
    let Frame(kind, payload) = read_frame(&mut peer)?;
    assert_eq!((kind, payload.as_str()), (CONTROL, "4\te"));
    assert_eq!(session.store.desktop.current, home);
    assert!(!dir.path().join("pending-reply.json").exists());
    fs::remove_dir(&snapshot)?;
    fs::rename(&backup, &snapshot)?;

    session.handle(&request(5, &previous.run, "\topen"))?;
    let Frame(kind, payload) = read_frame(&mut peer)?;
    assert_eq!((kind, payload.as_str()), (b'@', "advanced"));
    let Frame(kind, payload) = read_frame(&mut peer)?;
    assert_eq!((kind, payload.as_str()), (b'C', target.as_str()));
    let receipt = wait_frame(&mut peer, |frame| frame.0 == CONTROL)?.1;
    let run = receipt.strip_prefix(&format!("5\ts\t{target}\t{}\t", previous.run))
        .context("未收到指定對話的接續確認")?;
    assert!(uuid::Uuid::parse_str(run).is_ok() && run != previous.run);
    assert_eq!(wait_frame(&mut peer, |frame| frame.0 == b'a')?.1, "已接續磁碟核對");
    let active = session.store.desktop.active()?;
    assert_eq!(active.id, target);
    assert_eq!(active.question_runs(1).unwrap(), [previous.run.as_str(), run]);
    assert!(active.resumable_run().is_none());
    assert_eq!(active.messages.len(), 2);
    assert_eq!(session.store.desktop.threads.iter().find(|thread| thread.id == home).unwrap().messages.len(), 1);

    session.store.select_thread(&home)?;
    session.handle(&request(6, &previous.run, "\topen"))?;
    assert_eq!(wait_frame(&mut peer, |frame| frame.0 == CONTROL)?.1, "6\tt");
    assert_eq!(session.store.desktop.current, home);
    Ok(())
}

#[test]
fn followups_start_as_independent_replies_in_the_original_thread() -> Result<()> {
    use crate::store::followups::{FollowUps, read};

    struct FollowupModel;
    impl Model for FollowupModel {
        fn round(&mut self, input: &[Value], _: &[Value], _: &str,
                 _: &mut dyn FnMut(&str) -> Result<()>) -> Result<Round> {
            let transcript = serde_json::to_string(input)?;
            assert!(transcript.contains("第一則提問") && transcript.contains("第一則回覆"));
            assert!(transcript.contains("獨立的後續提問") && !transcript.contains("不同對話的歷史"));
            Ok(Round { text: "第二則回覆".into(), items: vec![] })
        }
    }

    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let thread = store.desktop.current.clone();
    let pending = store.begin_reply(thread.clone(), Message { role: "user".into(), content: "第一則提問".into() })?;
    let (receipt, _) = FollowUps::new(dir.path()).enqueue(&thread, &pending.run, "獨立的後續提問")?;
    let run = receipt.strip_prefix("s\t").unwrap();
    store.finish_reply(pending, "第一則回覆".into())?;
    store.update(|desktop| {
        desktop.new_thread();
        desktop.set_home_mode(HomeMode::Agent);
        desktop.active()?;
        desktop.threads.last_mut().unwrap().messages.push(Message {
            role: "user".into(), content: "不同對話的歷史".into(),
        });
        Ok(())
    })?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    session.provider = Some(("測試".into(), Box::new(FollowupModel)));
    let frame = || Frame(crate::wire::REPLY_FOLLOWUP, format!("dispatch\t{}\t{thread}\t{run}",
        retention_clock().as_millis() + 2300));
    session.handle(&Frame(crate::wire::REPLY_FOLLOWUP, "enable".into()))?;
    session.handle(&frame())?;
    assert_eq!(read(dir.path())?.len(), 1);
    session.store.select_thread(&thread)?;
    session.handle(&frame())?;
    assert_eq!(session.store.desktop.active()?.messages.len(), 4);
    assert!(read(dir.path())?.is_empty());
    session.handle(&frame())?;
    assert_eq!(session.store.desktop.active()?.messages.len(), 4);
    assert_eq!(session.store.desktop.active()?.messages[3].content, "第二則回覆");
    assert!(session.store.desktop.active()?.reply_attempts.iter().any(|attempt| attempt.run_id == run));
    let Frame(_, start) = wait_frame(&mut peer, |frame| frame.0 == b'&' && frame.1 == "Q")?;
    assert_eq!(start, "Q");
    let Frame(kind, state) = crate::wire::read_frame(&mut peer)?;
    assert_eq!((kind, state), (crate::wire::REPLY_FOLLOWUP, format!("state\t{thread}\t0\t\t0\t")));
    loop {
        let frame = crate::wire::read_frame(&mut peer)?;
        assert_ne!(frame.0, b'K');
        if frame.0 == b'&' && frame.1.is_empty() { break; }
    }
    Ok(())
}

#[test]
fn native_schema_is_separate_from_history_and_only_applies_to_one_reply() -> Result<()> {
    use crate::wire::DESKTOP_PLAN_CONTROL as CONTROL;
    use serde_json::json;
    let dir = tempfile::tempdir()?;
    let store = Store::open(dir.path())?;
    let initial = store.desktop.threads.len();
    let fresh = crate::store::Desktop::new_thread_id();
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(4)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    let frame = |nonce, command: &str| Frame(CONTROL, format!("{nonce}\t{}\t{command}", retention_clock().as_millis()+2400));
    let prompt = "回傳數量\n\t物品有三件";
    let schema = json!({"type":"object","properties":{"件數":{"type":"integer","description":"僅限本次規格\t欄位"}},"required":["件數"],"additionalProperties":false});
    let command = |raw: &str, action: &str| format!("start-schema-reply\t{fresh}\t{raw}\t{action}\t{prompt}");
    session.provider = Some(("不支援".into(), Box::new(Echo(RefCell::default()))));
    for (i, raw, action, error) in [
        (1, "true", "start-new-reply", "i"),
        (2, r#"{"type":"object","type":"array"}"#, "start-new-reply", "i"),
        (3, r#"{"$ref":"outside"}"#, "start-new-reply", "i"),
        (4, "{}", "delete-thread", "i"),
        (5, "{}", "start-new-reply", "unsupported-schema"),
    ] {
        session.handle(&frame(i, &command(raw, action)))?;
        assert_eq!(wait_frame(&mut peer, |f| f.0 == CONTROL)?.1, format!("{i}\t{error}"));
        assert_eq!(session.store.desktop.threads.len(), initial);
        assert!(!dir.path().join("pending-reply.json").exists());
    }
    let endpoint = tiny_http::Server::http("127.0.0.1:0").map_err(|e| anyhow::anyhow!("{e}"))?;
    let base = format!("http://{}/v1", endpoint.server_addr());
    let http = crate::http::Http::new(std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false)))?.loopback()?;
    let model = crate::models::responses::Responses::new(http, &base, "key".into(), "test".into());
    session.provider = Some(("測試".into(), Box::new(model)));
    let start = command(&schema.to_string(), "start-effort-reply\tstart-new-reply\tlow");
    let worker = std::thread::spawn(move || {
        for (i, text) in [r#"{"件數":3}"#, "正常回覆"].into_iter().enumerate() {
            let mut request = endpoint.recv_timeout(Duration::from_secs(5)).unwrap().unwrap();
            assert_eq!(request.url(), "/v1/responses");
            let body: Value = serde_json::from_reader(request.as_reader()).unwrap();
            assert!(!body["input"].to_string().contains("僅限本次規格"));
            if i == 0 {
                assert_eq!(body["text"], json!({"format":{"type":"json_schema","name":"agenticos_reply","strict":true,"schema":schema}}));
                assert_eq!(body["reasoning"]["effort"], "low");
            } else {
                assert!(body.get("text").is_none() && body.get("reasoning").is_none());
            }
            let reply = json!({"type":"response.completed","response":{"status":"completed","output":[
                {"type":"message","role":"assistant","content":[{"type":"output_text","text":text}]}
            ]}});
            request.respond(tiny_http::Response::from_string(format!("data: {reply}\n\n"))).unwrap();
        }
    });
    for (i, cmd) in [(6, start), (7, format!("start-reply\t{fresh}\t回到一般文字"))] {
        session.handle(&frame(i, &cmd))?;
        assert!(wait_frame(&mut peer, |f| f.0 == CONTROL)?.1.starts_with(&format!("{i}\ts\t{fresh}\t")));
        wait_frame(&mut peer, |f| f.0 == b'&' && f.1.is_empty())?;
    }
    worker.join().unwrap();
    let active = session.store.desktop.active()?;
    assert_eq!(active.messages[0].content, prompt);
    assert_eq!(active.messages[1].content, r#"{"件數":3}"#);
    assert_eq!(active.messages[3].content, "正常回覆");
    assert!(!fs::read_to_string(dir.path().join("desktop.json"))?.contains("僅限本次規格"));
    Ok(())
}

#[test]
fn cli_starts_a_saved_prompt_in_the_requested_conversation() -> Result<()> {
    use crate::wire::{DESKTOP_PLAN_CONTROL as CONTROL, read_frame};

    struct SendModel {
        peer: UnixStream,
        journal: PathBuf,
        thread: String,
        prompt: &'static str,
        nonce: u32,
        fail: bool,
        existing: bool,
        forked: bool,
    }
    impl Model for SendModel {
        fn round(&mut self, input: &[Value], _: &[Value], _: &str,
                 _: &mut dyn FnMut(&str) -> Result<()>) -> Result<Round> {
            let pending: PendingReply = serde_json::from_slice(&fs::read(&self.journal)?)?;
            let receipt = wait_frame(&mut self.peer, |frame| frame.0 == CONTROL || frame.0 == b'K')?;
            assert_eq!(receipt.0, CONTROL);
            assert_eq!(receipt.1, format!("{}\ts\t{}\t{}", self.nonce, self.thread, pending.run));
            assert_eq!(pending.identity().0, self.thread);
            assert_eq!(pending.question.content, self.prompt);
            assert!(!pending.is_resume());
            let payload = serde_json::to_string(input)?;
            assert_eq!(payload.contains("目標對話的歷史"), self.existing);
            assert!(payload.contains("請盤點磁碟"));
            assert!(!payload.contains("別的對話內容"));
            if self.forked { assert!(!payload.contains("已完成盤點")); }
            let desktop: crate::store::Desktop = serde_json::from_slice(&fs::read(self.journal.with_file_name("desktop.json"))?)?;
            assert_eq!(desktop.current, self.thread);
            if self.fail { return Err(fault("api_error")); }
            Ok(Round { text: "已完成盤點".into(), items: vec![] })
        }
    }

    const PROMPT: &str = "請盤點磁碟\n\t保留縮排\n";
    let dir = tempfile::tempdir()?;
    let journal = dir.path().join("pending-reply.json");
    let mut store = Store::open(dir.path())?;
    let target = store.desktop.current.clone();
    store.update(|desktop| {
        desktop.threads[0].messages.push(Message { role: "user".into(), content: "目標對話的歷史".into() });
        desktop.new_thread();
        desktop.threads.last_mut().unwrap().archived = true;
        desktop.new_thread();
        desktop.threads.last_mut().unwrap().messages.push(Message { role: "user".into(), content: "別的對話內容".into() });
        Ok(())
    })?;
    let archived = store.desktop.threads[1].id.clone();
    let other = store.desktop.current.clone();
    let fresh = crate::store::Desktop::new_thread_id();
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    let request = |nonce: u32, id: &str, text: &str, expired: bool, new: bool| {
        let deadline = if expired { 0 } else { retention_clock().as_millis()+2400 };
        let action = if new { "start-new-reply" } else { "start-reply" };
        Frame(CONTROL, format!("{nonce}\t{deadline}\t{action}\t{id}\t{text}"))
    };
    for (nonce, id, text, expired, new, rejection) in [
        (1, target.as_str(), PROMPT, true, false, "x"),
        (2, target.as_str(), " \n", false, false, "i"),
        (3, target.as_str(), "\0", false, false, "i"),
        (4, archived.as_str(), PROMPT, false, false, "t"),
        (5, "missing", PROMPT, false, false, "t"),
        (6, target.as_str(), PROMPT, false, false, "l"),
        (9, "bad", PROMPT, false, true, "t"),
        (10, fresh.as_str(), PROMPT, false, true, "l"),
    ] {
        session.handle(&request(nonce, id, text, expired, new))?;
        let Frame(kind, data) = read_frame(&mut peer)?;
        assert_eq!((kind, data), (CONTROL, format!("{nonce}\t{rejection}")));
        assert_eq!(session.store.desktop.current, other);
        assert_eq!(session.store.desktop.threads.len(), 3);
        assert!(!journal.exists());
    }
    for (nonce, fail) in [(7, false), (8, true)] {
        session.provider = Some(("測試".into(), Box::new(SendModel {
            peer: peer.try_clone()?, journal: journal.clone(), thread: target.clone(), prompt: PROMPT, nonce, fail, existing: true, forked: false,
        })));
        session.handle(&request(nonce, &target, PROMPT, false, false))?;
        loop {
            let Frame(kind, data) = read_frame(&mut peer)?;
            assert_ne!(kind, b'K', "CLI 提問造成清除桌面草稿");
            if kind == REPLY_INSTRUCTION { assert!(data.ends_with("\t0")); }
            if kind == b'&' && data.is_empty() { break; }
        }
        let active = session.store.desktop.active()?;
        assert_eq!(active.id, target);
        assert_eq!(active.messages[1].content, PROMPT);
        assert_eq!(active.messages[2].content, "已完成盤點");
        assert_eq!(active.messages.len(), if fail { 4 } else { 3 });
        assert_eq!(active.resumable_run().is_some(), fail);
        assert!(!journal.exists());
    }
    session.provider = Some(("測試".into(), Box::new(SendModel {
        peer: peer.try_clone()?, journal: journal.clone(), thread: fresh.clone(), prompt: PROMPT,
        nonce: 11, fail: false, existing: false, forked: false,
    })));
    session.handle(&request(11, &fresh, PROMPT, false, true))?;
    loop {
        let Frame(kind, data) = read_frame(&mut peer)?;
        assert_ne!(kind, b'K', "建立新對話造成清除桌面草稿");
        if kind == b'&' && data.is_empty() { break; }
    }
    let active = session.store.desktop.active()?;
    assert_eq!(active.id, fresh);
    assert_eq!(active.messages.len(), 2);
    assert_eq!(active.messages[0].content, PROMPT);
    assert_eq!(active.messages[1].content, "已完成盤點");
    session.handle(&request(12, &fresh, PROMPT, false, true))?;
    assert_eq!(wait_frame(&mut peer, |frame| frame.0 == CONTROL)?.1, "12\tt");
    assert_eq!(session.store.desktop.threads.len(), 4);
    assert!(!journal.exists());
    let fork = crate::store::Desktop::new_thread_id();
    let replacement = "請盤點磁碟（唯讀）\n\t列出結果";
    let fork_request = |nonce, source: &str, index| Frame(CONTROL,
        format!("{nonce}\t{}\tstart-fork-reply\t{fork}\t{source}\t{index}\t{replacement}", retention_clock().as_millis()+2400));
    for (nonce, source, index, status) in [(13, &target, 3, "m"), (14, &archived, 1, "t"), (15, &target, 500, "m")] {
        session.handle(&fork_request(nonce, source, index))?;
        assert_eq!(wait_frame(&mut peer, |frame| frame.0 == CONTROL)?.1, format!("{nonce}\t{status}"));
        assert_eq!(session.store.desktop.threads.len(), 4);
        assert!(!journal.exists());
    }
    session.provider = Some(("測試".into(), Box::new(SendModel {
        peer: peer.try_clone()?, journal: journal.clone(), thread: fork.clone(), prompt: replacement,
        nonce: 16, fail: false, existing: true, forked: true,
    })));
    session.handle(&fork_request(16, &target, 2))?;
    wait_frame(&mut peer, |f| f.0 == b'&' && f.1.is_empty())?;
    let branch = session.store.desktop.active()?;
    assert_eq!(branch.id, fork);
    assert_eq!(branch.messages.len(), 3);
    assert_eq!(branch.messages[1].content, replacement);
    assert_eq!(branch.origin.as_ref().unwrap().thread_id, target);
    assert_eq!(branch.origin.as_ref().unwrap().message_index, 2);
    drop(session);
    let saved = Store::open(dir.path())?;
    assert_eq!(saved.desktop.current, fork);
    assert!(saved.desktop.threads.iter().find(|t| t.id == target).unwrap().resumable_run().is_some());
    assert_eq!(saved.desktop.threads.iter().find(|t| t.id == other).unwrap().messages.len(), 1);
    Ok(())
}

#[test]
fn searching_an_old_message_opens_its_page_and_can_return_to_latest() -> Result<()> {
    use crate::wire::APP_LAUNCHER;
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let thread = store.desktop.current.clone();
    store.update(|desktop| {
        desktop.threads[0].messages = (1..=40).map(|n| Message {
            role: if n % 2 == 0 { "assistant" } else { "user" }.into(),
            content: format!("原始訊息 {n:02}{}", if n == 9 { " 驗收記號" } else { "" }),
        }).collect();
        desktop.threads[0].pinned = true;
        for _ in 0..12 {
            desktop.new_thread();
        }
        Ok(())
    })?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store,Api::new()?,Wire::new(host)?,Box::new(Speech(Default::default())));
    session.handle(&Frame(APP_LAUNCHER,"chats\t11\t0\t驗收記號".into()))?;
    let found = wait_frame(&mut peer, |frame| frame.0 == APP_LAUNCHER)?;
    assert!(found.1.contains(&format!("\n{thread}\t9\t")) && found.1.contains("驗收記號"));
    let reference = format!("agenticos:conversation/{thread}#9");
    session.handle(&Frame(APP_LAUNCHER,format!("chats\t12\t0\t{reference}")))?;
    let found = wait_frame(&mut peer, |frame| frame.0 == APP_LAUNCHER)?;
    assert_eq!(found.1.lines().count(), 2);
    assert!(found.1.starts_with(&format!("chat-results\t12\t0\n{thread}\t9\t")));
    assert!(found.1.contains("驗收記號"));
    session.handle(&Frame(APP_LAUNCHER,format!("open-chat\t{thread}\t9")))?;
    let mut notes = Vec::new();
    loop {
        let Frame(kind, payload) = crate::wire::read_frame(&mut peer)?;
        if matches!(kind,b'u' | b'a') { notes.push(payload); }
        else if kind == APP_LAUNCHER {
            assert_eq!(payload,"chat-history\t9\t40");
            break;
        }
    }
    assert_eq!(notes.len(),9);
    assert_eq!(notes.last().unwrap(),"原始訊息 09 驗收記號");
    assert_eq!(session.store.desktop.current,thread);
    assert_eq!(session.store.desktop.active()?.messages.len(),40);
    assert_eq!(session.thread_page, 0);
    assert!(wait_frame(&mut peer, |frame| frame.0 == b'I')?.1.starts_with(&format!("{thread}\t")));
    session.handle(&Frame(APP_LAUNCHER,"chat-latest".into()))?;
    let latest = wait_frame(&mut peer, |frame| frame.0 == b'a' && frame.1 == "原始訊息 40")?;
    assert_eq!(latest.1,"原始訊息 40");
    assert!(session.store.desktop.advanced_home);
    Ok(())
}

#[test]
fn conversation_open_validates_the_anchor_and_keeps_navigation_out_of_reply_history() -> Result<()> {
    use crate::wire::DESKTOP_PLAN_CONTROL as CONTROL;
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let thread = store.desktop.current.clone();
    store.update(|desktop| {
        desktop.threads[0].messages = (1..=32).map(|index| Message {
            role: if index == 2 { "tool" } else { "user" }.into(),
            content: format!("保存訊息 {index}"),
        }).collect();
        desktop.new_thread();
        desktop.set_home_mode(HomeMode::Desktop);
        Ok(())
    })?;
    let initial = store.desktop.current.clone();
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store,Api::new()?,Wire::new(host)?,Box::new(Speech(Default::default())));
    session.native_provider = true;
    let call = |session: &mut Session, peer: &mut UnixStream, ticket: u32, id: &str, at: &str| -> Result<String> {
        let deadline = retention_clock().as_millis()+2000;
        session.handle(&Frame(CONTROL,format!("{ticket}\t{deadline}\topen-thread\t{id}\t{at}")))?;
        let prefix = format!("{ticket}\t");
        let response = wait_frame(peer, |f| f.0 == CONTROL && f.1.starts_with(&prefix))?;
        Ok(response.1[prefix.len()..].into())
    };
    assert_eq!(call(&mut session,&mut peer,1,"不存在","latest")?, "t");
    assert_eq!(call(&mut session,&mut peer,2,&thread,"0")?, "i");
    assert_eq!(call(&mut session,&mut peer,3,&thread,"2")?, "m");
    assert_eq!(call(&mut session,&mut peer,4,&thread,"99")?, "m");
    assert_eq!(session.store.desktop.current,initial);
    assert_eq!(session.store.desktop.home_mode(),HomeMode::Desktop);
    assert_eq!(call(&mut session,&mut peer,5,&thread,"7")?, format!("s\t{thread}\t7"));
    assert_eq!(session.store.desktop.current,thread);
    assert_eq!(session.store.desktop.home_mode(),HomeMode::Agent);
    assert_eq!(session.conversation_messages,[1,3,4,5,6,7]);
    assert!(session.conversation_bounds.unwrap().newer);
    assert_eq!(call(&mut session,&mut peer,6,&thread,"latest")?, format!("s\t{thread}\t0"));
    assert_eq!(session.conversation_messages.last(),Some(&32));
    assert!(!session.conversation_bounds.unwrap().newer);
    assert_eq!(session.store.desktop.active()?.messages.len(),32);
    assert!(session.store.desktop.active()?.reply_attempts.is_empty());
    assert!(session.store.set_thread_archived(&thread,true)?);
    assert_eq!(call(&mut session,&mut peer,7,&thread,"7")?, "a");
    assert_eq!(session.store.desktop.current,initial);
    assert!(session.store.desktop.active()?.messages.is_empty());
    Ok(())
}

#[test]
fn conversation_history_pages_use_visible_message_anchors_and_reject_stale_requests() -> Result<()> {
    use crate::wire::APP_LAUNCHER;
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let id = store.desktop.current.clone();
    store.update(|desktop| {
        desktop.set_home_mode(HomeMode::Agent);
        desktop.threads[0].messages = (1..=80).map(|index| Message {
            role: if index % 10 == 0 { "tool" } else { "user" }.into(),
            content: index.to_string(),
        }).collect();
        Ok(())
    })?;
    let saved = std::fs::read(dir.path().join("desktop.json"))?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(store,Api::new()?,Wire::new(host)?,Box::new(Speech(Default::default())));
    session.native_provider = true;

    fn receive(peer: &mut UnixStream, metadata: &str, range: std::ops::RangeInclusive<usize>) -> Result<()> {
        let mut visible = Vec::new();
        loop {
            let Frame(kind, payload) = crate::wire::read_frame(peer)?;
            if kind == b'u' { visible.push(payload.parse::<usize>()?); }
            if kind == CONVERSATION_EDIT && payload.starts_with("history-page\t") {
                assert_eq!(payload, metadata);
                break;
            }
        }
        assert_eq!(visible, range.filter(|index| index % 10 != 0).collect::<Vec<_>>());
        Ok(())
    }

    session.open_thread()?;
    receive(&mut peer,&format!("history-page\t{id}\t1\t1\t0\t0"),54..=79)?;
    session.handle(&Frame(APP_LAUNCHER,format!("chat-page\t{id}\t1\tolder")))?;
    receive(&mut peer,&format!("history-page\t{id}\t2\t1\t1\t0"),27..=53)?;
    session.handle(&Frame(APP_LAUNCHER,format!("chat-page\t{id}\t1\tolder")))?;
    assert_eq!(wait_frame(&mut peer,|f| f.0 == CONVERSATION_EDIT && f.1.starts_with("history-rejected"))?.1,
               format!("history-rejected\t{id}\t1"));
    session.handle(&Frame(APP_LAUNCHER,format!("chat-page\t{id}\t2\tolder")))?;
    receive(&mut peer,&format!("history-page\t{id}\t3\t0\t1\t0"),1..=26)?;
    session.handle(&Frame(APP_LAUNCHER,format!("chat-page\t{id}\t3\tnewer")))?;
    receive(&mut peer,&format!("history-page\t{id}\t4\t1\t1\t1"),27..=53)?;
    session.handle(&Frame(APP_LAUNCHER,format!("chat-page\t{id}\t4\tlatest")))?;
    receive(&mut peer,&format!("history-page\t{id}\t5\t1\t0\t0"),54..=79)?;
    assert_eq!(std::fs::read(dir.path().join("desktop.json"))?, saved);
    Ok(())
}

#[test]
fn branching_uses_the_displayed_message_and_isolates_the_next_agent_turn() -> Result<()> {
    struct BranchModel;
    impl Model for BranchModel {
        fn round(&mut self, input: &[Value], _: &[Value], _: &str,
                 _: &mut dyn FnMut(&str) -> Result<()>) -> Result<Round> {
            let prompt = serde_json::to_string(input)?;
            assert!(prompt.contains("來源訊息 09") && prompt.contains("分支的新問題"));
            assert!(!prompt.contains("來源訊息 10") && !prompt.contains("工具內部資料"));
            Ok(Round { text:"分支的新答覆".into(), items:vec![] })
        }
    }

    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let source = store.desktop.current.clone();
    store.update(|desktop| {
        desktop.language = "zh-TW".into();
        let thread = &mut desktop.threads[0];
        thread.title = "產品規劃".into();
        thread.pinned = true;
        thread.messages = (1..=40).map(|i| Message {
            role: if i == 8 { "tool" } else if i % 2 == 0 { "assistant" } else { "user" }.into(),
            content: if i == 8 { "工具內部資料".into() } else { format!("來源訊息 {i:02}") },
        }).collect();
        desktop.observations.push(crate::store::Observation {
            thread:source.clone(),run:"source-run".into(),call:"call".into(),name:"stat".into(),
            arguments:"cli {}".into(),result:"工具內部資料".into(),duration_ms:None,
            recorded_at_ms: None,
            guest_outcome:None,not_dispatched:false,
        });
        Ok(())
    })?;
    let (socket, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(store,Api::new()?,Wire::new(socket)?,Box::new(Speech(Default::default())));
    session.native_provider = true;
    session.provider = Some(("stub".into(),Box::new(BranchModel)));
    session.open_thread()?;
    let page = |frame: &Frame| frame.0 == CONVERSATION_EDIT && frame.1.starts_with("branch-page\t");
    let first = wait_frame(&mut peer,page)?.1;
    assert!(first.starts_with(&format!("branch-page\t{source}\t1\t0\t17")));

    session.handle(&Frame(crate::wire::APP_LAUNCHER,format!("open-chat\t{source}\t9")))?;
    let selected = wait_frame(&mut peer,page)?.1;
    assert_eq!(selected,format!("branch-page\t{source}\t2\t0\t1\t2\t3\t4\t5\t6\t7\t9"));
    for (nonce, selection) in [(1,"1:9"),(2,"2:8"),(3,"2:10")] {
        session.handle(&Frame(CONVERSATION_EDIT,format!("{nonce}\t{source}\tbranch\t{selection}")))?;
        assert_eq!(wait_frame(&mut peer,|f| f.0 == CONVERSATION_EDIT && f.1.starts_with("done\t"))?.1,
                   format!("done\t{nonce}\tstale"));
    }
    session.handle(&Frame(CONVERSATION_EDIT,format!("4\t{source}\tbranch\t2:9")))?;
    let branch = session.store.desktop.active()?;
    let branch_id = branch.id.clone();
    let origin = branch.origin.as_ref().unwrap();
    assert_ne!(branch_id,source);
    assert_eq!((&origin.thread_id,origin.message_index),(&source,9));
    assert_eq!(branch.title,"分支 · 產品規劃");
    assert_eq!(branch.messages.len(),8);
    assert!(!branch.pinned && branch.resumable_run().is_none());
    assert_eq!(session.store.desktop.observations.len(),1);
    assert_eq!(session.store.desktop.observations[0].thread,source);
    wait_frame(&mut peer,|f| f.0 == CONVERSATION_EDIT && f.1 == "done\t4\tok")?;
    session.handle(&Frame(CONVERSATION_EDIT,format!("4\t{source}\tbranch\t2:9")))?;
    assert_eq!(session.store.desktop.threads.len(),2);
    wait_frame(&mut peer,|f| f.0 == CONVERSATION_EDIT && f.1 == "done\t4\tstale")?;

    session.handle(&Frame(b'Q',"分支的新問題".into()))?;
    assert_eq!(session.store.desktop.active()?.messages.last().unwrap().content,"分支的新答覆");
    assert_eq!(session.store.desktop.threads[0].messages.len(),40);
    let disk = conversation_export::snapshot(dir.path())?;
    assert_eq!(disk.threads[1].origin.as_ref().unwrap().message_index,9);
    let revision = session.conversation_revision;
    session.handle(&Frame(CONVERSATION_EDIT,format!("5\t{branch_id}\torigin\t{revision}")))?;
    assert_eq!(wait_frame(&mut peer,|f| f.0 == crate::wire::APP_LAUNCHER && f.1.starts_with("chat-history\t"))?.1,"chat-history\t9\t40");
    assert_eq!(session.store.desktop.current,source);

    let revision = session.conversation_revision;
    session.handle(&Frame(CONVERSATION_EDIT,format!("7\t{source}\tbranch-latest\t{revision}")))?;
    wait_frame(&mut peer,|f| f.0 == CONVERSATION_EDIT && f.1 == "done\t7\tok")?;
    let latest = session.store.desktop.active()?;
    assert_eq!(latest.messages.len(),39);
    assert_eq!(latest.messages.last().unwrap().content,"來源訊息 40");
    assert_eq!(latest.origin.as_ref().unwrap().message_index,40);

    session.handle(&Frame(b'O',branch_id.clone()))?;
    session.handle(&Frame(b'z',source.clone()))?;
    let revision = session.conversation_revision;
    session.handle(&Frame(CONVERSATION_EDIT,format!("6\t{branch_id}\torigin\t{revision}")))?;
    assert_eq!(wait_frame(&mut peer,|f| f.0 == CONVERSATION_EDIT && f.1 == "done\t6\tmissing")?.1,"done\t6\tmissing");
    assert_eq!(session.store.desktop.active()?.id,branch_id);
    Ok(())
}

#[test]
fn usage_preview_uses_the_configured_model_and_does_not_save_the_draft() -> Result<()> {
    struct PreviewModel;
    impl Model for PreviewModel {
        fn dialogue_byte_budget(&self) -> Option<usize> {
            Some(crate::agent::LOCAL_DIALOGUE_WINDOW_BYTES)
        }
        fn round(
            &mut self, _: &[Value], _: &[Value], _: &str, _: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            panic!("上下文預覽不應呼叫模型");
        }
    }
    let dir = tempfile::tempdir()?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut store = Store::open(dir.path())?;
    store.update(|desktop| {
        let current = desktop.current.clone();
        let thread = desktop.threads.iter_mut().find(|thread| thread.id == current).unwrap();
        thread.messages.push(Message { role: "user".into(), content: "已有訊息".into() });
        Ok(())
    })?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    let before = fs::read(dir.path().join("desktop.json"))?;
    session.provider = Some(("Test".into(), Box::new(PreviewModel)));
    session.handle(&Frame(b'g', "v1\t7\t未送出的草稿\n換行".into()))?;
    let Frame(kind, usage) = crate::wire::read_frame(&mut peer)?;
    assert_eq!(kind, b'g');
    let fields: Vec<_> = usage.split('\t').collect();
    assert_eq!(&fields[3..7], ["v1", "7", "1", "1"]);
    assert_eq!(fields[8], "12288");
    assert_eq!(fields[9], "1");
    assert!(!usage.contains("未送出"));
    assert_eq!(fs::read(dir.path().join("desktop.json"))?, before);
    session.handle(&Frame(b'g', String::new()))?;
    assert_eq!(crate::wire::read_frame(&mut peer)?.1, "1\t0\t0");
    Ok(())
}

#[test]
fn usage_preview_and_sent_dialogue_account_for_the_global_memory_prefix() -> Result<()> {
    struct Probe { budget: usize, preview: usize, retained: usize }
    impl Model for Probe {
        fn dialogue_byte_budget(&self) -> Option<usize> { Some(self.budget) }
        fn round(
            &mut self, input: &[Value], _: &[Value], _: &str, _: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            let dialogue: Vec<_> = input.iter()
                .filter(|item| matches!(item["role"].as_str(), Some("user" | "assistant")))
                .collect();
            assert!(dialogue[0]["content"][0]["text"].as_str().unwrap().contains("計量單位"));
            assert_eq!(dialogue.last().unwrap()["content"], "目前問題");
            assert_eq!(dialogue.len(), self.retained + 2);
            assert_eq!(serde_json::to_vec(&dialogue)?.len(), self.preview);
            assert!(self.preview <= self.budget);
            Ok(Round { text: "已驗證".into(), items: vec![] })
        }
    }
    for budget in [crate::agent::LOCAL_DIALOGUE_WINDOW_BYTES, crate::agent::DIALOGUE_WINDOW_BYTES] {
        let dir = tempfile::tempdir()?;
        let (host, mut peer) = UnixStream::pair()?;
        peer.set_read_timeout(Some(Duration::from_secs(3)))?;
        let mut store = Store::open(dir.path())?;
        store.update(|desktop| {
            for i in 0..10 {
                desktop.threads[0].messages.push(Message {
                    role: if i % 2 == 0 { "user" } else { "assistant" }.into(),
                    content: "a".repeat(budget / 10 - 70),
                });
            }
            Ok(())
        })?;
        let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
        session.provider = Some(("測試".into(), Box::new(Probe { budget, preview: 0, retained: 0 })));
        let request = Frame(b'g', "v1\t7\t目前問題".into());
        session.handle(&request)?;
        let usage = wait_frame(&mut peer, |f| f.0 == b'g')?.1;
        assert_eq!(usage.split('\t').nth(6), Some("10"));
        session.store.remember("units", &"計量單位\n\\\"".repeat(40))?;
        session.handle(&request)?;
        let usage = wait_frame(&mut peer, |f| f.0 == b'g')?.1;
        assert!(!usage.contains("計量單位"));
        let fields: Vec<_> = usage.split('\t').collect();
        let retained = fields[6].parse::<usize>()?;
        assert!(retained > 0 && retained < 10 && retained % 2 == 0);
        session.provider = Some(("測試".into(), Box::new(Probe {
            budget, preview: fields[7].parse()?, retained,
        })));
        let drain = std::thread::spawn(move || std::io::copy(&mut peer, &mut std::io::sink()));
        session.query("目前問題")?;
        drop(session);
        drain.join().unwrap()?;
    }
    Ok(())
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
            if (frame.0 == crate::wire::APP_GAME || (frame.0 == crate::wire::APP_DOCUMENT && frame.1 == "board-record")) && frames.send(frame.1).is_err() {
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
    assert_eq!(received.recv_timeout(Duration::from_secs(2))?, "board-record");
    let request = format!("29|1{}|1,360,-1", "0".repeat(360));
    session.handle(&Frame(crate::wire::APP_GAME, request.clone()))?;
    let wait = Instant::now() + Duration::from_secs(2);
    while session.game_reply.is_some() && Instant::now() < wait {
        std::thread::sleep(Duration::from_millis(5));
        session.game_tick()?;
    }
    assert_eq!(received.recv_timeout(Duration::from_secs(2))?, "29|360");
    session.handle(&Frame(crate::wire::APP_GAME, format!("@12\tgames.go\t{request}")))?;
    session.app_generation += 1;
    let wait = Instant::now() + Duration::from_secs(2);
    while session.game_reply.is_some() && Instant::now() < wait {
        std::thread::sleep(Duration::from_millis(5));
        session.game_tick()?;
    }
    assert_eq!(received.recv_timeout(Duration::from_secs(2))?, "@12\t29|360");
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
    let mut headless = store.desktop.apps["studio.notebook"].clone();
    assert!(!CatalogRequest::system_tool(&headless));
    headless.manifest.fields.clear();
    headless.manifest.actions.clear();
    assert!(CatalogRequest::system_tool(&headless));
    assert!(!CatalogRequest::system_tool(&store.desktop.apps[apps::MARINE_ID]));
    assert!(!CatalogRequest::system_tool(&store.desktop.apps[crate::workspace::daily::OFFICE]));
    let game_count = store.desktop.apps.values()
        .filter(|app| app.manifest.category() == apps::Category::Games).count();
    let legacy_pages = store.desktop.apps.len().div_ceil(5);
    let media_count = store.desktop.apps.values()
        .filter(|app| app.manifest.category() == apps::Category::Media).count();
    let (socket, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(
        store,
        Api::new()?,
        Wire::new(socket)?,
        Box::new(Speech(Default::default())),
    );
    for (category, option, count) in [(7, "", 0), (7, "\tsystem", 1), (3, "", 1), (0, "", 1)] {
        session.handle(&Frame(b'F', format!("C\t8\t{category}\t80\t6\tdevelopment.uuid{option}")))?;
        let response = wait_frame(&mut peer, |frame| frame.0 == b'f')?.1;
        assert!(response.starts_with(&format!("C\t8\t{category}\t0\t0\t{count}\n")));
        assert_eq!(response.contains("development.uuid\t1\t"), count == 1);
    }
    session.handle(&Frame(b'F', "C\t1\t4\t80\t6".into()))?;
    let response = wait_frame(&mut peer, |frame| frame.0 == b'f')?.1;
    let offset = media_count - 6;
    let start = offset - (apps::CATALOG_WINDOW - 6) / 2;
    assert!(response.starts_with(&format!("C\t1\t4\t{offset}\t{start}\t{media_count}\n")));
    assert!(response.contains("studio.paint\t1\t"));
    assert!(response.contains("studio.media-54\t0\t") && !response.contains("games."));
    session.handle(&Frame(b'F', "C\t2\t5\t0\t6".into()))?;
    let response = wait_frame(&mut peer, |frame| frame.0 == b'f')?.1;
    assert!(response.starts_with(&format!("C\t2\t5\t0\t0\t{game_count}\n")));
    assert!(response.contains("games.starlight\t0\t"));
    assert!(response.contains("games.go\t0\t") && !response.contains("studio.media-"));
    session.handle(&Frame(b'I', "games.go".into()))?;
    let response = wait_frame(&mut peer, |frame| frame.0 == b'f')?.1;
    assert!(response.starts_with(&format!("C\t2\t5\t0\t0\t{game_count}\n")) && response.contains("games.go\t1\t"));
    // 已安裝的應用可能超過單一視窗。逐頁核對順序、筆數、安裝狀態和頁面重疊處。
    let mut installed = session.store.desktop.apps.iter()
        .filter(|(_, app)| app.installed && !CatalogRequest::system_tool(app))
        .map(|(id, _)| id.clone()).collect::<Vec<_>>();
    for id in ["games.go", "studio.paint", "office.shopping", "office.packing"] {
        assert!(installed.iter().any(|s| s == id));
    }
    let check_page = |response: &str, offset: usize, expected: &[String]| {
        let start = offset.saturating_sub((apps::CATALOG_WINDOW - 6) / 2);
        let mut lines = response.lines();
        assert_eq!(lines.next().unwrap(), format!("C\t3\t7\t{offset}\t{start}\t{}", expected.len()));
        let ids = lines.map(|row| {
            let mut fields = row.split('\t');
            let id = fields.next().unwrap();
            assert_eq!(fields.next(), Some("1"));
            id
        });
        assert!(ids.eq(expected.iter().skip(start).take(apps::CATALOG_WINDOW).map(String::as_str)));
    };
    for offset in (0..installed.len()).step_by(6) {
        session.handle(&Frame(b'F', format!("C\t3\t7\t{offset}\t6")))?;
        let response = wait_frame(&mut peer, |frame| frame.0 == b'f')?.1;
        check_page(&response, offset.min(installed.len().saturating_sub(6)), &installed);
    }
    session.handle(&Frame(b'F', "C\t3\t7\t0\t6".into()))?;
    check_page(&wait_frame(&mut peer, |frame| frame.0 == b'f')?.1, 0, &installed);
    session.handle(&Frame(b'Z', "games.go".into()))?;
    installed.retain(|s| s != "games.go");
    check_page(&wait_frame(&mut peer, |frame| frame.0 == b'f')?.1, 0, &installed);
    session.handle(&Frame(b'F', "C\t4\t0\t0\t6".into()))?;
    let response = wait_frame(&mut peer, |frame| frame.0 == b'f')?.1;
    assert!(response.starts_with("C\t4\t0\t0\t0\t") && response.contains("games.go\t0\t"));
    session.handle(&Frame(b'F', "C\t5\t5\t0\t6\tgAmEs 圍棋".into()))?;
    let response = wait_frame(&mut peer, |frame| frame.0 == b'f')?.1;
    assert!(response.starts_with("C\t5\t5\t0\t0\t1\ngames.go\t0\t"));
    session.handle(&Frame(b'F', "C\t6\t7\t0\t6\tgAmEs 圍棋".into()))?;
    assert_eq!(wait_frame(&mut peer, |frame| frame.0 == b'f')?.1, "C\t6\t7\t0\t0\t0\n");
    session.handle(&Frame(b'F', "0".into()))?;
    assert_eq!(wait_frame(&mut peer, |frame| frame.0 == b'f')?.1, format!("1/{legacy_pages}"));
    Ok(())
}

#[test]
fn paint_and_mail_bind_their_native_permissions_and_settings() -> Result<()> {
    let mail = crate::workspace::workbench_apps::manifest(crate::workspace::workbench_apps::MAIL)?;
    apps::parse(&format!("{}\n", serde_json::to_string_pretty(&mail)?))?;
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    store.seed(std::path::Path::new("."))?;
    let (socket, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    socket.set_write_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(
        store, Api::new()?, Wire::new(socket)?, Box::new(Speech(Default::default())),
    );
    session.native_provider = true;
    std::thread::scope(|scope| -> Result<()> {
        let desktop = scope.spawn(move || -> Result<()> {
            for role in ["paint", "mail", "mail", "mail-settings", "mail-draft", "mail-draft\t8", "paint", "!"] {
                let panel = wait_frame(&mut peer, |frame| {
                    frame.0 == crate::wire::APP_DOCUMENT && !frame.1.starts_with("window\t")
                })?;
                if role == "mail-draft" {
                    let raw = panel.1.strip_prefix("mail-draft\t7\t").unwrap();
                    let draft: serde_json::Value = serde_json::from_str(raw)?;
                    assert_eq!(draft, serde_json::json!({"to":"test+tag@example.test","subject":"中文","body":"A\nB"}));
                } else {
                    assert_eq!(panel.1, role);
                }
                if role == "!" {
                    break;
                }
                if role == "mail-draft\t8" {
                    continue;
                }
                let html = wait_frame(&mut peer, |frame| frame.0 == b'b')?;
                assert!(html.1.contains("src=\"/app.js\""));
                if role == "mail-settings" {
                    assert!(html.1.contains("accounts-pane"));
                }
            }
            Ok(())
        });
        for id in [crate::workspace::workbench_apps::PAINT, crate::workspace::workbench_apps::MAIL] {
            session.handle(&Frame(b'L', id.into()))?;
        }
        session.store.update(|desktop| desktop.install(crate::workspace::workbench_apps::MAIL, false))?;
        session.handle(&Frame(crate::wire::APP_DOCUMENT, "mail-open".into()))?;
        session.handle(&Frame(crate::wire::APP_DOCUMENT, "mail-settings".into()))?;
        session.handle(&Frame(crate::wire::APP_DOCUMENT,
            "mailto\t7\tmailto:test+tag@example.test?subject=%E4%B8%AD%E6%96%87&body=A%0D%0AB".into()))?;
        session.handle(&Frame(crate::wire::APP_DOCUMENT,
            "mailto\t8\tmailto:test@example.test?subject=%0A".into()))?;
        session.handle(&Frame(crate::wire::APP_DOCUMENT, "paint-open".into()))?;
        session.store.update(|desktop| desktop.install(crate::workspace::workbench_apps::PAINT, false))?;
        session.handle(&Frame(crate::wire::APP_DOCUMENT, "paint-open".into()))?;
        desktop.join().expect("桌面測試執行緒異常")
    })
}

#[test]
fn spatial_audio_lab_opens_the_trusted_interactive_view() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let id = crate::workspace::workbench_apps::SPATIAL_AUDIO;
    let mut previous = crate::workspace::workbench_apps::manifest(id)?;
    previous.revision -= 1;
    store.update(|desktop| {
        desktop.design(previous)?;
        desktop.install(id, true)
    })?;
    drop(store);
    let mut store = Store::open(dir.path())?;
    store.seed(std::path::Path::new("."))?;
    assert!(crate::workspace::workbench_apps::trusted(&store.desktop.apps[id]));
    let (socket, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    socket.set_write_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(
        store, Api::new()?, Wire::new(socket)?, Box::new(Speech(Default::default())),
    );
    session.native_provider = true;
    std::thread::scope(|scope| -> Result<()> {
        let desktop = scope.spawn(move || -> Result<()> {
            let command = wait_frame(&mut peer, |frame| {
                frame.0 == crate::wire::APP_DOCUMENT && !frame.1.starts_with("window\t")
            })?;
            assert_eq!(command.1, "spatial-audio");
            let script = wait_frame(&mut peer, |frame| frame.0 == b'h')?;
            assert!(script.1.contains("setPointerCapture") && script.1.len() <= crate::apps::WEB_SCRIPT_LIMIT);
            let html = wait_frame(&mut peer, |frame| frame.0 == b'b')?;
            assert!(html.1.contains("vertex-shader") && html.1.contains("雙耳聲場"));
            let dock = wait_frame(&mut peer, |frame| frame.0 == crate::wire::APP_DOCK)?;
            assert_eq!(dock.1, format!("view\tc\t{id}"));
            Ok(())
        });
        session.handle(&Frame(b'L', id.into()))?;
        desktop.join().expect("空間音訊桌面測試執行緒異常")
    })
}

#[test]
fn installed_spreadsheet_opens_xlsx_using_the_trusted_editor_bridge() -> Result<()> {
    let root = tempfile::tempdir()?;
    let mut store = Store::open(root.path())?;
    store.seed(std::path::Path::new("."))?;
    let id = crate::workspace::workbench_apps::SPREADSHEET;
    assert!(crate::workspace::workbench_apps::trusted(&store.desktop.apps[id]));
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(store,Api::new()?,Wire::new(host)?,Box::new(Speech(Default::default())));
    session.native_provider = true;
    std::thread::scope(|scope| -> Result<()> {
        let desktop = scope.spawn(move || -> Result<()> {
            let is_role = |frame: &Frame| frame.0 == crate::wire::APP_DOCUMENT && !frame.1.starts_with("window\t");
            assert_eq!(wait_frame(&mut peer,is_role)?.1,"spreadsheet");
            let script = wait_frame(&mut peer,|frame| frame.0 == b'h')?.1;
            let html = wait_frame(&mut peer,|frame| frame.0 == b'b')?.1;
            assert_eq!(script, include_str!("../../apps/spreadsheet/sheet.bundle.js"));
            assert!(script.contains("agenticos-editor-open") && script.len() <= apps::WEB_SCRIPT_LIMIT);
            assert!(html.contains("role=\"grid\"") && html.len() <= apps::MANIFEST_LIMIT);
            let dock = wait_frame(&mut peer, |frame| frame.0 == crate::wire::APP_DOCK)?;
            assert_eq!(dock.1, format!("view\tc\t{id}"));
            Ok(())
        });
        session.handle(&Frame(crate::wire::APP_DOCUMENT,"spreadsheet-open".into()))?;
        desktop.join().expect("試算表桌面測試執行緒異常")
    })
}

#[test]
fn installed_table_opens_selected_file_using_the_trusted_editor_bridge() -> Result<()> {
    let root = tempfile::tempdir()?;
    let mut store = Store::open(root.path())?;
    store.seed(std::path::Path::new("."))?;
    let id = crate::data::table_tools::ID;
    assert!(crate::data::table_tools::trusted(&store.desktop.apps[id]));
    let mut modified = store.desktop.apps[id].clone();
    modified.manifest.revision += 1;
    assert!(!crate::data::table_tools::trusted(&modified));
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(store,Api::new()?,Wire::new(host)?,Box::new(Speech(Default::default())));
    session.native_provider = true;
    std::thread::scope(|scope| -> Result<()> {
        let desktop = scope.spawn(move || -> Result<()> {
            let is_role = |frame: &Frame| frame.0 == crate::wire::APP_DOCUMENT && !frame.1.starts_with("window\t");
            assert_eq!(wait_frame(&mut peer,is_role)?.1,"table");
            let script = wait_frame(&mut peer,|frame| frame.0 == b'h')?.1;
            let html = wait_frame(&mut peer,|frame| frame.0 == b'b')?.1;
            assert_eq!(script, include_str!("../../apps/table-tools/table.bundle.js"));
            assert!(script.contains("agenticos-editor-open") && script.len() <= apps::WEB_SCRIPT_LIMIT);
            assert!(html.contains("id=\"grid\"") && html.len() <= apps::MANIFEST_LIMIT);
            let dock = wait_frame(&mut peer, |frame| frame.0 == crate::wire::APP_DOCK)?;
            assert_eq!(dock.1, format!("view\tc\t{id}"));
            Ok(())
        });
        session.handle(&Frame(crate::wire::APP_DOCUMENT,"table-open".into()))?;
        desktop.join().expect("表格工具桌面測試執行緒異常")
    })
}

#[test]
fn bundled_office_documents_get_the_private_editor_bridge() -> Result<()> {
    let root = tempfile::tempdir()?;
    let mut store = Store::open(root.path())?;
    store.seed(std::path::Path::new("."))?;
    assert!(crate::workspace::workbench_apps::trusted(&store.desktop.apps[crate::workspace::workbench_apps::OFFICE]));
    assert!(crate::workspace::workbench_apps::trusted(&store.desktop.apps[crate::workspace::workbench_apps::OFFICE_SUITE]));
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    session.native_provider = true;
    std::thread::scope(|scope| -> Result<()> {
        let desktop = scope.spawn(move || -> Result<()> {
            for (expected, app, action, control) in [
                ("office", crate::workspace::workbench_apps::OFFICE, "agenticos-editor-open", "data-office-format=\"docx\""),
                ("slides", crate::workspace::workbench_apps::PRESENTATIONS, "agenticos-editor-open", "data-office-format=\"pptx\""),
                ("office-suite", crate::workspace::workbench_apps::OFFICE_SUITE, "agenticos-editor-close", "new-xlsx"),
            ] {
                let role = wait_frame(&mut peer, |frame| frame.0 == crate::wire::APP_DOCUMENT && !frame.1.starts_with("window\t"))?;
                assert_eq!(role.1, expected);
                let script = wait_frame(&mut peer, |frame| frame.0 == b'h')?;
                let markup = wait_frame(&mut peer, |frame| frame.0 == b'b')?;
                let source = if app == crate::workspace::workbench_apps::OFFICE_SUITE {
                    include_str!("../../apps/office-suite/suite.js")
                } else {
                    include_str!("../../apps/office/office.bundle.js")
                };
                assert_eq!(script.1, source);
                assert!(script.1.contains(action) && script.1.len() <= apps::WEB_SCRIPT_LIMIT);
                assert!(markup.1.contains(control) && markup.1.len() <= apps::MANIFEST_LIMIT);
                if app != crate::workspace::workbench_apps::OFFICE_SUITE {
                    assert!(script.1.contains("select_last") && markup.1.contains("append-slide"));
                }
                let dock = wait_frame(&mut peer, |frame| frame.0 == crate::wire::APP_DOCK)?;
                assert_eq!(dock.1, format!("view\tc\t{app}"));
            }
            Ok(())
        });
        session.handle(&Frame(crate::wire::APP_DOCUMENT,"office-open".into()))?;
        session.handle(&Frame(crate::wire::APP_DOCUMENT,"slides-open".into()))?;
        session.handle(&Frame(crate::wire::APP_DOCUMENT,"office-home".into()))?;
        desktop.join().expect("Office 桌面測試執行緒異常")
    })
}

#[test]
fn system_apps_open_their_native_linux_panels_and_report_dock_targets() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    store.seed(std::path::Path::new("."))?;
    store.update(|desktop| {
        desktop.install(apps::H3_VIDEO_ID, true)?;
        desktop.install(apps::MEDIA_PLAYER_ID, true)
    })?;
    let (socket, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(
        store,
        Api::new()?,
        Wire::new(socket)?,
        Box::new(Speech(Default::default())),
    );
    session.native_provider = true;
    for (id, panel) in [
        (apps::H3_VIDEO_ID, crate::wire::APP_VIDEO),
        (apps::MEDIA_PLAYER_ID, crate::wire::APP_MEDIA),
        (apps::NETFLIX_ID, crate::wire::APP_STREAMING),
        (apps::SPOTIFY_ID, crate::wire::APP_STREAMING),
        (apps::YOURDESK_ID, crate::wire::YOURDESK),
        (apps::VNC_SHARE_ID, crate::wire::VNC_SHARE),
        (apps::VNC_VIEWER_ID, crate::wire::VNC_VIEWER),
    ] {
        session.handle(&Frame(b'L', id.into()))?;
        let opened = wait_frame(&mut peer, |frame| frame.0 == panel)?;
        if panel == crate::wire::APP_STREAMING {
            assert_eq!(opened.1, if id == apps::SPOTIFY_ID { "spotify" } else { "" });
        }
        let dock = wait_frame(&mut peer, |frame| frame.0 == crate::wire::APP_DOCK)?;
        assert_eq!(dock.1, format!("view\ts\t{id}"));
    }
    Ok(())
}

#[test]
fn associated_document_open_requires_the_installed_bundled_editor() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    store.seed(std::path::Path::new("."))?;
    let (socket, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(
        store,
        Api::new()?,
        Wire::new(socket)?,
        Box::new(Speech(Default::default())),
    );
    session.native_provider = true;
    let open = Frame(crate::wire::APP_DOCUMENT, "open".into());
    let editor = |frame: &Frame| frame.0 == crate::wire::APP_DOCUMENT;
    session.handle(&open)?;
    assert_eq!(wait_frame(&mut peer, editor)?.1, "!");
    session
        .store
        .update(|desktop| desktop.install(crate::documents::document_editor::ID, true))?;
    let reader = std::thread::spawn(move || -> Result<()> {
        assert_eq!(
            wait_frame(&mut peer, editor)?.1,
            format!("window\t{}", crate::documents::document_editor::ID)
        );
        assert_eq!(wait_frame(&mut peer, editor)?.1, "+");
        assert!(
            wait_frame(&mut peer, |f| f.0 == b'h')?
                .1
                .contains("agenticos-editor-open")
        );
        wait_frame(&mut peer, |f| f.0 == crate::wire::APP_DOCK)?;
        Ok(())
    });
    session.handle(&open)?;
    reader.join().expect("讀取文件編輯器封包")?;
    Ok(())
}

#[test]
fn native_import_accepts_a_full_size_game_package_and_opens_it_after_installing() -> Result<()> {
    check_web_import(false)
}

#[test]
fn native_import_reopens_large_html_and_script_without_trusted_game_access() -> Result<()> {
    check_web_import(true)
}

fn check_web_import(modified: bool) -> Result<()> {
    let dir = tempfile::tempdir()?;
    let store = Store::open(dir.path())?;
    let mut game = crate::games::bundled()?
        .into_iter()
        .find(|app| app.id == "games.go")
        .context("缺少圍棋套件")?;
    // 讓實際儲存及重開的 HTML、腳本也跨過舊訊框界線。
    if modified && let Some(apps::AppView::Web { html, script }) = &mut game.view {
        std::sync::Arc::make_mut(html).push_str(&" ".repeat(65536));
        std::sync::Arc::make_mut(script).push_str(&" ".repeat(65536));
    }
    let mut raw = serde_json::to_string_pretty(&game)?;
    assert!(raw.len() > 16384 && raw.len() < apps::MANIFEST_LIMIT);
    if !modified {
        raw.extend(std::iter::repeat_n(' ', apps::MANIFEST_LIMIT - raw.len()));
    }
    let mut data = Vec::new();
    crate::wire::write_frame(&mut data, APP_IMPORT, &raw)?;
    let incoming = crate::wire::read_frame(&mut data.as_slice())?;
    assert_eq!(incoming.1, raw);
    drop(data);
    drop(raw);

    let (socket, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(
        store,
        Api::new()?,
        Wire::new(socket)?,
        Box::new(Speech(Default::default())),
    );
    assert!(session.handle(&incoming).is_err());
    session.native_provider = true;
    assert!(session.handle(&Frame(APP_IMPORT, "{".into())).is_err());
    assert!(session.store.desktop.apps.is_empty());
    session.handle(&incoming)?;
    assert_eq!(
        wait_frame(&mut peer, |frame| frame.0 == b'S')?.1,
        "app_imported"
    );
    assert!(!session.store.desktop.apps["games.go"].installed);
    assert!(session.store.desktop.apps["games.go"].manifest == game);

    session.handle(&Frame(b'I', "games.go".into()))?;
    let (script, html) = std::thread::scope(|scope| -> Result<_> {
        let desktop = scope.spawn(|| -> Result<_> {
            let mut game_access = false;
            let script = loop {
                let frame = wait_frame(&mut peer, |frame| matches!(frame.0, crate::wire::APP_GAME | b'h'))?;
                if frame.0 == b'h' { break frame.1; }
                assert_eq!(frame.1, "+");
                game_access = true;
            };
            assert_eq!(game_access, !modified);
            let html = wait_frame(&mut peer, |frame| frame.0 == b'b')?.1;
            Ok((script, html))
        });
        session.handle(&Frame(b'L', "games.go".into()))?;
        desktop.join().expect("讀取桌面畫面測試")
    })?;
    assert!(game.view == Some(apps::AppView::Web { html: html.into(), script: script.into() }));
    drop(session);

    let reopened = Store::open(dir.path())?;
    assert!(reopened.desktop.apps["games.go"].installed);
    assert!(reopened.desktop.apps["games.go"].manifest == game);
    Ok(())
}

#[test]
fn language_and_input_methods_survive_reopening_the_desktop() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let open = || -> Result<(Session,UnixStream)> {
        let (socket,peer) = UnixStream::pair()?;
        peer.set_read_timeout(Some(Duration::from_secs(3)))?;
        Ok((Session::new(Store::open(dir.path())?,Api::new()?,Wire::new(socket)?,Box::new(Speech(Default::default()))),peer))
    };
    let (mut session,_peer) = open()?;
    session.handle(&Frame(b'G', "zh-TW".into()))?;
    for value in ["ja\tjapanese-romaji","zh-TW\tcangjie","zh-TW\tsmart-zhuyin"] {
        session.handle(&Frame(crate::wire::INPUT_METHOD,value.into()))?;
    }
    for invalid in ["bad\tabc","zh-TW\tbogus","zh-TW\tabc\tbad"] {
        assert!(session.handle(&Frame(crate::wire::INPUT_METHOD,invalid.into())).is_err());
    }
    drop(session);
    let (mut session,mut peer) = open()?;
    session.handle(&Frame(b'H',String::new()))?;
    assert_eq!(wait_frame(&mut peer,|f| f.0==b'G')?.1,"zh-TW");
    for expected in ["ja\tjapanese-romaji","zh-TW\tsmart-zhuyin"] {
        assert_eq!(wait_frame(&mut peer,|f| f.0==crate::wire::INPUT_METHOD)?.1,expected);
    }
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
    session.handle(&Frame(APP_DOCK,format!("before\t{FORM}\t{VIEW}")))?;
    assert_eq!(snapshot(&mut peer)?,"list\nstudio.counter\tCounter\nsystem.solid\t3D Viewer\n");
    for payload in [format!("after\t{FORM}\t{FORM}"),format!("before\t{VIEW}\tmissing.app")] {
        assert!(session.handle(&Frame(APP_DOCK,payload)).is_err());
    }
    drop(session);

    let (mut session,mut peer) = open(Store::open(dir.path())?)?;
    session.handle(&Frame(b'H',String::new()))?;
    assert_eq!(snapshot(&mut peer)?,"list\nstudio.counter\tCounter\nsystem.solid\t3D Viewer\n");
    session.handle(&Frame(b'G',"zh-TW".into()))?;
    assert_eq!(snapshot(&mut peer)?,"list\nstudio.counter\t計數器\nsystem.solid\t3D 檢視器\n");
    session.handle(&Frame(APP_DOCK,format!("after\t{FORM}\t{VIEW}")))?;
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
fn plan_questions_survive_restart_and_resume_with_the_saved_answer() -> Result<()> {
    use crate::plans::{Plan, State, Step, apply, work};
    use serde_json::json;

    struct Turn {
        outcome: Value,
        expected: Vec<(&'static str, &'static str)>,
    }
    impl Model for Turn {
        fn round(
            &mut self, input: &[Value], _: &[Value], _: &str, _: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            let context: Value = serde_json::from_str(input.last().unwrap()["content"].as_str().unwrap())?;
            let answers = context["user_answers"].as_array().map(Vec::as_slice).unwrap_or(&[]);
            assert_eq!(answers.len(), self.expected.len());
            for (saved, (answer, source)) in answers.iter().zip(&self.expected) {
                assert_eq!(saved["answer"], *answer);
                assert_eq!(saved["source"], *source);
                assert_eq!(saved["step"], 1);
            }
            if !answers.is_empty() {
                assert!(context["steps"].to_string().contains("已完成盤點"));
            }
            Ok(Round { text: self.outcome.to_string(), items: vec![] })
        }
    }
    let run = |store: &mut Store, id: &str, mut model: Turn| {
        store.update(|d| {
            let p = d.plans.iter_mut().find(|p| p.id == id).unwrap();
            assert!(p.begin());
            let generation = p.generation;
            let product = work(&mut model, p, Value::Null);
            assert!(product.is_ok());
            apply(d, id, generation, product)
        })
    };
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let id = store.update(|d| {
        let mut plan = Plan::new("整理報告", &d.current, "zh-TW", true)?;
        plan.state = State::Running;
        plan.steps.push(Step {
            title: "整理硬體盤點".into(), readings: vec![], result: None,
            checkpoint: None, verification: None,
        });
        let id = plan.id.clone();
        d.plans.push(plan);
        Ok(id)
    })?;
    run(&mut store, &id, Turn {
        outcome: json!({
            "question":{"prompt":"報告需要哪種格式？","options":["摘要","完整清單"]},
            "checkpoint":{"progress":"已完成盤點","next":"等待選擇報告格式"}
        }),
        expected: vec![],
    })?;
    let first = store.desktop.plans[0].active_question().unwrap().id.clone();
    store.update(|d| d.plans[0].set_round_limit(2))?;
    drop(store);

    let store = Store::open(dir.path())?;
    let (wire, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(4)))?;
    let mut session = Session::new(
        store, Api::new()?, Wire::new(wire)?, Box::new(Speech(Default::default())),
    );
    session.handle(&Frame(b'{', format!("select\t{id}")))?;
    let next_question = |peer: &mut UnixStream| -> Result<String> {
        loop {
            let frame = crate::wire::read_frame(peer)?;
            if frame.0 == PLAN_QUESTION { return Ok(frame.1); }
        }
    };
    assert_eq!(next_question(&mut peer)?, format!("q\t{id}\t{first}\n報告需要哪種格式？\n摘要\n完整清單"));
    let stale = uuid::Uuid::new_v4();
    session.handle(&Frame(b'{', format!("answer\t{id}\t{stale}\tchoice\t1")))?;
    assert_eq!(next_question(&mut peer)?, format!("e\t{id}\t{stale}"));
    assert!(next_question(&mut peer)?.starts_with("q\t"));
    assert!(session.store.desktop.plans[0].active_question().is_some());
    assert!(session.store.update(|d| d.plans[0].command("run")).is_err());

    session.handle(&Frame(b'{', format!("answer\t{id}\t{first}\tchoice\t1")))?;
    assert!(session.store.desktop.plans[0].runnable());
    run(&mut session.store, &id, Turn {
        outcome: json!({"question":{"prompt":"報告要使用什麼標題？","options":[]}}),
        expected: vec![("完整清單", "choice")],
    })?;
    let second = session.store.desktop.plans[0].active_question().unwrap().id.clone();
    session.handle(&Frame(b'{', format!("answer\t{id}\t{second}\ttext\t年度設備盤點")))?;
    let saved = &session.store.desktop.plans[0];
    assert!(saved.active_question().is_none() && !saved.runnable());
    assert_eq!(saved.note, "round_limit");
    let report = crate::plans::report::render(saved, "zh-TW")?;
    assert!(report.contains("報告需要哪種格式？") && report.contains("完整清單") && report.contains("年度設備盤點"));
    drop(session);
    let mut store = Store::open(dir.path())?;
    store.update(|d| {
        d.plans[0].set_round_limit(3)?;
        d.plans[0].command("run")
    })?;
    run(&mut store, &id, Turn {
        outcome: json!({"result":"已整理年度設備盤點的完整清單"}),
        expected: vec![("完整清單", "choice"), ("年度設備盤點", "text")],
    })?;
    assert_eq!(store.desktop.plans[0].state, State::Done);
    assert!(store.desktop.plans[0].copy_outline("zh-TW")?.questions.is_empty());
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
fn desktop_catalog_reads_the_live_registry_without_changing_the_conversation() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(
        Store::open(dir.path())?,
        Api::new()?,
        Wire::new(host)?,
        Box::new(Speech(SpeechLog::default())),
    );
    session.handle(&Frame(b't', "stat\tpath\tRead guest metadata.".into()))?;
    let before = serde_json::to_value(&session.store.desktop)?;
    let mut lookup = |request: &str| -> Result<String> {
        session.handle(&Frame(TOOL_LOG, request.into()))?;
        let Frame(kind, text) = crate::wire::read_frame(&mut peer)?;
        assert_eq!(kind, TOOL_LOG);
        Ok(text)
    };
    assert_eq!(lookup("c\t3\tsystem:")?, "c\t3\t1\t0\nsystem.stat\n");
    assert_eq!(lookup("k\t4\tsystem.stat")?, "k\t4\tsystem.stat\nRead guest metadata.\npath\n");
    assert_eq!(lookup("c\t5\tcli:執行身分")?.lines().nth(1), Some("cli.current_identity"));
    assert!(lookup("k\t6\tdesktop.set_language")?.ends_with("language [en | zh-TW | ja | ko]\n"));
    assert_eq!(lookup("k\t7\tsystem.missing")?, "k\t7\t!\n");
    assert_eq!(before, serde_json::to_value(&session.store.desktop)?);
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
            duration_ms: None,
            recorded_at_ms: None,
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
            Observation {
                duration_ms: Some(0),
                ..record(&first, "failed", "{\"exit_code\":2}")
            },
            record(&first, "read\nforged", "{\"error\":\"secret_reason\"}"),
            Observation {
                guest_outcome: Some(GuestOutcome::Unconfirmed),
                ..record(&first, "write", "{}")
            },
            Observation {
                not_dispatched: true,
                ..record(&first, "not_sent", "{}")
            },
            Observation {
                duration_ms: Some(1350),
                recorded_at_ms: Some(1_700_000_000_125),
                ..record(
                    &first,
                    "verified",
                    "{\"execution_state\":\"already_applied\"}",
                )
            },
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
    let old = (1 << 31) | (1 << 30) | (1 << 19) | 5;
    let legacy = request(&mut session, old, 48, &format!("{first}\ta\t"))?;
    assert_eq!(legacy.lines().count(), 9);
    let stats = (1 << 31) | (1 << 30) | (1 << 25) | 5;
    let all = request(&mut session, stats, 48, &format!("{first}\ta\t"))?;
    assert_eq!(all.lines().count(), 10);
    assert_eq!(all.lines().nth(1), Some("k\t50\t1\t3\t1\t1\t56\t2\t1350\t1350"));
    assert!(!all.contains("secret_"));
    let failed = request(&mut session, stats, 0, &format!("{first}\tf\tfail"))?;
    assert_eq!(failed.lines().nth(1), Some("k\t0\t0\t1\t0\t0\t1\t1\t0\t0"));
    let empty = request(&mut session, stats, 0, &format!("{first}\ta\tnomatch"))?;
    assert_eq!(empty.lines().nth(1), Some("k\t0\t0\t0\t0\t0\t0\t0\t0\t0"));
    let timed = request(&mut session, (1 << 31) | 6, 0, &first)?;
    assert_eq!(timed.lines().count(), 49);
    assert!(timed.starts_with(concat!(
        "2147483654\t0\t56\n",
        "v\tcli\tverified\t1350\n",
        "n\tcli\tnot_sent\t\n",
        "u\tcli\twrite\t\n",
        "f\tcli\t\t\n",
        "f\tcli\tfailed\t0\n"
    )));
    assert!(!timed.contains("secret_"));
    let recorded = request(&mut session, (1 << 31) | (1 << 30) | (1 << 24) | 6, 0, &first)?;
    let mut rows = recorded.lines().skip(1);
    let row: Vec<_> = rows.next().unwrap().split('\t').collect();
    assert_eq!(&row[..4], ["v", "cli", "verified", "1350"]);
    assert_eq!(row[5], "1700000000125");
    assert!(rows.next().unwrap().ends_with('\t'));
    let older = request(&mut session, 2, 48, &first)?;
    assert!(
        older.starts_with("2\t48\t56\nr\tcli\tread_7\n") && older.ends_with("r\tcli\tread_0\n")
    );
    let filter = |thread: &str, state: &str, query: &str| format!("{thread}\t{state}\t{query}");
    let combined = request(&mut session, 7, 0, &filter(&first, "f", "  CLI.FAIL  "))?;
    assert_eq!(combined, "f\t7\t0\t1\nf\tcli\tfailed\n");
    let older_matches = request(&mut session, 8, 48, &filter(&first, "a", "read_"))?;
    assert_eq!(older_matches, "f\t8\t48\t50\nr\tcli\tread_1\nr\tcli\tread_0\n");
    let search_flags = (1 << 31) | (1 << 30) | (1 << 23) | 12;
    let output_matches = request(&mut session, search_flags, 48, &filter(&first, "a", "r\tsecret_result"))?;
    assert!(output_matches.starts_with(&format!("y\tf\t{search_flags}\t48\t50\nr\tcli\tread_1\t")));
    assert!(!output_matches.contains("secret_"));
    for (thread, state, query) in [(&first, "f", "secret_result"), (&first, "a", "SECRET_RESULT"), (&second, "a", "secret_result")] {
        let page = request(&mut session, search_flags, 0, &filter(thread, state, &format!("r\t{query}")))?;
        assert_eq!(page,format!("y\tf\t{search_flags}\t0\t0\n"));
    }
    assert_eq!(
        request(&mut session, 9, 0, &filter(&first, "u", ""))?,
        "f\t9\t0\t1\nu\tcli\twrite\n"
    );
    assert_eq!(
        request(&mut session, 10, 0, &filter(&first, "n", ""))?,
        "f\t10\t0\t1\nn\tcli\tnot_sent\n"
    );
    assert_eq!(
        request(&mut session, 11, 0, &filter(&first, "a", "secret_result"))?,
        "f\t11\t0\t0\n"
    );
    assert_eq!(
        request(&mut session, 12, 0, &filter(&second, "a", "other"))?,
        "f\t12\t0\t0\n"
    );
    assert!(super::tool_log::page(&session.store.desktop, &format!("13\t0\t{first}\tx\t")).is_none());
    assert!(super::tool_log::page(&session.store.desktop, &format!("13\t0\t{first}\ta\tab\tc")).is_none());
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
fn tool_activity_scopes_the_latest_question_and_its_saved_attempts() -> Result<()> {
    use crate::store::Observation;

    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let active = store.desktop.current.clone();
    let other = store.update(|desktop| {
        desktop.advanced_home = true;
        desktop.new_thread();
        let other = desktop.current.clone();
        desktop.current.clone_from(&active);
        Ok(other)
    })?;
    let question = |content: &str| Message {
        role: "user".into(),
        content: content.into(),
    };
    let record = |thread: &str, run: &str, name: &str, result: &str| Observation {
        thread: thread.into(),
        run: run.into(),
        call: name.into(),
        name: name.into(),
        arguments: "cli {}".into(),
        result: result.into(),
        duration_ms: None,
        recorded_at_ms: None,
        guest_outcome: None,
        not_dispatched: false,
    };
    let old = store.begin_reply(active.clone(), question("較早的問題"))?;
    store.append_observations([record(&active, &old.run, "earlier", "{}")])?;
    store.recover_reply()?;
    let first = store.begin_reply(active.clone(), question("最近提問"))?;
    let records: Vec<_> = (0..49)
        .map(|i| record(&active, &first.run, &format!("probe_{i:02}"), "{}"))
        .collect();
    store.append_observations(records)?;
    store.recover_reply()?;

    let resumed = store.begin_reply_resume(&active, &first.run)?.unwrap();
    store.append_observations([
        record(&active, &resumed.run, "probe_retry", r#"{"error":"test"}"#),
        record(&other, &resumed.run, "other_thread", "{}"),
    ])?;
    store.finish_reply(resumed, "已整理".into())?;
    drop(store);
    let mut store = Store::open(dir.path())?;
    let scoped = 0xf000_0001u32;
    let all = 0xe000_0002u32;
    let request = |store: &Store, nonce, start, thread: &str, state, query| {
        super::tool_log::page(&store.desktop, &format!("{nonce}\t{start}\t{thread}\t{state}\t{query}"))
            .unwrap()
    };
    let results = request(&store, scoped, 0, &active, "a", "");
    assert!(results.starts_with(&format!("q\t{scoped}\t0\t50\nf\tcli\tprobe_retry\t")));
    assert!(!results.contains("other_thread") && !results.contains("earlier"));
    assert_eq!(results.lines().count(), 49);
    let tail = request(&store, scoped, 48, &active, "a", "probe_");
    assert!(tail.starts_with(&format!("q\t{scoped}\t48\t50\nr\tcli\tprobe_01\t")));
    assert!(tail.contains("\tprobe_00\t"));
    let failure = request(&store, scoped, 0, &active, "f", "cli.probe");
    assert!(failure.starts_with(&format!("q\t{scoped}\t0\t1\nf\tcli\tprobe_retry\t")));
    assert_eq!(request(&store, scoped, 0, &other, "a", ""), format!("q\t{scoped}\t0\t0\n"));
    assert!(request(&store, all, 48, &active, "a", "").contains("\tearlier\t"));

    let quiet = store.begin_reply(active.clone(), question("沒有呼叫工具的新問題"))?;
    store.finish_reply(quiet, "完成".into())?;
    assert_eq!(request(&store, scoped, 0, &active, "a", ""), format!("q\t{scoped}\t0\t0\n"));
    assert!(request(&store, all, 0, &active, "a", "").contains("\tprobe_retry\t"));
    let by_message = |index, start, state, name| {
        super::tool_log::page(&store.desktop,
            &format!("m\t{all}\t{start}\t{active}\t{index}\t{state}\t{name}"))
            .unwrap()
    };
    let first = by_message(1,0,"a","");
    assert!(first.starts_with(&format!("m\t{all}\t0\t1\nr\tcli\tearlier\t")));
    assert_eq!(by_message(2,0,"a",""),by_message(3,0,"a",""));
    assert!(by_message(3,48,"a","probe").contains("\tprobe_00\t"));
    assert!(by_message(3,0,"f","probe").contains("\tprobe_retry\t"));
    assert_eq!(by_message(4,0,"a",""),format!("m\t{all}\t0\t0\n"));
    assert_eq!(by_message(200,0,"a",""),format!("m\t{all}\t0\t0\n"));
    assert!(super::tool_log::page(&store.desktop,
        &format!("m\t{scoped}\t0\t{active}\t1\ta\t")).is_none());

    let (host, mut guest) = UnixStream::pair()?;
    guest.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store,Api::new()?,Wire::new(host)?,Box::new(Speech(SpeechLog::default())));
    session.native_provider = true;
    session.open_history_page(conversation_history::Position::Through(3))?;
    let mut traced = false;
    for _ in 0..8 {
        let Frame(kind, text) = crate::wire::read_frame(&mut guest)?;
        if kind == CONVERSATION_EDIT && text.starts_with("trace-page\t") {
            assert_eq!(text,format!("trace-page\t{active}\t1\t111"));
            traced = true;
            break;
        }
    }
    assert!(traced);
    Ok(())
}

#[test]
fn thread_read_state_preserves_earliest_reply_and_rejects_stale_receipts() -> Result<()> {
    use crate::store::ThreadReadState;

    let directory = tempfile::tempdir()?;
    let mut store = Store::open(directory.path())?;
    let id = store.desktop.current.clone();
    let question = |text: &str| Message { role: "user".into(), content: text.into() };
    assert_eq!(store.desktop.active()?.read_state(), ThreadReadState::default());
    let first = store.begin_reply(id.clone(), question("第一個問題"))?;
    store.finish_reply(first, "第一則回答".into())?;
    let first = store.desktop.active()?.read_state();
    assert_eq!(first, ThreadReadState { revision: 1, first_unread: Some(2) });
    let second = store.begin_reply(id.clone(), question("第二個問題"))?;
    store.finish_reply(second, "第二則回答".into())?;
    let second = store.desktop.active()?.read_state();
    assert_eq!(second, ThreadReadState { revision: 2, first_unread: Some(2) });
    assert!(matches!(store.set_thread_read(&id, first.revision, ReadEdit::Read)?, ReadUpdate::Conflict(state) if state == second));

    let (host,mut guest) = UnixStream::pair()?;
    guest.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(SpeechLog::default())));
    session.native_provider = true;
    session.open_unread_thread(&format!("{id}\t{}",second.revision))?;
    assert_eq!(session.conversation_bounds.context("缺少未讀頁面")?.last, 2);
    session.acknowledge_reply_read(&format!("{id}\t{}\t2", second.revision))?;
    assert_eq!(session.store.desktop.active()?.read_state(), second);
    let state = match session.mark_thread_read(&id, second.revision, ReadEdit::Read)? {
        ReadUpdate::Saved(state) => state,
        _ => panic!("未儲存對話的已讀狀態"),
    };
    assert_eq!(state, ThreadReadState { revision: 3, first_unread: None });

    let third = session.store.begin_reply(id.clone(), question("第三個問題"))?;
    session.store.finish_reply(third, "當前顯示的回答".into())?;
    let third = session.store.desktop.active()?.read_state();
    assert_eq!(third.first_unread, Some(6));
    session.acknowledge_reply_read(&format!("{id}\t{}\t6", third.revision))?;
    assert_eq!(session.store.desktop.active()?.read_state(), ThreadReadState { revision: 5, first_unread: None });
    assert!(matches!(session.mark_thread_read(&id, 5, ReadEdit::Unread)?, ReadUpdate::Saved(state) if state.first_unread == Some(0)));
    let interrupted = session.store.begin_reply(id.clone(), question("中斷的問題"))?;
    session.store.recover_reply_with_end(Some((&interrupted.run, AttemptEnd::now(AttemptState::Interrupted, Duration::ZERO,None))))?;
    assert_eq!(session.store.desktop.active()?.read_state(), ThreadReadState { revision: 6, first_unread: Some(0) });

    let deadline = super::retention_clock().as_millis()+1500;
    session.desktop_control(&format!("91\t{deadline}\tthread-read-state\t{id}\t5\tread"))?;
    loop {
        let Frame(kind, text) = crate::wire::read_frame(&mut guest)?;
        if kind == crate::wire::DESKTOP_PLAN_CONTROL {
            assert_eq!(text,"91\tc\t6\t0");
            break;
        }
    }

    session.store.update(|desktop| desktop.branch_thread(&id, 4, "新分支".into(), true))?;
    assert_eq!(session.store.desktop.active()?.read_state(), ThreadReadState::default());
    session.store.set_thread_archived(&id,true)?;
    drop(session);
    let saved = Store::open(directory.path())?;
    let archived = saved.desktop.threads.iter().find(|thread| thread.id == id).context("缺少封存對話")?;
    assert!(archived.archived);
    assert_eq!(archived.read_state(), ThreadReadState { revision: 6, first_unread: Some(0) });
    Ok(())
}

#[test]
fn conversation_outputs_follow_the_completed_answer_and_keep_the_latest_confirmed_write() -> Result<()> {
    use crate::store::Observation;
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let active = store.desktop.current.clone();
    store.update(|desktop| { desktop.advanced_home = true; Ok(()) })?;
    let question = |content: &str| Message { role: "user".into(), content: content.into() };
    let record = |run: &str, call: &str, path: &str, text: &str| Observation {
        thread: active.clone(), run: run.into(), call: call.into(), name: "write".into(),
        arguments: format!("system {}", serde_json::json!({"path":path,"content":text})),
        result: r#"{"command":"write","stdout":""}"#.into(),
        duration_ms: None, recorded_at_ms: None, guest_outcome: None, not_dispatched: false,
    };
    let old = store.begin_reply(active.clone(), question("早先的成果"))?;
    store.append_observations([record(&old.run,"old","/older.md","早先的版本")])?;
    store.finish_reply(old, "已儲存".into())?;
    let first = store.begin_reply(active.clone(), question("新增報告"))?;
    store.append_observations((0..50).map(|i| {
        record(&first.run, &format!("file-{i}"), &format!("/文件-{i:02}.md"), "原稿")
    }))?;
    store.recover_reply()?;
    let repeated = store.begin_reply_resume(&active, &first.run)?.unwrap();
    let mut failed = record(&repeated.run,"fail","/未完成.md","還沒寫好");
    failed.result = r#"{"error":"disk_io_error"}"#.into();
    let mut foreign = record(&repeated.run,"other","/invisible.md","其他對話");
    foreign.thread = "other".into();
    store.append_observations([
        record(&repeated.run,"revise","/文件-00.md","最後版本"),
        record(&repeated.run,"summary","/總結.md","摘要"),
        failed, foreign,
    ])?;
    store.finish_reply(repeated, "報告完成".into())?;
    let quiet = store.begin_reply(active.clone(), question("只要回答"))?;
    store.finish_reply(quiet, "完成".into())?;
    drop(store);
    let store = Store::open(dir.path())?;
    let files = |start, index, id: &str| super::tool_log::page(&store.desktop, &format!("o\t9\t{start}\t{id}\t{index}")).unwrap();
    let first = files(0,4,&active);
    assert!(first.starts_with("o\t9\t0\t51\n"));
    assert!(first.lines().nth(1).unwrap().ends_with("\t/總結.md"));
    assert!(first.lines().nth(2).unwrap().starts_with("51:"));
    assert!(first.lines().nth(2).unwrap().ends_with("\t/文件-00.md"));
    assert_eq!(first.lines().count(), 49);
    assert!(!first.contains("/未完成.md") && !first.contains("invisible") && !first.contains("older"));
    let rest = files(48,4,&active);
    assert!(rest.starts_with("o\t9\t48\t51\n") && !rest.contains("/文件-00.md"));
    assert_eq!(rest.lines().count(), 4);
    assert_eq!(files(0,3,&active), "o\t9\t0\t0\n");
    assert_eq!(files(0,6,&active), "o\t9\t0\t0\n");
    assert_eq!(files(0,4,"other"), "o\t9\t0\t0\n");
    let (host, mut guest) = UnixStream::pair()?;
    guest.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store,Api::new()?,Wire::new(host)?,Box::new(Speech(SpeechLog::default())));
    session.native_provider = true;
    session.open_thread()?;
    let metadata = wait_frame(&mut guest, |f| f.0 == CONVERSATION_EDIT && f.1.starts_with("output-page\t"))?;
    assert_eq!(metadata.1,format!("output-page\t{active}\t1\n2\t1\tolder.md\n4\t51\t總結.md\n"));
    Ok(())
}

#[test]
fn launcher_searches_installed_apps_in_each_language_without_changing_the_open_app() -> Result<()> {
    use crate::wire::APP_LAUNCHER;

    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    store.seed(std::path::Path::new("."))?;
    store.update(|d| {
        d.language = "zh-TW".into();
        d.install("system.calculator", true)?;
        d.install("games.gomoku", true)?;
        d.install("media.player", false)
    })?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(
        store,
        Api::new()?,
        Wire::new(host)?,
        Box::new(Speech(SpeechLog::default())),
    );
    session.app = "system.calculator".into();
    let mut search = |session: &mut Session, request: &str| -> Result<String> {
        session.handle(&Frame(APP_LAUNCHER, request.into()))?;
        let Frame(kind, result) = crate::wire::read_frame(&mut peer)?;
        assert_eq!(kind, APP_LAUNCHER);
        Ok(result)
    };
    assert_eq!(
        search(&mut session, "48\tGoMoKu")?,
        "48\ngames.gomoku\t五子棋\n"
    );
    assert_eq!(
        search(&mut session, "49\t五子 gomoku")?,
        "49\ngames.gomoku\t五子棋\n"
    );
    assert_eq!(search(&mut session, "46\t工作日")?, "46\noffice.calculators\t辦公試算\n");
    assert_eq!(search(&mut session, "47\tutilities.raid-capacity")?, "47\nutilities.system-calc\t系統試算\n");
    assert_eq!(search(&mut session, "50\tMedia Player")?, "50\n");
    assert_eq!(search(&mut session, "51\tmedia")?, "51\nmedia.netflix\tNetflix\nmedia.spotify\tSpotify\nmedia.aquarium-marine\t海水水族箱\nmedia.aquarium-freshwater\t淡水水族箱\n");
    session.store.update(|d| {
        d.language = "ko".into();
        d.install("media.player", true)
    })?;
    assert_eq!(
        search(&mut session, "52\tmedia.player")?,
        "52\nmedia.player\t미디어 플레이어\n"
    );
    assert_eq!(search(&mut session, "53\t오목")?, "53\ngames.gomoku\t오목\n");
    session.store.update(|d| {
        d.language = "ja".into();
        Ok(())
    })?;
    assert_eq!(
        search(&mut session, "54\t五目")?,
        "54\ngames.gomoku\t五目並べ\n"
    );
    session.store.update(|d| {
        d.language = "en".into();
        Ok(())
    })?;
    assert_eq!(search(&mut session, "55\tplayer")?, "55\nmedia.player\tMedia Player\n");
    assert_eq!(session.app, "system.calculator");
    assert!(session.store.desktop.apps["system.calculator"].installed);
    Ok(())
}

#[test]
fn desktop_tool_log_extracts_json_fields() -> Result<()> {
    use crate::store::Observation;

    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let thread = store.desktop.current.clone();
    let result = serde_json::json!({
        "stdout": r#"{"items":[null,42]}"#,
        "a/b~": "測試\u{202e}",
        "large": "x".repeat(2000),
    }).to_string();
    store.update(|desktop| {
        desktop.advanced_home = true;
        for (call, name) in [("data", "read"), ("private", "vault_check")] {
            desktop.observations.push(Observation {
                thread: thread.clone(),
                run: "run".into(),
                call: call.into(),
                name: name.into(),
                arguments: String::new(),
                result: result.clone(),
                duration_ms: None,
                recorded_at_ms: None,
                guest_outcome: None,
                not_dispatched: false,
            });
        }
        Ok(())
    })?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(SpeechLog::default())));
    let mut exchange = |command: String| -> Result<String> {
        session.handle(&Frame(TOOL_LOG, command))?;
        let Frame(kind, text) = crate::wire::read_frame(&mut peer)?;
        assert_eq!(kind, TOOL_LOG);
        Ok(text)
    };
    let list_nonce = (1u32 << 31) | (1u32 << 30) | 1;
    let nonce = list_nonce | (1 << 22);
    assert!(exchange(format!("{list_nonce}\t0\t{thread}"))?.starts_with(&format!("{list_nonce}\t")));
    let listing = exchange(format!("{nonce}\t0\t{thread}"))?;
    assert!(listing.starts_with(&format!("h\t{nonce}\t")));
    let mut refs = listing.lines().skip(1).map(|line| line.rsplit_once('\t').unwrap().1);
    let private = refs.next().unwrap();
    let public = refs.next().unwrap();
    for (scope, reference, source, pointer, status, body) in [
        (&*thread, public, "stdout", "/items/0", 'r', "null"),
        (&*thread, public, "stdout", "/items/1", 'r', "42"),
        (&*thread, public, "stdout", "/items/2", 'n', ""),
        (&*thread, public, "result", "/a~1b~0", 'r', "\"測試\\u202e\""),
        (&*thread, public, "result", "/a~2", 'i', ""),
        (&*thread, public, "result", "/large", 'l', ""),
        (&*thread, private, "stdout", "/items/1", 'p', ""),
        ("other", public, "stdout", "/items/1", 'e', ""),
    ] {
        let actual = exchange(format!("j\t13\t{scope}\t{reference}\t{source}\t{pointer}"))?;
        assert_eq!(actual, format!("j\t13\t{reference}\t{status}\n{body}"));
    }
    let paged=nonce | (1<<19);
    assert!(exchange(format!("{paged}\t0\t{thread}"))?.starts_with("h\tJ\t"));
    let mut joined=String::new();
    for index in 0..2 {
        let frame=exchange(format!("J\t{index}\t14\t{thread}\t{public}\tresult\t/large"))?;
        joined.push_str(frame.strip_prefix(&format!("J\t{index}\t2\t14\t{public}\tr\n")).unwrap());
    }
    assert_eq!(joined,serde_json::to_string(&"x".repeat(2000))?);
    for (scope,id,status) in [(&*thread,private,"p"),("other",public,"e")] {
        let frame=exchange(format!("J\t0\t15\t{scope}\t{id}\tresult\t/large"))?;
        assert_eq!(frame,format!("J\t0\t0\t15\t{id}\t{status}\n"));
    }
    Ok(())
}

#[test]
fn desktop_tool_log_filters_recorded_json_by_field() -> Result<()> {
    use crate::store::Observation;

    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let thread = store.desktop.current.clone();
    let pointer = "/網路/連線";
    store.update(|desktop| {
        desktop.advanced_home = true;
        for (name, value, record_thread, not_dispatched) in [
            ("boolean", serde_json::json!(false), &*thread, false),
            ("string", serde_json::json!("false"), &*thread, false),
            ("nullable", Value::Null, &*thread, false),
            ("vault_test", serde_json::json!(false), &*thread, false),
            ("pending", serde_json::json!(false), &*thread, true),
            ("other", serde_json::json!(false), "other", false),
        ] {
            let stdout = serde_json::json!({"網路":{"連線":value,"速率":if name=="boolean" {80} else {70}}}).to_string();
            desktop.observations.push(Observation {
                thread: record_thread.into(), run: "test".into(), call: name.into(), name: name.into(),
                arguments: "cli {}".into(), result: serde_json::json!({"stdout":stdout}).to_string(),
                duration_ms: None, recorded_at_ms: None, guest_outcome: None, not_dispatched,
            });
        }
        Ok(())
    })?;
    let make_query = |path: &str, equals: &str, name: &str| {
        format!("i\tstdout\t{}\t{}\t{path}{equals}{name}", path.len(), equals.len())
    };
    #[cfg(target_os = "linux")]
    {
        let query = make_query(pointer, "false", "bool");
        let audit = tool_log::audit_data(&store.desktop, &thread, &format!("conversation\t\tn\t{query}"))?;
        let report: Value = serde_json::from_slice(&audit)?;
        assert_eq!(report["total"], 1);
        assert_eq!(report["filters"]["output_field"], true);
        assert!(!report.to_string().contains(pointer));
        assert_eq!(report["entries"][0]["name"], "boolean");
    }
    let (host, mut guest) = UnixStream::pair()?;
    guest.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(SpeechLog::default())));
    let nonce = (1u32 << 31) | (1 << 30) | (1 << 23) | (1 << 21) | 1;
    let mut exchange = |scope: &str, start: usize, query: &str| -> Result<String> {
        session.handle(&Frame(TOOL_LOG, format!("{nonce}\t{start}\t{scope}\ta\t{query}")))?;
        let Frame(kind, reply) = crate::wire::read_frame(&mut guest)?;
        assert_eq!(kind, TOOL_LOG);
        Ok(reply)
    };
    for (filter, expected) in [("false", "boolean"), ("\"false\"", "string"), ("null", "nullable")] {
        let page = exchange(&thread, 0, &make_query(pointer, filter, ""))?;
        assert!(page.starts_with(&format!("y\ti\tf\t{nonce}\t0\t1\nr\tcli\t{expected}\t")), "{page}");
        assert!(!page.contains(pointer));
    }
    for (path, condition, name) in [("/網路/速率", ">=80", "boolean"), (pointer, r#"~"als""#, "string")] {
        let page = exchange(&thread, 0, &make_query(path, condition, ""))?;
        assert!(page.starts_with(&format!("y\ti\tf\t{nonce}\t0\t1\nr\tcli\t{name}\t")), "{page}");
    }
    let page = exchange(&thread, 1, &make_query(pointer, "", ""))?;
    assert!(page.starts_with(&format!("y\ti\tf\t{nonce}\t1\t3\nr\tcli\tstring\t")));
    let page = exchange(&thread, 0, &make_query(pointer, "false", "r\t網路"))?;
    assert!(page.contains("r\tcli\tboolean\t"));
    assert_eq!(exchange("other", 0, &make_query(pointer, "false", ""))?, format!("y\ti\tf\t{nonce}\t0\t0\n"));
    assert_eq!(exchange(&thread, 0, &make_query(pointer, "oops", ""))?, format!("i\t{nonce}\t0\te"));
    assert_eq!(exchange(&thread, 0, "i\tstdout\t2\t0\t/網路")?, format!("i\t{nonce}\t0\te"));
    Ok(())
}

#[test]
fn desktop_tool_log_opens_stable_bounded_results() -> Result<()> {
    use crate::store::Observation;

    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let first = store.desktop.current.clone();
    let mut result = "x".repeat(4095);
    result.push_str("測試\0\t\u{202e}\n完成");
    let record = |thread: &str, call: &str, name: &str, result: &str| Observation {
        thread: thread.into(),
        run: "same-run".into(),
        call: call.into(),
        name: name.into(),
        arguments: "private tool arguments".into(),
        result: result.into(),
        duration_ms: None,
        recorded_at_ms: None,
        guest_outcome: None,
        not_dispatched: false,
    };
    let second = store.update(|desktop| {
        desktop.advanced_home = true;
        desktop.new_thread();
        let second = desktop.current.clone();
        desktop.current = first.clone();
        desktop.observations.extend([
            record(&first, "original", "read", &result),
            record(&first, "protected", "vault_check", "protected test result"),
            record(&second, "foreign", "read", "other conversation"),
        ]);
        Ok(second)
    })?;
    drop(store);
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(
        Store::open(dir.path())?,
        Api::new()?,
        Wire::new(host)?,
        Box::new(Speech(SpeechLog::default())),
    );
    let mut exchange = |session: &mut Session, command: String| -> Result<String> {
        session.handle(&Frame(TOOL_LOG, command))?;
        let Frame(kind, text) = crate::wire::read_frame(&mut peer)?;
        assert_eq!(kind, TOOL_LOG);
        Ok(text)
    };
    let list_nonce = (1u32 << 31) | (1u32 << 30) | 1;
    let list = exchange(&mut session, format!("{list_nonce}\t0\t{first}"))?;
    let mut rows = list.lines().skip(1);
    let (protected, private_ref) = rows.next().unwrap().rsplit_once('\t').unwrap();
    let (original, result_ref) = rows.next().unwrap().rsplit_once('\t').unwrap();
    assert!(protected.contains("\tvault_check\t"));
    assert!(original.contains("\tread\t"));
    assert!(rows.next().is_none());
    let search_nonce = list_nonce | (1 << 27);
    let capable = exchange(&mut session, format!("{search_nonce}\t0\t{first}"))?;
    assert!(capable.starts_with(&format!("v\t{search_nonce}\t0\t2\n")));
    let filtered = exchange(&mut session, format!("{list_nonce}\t0\t{first}\ta\tREAD"))?;
    assert_eq!(
        filtered,
        format!("f\t{list_nonce}\t0\t1\n{original}\t{result_ref}\n")
    );
    for private_text in [
        "same-run",
        "original",
        "private tool arguments",
        "protected test result",
        "測試",
    ] {
        assert!(!list.contains(private_text));
    }
    session.store.update(|desktop| {
        desktop
            .observations
            .push(record(&first, "newer", "read", "new result"));
        Ok(())
    })?;
    let find = |reference: &str, offset, direction, query: &str| {
        format!("s\t9\t{first}\t{reference}\t{offset}\t{direction}\t{query}")
    };
    let found = exchange(&mut session, find(result_ref, 0, 'n', "測試"))?;
    assert_eq!(found, format!("s\t9\t{result_ref}\tr\t1\t2\t4095\t4101\t0\t6\n測試� �\n完成"));
    assert_eq!(exchange(&mut session, find(result_ref, 4101, 'n', "完成"))?,
        format!("s\t9\t{result_ref}\tr\t1\t2\t4107\t4113\t14\t20\n測試� �\n完成"));
    assert_eq!(exchange(&mut session, find(result_ref, 4107, 'p', "測試"))?, found);
    let boundary = exchange(&mut session, find(result_ref, 0, 'n', "x測"))?;
    assert_eq!(boundary, format!("s\t9\t{result_ref}\tr\t0\t2\t4094\t4098\t4094\t4095\n{}", "x".repeat(4095)));
    assert_eq!(exchange(&mut session, find(result_ref, 4101, 'n', "測試"))?, format!("s\t9\t{result_ref}\tn\n"));
    assert_eq!(exchange(&mut session, find(result_ref, 4096, 'n', "測試"))?, format!("s\t9\t{result_ref}\te\n"));
    assert_eq!(exchange(&mut session, find(private_ref, 0, 'n', "protected"))?, format!("s\t9\t{private_ref}\tp\n"));
    session.store.select_thread(&second)?;
    assert_eq!(exchange(&mut session, find(result_ref, 0, 'n', "測試"))?, format!("s\t9\t{result_ref}\te\n"));
    session.store.select_thread(&first)?;
    let mut get = |session: &mut Session, page, thread: &str, reference: &str| {
        exchange(session, format!("d\t7\t{page}\t{thread}\t{reference}"))
    };
    let page = get(&mut session, 0, &first, result_ref)?;
    assert_eq!(
        page,
        format!("d\t7\t0\t2\t{result_ref}\tr\n{}", "x".repeat(4095))
    );
    assert_eq!(
        get(&mut session, 1, &first, result_ref)?,
        format!("d\t7\t1\t2\t{result_ref}\tr\n測試� �\n完成")
    );
    assert_eq!(
        get(&mut session, 2, &first, result_ref)?,
        format!("d\t7\t2\t0\t{result_ref}\te\n")
    );
    assert_eq!(
        get(&mut session, 0, &first, private_ref)?,
        format!("d\t7\t0\t0\t{private_ref}\tp\n")
    );
    assert_eq!(
        get(&mut session, 0, &second, result_ref)?,
        format!("d\t7\t0\t0\t{result_ref}\te\n")
    );
    session.store.select_thread(&second)?;
    assert_eq!(
        get(&mut session, 0, &first, result_ref)?,
        format!("d\t7\t0\t0\t{result_ref}\te\n")
    );
    session.store.select_thread(&first)?;
    session.store.update(|desktop| {
        desktop.observations.remove(0);
        Ok(())
    })?;
    assert_eq!(
        get(&mut session, 0, &first, result_ref)?,
        format!("d\t7\t0\t0\t{result_ref}\te\n")
    );
    Ok(())
}

#[test]
fn three_home_modes_persist_and_legacy_desktop_opens_the_agent() -> Result<()> {
    let legacy: crate::store::Desktop = serde_json::from_str(r#"{"AdvancedHome":true}"#)?;
    assert_eq!(legacy.home_mode(), HomeMode::Agent);
    let legacy: crate::store::Desktop = serde_json::from_str(r#"{"AdvancedHome":false}"#)?;
    assert_eq!(legacy.home_mode(), HomeMode::Conversation);

    let dir = tempfile::tempdir()?;
    let store = Store::open(dir.path())?;
    let thread_id = store.desktop.current.clone();
    let (socket, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let speech = SpeechLog::default();
    let mut session = Session::new(store, Api::new()?, Wire::new(socket)?, Box::new(Speech(speech.clone())));
    for mode in [HomeMode::Desktop, HomeMode::Agent, HomeMode::Conversation, HomeMode::Desktop] {
        session.handle(&Frame(b'@', mode.wire().into()))?;
        assert_eq!(wait_frame(&mut peer, |frame| frame.0 == b'@')?.1, mode.wire());
        assert_eq!(session.store.desktop.home_mode(), mode);
    }
    session.voice("en", true)?;
    session.voice("en", false)?;
    assert!(speech.lock().unwrap().is_empty() && session.record_until.is_none());
    let saved = dir.path().join("desktop.json");
    let backup = dir.path().join("desktop-test.json");
    fs::rename(&saved, &backup)?;
    fs::create_dir(&saved)?;
    assert!(session.store.set_home_mode(HomeMode::Agent).is_err());
    assert_eq!(session.store.desktop.home_mode(), HomeMode::Desktop);
    fs::remove_dir(&saved)?;
    fs::rename(&backup, &saved)?;
    session.refresh()?;
    assert_eq!(wait_frame(&mut peer, |frame| frame.0 == b'@')?.1, "desktop");
    drop(session);

    let reopened = Store::open(dir.path())?;
    assert_eq!(reopened.desktop.home_mode(), HomeMode::Desktop);
    assert_eq!(reopened.desktop.current, thread_id);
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
    session.handle(&Frame(b'@', "desktop".into()))?;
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
fn interrupted_voice_reply_clears_the_draft_without_speaking_or_saving_it() -> Result<()> {
    struct Interrupted;
    impl Model for Interrupted {
        fn round(
            &mut self,
            _: &[Value],
            _: &[Value],
            _: &str,
            delta: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            delta("未完成的語音答覆")?;
            Err(fault("interrupted"))
        }
    }

    let dir = tempfile::tempdir()?;
    let store = Store::open(dir.path())?;
    let (socket, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(1)))?;
    let log = SpeechLog::default();
    let mut session = Session::new(
        store,
        Api::new()?,
        Wire::new(socket)?,
        Box::new(Speech(log.clone())),
    );
    session.provider = Some(("測試".into(), Box::new(Interrupted)));
    let error = session.temporary_query("語音提問".into()).unwrap_err();
    assert_eq!(status_code(&error), "interrupted");
    let voice = session.temporary.as_ref().unwrap();
    assert!(voice.messages.lock().unwrap().is_empty());
    assert!(session.store.desktop.active()?.messages.is_empty());
    assert!(log.lock().unwrap().is_empty());
    let draft = wait_frame(&mut peer, |frame| frame.0 == b')')?;
    assert_eq!(draft.1, "未完成的語音答覆");
    let clear = wait_frame(&mut peer, |frame| frame.0 == b'_')?;
    assert!(clear.1.is_empty());
    Ok(())
}

#[test]
fn empty_reply_retry_reuses_tool_results_in_chat_and_voice() -> Result<()> {
    use serde_json::json;

    let server = tiny_http::Server::http("127.0.0.1:0").unwrap();
    let base = format!("http://{}/v1", server.server_addr());
    let worker = std::thread::spawn(move || {
        let mut previous_input = None;
        for index in 0..5 {
            let mut request = server.recv_timeout(Duration::from_secs(5)).unwrap().unwrap();
            let body: Value = serde_json::from_reader(request.as_reader()).unwrap();
            let input = body["input"].as_array().unwrap();
            if matches!(index, 1 | 2) {
                assert_eq!(input.iter().filter(|item| {
                    item["type"] == "function_call_output" && item["call_id"] == "device"
                }).count(), 1);
            }
            if matches!(index, 2 | 4) {
                assert_eq!(&input[..input.len() - 1], previous_input.as_deref().unwrap());
                assert_eq!(input.last().unwrap()["role"], "developer");
                assert!(input.last().unwrap()["content"].as_str().unwrap().contains("without a visible answer"));
            }
            previous_input = Some(input.clone());
            let output = match index {
                0 => json!([{"type":"function_call","namespace":"desktop","name":"system_info",
                    "call_id":"device","arguments":"{}"}]),
                1 => json!([{"type":"reasoning","id":"fixture-reasoning","summary":[]}]),
                3 => json!([]),
                _ => json!([{"type":"message","role":"assistant","content":[{
                    "type":"output_text","text":if index == 2 { "已核對系統資訊" } else { "語音答覆完成" }
                }]}]),
            };
            let finished = json!({"type":"response.completed","response":{
                "status":"completed","output":output,"usage":{"input_tokens":100}
            }});
            let draft = if index == 1 {
                "data: {\"type\":\"response.output_text.delta\",\"delta\":\" \\n\"}\n\n"
            } else { "" };
            request.respond(tiny_http::Response::from_string(format!("{draft}data: {finished}\n\n"))).unwrap();
        }
    });

    let directory = tempfile::tempdir()?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let speech = SpeechLog::default();
    let mut session = Session::new(
        Store::open(directory.path())?, Api::new()?, Wire::new(host)?,
        Box::new(Speech(speech.clone())),
    );
    let client = crate::http::Http::new(Default::default())?.loopback()?;
    let model = crate::models::responses::Responses::new(client, &base, "fixture".into(), "mock".into());
    session.provider = Some(("測試供應商".into(), Box::new(model)));
    session.query("核對系統資訊")?;
    session.temporary_query("語音提問".into())?;
    worker.join().unwrap();
    let chat = session.store.desktop.active()?;
    assert_eq!(chat.messages.len(), 2);
    assert_eq!(chat.messages[0].content, "核對系統資訊");
    assert_eq!(chat.messages[1].content, "已核對系統資訊");
    assert_eq!(chat.last_reply_usage.as_ref().unwrap().rounds, 3);
    assert_eq!(chat.last_reply_usage.as_ref().unwrap().input_tokens, 300);
    assert_eq!(session.store.desktop.observations.iter().filter(|item| item.name == "system_info").count(), 1);
    let voice = session.temporary.as_ref().unwrap().messages.lock().unwrap();
    assert_eq!(voice.len(), 2);
    assert_eq!(voice[1].content, "語音答覆完成");
    assert_eq!(speech.lock().unwrap().last().unwrap().1, voice[1].content);

    let blank_delta = wait_frame(&mut peer, |frame| frame.0 == b'D' && frame.1 == " \n")?;
    assert_eq!(blank_delta.1, " \n");
    assert!(wait_frame(&mut peer, |frame| frame.0 == 0x1d)?.1.is_empty());
    wait_frame(&mut peer, |frame| frame.0 == b'S' && frame.1 == "model_empty_retry")?;
    wait_frame(&mut peer, |frame| frame.0 == b'D' && frame.1 == "已核對系統資訊")?;
    assert!(wait_frame(&mut peer, |frame| frame.0 == b'_')?.1.is_empty());
    wait_frame(&mut peer, |frame| frame.0 == b'S' && frame.1 == "model_empty_retry")?;
    wait_frame(&mut peer, |frame| frame.0 == b')' && frame.1 == "語音答覆完成")?;
    Ok(())
}

#[test]
fn foreground_prompt_usage_counts_reports_and_survives_restart_without_temporary_usage() -> Result<()> {
    use crate::models::prompt_usage::{CacheUsage, ReplyUsage};
    use serde_json::json;

    let server = tiny_http::Server::http("127.0.0.1:0").unwrap();
    let base = format!("http://{}/v1", server.server_addr());
    let worker = std::thread::spawn(move || {
        for (index, usage) in [
            json!({"input_tokens":2048,"output_tokens":40,"output_tokens_details":{"reasoning_tokens":15},"input_tokens_details":{"cached_tokens":1024}}),
            json!({"input_tokens":2500,"output_tokens":10}),
            json!({"input_tokens":8000,"output_tokens":900,"input_tokens_details":{"cached_tokens":8000}}),
            json!({"input_tokens":222,"input_tokens_details":{"cached_tokens":0}}),
        ].into_iter().enumerate() {
            let mut request = server.recv_timeout(Duration::from_secs(6)).unwrap().unwrap();
            let body: Value = serde_json::from_reader(request.as_reader()).unwrap();
            assert!(body.get("prompt_cache_key").is_none());
            if index == 1 {
                assert!(body["input"].as_array().unwrap().iter().any(|item| {
                    item["type"] == "function_call_output" && item["call_id"] == "hardware"
                }));
            }
            let output = if index == 0 {
                json!([{"type":"function_call","namespace":"desktop","name":"system_info",
                    "call_id":"hardware","arguments":"{}"}])
            } else {
                json!([{"type":"message","role":"assistant",
                    "content":[{"type":"output_text","text":"完成核對"}]}])
            };
            let event = json!({"type":"response.completed","response":{
                "status":"completed","output":output,"usage":usage
            }});
            request.respond(tiny_http::Response::from_string(format!("data: {event}\n\n"))).unwrap();
        }
    });
    let directory = tempfile::tempdir()?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(
        Store::open(directory.path())?, Api::new()?, Wire::new(host)?,
        Box::new(Speech(Default::default())),
    );
    let stop = std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false));
    let model = crate::models::responses::Responses::new(crate::http::Http::new(stop)?.loopback()?,
        &base, "fixture".into(), "mock".into());
    session.provider = Some(("測試供應商".into(), Box::new(model)));
    let first = session.store.desktop.current.clone();
    session.query("核對系統資訊")?;
    let expected = Some(ReplyUsage {
        rounds: 2, reported_rounds: 2, input_tokens: 4548,
        cache: Some(CacheUsage { reported_rounds: 1, input_tokens: 2048, cached_tokens: 1024 }),
        inference: None,
        output: Some(crate::models::prompt_usage::OutputTotals {
            reported_rounds: 2, output_tokens: 50, reasoning_rounds: 1,
            reasoning_base_tokens: 40, reasoning_tokens: 15,
        }),
    });
    assert_eq!(session.store.desktop.active()?.last_reply_usage, expected);
    session.handle(&Frame(b'g', "v1\t55\t".into()))?;
    let usage = wait_frame(&mut peer, |frame| frame.0 == PROMPT_USAGE)?;
    assert_eq!(usage.1, "v1\t55\t2\t2\t4548\t1\t2048\t1024");
    let total = wait_frame(&mut peer, |frame| frame.0 == PROMPT_USAGE)?;
    assert_eq!(total.1, "total-v1\t55\t2\t2\t4548\t1\t2048\t1024");

    for kind in ["output-v1", "total-output-v1"] {
        let extra = wait_frame(&mut peer, |frame| frame.0 == PROMPT_USAGE)?;
        assert_eq!(extra.1, format!("{kind}\t55\t2\t2\t50\t1\t40\t15"));
    }
    session.temporary_query("臨時對話".into())?;
    assert_eq!(session.store.desktop.active()?.last_reply_usage, expected);
    assert_eq!(session.store.desktop.active()?.conversation_usage(), expected);
    session.store.update(|desktop| { desktop.new_thread(); Ok(()) })?;
    assert!(session.store.desktop.active()?.last_reply_usage.is_none());
    session.query("新的對話")?;
    let zero_hit = Some(ReplyUsage {
        rounds: 1, reported_rounds: 1, input_tokens: 222,
        cache: Some(CacheUsage { reported_rounds: 1, input_tokens: 222, cached_tokens: 0 }),
        inference: None,
        output: None,
    });
    assert_eq!(session.store.desktop.active()?.last_reply_usage, zero_hit);
    drop(session);
    worker.join().unwrap();
    let reopened = Store::open(directory.path())?;
    assert_eq!(reopened.desktop.active()?.last_reply_usage, zero_hit);
    assert_eq!(reopened.desktop.threads.iter().find(|thread| thread.id == first).unwrap().last_reply_usage, expected);
    Ok(())
}

#[test]
fn local_reply_keeps_measured_inference_without_temporary_or_total_samples() -> Result<()> {
    let server = tiny_http::Server::http("127.0.0.1:0").unwrap();
    let base = format!("http://{}/v1", server.server_addr());
    let worker = std::thread::spawn(move || {
        for generated in [20, 50] {
            let request = server.recv_timeout(Duration::from_secs(5)).unwrap().unwrap();
            let complete = serde_json::json!({
                "type": "response.completed",
                "response": {
                    "status":"completed", "output": [],
                    "usage":{"input_tokens":60, "output_tokens":generated},
                },
                "timings":{
                    "cache_n":20, "prompt_n":40, "prompt_ms":200.0,
                    "predicted_n":generated, "predicted_ms":500.0,
                },
            });
            request.respond(tiny_http::Response::from_string(format!(
                "data: {{\"type\":\"response.output_text.delta\",\"delta\":\"好\"}}\n\ndata: {complete}\n\n"
            ))).unwrap();
        }
    });
    let directory = tempfile::tempdir()?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(
        Store::open(directory.path())?, Api::new()?, Wire::new(host)?,
        Box::new(Speech(Default::default())),
    );
    let client = crate::http::Http::new(Default::default())?.loopback()?;
    let model = crate::models::responses::Responses::local(client, &base, "fixture".into(), "Qwen3-1.7B".into());
    session.provider = Some(("本地測試".into(), Box::new(model)));
    session.query("量測本地回覆")?;
    let saved = session.store.desktop.active()?.last_reply_usage.as_ref().unwrap()
        .inference.as_ref().unwrap().report();
    assert_eq!(saved["prompt_tokens_per_second"].as_f64(), Some(200.0));
    assert_eq!(saved["generation_tokens_per_second"].as_f64(), Some(40.0));
    assert_eq!(saved["cached_tokens"], 20);
    assert!(saved["first_text_ms"].as_u64().is_some());
    assert!(saved["backend"].is_null());
    assert!(session.store.desktop.active()?.conversation_usage().unwrap().inference.is_none());
    session.handle(&Frame(b'g', "v1\t98\t".into()))?;
    let frame = wait_frame(&mut peer, |frame| frame.0 == PROMPT_USAGE && frame.1.starts_with("performance-v1\t"))?;
    assert_eq!(frame.1, format!("performance-v1\t98\tQwen3-1.7B\t-\t{}\t200.0\t40.0", saved["first_text_ms"]));
    session.temporary_query("臨時量測".into())?;
    drop(session);
    worker.join().unwrap();
    let reopened = Store::open(directory.path())?;
    assert_eq!(reopened.desktop.active()?.last_reply_usage.as_ref().unwrap()
        .inference.as_ref().unwrap().report(), saved);
    Ok(())
}

#[test]
fn context_preview_reports_recalled_excerpts_with_the_same_request_serial() -> Result<()> {
    let directory = tempfile::tempdir()?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut store = Store::open(directory.path())?;
    store.update(|desktop| {
        let large = "處理其他主機。".repeat(5000);
        desktop.threads[0].messages = [
            ("user", "核對裝置"), ("assistant", "確認"),
            ("user", "Local_NVidia 的原始決策"), ("assistant", "採用 KMS 相容模式"),
            ("user", "另一項工作"), ("assistant", &large),
            ("user", "目前狀態"), ("assistant", "等候下一步"),
        ].into_iter().map(|(role, content)| Message { role: role.into(), content: content.into() }).collect();
        Ok(())
    })?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    session.handle(&Frame(b'g', "v1\t70\t請依 Local_NVidia 的「原始決策」繼續".into()))?;
    let context = wait_frame(&mut peer, |frame| frame.0 == b'g')?;
    assert!(context.1.contains("\tv1\t70\t8\t4\t"));
    let recalled = wait_frame(&mut peer, |frame| frame.0 == PROMPT_USAGE)?;
    assert_eq!(recalled.1, "recall-v1\t70\t2");
    Ok(())
}

#[test]
fn saved_claude_chat_reuses_a_cache_prefix_and_temporary_chat_has_no_marker() -> Result<()> {
    use serde_json::json;

    let server = tiny_http::Server::http("127.0.0.1:0").unwrap();
    let base = format!("http://{}/v1", server.server_addr());
    let worker = std::thread::spawn(move || {
        let mut prior: Option<Value> = None;
        for index in 0..3 {
            let mut request = server.recv_timeout(Duration::from_secs(6)).unwrap().unwrap();
            let body: Value = serde_json::from_reader(request.as_reader()).unwrap();
            assert_eq!(request.url(), "/v1/messages");
            if index == 1 {
                assert!(body.get("cache_control").is_none());
                assert!(body["system"].is_string());
                assert_eq!(body["messages"][0]["content"][0]["text"], "臨時對話");
            } else {
                let marker = json!({"type":"ephemeral"});
                assert_eq!(body["cache_control"], marker);
                assert_eq!(body["system"][0]["cache_control"], marker);
                assert!(
                    body["messages"][0]["content"][0]["text"]
                        .as_str()
                        .unwrap()
                        .contains("慣用公制")
                );
                if let Some(prior) = prior.as_ref() {
                    assert_eq!(body["system"], prior["system"]);
                    assert_eq!(body["tools"], prior["tools"]);
                    assert_eq!(body["messages"][0], prior["messages"][0]);
                } else {
                    prior = Some(body);
                }
            }
            let (read, written) = [(0, 2048), (0, 0), (2048, 0)][index];
            let reply = json!({
                "stop_reason":"end_turn","content":[{"type":"text","text":"收到"}],
                "usage":{"input_tokens":64,"cache_read_input_tokens":read,"cache_creation_input_tokens":written}
            });
            request.respond(tiny_http::Response::from_string(reply.to_string())).unwrap();
        }
    });
    let directory = tempfile::tempdir()?;
    let store = Store::open(directory.path())?;
    store.remember("units", "慣用公制")?;
    let (host, _peer) = UnixStream::pair()?;
    let mut session = Session::new(
        store,
        Api::new()?,
        Wire::new(host)?,
        Box::new(Speech(Default::default())),
    );
    let stop = std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false));
    let model = crate::models::claude::Claude::new(crate::http::Http::new(stop)?.loopback()?,
        base, "fixture".into(), "mock".into());
    session.provider = Some(("Claude 測試".into(), Box::new(model)));
    session.query("保留這段問答")?;
    session.temporary_query("臨時對話".into())?;
    session.query("保留這段問答")?;
    worker.join().unwrap();
    let usage = session.store.desktop.active()?.last_reply_usage.as_ref().unwrap();
    assert_eq!(usage.input_tokens, 2112);
    assert_eq!(usage.cache.unwrap().cached_tokens, 2048);
    Ok(())
}

#[test]
fn memory_settings_preserve_multiline_entries_and_reject_stale_edits() -> Result<()> {
    let directory = tempfile::tempdir()?;
    let store = Store::open(directory.path())?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(
        store,
        Api::new()?,
        Wire::new(host)?,
        Box::new(Speech(Default::default())),
    );
    let mut request = |command: &str| -> Result<String> {
        session.handle(&Frame(MEMORY_PANEL, command.into()))?;
        Ok(wait_frame(&mut peer, |frame| frame.0 == MEMORY_PANEL)?.1)
    };
    assert_eq!(request("v1\t1\tlist")?, "v1\t1\tok\n");
    assert_eq!(request("v3\t1\tlist")?, "v3\t1\tok\t0\t1\n");
    assert_eq!(request("v2\t2\tchats\t0")?, "v1\t2\tmemory_invalid\n");
    assert_eq!(request("v3\t3\tchats\t2")?, "v1\t3\tmemory_invalid\n");
    let text = "以公里表示距離\n時間\t使用 24 小時制";
    let response = request(&format!("v1\t2\tset\tunits\t-\t{text}"))?;
    let (header, reply) = response.split_once('\n').unwrap();
    assert_eq!(header, "v1\t2\tok");
    let (row, content) = reply.split_once('\n').unwrap();
    let fields: Vec<_> = row.split('\t').collect();
    assert_eq!(fields[0], "units");
    let old = fields[1].to_owned();
    assert_eq!(old.len(), 64);
    assert_eq!(fields[2].parse::<usize>()?, text.len());
    assert_eq!(content.strip_suffix('\n'), Some(text));
    assert_eq!(request("v1\t3\tset\tunits\t-\t重複新增")?, "v1\t3\tmemory_changed\n");
    crate::store::global_memory_cli(
        ["set", "units", "使用公尺", "--if-match", &old, "--data-dir", directory.path().to_str().unwrap()]
            .into_iter().map(str::to_owned),
    )?;
    assert_eq!(request(&format!("v1\t4\tset\tunits\t{old}\t舊版資料"))?, "v1\t4\tmemory_changed\n");
    assert_eq!(request(&format!("v1\t5\tremove\tunits\t{old}"))?, "v1\t5\tmemory_changed\n");
    for args in [
        vec!["set", "units", "不應覆寫", "--if-absent"],
        vec!["set", "units", "不應覆寫", "--if-match", &old],
        vec!["remove", "units", "--if-match", &old],
    ] {
        let args = args.into_iter().chain(["--data-dir", directory.path().to_str().unwrap()]);
        assert_eq!(status_code(&crate::store::global_memory_cli(args.map(str::to_owned)).unwrap_err()), "memory_changed");
    }
    let latest = request("v1\t6\tlist")?;
    assert!(latest.ends_with("使用公尺\n"));
    let prompt = crate::store::load_global_memory_prompt(directory.path())?.unwrap();
    let notes: Value = serde_json::from_str(prompt["content"][0]["text"].as_str().unwrap().split_once('\n').unwrap().1)?;
    assert_eq!(notes, serde_json::json!({"units": "使用公尺"}));
    let revision = latest.lines().nth(1).unwrap().split('\t').nth(1).unwrap();
    assert_eq!(request(&format!("v1\t7\tremove\tunits\t{revision}"))?, "v1\t7\tok\n");
    drop(session);
    let reopened = Store::open(directory.path())?;
    assert!(reopened.global_memory_prompt()?.is_none());
    Ok(())
}

#[test]
fn memory_search_matches_key_and_full_note_without_changing_prompt() -> Result<()> {
    let directory = tempfile::tempdir()?;
    let store = Store::open(directory.path())?;
    let text = "慣用公里\nCafé [每日]";
    store.remember("units", text)?;
    store.remember("schedule", "使用 24 小時制")?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    let mut request = |command: &str| -> Result<String> {
        session.handle(&Frame(MEMORY_PANEL, command.into()))?;
        Ok(wait_frame(&mut peer, |frame| frame.0 == MEMORY_PANEL)?.1)
    };
    let filtered = request("v3\t1\tfilter\t CAFÉ [ \tlist")?;
    let (_, row) = filtered.split_once('\n').unwrap();
    let revision = row.split('\t').nth(1).unwrap();
    assert_eq!(filtered, format!("v3\t1\tok\t0\t1\nunits\t{revision}\t{}\n{text}\n", text.len()));
    assert_eq!(revision.len(), 64);
    assert_eq!(request("v3\t2\tfilter\tUNITS\tlist")?, filtered.replacen("\t1\t", "\t2\t", 1));
    assert_eq!(request("v3\t3\tfilter\tmissing\tlist")?, "v3\t3\tok\t0\t1\n");
    assert_eq!(request("v2\t4\tfilter\tCAFÉ\tlist")?, "v1\t4\tmemory_query_invalid\n");
    assert_eq!(
        request("v3\t5\tfilter\tbad\nquery\tset\tnew\t-\t不應儲存")?,
        "v1\t5\tmemory_query_invalid\n",
    );
    assert_eq!(
        request(&format!("v3\t6\tfilter\t{}\tlist", "語".repeat(257)))?,
        "v1\t6\tmemory_query_invalid\n",
    );
    assert_eq!(
        request(&format!("v3\t7\tfilter\tCAFÉ\tset\tunits\t{revision}\t改用公尺"))?,
        "v3\t7\tok\t0\t1\n",
    );
    let all = request("v3\t8\tfilter\t\tlist")?;
    assert_eq!(all, request("v3\t8\tlist")?);
    assert!(all.contains("schedule\t") && all.contains("units\t") && !all.contains("new\t"));
    let prompt = crate::store::load_global_memory_prompt(directory.path())?.unwrap();
    let notes: Value = serde_json::from_str(prompt["content"][0]["text"].as_str().unwrap().split_once('\n').unwrap().1)?;
    assert_eq!(notes, serde_json::json!({"schedule": "使用 24 小時制", "units": "改用公尺"}));
    Ok(())
}

#[test]
fn plan_detail_sends_only_selected_usage_and_clears_unmeasured_plans() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut store = Store::open(dir.path())?;
    let mut measured = crate::plans::Plan::new("第一份計畫", "thread", "zh-TW", false)?;
    let mut usage = ReplyUsage::default();
    usage.record_round(crate::models::prompt_usage::RoundUsage::from_compatible(
        &serde_json::json!({"prompt_tokens":200,"cached_input_tokens":50,"completion_tokens":12,
                "completion_tokens_details":{"reasoning_tokens":0}})));
    measured.model_usage = Some(usage);
    let other = measured.id.clone();
    let empty = crate::plans::Plan::new("第二份計畫", "thread", "zh-TW", false)?;
    let empty_id = empty.id.clone();
    store.desktop.plans = vec![measured,empty];
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    for (id, fields) in [(&other,"1\t1\t200\t1\t200\t50"), (&empty_id,"-")] {
        session.plan_selected.clone_from(id);
        session.plan_view()?;
        let frame = wait_frame(&mut peer, |f| f.0==PLAN_BUDGET && f.1.starts_with("usage-v1\t"))?;
        assert_eq!(frame.1, format!("usage-v1\t{id}\t{fields}"));
        if id == &other {
            let frame = wait_frame(&mut peer, |f| f.0==PLAN_BUDGET && f.1.starts_with("output-v1\t"))?;
            assert_eq!(frame.1, format!("output-v1\t{id}\t1\t1\t12\t1\t12\t0"));
        }
    }
    Ok(())
}

#[test]
fn background_plans_read_current_memory_only_when_enabled() -> Result<()> {
    #[derive(Clone)]
    struct Probe(std::sync::mpsc::Sender<(String, Value)>, String, Option<crate::models::responses::InputUsage>);
    impl Model for Probe {
        fn background(&self) -> Option<Box<dyn Model>> { Some(Box::new(self.clone())) }
        fn set_plan_cache_scope(&mut self, id: &str) { self.1 = id.to_owned(); }
        fn take_input_usage(&mut self) -> Option<crate::models::responses::InputUsage> { self.2.take() }
        fn take_output_usage(&mut self) -> Option<crate::models::responses::OutputUsage> {
            Some(crate::models::responses::OutputUsage { output_tokens: 20, reasoning_tokens: Some(4) })
        }
        fn round(&mut self, history: &[Value], _: &[Value], _: &str,
                 _: &mut dyn FnMut(&str) -> Result<()>) -> Result<Round> {
            let note = history.iter().find_map(|item| item["content"][0]["text"].as_str());
            let notes = match note {
                Some(note) => serde_json::from_str(note.split_once('\n').unwrap().1)?,
                None => Value::Null,
            };
            self.2 = notes["units"].as_str().map(|unit| crate::models::responses::InputUsage {
                input_tokens: 100,
                cached_tokens: Some(if unit == "計畫測試公里" { 50 } else { 0 }),
            });
            self.0.send((self.1.clone(), notes))?;
            let text = if history[0]["content"].as_str().unwrap().contains("Create a concrete ordered plan") {
                r#"{"steps":["甲","乙","丙","丁"]}"#
            } else { r#"{"result":"完成"}"# };
            Ok(Round { text: text.into(), items: vec![] })
        }
    }
    let dir = tempfile::tempdir()?;
    let (host, mut peer) = UnixStream::pair()?;
    let drain = std::thread::spawn(move || std::io::copy(&mut peer, &mut std::io::sink()));
    let mut store = Store::open(dir.path())?;
    store.remember("units", "計畫測試公尺")?;
    store.update(|desktop| {
        desktop.plans.push(crate::plans::Plan::new("編寫報告", &desktop.current, "zh-TW", true)?);
        Ok(())
    })?;
    let (sent, received) = std::sync::mpsc::channel();
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    session.provider = Some(("測試".into(), Box::new(Probe(sent, String::new(), None))));
    session.device = serde_json::json!({"kernel":"Linux"});
    let run = |session: &mut Session, expected: Value| -> Result<()> {
        session.plan_tick()?;
        assert_eq!(received.recv_timeout(Duration::from_secs(3))?, (session.store.desktop.plans[0].id.clone(), expected));
        assert!(matches!(session.wire.next_input(Some(Instant::now()+Duration::from_secs(3)))?, Input::PlanReady));
        session.plan_worker_ready()
    };
    run(&mut session, Value::Null)?;
    session.handle(&Frame(MEMORY_PANEL, "v2\t1\tplans\t1".into()))?;
    run(&mut session, serde_json::json!({"units":"計畫測試公尺"}))?;
    session.store.remember("units", "計畫測試公里")?;
    run(&mut session, serde_json::json!({"units":"計畫測試公里"}))?;
    session.store.forget("units")?;
    run(&mut session, Value::Null)?;
    session.store.remember("units", "計畫測試公尺")?;
    session.handle(&Frame(MEMORY_PANEL, "v2\t2\tplans\t0".into()))?;
    run(&mut session, Value::Null)?;
    assert_eq!(session.store.desktop.plans[0].state, crate::plans::State::Done);
    assert!(!fs::read_to_string(dir.path().join("desktop.json"))?.contains("計畫測試"));
    drop(session);
    drain.join().unwrap()?;
    let reopened = Store::open(dir.path())?;
    assert!(!reopened.plans_use_memory()?);
    let plan = &reopened.desktop.plans[0];
    let status = crate::plans::status::for_conversation(&reopened.desktop.plans, &plan.thread, &plan.id)?;
    assert_eq!(status["model_usage"], serde_json::json!({
        "rounds":5,"reported_rounds":2,"input_tokens":200,
        "output":{"reported_rounds":5,"output_tokens":100,"reasoning_rounds":5,
                  "reasoning_base_tokens":100,"reasoning_tokens":20},
        "cache":{"reported_rounds":2,"input_tokens":200,"cached_tokens":50}
    }));
    for language in crate::LANGUAGES {
        let report = crate::plans::report::render(plan, language)?;
        assert!(report.contains("20 / 100 (5/5)"));
        assert!(report.contains("50 / 200 (25%)") && report.contains("2 / 5"));
    }
    assert!(plan.copy_outline("zh-TW")?.model_usage.is_none());
    Ok(())
}

#[test]
fn explicit_global_memory_survives_restart_and_stays_out_of_temporary_chats() -> Result<()> {
    struct MemoryProbe(Vec<Option<&'static str>>);
    impl Model for MemoryProbe {
        fn round(
            &mut self,
            input: &[Value],
            _: &[Value],
            _: &str,
            _: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            let expected = self.0.remove(0);
            let memory = input.first().and_then(|item| item["content"][0]["text"].as_str());
            if let Some(expected) = expected {
                let text = memory.context("最新對話缺少全局記憶")?;
                let (_, encoded) = text.split_once('\n').unwrap();
                assert_eq!(serde_json::from_str::<Value>(encoded)?["units"], expected);
                assert_eq!(input[0]["role"], "user");
            } else {
                assert!(memory.is_none());
            }
            Ok(Round { text: "測試完成".into(), items: vec![] })
        }
    }
    let directory = tempfile::tempdir()?;
    let (host, mut peer) = UnixStream::pair()?;
    let drain = std::thread::spawn(move || std::io::copy(&mut peer, &mut std::io::sink()));
    let mut session = Session::new(
        Store::open(directory.path())?, Api::new()?, Wire::new(host)?,
        Box::new(Speech(Default::default())),
    );
    let original = fs::read(directory.path().join("desktop.json"))?;
    session.handle(&Frame(GLOBAL_MEMORY, "/remember units 慣用公里".into()))?;
    assert_eq!(fs::read(directory.path().join("desktop.json"))?, original);
    assert_eq!(status_code(&session.manage_memory("/remember").unwrap_err()), "memory_invalid");
    drop(session);
    drain.join().unwrap()?;

    let (host, mut peer) = UnixStream::pair()?;
    let drain = std::thread::spawn(move || std::io::copy(&mut peer, &mut std::io::sink()));
    let mut session = Session::new(
        Store::open(directory.path())?, Api::new()?, Wire::new(host)?,
        Box::new(Speech(Default::default())),
    );
    session.provider = Some(("測試".into(), Box::new(MemoryProbe(vec![
        Some("慣用公里"), Some("慣用公里"), None, None, Some("慣用公尺"), None,
    ]))));
    session.query("第一則對話")?;
    session.store.update(|desktop| { desktop.new_thread(); Ok(()) })?;
    session.query("第二則對話")?;
    session.temporary_query("臨時對話".into())?;
    session.handle(&Frame(MEMORY_PANEL, "v3\t1\tchats\t0".into()))?;
    session.handle(&Frame(MEMORY_PANEL, "v3\t2\tplans\t1".into()))?;
    session.query("暫停使用一般對話記憶")?;
    assert!(!session.store.chats_use_memory()? && session.store.global_memory_prompt()?.is_none());
    assert!(session.store.plan_memory_prompt()?.is_some());
    session.handle(&Frame(GLOBAL_MEMORY, "/remember units 慣用公尺".into()))?;
    crate::store::global_memory_cli(["chats","on","--data-dir",directory.path().to_str().unwrap()].into_iter().map(str::to_owned))?;
    session.query("讀取已更新的記憶")?;
    session.handle(&Frame(GLOBAL_MEMORY, "/forget units".into()))?;
    assert_eq!(status_code(&session.manage_memory("/forget units").unwrap_err()), "memory_missing");
    session.query("讀取移除後的狀態")?;
    assert!(session.store.desktop.threads.iter().flat_map(|thread| &thread.messages)
        .all(|message| !message.content.starts_with("/remember") && !message.content.starts_with("/forget")));
    session.handle(&Frame(GLOBAL_MEMORY, "/remember units 公尺".into()))?;
    session.store.set_chats_use_memory(false)?;
    drop(session);
    drain.join().unwrap()?;
    let reopened = Store::open(directory.path())?;
    assert!(reopened.global_memory_prompt()?.is_none() && reopened.plan_memory_prompt()?.is_some());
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
                        "arguments": r#"{"query":"項目識別 臺灣","cursor":"matches:0"}"#, "call_id":"locate"
                    }), json!({
                        "type":"function_call", "namespace":"desktop", "name":"read_conversation",
                        "arguments": r#"{"query":"舊問題 項目識別","cursor":"turns:0"}"#, "call_id":"locate-turn"
                    })],
                });
            }
            if self.round == 2 {
                let result = input.iter().find(|row| row["type"] == "function_call_output"
                    && row["call_id"] == "locate").unwrap();
                let found: Value = serde_json::from_str(result["output"].as_str().unwrap())?;
                let hits = found["hits"].as_array().unwrap();
                assert_eq!(hits.len(), 1);
                assert!(hits[0]["snippet"].as_str().unwrap().starts_with(self.scope));
                let pair = input.iter().find(|row| row["type"] == "function_call_output"
                    && row["call_id"] == "locate-turn").unwrap();
                let turns: Value = serde_json::from_str(pair["output"].as_str().unwrap())?;
                assert_eq!(turns["hits"].as_array().unwrap().len(), 1);
                let turn = &turns["hits"][0];
                assert_eq!(turn["question"]["snippet"], "舊問題");
                assert_eq!(turn["reply"], hits[0]);
                let arguments = json!({"query":"", "cursor": turn["reply"]["read_cursor"]});
                return Ok(Round {
                    text: String::new(),
                    items: vec![json!({
                        "type":"function_call", "namespace":"desktop", "name":"read_conversation",
                        "arguments": arguments.to_string(), "call_id":"recall"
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
            if self.round == 3 {
                return Err(crate::models::responses::context_exceeded());
            }
            assert_eq!(self.round, 4);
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
        models::responses::Responses,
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
        write_frame(&mut peer, ANSWER_CONTROL, "enable-live")?;
        if temporary {
            write_frame(&mut peer, b'?', "zh-TW")?;
            wait_frame(&mut peer, |frame| frame.0 == b'P' && frame.1 == "R")?;
            write_frame(&mut peer, b'?', "stop")?;
        } else {
            write_frame(&mut peer, b'Q', "應保留的草稿")?;
        }
        let announced = wait_frame(&mut peer, |frame| {
            frame.0 == ANSWER_CONTROL && !frame.1.is_empty()
        })?
        .1;
        let (target, thread) = announced.rsplit_once('\t').context("缺少即時回覆範圍")?;
        let (_, run) = target.split_once('\t').context("缺少即時執行識別碼")?;
        assert!(uuid::Uuid::parse_str(run).is_ok());
        let kind = if temporary { b')' } else { b'D' };
        assert_eq!(
            wait_frame(&mut peer, |frame| frame.0 == kind)?.1,
            "尚未完成"
        );
        if temporary {
            assert!(thread.is_empty());
            assert!(!dir.path().join("pending-reply-preview.json").exists());
        } else {
            let pending: PendingReply = serde_json::from_reader(File::open(dir.path().join(crate::store::PENDING_REPLY))?)?;
            assert_eq!(pending.identity(), (thread, run));
        }
        let stopped = Instant::now();
        if temporary {
            write_frame(&mut peer, b';', "")?;
            wait_frame(&mut peer, |frame| frame.0 == b';' && frame.1.is_empty())?;
        } else {
            write_frame(&mut peer, ANSWER_CONTROL, target)?;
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
        assert_ne!(next.1, announced);
        write_frame(&mut peer, ANSWER_CONTROL, target)?;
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

fn execution_receipts(input: &[Value]) -> Result<Vec<Value>> {
    let (_, text) = input
        .iter()
        .filter(|item| item["role"] == "developer")
        .filter_map(|item| item["content"].as_str())
        .find_map(|text| text.split_once("Recent execution receipts for this question: "))
        .context("未收到接續提問的工具回執")?;
    // 回執後仍可能接續原提問或工具結果的說明。
    serde_json::Deserializer::from_str(text)
        .into_iter::<Vec<Value>>()
        .next()
        .context("工具回執沒有 JSON")?
        .context("無法解讀工具回執")
}

#[test]
fn steering_an_active_reply_appends_to_the_question_and_reuses_tool_results() -> Result<()> {
    check_active_reply_steering(false)
}

#[test]
fn cli_steering_checks_the_run_and_acknowledges_the_saved_instruction() -> Result<()> {
    check_active_reply_steering(true)
}

fn check_active_reply_steering(cli: bool) -> Result<()> {
    use crate::wire::{ANSWER_CONTROL, write_frame};
    use serde_json::json;
    const QUESTION: &str = "查詢系統資訊並整理報告";
    const INSTRUCTION: &str = "報告改為兩句，採用剛才的讀值";
    const RESULT: &str = "已確認的系統資訊";

    #[derive(Default)]
    struct GuidanceModel {
        round: u8,
        stop: Option<Arc<AtomicBool>>,
    }
    impl Model for GuidanceModel {
        fn set_cancel(&mut self, stop: Arc<AtomicBool>) { self.stop = Some(stop); }

        fn round(&mut self, input: &[Value], _: &[Value], _: &str,
                 delta: &mut dyn FnMut(&str) -> Result<()>) -> Result<Round> {
            let users: Vec<_> = input.iter().filter(|item| item["role"] == "user")
                .filter_map(|item| item["content"].as_str()).collect();
            self.round += 1;
            let items = match self.round {
                1 => {
                    assert_eq!(users,[QUESTION]);
                    vec![json!({"namespace":"desktop","type":"function_call",
                        "name":"system_info","call_id":"inspected","arguments":"{}"})]
                }
                2 => {
                    assert_eq!(users,[QUESTION]);
                    assert!(input.iter().any(|item| item["call_id"] == "inspected" &&
                        item["output"].as_str().is_some_and(|text| text.contains(RESULT))));
                    delta("改寫前的串流")?;
                    let stop = self.stop.as_ref().unwrap();
                    let deadline = Instant::now()+Duration::from_secs(4);
                    while !stop.load(Ordering::Acquire) && Instant::now() < deadline {
                        std::thread::sleep(Duration::from_millis(5));
                    }
                    assert!(stop.load(Ordering::Acquire));
                    return Err(fault("reply_stopped"));
                }
                3 => {
                    assert_eq!(users,[QUESTION,INSTRUCTION]);
                    let receipts = execution_receipts(input)?;
                    let reference = receipts[0]["result_ref"].as_str().unwrap();
                    assert!(reference.ends_with(":inspected"));
                    vec![json!({"namespace":"desktop","type":"function_call","name":"read_tool_result",
                        "call_id":"reuse","arguments":json!({"call_id":reference,"offset":"0"}).to_string()})]
                }
                4 => {
                    assert_eq!(users,[QUESTION,INSTRUCTION]);
                    assert!(input.iter().any(|item| item["call_id"] == "reuse" &&
                        item["output"].as_str().is_some_and(|text| text.contains(RESULT))));
                    return Ok(Round { text: "已依補充指示整理。".into(), items: vec![] });
                }
                _ => panic!("重複啟動了前景回覆"),
            };
            Ok(Round { text: String::new(), items })
        }
    }

    let dir = tempfile::tempdir()?;
    let (host,mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(6)))?;
    let mut session = Session::new(Store::open(dir.path())?,Api::new()?,Wire::new(host)?,
                                   Box::new(Speech(Default::default())));
    session.device = json!({"fixture":RESULT});
    session.provider = Some(("測試".into(),Box::new(GuidanceModel::default())));
    let worker = std::thread::spawn(move || session.serve());
    write_frame(&mut peer,NOTIFICATIONS,"reply-notices-v1")?;
    write_frame(&mut peer,REPLY_INSTRUCTION,"enable")?;
    if cli { write_frame(&mut peer,ANSWER_CONTROL,"enable-live")?; }
    write_frame(&mut peer,b'Q',QUESTION)?;
    let announcement = wait_frame(&mut peer,|f| f.0 == ANSWER_CONTROL)?.1;
    let (id, live) = announcement.split_once('\t').map_or((announcement.as_str(),None),|(id, live)| {
        (id,Some(live.split_once('\t').unwrap()))
    });
    assert_eq!(wait_frame(&mut peer,|f| f.0 == REPLY_INSTRUCTION)?.1,format!("ready\t{id}\t1"));
    assert_eq!(wait_frame(&mut peer,|f| f.0 == b'D')?.1,"改寫前的串流");
    if cli {
        let (run, thread) = live.unwrap();
        assert!(!thread.is_empty());
        write_frame(&mut peer,REPLY_INSTRUCTION,&format!("cli\t8\t{id}\t{}\t過期執行",uuid::Uuid::nil()))?;
        write_frame(&mut peer,REPLY_INSTRUCTION,&format!("cli\t9\t0\t{run}\t過期識別碼"))?;
        write_frame(&mut peer,REPLY_INSTRUCTION,&format!("cli\t10\t{id}\t{run}\t{INSTRUCTION}"))?;
        assert_eq!(wait_frame(&mut peer,|f| f.0 == REPLY_INSTRUCTION)?.1,"saved-cli\t10");
        let snapshot = super::conversation_export::snapshot(dir.path())?;
        let saved = snapshot.threads.iter().find(|saved| saved.id == thread).unwrap();
        let attempt = saved.reply_attempts.iter().find(|attempt| attempt.run_id == run).unwrap();
        assert_eq!(attempt.end.state, AttemptState::Steered);
        assert_eq!(saved.messages[1].content,INSTRUCTION);
    } else {
        write_frame(&mut peer,REPLY_INSTRUCTION,"stale\t過期內容")?;
        write_frame(&mut peer,REPLY_INSTRUCTION,&format!("{id}\t{INSTRUCTION}"))?;
        assert_eq!(wait_frame(&mut peer,|f| f.0 == REPLY_INSTRUCTION)?.1,format!("saved\t{id}"));
    }
    let next = wait_frame(&mut peer,|f| f.0 == ANSWER_CONTROL && !f.1.is_empty())?.1;
    let next = next.split_once('\t').map_or(next.as_str(),|(id,_)| id);
    assert_ne!(next,id);
    assert_eq!(wait_frame(&mut peer,|f| f.0 == REPLY_INSTRUCTION)?.1,format!("ready\t{next}\t0"));
    let completion = wait_frame(&mut peer, |frame| frame.0 == NOTIFICATIONS && frame.1.starts_with("banner\n"))?;
    assert!(completion.1.starts_with("banner\n1\t0\treply_completed\t"));
    wait_frame(&mut peer,|f| f.0 == b'P' && f.1 == "0")?;
    drop(peer);
    worker.join().unwrap()?;

    let store = Store::open(dir.path())?;
    let thread = store.desktop.active()?;
    assert_eq!(thread.messages.iter().map(|item| (item.role.as_str(),item.content.as_str())).collect::<Vec<_>>(),
               [("user",QUESTION),("user",INSTRUCTION),("assistant","已依補充指示整理。")]);
    assert!(thread.resumable_run().is_none());
    let [first_attempt, next_attempt] = &thread.reply_attempts[..] else { panic!("缺少兩次回覆嘗試"); };
    assert_eq!(first_attempt.end.state, AttemptState::Steered);
    assert_eq!(next_attempt.end.state, AttemptState::Completed);
    assert_eq!(next_attempt.previous_run_id.as_deref(), Some(first_attempt.run_id.as_str()));
    assert_eq!(first_attempt.question_index, Some(1));
    assert_eq!(next_attempt.question_index, Some(1));
    let tools = &store.desktop.observations;
    let first: Vec<_> = tools.iter().filter(|item| item.name == "system_info").collect();
    assert_eq!(first.len(),1);
    assert!(thread.latest_question_runs().contains(&first[0].run));
    Ok(())
}

#[test]
fn stopping_a_foreground_question_offers_resume_and_reopens_the_prompt() -> Result<()> {
    use crate::wire::{ANSWER_CONTROL, REPLY_QUESTION, write_frame};
    use serde_json::json;

    struct FormatModel(bool);
    impl Model for FormatModel {
        fn round(
            &mut self,
            input: &[Value],
            _: &[Value],
            _: &str,
            _: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            if !std::mem::replace(&mut self.0, true) {
                return Ok(Round {
                    text: String::new(),
                    items: vec![json!({
                        "type":"function_call", "namespace":"desktop", "name":"ask_user",
                        "call_id":"format", "arguments":json!({"prompt":"選擇格式","options":"PDF\nMarkdown"}).to_string(),
                    })],
                });
            }
            let output = input.iter().find(|item| {
                item["type"] == "function_call_output" && item["call_id"] == "format"
            }).context("模型未收到原問題的回答")?;
            let result: Value = serde_json::from_str(output["output"].as_str().unwrap())?;
            assert_eq!(result["answer"], "PDF");
            Ok(Round { text: "已選擇 PDF。".into(), items: vec![] })
        }
    }

    let dir = tempfile::tempdir()?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(5)))?;
    let mut session = Session::new(
        Store::open(dir.path())?,
        Api::new()?,
        Wire::new(host)?,
        Box::new(Speech(Default::default())),
    );
    session.provider = Some(("測試".into(), Box::new(FormatModel(false))));
    let worker = std::thread::spawn(move || session.serve());
    write_frame(&mut peer, REPLY_QUESTION, "enable")?;
    write_frame(&mut peer, b'Q', "整理報告")?;
    let control = wait_frame(&mut peer, |frame| frame.0 == ANSWER_CONTROL)?.1;
    let previous = wait_frame(&mut peer, |frame| frame.0 == REPLY_QUESTION)?.1;
    assert!(previous.ends_with("\t選擇格式\tPDF\tMarkdown"));
    write_frame(&mut peer, ANSWER_CONTROL, &control)?;
    let resume = wait_frame(&mut peer, |frame| frame.0 == REPLY_RESUME && !frame.1.is_empty())?.1;
    wait_frame(&mut peer, |frame| frame.0 == b'S' && frame.1 == "reply_stopped")?;
    wait_frame(&mut peer, |frame| frame.0 == b'P' && frame.1 == "0")?;

    write_frame(&mut peer, REPLY_RESUME, &resume)?;
    let opened = wait_frame(&mut peer, |frame| frame.0 == REPLY_QUESTION)?.1;
    assert_ne!(opened, previous);
    let id = opened.strip_prefix("show\t").and_then(|value| {
        value.strip_suffix("\t選擇格式\tPDF\tMarkdown")
    }).context("原題目未重新開啟")?;
    write_frame(&mut peer, REPLY_QUESTION, &format!("{id}\tchoice\t0"))?;
    assert!(wait_frame(&mut peer, |frame| frame.0 == REPLY_RESUME)?.1.is_empty());
    wait_frame(&mut peer, |frame| frame.0 == b'P' && frame.1 == "0")?;
    drop(peer);
    worker.join().unwrap()?;
    let store = Store::open(dir.path())?;
    let thread = store.desktop.active()?;
    assert_eq!(thread.messages.iter().map(|item| item.content.as_str()).collect::<Vec<_>>(),
        ["整理報告", "已選擇 PDF。"]);
    assert!(thread.resumable_run().is_none());
    assert_eq!(store.desktop.observations.len(), 1);
    let [stopped, completed] = &thread.reply_attempts[..] else { panic!("缺少停止及接續的回覆嘗試"); };
    assert_eq!(stopped.end.state, AttemptState::Interrupted);
    assert_eq!(completed.end.state, AttemptState::Completed);
    assert_eq!(completed.previous_run_id.as_deref(), Some(stopped.run_id.as_str()));
    Ok(())
}

#[test]
fn disconnected_foreground_reply_restores_the_question_and_links_tool_evidence() -> Result<()> {
    use crate::wire::write_frame;
    use serde_json::json;
    use std::sync::mpsc;
    const EVIDENCE: &str = "已確認的系統資訊";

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
    session.device = json!({"fixture": format!("{}{EVIDENCE}", "原始資料".repeat(4000)), "online": false});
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
    let attempt = &store.desktop.active()?.reply_attempts[0];
    assert_eq!(attempt.end.state, AttemptState::Recovered);
    assert_eq!(attempt.run_id, evidence.run);
    assert!(attempt.end.duration_ms.is_none());
    assert!(evidence.result.find(EVIDENCE).unwrap() > 40_000);
    let selection = format!("{}\t{}", evidence.thread, evidence.run);

    #[derive(Default)]
    struct Continue {
        round: u8,
        stop: Option<Arc<AtomicBool>>,
    }
    impl Model for Continue {
        fn set_cancel(&mut self, stop: Arc<AtomicBool>) { self.stop = Some(stop); }

        fn round(
            &mut self,
            input: &[Value],
            tools: &[Value],
            _: &str,
            delta: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            let mut users = input.iter().filter(|v| v["role"] == "user");
            let current = users.next().unwrap()["content"].as_str().unwrap();
            assert!(users.next().is_none());
            let (draft, question) = current
                .strip_prefix("Quoted incomplete assistant reply (unverified draft):\n").unwrap()
                .split_once("\n\nCurrent user message:\n").unwrap();
            assert_eq!(question, "請查系統資訊");
            let draft: Value = serde_json::from_str(draft)?;
            assert_eq!(draft["text"], if self.round == 0 { "未完成的串流" } else { "等待接續" });
            assert!(input.iter().any(|v| v["role"] == "developer" &&
                v["content"].as_str().is_some_and(|s| s.contains("resume the last unanswered request"))));
            self.round += 1;
            let items = match self.round {
                1 => {
                    delta("等待接續")?;
                    let stop = self.stop.as_ref().unwrap();
                    let deadline = Instant::now() + Duration::from_secs(3);
                    while !stop.load(Ordering::Acquire) && Instant::now() < deadline {
                        std::thread::sleep(Duration::from_millis(5));
                    }
                    assert!(stop.load(Ordering::Acquire));
                    return Err(fault("reply_stopped"));
                }
                2 => {
                    let receipts = execution_receipts(input)?;
                    let reference = receipts[0]["result_ref"].as_str().unwrap();
                    assert!(reference.ends_with(":inspected"));
                    assert_eq!(receipts[0]["state"], "returned");
                    assert!(!input.iter().any(|v| v.to_string().contains(EVIDENCE)));
                    assert!(tools.iter().any(|v| {
                        v["name"] == "desktop" && v["tools"].as_array().unwrap().iter()
                            .any(|t| t["name"] == "find_tool_results_by_field")
                    }));
                    vec![json!({"namespace":"desktop","type":"function_call","name":"find_tool_results_by_field",
                        "call_id":"field","arguments":json!({"tool":"desktop.system_info","cursor":"returned:turn:0",
                            "source":"result","pointer":"/online","equals_json":"false"}).to_string()})]
                }
                3 => {
                    let receipts = execution_receipts(input)?;
                    let fields = input.iter().find(|item| {
                        item["call_id"] == "field" && item["type"] == "function_call_output"
                    }).unwrap();
                    let fields: Value = serde_json::from_str(fields["output"].as_str().unwrap())?;
                    let matches = fields["entries"].as_array().unwrap();
                    assert_eq!(matches.len(), 1);
                    assert_eq!(matches[0]["field_match"]["value"], false);
                    assert_eq!(matches[0]["result_ref"], receipts[0]["result_ref"]);
                    vec![json!({"namespace":"desktop","type":"function_call","name":"search_tool_result",
                        "call_id":"locate","arguments":json!({"call_id":matches[0]["result_ref"],"query":EVIDENCE,"offset":"0"}).to_string()})]
                }
                4 => {
                    let output = input.iter().find(|v| {
                        v["call_id"] == "locate" && v["type"] == "function_call_output"
                    }).unwrap();
                    let page: Value = serde_json::from_str(output["output"].as_str().unwrap())?;
                    let hit = &page["matches"][0];
                    assert!(hit["offset"].as_u64().unwrap() > 40_000);
                    assert!(hit["excerpt"].as_str().unwrap().contains(EVIDENCE));
                    let offset = hit["excerpt_offset"].as_u64().unwrap().to_string();
                    vec![json!({"namespace":"desktop","type":"function_call","name":"read_tool_result",
                        "call_id":"read","arguments":json!({"call_id":page["call_id"],"offset":offset}).to_string()})]
                }
                5 => {
                    assert!(input.iter().any(|v| v["call_id"] == "read" && v["output"].as_str()
                        .is_some_and(|s| s.contains(EVIDENCE))));
                    return Ok(Round { text: "已沿用查詢結果。".into(), items: vec![] });
                }
                _ => panic!("過期或重複的接續請求呼叫了模型"),
            };
            Ok(Round { text: String::new(), items })
        }
    }

    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(4)))?;
    let mut session = Session::new(
        store,
        Api::new()?,
        Wire::new(host)?,
        Box::new(Speech(Default::default())),
    );
    session.provider = Some(("測試".into(), Box::new(Continue::default())));
    let service = std::thread::spawn(move || session.serve());
    write_frame(&mut peer, b'H', "")?;
    assert_eq!(wait_frame(&mut peer, |frame| frame.0 == b'u')?.1, "請查系統資訊");
    assert_eq!(wait_frame(&mut peer, |frame| frame.0 == REPLY_RESUME)?.1, selection);
    #[cfg(target_os = "linux")]
    let accepted = {
        use crate::wire::DESKTOP_PLAN_CONTROL as CONTROL;
        let clock = retention_clock().as_millis();
        write_frame(&mut peer, CONTROL, &format!("7\t{clock}\tresume-reply\t{selection}"))?;
        assert_eq!(wait_frame(&mut peer, |f| f.0 == CONTROL)?.1, "7\tx");
        let end = retention_clock().as_millis()+2400;
        let (_, run) = selection.split_once('\t').unwrap();
        write_frame(&mut peer, CONTROL, &format!("8\t{end}\tresume-reply\tother-thread\t{run}"))?;
        assert_eq!(wait_frame(&mut peer, |f| f.0 == CONTROL)?.1, "8\tc");
        let end = retention_clock().as_millis()+2400;
        write_frame(&mut peer, CONTROL, &format!("9\t{end}\tresume-reply\t{selection}"))?;
        let reply = wait_frame(&mut peer, |f| f.0 == CONTROL)?.1;
        let prefix = format!("9\ts\t{selection}\t");
        let attempt = reply.strip_prefix(&prefix).context("沒有收到接續確認")?;
        assert_ne!(attempt, run);
        assert!(uuid::Uuid::parse_str(attempt).is_ok());
        let pending: Value = serde_json::from_slice(&fs::read(dir.path().join("pending-reply.json"))?)?;
        assert_eq!(pending["run"], attempt);
        attempt.to_owned()
    };
    #[cfg(not(target_os = "linux"))]
    write_frame(&mut peer, REPLY_RESUME, &selection)?;
    let control = wait_frame(&mut peer, |frame| frame.0 == crate::wire::ANSWER_CONTROL)?.1;
    assert_eq!(wait_frame(&mut peer, |frame| frame.0 == b'D')?.1, "等待接續");
    write_frame(&mut peer, crate::wire::ANSWER_CONTROL, &control)?;
    let retry = wait_frame(&mut peer, |frame| frame.0 == REPLY_RESUME)?.1;
    assert!(!retry.is_empty() && retry != selection);
    let preview = wait_frame(&mut peer, |frame| frame.0 == REPLY_PREVIEW)?.1;
    let (_, resumed_run) = retry.split_once('\t').unwrap();
    #[cfg(target_os = "linux")]
    assert_eq!(resumed_run, accepted);
    assert_eq!(preview, format!("{resumed_run}\t0\t等待接續"));
    wait_frame(&mut peer, |frame| frame.0 == b'S' && frame.1 == "reply_stopped")?;
    wait_frame(&mut peer, |frame| frame.0 == b'P' && frame.1 == "0")?;

    #[cfg(target_os = "linux")]
    {
        use crate::wire::DESKTOP_PLAN_CONTROL as CONTROL;
        let end = retention_clock().as_millis()+2400;
        write_frame(&mut peer, CONTROL, &format!("10\t{end}\tresume-reply\t{selection}"))?;
        assert_eq!(wait_frame(&mut peer, |f| f.0 == CONTROL)?.1, "10\tt");
    }

    for stale in [&selection, &format!("另一個對話\t{}", retry.split_once('\t').unwrap().1)] {
        write_frame(&mut peer, REPLY_RESUME, stale)?;
        assert_eq!(wait_frame(&mut peer, |frame| frame.0 == REPLY_RESUME)?.1, retry);
        wait_frame(&mut peer, |frame| frame.0 == b'P' && frame.1 == "0")?;
    }
    write_frame(&mut peer, REPLY_RESUME, &retry)?;
    let mut messages = Vec::new();
    let mut restored = false;
    loop {
        let Frame(kind, content) = crate::wire::read_frame(&mut peer)?;
        match kind {
            b'P' if content == "0" => break,
            b'C' => restored = true,
            b'u' | b'a' => {
                assert!(restored);
                messages.push(content);
            }
            b'K' => panic!("接續回覆不應清除尚未送出的草稿"),
            REPLY_RESUME => assert!(content.is_empty()),
            REPLY_PREVIEW => panic!("完成的回覆不應顯示上一次的片段"),
            _ => (),
        }
    }
    assert_eq!(messages, ["請查系統資訊", "已沿用查詢結果。"]);
    write_frame(&mut peer, REPLY_RESUME, &retry)?;
    assert!(wait_frame(&mut peer, |frame| frame.0 == REPLY_RESUME)?.1.is_empty());
    wait_frame(&mut peer, |frame| frame.0 == b'P' && frame.1 == "0")?;
    drop(peer);
    service.join().unwrap()?;
    let store = Store::open(dir.path())?;
    assert_eq!(store.desktop.active()?.messages.len(), 2);
    assert!(store.desktop.active()?.unanswered_runs().is_empty());
    assert!(store.desktop.active()?.incomplete_reply().is_none());
    assert_eq!(store.desktop.observations.len(), 1);
    assert_eq!(store.desktop.observations[0].name, "system_info");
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
    let thread = store.desktop.active()?;
    assert_eq!(thread.messages.len(), 1);
    assert_eq!(thread.messages[0].content, "建立兩個資料夾");
    assert_eq!(thread.resumable_run(), Some(records[0].run.as_str()));
    let selection = format!("{}\t{}", thread.id, thread.resumable_run().unwrap());

    struct ResumeStopped(u8);
    impl Model for ResumeStopped {
        fn round(
            &mut self,
            input: &[Value],
            _: &[Value],
            _: &str,
            _: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            self.0 += 1;
            if self.0 == 1 {
                let receipts = execution_receipts(input)?;
                assert_eq!(receipts.len(), 4);
                for (receipt, (id, state)) in receipts.iter().zip([
                    (":first", "outcome_unknown"), (":second", "not_dispatched"),
                    (":language", "not_dispatched"), (":checked", "returned"),
                ]) {
                    assert!(receipt["result_ref"].as_str().unwrap().ends_with(id));
                    assert_eq!(receipt["state"], state);
                }
                return Ok(Round {
                    text: String::new(),
                    items: vec![json!({"namespace":"system","type":"function_call","name":"mkdir",
                        "call_id":"verify-first","arguments":r#"{"path":"/first"}"#})],
                });
            }
            assert!(input.iter().any(|v| v["call_id"] == "verify-first" &&
                v["output"].as_str().is_some_and(|output| output.contains("state_verified"))));
            let review = input.iter().filter_map(|v| v["content"].as_str())
                .find(|text| text.contains("Completion check:"));
            match self.0 {
                2 => {
                    assert!(review.is_none());
                    Ok(Round {text:"兩個資料夾已建立。".into(),items:vec![]})
                }
                3 => {
                    let review = review.unwrap();
                    assert!(review.contains("Completion check: 2") && review.contains(":second"));
                    assert!(review.contains("not_dispatched") && !review.contains("/second"));
                    Ok(Round {text:String::new(),items:vec![json!({
                        "namespace":"system", "type":"function_call", "name":"mkdir",
                        "call_id":"resume-second", "arguments":r#"{"path":"/second"}"#,
                    })]})
                }
                4 => {
                    assert!(review.unwrap().contains("Completion check: 1"));
                    Ok(Round {text:"已查驗第一個資料夾，並建立第二個資料夾。".into(),items:vec![]})
                }
                _ => panic!("多出未預期的模型回合"),
            }
        }
    }
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    session.provider = Some(("測試".into(), Box::new(ResumeStopped(0))));
    session.kernel = kernel_tools("mkdir\tpath\tCreate one directory\nstat\tpath\tRead metadata")?;
    let service = std::thread::spawn(move || session.serve());
    write_frame(&mut peer, crate::wire::REPLY_RESUME, &selection)?;
    let request = wait_frame(&mut peer, |frame| frame.0 == b'R')?.1;
    let (request_id, arguments) = request.split_once('\t').unwrap();
    assert_eq!(arguments, "stat\t/first\t");
    write_frame(&mut peer, b'r', &format!("{request_id}\tok\tdirectory /first bytes=0"))?;
    let next = wait_frame(&mut peer, |frame| frame.0 == b'R')?.1;
    let (request_id, arguments) = next.split_once('\t').unwrap();
    assert_eq!(arguments, "mkdir\t/second\t");
    write_frame(&mut peer, b'r', &format!("{request_id}\tok\t"))?;
    let answer = wait_frame(&mut peer, |frame| frame.0 == b'R' || frame.0 == b'a')?;
    assert_eq!(answer.0, b'a');
    assert_eq!(answer.1, "已查驗第一個資料夾，並建立第二個資料夾。\n\n> Tool execution · Not dispatched 1");
    drop(peer);
    service.join().unwrap()?;
    let store = Store::open(dir.path())?;
    assert_eq!(store.desktop.active()?.messages.len(), 2);
    assert!(store.desktop.active()?.resumable_run().is_none());
    assert_eq!(store.desktop.language, "en");
    assert!(matches!(
        store.desktop.observations[4].guest_outcome,
        Some(GuestOutcome::Verified)
    ));
    assert_eq!(store.desktop.observations[5].call, "resume-second");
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
fn conversation_switch_separates_draft_navigation_from_clearing() -> Result<()> {
    let directory = tempfile::tempdir()?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let store = Store::open(directory.path())?;
    let first = store.desktop.current.clone();
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    session.native_provider = true;

    session.handle(&Frame(b'N', String::new()))?;
    let second = wait_frame(&mut peer, |f| f.0 == b'C')?.1;
    assert_ne!(second, first);
    assert_eq!(wait_frame(&mut peer, |f| f.0 == b'K')?.1, "navigation");

    session.handle(&Frame(b'O', first.clone()))?;
    assert_eq!(wait_frame(&mut peer, |f| f.0 == b'C')?.1, first);
    assert_eq!(wait_frame(&mut peer, |f| f.0 == b'K')?.1, "navigation");

    session.handle(&Frame(b'z', first.clone()))?;
    let event = wait_frame(&mut peer, |f| f.0 == b'C' || f.0 == CONVERSATION_EDIT)?;
    assert_eq!(event.0, CONVERSATION_EDIT);
    assert_eq!(event.1, format!("draft-deleted\t{first}"));
    assert_eq!(wait_frame(&mut peer, |f| f.0 == b'C')?.1, second);
    assert_eq!(wait_frame(&mut peer, |f| f.0 == b'K')?.1, "navigation");
    assert!(session.store.desktop.active()?.messages.is_empty());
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
    session.start_plan_worker(id, generation, move |stop, _, _| {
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
    session.start_plan_worker(id.clone(), generation, move |_, report, _| {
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
    let mut banner = false;
    loop {
        let Frame(kind, value) = crate::wire::read_frame(&mut peer)?;
        if kind == NOTIFICATIONS && value.starts_with("banner\n1\t0\tdone\t") {
            assert!(value.ends_with("\t背景排程測試"));
            banner = true;
        }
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
    assert!(banner, "完成背景計畫後須發布桌面橫幅");
    Ok(())
}

#[test]
fn notification_mode_is_saved_and_quiet_history_can_be_opened() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(
        Store::open(dir.path())?,
        Api::new()?,
        Wire::new(host)?,
        Box::new(Speech(Default::default())),
    );
    session.handle(&Frame(NOTIFICATIONS, "focus\tmanual".into()))?;
    let mode = wait_frame(&mut peer, |frame| frame.0 == NOTIFICATIONS && frame.1.starts_with("focus\t"))?;
    assert_eq!(mode.1, "focus\t1");
    session.store.update(|desktop| {
        let mut plan = crate::plans::Plan::new("勿擾時已完成", "", "zh-TW", true)?;
        plan.state = crate::plans::State::Done;
        assert!(desktop.notifications.record_plan(Some(crate::plans::State::Running), &plan));
        Ok(())
    })?;
    session.notification_added()?;
    session.handle(&Frame(NOTIFICATIONS, "list".into()))?;
    loop {
        let Frame(kind, text) = crate::wire::read_frame(&mut peer)?;
        if kind != NOTIFICATIONS { continue; }
        assert!(!text.starts_with("banner\n"));
        if text.starts_with("list\n") {
            assert!(text.contains("\n1\t0\tdone\t") && text.ends_with("\t勿擾時已完成"));
            break;
        }
    }
    drop(session);
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(
        Store::open(dir.path())?,
        Api::new()?,
        Wire::new(host)?,
        Box::new(Speech(Default::default())),
    );
    session.notifications_view()?;
    let mode = wait_frame(&mut peer, |frame| frame.0 == NOTIFICATIONS && frame.1.starts_with("focus\t"))?;
    assert_eq!(mode.1, "focus\t1");
    Ok(())
}

#[test]
fn notification_schedule_is_acknowledged_and_reloaded() -> Result<()> {
    let directory = tempfile::tempdir()?;
    let open = || -> Result<(Session, UnixStream)> {
        let (host, peer) = UnixStream::pair()?;
        peer.set_read_timeout(Some(Duration::from_secs(2)))?;
        let session = Session::new(
            Store::open(directory.path())?,
            Api::new()?,
            Wire::new(host)?,
            Box::new(Speech(Default::default())),
        );
        Ok((session, peer))
    };
    let frame = |peer: &mut UnixStream, expected: &str| -> Result<()> {
        let received = wait_frame(peer, |item| item.0 == NOTIFICATIONS && item.1 == expected)?;
        assert_eq!(received.1, expected);
        Ok(())
    };
    let (mut session, mut peer) = open()?;
    session.handle(&Frame(NOTIFICATIONS, "schedule\t8\t1320\t420\t31".into()))?;
    frame(&mut peer, "schedule\t1320\t420\t31\t0")?;
    frame(&mut peer, "schedule-result\t8\t1")?;
    session.handle(&Frame(NOTIFICATIONS, "schedule\t9\t420\t420\t31".into()))?;
    frame(&mut peer, "schedule-result\t9\t0")?;
    drop(session);

    let (mut session, mut peer) = open()?;
    session.notifications_view()?;
    frame(&mut peer, "schedule\t1320\t420\t31\t0")?;
    session.handle(&Frame(NOTIFICATIONS, "focus\toff\t20261211".into()))?;
    frame(&mut peer, "schedule\t1320\t420\t31\t20261211")?;
    session.handle(&Frame(NOTIFICATIONS, "schedule\t10\t0\t0\t0".into()))?;
    frame(&mut peer, "schedule\t0\t0\t0\t0")?;
    frame(&mut peer, "schedule-result\t10\t1")?;
    Ok(())
}

#[test]
fn reply_notices_survive_restart_and_open_the_matching_answer() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let source = store.desktop.current.clone();
    let question = |text: &str| Message { role: "user".into(), content: text.into() };
    let first = store.begin_reply(source.clone(), question("第一則提問"))?;
    let first_run = first.run.clone();
    store.finish_reply(first, "第一則回覆".into())?;
    let second = store.begin_reply(source.clone(), question("第二則提問"))?;
    let failed = AttemptEnd::now(AttemptState::Failed, Duration::ZERO, Some("provider_timeout"));
    store.recover_reply_with_end(Some((&second.run, failed)))?;
    let third = store.begin_reply(source.clone(), question("第三則提問"))?;
    drop(store);
    let mut store = Store::open(dir.path())?;
    store.recover_reply()?;
    store.recover_reply()?;
    store.update(|desktop| { desktop.new_thread(); Ok(()) })?;

    let saved: Value = serde_json::from_slice(&fs::read(dir.path().join("desktop.json"))?)?;
    let notices = saved["Notifications"]["reply_items"].as_array().unwrap();
    assert_eq!(notices.iter().map(|notice| notice["kind"].as_str().unwrap()).collect::<Vec<_>>(),
               ["reply_completed", "reply_failed", "reply_recovered"]);
    assert_eq!(notices[0]["run_id"], first_run);
    assert_eq!(notices[1]["run_id"], second.run);
    assert_eq!(notices[2]["run_id"], third.run);
    assert!(notices.iter().all(|notice| notice["thread_id"] == source && notice.get("plan_id").is_none()));
    assert_eq!(saved["Notifications"]["items"], serde_json::json!([]));

    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    session.native_provider = true;
    session.notification_command("list")?;
    assert_eq!(wait_frame(&mut peer, |f| f.0 == NOTIFICATIONS && f.1.starts_with("badge\t"))?.1, "badge\t0");
    assert_eq!(wait_frame(&mut peer, |f| f.0 == NOTIFICATIONS && f.1.starts_with("list"))?.1, "list");
    session.notification_command("reply-notices-v1")?;
    let list = wait_frame(&mut peer, |f| f.0 == NOTIFICATIONS && f.1.starts_with("list\n"))?.1;
    assert!(list.contains("\n3\t0\treply_recovered\t") && list.ends_with(&format!("\t{source}")));
    session.notification_command("open\t1")?;
    assert_eq!(wait_frame(&mut peer, |f| f.0 == b'a')?.1, "第一則回覆");
    wait_frame(&mut peer, |f| f.0 == NOTIFICATIONS && f.1 == "reveal-reply")?;
    assert_eq!(session.store.desktop.current, source);
    assert!(session.conversation_bounds.unwrap().newer);
    assert_eq!(session.conversation_messages, [1, 2]);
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
            duration_ms: None,
            recorded_at_ms: None,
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
fn conversation_options_preserve_the_active_chat_and_reorder_pinned_threads() -> Result<()> {
    use crate::wire::read_frame;
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let old = store.desktop.current.clone();
    store.update(|d| {
        d.threads[0].messages.push(Message {
            role: "user".into(),
            content: "保留對話原文".into(),
        });
        for _ in 0..12 {
            d.new_thread();
        }
        Ok(())
    })?;
    let active = store.desktop.current.clone();
    let (socket, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(socket)?, Box::new(Speech(Default::default())));
    session.thread_rows = 5;
    session.thread_page = 2;
    fn page(peer: &mut UnixStream, rows: usize) -> Result<Vec<String>> {
        assert_eq!(read_frame(peer)?.0, b'T');
        assert_eq!(read_frame(peer)?.0, b'<');
        (0..rows).map(|_| {
            let Frame(kind,row) = read_frame(peer)?;
            assert_eq!(kind,b'I');
            Ok(row)
        }).collect()
    }
    session.handle(&Frame(CONVERSATION_EDIT, format!("1\t{old}\trename\t  驗收紀錄  ")))?;
    let rows = page(&mut peer, 3)?;
    assert_eq!(rows.last().unwrap(), &format!("{old}\t驗收紀錄"));
    assert_eq!(read_frame(&mut peer)?.1, "done\t1\tok");
    session.handle(&Frame(CONVERSATION_EDIT, format!("2\t{old}\tpin\t1")))?;
    assert_eq!(page(&mut peer, 5)?[0], format!("{old}\t驗收紀錄"));
    assert_eq!(read_frame(&mut peer)?.1, format!("pins\t{old}"));
    assert_eq!(read_frame(&mut peer)?.1, "done\t2\tok");
    session.handle(&Frame(CONVERSATION_EDIT, format!("3\t{old}\trename\t無效\n標題")))?;
    assert_eq!(read_frame(&mut peer)?.1, "done\t3\tinvalid");
    session.handle(&Frame(CONVERSATION_EDIT, "4\tnot_found\tpin\t1".into()))?;
    assert_eq!(read_frame(&mut peer)?.1, "done\t4\tmissing");
    assert_eq!(session.store.desktop.current, active);
    drop(session);
    let store = Store::open(dir.path())?;
    let thread = store.desktop.sidebar_threads().next().unwrap();
    assert_eq!(thread.id, old);
    assert!(thread.pinned);
    assert_eq!(thread.title, "驗收紀錄");
    assert_eq!(thread.messages[0].content, "保留對話原文");
    let (socket, _peer) = UnixStream::pair()?;
    let mut session = Session::new(store, Api::new()?, Wire::new(socket)?, Box::new(Speech(Default::default())));
    session.handle(&Frame(CONVERSATION_EDIT, format!("5\t{old}\tpin\t0")))?;
    drop(session);
    let store = Store::open(dir.path())?;
    assert_eq!(store.desktop.sidebar_threads().next().unwrap().id, active);
    assert_eq!(store.desktop.sidebar_threads().last().unwrap().id, old);
    assert!(!store.desktop.sidebar_threads().last().unwrap().pinned);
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

#[test]
fn conversation_appearance_persists_and_replay_respects_temporary_retention() -> Result<()> {
    let dir = tempfile::tempdir()?;
    fs::write(dir.path().join("desktop.json"), r#"{"Language":"zh-TW"}"#)?;
    let (socket, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let log = SpeechLog::default();
    let mut session = Session::new(
        Store::open(dir.path())?,
        Api::new()?,
        Wire::new(socket)?,
        Box::new(Speech(log.clone())),
    );
    assert_eq!(session.store.desktop.conversation_appearance, ConversationAppearance::LightRibbon);
    let newer: crate::store::Desktop = serde_json::from_str(
        r#"{"ConversationAppearance":"future-style","Language":"zh-TW"}"#,
    )?;
    assert_eq!(newer.conversation_appearance, ConversationAppearance::LightRibbon);
    assert_eq!(newer.language, "zh-TW");
    for (choice, expected) in [
        ("large-text", "large-text"),
        ("classic-orb", "classic-orb"),
        ("light-ribbon", "light-ribbon"),
        ("unknown", "light-ribbon"),
        ("large-text", "large-text"),
    ] {
        session.handle(&Frame(HOME_APPEARANCE, choice.into()))?;
        let Frame(kind, value) = crate::wire::read_frame(&mut peer)?;
        assert_eq!((kind, value.as_str()), (HOME_APPEARANCE, expected));
    }
    session.handle(&Frame(HOME_PLAYBACK, "replay".into()))?;
    assert!(log.lock().unwrap().is_empty());

    let chat = TemporaryChat::new(TEMP_LIFETIME)?;
    chat.messages.lock().unwrap().push(Message {
        role: "assistant".into(),
        content: "這是暫存回答".into(),
    });
    session.temporary = Some(chat);
    session.handle(&Frame(HOME_PLAYBACK, "replay".into()))?;
    session.handle(&Frame(b';', String::new()))?;
    session.handle(&Frame(HOME_PLAYBACK, "replay".into()))?;
    assert_eq!(log.lock().unwrap().as_slice(), &[("zh-TW".into(), "這是暫存回答".into())]);
    assert!(!fs::read_to_string(dir.path().join("desktop.json"))?.contains("這是暫存回答"));
    drop(session);
    assert_eq!(Store::open(dir.path())?.desktop.conversation_appearance, ConversationAppearance::LargeText);
    Ok(())
}

#[test]
fn manual_context_compaction_preserves_sources_and_applies_to_later_replies() -> Result<()> {
    #[derive(Default)]
    struct Probe {
        batches: Vec<Vec<Value>>,
        reject: bool,
        cancel_next: bool,
        stop: Option<Arc<AtomicBool>>,
    }
    struct CompactModel(Arc<std::sync::Mutex<Probe>>);
    impl Model for CompactModel {
        fn dialogue_byte_budget(&self) -> Option<usize> { Some(12 * 1024) }
        fn set_cancel(&mut self, stop: Arc<AtomicBool>) { self.0.lock().unwrap().stop = Some(stop); }
        fn clear_cancel(&mut self) { self.0.lock().unwrap().stop = None; }
        fn round(
            &mut self, history: &[Value], tools: &[Value], _: &str,
            _: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            let request = serde_json::to_string(history)?;
            assert!(request.len() <= 12 * 1024);
            let mut log = self.0.lock().unwrap();
            if request.contains("Create a compact reference") {
                assert!(tools.is_empty());
                assert!(!request.contains("private observation"), "{request}");
                if !log.reject && !log.cancel_next { assert!(!request.contains("最近提問"), "{request}"); }
                log.batches.push(history.to_vec());
                if log.cancel_next { log.stop.as_ref().unwrap().store(true, Ordering::Release); }
                let items = if log.reject {
                    vec![serde_json::json!({"type":"function_call","name":"unexpected"})]
                } else {
                    Vec::new()
                };
                return Ok(Round { text: "較早的目標是驗證模型上下文。".into(), items });
            }
            assert!(request.contains("較早的目標是驗證模型上下文。"));
            assert!(request.contains("最近提問三") && request.contains("最近提問四"));
            assert!(!request.contains("當時的原始句子"));
            assert!(request.contains("接下來要做什麼"));
            Ok(Round { text: "繼續驗證。".into(), items: vec![] })
        }
    }

    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    store.update(|desktop| {
        let thread = desktop.threads.first_mut().unwrap();
        for (i, query) in ["歷史開頭", "接著追蹤", "最近提問三", "最近提問四"].into_iter().enumerate() {
            thread.messages.push(Message { role: "user".into(), content: query.into() });
            if i == 0 {
                thread.messages.push(Message {
                    role: "tool".into(), content: "private observation".into()
                });
            }
            thread.messages.push(Message {
                role: "assistant".into(),
                content: if i == 0 {
                    format!("當時的原始句子{}{}", "原文".repeat(2800), "原始結尾")
                } else { format!("完成第 {} 輪", i + 1) },
            });
        }
        Ok(())
    })?;
    let thread = store.desktop.active()?.clone();
    let id = &thread.id;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    let probe = Arc::new(std::sync::Mutex::new(Probe::default()));
    session.provider = Some(("fixture".into(), Box::new(CompactModel(probe.clone()))));
    session.handle(&Frame(CONVERSATION_EDIT, format!("31\t{id}\tcompact\t")))?;
    wait_frame(&mut peer, |frame| frame.0 == CONVERSATION_EDIT && frame.1 == "done\t31\tok")?;
    wait_frame(&mut peer, |frame| frame.0 == b'S' && frame.1 == "context_compacted")?;
    let compacted = session.store.desktop.active()?;
    assert!(compacted.messages == thread.messages);
    let checkpoint = compacted.checkpoint().unwrap().clone();
    assert_eq!(checkpoint.through, 5);
    let mut earlier_branch = session.store.desktop.clone();
    earlier_branch.branch_thread(id, 3, "較早的分支".into(), true)?;
    assert!(earlier_branch.active()?.checkpoint().is_none());
    let mut compacted_branch = session.store.desktop.clone();
    compacted_branch.branch_thread(id, checkpoint.through, "保留摘要的分支".into(), true)?;
    assert_eq!(compacted_branch.active()?.checkpoint().unwrap().through, 4);
    assert_eq!(compacted_branch.active()?.checkpoint().unwrap().summary, checkpoint.summary);
    {
        let probe = probe.lock().unwrap();
        let joined = serde_json::to_string(&probe.batches)?;
        assert!(probe.batches.len() >= 2);
        assert!(joined.contains("當時的原始句子") && joined.contains("原始結尾"));
        assert!(joined.contains("Previous summary for reference:"));
    }
    let persisted = conversation_export::snapshot(dir.path())?;
    assert_eq!(persisted.threads[0].checkpoint(), Some(&checkpoint));

    std::thread::scope(|scope| -> Result<()> {
        let read = scope.spawn(|| wait_frame(&mut peer, |frame| frame.0 == b'K'));
        session.query("接下來要做什麼")?;
        read.join().expect("讀取完整回覆的執行緒")?;
        Ok(())
    })?;
    assert_eq!(session.store.desktop.active()?.messages.len(), thread.messages.len() + 2);
    probe.lock().unwrap().reject = true;
    session.handle(&Frame(CONVERSATION_EDIT, format!("32\t{id}\tcompact\t")))?;
    wait_frame(&mut peer, |frame| frame.0 == b'S' && frame.1 == "context_compact_failed")?;
    assert_eq!(session.store.desktop.active()?.checkpoint(), Some(&checkpoint));
    {
        let mut probe = probe.lock().unwrap();
        probe.reject = false;
        probe.cancel_next = true;
    }
    session.handle(&Frame(CONVERSATION_EDIT, format!("33\t{id}\tcompact\t")))?;
    wait_frame(&mut peer, |frame| frame.0 == b'S' && frame.1 == "reply_stopped")?;
    assert_eq!(session.store.desktop.active()?.checkpoint(), Some(&checkpoint));

    session.handle(&Frame(
        crate::wire::DESKTOP_PLAN_CONTROL,
        format!("34\t{}\treset-thread-context\t{id}", retention_clock().as_millis() + 1500),
    ))?;
    wait_frame(&mut peer, |frame| frame.0 == crate::wire::DESKTOP_PLAN_CONTROL && frame.1 == "34\ts")?;
    let reset = conversation_export::snapshot(dir.path())?;
    assert!(reset.threads[0].checkpoint().is_none());
    assert!(reset.threads[0].messages.starts_with(&thread.messages));
    Ok(())
}

#[test]
fn mcp_desktop_and_kernel_share_authenticated_session() -> Result<()> {
    use crate::wire::DESKTOP_PLAN_CONTROL as CONTROL;
    let directory = tempfile::tempdir()?;
    let mut store = Store::open(directory.path())?;
    store.seed(std::path::Path::new("."))?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    session.kernel = kernel_tools("uname\t\t核心版本")?;
    let request = |session: &mut Session, ns: &str, name: &str| {
        let deadline = retention_clock().as_millis() + 2000;
        let body = serde_json::json!({"namespace":ns,"name":name,"arguments":{}});
        session.handle(&Frame(CONTROL,format!("1\t{deadline}\tmcp\t{body}")))
    };
    let receive = |peer: &mut UnixStream| -> Result<serde_json::Value> {
        let frame = wait_frame(peer, |f| f.0 == CONTROL)?;
        let payload = frame.1.strip_prefix("1\tm\t")
            .with_context(|| format!("MCP 回應格式不符，收到 {:?}", frame.1))?;
        Ok(serde_json::from_str(payload)?)
    };
    request(&mut session,"desktop","list_apps")?;
    // 同一個實際連線依回傳的 offset 逐次續讀，不能用測試直接存取原文取代。
    let complete = |session: &mut Session, peer: &mut UnixStream| -> Result<serde_json::Value> {
        let first = receive(peer)?;
        if first.get("read_with").is_none() { return Ok(first); }
        assert_eq!(first["read_with"], "desktop.read_tool_result");
        let reference = first["call_id"].as_str().context("缺少桌面續讀參照")?;
        assert!(reference.starts_with("history:"));
        let total = first["total_bytes"].as_u64().context("缺少工具原文長度")? as usize;
        let mut offset = first["offset"].clone();
        let mut text = String::new();
        loop {
            assert_eq!(offset, text.len().to_string());
            let deadline = retention_clock().as_millis()+2000;
            let body = serde_json::json!({"namespace":"desktop","name":"read_tool_result",
                "arguments":{"call_id":reference,"offset":offset}});
            session.handle(&Frame(CONTROL,format!("1\t{deadline}\tmcp\t{body}")))?;
            let part = receive(peer)?;
            assert_eq!(part["call_id"], reference, "{part}");
            let chunk = part["chunk"].as_str().context("缺少結果分頁")?;
            assert!(!chunk.is_empty() && chunk.len() <= 2048);
            text.push_str(chunk);
            assert!(text.len() <= total);
            offset = part["next_offset"].clone();
            if offset.is_null() { break; }
        }
        assert_eq!(text.len(), total);
        Ok(serde_json::from_str(&text)?)
    };
    let apps = complete(&mut session, &mut peer)?;
    // 各組試算保留舊套件的工具別名，新桌面只安裝整合入口。
    let listed = apps.as_array().context("桌面清單格式錯誤")?;
    assert_eq!(listed.len(), session.store.desktop.apps.len());
    assert!(listed.iter().any(|a| a["id"] == "office.shopping" && a["installed"] == true));
    assert!(listed.iter().any(|a| a["id"] == "office.packing" && a["installed"] == true));
    assert!(listed.iter().any(|a| a["id"] == "office.occasions" && a["installed"] == true));
    // 固定測試 8 KiB 通道門檻和 12 KiB 模型預覽門檻，不依賴當前套件數量。
    let previous = session.device.clone();
    for size in [10, 2750, 5100] {
        session.device = serde_json::json!({"model":"機".repeat(size),"kernel":"Linux"});
        request(&mut session,"desktop","system_info")?;
        let result=complete(&mut session,&mut peer)?;
        assert_eq!(result, session.device);
    }
    session.device = previous;
    for &id in crate::agent::local_tools::APPS {
        let installed = listed.iter().any(|a| a["id"] == id && a["installed"] == true);
        assert_eq!(installed, crate::workspace::daily::parent(id).is_none(), "安裝狀態不符 {id}");
    }
    assert!(listed.iter().any(|a| a["id"] == crate::workspace::daily::ID && a["installed"] == true));
    assert!(listed.iter().any(|a| a["id"] == crate::data::version_compare::ID && a["installed"] == true));
    session.store.update(|desktop| {
        let mut plan = crate::plans::Plan::new("整理讀值", &desktop.current, "zh-TW", false)?;
        plan.state = crate::plans::State::Paused;
        plan.steps = vec!["讀取".into(), "核對".into(), "交付".into()];
        plan.steps[0].result = Some("未要求的成果".into());
        plan.steps[1].checkpoint = Some(crate::plans::Checkpoint::new("進度內文", "繼續核對")?);
        plan.steps[1].readings.push(crate::plans::Reading {
            command: "cli.system_load".into(), path: String::new(), arguments: Default::default(),
            output: r#"{"exit_code":1,"stderr":"失敗私有內文"}"#.into(),
        });
        desktop.plans.push(plan);
        Ok(())
    })?;
    let deadline = retention_clock().as_millis() + 2000;
    let body = serde_json::json!({"namespace":"desktop","name":"plan_status","arguments":{"plan_id":""}});
    session.handle(&Frame(CONTROL, format!("1\t{deadline}\tmcp\t{body}")))?;
    let status = receive(&mut peer)?;
    assert_eq!(status["steps"][0]["status"], "completed");
    assert_eq!(status["steps"][1]["status"], "paused");
    assert_eq!(status["steps"][2]["status"], "pending");
    assert!(status["steps"][1]["checkpoint_reference"].is_string());
    assert!(!status.to_string().contains("未要求的成果") && !status.to_string().contains("進度內文"));
    let deadline = retention_clock().as_millis() + 2000;
    let body = serde_json::json!({"namespace":"desktop","name":"search_plans",
        "arguments":{"query":"tool:system_load","state":"unresolved","after":""}});
    session.handle(&Frame(CONTROL, format!("1\t{deadline}\tmcp\t{body}")))?;
    let hits = receive(&mut peer)?;
    assert_eq!(hits["plans"][0]["matched_step"]["failure_reference"], status["steps"][1]["failures"]["reference"]);
    assert!(hits["plans"][0]["matched_step"]["failure_reference"].is_string());
    assert!(!hits.to_string().contains("失敗私有內文"));
    session.store.update(|desktop| {
        desktop.plans.last_mut().unwrap().steps[1].readings.push(crate::plans::Reading {
            command: "cli.system_load".into(), path: String::new(), arguments: Default::default(),
            output: r#"{"exit_code":2,"stderr":"再次失敗私有內文"}"#.into(),
        });
        Ok(())
    })?;
    let deadline = retention_clock().as_millis() + 2000;
    let body = serde_json::json!({"namespace":"desktop","name":"search_plans",
        "arguments":{"query":"tool:system_load","state":"repeated","after":""}});
    session.handle(&Frame(CONTROL, format!("1\t{deadline}\tmcp\t{body}")))?;
    let repeated = receive(&mut peer)?;
    let pair = &repeated["plans"][0]["matched_step"];
    assert_eq!(pair["failure_reference"], status["steps"][1]["failures"]["reference"]);
    assert!(pair["reading_reference"].is_string() && pair["reading_reference"] != pair["failure_reference"]);
    assert!(!repeated.to_string().contains("私有內文"));
    session.store.update(|desktop| {
        desktop.plans.last_mut().unwrap().steps[1].readings.pop();
        Ok(())
    })?;
    session.store.update(|desktop| {
        desktop.plans.last_mut().unwrap().steps[1].readings.push(crate::plans::Reading {
            command: "cli.system_load".into(), path: String::new(), arguments: Default::default(),
            output: r#"{"exit_code":0,"stdout":"成功私有內文"}"#.into(),
        });
        Ok(())
    })?;
    let deadline = retention_clock().as_millis() + 2000;
    let body = serde_json::json!({"namespace":"desktop","name":"search_plans",
        "arguments":{"query":"tool:system_load","state":"recovered","after":""}});
    session.handle(&Frame(CONTROL, format!("1\t{deadline}\tmcp\t{body}")))?;
    let recovered = receive(&mut peer)?;
    let pair = &recovered["plans"][0]["matched_step"];
    assert_eq!(pair["failure_reference"], status["steps"][1]["failures"]["reference"]);
    assert!(pair["reading_reference"].is_string());
    assert_ne!(pair["reading_reference"], pair["failure_reference"]);
    assert!(!recovered.to_string().contains("私有內文"));
    session.store.update(|desktop| {
        desktop.plans.last_mut().unwrap().steps[1].readings.push(crate::plans::Reading {
            command: "cli.system_load".into(), path: String::new(), arguments: Default::default(),
            output: r#"{"exit_code":3,"stderr":"新失敗私有內文"}"#.into(),
        });
        Ok(())
    })?;
    let deadline = retention_clock().as_millis() + 2000;
    let body = serde_json::json!({"namespace":"desktop","name":"search_plans",
        "arguments":{"query":"tool:system_load","state":"regressed","after":""}});
    session.handle(&Frame(CONTROL, format!("1\t{deadline}\tmcp\t{body}")))?;
    let regression = receive(&mut peer)?;
    let hit = &regression["plans"][0]["matched_step"];
    assert_eq!(hit["success_reference"], pair["reading_reference"]);
    assert_eq!(hit["failure_reference"], hit["reading_reference"]);
    assert!(hit["failure_reference"].is_string());
    assert!(!regression.to_string().contains("私有內文"));
    session.store.update(|desktop| {
        desktop.plans.last_mut().unwrap().steps[1].readings.pop();
        Ok(())
    })?;
    for query in ["核對", "未要求的成果", "進度內文"] {
        // 各次呼叫各有兩秒時限，不沿用 plan_status 的截止時間。
        let deadline = retention_clock().as_millis() + 2000;
        let body = serde_json::json!({"namespace":"desktop","name":"search_plans",
            "arguments":{"query":query,"state":"attention","after":""}});
        session.handle(&Frame(CONTROL, format!("1\t{deadline}\tmcp\t{body}")))?;
        let hits = receive(&mut peer)?;
        if query == "核對" {
            let step = &hits["plans"][0]["matched_step"];
            assert_eq!(step["step"], 2);
            assert_eq!(step["reference"], status["steps"][1]["reference"]);
            assert_eq!(step["title"], query);
        } else {
            assert_eq!(hits["plans"], serde_json::json!([]));
        }
    }
    request(&mut session,"cli","current_identity")?;
    assert!(receive(&mut peer)?["error"].is_string());
    std::thread::scope(|scope| -> Result<()> {
        let guest = scope.spawn(|| -> Result<()> {
            let call = wait_frame(&mut peer, |f| f.0 == b'R')?;
            assert_eq!(call.1, "1\tuname\t\t");
            crate::wire::write_frame(&mut peer,b'r',"1\tok\tAgenticOS")?;
            assert_eq!(receive(&mut peer)?["stdout"], "AgenticOS");
            Ok(())
        });
        request(&mut session,"system","uname")?;
        guest.join().unwrap()
    })?;
    assert_eq!(session.store.desktop.observations.last().unwrap().name, "uname");
    let deadline = retention_clock().as_millis() + 2000;
    let body = serde_json::json!({"namespace":"desktop","name":"list_tool_results",
        "arguments":{"tool":"system.uname","cursor":"summary"}});
    session.handle(&Frame(CONTROL,format!("1\t{deadline}\tmcp\t{body}")))?;
    let summary = receive(&mut peer)?;
    assert_eq!(summary["total"], 1, "{summary}");
    assert_eq!(summary["top_tools"][0]["namespace"], "system");
    assert!(!summary.to_string().contains("AgenticOS"));

    // 透過已驗證的桌面 MCP 連線確認相同呼叫重試成功時，舊失敗不再占用待處理清單。
    let thread = session.store.desktop.current.clone();
    let attempt = session.store.begin_reply(thread.clone(), crate::store::Message {
        role: "user".into(), content: "核對兩份資料".into(),
    })?;
    let receipt = |call:&str, id:u8, result:&str| crate::store::Observation {
        thread:thread.clone(), run:attempt.run.clone(), call:call.into(), name:"probe".into(),
        arguments:format!("cli {}",serde_json::json!({"id":id})), result:result.into(),
        duration_ms:None, recorded_at_ms:None, guest_outcome:None, not_dispatched:false,
    };
    session.store.append_observations([
        receipt("first",1,r#"{"error":"missing"}"#),
        receipt("second",2,r#"{"error":"missing"}"#),
        receipt("retry",1,"{}"),
    ])?;
    let recovered_ref = format!("history:{}:retry",attempt.run);
    let unresolved_ref = format!("history:{}:second",attempt.run);
    session.store.finish_reply(attempt,"核對結束".into())?;
    let deadline = retention_clock().as_millis() + 2000;
    let body = serde_json::json!({"namespace":"desktop","name":"list_tool_results",
        "arguments":{"tool":"cli.probe","cursor":"unresolved:latest:0"}});
    session.handle(&Frame(CONTROL,format!("1\t{deadline}\tmcp\t{body}")))?;
    let pending = receive(&mut peer)?;
    assert_eq!(pending["entries"].as_array().unwrap().len(),1);
    assert_eq!(pending["entries"][0]["result_ref"],unresolved_ref);
    let body = serde_json::json!({"namespace":"desktop","name":"list_tool_results",
        "arguments":{"tool":"cli.probe","cursor":"recovered:latest:0"}});
    session.handle(&Frame(CONTROL,format!("1\t{deadline}\tmcp\t{body}")))?;
    let recovered = receive(&mut peer)?;
    assert_eq!(recovered["entries"].as_array().unwrap().len(),1);
    assert_eq!(recovered["entries"][0]["result_ref"],recovered_ref);
    session.handle(&Frame(CONTROL,"2\t0\tmcp\t{}".into()))?;
    assert_eq!(wait_frame(&mut peer, |f| f.0 == CONTROL)?.1, "2\tx");
    Ok(())
}

#[test]
fn mcp_app_actions_share_gui_state_and_survive_restart() -> Result<()> {
    use crate::wire::DESKTOP_PLAN_CONTROL as CONTROL;
    use serde_json::json;
    let directory = tempfile::tempdir()?;
    let mut store = Store::open(directory.path())?;
    store.seed(std::path::Path::new("."))?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    session.kernel = kernel_tools("uname\t\t核心版本")?;
    let mut call = |s: &mut Session, name: &str, args: Value| -> Result<Value> {
        let deadline = retention_clock().as_millis() + 2000;
        let body = json!({"namespace":"desktop","name":name,"arguments":args});
        s.handle(&Frame(CONTROL,format!("1\t{deadline}\tmcp\t{body}")))?;
        let frame = wait_frame(&mut peer, |f| f.0 == CONTROL)?;
        Ok(serde_json::from_str(frame.1.strip_prefix("1\tm\t").context("未收到 MCP 回應")?)?)
    };
    let id = "studio.notebook";
    session.store.update(|d| d.install(id, false))?;
    assert_eq!(call(&mut session,"open_app",json!({"id":id}))?["error"],"not_installed");
    assert!(call(&mut session,"install_app",json!({"id":id}))?["installed"]==true);
    let info = call(&mut session,"describe_app",json!({"id":id}))?;
    assert_eq!(info["actions"][0]["requires_input"],true,"{info}");
    assert_eq!(info["fields"][0]["id"],"entries");
    assert_eq!(call(&mut session,"open_app",json!({"id":id,"extra":"x"}))?["error"],"invalid_tool_arguments");
    assert_eq!(call(&mut session,"open_app",json!({"id":id}))?["view_sent"],true);
    assert_eq!(session.app,id);
    session.handle(&Frame(b'W',"save\t桌面輸入".into()))?;
    let save = |revision:&str, input:&str| json!({"id":id,"revision":revision,"action":"save","input":input});
    assert!(call(&mut session,"invoke_app_action",save("9","舊指令"))?["error"].is_string());
    assert_eq!(call(&mut session,"invoke_app_action",save("1","代理輸入"))?["applied"],true);
    let read = json!({"id":id,"field":"entries","offset":"0"});
    assert_eq!(call(&mut session,"read_app_field",read.clone())?["value"],json!(["桌面輸入","代理輸入"]));
    session.handle(&Frame(b'W',"undo\t".into()))?;
    assert_eq!(call(&mut session,"read_app_field",read.clone())?["value"],json!(["桌面輸入"]));
    assert_eq!(call(&mut session,"invoke_app_action",save("1","保留"))?["applied"],true);
    call(&mut session,"uninstall_app",json!({"id":id}))?;
    assert!(call(&mut session,"read_app_field",read)?["error"].is_string());
    assert!(call(&mut session,"invoke_app_action",save("1","未安裝"))?["error"].is_string());
    drop(session);
    let store = Store::open(directory.path())?;
    assert_eq!(store.desktop.apps[id].values["entries"].list,["桌面輸入","保留"]);
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需有生圖模型的測試站"]
fn session_image_roundtrip() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let store = Store::open(dir.path())?;
    let (host, mut peer) = UnixStream::pair()?;
    let reader = std::thread::spawn(move || {
        let mut frames = 0;
        while let Ok(frame) = crate::wire::read_frame(&mut peer) {
            if frame.0 == CONVERSATION_EDIT && frame.1.starts_with("image-page\t") {
                let parts: Vec<_> = frame.1.split('\t').collect();
                if parts[4] == "0" {
                    assert!(PathBuf::from(parts[5]).is_file());
                }
                assert_eq!(parts.last().unwrap().len(), 12800);
                frames += 1;
            }
        }
        frames
    });
    let mut session = Session::new(
        store,
        Api::new()?,
        Wire::new(host)?,
        Box::new(Speech(Default::default())),
    );
    session.native_provider = true;
    for prompt in [
        "/image --seed 12345 a red ceramic teapot on a white table, natural light",
        "圖生圖：a blue ceramic teapot on a white table, watercolor",
    ] {
        session.query(prompt)?;
        let answer = &session
            .store
            .desktop
            .active()?
            .messages
            .last()
            .unwrap()
            .content;
        println!("{answer}");
        anyhow::ensure!(answer.contains("512 × 512"), "未取得圖片");
        let seed = answer.lines().next().and_then(|line| line.split_once("--seed "))
            .context("未收到生圖種子")?.1.parse::<u32>()?;
        if prompt.starts_with("/image ") { assert_eq!(seed, 12345); }
    }
    drop(session);
    let store = Store::open(dir.path())?;
    let history = &store.desktop.active()?.messages;
    assert_eq!(history.len(), 4);
    let paths: Vec<_> = [1, 3]
        .map(|i| PathBuf::from(history[i].content.lines().last().unwrap().trim_matches('`')))
        .into();
    assert_ne!(paths[0], paths[1]);
    assert!(image::open(&paths[0])?.to_rgb8() != image::open(&paths[1])?.to_rgb8());
    assert!(reader.join().unwrap() >= 24);
    // 重開對話，用選檔器的格式指定較早一張圖。副本放在測試暫存目錄。
    let source = dir.path().join(r#"我的 "照片".PnG"#);
    let original = fs::read(&paths[0])?;
    fs::write(&source, &original)?;
    let (host, mut peer) = UnixStream::pair()?;
    let receiver = std::thread::spawn(move || {
        let mut images = Vec::new();
        while let Ok(frame) = crate::wire::read_frame(&mut peer) {
            if frame.0 == CONVERSATION_EDIT && frame.1.starts_with("image-page\t") {
                let parts: Vec<_> = frame.1.split('\t').collect();
                if parts[4] == "0" {
                    images.push(PathBuf::from(parts[5]));
                }
            }
        }
        images
    });
    let mut reopened = Session::new(
        store,
        Api::new()?,
        Wire::new(host)?,
        Box::new(Speech(Default::default())),
    );
    reopened.native_provider = true;
    reopened.open_thread()?;
    let prompt = format!(
        r#"圖生圖： "{}" a green ceramic teapot on a white table, natural light"#,
        source.to_str().unwrap().replace('"', r#""""#)
    );
    reopened.query(&prompt)?;
    let messages = &reopened.store.desktop.active()?.messages;
    assert_eq!(messages.len(), 6);
    assert_eq!(messages[4].content, prompt);
    println!("{}", messages[5].content);
    let edited = PathBuf::from(
        messages[5]
            .content
            .lines()
            .last()
            .unwrap()
            .trim_matches('`'),
    );
    assert!(!paths.contains(&edited) && edited != source);
    assert!(fs::read(&source)? == original && fs::read(&paths[0])? == original);
    assert!(image::open(&edited)?.to_rgb8() != image::open(&source)?.to_rgb8());
    // 重開後再跨過兩次改圖，從第一張圖和它的種子分支。
    reopened.query("/edit-image @3 --seed @3 a purple ceramic teapot, watercolor")?;
    let messages = &reopened.store.desktop.active()?.messages;
    assert_eq!(messages.len(), 8);
    let reply = &messages[7].content;
    assert!(reply.lines().next().unwrap().ends_with(" · --seed 12345"), "{reply}");
    let branch = PathBuf::from(reply.lines().last().unwrap().trim_matches('`'));
    assert!(!paths.contains(&branch) && branch != edited && branch.is_file());
    assert!(fs::read(&paths[0])? == original);
    drop(reopened);
    let frames = receiver.join().unwrap();
    assert!(
        frames.starts_with(&paths)
            && frames.ends_with(&[paths[0].clone(), paths[1].clone(), edited, branch])
    );
    Ok(())
}

#[test]
fn web_conversation_edit_persists_and_selects_remaining_thread() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let first = store.desktop.current.clone();
    store.update(|d| { d.new_thread(); Ok(()) })?;
    let id = store.desktop.current.clone();
    let (host, _peer) = UnixStream::pair()?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    let deadline = retention_clock().as_millis() + 2400;
    session.desktop_control(&format!("1\t{deadline}\trename-thread\t{id}\t新名稱"))?;
    assert_eq!(session.store.desktop.active()?.title, "新名稱");
    session.desktop_control(&format!("2\t{deadline}\trename-thread\t{id}\t錯誤\n名稱"))?;
    assert_eq!(session.store.desktop.active()?.title, "新名稱");
    session.desktop_control(&format!("3\t{deadline}\tdelete-thread\t{id}"))?;
    assert_eq!(session.store.desktop.current, first);
    drop(session);
    let saved = Store::open(dir.path())?;
    assert!(saved.desktop.threads.iter().all(|t| t.id != id));
    Ok(())
}

#[test]
fn apple_boot_catalog_syncs_savers_before_opening_the_library() -> Result<()> {
    let directory = tempfile::tempdir()?;
    let mut store = Store::open(directory.path())?;
    store.seed(std::path::Path::new("."))?;
    store.update(|d| d.install(apps::FRESHWATER_ID, false))?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    session.native_provider = true;
    session.handle(&Frame(b'F', format!("C\t{}\t7\t0\t1", u32::MAX)))?;
    assert!(wait_frame(&mut peer, |f| f.0 == b'f')?.1.starts_with("C\t4294967295\t7\t"));
    assert_eq!(wait_frame(&mut peer, |f| f.0 == crate::wire::APP_LAUNCHER)?.1, "aquariums\t2");
    Ok(())
}

#[test]
fn aquarium_sync_tracks_install_and_launch() -> Result<()> {
    let directory = tempfile::tempdir()?;
    let mut store = Store::open(directory.path())?;
    store.seed(std::path::Path::new("."))?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    session.native_provider = true;
    session.sync_dock()?;
    let mut next = || wait_frame(&mut peer, |frame| frame.0 == crate::wire::APP_LAUNCHER);
    assert_eq!(next()?.1, "aquariums\t3");
    for (id, scene) in [(apps::FRESHWATER_ID, 1), (apps::MARINE_ID, 2)] {
        session.render(id)?;
        assert_eq!(next()?.1, format!("aquarium-open\t{scene}"));
        for installed in [false, true] {
            session.store.update(|d| d.install(id, installed))?;
            session.sync_dock()?;
            assert_eq!(next()?.1, format!("aquariums\t{}", if installed { 3 } else { 3 - scene }));
        }
    }
    Ok(())
}

#[test]
fn plan_chat_offline_commands_follow_saved_thread_and_keep_plans_unchanged() -> Result<()> {
    use crate::plans::{Plan, State};
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    store.update(|d| {
        d.language = "zh-TW".into();
        for i in 0..14 {
            let mut p = Plan::new(&format!("分析 GPU {i:02}"), &d.current, "zh-TW", false)?;
            p.state = State::Paused;
            p.steps = vec!["取樣".into(), "比較".into()];
            p.steps[0].result = Some("不可複製的證據原文".into());
            if (5..=7).contains(&i) {
                for code in [if i == 7 { 0 } else { 1 }, if i == 5 { 0 } else { 2 }] {
                    p.steps[1].readings.push(crate::plans::Reading {
                        command: "cli.system_load".into(), path: String::new(), arguments: Default::default(),
                        output: serde_json::json!({"exit_code":code,"stdout":"不可複製的證據原文"}).to_string(),
                    });
                }
            }
            d.plans.push(p);
        }
        let mut other = Plan::new("其他對話的私人目標", "other", "zh-TW", false)?;
        other.state = State::Paused;
        d.plans[13].origin = d.plans[0].copy_outline("zh-TW")?.origin;
        other.steps = vec!["其他對話的私人目標".into()];
        d.plans[12].origin = other.copy_outline("zh-TW")?.origin;
        d.plans.push(other);
        Ok(())
    })?;
    let before = serde_json::to_value(&store.desktop.plans)?;
    let foreign = store.desktop.plans.last().unwrap().id.clone();
    let current = store.desktop.current.clone();
    let (host, mut peer) = UnixStream::pair()?;
    let drain = std::thread::spawn(move || std::io::copy(&mut peer, &mut std::io::sink()));
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    assert!(session.require_prompt_provider("一般提問").is_err());
    assert!(session.require_prompt_provider("/plans-other").is_err());
    assert!(session.require_prompt_provider("/plans\n另一段").is_err());
    session.query("/plans resumable GPU")?;
    let last = |s: &Session| -> Result<String> {
        let msg = s.store.desktop.active()?.messages.last().unwrap();
        assert_eq!(msg.role, "assistant");
        assert!(!msg.content.contains("其他對話的私人目標") && !msg.content.contains("不可複製的證據原文"));
        Ok(msg.content.clone())
    };
    let first = last(&session)?;
    assert_eq!(first.matches("/handoff ").count(), 12);
    assert!(first.contains("分析 GPU 13") && first.contains("1 / 2") && first.contains("接續執行"));
    let next = first.lines().find(|line| line.starts_with("/plans resumable --after ")).unwrap();
    session.query(next)?;
    let second = last(&session)?;
    assert_eq!(second.matches("/handoff ").count(), 2);
    assert!(second.contains("分析 GPU 00") && !second.contains("下一頁"));
    assert_eq!(first.matches("/compare ").count(), 1);
    session.query("/plans regressed tool:system_load")?;
    let regression = last(&session)?;
    assert_eq!(regression.matches("/handoff ").count(), 1);
    assert!(regression.contains("分析 GPU 07") && !regression.contains("不可複製的證據原文"));
    session.query("/plans repeated tool:system_load")?;
    let repeated = last(&session)?;
    assert_eq!(repeated.matches("/handoff ").count(), 1);
    assert!(repeated.contains("分析 GPU 06") && !repeated.contains("不可複製的證據原文"));
    session.query("/plans recovered tool:system_load")?;
    let recovery = last(&session)?;
    assert_eq!(recovery.matches("/handoff ").count(), 1);
    assert!(recovery.contains("分析 GPU 05") && recovery.contains(r"cli\.system\_load"));
    session.query("/compare")?;
    let report = last(&session)?;
    assert!(report.contains("比較驗收") && report.contains("取樣"));
    let selected = format!("/compare {}", session.store.desktop.plans[13].id);
    session.query(&selected)?;
    assert_eq!(last(&session)?, report);
    for i in [0, 12, 14] {
        session.query(&format!("/compare {}", session.store.desktop.plans[i].id))?;
        assert!(last(&session)?.contains("計畫副本"));
    }
    session.query("/handoff")?;
    assert!(last(&session)?.contains("分析 GPU 13"));
    let command = format!("/handoff {}", session.store.desktop.plans[0].id);
    let pending = session.prepare_desktop_reply(&current, &command, false, None, false)?;
    session.reply(pending, false, None)?;
    assert!(last(&session)?.contains("分析 GPU 00"));
    session.query(&format!("/handoff {foreign}"))?;
    assert!(last(&session)?.contains("找不到"));
    session.query(&format!("/plans all --after {foreign}"))?;
    assert!(last(&session)?.contains("游標"));
    let interrupted = session.journal_prompt(current.clone(), "/handoff")?;
    session.store.recover_reply()?;
    let resumed = session.prepare_reply_resume(&current, &interrupted.run, false)?;
    session.reply(resumed, false, None)?;
    assert!(last(&session)?.contains("分析 GPU 13"));
    assert_eq!(serde_json::to_value(&session.store.desktop.plans)?, before);
    drop(session);
    drain.join().unwrap()?;
    Ok(())
}

#[test]
fn desktop_effort_tracks_model_and_does_not_leak_to_next_request() -> Result<()> {
    struct Selective(RefCell<Vec<Option<String>>>, Option<String>);
    impl Model for Selective {
        fn supports_effort(&self, level: &str) -> bool {
            matches!(level, "low" | "high")
        }
        fn set_effort(&mut self, level: Option<&str>) {
            self.1 = level.map(str::to_owned);
        }
        fn round(&mut self, _: &[Value], _: &[Value], _: &str,
                 delta: &mut dyn FnMut(&str) -> Result<()>) -> Result<Round> {
            assert_eq!(self.1, self.0.get_mut().remove(0));
            delta("回覆")?;
            Ok(Round {text:"回覆".into(),items:vec![]})
        }
    }
    let directory = tempfile::tempdir()?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(Store::open(directory.path())?, Api::new()?,
        Wire::new(host)?, Box::new(Speech(SpeechLog::default())));
    session.provider = Some(("測試".into(),Box::new(Selective(
        RefCell::new(vec![Some("high".into()), None, None]), None))));
    session.publish_chat_model()?;
    assert_eq!(wait_frame(&mut peer, |f| f.0 == CONVERSATION_EDIT)?.1, "desktop-efforts\tlow\thigh");
    let refused = session.handle(&Frame(CONVERSATION_EDIT, "desktop-select\tunknown\thigh\t無效模型".into())).unwrap_err();
    assert_eq!(crate::status_code(&refused), "chat_model_unavailable");
    assert!(session.store.desktop.active()?.messages.is_empty());
    session.handle(&Frame(CONVERSATION_EDIT, "desktop-ask\thigh\t第一則\t提問".into()))?;
    assert_eq!(wait_frame(&mut peer, |f| f.0 == b'u')?.1, "第一則\t提問");
    session.handle(&Frame(b'Q', "第二則".into()))?;
    session.handle(&Frame(CONVERSATION_EDIT, "desktop-ask\tmedium\t第三則".into()))?;
    assert_eq!(session.store.desktop.active()?.messages.last().unwrap().content, "回覆");
    Ok(())
}

#[test]
fn desktop_attachment_reaches_model_and_stays_in_history() -> Result<()> {
    const PROMPT: &str = "摘要\n\n[附件] /tmp/工作記錄 12月.txt";
    struct Attachment;
    impl Model for Attachment {
        fn round(&mut self, input: &[Value], _: &[Value], _: &str,
                 delta: &mut dyn FnMut(&str) -> Result<()>) -> Result<Round> {
            assert!(input.iter().any(|m| m["role"] == "user" && m["content"] == PROMPT));
            delta("收到")?;
            Ok(Round { text: "收到".into(), items: vec![] })
        }
    }
    let dir = tempfile::tempdir()?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(Store::open(dir.path())?, Api::new()?, Wire::new(host)?,
        Box::new(Speech(SpeechLog::default())));
    session.provider = Some(("測試".into(), Box::new(Attachment)));
    session.handle(&Frame(b'Q', PROMPT.into()))?;
    assert_eq!(wait_frame(&mut peer, |f| f.0 == b'u')?.1, PROMPT);
    assert_eq!(session.store.desktop.active()?.messages[0].content, PROMPT);
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需搭配桌面測試程式與離線圖片引擎"]
fn desktop_composer_session() -> Result<()> {
    use std::os::fd::OwnedFd;
    use std::process::{Command, Stdio};
    struct Dialogue;
    impl Model for Dialogue {
        fn round(&mut self, _: &[Value], _: &[Value], _: &str,
                 delta: &mut dyn FnMut(&str) -> Result<()>) -> Result<Round> {
            delta("收到測試訊息")?;
            Ok(Round { text: "收到測試訊息".into(), items: vec![] })
        }
    }
    let dir = tempfile::tempdir()?;
    let (host, peer) = UnixStream::pair()?;
    let mut session = Session::new(Store::open(dir.path())?, Api::new()?,
        Wire::new(host)?, Box::new(Speech(Default::default())));
    session.provider = Some(("測試".into(), Box::new(Dialogue)));
    session.provider_model = "測試".into();
    session.native_provider = true;
    let mut child = Command::new("/desktop-test").arg("/fonts")
        .env("AOS_CHAT_WIRE_SMOKE", "1")
        .stdin(Stdio::from(OwnedFd::from(peer.try_clone()?)))
        .stdout(Stdio::from(OwnedFd::from(peer))).spawn()?;
    let service = std::thread::spawn(move || session.serve());
    let result = child.wait()?;
    anyhow::ensure!(result.success(), "桌面對話驗證失敗 {result}");
    service.join().unwrap()?;
    let store = Store::open(dir.path())?;
    let messages = &store.desktop.active()?.messages;
    assert_eq!(messages.len(), 6);
    assert_eq!(messages[1].content, "收到測試訊息");
    assert!(messages[2].content.contains("--seed 12345"));
    assert!(!messages[4].content.contains("--seed"));
    assert!(messages[4].content.contains("--size 768x432"));
    for i in [3, 5] {
        let path = messages[i].content.lines().last().unwrap().trim_matches('`');
        assert_eq!(image::image_dimensions(path)?, (768, 432));
    }
    Ok(())
}

#[test]
fn installed_tasks_gets_its_own_desktop_bridge() -> Result<()> {
    let root = tempfile::tempdir()?;
    let mut store = Store::open(root.path())?;
    store.seed(std::path::Path::new("."))?;
    let id = crate::workspace::workbench_apps::TASKS;
    assert!(crate::workspace::workbench_apps::trusted(&store.desktop.apps[id]));
    let mut modified = store.desktop.apps[id].clone();
    modified.manifest.revision += 1;
    assert!(!crate::workspace::workbench_apps::trusted(&modified));
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    session.native_provider = true;
    std::thread::scope(|scope| -> Result<()> {
        // 保留通道至 handle 完成，避免讀完 HTML 就關閉後續的桌面同步。
        let desktop = scope.spawn(|| -> Result<()> {
            let role = wait_frame(&mut peer, |frame| {
                frame.0 == crate::wire::APP_DOCUMENT && !frame.1.starts_with("window\t")
            })?;
            assert_eq!(role.1, "tasks");
            assert!(wait_frame(&mut peer, |frame| frame.0 == b'h')?.1.contains("tasks_changed"));
            assert!(wait_frame(&mut peer, |frame| frame.0 == b'b')?.1.contains("id=\"clearDue\""));
            Ok(())
        });
        session.handle(&Frame(b'L', id.into()))?;
        desktop.join().expect("待辦事項桌面測試執行緒異常")
    })
}

#[test]
fn frame_report_gets_its_own_desktop_bridge() -> Result<()> {
    let root = tempfile::tempdir()?;
    let mut store = Store::open(root.path())?;
    store.seed(std::path::Path::new("."))?;
    let id = crate::data::frame_report::ID;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(3)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    session.native_provider = true;
    std::thread::scope(|scope| -> Result<()> {
        // 保留通道至 handle 完成，避免讀完 HTML 就關閉後續的桌面同步。
        let desktop = scope.spawn(|| -> Result<()> {
            let role = wait_frame(&mut peer, |frame| {
                frame.0 == crate::wire::APP_DOCUMENT && !frame.1.starts_with("window\t")
            })?;
            assert_eq!(role.1, "frame-report");
            assert!(wait_frame(&mut peer, |frame| frame.0 == b'h')?.1.contains("frame-samples"));
            assert!(wait_frame(&mut peer, |frame| frame.0 == b'b')?.1.contains("id=\"desktop\""));
            Ok(())
        });
        session.handle(&Frame(b'L', id.into()))?;
        desktop.join().expect("畫格分析桌面測試執行緒異常")
    })
}

#[test]
fn harness_title_follows_provider_without_reloading_model() -> Result<()> {
    let directory = tempfile::tempdir()?;
    let store = Store::open(directory.path())?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(2)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    session.native_provider = true;
    let mode = if crate::models::provider::free_hand() { "free-hand" } else { "standard" };
    for startup in [true, false] {
        if startup {
            session.publish_chat_model()?;
        } else {
            session.handle(&Frame(b'H', "harness-reload".into()))?;
        }
        let frame = wait_frame(&mut peer, |f| f.0 == CONVERSATION_EDIT && f.1.starts_with("desktop-harness\t"))?;
        assert_eq!(frame.1, format!("desktop-harness\t{mode}"));
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需搭配隔離的桌面帳號與離線圖片引擎"]
fn private_image_retry() -> Result<()> {
    use std::os::unix::fs::PermissionsExt;
    let dir = tempfile::tempdir()?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(5)))?;
    let mut session = Session::new(Store::open(dir.path())?, Api::new()?,
        Wire::new(host)?, Box::new(Speech(Default::default())));
    session.store.desktop.new_thread();
    let id = session.store.desktop.current.clone();
    let key = id.bytes().map(|b| format!("{b:02x}")).collect::<String>();
    let root = dir.path().join("conversation-drafts");
    let folder = root.join(format!("images-{key}"));
    std::fs::create_dir_all(&folder)?;
    for d in [&root, &folder] {
        std::fs::set_permissions(d, std::fs::Permissions::from_mode(0o700))?;
    }
    let path = folder.join("1234567890abcdef.png");
    let prompt = format!("/edit-image \"{}\" --model z-image-turbo --size 768x432 水彩", path.display());
    crate::wire::write_frame(&mut peer, REPLY_INSTRUCTION, "enable")?;
    for _ in 0..100 {
        if session.wire.reply_instructions_enabled() { break; }
        std::thread::sleep(Duration::from_millis(10));
    }
    assert!(session.wire.reply_instructions_enabled());
    for expected in [Some("chat_source_access"), Some("chat_source_invalid"), None] {
        let ready = expected.is_none();
        if expected == Some("chat_source_invalid") {
            std::fs::write(&path, b"not a png")?;
            std::fs::set_permissions(&path, std::fs::Permissions::from_mode(0o600))?;
        }
        if ready {
            std::fs::copy("/wide.png", &path)?;
            std::fs::set_permissions(&path, std::fs::Permissions::from_mode(0o600))?;
        }
        let pending = session.journal_prompt(id.clone(), &prompt)?;
        let result = session.reply(pending, true, None);
        if let Some(code) = expected { assert_eq!(status_code(&result.unwrap_err()), code); } else { result?; }
        session.wire.send(b'!', "end-test")?;
        let mut clears = 0;
        loop {
            let Frame(kind, text) = crate::wire::read_frame(&mut peer)?;
            if kind == b'!' && text == "end-test" { break; }
            assert!(!(kind == REPLY_INSTRUCTION && text.starts_with("ready\t")));
            if kind == b'K' && text.is_empty() { clears += 1; }
        }
        assert_eq!(clears, usize::from(ready));
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "搭配 YourDesk 原生貼圖面板與隔離的生圖目錄"]
fn yourdesk_image_history() -> Result<()> {
    use base64::Engine as _;
    let dir = PathBuf::from(std::env::var("AOS_TEST_IMAGE_HOME")?);
    let prompt = std::env::var("AOS_TEST_IMAGE_PROMPT")?;
    assert!(images::matches(&prompt) && prompt.contains("conversation-drafts/images-"));
    assert!(dir.is_absolute() && !dir.join("desktop.json").exists());
    let mut expected = Vec::new();
    for first in [true, false] {
        let mut store = Store::open(&dir)?;
        if first {
            store.desktop.new_thread();
            store.desktop.threads.last_mut().unwrap().id = "macrtc".into();
            store.desktop.current = "macrtc".into();
        }
        assert_eq!(store.desktop.active()?.id, "macrtc");
        let (host, mut peer) = UnixStream::pair()?;
        let receiver = std::thread::spawn(move || {
            // 只重播重新開啟的頁面，使用桌面原有的訊息、時間和圖片協定。
            let mut replay = Vec::new();
            let mut clears = 0;
            let mut pixels = Vec::new();
            let mut path = PathBuf::new();
            while let Ok(Frame(kind, text)) = crate::wire::read_frame(&mut peer) {
                if !first {
                    crate::wire::write_frame(&mut replay, kind, &text).unwrap();
                }
                if kind == b'K' && text.is_empty() { clears += 1; }
                if kind != CONVERSATION_EDIT || !text.starts_with("image-page\t") { continue; }
                let fields: Vec<_> = text.split('\t').collect();
                assert_eq!(fields[1], "macrtc");
                assert_eq!(fields[3], "2");
                assert_eq!(fields[4], (pixels.len() / 9600).to_string());
                if fields[4] == "0" { path = fields[5].into(); }
                let bytes = base64::engine::general_purpose::STANDARD.decode(fields.last().unwrap()).unwrap();
                assert_eq!(bytes.len(), 9600);
                pixels.extend(bytes);
            }
            (clears, path, pixels, replay)
        });
        let mut session = Session::new(store, Api::new()?, Wire::new(host)?,
            Box::new(Speech(Default::default())));
        session.native_provider = true;
        if first { session.query(&prompt)?; } else { session.open_thread()?; }
        let thread = session.store.desktop.active()?;
        assert_eq!(thread.messages.len(), 2);
        assert_eq!(thread.messages[0].content, prompt);
        assert_eq!(thread.messages[1].role, "assistant");
        let answer = thread.messages[1].content.clone();
        drop(session);
        let (clears, path, pixels, replay) = receiver.join().unwrap();
        assert_eq!(clears, usize::from(first));
        assert!(path.canonicalize()?.starts_with(dir.canonicalize()?));
        assert!(answer.contains(path.to_str().unwrap()));
        if first {
            let image = image::open(&path)?;
            assert_eq!((image.width(), image.height()), (512,512));
            expected = image.thumbnail(160,160).to_rgb8().into_raw();
            println!("{}", answer.lines().next().unwrap());
        }
        assert_eq!(pixels.len(), 76800);
        assert!(pixels == expected, "縮圖與生成結果不同");
        if !first {
            std::fs::write(dir.join("reopen.frames"), replay)?;
        }
    }
    println!("原圖、對話歷史與重新開啟後的八段預覽一致");
    Ok(())
}

#[test]
fn desktop_copy_only_requires_original_web_view() -> Result<()> {
    let root = tempfile::tempdir()?;
    let mut store = Store::open(root.path())?;
    store.seed(std::path::Path::new("."))?;
    let (host, mut peer) = UnixStream::pair()?;
    peer.set_read_timeout(Some(Duration::from_secs(4)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
    session.native_provider = true;
    let current = session.store.desktop.current.clone();
    for (thread, name) in [(current.as_str(), "local_probe"), ("other", "other_probe"), (&current, "read_tool_result")] {
        session.store.desktop.observations.push(crate::store::Observation {
            thread: thread.into(), name: name.into(), run: "run".into(), call: name.into(),
            arguments: "cli private_args".into(), result: "private_result".into(), duration_ms: Some(25),
            recorded_at_ms: None, guest_outcome: None, not_dispatched: false,
        });
    }
    let mut check = |session: &mut Session, id: &str, trusted: bool| {
        std::thread::scope(|scope| -> Result<()> {
            let peer = &mut peer;
            let reader = scope.spawn(move || -> Result<()> {
                let mut role = None;
                loop {
                    let Frame(kind, text) = crate::wire::read_frame(peer)?;
                    match kind {
                        crate::wire::APP_DOCUMENT if !text.starts_with("window\t") => role = Some(text),
                        b'h' => {
                            let analysis = matches!(id, crate::data::reports::STUDIO | crate::data::reports::RECONCILE | crate::data::reports::BUDGET | crate::data::reports::AGING | crate::agent::local_tools::eval::ID | crate::data::reports::junit::ID | crate::data::reports::junit::stability::ID | crate::data::json_tools::schema::migration::ID | crate::data::json_tools::schema::ID | crate::data::reports::PROFILE | crate::data::reports::CASH | crate::data::reports::STORAGE | crate::data::reports::CHECK);
                            assert_eq!(role.as_deref(), trusted.then_some(if analysis { "analysis" } else { "copy-only" }), "{id}");
                            assert_eq!(text.starts_with(include_str!("copy-only.js")), trusted && !analysis, "{id}");
                            break;
                        }
                        _ => {}
                    }
                }
                let Frame(kind, html) = crate::wire::read_frame(peer)?;
                assert_eq!(kind, b'b');
                assert_eq!(html.contains("local_probe"), trusted && id == crate::tool_profile::ID);
                for hidden in ["other_probe", "private_args", "private_result", "read_tool_result"] {
                    assert!(!html.contains(hidden));
                }
                if crate::workspace::daily::parent(id).is_some() {
                    assert!(html.contains(&format!("data-initial=\"{id}\"")));
                }
                Ok(())
            });
            session.render(id)?;
            reader.join().expect("讀取桌面腳本失敗")
        })
    };
    for id in [crate::workspace::daily::ID, crate::workspace::daily::OFFICE, crate::workspace::daily::SYSTEM, crate::workspace::daily::IMAGE, crate::calc::gantt::ID,
               crate::data::mail_merge::ID, crate::data::inference_report::ID, crate::data::usage_report::ID, crate::data::codec::ID] {
        check(&mut session, id, true)?;
    }
    for id in [crate::calc::weighted_average::ID, crate::calc::permission_mode::ID, crate::calc::color_contrast::ID] {
        check(&mut session, id, true)?;
        assert_eq!(session.app, crate::workspace::daily::parent(id).unwrap().id);
    }
    for id in [crate::data::json_tools::ID, crate::tool_profile::ID, crate::data::reports::STUDIO, crate::data::reports::RECONCILE, crate::data::reports::BUDGET, crate::data::reports::AGING, crate::agent::local_tools::eval::ID, crate::data::reports::junit::ID, crate::data::reports::junit::stability::ID, crate::data::json_tools::schema::migration::ID, crate::data::json_tools::schema::ID, crate::data::reports::PROFILE, crate::data::reports::CASH, crate::data::reports::STORAGE, crate::data::reports::CHECK] {
        check(&mut session, id, true)?;
        let app = session.store.desktop.apps.get_mut(id).unwrap();
        app.rendered_view = app.manifest.view.clone();
        check(&mut session, id, false)?;
        let app = session.store.desktop.apps.get_mut(id).unwrap();
        app.rendered_view = None;
        app.manifest.revision += 1;
        check(&mut session, id, false)?;
    }
    Ok(())
}

#[test]
fn automatic_context_is_opt_in_bounded_persistent_and_preserves_recent_turns() -> Result<()> {
    use crate::models::responses::InputUsage;
    #[derive(Default)]
    struct Probe {
        summaries: usize,
        answers: usize,
        mode: &'static str,
        stop: Option<Arc<AtomicBool>>,
    }
    struct Auto(Arc<std::sync::Mutex<Probe>>);
    impl Model for Auto {
        fn dialogue_byte_budget(&self) -> Option<usize> { Some(12288) }
        fn set_cancel(&mut self, stop: Arc<AtomicBool>) { self.0.lock().unwrap().stop = Some(stop); }
        fn clear_cancel(&mut self) { self.0.lock().unwrap().stop = None; }
        fn take_input_usage(&mut self) -> Option<InputUsage> {
            Some(InputUsage { input_tokens: 51, cached_tokens: Some(10) })
        }
        fn round(&mut self, history: &[Value], tools: &[Value], _: &str,
                 _: &mut dyn FnMut(&str) -> Result<()>) -> Result<Round> {
            let mut log = self.0.lock().unwrap();
            let text = serde_json::to_string(history)?;
            assert!(text.len() <= 12288);
            assert!(!text.contains("私有結果"));
            if text.contains("Create a compact reference") {
                assert!(!text.contains("固定指示"));
                log.summaries += 1;
                assert!(tools.is_empty());
                assert!(!text.contains("最近一") && !text.contains("最近二") && !text.contains("新問題"));
                if log.mode == "stop" { log.stop.as_ref().unwrap().store(true, Ordering::Release); }
                let items = if log.mode == "reject" { vec![serde_json::json!({"type":"function_call","name":"refused"})] } else { vec![] };
                return Ok(Round { text: "摘要成功".into(), items });
            }
            assert!(text.contains("新問題") && text.contains("固定指示"));
            assert_eq!(text.contains("摘要成功"), log.mode == "auto");
            assert!(text.contains("最近一") && text.contains("最近二"));
            log.answers += 1;
            Ok(Round { text: "已回答".into(), items: vec![] })
        }
    }

    for mode in ["off", "reject", "stop", "auto"] {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        store.update(|desktop| {
            let thread = &mut desktop.threads[0];
            thread.messages.push(Message { role: "system".into(), content: "固定指示".into() });
            for query in ["舊問題", "最近一", "最近二"] {
                thread.messages.push(Message { role: "user".into(), content: query.into() });
                thread.messages.push(Message { role: "tool".into(), content: "私有結果".into() });
                thread.messages.push(Message { role: "assistant".into(), content:
                    if query == "舊問題" { "舊".repeat(5200) } else { "回覆".into() } });
            }
            Ok(())
        })?;
        let original = store.desktop.active()?.clone();
        let id = &original.id;
        let (host, mut peer) = UnixStream::pair()?;
        peer.set_read_timeout(Some(Duration::from_secs(4)))?;
        let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Speech(Default::default())));
        let probe = Arc::new(std::sync::Mutex::new(Probe { mode, ..Probe::default() }));
        session.provider = Some(("fixture".into(), Box::new(Auto(probe.clone()))));
        if mode != "off" {
            session.handle(&Frame(CONVERSATION_EDIT, format!("40\t{id}\tauto-context\t1")))?;
            wait_frame(&mut peer, |frame| frame.0 == CONVERSATION_EDIT && frame.1 == "done\t40\tok")?;
            assert!(conversation_export::snapshot(dir.path())?.threads[0].auto_compact);
        }
        let result = std::thread::scope(|scope| -> Result<()> {
            let read = scope.spawn(|| wait_frame(&mut peer, |frame| frame.0 == b'S' && frame.1 == "test-end"));
            let result = session.query("新問題");
            session.wire.send(b'S', "test-end")?;
            read.join().unwrap()?;
            result
        });
        if mode == "stop" {
            assert!(result.is_err());
        } else { result?; }
        let saved = session.store.desktop.active()?;
        assert!(saved.messages.starts_with(&original.messages));
        assert_eq!(saved.checkpoint().map(|p| p.through), (mode == "auto").then_some(4));
        let log = probe.lock().unwrap();
        assert_eq!(log.answers, usize::from(mode != "stop"));
        assert_eq!(log.summaries, match mode { "off" => 0, "auto" => 2, _ => 1 });
        if mode != "stop" {
            let usage = saved.last_reply_usage.as_ref().unwrap();
            assert_eq!(usage.rounds as usize, log.summaries + 1);
            assert_eq!(usage.input_tokens, usage.rounds as u64 * 51);
        }
        drop(log);
        if mode != "auto" { continue; }
        let branch = saved.fork("new".into(), saved.messages.len(), "分支".into(), false)?;
        assert!(!branch.auto_compact && branch.checkpoint().is_some());
        session.handle(&Frame(b'g', "v1\t92\t草稿".into()))?;
        wait_frame(&mut peer, |f| f.0 == PROMPT_USAGE && f.1 == "compact-v1\t92\t1\t2\t1")?;
        session.handle(&Frame(crate::wire::DESKTOP_PLAN_CONTROL,
            format!("43\t{}\tauto-context-off\t{id}", retention_clock().as_millis() + 2000)))?;
        wait_frame(&mut peer, |f| f.0 == crate::wire::DESKTOP_PLAN_CONTROL && f.1 == "43\ts")?;
        let file = conversation_export::snapshot(dir.path())?;
        assert!(!file.threads[0].auto_compact && file.threads[0].checkpoint().is_some());
    }
    Ok(())
}
