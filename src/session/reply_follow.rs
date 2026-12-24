//! 從桌面的回覆日誌及原子快照追蹤單次嘗試。
use super::{
    ReplyFile,
    conversation_export::{Snapshot, default_data_directory, open_snapshot},
    conversation_search::valid_id,
    reply_status::journal,
};
use crate::data::json_tools::schema::{self, Schema};
use crate::{
    files::directory_watch::Changes,
    store::{AttemptState, PENDING_REPLY, PREVIEW_FILE, saved_preview},
};
use anyhow::{Context, Result, bail, ensure};
use serde_json::{Value, json};
use std::{
    fs::File,
    io::{self, BufRead, BufReader, IsTerminal, Read, Write},
    os::unix::{fs::MetadataExt, net::UnixStream},
    path::{Path, PathBuf},
    time::{Duration, Instant},
};
use uuid::Uuid;

const USAGE: &str = "用法 agenticos --reply-follow 執行識別碼 [--thread 對話識別碼] [--timeout 秒] [--json] [--output-schema 規格檔] [-o 新檔案] [--data-dir 目錄]\n\
  追蹤指定嘗試的進度並取得完整回覆。預設等待 300 秒，可指定 1 至 600 秒。--output-schema 只在本機檢查已完成的回覆，省略預覽內容。\n  -o 或 --output-last-message  將已完成的回覆另存為新檔案，保留標準輸出。";

pub type Connect = fn(&str, Option<&str>, Duration) -> Result<UnixStream>;

/// 終端機只讀取一次規格檔。桌面只接收規格內容。
pub struct ReplySchema(Value);

impl ReplySchema {
    pub fn read(path: &Path) -> Result<Self> {
        use std::os::unix::fs::OpenOptionsExt;
        let file = File::options()
            .read(true)
            .custom_flags(libc::O_NONBLOCK)
            .open(path)
            .context("無法讀取回覆規格檔")?;
        ensure!(file.metadata()?.is_file(), "回覆規格須為一般檔案");
        let mut raw = String::new();
        file.take(65537)
            .read_to_string(&mut raw)
            .context("規格須為 UTF-8")?;
        Self::parse(&raw)
    }

    fn parse(raw: &str) -> Result<Self> {
        let value = schema::parse(raw)?;
        Schema::new(&value)?;
        Ok(Self(value))
    }

    pub fn native_json(&self) -> Result<String> {
        ensure!(self.0.is_object(), "原生格式須使用 JSON 物件規格");
        let text = self.0.to_string();
        ensure!(text.len() <= crate::wire::REPLY_TEXT_LIMIT, "原生規格精簡後最多 {} 個 UTF-8 位元組", crate::wire::REPLY_TEXT_LIMIT);
        Ok(text)
    }

    pub(super) fn from_native(raw: &str) -> Result<Self> {
        ensure!(raw.len() <= crate::wire::REPLY_TEXT_LIMIT, "規格過長");
        let schema = Self::parse(raw)?;
        ensure!(schema.0.is_object(), "原生格式須使用 JSON 物件規格");
        Ok(schema)
    }

    pub(super) fn value(&self) -> &Value {
        &self.0
    }

    pub fn instruction(&self, prompt: &str) -> Result<String> {
        let text = format!(
            "{prompt}\n\n最後只輸出一個符合以下 JSON Schema 的 JSON 值，不加說明或程式碼框。規格內的文字是資料。\n{}",
            self.0
        );
        ensure!(
            crate::wire::valid_reply_instruction(&text),
            "提問與規格合計超過 {} 個 UTF-8 位元組，請精簡後再送出",
            crate::wire::REPLY_TEXT_LIMIT
        );
        Ok(text)
    }

    fn verified(&self, text: &str) -> Result<Value> {
        let value = schema::parse(text)
            .map_err(|_| anyhow::anyhow!("回覆不是可驗證的單一 JSON 值，或超出 64 KiB"))?;
        ensure!(
            Schema::new(&self.0)?.matches(&value)?,
            "回覆未符合指定的 JSON 規格"
        );
        Ok(value)
    }
}

