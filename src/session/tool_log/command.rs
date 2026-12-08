use super::{
    FILTER_BYTES, RESULT_PAGE_BYTES, ROWS, digest_valid, display_result, fingerprint, listed,
    answer_outputs, file_output, matches_name, reference, result_page_range, visible_name, write_export,
};
use crate::{
    directory_watch::Changes,
    store::{Observation, ToolLogSnapshot},
    tool_outcome::ToolOutcome, tool_result,
};
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{
    collections::{HashMap, VecDeque},
    io::{self, Write},
    path::{Path, PathBuf},
};

const USAGE: &str = "用法
  agenticos --tool-log [--thread 識別碼] [--latest-question | --question 訊息索引] [--name 名稱] [--state 狀態]
    [--offset 筆數 | --watch] [--limit 1–250] [--json] [--data-dir 目錄]
  agenticos --tool-log --result 參照 [--thread 識別碼] [--page 頁碼] [--json] [--data-dir 目錄]
  agenticos --tool-log --result 參照 --export-json [--thread 識別碼] [--data-dir 目錄]
  agenticos --tool-log --result 參照 --export-file [--thread 識別碼] [--data-dir 目錄]
  agenticos --tool-log --result 參照 --contains 片段 [--offset 位元組] [--thread 識別碼] [--json] [--data-dir 目錄]
  agenticos --tool-log --outputs 回答索引 [--export-folder] [--thread 識別碼] [--json] [--data-dir 目錄]
  預設查閱目前對話，最新紀錄在前。頁碼從 1 起算。
  --watch 先依時間順序列出最近的紀錄，再持續輸出新增或更新的結果。--limit 只限制初次列出的筆數。
  --watch --json 使用逐行 JSON。按 Ctrl+C 結束追蹤。
  --contains 搜尋結果原文，區分大小寫。使用下一個位元組位置續查。
  --export-file 將已確認的 AgenticFS 寫入內容原樣輸出至標準輸出。
  --export-folder 將指定回答的成果一起儲存至個人報告目錄。
  狀態可用 returned、failed、not_dispatched、outcome_unknown、state_verified。";
const LIST_HEADER: &str = "參照\t工具\t狀態\t耗時（ms）\t紀錄時間（UTC）\t來源";

#[derive(Default)]
struct Options {
    thread: Option<String>,
    latest: bool,
    question: Option<usize>,
    name: Option<String>,
    state: Option<ToolOutcome>,
    offset: Option<usize>,
    limit: Option<usize>,
    result: Option<String>,
    contains: Option<String>,
    page: Option<usize>,
    json: bool,
    watch: bool,
    export: bool,
    export_file: bool,
    outputs: Option<usize>,
    export_folder: bool,
    directory: Option<PathBuf>,
}

