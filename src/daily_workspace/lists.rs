//! 個人清單共用的本機儲存、文字驗證與翻頁邏輯。鎖檔與版本各自獨立。
use super::save;
use anyhow::{Context, Result, ensure};
use serde::{Serialize, de::DeserializeOwned};
use serde_json::Value;
use std::{
    fs::File,
    io::{self, Read},
    os::unix::fs::OpenOptionsExt,
    path::Path,
};

pub(super) const LISTS: usize = 24;
pub(super) const ITEMS: usize = 128;
pub(super) const BATCH: usize = 24;
pub(super) const PAGE: usize = 7;
const FILE_BYTES: u64 = 4 * 1024 * 1024;

pub(super) fn valid_text(s: &str, max: usize) -> bool {
    s.len() <= max
        && !s
            .chars()
            .any(|c| c.is_control() || matches!(c,'\u{2028}'..='\u{202e}'|'\u{2066}'..='\u{2069}'))
}

pub(super) fn valid_name(s: &str) -> bool {
    !s.trim().is_empty() && valid_text(s, 120)
}

pub(super) fn page<'a>(
    mut ids: impl ExactSizeIterator<Item = &'a str>,
    offset: usize,
    anchor_id: Option<String>,
) -> Result<(usize, usize)> {
    ensure!(
        offset <= ITEMS && (offset == 0 || anchor_id.is_none()),
        "分頁無效"
    );
    // 最後一頁勾完或刪完時，留在上一個仍有資料的頁面。
    let total = ids.len();
    let start = if let Some(id) = anchor_id {
        ids.position(|x| x == id).context("找不到定位物品")? / PAGE * PAGE
    } else if offset >= total {
        total.saturating_sub(1) / PAGE * PAGE
    } else {
        offset
    };
    let end = (start + PAGE).min(total);

    Ok((start, end))
}

// 每個請求只變更私有快照。所有欄位與批次驗證成功後才原子替換一次。
pub(super) fn transact<T: DeserializeOwned + Serialize>(
    dir: &Path,
    name: &str,
    read_only: bool,
    apply: impl FnOnce(Option<T>) -> Result<(Value, Option<T>)>,
) -> Result<Value> {
    let path = dir.join(format!("{name}.json"));
    let _lock = if read_only {
        None
    } else {
        let lock = File::options()
            .create(true)
            .write(true)
            .truncate(false)
            .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
            .mode(0o600)
            .open(dir.join(format!("{name}.lock")))?;
        ensure!(lock.metadata()?.is_file(), "清單鎖檔無效");
        lock.try_lock().context("清單忙碌中，請重試")?;
        Some(lock)
    };
    let book = match File::options()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(&path)
    {
        Ok(file) => {
            let meta = file.metadata()?;
            ensure!(meta.is_file() && meta.len() <= FILE_BYTES, "清單檔案無效");
            let reader = io::BufReader::new(file.take(FILE_BYTES + 1));
            Some(serde_json::from_reader(reader)?)
        }
        Err(e) if e.kind() == io::ErrorKind::NotFound => None,
        Err(e) => return Err(e.into()),
    };
    let (result, changed) = apply(book)?;
    if let Some(book) = changed {
        ensure!(!read_only, "不能寫入唯讀清單");
        save(&path, &book)?;
    }
    Ok(result)
}
