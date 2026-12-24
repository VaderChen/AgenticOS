use super::{
    FILTER_BYTES, RESULT_PAGE_BYTES, ROWS, digest_valid, display_result, listed,
    AuditFilter, AuditScope, answer_outputs, file_output, matches_name, reference, result_page_range,
    visible_name, write_audit, write_export,
};
use crate::{
    files::directory_watch::Changes,
    store::{Observation, ToolLogSnapshot},
    tool_outcome::{Review, ToolOutcome}, tool_result,
};
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{
    collections::{HashMap, VecDeque},
    io::{self, Write},
    path::{Path, PathBuf},
    time::{Duration, Instant},
};

const USAGE: &str = "用法
  agenticos --tool-log [--thread 識別碼] [--latest-question | --question 訊息索引] [--name 名稱] [--state 狀態] [--unresolved | --recovered]
    [--contains 片段] [--pointer JSON位置 [--equals JSON值 | --where 條件] [--source result|stdout]]
    [--offset 筆數 | --watch] [--limit 1–250] [--json] [--data-dir 目錄]
  agenticos --tool-log --result 參照 [--thread 識別碼] [--page 頁碼] [--json] [--data-dir 目錄]
  agenticos --tool-log --result 參照 --transform 步驟 [--thread 識別碼] [--json] [--data-dir 目錄]
  agenticos --tool-log --result 參照 --export-json [--thread 識別碼] [--data-dir 目錄]
  agenticos --tool-log --result 參照 --export-file [--thread 識別碼] [--data-dir 目錄]
  agenticos --tool-log --field-stats --pointer JSON位置 [--source result|stdout] [--where 條件] [清單篩選條件]
  agenticos --tool-log --profile-json [--rank-by duration|failures|calls|p95] [清單篩選條件，預設依累計耗時排名]
  agenticos --tool-log --summary-json [清單篩選條件，無須分頁]
  agenticos --tool-log --audit-json [--thread 識別碼] [--latest-question | --question 訊息索引]
    [--name 名稱] [--state 狀態] [--contains 片段] [--data-dir 目錄]
    [--pointer JSON位置 [--equals JSON值 | --where 條件] [--source result|stdout]]
  agenticos --tool-log --result 參照 --contains 片段 [--offset 位元組|end|before:位元組] [--thread 識別碼] [--json] [--data-dir 目錄]
  agenticos --tool-log --result 參照 --pointer JSON位置 [--page 頁碼] [--source result|stdout] [--thread 識別碼] [--json] [--data-dir 目錄]
  agenticos --tool-log --result 目前參照 --compare 基準參照 [--pointer JSON位置] [--key 每筆識別欄位路徑或路徑陣列] [--source result|stdout]
    [--offset 差異筆數] [--thread 識別碼] [--json] [--data-dir 目錄]
  agenticos --tool-log --outputs 回答索引 [--export-folder] [--thread 識別碼] [--json] [--data-dir 目錄]
  預設查閱目前對話，最新紀錄在前。頁碼從 1 起算。
  --watch 先列出最近的紀錄，再持續輸出工具的派送與結果。--limit 只限制初次列出的筆數。
  --watch --json 使用逐行 JSON。按 Ctrl+C 結束追蹤。
  --contains 搜尋結果原文，區分大小寫。清單的 --offset 是筆數，搭配 --result 時是位元組位置。
  指定 --offset end 從最後一筆往前搜尋。續查請將 next_offset 原樣傳給 --offset。
  --pointer 查工具結果中的 JSON 值。預設查原始結果，--source stdout 查標準輸出中的 JSON。
  清單使用 --pointer 時會篩選含該欄位的結果。--equals 比對 JSON 原有型別及值。
  --where '>=80' 依數字篩選，支援 >、>=、<、<=。'!=false' 比對同型別純量不相等，'~\"timeout\"' 搜尋字串片段。
  --export-file 將已確認的 AgenticFS 寫入內容原樣輸出至標準輸出。
  --export-folder 將指定回答的成果一起儲存至個人報告目錄。
  --audit-json 依紀錄順序匯出篩選範圍的執行狀態與查閱參照。
  --recovered 配合 --latest-question 或 --question，列出解除問題的回覆。同一操作若再次失敗，須重新確認。
  --unresolved 配合 --latest-question 或 --question，僅列出重試後仍待確認、失敗或中斷未派送的操作。
  狀態可用 running、returned、failed、not_dispatched、outcome_unknown、state_verified。";
const LIST_HEADER: &str = "參照\t工具\t狀態\t耗時（ms）\t紀錄時間（UTC）\t來源";

#[derive(Clone, Copy, PartialEq, Eq)]
enum LogStatus {
    Running,
    Outcome(ToolOutcome),
}

impl LogStatus {
    fn status(self) -> &'static str {
        match self {
            Self::Running => "running",
            Self::Outcome(outcome) => outcome.status(),
        }
    }
}