impl Options {
    fn parse(mut args: impl Iterator<Item = String>) -> Result<Option<Self>> {
        let mut options = Self::default();
        while let Some(arg) = args.next() {
            let mut value = || args.next().with_context(|| format!("{arg} 缺少參數值"));
            match arg.as_str() {
                "--thread" if options.thread.is_none() => options.thread = Some(value()?),
                "--latest-question" if !options.latest => options.latest = true,
                "--question" if options.question.is_none() => {
                    let index: usize = value()?.parse().context("訊息索引須為正整數")?;
                    ensure!(index > 0, "訊息索引從 1 起算");
                    options.question = Some(index);
                }
                "--name" if options.name.is_none() => {
                    let filter = value()?;
                    ensure!(
                        filter.len() <= FILTER_BYTES && !filter.chars().any(char::is_control),
                        "工具名稱篩選無效"
                    );
                    options.name = Some(filter.trim().to_ascii_lowercase());
                }
                "--state" if options.state.is_none() => {
                    options.state = Some(ToolOutcome::from_status(&value()?).context("工具狀態無效")?);
                }
                "--offset" if options.offset.is_none() => {
                    options.offset = Some(value()?.parse().context("起始位置須為非負整數")?);
                }
                "--limit" if options.limit.is_none() => {
                    let limit = value()?.parse().context("筆數須為整數")?;
                    ensure!((1..=250).contains(&limit), "筆數範圍為 1 至 250");
                    options.limit = Some(limit);
                }
                "--result" if options.result.is_none() => options.result = Some(value()?),
                "--contains" if options.contains.is_none() => options.contains = Some(value()?),
                "--page" if options.page.is_none() => {
                    let page = value()?.parse::<usize>().context("頁碼須為整數")?;
                    options.page = Some(page.checked_sub(1).context("頁碼從 1 起算")?);
                }
                "--json" if !options.json => options.json = true,
                "--watch" if !options.watch => options.watch = true,
                "--export-json" if !options.export => options.export = true,
                "--export-file" if !options.export_file => options.export_file = true,
                "--outputs" if options.outputs.is_none() => {
                    let index: usize = value()?.parse().context("回答索引須為正整數")?;
                    ensure!(index > 0, "回答索引從 1 起算");
                    options.outputs = Some(index);
                }
                "--export-folder" if !options.export_folder => options.export_folder = true,
                "--data-dir" if options.directory.is_none() => {
                    options.directory = Some(value()?.into())
                }
                "--help" | "-h" => return Ok(None),
                _ => bail!("{USAGE}"),
            }
        }
        ensure!(!options.export_folder || options.outputs.is_some(), "匯出資料夾須搭配 --outputs");
        ensure!(
            !options.watch || (options.offset.is_none() && options.outputs.is_none() && options.result.is_none()),
            "--watch 須用於工具清單，不支援 --offset、--outputs 或 --result"
        );
        if options.outputs.is_some() {
            ensure!(
                !options.latest && options.question.is_none() && options.name.is_none()
                    && options.state.is_none() && options.offset.is_none()
                    && options.limit.is_none() && options.result.is_none()
                    && options.contains.is_none() && options.page.is_none()
                    && !options.export && !options.export_file,
                "--outputs 須單獨指定查閱範圍"
            );
        }
        if options.result.is_some() {
            ensure!(
                !options.latest
                    && options.question.is_none()
                    && options.name.is_none()
                    && options.state.is_none()
                    && options.limit.is_none(),
                "--result 須單獨指定查閱範圍"
            );
            ensure!(
                options.contains.is_none() || options.page.is_none(),
                "--contains 與 --page 請擇一"
            );
            ensure!(!(options.export && options.export_file), "匯出格式只能擇一");
            ensure!(
                !(options.export || options.export_file) ||
                    (options.contains.is_none() && options.page.is_none() && !options.json),
                "請單獨匯出完整結果"
            );
            ensure!(
                options.offset.is_none() || options.contains.is_some(),
                "查閱單筆結果時，--offset 須搭配 --contains"
            );
        } else {
            ensure!(!(options.export || options.export_file), "匯出須搭配 --result");
            ensure!(options.page.is_none(), "--page 須搭配 --result");
            ensure!(options.contains.is_none(), "--contains 須搭配 --result");
            ensure!(!options.latest || options.question.is_none(), "請選擇一個提問範圍");
        }
        Ok(Some(options))
    }
}

#[derive(Serialize)]
struct Row<'a> {
    reference: String,
    namespace: Option<&'a str>,
    name: &'a str,
    status: &'static str,
    duration_ms: Option<u32>,
    recorded_at_ms: Option<u64>,
    checkpoint: bool,
    result_available: bool,
    #[serde(skip_serializing_if = "Option::is_none")]
    file_path: Option<String>,
}

impl<'a> Row<'a> {
    fn new(
        reference: String,
        record: &'a Observation,
        status: ToolOutcome,
        checkpoint: bool,
    ) -> Self {
        Self {
            reference,
            namespace: record.namespace(),
            name: visible_name(record),
            status: status.status(),
            duration_ms: record.duration_ms,
            recorded_at_ms: record.recorded_at_ms(),
            checkpoint,
            result_available: !record.result_is_private(),
            file_path: file_output(record).map(|file| file.path),
        }
    }

    fn write_text(&self, out: &mut impl Write) -> io::Result<()> {
        let tool = if self.name.is_empty() {
            "未知工具".to_owned()
        } else {
            self.namespace.map_or_else(
                || self.name.to_owned(),
                |scope| format!("{scope}.{}", self.name),
            )
        };
        let duration = self.duration_ms.map_or_else(|| "—".to_owned(), |ms| ms.to_string());
        let time = self.recorded_at_ms
            .and_then(|ms| i64::try_from(ms).ok())
            .and_then(chrono::DateTime::from_timestamp_millis)
            .map_or_else(|| "—".to_owned(), |time| time.to_rfc3339_opts(chrono::SecondsFormat::Millis, true));
        let source = if self.checkpoint { "檢查點" } else { "紀錄" };
        writeln!(out, "{}\t{tool}\t{}\t{duration}\t{time}\t{source}", self.reference, self.status)
    }
}

fn scoped_runs<'a>(
    snapshot: &'a ToolLogSnapshot,
    thread: &str,
    options: &Options,
) -> Result<Option<Vec<&'a str>>> {
    if let Some(message) = options.question {
        return snapshot.message_runs(thread, message)
            .map(Some)
            .context("這則訊息沒有關聯的工具執行紀錄");
    }
    Ok(options.latest.then(|| snapshot.latest_runs(thread)))
}