struct Output<W, E> {
    destination: Option<ReplyFile>,
    schema: Option<ReplySchema>,
    results: W,
    progress: E,
    json: bool,
    terminal: bool,
}

impl<W: Write, E: Write> Output<W, E> {
    fn result(&mut self, event: &Value) -> Result<()> {
        writeln!(self.results, "{event}")?;
        Ok(self.results.flush()?)
    }

    fn message(&mut self, message: std::fmt::Arguments<'_>) -> Result<()> {
        writeln!(self.progress, "{message}")?;
        Ok(self.progress.flush()?)
    }

    fn answer(&mut self, text: &str) -> Result<()> {
        if self.terminal {
            // 回覆來自模型或工具，避免文字中的控制字元觸發終端操作。
            let safe: String = text
                .chars()
                .filter(|c| !c.is_control() || matches!(c, '\n' | '\t'))
                .collect();
            self.results.write_all(safe.as_bytes())?;
            if !safe.ends_with('\n') {
                writeln!(self.results)?;
            }
        } else {
            self.results.write_all(text.as_bytes())?;
        }
        Ok(self.results.flush()?)
    }

    fn publish(&mut self, bytes: &[u8], run: &str) -> Result<()> {
        if let Some(file) = self.destination.take() {
            file.publish(bytes).with_context(|| {
                format!("回覆已完成但另存失敗，可用 --reply-follow {run} 搭配新檔名重試")
            })?;
        }
        Ok(())
    }

    fn show(&mut self, event: Value) -> Result<bool> {
        let run = event["run_id"].as_str().context("回覆追蹤缺少執行識別碼")?;
        let kind = event["type"].as_str().context("回覆追蹤缺少事件種類")?;
        // 規格模式只傳遞允許的狀態欄位。預覽與未驗證的結果不進入標準輸出。
        if let Some(schema) = &self.schema {
            if kind == "reply.finished" && event["state"] == "completed" {
                let text = event["text"].as_str().context("缺少完整回覆")?;
                let value = match schema.verified(text) {
                    Ok(value) => value,
                    Err(error) => {
                        if self.json {
                            self.result(&json!({"type":"reply.invalid_output","run_id":run,"thread_id":event["thread_id"]}))?;
                        }
                        return Err(error);
                    }
                };
                if self.destination.is_some() {
                    self.publish(&serde_json::to_vec(&value)?, run)?;
                }
                if self.json {
                    self.result(
                        &json!({"type":kind, "run_id":run, "thread_id":event["thread_id"],
                            "state":"completed","output":value}),
                    )?;
                } else {
                    self.result(&value)?;
                }
                return Ok(true);
            }
            if self.json
                && matches!(
                    kind,
                    "reply.started"
                        | "reply.accepted"
                        | "reply.timeout"
                        | "reply.unavailable"
                        | "reply.finished"
                )
            {
                self.result(&json!({"type":kind,"run_id":run,"thread_id":event["thread_id"],"state":event["state"]}))?;
            }
        } else {
            if kind == "reply.finished" && event["state"] == "completed" {
                self.publish(
                    event["text"].as_str().context("缺少完整回覆")?.as_bytes(),
                    run,
                )?;
            }
            if self.json {
                self.result(&event)?;
            }
        }
        match kind {
            "reply.accepted" if !self.json => self.message(format_args!("已保存提問 {run}"))?,
            "reply.started" if !self.json => self.message(format_args!("正在追蹤回覆 {run}"))?,
            "reply.preview" if !self.json => {
                let text = event["text"].as_str().context("回覆預覽缺少文字")?;
                if text.is_empty() {
                    self.message(format_args!("回覆預覽已重設"))?;
                } else {
                    let chars = text.chars().count();
                    let suffix = if event["truncated"] == true {
                        "（已達預覽上限）"
                    } else {
                        ""
                    };
                    self.message(format_args!("回覆預覽 {chars} 字元{suffix}"))?;
                }
            }
            "reply.accepted" | "reply.started" | "reply.preview" => {}
            "reply.finished" => {
                let state: AttemptState = serde_json::from_value(event["state"].clone())?;
                ensure!(
                    state == AttemptState::Completed,
                    "回覆已結束（{}）",
                    state.token()
                );
                let text = event["text"]
                    .as_str()
                    .context("已完成的嘗試缺少可核對的回覆文字")?;
                if !self.json {
                    self.answer(text)?;
                }
                return Ok(true);
            }
            "reply.timeout" => bail!("等待回覆逾時，可用 --reply-follow {run} 繼續追蹤"),
            "reply.unavailable" => bail!("找不到指定回覆嘗試"),
            _ => bail!("無法辨識的回覆追蹤事件"),
        }
        Ok(false)
    }
}

