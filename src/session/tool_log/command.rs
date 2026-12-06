use super::{
    FILTER_BYTES, RESULT_PAGE_BYTES, ROWS, digest_valid, display_result, fingerprint, listed,
    matches_name, reference, result_is_private, result_page_range, visible_name,
};
use crate::{
    store::{Observation, ToolLogSnapshot},
    tool_outcome::ToolOutcome,
};
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{
    io::{self, Write},
    path::PathBuf,
};

const USAGE: &str = "用法
  agenticos --tool-log [--thread 識別碼] [--latest-question | --question 訊息索引] [--name 名稱] [--state 狀態]
    [--offset 筆數] [--limit 1–250] [--json] [--data-dir 目錄]
  agenticos --tool-log --result 參照 [--thread 識別碼] [--page 頁碼] [--json] [--data-dir 目錄]
  預設查閱目前對話，最新紀錄在前。頁碼從 1 起算。
  狀態可用 returned、failed、not_dispatched、outcome_unknown、state_verified。";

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
    page: Option<usize>,
    json: bool,
    directory: Option<PathBuf>,
}

fn state(value: &str) -> Option<ToolOutcome> {
    [
        ToolOutcome::Returned,
        ToolOutcome::Failed,
        ToolOutcome::NotDispatched,
        ToolOutcome::Unknown,
        ToolOutcome::Verified,
    ]
    .into_iter()
    .find(|state| state.status() == value)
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
                    options.state = Some(state(&value()?).context("工具狀態無效")?);
                }
                "--offset" if options.offset.is_none() => {
                    options.offset = Some(value()?.parse().context("紀錄起點須為非負整數")?);
                }
                "--limit" if options.limit.is_none() => {
                    let limit = value()?.parse().context("筆數須為整數")?;
                    ensure!((1..=250).contains(&limit), "筆數範圍為 1 至 250");
                    options.limit = Some(limit);
                }
                "--result" if options.result.is_none() => options.result = Some(value()?),
                "--page" if options.page.is_none() => {
                    let page = value()?.parse::<usize>().context("頁碼須為整數")?;
                    options.page = Some(page.checked_sub(1).context("頁碼從 1 起算")?);
                }
                "--json" if !options.json => options.json = true,
                "--data-dir" if options.directory.is_none() => {
                    options.directory = Some(value()?.into())
                }
                "--help" | "-h" => return Ok(None),
                _ => bail!("{USAGE}"),
            }
        }
        if options.result.is_some() {
            ensure!(
                !options.latest
                    && options.question.is_none()
                    && options.name.is_none()
                    && options.state.is_none()
                    && options.offset.is_none()
                    && options.limit.is_none(),
                "--result 僅接受 --thread、--page、--json 及 --data-dir"
            );
        } else {
            ensure!(options.page.is_none(), "--page 須搭配 --result");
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
    checkpoint: bool,
    result_available: bool,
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
            checkpoint,
            result_available: !result_is_private(record),
        }
    }
}

fn write_list(
    out: &mut impl Write,
    snapshot: &ToolLogSnapshot,
    thread: &str,
    options: &Options,
) -> Result<()> {
    let runs = if let Some(message) = options.question {
        Some(snapshot.message_runs(thread, message).context("這則訊息沒有關聯的工具執行紀錄")?)
    } else {
        options.latest.then(|| snapshot.latest_runs(thread))
    };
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
        writeln!(out, "參照\t工具\t狀態\t耗時（ms）\t來源")?;
        for row in entries {
            let tool = if row.name.is_empty() {
                "未知工具".to_owned()
            } else {
                row.namespace.map_or_else(
                    || row.name.to_owned(),
                    |scope| format!("{scope}.{}", row.name),
                )
            };
            let duration = row
                .duration_ms
                .map_or_else(|| "—".to_owned(), |ms| ms.to_string());
            let source = if row.checkpoint {
                "檢查點"
            } else {
                "紀錄"
            };
            writeln!(
                out,
                "{}\t{tool}\t{}\t{duration}\t{source}",
                row.reference, row.status
            )?;
        }
    }
    Ok(())
}

fn lookup<'a>(snapshot: &'a ToolLogSnapshot, thread: &str, id: &str) -> Option<&'a Observation> {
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
        !result_is_private(record),
        "憑證金庫紀錄只顯示工具狀態與耗時"
    );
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

pub fn cli(args: impl Iterator<Item = String>) -> Result<()> {
    let Some(options) = Options::parse(args)? else {
        println!("{USAGE}");
        return Ok(());
    };
    let directory = options.directory.as_ref().map_or_else(
        super::super::conversation_export::default_data_directory,
        |path| Ok(path.clone()),
    )?;
    let snapshot = ToolLogSnapshot::read(&directory)?;
    let thread = options.thread.as_deref().unwrap_or(&snapshot.current);
    ensure!(snapshot.has_thread(thread), "找不到對話");
    let mut out = io::BufWriter::new(io::stdout().lock());
    if let Some(id) = &options.result {
        write_result(&mut out, &snapshot, thread, id, &options)?;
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