fn write_list(
    out: &mut impl Write,
    snapshot: &ToolLogSnapshot,
    thread: &str,
    options: &Options,
) -> Result<()> {
    let runs = scoped_runs(snapshot, thread, options)?;
    let offset = options.offset.unwrap_or(0);
    let limit = options.limit.unwrap_or(ROWS);
    let query = options.name.as_deref().unwrap_or("");
    let observations = snapshot
        .checkpoint
        .iter()
        .rev()
        .map(|record| (None, record))
        .chain(
            snapshot
                .observations
                .iter()
                .enumerate()
                .rev()
                .map(|(i, record)| (Some(i), record)),
        );
    let mut total = 0usize;
    let mut entries = Vec::with_capacity(limit);
    for (index, record) in observations {
        if !listed(record, thread)
            || runs
                .as_ref()
                .is_some_and(|runs| !runs.contains(&record.run.as_str()))
            || !matches_name(record, query)
        {
            continue;
        }
        let in_page = total >= offset && total - offset < limit;
        if in_page || options.state.is_some() {
            let outcome = ToolOutcome::of(record);
            if options.state.is_some_and(|state| state != outcome) {
                continue;
            }
            if in_page {
                let id = index.map_or_else(
                    || format!("p:{}", fingerprint(record)),
                    |i| reference(i, record),
                );
                entries.push(Row::new(id, record, outcome, index.is_none()));
            }
        }
        total += 1;
    }
    if options.json {
        #[derive(Serialize)]
        struct Listing<'a> {
            thread_id: &'a str,
            #[serde(skip_serializing_if = "Option::is_none")]
            message_index: Option<usize>,
            offset: usize,
            limit: usize,
            total: usize,
            entries: Vec<Row<'a>>,
        }
        serde_json::to_writer(
            &mut *out,
            &Listing {
                thread_id: thread,
                message_index: options.question,
                offset,
                limit,
                total,
                entries,
            },
        )?;
        writeln!(out)?;
    } else {
        writeln!(out, "{LIST_HEADER}")?;
        for row in entries {
            row.write_text(out)?;
        }
    }
    Ok(())
}

#[derive(Serialize)]
#[serde(rename_all = "lowercase")]
enum WatchEvent {
    Existing,
    Recorded,
    Updated,
}

fn write_event(out: &mut impl Write, options: &Options, thread: &str, event: WatchEvent, row: Row<'_>) -> Result<()> {
    if options.json {
        #[derive(Serialize)]
        struct Update<'a> {
            event: WatchEvent,
            thread_id: &'a str,
            #[serde(skip_serializing_if = "Option::is_none")]
            message_index: Option<usize>,
            #[serde(flatten)]
            row: Row<'a>,
        }
        serde_json::to_writer(&mut *out, &Update {
            event, thread_id: thread, message_index: options.question, row,
        })?;
        writeln!(out)?;
    } else {
        let label = match event {
            WatchEvent::Existing => "現有",
            WatchEvent::Recorded => "新增",
            WatchEvent::Updated => "更新",
        };
        write!(out, "{label}\t")?;
        row.write_text(out)?;
    }
    Ok(())
}

#[derive(PartialEq, Eq)]
struct WatchEntry {
    status: ToolOutcome,
    duration_ms: Option<u32>,
    recorded_at_ms: Option<u64>,
    checkpoint: bool,
}

fn watch_updates(
    out: &mut impl Write,
    snapshot: &ToolLogSnapshot,
    thread: &str,
    options: &Options,
    previous: &mut Option<HashMap<String, WatchEntry>>,
) -> Result<()> {
    ensure!(snapshot.has_thread(thread), "追蹤的對話已移除");
    let runs = scoped_runs(snapshot, thread, options)?;
    let limit = options.limit.unwrap_or(ROWS);
    let query = options.name.as_deref().unwrap_or("");
    let mut history = VecDeque::new();
    let mut current = HashMap::new();
    let observations = snapshot.observations.iter().map(|record| (false, record))
        .chain(snapshot.checkpoint.iter().map(|record| (true, record)));
    for (checkpoint, record) in observations {
        if !listed(record, thread)
            || runs.as_ref().is_some_and(|runs| !runs.contains(&record.run.as_str()))
            || !matches_name(record, query)
        {
            continue;
        }
        let id = fingerprint(record);
        let status = ToolOutcome::of(record);
        let entry = WatchEntry {
            status, duration_ms: record.duration_ms,
            recorded_at_ms: record.recorded_at_ms(), checkpoint,
        };
        if options.state.is_none_or(|wanted| wanted == status) {
            let row = || Row::new(format!("p:{id}"), record, status, checkpoint);
            if let Some(previous) = previous.as_ref() {
                match previous.get(&id) {
                    Some(before) if before == &entry => (),
                    Some(_) => write_event(out, options, thread, WatchEvent::Updated, row())?,
                    None => write_event(out, options, thread, WatchEvent::Recorded, row())?,
                }
            } else {
                if history.len() == limit {
                    history.pop_front();
                }
                history.push_back(row());
            }
        }
        current.insert(id, entry);
    }
    for row in history {
        write_event(out, options, thread, WatchEvent::Existing, row)?;
    }
    *previous = Some(current);
    out.flush()?;
    Ok(())
}