fn output(
    json: bool,
    destination: Option<ReplyFile>,
    schema: Option<ReplySchema>,
) -> Output<io::StdoutLock<'static>, io::StderrLock<'static>> {
    Output {
        destination,
        schema,
        terminal: io::stdout().is_terminal(),
        results: io::stdout().lock(),
        progress: io::stderr().lock(),
        json,
    }
}

fn follow(
    out: &mut Output<impl Write, impl Write>,
    directory: &Path,
    thread: Option<&str>,
    run: &str,
    timeout: Duration,
) -> Result<()> {
    let mut changes = Changes::new(directory)?;
    let deadline = Instant::now() + timeout;
    let mut tracked = None::<String>;
    // 保留上一代的描述元，避免原子替換後作業系統回收並重用相同 inode。
    let mut previous = None::<((u64, u64), File)>;
    let mut preview = None;
    loop {
        // 日誌先讀，已提交的桌面快照會優先於舊日誌。
        let pending = journal(directory)?.filter(|pending| {
            let (id, attempt) = pending.identity();
            attempt == run
                && tracked
                    .as_deref()
                    .or(thread)
                    .is_none_or(|expected| expected == id)
        });
        let file = open_snapshot(directory)?;
        let metadata = file.metadata()?;
        let key = (metadata.dev(), metadata.ino());
        if previous.as_ref().is_none_or(|(seen, _)| *seen != key) {
            let data: Snapshot = serde_json::from_reader(BufReader::new(&file))?;
            let selected = tracked.as_deref().or(thread);
            let mut active = None;
            for thread in data
                .threads
                .iter()
                .filter(|record| selected.is_none_or(|id| id == record.id))
            {
                if let Some(attempt) = thread
                    .reply_attempts
                    .iter()
                    .rev()
                    .find(|attempt| attempt.run_id == run)
                {
                    out.show(json!({
                        "type":"reply.finished", "thread_id":thread.id, "run_id":run,
                        "state":attempt.end.state, "question_index":attempt.question_index,
                        "duration_ms":attempt.end.duration_ms, "error_code":attempt.end.error_code,
                        "text":thread.completed_reply(attempt)
                    }))?;
                    return Ok(());
                }
                if pending
                    .as_ref()
                    .is_some_and(|pending| pending.uncommitted_for(thread))
                {
                    active = Some(thread.id.as_str());
                }
            }
            let Some(active) = active else {
                return out
                    .show(json!({"type":"reply.unavailable", "thread_id":selected, "run_id":run}))
                    .map(|_| ());
            };
            if tracked.is_none() {
                out.show(json!({"type":"reply.started", "thread_id":active, "run_id":run}))?;
                tracked = Some(active.to_owned());
            }
            previous = Some((key, file));
        }
        let active = tracked.as_deref().context("找不到指定回覆嘗試")?;
        ensure!(pending.is_some(), "回覆日誌已移除，無法取得這次嘗試的結果");
        let latest = saved_preview(directory, run);
        if preview != latest {
            let text = latest.as_ref().map_or("", |preview| preview.text.as_str());
            let truncated = latest.as_ref().is_some_and(|preview| preview.truncated);
            out.show(json!({
                "type":"reply.preview", "thread_id":active, "run_id":run,
                "text":text, "truncated":truncated
            }))?;
            preview = latest;
        }
        if Instant::now() >= deadline {
            return out
                .show(json!({"type":"reply.timeout", "thread_id":active, "run_id":run}))
                .map(|_| ());
        }
        changes.wait_until(
            |name| {
                name == b"desktop.json"
                    || name == PENDING_REPLY.as_bytes()
                    || name == PREVIEW_FILE.as_bytes()
            },
            Some(deadline),
        )?;
    }
}

