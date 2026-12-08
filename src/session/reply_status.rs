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
}

#[derive(Serialize)]
struct Reply<'a> {
    thread_id: &'a str,
    run_id: &'a str,
    title: &'a str,
    state: State,
    has_preview: bool,
}

fn journal(directory: &Path) -> Result<Option<PendingReply>> {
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
    const USAGE: &str = "用法 agenticos --reply-status [--json] [--data-dir 目錄]";
    let mut json = false;
    let mut directory = None;
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--json" if !json => json = true,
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
    write_status(&mut io::stdout().lock(), &directory, json)
}

fn write_status(out: &mut impl Write, directory: &Path, json: bool) -> Result<()> {
    // 先開啟提問小檔，再讀已提交對話。回覆若已提交，遺留的小檔會被排除。
    let pending = journal(directory)?;
    let data = snapshot(directory)?;
    let replies = data.threads.iter().rev().filter_map(|thread| {
        let (run_id, state) =
            if let Some(pending) = pending.as_ref().filter(|p| p.uncommitted_for(thread)) {
                (pending.run.as_str(), State::Journalled)
            } else {
                (thread.resumable_run()?, State::Resumable)
            };
        Some(Reply {
            thread_id: &thread.id,
            run_id,
            title: &thread.title,
            state,
            has_preview: thread.incomplete_reply().is_some(),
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
        let read = || -> Result<Value> {
            let mut output = Vec::new();
            write_status(&mut output, path, true)?;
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
        let initial = read()?;
        assert_eq!(initial["current_thread"], thread);
        assert_eq!(initial["replies"][0]["state"], "journalled");
        assert_eq!(initial["replies"][0]["run_id"], first.run);

        store.recover_reply()?;
        assert_eq!(read()?["replies"][0]["state"], "resumable");
        let resume = store.begin_reply_resume(&thread, &first.run)?.unwrap();
        assert_eq!(read()?["replies"][0]["run_id"], resume.run);
        let old = std::fs::read(path.join(PENDING_REPLY))?;
        store.finish_reply(resume, "已盤點".into())?;
        std::fs::write(path.join(PENDING_REPLY), old)?;
        assert_eq!(read()?["replies"], serde_json::json!([]));
        Ok(())
    }
}