fn watch_log(out: &mut impl Write, directory: &Path, options: &Options) -> Result<()> {
    // 訂閱先於初次讀取。合併檢查點時，已排入的通知會喚醒下一次查閱。
    let mut watch = Changes::new(directory)?;
    let (initial, mut revision) = loop {
        if let Some(reading) = ToolLogSnapshot::read_with_revision(directory)? {
            break reading;
        }
        watch.wait(ToolLogSnapshot::changed_file)?;
    };
    let thread = options.thread.as_deref().unwrap_or(&initial.current).to_owned();
    ensure!(initial.has_thread(&thread), "找不到對話");
    if !options.json {
        writeln!(out, "事件\t{LIST_HEADER}")?;
    }
    let mut previous = None;
    watch_updates(out, &initial, &thread, options, &mut previous)?;
    drop(initial);
    loop {
        watch.wait(ToolLogSnapshot::changed_file)?;
        if !revision.unchanged()?
            && let Some((snapshot, updated)) = ToolLogSnapshot::read_with_revision(directory)?
        {
            watch_updates(out, &snapshot, &thread, options, &mut previous)?;
            revision = updated;
        }
    }
}

fn lookup<'a>(snapshot: &'a ToolLogSnapshot, thread: &str, id: &str) -> Option<&'a Observation> {
    if let Some(history) = id.strip_prefix("history:") {
        let (run, call) = history.split_once(':')?;
        return snapshot
            .checkpoint
            .iter()
            .rev()
            .chain(snapshot.observations.iter().rev())
            .find(|record| listed(record, thread) && record.run == run && record.call == call);
    }
    let (index, digest) = id.split_once(':')?;
    if !digest_valid(digest) {
        return None;
    }
    if index == "p" {
        // 已合併的檢查點仍可用同一個參照查閱。
        return snapshot
            .checkpoint
            .iter()
            .chain(&snapshot.observations)
            .rev()
            .find(|record| listed(record, thread) && fingerprint(record) == digest);
    }
    let index = index.parse::<usize>().ok()?;
    snapshot
        .observations
        .get(index)
        .filter(|record| listed(record, thread) && reference(index, record) == id)
}

fn write_result(
    out: &mut impl Write,
    snapshot: &ToolLogSnapshot,
    thread: &str,
    id: &str,
    options: &Options,
) -> Result<()> {
    let record = lookup(snapshot, thread, id).context("找不到這筆工具紀錄")?;
    ensure!(
        !record.result_is_private(),
        "憑證金庫紀錄只顯示工具狀態與耗時"
    );
    if options.export {
        return write_export(out, record, id);
    }
    if options.export_file {
        let file = file_output(record).context("這筆工具紀錄沒有已確認的檔案內容")?;
        out.write_all(file.content.as_bytes())?;
        return Ok(());
    }
    if let Some(query) = &options.contains {
        let matches = tool_result::search(&record.result, query, options.offset.unwrap_or(0))?;
        return write_search(out, id, matches, options.json);
    }
    let pages = record.result.len().div_ceil(RESULT_PAGE_BYTES).max(1);
    let body = if let Some(page) = options.page {
        ensure!(page < pages, "頁碼超出工具結果範圍");
        &record.result[result_page_range(&record.result, page)]
    } else {
        &record.result
    };
    let text: String = body.chars().map(display_result).collect();
    if options.json {
        #[derive(Serialize)]
        struct ResultView<'a> {
            reference: &'a str,
            page: Option<usize>,
            pages: usize,
            output: &'a str,
        }
        serde_json::to_writer(
            &mut *out,
            &ResultView {
                reference: id,
                page: options.page.map(|page| page + 1),
                pages,
                output: &text,
            },
        )?;
        writeln!(out)?;
    } else {
        write!(out, "{text}")?;
        if !text.ends_with('\n') {
            writeln!(out)?;
        }
    }
    Ok(())
}