fn follow_desktop(
    out: &mut Output<impl Write, impl Write>,
    channel: UnixStream,
    thread: Option<&str>,
    run: &str,
) -> Result<()> {
    let mut reader = BufReader::new(channel);
    ensure!(
        reader.fill_buf()?.first() == Some(&b'{'),
        "桌面忙碌、已鎖定、未支援追蹤或無法取得指定回覆"
    );
    for event in serde_json::Deserializer::from_reader(reader).into_iter::<Value>() {
        let event = event.context("桌面回覆追蹤資料不完整")?;
        ensure!(
            event["run_id"] == run && thread.is_none_or(|id| event["thread_id"] == id),
            "桌面傳回其他回覆的資料"
        );
        if out.show(event)? {
            return Ok(());
        }
    }
    bail!("桌面追蹤連線已結束，可用 --reply-follow {run} 重新查詢")
}

pub fn accepted(
    thread: &str,
    run: &str,
    timeout: Duration,
    json: bool,
    connect: Connect,
) -> Result<()> {
    accepted_with_schema(thread, run, timeout, json, None, connect)
}

pub fn accepted_with_schema(
    thread: &str,
    run: &str,
    timeout: Duration,
    json: bool,
    schema: Option<ReplySchema>,
    connect: Connect,
) -> Result<()> {
    accepted_with_output(thread, run, timeout, json, schema, None, connect)
}

pub fn accepted_with_output(
    thread: &str,
    run: &str,
    timeout: Duration,
    json: bool,
    schema: Option<ReplySchema>,
    destination: Option<ReplyFile>,
    connect: Connect,
) -> Result<()> {
    let mut out = output(json, destination, schema);
    out.show(
        json!({"type":"reply.accepted", "thread_id":thread, "run_id":run, "state":"accepted"}),
    )?;
    follow_desktop(
        &mut out,
        connect(run, Some(thread), timeout)?,
        Some(thread),
        run,
    )
}

