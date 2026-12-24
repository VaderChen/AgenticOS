//! 查閱回覆嘗試的持久化紀錄，並可等待指定的嘗試結束。
use super::{
    conversation_export::{default_data_directory, snapshot},
    conversation_search::valid_id,
    reply_status::journal,
};
use crate::{
    files::directory_watch::Changes,
    store::{PENDING_REPLY, RETAINED_ATTEMPTS},
};
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{
    io::{self, Write},
    path::{Path, PathBuf},
    time::{Duration, Instant},
};
use uuid::Uuid;

const USAGE: &str = "用法 agenticos --reply-history [--thread 對話識別碼] [--run 執行識別碼] [--limit 筆數] [--wait 秒] [--json] [--data-dir 目錄]\n\
  預設查閱目前對話最近 12 次嘗試。指定 --run 可跨對話查詢。\n\
  --wait 需搭配 --run，等待 1 至 600 秒，並輸出這次嘗試的結果。";

#[derive(Default)]
struct Options {
    directory: Option<PathBuf>,
    thread: Option<String>,
    run: Option<String>,
    limit: Option<usize>,
    wait: Option<Duration>,
    json: bool,
}

#[derive(Serialize)]
struct Entry {
    thread_id: String,
    run_id: String,
    previous_run_id: Option<String>,
    question_index: Option<usize>,
    state: &'static str,
    started_at_ms: Option<u64>,
    finished_at_ms: Option<u64>,
    duration_ms: Option<u64>,
    error_code: Option<String>,
}

fn history(directory: &Path, options: &Options) -> Result<Vec<Entry>> {
    // 桌面快照晚於待回覆小檔讀取，已提交的嘗試可排除同一份舊小檔。
    let pending = journal(directory)?;
    let data = snapshot(directory)?;
    let selected = options
        .thread
        .as_deref()
        .or_else(|| options.run.is_none().then_some(data.current.as_str()));
    if let Some(id) = &options.thread {
        ensure!(
            data.threads.iter().any(|thread| &thread.id == id),
            "找不到指定對話"
        );
    }
    let matching_run = |run: &str| options.run.as_deref().is_none_or(|id| id == run);
    let limit = options.limit.unwrap_or(12);
    let mut entries = Vec::new();
    for thread in data
        .threads
        .into_iter()
        .filter(|thread| selected.is_none_or(|id| id == thread.id))
    {
        if let Some(pending) = pending
            .as_ref()
            .filter(|p| matching_run(&p.run) && p.uncommitted_for(&thread))
        {
            entries.push(Entry {
                thread_id: thread.id.clone(),
                run_id: pending.run.clone(),
                previous_run_id: pending.resumes.clone(),
                question_index: pending.resumes.as_ref().and_then(|run| {
                    thread
                        .reply_attempts
                        .iter()
                        .rev()
                        .find(|attempt| &attempt.run_id == run)?
                        .question_index
                }),
                state: "journalled",
                started_at_ms: pending.started_at_ms,
                finished_at_ms: None,
                duration_ms: None,
                error_code: None,
            });
        }
        entries.extend(
            thread
                .reply_attempts
                .into_iter()
                .rev()
                .filter(|attempt| matching_run(&attempt.run_id))
                .take(limit.saturating_sub(entries.len()))
                .map(|attempt| Entry {
                    thread_id: thread.id.clone(),
                    run_id: attempt.run_id,
                    previous_run_id: attempt.previous_run_id,
                    question_index: attempt.question_index,
                    state: attempt.end.state.token(),
                    started_at_ms: attempt.started_at_ms,
                    finished_at_ms: attempt.end.finished_at_ms,
                    duration_ms: attempt.end.duration_ms,
                    error_code: attempt.end.error_code,
                }),
        );
        if entries.len() >= limit {
            break;
        }
    }
    ensure!(
        options.run.is_none() || !entries.is_empty(),
        "找不到指定回覆嘗試"
    );
    Ok(entries)
}

fn write_entries(out: &mut impl Write, entries: &[Entry], json: bool) -> Result<()> {
    if json {
        serde_json::to_writer(&mut *out, entries)?;
        writeln!(out)?;
    } else {
        for entry in entries {
            let duration = entry
                .duration_ms
                .map(|ms| format!("{ms} ms"))
                .unwrap_or_default();
            writeln!(
                out,
                "{}\t{}\t{}\t{duration}",
                entry.thread_id, entry.run_id, entry.state
            )?;
        }
    }
    Ok(())
}

pub fn cli(mut args: impl Iterator<Item = String>) -> Result<()> {
    let mut options = Options::default();
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--data-dir" if options.directory.is_none() => {
                options.directory = Some(args.next().context("--data-dir 缺少路徑")?.into());
            }
            "--thread" if options.thread.is_none() => {
                let id = args.next().context("--thread 缺少對話識別碼")?;
                ensure!(valid_id(&id), "對話識別碼無效");
                options.thread = Some(id);
            }
            "--run" if options.run.is_none() => {
                let run = args.next().context("--run 缺少執行識別碼")?;
                options.run = Some(Uuid::parse_str(&run).context("執行識別碼無效")?.to_string());
            }
            "--limit" if options.limit.is_none() => {
                let limit = args.next().context("--limit 缺少筆數")?.parse()?;
                ensure!(
                    (1..=RETAINED_ATTEMPTS).contains(&limit),
                    "筆數須為 1 至 {RETAINED_ATTEMPTS}"
                );
                options.limit = Some(limit);
            }
            "--wait" if options.wait.is_none() => {
                let seconds = args.next().context("--wait 缺少秒數")?.parse()?;
                ensure!((1..=600).contains(&seconds), "等待秒數須為 1 至 600");
                options.wait = Some(Duration::from_secs(seconds));
            }
            "--json" if !options.json => options.json = true,
            "--help" | "-h" => {
                println!("{USAGE}");
                return Ok(());
            }
            _ => bail!("{USAGE}"),
        }
    }
    let directory = options
        .directory
        .take()
        .map_or_else(default_data_directory, Ok)?;
    let mut out = io::stdout().lock();
    if let Some(wait) = options.wait {
        ensure!(options.run.is_some(), "--wait 需搭配 --run");
        let mut changes = Changes::new(&directory)?;
        let deadline = Instant::now() + wait;
        loop {
            let entries = history(&directory, &options)?;
            if entries[0].state != "journalled" {
                return write_entries(&mut out, &entries, options.json);
            }
            if Instant::now() >= deadline {
                write_entries(&mut out, &entries, options.json)?;
                bail!("等待回覆結束逾時");
            }
            changes.wait_until(
                |name| name == b"desktop.json" || name == PENDING_REPLY.as_bytes(),
                Some(deadline),
            )?;
        }
    }
    write_entries(&mut out, &history(&directory, &options)?, options.json)
}