#[derive(Default)]
struct Options {
    thread: Option<String>,
    latest: bool,
    review: Option<Review>,
    question: Option<usize>,
    name: Option<String>,
    state: Option<LogStatus>,
    offset: Option<usize>,
    reverse: Option<tool_result::SearchOffset>,
    limit: Option<usize>,
    result: Option<String>,
    compare: Option<String>,
    key: Option<String>,
    transform: Option<String>,
    contains: Option<String>,
    pointer: Option<String>,
    equals: Option<String>,
    source: Option<tool_result::FieldSource>,
    page: Option<usize>,
    json: bool,
    watch: bool,
    export: bool,
    export_file: bool,
    audit: bool,
    summary: bool,
    profile: bool,
    rank_by: Option<crate::tool_profile::Rank>,
    field_stats: bool,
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
                    let state = value()?;
                    options.state = Some(if state == "running" {
                        LogStatus::Running
                    } else {
                        LogStatus::Outcome(ToolOutcome::from_status(&state).context("工具狀態無效")?)
                    });
                }
                "--offset" if options.offset.is_none() && options.reverse.is_none() => {
                    match value()?.parse()? {
                        tool_result::SearchOffset::Forward(n) => options.offset = Some(n),
                        cursor => options.reverse = Some(cursor),
                    }
                }
                "--limit" if options.limit.is_none() => {
                    let limit = value()?.parse().context("筆數須為整數")?;
                    ensure!((1..=250).contains(&limit), "筆數範圍為 1 至 250");
                    options.limit = Some(limit);
                }
                "--result" if options.result.is_none() => options.result = Some(value()?),
                "--transform" if options.transform.is_none() => options.transform = Some(value()?),
                "--key" if options.key.is_none() => options.key = Some(value()?),
                "--compare" if options.compare.is_none() => options.compare = Some(value()?),
                "--contains" if options.contains.is_none() => options.contains = Some(value()?),
                "--pointer" if options.pointer.is_none() => {
                    let pointer = value()?;
                    tool_result::validate_pointer(&pointer)?;
                    options.pointer = Some(pointer);
                }
                "--equals" | "--where" if options.equals.is_none() => options.equals = Some(value()?),
                "--source" if options.source.is_none() => options.source = Some(value()?.parse()?),
                "--page" if options.page.is_none() => {
                    let page = value()?.parse::<usize>().context("頁碼須為整數")?;
                    options.page = Some(page.checked_sub(1).context("頁碼從 1 起算")?);
                }
                "--json" if !options.json => options.json = true,
                "--watch" if !options.watch => options.watch = true,
                "--export-json" if !options.export => options.export = true,
                "--export-file" if !options.export_file => options.export_file = true,
                "--field-stats" if !options.summary => {
                    options.summary = true;
                    options.field_stats = true;
                }
                "--unresolved" if options.review.is_none() => options.review = Some(Review::Unresolved),
                "--recovered" if options.review.is_none() => options.review = Some(Review::Recovered),
                "--rank-by" if options.rank_by.is_none() => {
                    options.rank_by = Some(crate::tool_profile::Rank::parse(&value()?)?);
                }
                "--profile-json" if !options.summary => {
                    options.summary = true;
                    options.profile = true;
                }
                "--summary-json" if !options.summary => options.summary = true,
                "--audit-json" if !options.audit => options.audit = true,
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
        ensure!(options.rank_by.is_none() || options.profile, "--rank-by 須搭配 --profile-json");
        ensure!(options.review.is_none() || ((options.latest || options.question.is_some())
            && !options.watch && !options.audit && options.result.is_none() && options.outputs.is_none()
            && options.state != Some(LogStatus::Running)),
            "--unresolved 或 --recovered 僅適用於指定提問的清單或摘要，不含執行中紀錄");
        ensure!(!options.field_stats || options.pointer.is_some(), "數值統計須指定 --pointer");
        ensure!(
            !options.summary || (!options.audit && !options.watch && options.offset.is_none()
                && options.limit.is_none() && options.result.is_none() && options.outputs.is_none()
                && !options.json),
            "工具摘要僅支援清單篩選，無須分頁或指定其他輸出模式"
        );
        ensure!(
            options.reverse.is_none() || (options.result.is_some() && options.contains.is_some()),
            "反向搜尋須搭配 --result 和 --contains"
        );
        ensure!(
            options.equals.is_none() || (options.pointer.is_some() && options.result.is_none()),
            "--equals 或 --where 須搭配工具清單的 --pointer"
        );
        ensure!(
            options.source.is_none() || options.pointer.is_some() || options.compare.is_some(),
            "--source 須搭配 --pointer 或 --compare"
        );
        ensure!(options.transform.is_none() || (options.result.is_some()
            && options.compare.is_none() && options.contains.is_none() && options.page.is_none()
            && options.pointer.is_none() && !options.export && !options.export_file),
            "--transform 須搭配 --result 單獨使用");
        ensure!(options.key.is_none() || options.compare.is_some(), "--key 須搭配 --compare");
        ensure!(options.compare.is_none() || (options.result.is_some() && options.contains.is_none()
            && options.page.is_none() && !options.export && !options.export_file),
            "--compare 須搭配 --result，可選擇 JSON 路徑與差異起始位置");
        ensure!(!options.export_folder || options.outputs.is_some(), "匯出資料夾須搭配 --outputs");
        ensure!(
            !options.audit || options.state != Some(LogStatus::Running),
            "執行中的工具可用工具清單或 --watch 查詢"
        );
        ensure!(
            !options.audit || (!options.watch && options.offset.is_none() && options.limit.is_none()
                && options.result.is_none() && options.outputs.is_none() && !options.json),
            "工具稽核報告須使用單一範圍與篩選，無須分頁"
        );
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
                    && options.pointer.is_none()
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
            ensure!(
                options.pointer.is_none() ||
                    (options.contains.is_none() && !options.export && !options.export_file),
                "--pointer 須單獨使用於 JSON 欄位查詢"
            );
            ensure!(!(options.export && options.export_file), "匯出格式只能擇一");
            ensure!(
                !(options.export || options.export_file) ||
                    (options.contains.is_none() && options.page.is_none() && !options.json),
                "請單獨匯出完整結果"
            );
            ensure!(
                options.offset.is_none() || options.contains.is_some() || options.compare.is_some(),
                "--offset 須搭配 --contains 或 --compare"
            );
        } else {
            ensure!(!(options.export || options.export_file), "匯出須搭配 --result");
            ensure!(options.page.is_none(), "--page 須搭配 --result");
            options.output_query()?;
            options.field_query()?;
            ensure!(!options.latest || options.question.is_none(), "請選擇一個提問範圍");
        }
        Ok(Some(options))
    }

    fn output_query(&self) -> Result<Option<tool_result::HistoryQuery<'_>>> {
        self.contains.as_deref().map(tool_result::HistoryQuery::new).transpose()
    }

    fn field_query(&self) -> Result<Option<tool_result::HistoryField<'_>>> {
        self.pointer.as_deref().map(|pointer| {
            tool_result::HistoryField::new(
                self.source.unwrap_or(tool_result::FieldSource::Result), pointer, self.equals.as_deref(),
            )
        }).transpose()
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
    #[serde(skip_serializing_if = "Option::is_none")]
    match_offset: Option<usize>,
    #[serde(skip_serializing_if = "Option::is_none")]
    field_match: Option<tool_result::HistoryFieldMatch>,
}