fn write_search(
    out: &mut impl Write,
    reference: &str,
    mut page: tool_result::MatchPage<'_>,
    json: bool,
) -> Result<()> {
    if json {
        #[derive(Serialize)]
        struct SearchView<'a> {
            reference: &'a str,
            #[serde(flatten)]
            page: tool_result::MatchPage<'a>,
        }
        for hit in &mut page.matches {
            hit.excerpt = hit
                .excerpt
                .chars()
                .map(display_result)
                .collect::<String>()
                .into();
        }
        serde_json::to_writer(&mut *out, &SearchView { reference, page })?;
        writeln!(out)?;
    } else {
        writeln!(out, "命中起點\t命中終點\t片段起點\t附近原文")?;
        for hit in page.matches {
            let excerpt: String = hit.excerpt.chars().map(display_result)
                .map(|c| if c == '\n' { ' ' } else { c })
                .collect();
            writeln!(
                out,
                "{}\t{}\t{}\t{excerpt}",
                hit.offset, hit.end_offset, hit.excerpt_offset
            )?;
        }
        if let Some(next) = page.next_offset {
            writeln!(out, "下一個位元組位置\t{next}")?;
        }
    }
    Ok(())
}

fn write_outputs(
    out: &mut impl Write, snapshot: &ToolLogSnapshot, thread: &str, answer: usize, options: &Options,
) -> Result<()> {
    let runs = snapshot.answer_runs(thread, answer).context("找不到這則回答的產出紀錄")?;
    let files = answer_outputs(&snapshot.observations, thread, runs);
    if options.export_folder {
        #[cfg(target_os = "linux")]
        {
            use crate::plans::report::{export_guest_folder, guest_folder_data};
            let data = guest_folder_data(files.map(|(_, _, file)| file))?;
            let path = export_guest_folder(&data, &std::sync::atomic::AtomicBool::new(false))?;
            if options.json {
                serde_json::to_writer(&mut *out, &serde_json::json!({"answer": answer, "folder": path}))?;
                writeln!(out)?;
            } else {
                writeln!(out, "{path}")?;
            }
            return Ok(());
        }
        #[cfg(not(target_os = "linux"))]
        bail!("成果資料夾匯出須在 AgenticOS 執行");
    }
    if options.json {
        #[derive(Serialize)]
        struct Entry {
            path: String,
            reference: String,
            bytes: usize,
        }
        #[derive(Serialize)]
        struct Outputs {
            answer: usize,
            files: Vec<Entry>,
        }
        let files = files.map(|(index, record, file)| Entry {
            path: file.path,
            reference: reference(index, record),
            bytes: file.content.len(),
        }).collect();
        serde_json::to_writer(&mut *out, &Outputs { answer, files })?;
        writeln!(out)?;
    } else {
        for (index, record, file) in files {
            writeln!(out, "{}\t{}", reference(index, record), file.path)?;
        }
    }
    Ok(())
}

