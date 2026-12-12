//! 終端機查詢已保存的回覆狀態。接續要求交由目前桌面服務處理。
use super::conversation_export::{default_data_directory, snapshot};
use crate::store::{PENDING_REPLY, PendingReply};
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{
    fs::OpenOptions,
    io::{self, BufReader, Write},
    os::unix::fs::OpenOptionsExt,
    path::{Path, PathBuf},
};

#[derive(Clone, Copy, Serialize)]
#[serde(rename_all = "snake_case")]
enum State {
    Resumable,
    Journalled,
    Parked,
}

#[derive(Serialize)]
struct Reply<'a> {
    thread_id: &'a str,
    run_id: &'a str,
    title: &'a str,
    state: State,
    has_preview: bool,
    question_index: Option<usize>,
}

pub(super) fn journal(directory: &Path) -> Result<Option<PendingReply>> {
    let file = match OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK | libc::O_NOCTTY)
        .open(directory.join(PENDING_REPLY))
    {
        Ok(file) => file,
        Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(None),
        Err(error) => return Err(error.into()),
    };
    let metadata = file.metadata()?;
    ensure!(
        metadata.is_file() && metadata.len() <= 256 * 1024,
        "待回覆提問存檔無效"
    );
    Ok(Some(
        serde_json::from_reader(BufReader::new(file)).context("無法讀取待回覆提問")?,
    ))
}

pub fn cli(mut args: impl Iterator<Item = String>) -> Result<()> {
    const USAGE: &str = "用法 agenticos --reply-status [--parked] [--json] [--data-dir 目錄]";
    let mut json = false;
    let mut parked = false;
    let mut directory = None;
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--json" if !json => json = true,
            "--parked" if !parked => parked = true,
            "--data-dir" if directory.is_none() => {
                directory = Some(PathBuf::from(args.next().context(USAGE)?))
            }
            "--help" | "-h" => {
                println!("{USAGE}");
                return Ok(());
            }
            _ => bail!("{USAGE}"),
        }
    }
    let directory = directory.map_or_else(default_data_directory, Ok)?;
    write_status(&mut io::stdout().lock(), &directory, json, parked)
}

fn write_status(out: &mut impl Write, directory: &Path, json: bool, parked: bool) -> Result<()> {
    // 先開啟提問小檔，再讀已提交對話。回覆若已提交，遺留的小檔會被排除。
    let pending = journal(directory)?;
    let data = snapshot(directory)?;
    let replies = data.threads.iter().rev().filter(|thread| !thread.archived).filter_map(|thread| {
        let preview = thread.incomplete_reply().is_some();
        let active = pending.as_ref().filter(|p| p.uncommitted_for(thread));
        let (run_id, state, has_preview) = if let Some(pending) = active {
            if parked {
                return None;
            }
            (
                pending.run.as_str(),
                State::Journalled,
                pending.is_resume() && preview,
            )
        } else if parked {
            (thread.parked_reply_run()?, State::Parked, preview)
        } else {
            (thread.resumable_run()?, State::Resumable, preview)
        };
        Some(Reply {
            thread_id: &thread.id,
            run_id,
            title: &thread.title,
            state,
            has_preview,
            question_index: active
                .is_none_or(PendingReply::is_resume)
                .then_some(thread.messages.len())
                .filter(|&index| thread.question_runs(index).is_some()),
        })
    });
    if json {
        let report = serde_json::json!({"current_thread":data.current,"replies":replies.collect::<Vec<_>>()});
        writeln!(out, "{report}")?;
    } else {
        writeln!(out, "目前對話\t{}", data.current)?;
        for reply in replies {
            let state = match reply.state {
                State::Resumable => "可接續",
                State::Journalled => "等待完成或復原",
                State::Parked => "已移出待接續",
            };
            writeln!(
                out,
                "{}\t{}\t{state}\t{}",
                reply.thread_id,
                reply.run_id,
                reply.title.escape_debug()
            )?;
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::store::{Message, Store};
    use serde_json::Value;

    #[test]
    fn reply_status_tracks_recovery_without_counting_an_old_journal() -> Result<()> {
        let directory = tempfile::tempdir()?;
        let path = directory.path();
        let read = |parked| -> Result<Value> {
            let mut output = Vec::new();
            write_status(&mut output, path, true, parked)?;
            Ok(serde_json::from_slice(&output)?)
        };
        let mut store = Store::open(path)?;
        let thread = store.desktop.current.clone();
        let first = store.begin_reply(
            thread.clone(),
            Message {
                role: "user".into(),
                content: "盤點設備".into(),
            },
        )?;
        let initial = read(false)?;
        assert_eq!(initial["current_thread"], thread);
        assert_eq!(initial["replies"][0]["state"], "journalled");
        assert_eq!(initial["replies"][0]["run_id"], first.run);
        assert!(initial["replies"][0]["question_index"].is_null());

        store.recover_reply()?;
        assert_eq!(read(false)?["replies"][0]["state"], "resumable");
        assert_eq!(read(false)?["replies"][0]["question_index"], 1);
        assert!(store.set_reply_parked(&thread, &first.run, true)?);
        assert_eq!(read(false)?["replies"], serde_json::json!([]));
        assert_eq!(read(true)?["replies"][0]["state"], "parked");
        assert_eq!(read(true)?["replies"][0]["run_id"], first.run);
        assert_eq!(read(true)?["replies"][0]["question_index"], 1);
        assert!(store.set_reply_parked(&thread, &first.run, false)?);
        assert_eq!(read(true)?["replies"], serde_json::json!([]));
        let resume = store.begin_reply_resume(&thread, &first.run)?.unwrap();
        assert_eq!(read(false)?["replies"][0]["run_id"], resume.run);
        assert_eq!(read(false)?["replies"][0]["question_index"], 1);
        let old = std::fs::read(path.join(PENDING_REPLY))?;
        store.finish_reply(resume, "已盤點".into())?;
        std::fs::write(path.join(PENDING_REPLY), old)?;
        assert_eq!(read(false)?["replies"], serde_json::json!([]));
        Ok(())
    }
}