impl<'a> Row<'a> {
    fn new(
        reference: String,
        record: &'a Observation,
        status: LogStatus,
        checkpoint: bool,
        match_offset: Option<usize>,
    ) -> Self {
        Self {
            reference,
            namespace: record.namespace(),
            name: visible_name(record),
            status: status.status(),
            duration_ms: record.duration_ms,
            recorded_at_ms: record.recorded_at_ms(),
            checkpoint,
            result_available: status != LogStatus::Running && !record.result_is_private(),
            file_path: (status != LogStatus::Running).then(|| file_output(record))
                .flatten().map(|file| file.path),
            match_offset,
            field_match: None,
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
        let source = if self.status == "running" { "派送" } else if self.checkpoint { "檢查點" } else { "紀錄" };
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
    let output_query = options.output_query()?;
    let field_query = options.field_query()?;
    let remaining = options.review.map(|review| crate::tool_outcome::review_filter(
        review,
        snapshot.observations.iter().chain(&snapshot.checkpoint).filter(|record| {
            listed(record, thread) && runs.as_ref().is_some_and(|runs| runs.contains(&record.run.as_str()))
        })
    ));
    let observations = snapshot
        .running
        .iter()
        .rev()
        .map(|record| (None, true, record))
        .chain(snapshot.checkpoint.iter().rev().map(|record| (None, false, record)))
        .chain(
            snapshot
                .observations
                .iter()
                .enumerate()
                .rev()
                .map(|(i, record)| (Some(i), false, record)),
        );
    let mut total = 0usize;
    let mut entries = Vec::with_capacity(if options.summary { 0 } else { limit });
    let mut profile = crate::tool_profile::Profile::default();
    let mut summary = tool_result::HistorySummary::default();
    let mut stats = tool_result::FieldStats::default();
    for (index, running, record) in observations {
        if remaining.as_ref().is_some_and(|keep| running || !keep(record))
            || !listed(record, thread)
            || runs
                .as_ref()
                .is_some_and(|runs| !runs.contains(&record.run.as_str()))
            || !matches_name(record, query)
        {
            continue;
        }
        let match_offset = match output_query {
            Some(_) if running => continue,
            Some(needle) => match needle.find(record) { Some(offset) => Some(offset), None => continue },
            None => None,
        };
        let in_page = total >= offset && total - offset < limit;
        if options.summary || in_page || options.state.is_some() || field_query.is_some() {
            let outcome = if running { LogStatus::Running } else { LogStatus::Outcome(ToolOutcome::of(record)) };
            if options.state.is_some_and(|state| state != outcome) {
                continue;
            }
            let field = match &field_query {
                Some(_) if running => continue,
                Some(query) => match query.select(record) { Some(value) => Some(value), None => continue },
                None => None,
            };
            if options.field_stats {
                stats.add(field.context("數值統計須指定欄位")?)?;
            } else if options.profile {
                profile.add(record, outcome.status());
            } else if options.summary {
                summary.add(record, outcome.status());
            } else if in_page {
                let id = index.map_or_else(
                    || format!("p:{}", record.identity_digest()),
                    |i| reference(i, record),
                );
                let mut row = Row::new(id, record, outcome, index.is_none(), match_offset);
                row.field_match = field.map(tool_result::HistoryField::matching_field);
                entries.push(row);
            }
        }
        total += 1;
    }
    if options.summary {
        if options.field_stats {
            serde_json::to_writer(&mut *out, &stats)?;
        } else if options.profile {
            serde_json::to_writer(&mut *out, &profile.ranked(options.rank_by.unwrap_or_default(), false))?;
        } else {
            serde_json::to_writer(&mut *out, &summary.finish())?;
        }
        writeln!(out)?;
        return Ok(());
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
    status: LogStatus,
    duration_ms: Option<u32>,
    recorded_at_ms: Option<u64>,
    checkpoint: bool,
    match_offset: Option<usize>,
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
    let output_query = options.output_query()?;
    let field_query = options.field_query()?;
    let mut history = VecDeque::new();
    let mut current = HashMap::new();
    let observations = snapshot.observations.iter().map(|record| (false, false, record))
        .chain(snapshot.checkpoint.iter().map(|record| (true, false, record)))
        .chain(snapshot.running.iter().map(|record| (true, true, record)));
    for (checkpoint, running, record) in observations {
        if !listed(record, thread)
            || runs.as_ref().is_some_and(|runs| !runs.contains(&record.run.as_str()))
            || !matches_name(record, query)
        {
            continue;
        }
        let match_offset = match output_query {
            Some(_) if running => continue,
            Some(needle) => match needle.find(record) { Some(offset) => Some(offset), None => continue },
            None => None,
        };
        let field = match &field_query {
            Some(_) if running => continue,
            Some(query) => match query.select(record) { Some(value) => Some(value), None => continue },
            None => None,
        };
        let id = record.identity_digest();
        let status = if running { LogStatus::Running } else { LogStatus::Outcome(ToolOutcome::of(record)) };
        let entry = WatchEntry {
            status, duration_ms: record.duration_ms,
            recorded_at_ms: record.recorded_at_ms(), checkpoint, match_offset,
        };
        let before = previous.as_ref().and_then(|prior| prior.get(&id));
        if options.state.is_none_or(|wanted| wanted == status ||
            (wanted == LogStatus::Running && before.is_some_and(|row| row.status == LogStatus::Running))) {
            let row = || {
                let mut row = Row::new(format!("p:{id}"), record, status, checkpoint, match_offset);
                row.field_match = field.map(tool_result::HistoryField::matching_field);
                row
            };
            if previous.is_some() {
                match before {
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
        // 行程非正常退出時，檔案仍可在磁碟。只有存在執行中的派送才定期核對它的鎖。
        let deadline = revision.has_live_dispatch()
            .then(|| Instant::now() + Duration::from_millis(500));
        watch.wait_until(ToolLogSnapshot::changed_file, deadline)?;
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
            .find(|record| listed(record, thread) && record.identity_digest() == digest);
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
    let record = lookup(snapshot, thread, id).with_context(|| {
        if snapshot.running.iter().any(|record| {
            listed(record, thread) && (id == record.result_ref() || id == format!("p:{}", record.identity_digest()))
        }) {
            "工具仍在執行，尚無結果"
        } else {
            "找不到這筆工具紀錄"
        }
    })?;
    ensure!(
        !record.result_is_private(),
        "憑證金庫紀錄只顯示工具狀態與耗時"
    );
    if let Some(steps) = &options.transform {
        let value = crate::data::transform::observation(record, id, steps, |other| {
            lookup(snapshot, thread, other).context("找不到第二份工具結果")
        })?;
        if options.json {
            writeln!(out, "{value}")?;
        } else {
            out.write_all(value["text"].as_str().context("缺少轉換結果")?.as_bytes())?;
        }
        return Ok(());
    }
    if let Some(base) = &options.compare {
        let before = lookup(snapshot, thread, base).context("找不到比較基準的工具結果")?;
        let comparison = tool_result::compare(
            (base, before),
            (id, record),
            options.source.unwrap_or(tool_result::FieldSource::Result),
            options.pointer.as_deref().unwrap_or(""),
            options.offset.unwrap_or(0),
            options.key.as_deref(),
        )?;
        if options.json {
            serde_json::to_writer(&mut *out, &comparison)?;
            writeln!(out)?;
        } else if comparison.both_missing() {
            writeln!(out, "兩筆結果都沒有此欄位")?;
        } else if comparison.equal {
            writeln!(out, "兩筆結果的值相同")?;
        } else {
            let mut preview = String::new();
            comparison.write_text(&mut preview)?;
            let preview: String = preview.chars().map(display_result).collect();
            write!(out, "{preview}")?;
            if let Some(next) = comparison.next_offset {
                writeln!(out, "以 --offset {next} 查閱後續差異")?;
            }
        }
        return Ok(());
    }
    if options.export {
        return write_export(out, record, id);
    }
    if options.export_file {
        let file = file_output(record).context("這筆工具紀錄沒有已確認的檔案內容")?;
        out.write_all(file.content.as_bytes())?;
        return Ok(());
    }
    if let Some(query) = &options.contains {
        let cursor = options.reverse.unwrap_or(tool_result::SearchOffset::Forward(options.offset.unwrap_or(0)));
        let matches = tool_result::search(&record.result, query, cursor)?;
        return write_search(out, id, matches, options.json);
    }
    if let Some(pointer) = &options.pointer {
        let source = options.source.unwrap_or(tool_result::FieldSource::Result);
        let field = if let Some(page)=options.page {
            tool_result::field_page(record,id,source,pointer,page+1)?
        } else {
            tool_result::field(record,id,source,pointer)?
        };
        if options.json {
            serde_json::to_writer(&mut *out, &field)?;
        } else {
            serde_json::to_writer_pretty(&mut *out, &field)?;
        }
        writeln!(out)?;
        return Ok(());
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
            #[serde(skip_serializing_if = "Option::is_none")]
            requested_target: Option<tool_result::RequestedTarget<'a>>,
        }
        serde_json::to_writer(
            &mut *out,
            &ResultView {
                reference: id,
                page: options.page.map(|page| page + 1),
                pages,
                output: &text,
                requested_target: if options.page.is_none_or(|page| page == 0) {
                    tool_result::requested_target(record)
                } else {
                    None
                },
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
            let label = if next.starts_with("before:") { "續查 --offset" } else { "下一個位元組位置" };
            writeln!(out, "{label}\t{next}")?;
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

fn write_audit_snapshot(
    out: &mut impl Write, snapshot: &ToolLogSnapshot, thread: &str, options: &Options,
) -> Result<()> {
    let runs = scoped_runs(snapshot, thread, options)?;
    let scope = if let Some(index) = options.question {
        AuditScope::Message(index)
    } else if options.latest {
        AuditScope::LatestQuestion
    } else {
        AuditScope::Conversation
    };
    let field = options.field_query()?;
    write_audit(
        out, thread, scope,
        AuditFilter {
            name: options.name.as_deref().unwrap_or(""),
            state: match options.state { Some(LogStatus::Outcome(outcome)) => Some(outcome), _ => None },
            output: options.output_query()?,
            field: field.as_ref(),
        },
        |run| runs.as_ref().is_none_or(|runs| runs.contains(&run)),
        snapshot.observations.iter().enumerate().map(|(index, record)| (Some(index), record))
            .chain(snapshot.checkpoint.iter().map(|record| (None, record))),
    )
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
    } else if options.audit {
        write_audit_snapshot(&mut out, &snapshot, thread, &options)?;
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
    fn unresolved_history_resolves_before_filtering() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let thread = store.desktop.current.clone();
        let first = store.begin_reply(thread.clone(), Message {
            role:"user".into(), content:"核對工作進度".into(),
        })?;
        let call = |id:&str, target:&str, value:Value| {
            let mut r = record(&thread, &first.run, "probe", value.to_string());
            r.call = id.into();
            r.arguments = format!("cli {}", json!({"target":target}));
            r
        };
        let fail = json!({"error":"missing"});
        store.append_observations([
            call("a","A",fail.clone()), call("b","B",fail.clone()),
            call("c","C",json!({"execution_state":"outcome_unknown"})),
            call("d","A",json!({"ok":true})), call("e","C",json!({"ok":true})),
        ])?;
        store.finish_reply(first, "已檢查".into())?;
        let snap = ToolLogSnapshot::read(dir.path())?;
        let parse = |args:&[&str]| Options::parse(args.iter().map(|s|s.to_string()));
        let filtered = parse(&["--latest-question","--unresolved","--state","failed","--contains","missing"])?.unwrap();
        assert_eq!(list(&snap, &thread, filtered)?["total"], 1);
        let stats = list(&snap, &thread, parse(&["--question","1","--unresolved","--summary-json"])?.unwrap())?;
        assert_eq!(stats["total"], 2);
        assert_eq!(stats["status_counts"]["outcome_unknown"], 1);
        let recovered = parse(&["--latest-question","--recovered","--state","returned"])?.unwrap();
        assert_eq!(list(&snap, &thread, recovered)?["total"], 1);
        assert!(parse(&["--recovered"]).is_err());
        assert!(parse(&["--latest-question","--unresolved","--recovered"]).is_err());
        assert!(parse(&["--unresolved"]).is_err());
        assert!(parse(&["--unresolved","--latest-question","--watch"]).is_err());
        Ok(())
    }

    #[test]
    fn summary_groups_namespaces_and_counts_tools_beyond_the_first_page() -> Result<()> {
        let directory = tempfile::tempdir()?;
        let mut store = Store::open(directory.path())?;
        let thread = store.desktop.current.clone();
        let mut calls: Vec<_> = (0..60).map(|i|
            record(&thread, "run", &format!("probe_{i:02}"), "private output".into())
        ).collect();
        let mut other = calls[0].clone();
        other.arguments = "system {}".into();
        other.call = "system_call".into();
        other.duration_ms = Some(0);
        calls.push(other);
        let mut failure = calls[59].clone();
        failure.call = "retry".into();
        failure.result = json!({"error":"private error"}).to_string();
        failure.duration_ms = Some(99);
        calls.push(failure);
        store.append_observations(calls)?;
        let snapshot = ToolLogSnapshot::read(directory.path())?;
        let report = list(&snapshot, &thread, Options { summary: true, ..Options::default() })?;
        let parse = |args: &[&str]| Options::parse(args.iter().map(|s| s.to_string()));
        let profile = list(&snapshot, &thread, parse(&["--profile-json"])?.unwrap())?;
        let by_calls = list(&snapshot, &thread, parse(&["--rank-by","calls","--profile-json"])?.unwrap())?;
        assert_eq!(by_calls["rank_by"], "calls");
        assert_eq!(by_calls["tools"][0]["total"], 2);
        assert!(parse(&["--rank-by","calls"]).is_err());
        assert!(parse(&["--profile-json","--rank-by","bad"]).is_err());
        assert_eq!(profile["total"], 62);
        assert_eq!(profile["tool_count"], 61);
        assert_eq!(profile["tools"][0]["duration_sum_ms"], 141);
        assert_eq!(profile["tools"][0]["p50_ms"], 42);
        assert_eq!(profile["tools"][0]["p95_ms"], 99);
        assert_eq!(profile["p95_ms"], 42);
        assert!(!profile.to_string().contains("private"));
        assert!(parse(&["--profile-json","--summary-json"]).is_err());
        assert_eq!(report["total"], 62);
        assert_eq!(report["tool_count"], 61);
        assert_eq!(report["timed"], 62);
        assert_eq!(report["duration_sum_ms"], 60*42+99);
        assert_eq!(report["max_duration_ms"], 99);
        assert_eq!(report["status_counts"]["failed"], 1);
        assert_eq!(report["top_tools"].as_array().unwrap().len(), 12);
        assert_eq!(report["top_tools"][0]["name"], "probe_59");
        assert_eq!(report["top_tools"][0]["status_counts"]["failed"], 1);
        assert_eq!(report["top_tools"][1]["name"], "probe_00");
        assert!(!report.to_string().contains("private"));
        Ok(())
    }

    #[test]
    fn running_cli_row_keeps_its_reference_when_the_result_arrives() -> Result<()> {
        let directory = tempfile::tempdir()?;
        let mut store = Store::open(directory.path())?;
        let thread = store.desktop.current.clone();
        let pending = store.begin_reply(thread.clone(), Message {
            role: "user".into(), content: "查看磁碟活動".into(),
        })?;
        let mut running = record(&thread, &pending.run, "disk_latency",
            json!({"error":"cli_result_not_recorded","execution_state":"outcome_unknown"}).to_string());
        running.duration_ms = None;
        let mut alias = running.clone();
        alias.name = "disk_latency_copy".into();
        alias.call = "copy".into();
        alias.not_dispatched = true;
        store.checkpoint_reply_dispatch(&[running.clone(), alias])?;
        let snapshot = ToolLogSnapshot::read(directory.path())?;
        let options = Options::parse(["--watch", "--json", "--state", "running", "--latest-question"]
            .into_iter().map(str::to_owned))?.unwrap();
        let output = list(&snapshot, &thread, Options { latest: true, ..Options::default() })?;
        assert_eq!(output["total"], 1);
        let stats = list(&snapshot, &thread, Options { summary: true, latest: true, ..Options::default() })?;
        assert_eq!(stats["status_counts"]["running"], 1);
        assert_eq!(stats["timed"], 0);
        assert!(stats["max_duration_ms"].is_null());
        let entry = &output["entries"][0];
        assert_eq!(entry["status"], "running");
        assert_eq!(entry["result_available"], false);
        assert!(entry["duration_ms"].is_null());
        assert!(!entry.to_string().contains("private test argument"));
        let reference = entry["reference"].as_str().unwrap();
        assert!(write_result(&mut Vec::new(), &snapshot, &thread, reference, &Options::default())
            .unwrap_err().to_string().contains("仍在執行"));
        let mut previous = None;
        let mut events = Vec::new();
        watch_updates(&mut events, &snapshot, &thread, &options, &mut previous)?;
        let existing: Value = serde_json::from_slice(&events)?;
        assert_eq!(existing["event"], "existing");
        assert_eq!(existing["reference"], reference);

        running.result = json!({"value":"known"}).to_string();
        running.duration_ms = Some(10);
        store.checkpoint_reply_tools(&[&running])?;
        let finished = ToolLogSnapshot::read(directory.path())?;
        assert!(finished.running.is_empty());
        events.clear();
        watch_updates(&mut events, &finished, &thread, &options, &mut previous)?;
        let updated: Value = serde_json::from_slice(&events)?;
        assert_eq!(updated["event"], "updated");
        assert_eq!(updated["status"], "returned");
        assert_eq!(updated["reference"], reference);
        assert_eq!(updated["result_available"], true);
        assert_eq!(lookup(&finished, &thread, reference).unwrap().result, running.result);
        assert!(Options::parse(["--audit-json", "--state", "running"].into_iter().map(str::to_owned)).is_err());
        Ok(())
    }

    #[test]
    fn watch_rechecks_a_dispatch_lock_when_its_owner_exits() -> Result<()> {
        use std::{sync::mpsc, thread};

        struct EventOutput {
            send: mpsc::Sender<Vec<u8>>,
            output: Vec<u8>,
            remaining: usize,
        }
        impl Write for EventOutput {
            fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
                self.output.extend_from_slice(bytes);
                Ok(bytes.len())
            }
            fn flush(&mut self) -> io::Result<()> {
                if !self.output.is_empty() {
                    self.send.send(std::mem::take(&mut self.output))
                        .map_err(|_| io::Error::from(io::ErrorKind::BrokenPipe))?;
                    self.remaining -= 1;
                    if self.remaining == 0 {
                        return Err(io::Error::from(io::ErrorKind::BrokenPipe));
                    }
                }
                Ok(())
            }
        }

        let directory = tempfile::tempdir()?;
        let mut store = Store::open(directory.path())?;
        let thread_id = store.desktop.current.clone();
        let pending = store.begin_reply(thread_id.clone(), Message {
            role: "user".into(), content: "查看 CPU 取樣".into(),
        })?;
        let mut running = record(&thread_id, &pending.run, "cpu_activity",
            json!({"error":"cli_result_not_recorded","execution_state":"outcome_unknown"}).to_string());
        running.duration_ms = None;
        store.checkpoint_reply_dispatch(&[running])?;
        let path = directory.path().to_owned();
        let (send, receive) = mpsc::channel();
        let watcher = thread::spawn(move || watch_log(
            &mut EventOutput { send, output: Vec::new(), remaining: 2 },
            &path,
            &Options { json: true, watch: true, ..Options::default() },
        ));
        let first = receive.recv_timeout(Duration::from_secs(5))?;
        let existing: Value = serde_json::from_slice(&first)?;
        assert_eq!(existing["status"], "running");
        drop(store);
        let second = receive.recv_timeout(Duration::from_secs(5))?;
        let updated: Value = serde_json::from_slice(&second)?;
        assert_eq!(updated["event"], "updated");
        assert_eq!(updated["status"], "outcome_unknown");
        assert_eq!(updated["reference"], existing["reference"]);
        let error = watcher.join().unwrap().unwrap_err();
        assert_eq!(error.downcast_ref::<io::Error>().unwrap().kind(), io::ErrorKind::BrokenPipe);
        Ok(())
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
    fn field_lookup_reads_saved_json_only_in_the_selected_conversation() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let thread = store.desktop.current.clone();
        let value = json!({"stdout":r#"{"bytes":{"available":4096}}"#, "exit_code":0}).to_string();
        store.append_observations([
            record(&thread, "run", "filesystem_capacity_for_path", value.clone()),
            record(&thread, "run", "vault_check", value.clone()),
            record("other-thread", "run", "process_status", value),
        ])?;
        drop(store);
        let snapshot = ToolLogSnapshot::read(dir.path())?;
        let parse = |args: &[&str]| Options::parse(args.iter().map(|arg| (*arg).to_owned()));
        let reference = "history:run:call_filesystem_capacity_for_path";
        let options = parse(&[
            "--result", reference, "--source", "stdout", "--pointer", "/bytes/available", "--json",
        ])?.unwrap();
        let mut output = Vec::new();
        write_result(&mut output, &snapshot, &thread, reference, &options)?;
        let body: Value = serde_json::from_slice(&output)?;
        assert_eq!(body["status"], "returned");
        assert_eq!(body["value"], 4096);
        assert_eq!(body["result_ref"], reference);
        assert!(body.get("stdout").is_none() && !String::from_utf8(output)?.contains("private test argument"));
        for reference in ["history:run:call_vault_check", "history:run:call_process_status"] {
            assert!(write_result(&mut Vec::new(), &snapshot, &thread, reference, &options).is_err());
        }
        assert!(parse(&["--source", "stdout"]).is_err());
        assert!(parse(&["--pointer", "/bytes"])?.is_some());
        let paged=parse(&["--result",reference,"--pointer","/bytes","--source","stdout","--page","1","--json"])?.unwrap();
        let mut page=Vec::new();
        write_result(&mut page,&snapshot,&thread,reference,&paged)?;
        let data:Value=serde_json::from_slice(&page)?;
        assert_eq!(data["chunk"],r#"{"available":4096}"#);
        assert_eq!(data["pages"],1);
        for id in ["history:run:call_vault_check","history:run:call_process_status"] {
            assert!(write_result(&mut Vec::new(),&snapshot,&thread,id,&paged).is_err());
        }
        assert!(parse(&["--result",reference,"--pointer","","--page","0"]).is_err());
        Ok(())
    }

    #[test]
    fn result_json_can_identify_an_undispatched_target_without_exposing_arguments() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let thread = store.desktop.current.clone();
        let mut queued = record(&thread, "run", "write",
            r#"{"error":"batch_interrupted","execution_state":"not_dispatched"}"#.into());
        queued.arguments = r#"system {"path":"/報告.md","content":"尚未寫入的資料"}"#.into();
        queued.not_dispatched = true;
        let reference = queued.result_ref();
        let other_thread = "other";
        let mut unrelated = queued.clone();
        unrelated.thread = other_thread.into();
        unrelated.call = "elsewhere".into();
        let unrelated_ref = unrelated.result_ref();
        store.append_observations([queued, unrelated])?;
        let snapshot = ToolLogSnapshot::read(dir.path())?;
        let options = Options::parse(["--result", &reference, "--json"]
            .into_iter().map(str::to_owned))?.unwrap();
        let mut response = Vec::new();
        write_result(&mut response, &snapshot, &thread, &reference, &options)?;
        let exact = String::from_utf8(response)?;
        let report: Value = serde_json::from_str(&exact)?;
        assert_eq!(report["requested_target"], json!({"path":"/報告.md"}));
        assert!(!exact.contains("尚未寫入的資料"));
        assert!(write_result(&mut Vec::new(), &snapshot, &thread, &unrelated_ref, &options).is_err());
        Ok(())
    }

    #[test]
    fn tool_log_field_filter_respects_type_scope_and_follow_updates() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let thread = store.desktop.current.clone();
        let result = |node: Value| json!({"stdout":node.to_string(), "exit_code":0}).to_string();
        let query = |args: &[&str]| -> Result<Options> {
            let mut options = vec!["--source", "stdout", "--pointer", "/device/online"];
            options.extend_from_slice(args);
            Ok(Options::parse(options.into_iter().map(str::to_owned))?.unwrap())
        };
        let false_value = result(json!({"device":{"online":false}}));
        let mut not_run = record(&thread, "run", "unstarted_read", false_value.clone());
        not_run.not_dispatched = true;
        store.append_observations([
            record(&thread, "run", "hardware_sensors", false_value.clone()),
            record(&thread, "run", "power_status", result(json!({"device":{"online":"false"}}))),
            record(&thread, "run", "network_counters", result(json!({"device":{"online":null}}))),
            record(&thread, "run", "link", result(json!({"device":{}}))),
            record(&thread, "run", "bad_json", json!({"stdout":"not json"}).to_string()),
            record(&thread, "run", "vault_check", false_value.clone()),
            record("other-thread", "run", "another", false_value),
            not_run,
        ])?;
        let snapshot = ToolLogSnapshot::read(dir.path())?;
        let fragment = list(&snapshot, &thread, query(&["--where", r#"~"als""#])?)?;
        assert_eq!(fragment["total"], 1);
        assert_eq!(fragment["entries"][0]["name"], "power_status");
        assert!(query(&["--where", ">null"]).is_err());
        assert!(query(&["--where", ">2", "--equals", "3"]).is_err());
        let found = list(&snapshot, &thread, query(&["--equals", "false"])?)?;
        assert_eq!(found["total"], 1);
        assert_eq!(found["entries"][0]["name"], "hardware_sensors");
        assert_eq!(found["entries"][0]["field_match"]["value"], false);
        let found = list(&snapshot, &thread, query(&["--equals", "\"false\""])?)?;
        assert_eq!(found["entries"][0]["name"], "power_status");
        assert_eq!(found["entries"][0]["field_match"]["type"], "string");
        let found = list(&snapshot, &thread, query(&["--equals", "null"])?)?;
        assert_eq!(found["entries"][0]["field_match"]["type"], "null");
        let found = list(&snapshot, &thread, query(&["--offset", "1", "--limit", "1"])?)?;
        assert_eq!(found["total"], 3);
        assert_eq!(found["entries"][0]["name"], "power_status");

        let mut output = Vec::new();
        let audit = query(&["--equals", "false", "--audit-json"])?;
        write_audit_snapshot(&mut output, &snapshot, &thread, &audit)?;
        let report: Value = serde_json::from_slice(&output)?;
        assert_eq!(report["total"], 1);
        assert_eq!(report["filters"]["output_field"], true);
        assert!(!report.to_string().contains("/device/online"));
        assert!(report["entries"][0].get("field_match").is_none());

        let summary = list(&snapshot, &thread, query(&["--equals", "false", "--summary-json"])?)?;
        assert_eq!(summary["total"], 1);
        assert_eq!(summary["duration_sum_ms"], 42);
        assert_eq!(summary["max_duration_ms"], 42);
        assert_eq!(summary["top_tools"][0]["name"], "hardware_sensors");
        assert!(!summary.to_string().contains("online"));
        assert!(query(&["--summary-json", "--limit", "1"]).is_err());
        let watch = query(&["--watch", "--json", "--equals", "false"])?;
        let mut previous = None;
        watch_updates(&mut Vec::new(), &snapshot, &thread, &watch, &mut previous)?;
        store.append_observations([record(&thread, "new", "gpu_status", result(json!({"device":{"online":false}})))])?;
        let snapshot = ToolLogSnapshot::read(dir.path())?;
        output.clear();
        watch_updates(&mut output, &snapshot, &thread, &watch, &mut previous)?;
        let event: Value = serde_json::from_slice(&output)?;
        assert_eq!(event["event"], "recorded");
        assert_eq!(event["field_match"]["value"], false);
        assert!(query(&["--equals", "invalid JSON"]).is_err());
        assert!(Options::parse(["--equals", "null"].into_iter().map(str::to_owned)).is_err());
        Ok(())
    }

    #[test]
    fn tool_log_transform_limits_access_and_preserves_bytes() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let thread = store.desktop.current.clone();
        let data = json!({"stdout":"5Lit5paH"}).to_string();
        store.append_observations([
            record(&thread, "ok", "devices", data.clone()),
            record(&thread, "private", "vault_check", data.clone()),
            record("other", "ok", "devices", data),
        ])?;
        let snapshot = ToolLogSnapshot::read(dir.path())?;
        let steps = r#"[{"op":"select","pointer":"/stdout"},{"op":"codec","from":"base64","to":"utf8"}]"#;
        for (index, row) in snapshot.observations.iter().enumerate() {
            let id = reference(index, row);
            let mut args = vec!["--result", id.as_str(), "--transform", steps];
            let mut opts = Options::parse(args.iter().copied().map(str::to_owned))?.unwrap();
            let mut out = Vec::new();
            let result = write_result(&mut out, &snapshot, &thread, &id, &opts);
            if index == 0 {
                result?;
                assert_eq!(out, "中文".as_bytes());
                out.clear();
                opts.json = true;
                write_result(&mut out, &snapshot, &thread, &id, &opts)?;
                assert_eq!(serde_json::from_slice::<Value>(&out)?, json!({"result_ref":id,"bytes":6,"text":"中文"}));
            } else {
                assert!(result.is_err() && out.is_empty());
            }
            args.push("--export-json");
            assert!(Options::parse(args.into_iter().map(str::to_owned)).is_err());
        }
        Ok(())
    }

    #[test]
    fn tool_log_transform_joins_only_visible_successful_results() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let thread = store.desktop.current.clone();
        let lookup = json!({"text":"id,price\nA,12"}).to_string();
        store.append_observations([
            record(&thread,"orders","devices",json!({"stdout":"id,n\nA,2\nB,3"}).to_string()),
            record(&thread,"prices","devices",lookup.clone()),
            record(&thread,"secret","vault_read",lookup.clone()),
            record("other","prices","devices",lookup),
            record(&thread,"failed","devices",json!({"text":"id,price\nA,12","exit_code":1}).to_string()),
        ])?;
        let snapshot = ToolLogSnapshot::read(dir.path())?;
        let base = reference(0, &snapshot.observations[0]);
        for index in 1..snapshot.observations.len() {
            let steps = json!([{
                "op":"table_join","pointer":"/stdout","from":"csv","to":"csv","lookup_format":"csv",
                "lookup":{"call_id":reference(index,&snapshot.observations[index]),"pointer":"/text"},
                "join":{"left":[1],"right":[1],"mode":"inner"}
            }]).to_string();
            let opts = Options::parse(["--result",&base,"--transform",&steps].into_iter().map(str::to_owned))?.unwrap();
            let mut out = Vec::new();
            let result = write_result(&mut out,&snapshot,&thread,&base,&opts);
            if index == 1 {
                result?;
                assert_eq!(out,b"id,n,price\nA,2,12");
            } else {
                assert!(result.is_err() && out.is_empty());
            }
        }
        Ok(())
    }

    #[test]
    fn tool_log_compare_keeps_types_pages_and_conversation_scope() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let thread = store.desktop.current.clone();
        store.desktop.advanced_home = true;
        let wrap = |value: Value| json!({"stdout":value.to_string()}).to_string();
        let before = wrap(json!({"items":[{"id":"a","n":3,"scope":1},{"id":"b","scope":2}],"devices":{"a/b~c":null,"power":false,"states":[1,2,3],"large":"a".repeat(512)}}));
        let after = wrap(json!({"items":[{"id":"b","scope":2},{"id":"a","n":4,"scope":1}],"devices":{"power":"false","states":[1,4],"new":null,"large":"b".repeat(512)}}));
        store.append_observations([
            record(&thread,"early","devices",before.clone()),
            record(&thread,"late","devices",after.clone()),
            record(&thread,"private","vault_check",before),
            record("other","late","devices",after),
        ])?;
        let snapshot = ToolLogSnapshot::read(dir.path())?;
        let refs: Vec<_> = snapshot.observations.iter().enumerate()
            .map(|(index, record)| reference(index, record)).collect();
        let read = |base: &str, extra: &[&str]| -> Result<Value> {
            let mut args = vec!["--result",&refs[1],"--compare",base,"--source","stdout","--json"];
            args.extend_from_slice(extra);
            let options = Options::parse(args.into_iter().map(str::to_owned))?.unwrap();
            let mut out = Vec::new();
            write_result(&mut out,&snapshot,&thread,&refs[1],&options)?;
            Ok(serde_json::from_slice(&out)?)
        };
        let keyed=read(&refs[0],&["--pointer","/items","--key","/id"])?;
        assert_eq!(keyed["changes"][0]["row"]["after_index"],1);
        assert_eq!(keyed["changes"][0]["pointer"],"/n");
        for base in [&refs[2],&refs[3]] {
            assert!(read(base,&["--pointer","/items","--key","/id"]).is_err());
        }
        assert!(Options::parse(["--key","/id"].into_iter().map(str::to_owned)).is_err());
        let frame=|paths:&str|super::super::page(&store.desktop,
            &format!("G\t34\t{thread}\t{}\t{}\tstdout\t0\t{paths}",refs[0],refs[1])).unwrap();
        let keys=r#"["/id","/scope"]"#;
        let multi=read(&refs[0],&["--pointer","/items","--key",keys])?;
        assert_eq!(multi["changes"][0]["row"]["key"],json!(["a",1]));
        let text=frame(&json!(["/items",keys]).to_string());
        assert!(text.contains(r#"鍵 ["a",1] [0 → 1]"#) && text.contains("Δ 1"),"{text}");
        let page=frame(r#"["/items","/id"]"#);
        assert!(page.contains("鍵 \"a\" [0 → 1]"),"{page}");
        assert!(frame(r#"["/items","/missing"]"#).ends_with("\tk\n"));
        assert!(frame(r#"["/items"]"#).ends_with("\ti\n"));
        let first = read(&refs[0], &["--pointer","/devices"])?;
        assert_eq!(first["equal"], false);
        assert_eq!(first["next_offset"], tool_result::COMPARISON_ROWS);
        let second = read("history:early:call_devices", &["--pointer","/devices","--offset","4"])?;
        assert!(second["next_offset"].is_null());
        let changes: Vec<_> = first["changes"].as_array().unwrap().iter()
            .chain(second["changes"].as_array().unwrap()).collect();
        assert_eq!(changes.len(),6);
        let find = |key: &str| changes.iter().find(|change| change["pointer"] == key).unwrap();
        let removed = find("/devices/a~1b~0c");
        assert_eq!(removed["kind"], "removed");
        assert_eq!(removed["before"]["type"], "null");
        assert!(removed["after"].is_null());
        let added = find("/devices/new");
        assert_eq!(added["kind"], "added");
        assert_eq!(added["after"]["type"], "null");
        let changed = find("/devices/power");
        assert_eq!(changed["before"]["value"], false);
        assert_eq!(changed["after"]["value"], "false");
        assert_eq!(find("/devices/states/1")["after"]["value"], 4);
        assert!(find("/devices/large")["before"].get("value").is_none());
        let missing = read(&refs[0], &["--pointer","/missing"])?;
        assert_eq!(missing["before"]["found"], false);
        assert_eq!(missing["after"]["found"], false);
        assert_eq!(read(&refs[1], &[])?["equal"], true);
        assert!(read(&refs[2], &[]).is_err());
        assert!(read(&refs[3], &[]).is_err());
        assert!(read(&refs[0], &["--pointer","/devices","--offset","8"]).is_err());
        assert!(Options::parse(["--compare","ref"].into_iter().map(str::to_owned)).is_err());

        let request = format!("G\t31\t{thread}\t{}\t{}\tstdout\t0\t/devices",refs[0],refs[1]);
        let page = super::super::page(&store.desktop,&request).unwrap();
        assert!(page.starts_with(&format!("G\t{}\t0\t0\t4\t31\t{}\tr\n",refs[0],refs[1])));
        assert!(page.contains("@ \"/devices/a~1b~0c\"\n  - null"));
        let request = format!("G\t32\t{thread}\t{}\t{}\tstdout\t0\t",refs[2],refs[1]);
        assert!(super::super::page(&store.desktop,&request).unwrap().ends_with("\tp\n"));
        let request = format!("G\t33\t{thread}\t{}\t{}\tstdout\t0\t",refs[3],refs[1]);
        assert!(super::super::page(&store.desktop,&request).unwrap().ends_with("\te\n"));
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
            d.branch_thread(&thread,2,"分支".into(),true)?;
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
        let mut audit = Vec::new();
        let audit_options = Options::parse(["--audit-json", "--latest-question"].into_iter().map(str::to_owned))?.unwrap();
        write_audit_snapshot(&mut audit, &snapshot, &thread, &audit_options)?;
        let report: Value = serde_json::from_slice(&audit)?;
        assert_eq!(report["scope"], json!({"kind":"latest_question"}));
        assert_eq!(report["total"], 3);
        assert_eq!(report["status_counts"]["failed"], 1);
        assert_eq!(report["entries"][0]["name"], "disk_latency");
        assert_eq!(report["entries"][1]["reference"], Value::Null);
        assert_eq!(report["entries"][1]["run_id"], Value::Null);
        assert_eq!(report["entries"][2]["checkpoint"], true);
        assert_eq!(report["entries"][2]["reference"], latest["entries"][0]["reference"]);
        let text = std::str::from_utf8(&audit)?;
        for excluded in ["驗證用私密資料", "private test argument", "再查閱", "old_sample", "other_probe"] {
            assert!(!text.contains(excluded));
        }
        let mut filtered_audit = Vec::new();
        let filter = Options::parse(["--audit-json", "--contains", "再查閱"].into_iter().map(str::to_owned))?.unwrap();
        write_audit_snapshot(&mut filtered_audit, &snapshot, &thread, &filter)?;
        let filtered_audit: Value = serde_json::from_slice(&filtered_audit)?;
        assert_eq!(filtered_audit["total"], 1);
        assert_eq!(filtered_audit["filters"]["output_contains"], true);
        assert!(!filtered_audit.to_string().contains("再查閱"));
        assert!(Options::parse(["--audit-json", "--limit", "1"].into_iter().map(str::to_owned)).is_err());
        #[cfg(target_os = "linux")]
        {
            store.desktop.advanced_home = true;
            let data = super::super::audit_data(&store.desktop, &thread, "conversation\tfailed\tn\tCLI.disk")?;
            let saved: Value = serde_json::from_slice(&data)?;
            assert_eq!(saved["total"], 1);
            assert_eq!(saved["entries"][0], report["entries"][0]);
            assert!(super::super::audit_data(&store.desktop, &other, "conversation\t\tn\t").is_err());
        }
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
                state: Some(LogStatus::Outcome(ToolOutcome::Failed)),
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