pub fn cli(args: impl Iterator<Item = String>) -> Result<()> {
    let Some(options) = Options::parse(args)? else {
        println!("{USAGE}");
        return Ok(());
    };
    let directory = options.directory.as_ref().map_or_else(
        super::super::conversation_export::default_data_directory,
        |path| Ok(path.clone()),
    )?;
    let mut out = io::BufWriter::new(io::stdout().lock());
    if options.watch {
        return match watch_log(&mut out, &directory, &options) {
            Err(error) if error.downcast_ref::<io::Error>().is_some_and(|error| error.kind() == io::ErrorKind::BrokenPipe) => Ok(()),
            result => result,
        };
    }
    let snapshot = ToolLogSnapshot::read(&directory)?;
    let thread = options.thread.as_deref().unwrap_or(&snapshot.current);
    ensure!(snapshot.has_thread(thread), "找不到對話");
    if let Some(id) = &options.result {
        write_result(&mut out, &snapshot, thread, id, &options)?;
    } else if let Some(answer) = options.outputs {
        write_outputs(&mut out, &snapshot, thread, answer, &options)?;
    } else {
        write_list(&mut out, &snapshot, thread, &options)?;
    }
    out.flush()?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::store::{Message, Store, seed_large_snapshot};
    use serde_json::{Value, json};

    fn record(thread: &str, run: &str, name: &str, result: String) -> Observation {
        Observation {
            thread: thread.into(),
            run: run.into(),
            call: format!("call_{name}"),
            name: name.into(),
            arguments: "cli private test argument".into(),
            result,
            duration_ms: Some(42),
            recorded_at_ms: Some(1_700_000_000_125),
            guest_outcome: None,
            not_dispatched: false,
        }
    }

    fn list(snapshot: &ToolLogSnapshot, thread: &str, mut options: Options) -> Result<Value> {
        options.json = true;
        let mut out = Vec::new();
        write_list(&mut out, snapshot, thread, &options)?;
        Ok(serde_json::from_slice(&out)?)
    }

    #[test]
    fn export_keeps_all_output_and_rejects_private_or_other_thread_results() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let thread = store.desktop.current.clone();
        let output = "工具結果\t\u{0}\n".repeat(1024);
        store.append_observations([
            record(&thread, "run", "disk_latency", output.clone()),
            record(&thread, "run", "vault_check", "私密資料".into()),
            record("other-thread", "run", "another", "其他對話".into()),
        ])?;
        let snapshot = ToolLogSnapshot::read(dir.path())?;
        let options = Options { export: true, ..Options::default() };
        let mut bytes = Vec::new();
        write_result(&mut bytes, &snapshot, &thread, "history:run:call_disk_latency", &options)?;
        let value: Value = serde_json::from_slice(&bytes)?;
        assert_eq!(value["schema_version"], 1);
        assert_eq!(value["thread_id"], thread);
        assert_eq!(value["namespace"], "cli");
        assert_eq!(value["duration_ms"], 42);
        assert_eq!(value["recorded_at_ms"], 1_700_000_000_125u64);
        assert_eq!(value["output"], output);
        assert!(!String::from_utf8(bytes)?.contains("private test argument"));
        let rows = list(&snapshot, &thread, Options::default())?;
        assert!(rows["entries"][0]["recorded_at_ms"].is_null());
        assert_eq!(rows["entries"][1]["recorded_at_ms"], 1_700_000_000_125u64);
        let mut table = Vec::new();
        write_list(&mut table, &snapshot, &thread, &Options::default())?;
        assert!(String::from_utf8(table)?.contains("2023-11-14T22:13:20.125Z"));
        for selected in ["history:run:call_vault_check", "history:run:call_another"] {
            assert!(write_result(&mut Vec::new(), &snapshot, &thread, selected, &options).is_err());
        }
        let invalid = ["--result", "anything", "--export-json", "--page", "1"];
        assert!(Options::parse(invalid.into_iter().map(str::to_owned)).is_err());
        Ok(())
    }

    #[test]
    fn export_file_reads_only_confirmed_writes_from_the_selected_conversation() -> Result<()> {
        use crate::store::GuestOutcome;
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let thread = store.desktop.current.clone();
        store.update(|desktop| { desktop.advanced_home = true; Ok(()) })?;
        let text = "測試\t摘要\r\n沒有尾端換行";
        let write = |name: &str, path: &str, body: &str, result: Value| {
            let mut observation = record(&thread, "run", "write", result.to_string());
            observation.call = name.into();
            observation.arguments = format!("system {}", json!({"path":path,"content":body}));
            observation
        };
        let ok = json!({"command":"write","stdout":""});
        let mut unresolved = write("unknown", "/unknown.md", "未知", ok.clone());
        unresolved.guest_outcome = Some(GuestOutcome::Unconfirmed);
        let mut recovered = write("verified", "/verified.md", "已核對", json!({
            "execution_state":"state_verified", "path":"/verified.md", "dispatched":false
        }));
        recovered.guest_outcome = Some(GuestOutcome::Verified);
        let mut skipped = write("skipped", "/skipped.md", "未執行", ok.clone());
        skipped.not_dispatched = true;
        let mut other = write("another", "/else.md", "其他對話", ok.clone());
        other.thread = "other-thread".into();
        store.append_observations([
            write("original", "/reports/結果.md", text, ok.clone()),
            write("empty", "/empty", "", ok.clone()),
            write("traversal", "/../報告.md", "無效路徑", ok),
            write("failed", "/failed.md", "寫入失敗", json!({"error":"disk_io_error"})),
            unresolved, recovered, skipped, other,
        ])?;
        let snapshot = ToolLogSnapshot::read(dir.path())?;
        let options = Options { export_file: true, ..Default::default() };
        for (id, contents) in [("original", text), ("verified", "已核對"), ("empty", "")] {
            let mut out = Vec::new();
            write_result(&mut out, &snapshot, &thread, &format!("history:run:{id}"), &options)?;
            assert_eq!(out, contents.as_bytes());
        }
        for id in ["unknown", "skipped", "failed", "another", "traversal"] {
            let mut out = Vec::new();
            assert!(write_result(&mut out, &snapshot, &thread, &format!("history:run:{id}"), &options).is_err());
            assert!(out.is_empty());
        }
        let rows = list(&snapshot, &thread, Options::default())?;
        let entries = rows["entries"].as_array().unwrap();
        assert_eq!(entries.iter().filter_map(|row| row["file_path"].as_str()).collect::<Vec<_>>(),
                   ["/verified.md", "/empty", "/reports/結果.md"]);
        assert!(!rows.to_string().contains("沒有尾端換行"));
        let selected = entries.last().unwrap()["reference"].as_str().unwrap();
        let request = format!("d\t1\t0\t{thread}\t{selected}");
        let page = super::super::page(&store.desktop, &request).unwrap();
        assert!(page.contains("\tr\n"));
        let nonce = super::super::FILE_EXPORT | 1;
        let request = format!("d\t{nonce}\t0\t{thread}\t{selected}");
        let page = super::super::page(&store.desktop, &request).unwrap();
        assert!(page.contains(if cfg!(target_os="linux") { "\ta\n" } else { "\tr\n" }));
        for args in [vec!["--export-file"], vec!["--result", "ref", "--export-file", "--export-json"],
                     vec!["--result", "ref", "--export-file", "--page", "1"]] {
            assert!(Options::parse(args.into_iter().map(str::to_owned)).is_err());
        }
        Ok(())
    }

    #[test]
    fn outputs_only_list_latest_confirmed_files_for_a_saved_answer() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let thread = store.desktop.current.clone();
        let question = || Message { role: "user".into(), content: "整理報告".into() };
        let write = |run: &str, call: &str, path: &str, content: &str, ok: bool| {
            let result = if ok { json!({"command":"write","stdout":""}) } else { json!({"error":"io"}) };
            let mut entry = record(&thread, run, "write", result.to_string());
            entry.call = call.into();
            entry.arguments = format!("system {}", json!({"path":path,"content":content}));
            entry
        };
        let saved = store.begin_reply(thread.clone(), question())?;
        store.append_observations([
            write(&saved.run, "old", "/結果/摘要.md", "舊稿", true),
            write(&saved.run, "latest", "/結果/摘要.md", "原始內容\t\r\n", true),
            write(&saved.run, "failure", "/結果/摘要.md", "未完成", false),
            write(&saved.run, "empty", "/附檔/空.txt", "", true),
        ])?;
        store.finish_reply(saved, "已完成".into())?;
        let other = store.begin_reply(thread.clone(), question())?;
        store.append_observations([write(&other.run, "foreign", "/其他.md", "其他提問", true)])?;
        let snapshot = ToolLogSnapshot::read(dir.path())?;
        let args = ["--outputs", "2", "--json"].into_iter().map(str::to_owned);
        let options = Options::parse(args)?.unwrap();
        let mut out = Vec::new();
        write_outputs(&mut out, &snapshot, &thread, 2, &options)?;
        let report: Value = serde_json::from_slice(&out)?;
        let files = report["files"].as_array().unwrap();
        assert_eq!(files.len(), 2);
        assert_eq!(files[0]["path"], "/附檔/空.txt");
        assert_eq!(files[0]["bytes"], 0);
        assert_eq!(files[1]["path"], "/結果/摘要.md");
        assert_eq!(files[1]["bytes"], "原始內容\t\r\n".len());
        assert!(files[1]["reference"].as_str().unwrap().starts_with("1:"));
        assert!(!String::from_utf8(out)?.contains("原始內容"));
        assert!(write_outputs(&mut Vec::new(), &snapshot, &thread, 1, &options).is_err());
        assert!(write_outputs(&mut Vec::new(), &snapshot, &thread, 3, &options).is_err());
        for args in [
            vec!["--export-folder"],
            vec!["--outputs", "0"],
            vec!["--outputs", "2", "--result", "ref"],
            vec!["--outputs", "2", "--question", "2"],
        ] {
            assert!(Options::parse(args.into_iter().map(str::to_owned)).is_err());
        }
        Ok(())
    }

    #[test]
    fn message_tool_log_includes_only_the_selected_question_and_its_checkpoint() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let thread = store.desktop.current.clone();
        let question = |content: &str| Message { role: "user".into(), content: content.into() };
        let first = store.begin_reply(thread.clone(), question("第一次"))?;
        store.append_observations([record(&thread,&first.run,"earlier","{}".into())])?;
        store.finish_reply(first,"完成".into())?;
        let stopped = store.begin_reply(thread.clone(), question("接續這題"))?;
        store.append_observations([record(&thread,&stopped.run,"unfinished","{}".into())])?;
        store.recover_reply()?;
        let retry = store.begin_reply_resume(&thread,&stopped.run)?.unwrap();
        let sample = record(&thread,&retry.run,"retry","{}".into());
        store.checkpoint_reply_tools(&[&sample])?;
        let snapshot = ToolLogSnapshot::read(dir.path())?;
        let opts = |index| Options { question: Some(index), ..Default::default() };
        let first_page = list(&snapshot,&thread,opts(2))?;
        assert_eq!(first_page["message_index"],2);
        assert_eq!(first_page["total"],1);
        assert_eq!(first_page["entries"][0]["name"],"earlier");
        let second_page = list(&snapshot,&thread,opts(3))?;
        assert_eq!(second_page["total"],2);
        assert_eq!(second_page["entries"][0]["name"],"retry");
        assert_eq!(second_page["entries"][0]["checkpoint"],true);
        assert_eq!(second_page["entries"][1]["name"],"unfinished");
        assert!(list(&snapshot,&thread,opts(4)).is_err());

        store.recover_reply()?;
        let next = store.begin_reply_resume(&thread,&retry.run)?.unwrap();
        store.finish_reply(next,"完成".into())?;
        let branch = store.update(|d| {
            d.branch_thread(&thread,2,"分支".into())?;
            Ok(d.current.clone())
        })?;
        let snapshot = ToolLogSnapshot::read(dir.path())?;
        let committed = list(&snapshot,&thread,opts(4))?;
        assert_eq!(committed["total"],2);
        assert_eq!(committed["entries"][0]["checkpoint"],false);
        assert!(list(&snapshot,&branch,opts(2)).is_err());
        for args in [["--question","0","--json"],["--question","1","--latest-question"]] {
            assert!(Options::parse(args.into_iter().map(str::to_owned)).is_err());
        }
        Ok(())
    }

    #[test]
    fn tool_log_reads_completed_samples_during_a_reply_and_after_merging() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        seed_large_snapshot(&mut store)?;
        let thread = store.desktop.current.clone();
        let other = store.update(|d| {
            d.new_thread();
            Ok(std::mem::replace(&mut d.current, thread.clone()))
        })?;
        let question = |text: &str| Message {
            role: "user".into(),
            content: text.into(),
        };
        let previous = store.begin_reply(thread.clone(), question("較早的提問"))?;
        let old_sample = record(&thread, &previous.run, "old_sample", "{}".into());
        store.append_observations([old_sample])?;
        store.finish_reply(previous, "完成".into())?;

        let pending = store.begin_reply(thread.clone(), question("測試新取樣"))?;
        let finished = record(
            &thread,
            &pending.run,
            "disk_latency",
            json!({"exit_code": 2}).to_string(),
        );
        let mut output = "測".repeat(1365);
        output.push_str("再查閱\t結果");
        let sample = record(&thread, &pending.run, "process_io", output);
        let vault = record(
            &thread,
            &pending.run,
            "vault_check",
            "驗證用私密資料".into(),
        );
        let foreign = record(&other, &pending.run, "other_probe", "{}".into());
        store.append_observations([finished.clone(), vault])?;
        store.checkpoint_reply_tools(&[&finished, &sample, &sample, &foreign])?;

        let snapshot = ToolLogSnapshot::read(dir.path())?;
        let latest = list(
            &snapshot,
            &thread,
            Options {
                latest: true,
                ..Default::default()
            },
        )?;
        assert_eq!(latest["total"], 3);
        assert_eq!(latest["entries"][0]["name"], "process_io");
        assert_eq!(latest["entries"][0]["checkpoint"], true);
        assert_eq!(latest["entries"][1]["name"], "vault_check");
        assert_eq!(latest["entries"][1]["result_available"], false);
        assert_eq!(latest["entries"][2]["status"], "failed");
        assert_eq!(list(&snapshot, &other, Options::default())?["total"], 0);
        let id = latest["entries"][0]["reference"].as_str().unwrap();
        let private = latest["entries"][1]["reference"].as_str().unwrap();
        assert!(id.starts_with("p:") && lookup(&snapshot, &other, id).is_none());
        let mut out = Vec::new();
        assert!(write_result(&mut out, &snapshot, &thread, private, &Options::default()).is_err());
        assert!(out.is_empty());
        write_result(
            &mut out,
            &snapshot,
            &thread,
            id,
            &Options {
                page: Some(1),
                ..Default::default()
            },
        )?;
        assert_eq!(String::from_utf8(out)?, "再查閱 結果\n");
        let filtered = list(
            &snapshot,
            &thread,
            Options {
                name: Some("cli.disk".into()),
                state: Some(ToolOutcome::Failed),
                ..Default::default()
            },
        )?;
        assert_eq!(filtered["total"], 1);
        assert_eq!(filtered["entries"][0]["name"], "disk_latency");
        assert_eq!(filtered["entries"][0]["checkpoint"], false);
        assert!(!filtered.to_string().contains("private test argument"));

        store.append_observations([sample.clone()])?;
        store.finish_reply(pending, "已完成".into())?;
        let committed = ToolLogSnapshot::read(dir.path())?;
        assert!(committed.checkpoint.is_empty());
        assert_eq!(
            lookup(&committed, &thread, id).unwrap().result,
            sample.result
        );
        let archived = list(
            &committed,
            &thread,
            Options {
                latest: true,
                limit: Some(1),
                ..Default::default()
            },
        )?;
        assert_eq!(archived["total"], 3);
        assert_eq!(archived["entries"].as_array().unwrap().len(), 1);
        let selected = archived["entries"][0]["reference"].as_str().unwrap();
        assert_eq!(
            lookup(&committed, &thread, selected).unwrap().call,
            sample.call
        );
        assert!(lookup(&committed, &other, selected).is_none());
        Ok(())
    }
}