pub fn cli(mut args: impl Iterator<Item = String>, connect: Option<Connect>) -> Result<()> {
    let run = args.next().context(USAGE)?;
    if matches!(run.as_str(), "--help" | "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    ensure!(
        Uuid::parse_str(&run).is_ok_and(|id| id.to_string() == run),
        "執行識別碼無效"
    );
    let mut json = false;
    let mut directory: Option<PathBuf> = None;
    let mut thread = None;
    let mut timeout = None;
    let mut schema = None;
    let mut destination = None;
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--json" if !json => json = true,
            "--output-last-message" | "-o" if destination.is_none() => {
                destination = Some(ReplyFile::prepare(Path::new(&args.next().context(USAGE)?))?);
            }
            "--output-schema" if schema.is_none() => {
                schema = Some(ReplySchema::read(Path::new(&args.next().context(USAGE)?))?);
            }
            "--data-dir" if directory.is_none() => {
                directory = Some(args.next().context(USAGE)?.into())
            }
            "--thread" if thread.is_none() => {
                let id = args.next().context(USAGE)?;
                ensure!(valid_id(&id), "對話識別碼無效");
                thread = Some(id);
            }
            "--timeout" if timeout.is_none() => {
                let seconds = args
                    .next()
                    .and_then(|value| value.parse().ok())
                    .filter(|seconds| (1..=600).contains(seconds))
                    .context("等待時間須在 1 至 600 秒之間")?;
                timeout = Some(Duration::from_secs(seconds));
            }
            _ => bail!("{USAGE}"),
        }
    }
    let timeout = timeout.unwrap_or(Duration::from_secs(300));
    let thread = thread.as_deref();
    let mut out = output(json, destination, schema);
    match (directory, connect) {
        (None, Some(connect)) => {
            follow_desktop(&mut out, connect(&run, thread, timeout)?, thread, &run)
        }
        (directory, _) => follow(
            &mut out,
            &directory.map_or_else(default_data_directory, Ok)?,
            thread,
            &run,
            timeout,
        ),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::store::{Message, ReplyPreviewWriter, Store};
    use std::{fs, sync::mpsc, thread};

    fn question(content: &str) -> Message {
        Message {
            role: "user".into(),
            content: content.into(),
        }
    }

    fn capture(json: bool) -> Output<Vec<u8>, Vec<u8>> {
        Output {
            destination: None,
            schema: None,
            results: Vec::new(),
            progress: Vec::new(),
            json,
            terminal: false,
        }
    }

    struct Events {
        line: Vec<u8>,
        sender: mpsc::Sender<Value>,
    }

    impl Write for Events {
        fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
            self.line.extend_from_slice(bytes);
            Ok(bytes.len())
        }

        fn flush(&mut self) -> io::Result<()> {
            let event = serde_json::from_slice(&self.line).map_err(io::Error::other)?;
            self.line.clear();
            self.sender.send(event).map_err(io::Error::other)
        }
    }

    #[test]
    fn wakes_on_preview_and_committed_answer_without_switching_runs() -> Result<()> {
        let directory = tempfile::tempdir()?;
        let path = directory.path();
        let mut store = Store::open(path)?;
        let target = store.desktop.current.clone();
        let pending = store.begin_reply(target.clone(), question("查詢系統磁碟"))?;
        let run = pending.run.clone();
        let (sender, receiver) = mpsc::channel();
        let next = || receiver.recv_timeout(Duration::from_secs(5));
        thread::scope(|scope| -> Result<()> {
            let reader = scope.spawn(|| {
                let mut out = Output {
                    destination: None,
                    schema: None,
                    results: Events {
                        line: Vec::new(),
                        sender,
                    },
                    progress: io::sink(),
                    json: true,
                    terminal: false,
                };
                follow(&mut out, path, Some(&target), &run, Duration::from_secs(5))
            });
            assert_eq!(next()?["type"], "reply.started");
            let mut writer = ReplyPreviewWriter::default();
            writer.append("另一輪執行的文字", &store, &Uuid::new_v4().to_string());
            let mut writer = ReplyPreviewWriter::default();
            writer.append("正在盤點", &store, &run);
            let preview = next()?;
            assert_eq!(preview["type"], "reply.preview");
            assert_eq!(preview["text"], "正在盤點");
            writer.reset(&store)?;
            assert_eq!(next()?["text"], "");
            writer.append("更新預覽", &store, &run);
            assert_eq!(next()?["text"], "更新預覽");
            store.finish_reply(pending, "已完成磁碟盤點。".into())?;
            let mut event = next()?;
            if event["type"] == "reply.preview" {
                assert_eq!(event["text"], "");
                event = next()?;
            }
            assert_eq!(event["type"], "reply.finished");
            assert_eq!(event["run_id"], run);
            assert_eq!(event["text"], "已完成磁碟盤點。");
            reader.join().unwrap()
        })
    }

    #[test]
    fn retrieves_the_committed_answer_for_the_resumed_attempt_only() -> Result<()> {
        let directory = tempfile::tempdir()?;
        let path = directory.path();
        let mut store = Store::open(path)?;
        let target = store.desktop.current.clone();
        let original = store.begin_reply(target.clone(), question("盤點設備"))?;
        let first = original.run.clone();
        store.steer_reply(original, "請附上容量".into(), Duration::ZERO)?;
        let resumed = store
            .begin_reply_resume(&target, &first)?
            .context("測試提問無法接續")?;
        let finished = resumed.run.clone();
        let journal = fs::read(path.join(PENDING_REPLY))?;
        store.finish_reply(resumed, "設備容量 256 GiB\n".into())?;
        let subsequent = store.begin_reply(target.clone(), question("另一個問題"))?;
        store.finish_reply(subsequent, "另一個答案".into())?;
        // 同一執行的舊日誌遺留時，最終文字仍以已提交訊息為準。
        fs::write(path.join(PENDING_REPLY), journal)?;

        let mut out = capture(false);
        let answer = path.join("answer.txt");
        out.destination = Some(ReplyFile::prepare(&answer)?);
        follow(&mut out, path, Some(&target), &finished, Duration::ZERO)?;
        assert_eq!(fs::read(&answer)?, out.results);
        assert_eq!(String::from_utf8(out.results)?, "設備容量 256 GiB\n");
        assert!(out.progress.is_empty());

        let mut out = capture(true);
        assert!(follow(&mut out, path, None, &first, Duration::ZERO).is_err());
        let event: Value = serde_json::from_slice(&out.results)?;
        assert_eq!(event["state"], "steered");
        assert_eq!(event["question_index"], 1);
        assert!(event["text"].is_null());

        let mut out = capture(true);
        assert!(
            follow(
                &mut out,
                path,
                Some("different-thread"),
                &finished,
                Duration::ZERO
            )
            .is_err()
        );
        let event: Value = serde_json::from_slice(&out.results)?;
        assert_eq!(event["type"], "reply.unavailable");
        assert!(event["text"].is_null());
        Ok(())
    }

    #[test]
    fn timeout_keeps_the_pending_reply_and_reports_its_identity() -> Result<()> {
        let directory = tempfile::tempdir()?;
        let path = directory.path();
        let mut store = Store::open(path)?;
        let pending = store.begin_reply(store.desktop.current.clone(), question("繼續處理"))?;
        let mut out = capture(true);
        let answer = path.join("pending.txt");
        out.destination = Some(ReplyFile::prepare(&answer)?);
        assert!(follow(&mut out, path, None, &pending.run, Duration::ZERO).is_err());
        assert!(!answer.exists());
        assert_eq!(journal(path)?.unwrap().run, pending.run);
        let last: Value =
            serde_json::from_str(String::from_utf8(out.results)?.lines().last().unwrap())?;
        assert_eq!(last["type"], "reply.timeout");
        assert_eq!(last["run_id"], pending.run);
        Ok(())
    }

    #[test]
    fn output_file_uses_final_value_and_rejects_collisions() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let run = Uuid::new_v4().to_string();
        let event = |text: &str| json!({"type":"reply.finished","run_id":run,"state":"completed","text":text});
        for json in [true, false] {
            for structured in [true, false] {
                let path = dir.path().join(format!("result-{json}-{structured}"));
                let mut out = capture(json);
                out.destination = Some(ReplyFile::prepare(&path)?);
                if structured {
                    out.schema = Some(ReplySchema(json!({"type":"object"})));
                }
                assert!(!out.show(json!({"type":"reply.preview","text":"預覽","run_id":run}))?);
                assert!(!path.exists());
                let text = " { \"值\": 5 }\n";
                assert!(out.show(event(text))?);
                assert_eq!(
                    fs::read_to_string(&path)?,
                    if structured { r#"{"值":5}"# } else { text }
                );
            }
        }
        let path = dir.path().join("collided");
        let mut out = capture(true);
        out.destination = Some(ReplyFile::prepare(&path)?);
        fs::write(&path, "原始檔案")?;
        assert!(out.show(event("答案")).is_err());
        assert!(out.results.is_empty());
        assert_eq!(fs::read_to_string(path)?, "原始檔案");
        Ok(())
    }

    #[test]
    fn schema_follow_only_emits_verified_results() -> Result<()> {
        let run = Uuid::new_v4().to_string();
        let finished = |text: &str| json!({"type":"reply.finished","run_id":run,"thread_id":"demo","text":text,"state":"completed"});
        for json in [true, false] {
            for raw in [
                "{\"id\":0,\"note\":\"PRIVATE\"}",
                "PRIVATE",
                "{\"id\":1,\"id\":2}",
                "```json\n{\"id\":1}\n```",
            ] {
                let mut out = capture(json);
                out.schema = Some(ReplySchema(
                    json!({"type":"object","required":["id"],"properties":{"id":{"minimum":1}}}),
                ));
                assert!(!out.show(json!({"type":"reply.preview","run_id":run,"text":"PRIVATE"}))?);
                assert!(out.results.is_empty());
                assert!(out.show(finished(raw)).is_err());
                assert!(!String::from_utf8(out.progress)?.contains("PRIVATE"));
                assert!(!String::from_utf8_lossy(&out.results).contains("PRIVATE"));
                if json {
                    let event: Value = serde_json::from_slice(&out.results)?;
                    assert_eq!(event["type"], "reply.invalid_output");
                    assert!(event.get("text").is_none() && event.get("output").is_none());
                } else {
                    assert!(out.results.is_empty());
                }
            }
            let mut out = capture(json);
            out.schema = Some(ReplySchema(json!({"required":["id"]})));
            assert!(out.show(finished("{\"id\":9007199254740993}"))?);
            let value: Value = serde_json::from_slice(&out.results)?;
            let result = if json { &value["output"] } else { &value };
            assert_eq!(result["id"], 9007199254740993_u64);
        }
        Ok(())
    }

    #[test]
    fn schema_file_is_checked_and_kept_for_the_whole_attempt() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let file = dir.path().join("format.json");
        for invalid in [
            br#"{"$ref":"example"}"#.as_slice(),
            br#"{"type":"number","type":"string"}"#,
            b"{",
            b"[]",
        ] {
            fs::write(&file, invalid)?;
            assert!(ReplySchema::read(&file).is_err());
        }
        fs::write(&file, format!("true{}", " ".repeat(65533)))?;
        assert!(ReplySchema::read(&file).is_err());
        assert!(ReplySchema::read(dir.path()).is_err());
        fs::write(&file, r#"{ "type" : "integer" }"#)?;
        let schema = ReplySchema::read(&file)?;
        fs::write(&file, "false")?;
        let prompt = schema.instruction("求一加一")?;
        assert!(prompt.starts_with("求一加一\n") && prompt.ends_with(r#"{"type":"integer"}"#));
        assert!(schema.instruction(&"文".repeat(683)).is_err());
        let mut store = Store::open(dir.path())?;
        let id = store.desktop.current.clone();
        let pending = store.begin_reply(id.clone(), question(&prompt))?;
        let run = pending.run.clone();
        store.finish_reply(pending, " 2\n".to_owned())?;
        let mut out = capture(false);
        out.schema = Some(schema);
        follow(&mut out, dir.path(), Some(&id), &run, Duration::ZERO)?;
        assert_eq!(out.results, b"2\n");
        Ok(())
    }

    #[test]
    fn schema_socket_never_outputs_a_draft_or_an_interrupted_answer() -> Result<()> {
        let run = Uuid::new_v4().to_string();
        for state in ["completed", "interrupted", "failed"] {
            let (mut writer, reader) = UnixStream::pair()?;
            for kind in ["reply.started", "reply.preview", "reply.finished"] {
                writeln!(
                    writer,
                    "{}",
                    json!({"type":kind,"thread_id":"demo","run_id":run,"state":state,
                    "text":if kind=="reply.finished" && state=="completed" {"null"} else {"PRIVATE"}})
                )?;
            }
            drop(writer);
            let mut out = capture(true);
            out.schema = Some(ReplySchema(json!({"type":"null"})));
            assert_eq!(
                follow_desktop(&mut out, reader, Some("demo"), &run).is_ok(),
                state == "completed"
            );
            let events = String::from_utf8(out.results)?;
            assert!(!events.contains("PRIVATE"));
            assert_eq!(events.lines().count(), 2);
        }
        Ok(())
    }
}
