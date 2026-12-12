use super::{
    Session, conversation_export::snapshot, conversation_history::Position, default_data_directory,
};
use crate::{
    store::{ReadEdit, ReadUpdate, ThreadReadState},
    wire::CONVERSATION_EDIT,
};
use anyhow::{Context, Result, bail, ensure};
use std::path::PathBuf;

pub(super) fn fields(state: ThreadReadState) -> String {
    let position = state
        .first_unread
        .map_or_else(|| "-".to_owned(), |index| index.to_string());
    format!("{}\t{position}", state.revision)
}

impl Session {
    pub(super) fn mark_thread_read(
        &mut self,
        id: &str,
        revision: u32,
        edit: ReadEdit,
    ) -> Result<ReadUpdate> {
        let result = self.store.set_thread_read(id, revision, edit)?;
        if self.native_provider
            && let ReadUpdate::Saved(state) | ReadUpdate::Conflict(state) = result
        {
            self.wire.send(
                CONVERSATION_EDIT,
                &format!("read-state\t{id}\t{}", fields(state)),
            )?;
        }
        Ok(result)
    }

    pub(super) fn publish_delivered_read_state(&mut self) -> Result<()> {
        if self.native_provider {
            let thread = self.store.desktop.active()?;
            let state = thread.read_state();
            // 較早的未讀位置仍待檢視，不能由最新回覆的顯示收據一併清除。
            if state.first_unread == Some(thread.messages.len()) && !thread.messages.is_empty() {
                self.wire.send(
                    CONVERSATION_EDIT,
                    &format!("read-delivered\t{}\t{}", thread.id, fields(state)),
                )?;
            }
        }
        Ok(())
    }

    pub(super) fn acknowledge_reply_read(&mut self, input: &str) -> Result<()> {
        let Some((id, fields)) = input.split_once('\t') else {
            return Ok(());
        };
        let Some((revision, position)) = fields.split_once('\t') else {
            return Ok(());
        };
        let (Ok(revision), Ok(index @ 1..)) = (revision.parse::<u32>(), position.parse::<usize>())
        else {
            return Ok(());
        };
        let thread = self.store.desktop.active()?;
        let state = thread.read_state();
        if self.native_provider
            && id == thread.id
            && state.revision == revision
            && state.first_unread == Some(index)
            && thread.messages.len() == index
        {
            self.mark_thread_read(id, revision, ReadEdit::Read)?;
        }
        Ok(())
    }

    pub(super) fn open_unread_thread(&mut self, input: &str) -> Result<()> {
        let Some((id, revision)) = input.split_once('\t') else {
            return Ok(());
        };
        let Ok(revision) = revision.parse::<u32>() else {
            return Ok(());
        };
        if !self.native_provider || self.record_until.is_some() {
            return Ok(());
        }
        let thread = self
            .store
            .desktop
            .threads
            .iter()
            .find(|thread| thread.id == id && !thread.archived);
        let position = thread
            .map(|thread| thread.read_state())
            .filter(|state| state.revision == revision)
            .and_then(|state| state.first_unread);
        let Some(position) = position else {
            self.threads()?;
            return self.wire.send(b'S', "chat_read_conflict");
        };
        let position = if position == 0 {
            Position::After(0)
        } else {
            Position::Through(position)
        };
        self.store.select_thread(id)?;
        self.open_history_page(position)?;
        self.wire.send(b'K', "navigation")
    }
}

pub fn cli(args: impl Iterator<Item = String>) -> Result<()> {
    const USAGE: &str = "用法  agenticos --conversation-read-state [對話識別碼 | --unread] [--json] [--data-dir 目錄]\n      agenticos --conversation-read-state read|unread 對話識別碼 版本 [--json]";
    let (mut id, mut directory, mut unread, mut json) = (None, None, false, false);
    let mut args = args;
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--help" | "-h" => {
                println!("{USAGE}");
                return Ok(());
            }
            "--json" if !json => json = true,
            "--unread" if !unread => unread = true,
            "--data-dir" if directory.is_none() => {
                directory = Some(PathBuf::from(args.next().context(USAGE)?))
            }
            _ if id.is_none()
                && !arg.starts_with('-')
                && super::conversation_search::valid_id(&arg) =>
            {
                id = Some(arg)
            }
            _ => bail!("{USAGE}"),
        }
    }
    ensure!(!unread || id.is_none(), "{USAGE}");
    let data = snapshot(&directory.map_or_else(default_data_directory, Ok)?)?;
    let id = id.as_deref().unwrap_or(data.current.as_str());
    let items: Vec<_> = if unread {
        data.threads
            .iter()
            .rev()
            .filter(|thread| !thread.archived && thread.read_state().first_unread.is_some())
            .collect()
    } else {
        vec![
            data.threads
                .iter()
                .find(|thread| thread.id == id)
                .context("找不到對話")?,
        ]
    };
    let report = |thread: &crate::store::Thread| {
        serde_json::json!({"thread_id":thread.id, "title":thread.title,
            "archived":thread.archived, "read_state":thread.read_state()})
    };
    if json {
        let output = if unread {
            serde_json::Value::Array(items.into_iter().map(report).collect())
        } else {
            report(items[0])
        };
        println!("{output}");
    } else {
        for thread in items {
            println!("{}\t{}", thread.id, fields(thread.read_state()));
        }
    }
    Ok(())
}
