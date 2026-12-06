use super::{Store, load, replace_snapshot};
use serde::{Deserialize, Serialize};
use std::time::{Duration, Instant};

pub(crate) const REPLY_PREVIEW_LIMIT: usize = 12 * 1024;
const PREVIEW_FILE: &str = "pending-reply-preview.json";
const PREVIEW_INTERVAL: Duration = Duration::from_secs(1);

#[derive(Clone, Default, Serialize, Deserialize)]
pub(crate) struct ReplyPreview {
    pub(crate) text: String,
    #[serde(default)]
    pub(crate) truncated: bool,
}

#[derive(Serialize, Deserialize)]
struct Checkpoint {
    run: String,
    preview: ReplyPreview,
}

#[derive(Default)]
pub(crate) struct ReplyPreviewWriter {
    preview: ReplyPreview,
    dirty: bool,
    next_write: Option<Instant>,
}

impl ReplyPreviewWriter {
    pub(crate) fn append(&mut self, chunk: &str, store: &Store, run: &str) {
        if chunk.is_empty() || self.preview.truncated {
            return;
        }
        // 桌面的文字介面使用 NUL 結尾。替換內嵌字元以保留後續內容。
        let sanitized;
        let chunk = if chunk.contains('\0') {
            sanitized = chunk.replace('\0', "\u{fffd}");
            sanitized.as_str()
        } else {
            chunk
        };
        let remaining = REPLY_PREVIEW_LIMIT - self.preview.text.len();
        let end = crate::agent::utf8_prefix_len(chunk, remaining);
        self.preview.text.push_str(&chunk[..end]);
        self.preview.truncated = end < chunk.len();
        self.dirty = true;
        let now = Instant::now();
        if self.preview.truncated || self.next_write.is_none_or(|next| now >= next) {
            self.flush(store, run);
        }
    }

    pub(crate) fn flush(&mut self, store: &Store, run: &str) {
        if !self.dirty || self.preview.text.trim().is_empty() {
            return;
        }
        let data = Checkpoint {
            run: run.into(),
            preview: self.preview.clone(),
        };
        self.dirty = replace_snapshot(&store.dir, PREVIEW_FILE, &data)
            .and_then(|directory| Ok(directory.sync_all()?))
            .is_err();
        self.next_write = Some(Instant::now() + PREVIEW_INTERVAL);
    }

    pub(crate) fn reset(&mut self, store: &Store) -> anyhow::Result<()> {
        store.clear_reply_preview()?;
        *self = Self::default();
        Ok(())
    }
}

impl Store {
    pub(super) fn saved_reply_preview(&self, run: &str) -> Option<ReplyPreview> {
        let checkpoint = load::<Option<Checkpoint>>(&self.dir.join(PREVIEW_FILE))
            .ok()
            .flatten()?;
        (checkpoint.run == run
            && checkpoint.preview.text.len() <= REPLY_PREVIEW_LIMIT
            && !checkpoint.preview.text.trim().is_empty())
        .then_some(checkpoint.preview)
    }

    pub(super) fn clear_reply_preview(&self) -> anyhow::Result<()> {
        self.remove_reply_file(PREVIEW_FILE)
    }
}
