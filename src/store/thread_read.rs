//! 對話未讀位置和版本跟著原對話存檔。0 代表手動標為從頭未讀。
use super::{Store, Thread};
use anyhow::Result;
use serde::{Deserialize, Serialize};

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct ThreadReadState {
    pub revision: u32,
    pub first_unread: Option<usize>,
}

impl ThreadReadState {
    pub(super) fn is_default(&self) -> bool {
        *self == Self::default()
    }

    fn advance(&mut self) {
        self.revision = self.revision.wrapping_add(1).max(1);
    }

    pub(super) fn delivered(&mut self, index: usize) {
        self.first_unread.get_or_insert(index);
        self.advance();
    }
}

impl Thread {
    pub(crate) fn read_state(&self) -> ThreadReadState {
        let mut state = self.read_state;
        if let Some(index @ 1..) = state.first_unread
            && !self
                .messages
                .get(index - 1)
                .is_some_and(|message| message.role == "assistant")
        {
            state.first_unread = None;
        }
        state
    }
}

pub(crate) enum ReadEdit {
    Read,
    Unread,
}

impl ReadEdit {
    pub(crate) fn parse(value: &str) -> Option<Self> {
        match value {
            "read" => Some(Self::Read),
            "unread" => Some(Self::Unread),
            _ => None,
        }
    }
}

pub(crate) enum ReadUpdate {
    Saved(ThreadReadState),
    Conflict(ThreadReadState),
    Missing,
}

impl Store {
    pub(crate) fn set_thread_read(
        &mut self,
        id: &str,
        expected: u32,
        edit: ReadEdit,
    ) -> Result<ReadUpdate> {
        let Some(index) = self
            .desktop
            .threads
            .iter()
            .position(|thread| thread.id == id && !thread.archived)
        else {
            return Ok(ReadUpdate::Missing);
        };
        let mut state = self.desktop.threads[index].read_state();
        if state.revision != expected {
            return Ok(ReadUpdate::Conflict(state));
        }
        let position = match edit {
            ReadEdit::Read => None,
            ReadEdit::Unread => Some(0),
        };
        if state.first_unread != position {
            state.first_unread = position;
            state.advance();
            self.set_desktop_field(|desktop| &mut desktop.threads[index].read_state, state)?;
        }
        Ok(ReadUpdate::Saved(state))
    }
}
