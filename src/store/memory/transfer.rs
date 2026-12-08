//! 移轉使用者明確儲存的記憶，沿用目的地的對話和計畫設定。
use super::{MAX_ENTRIES, Memory, check_capacity, load, lock, save_entries, valid_key, valid_text};
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize, de};
use std::{
    collections::btree_map::Entry,
    fmt,
    fs::{File, OpenOptions},
    io::{self, Read, Write},
    os::unix::fs::OpenOptionsExt,
    path::Path,
};
use tempfile::NamedTempFile;

pub(super) fn export(directory: &Path, path: &Path) -> Result<()> {
    let data = super::backup(directory)?;
    if path == Path::new("-") {
        io::stdout().lock().write_all(&data)?;
        return Ok(());
    }
    let parent = path
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .unwrap_or(Path::new("."));
    let mut temp = NamedTempFile::new_in(parent)?;
    temp.write_all(&data)?;
    temp.as_file().sync_all()?;
    temp.persist_noclobber(path)
        .context("無法建立備份，請指定可寫入的新檔名")?;
    File::open(parent)?.sync_all()?;
    Ok(())
}

struct Backup(Memory);
impl<'de> Deserialize<'de> for Backup {
    fn deserialize<D: de::Deserializer<'de>>(decoder: D) -> Result<Self, D::Error> {
        struct Entries;
        impl<'de> de::Visitor<'de> for Entries {
            type Value = Backup;
            fn expecting(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
                f.write_str("鍵名唯一、內容為文字的記憶對照表")
            }
            fn visit_map<A: de::MapAccess<'de>>(self, mut map: A) -> Result<Backup, A::Error> {
                let mut entries = Memory::new();
                while let Some((key, text)) = map.next_entry::<String, String>()? {
                    if !valid_key(&key) || !valid_text(&text) {
                        return Err(de::Error::custom("記憶鍵或內容無效"));
                    }
                    if entries.insert(key, text).is_some() {
                        return Err(de::Error::custom("備份含有重複鍵名"));
                    }
                    if entries.len() > MAX_ENTRIES {
                        return Err(de::Error::custom("備份筆數超出上限"));
                    }
                }
                Ok(Backup(entries))
            }
        }
        decoder.deserialize_map(Entries)
    }
}

#[derive(Default, Serialize)]
struct ImportReport {
    added: Vec<String>,
    identical: Vec<String>,
    conflicts: Vec<String>,
    dry_run: bool,
}

fn merge(directory: &Path, input: impl Read, dry_run: bool) -> Result<ImportReport> {
    // 容許縮排和 Unicode 跳脫，並限制檔案與標準輸入的解析成本。
    const MAX_INPUT: usize = 64 * 1024;
    let mut bytes = Vec::new();
    input.take((MAX_INPUT + 1) as u64).read_to_end(&mut bytes)?;
    ensure!(bytes.len() <= MAX_INPUT, "備份超過 64 KiB");
    let Backup(entries) = serde_json::from_slice(&bytes).context("無法讀取全局記憶備份")?;
    let _lock = if dry_run {
        None
    } else {
        Some(lock(directory)?)
    };
    let mut current = load(directory)?;
    let mut report = ImportReport {
        dry_run,
        ..Default::default()
    };
    for (key, text) in entries {
        match current.entry(key) {
            Entry::Vacant(slot) => {
                report.added.push(slot.key().clone());
                slot.insert(text);
            }
            Entry::Occupied(slot) if slot.get() == &text => {
                report.identical.push(slot.key().clone())
            }
            Entry::Occupied(slot) => report.conflicts.push(slot.key().clone()),
        }
    }
    if dry_run {
        check_capacity(&current)?;
    } else if !report.added.is_empty() {
        save_entries(directory, &current)?;
    }
    Ok(report)
}

pub(super) fn import(directory: &Path, path: &Path, dry_run: bool, json: bool) -> Result<()> {
    let report = if path == Path::new("-") {
        merge(directory, io::stdin().lock(), dry_run)?
    } else {
        let file = OpenOptions::new()
            .read(true)
            .custom_flags(libc::O_NONBLOCK | libc::O_NOCTTY)
            .open(path)?;
        ensure!(
            file.metadata()?.is_file(),
            "請指定一般檔案或用 - 從標準輸入匯入"
        );
        merge(directory, file, dry_run)?
    };
    let mut out = io::stdout().lock();
    if json {
        serde_json::to_writer(&mut out, &report)?;
        writeln!(out)?;
    } else {
        let action = if dry_run { "預計新增" } else { "已新增" };
        writeln!(
            out,
            "{action} {} 筆，內容相同 {} 筆，同名衝突 {} 筆。",
            report.added.len(),
            report.identical.len(),
            report.conflicts.len()
        )?;
        if !report.conflicts.is_empty() {
            writeln!(
                out,
                "以下鍵名保留目的地內容　{}",
                report.conflicts.join("、")
            )?;
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    #[test]
    fn restore_checks_the_entire_backup_before_committing() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path();
        super::super::set(path, "local", "原有內容")?;
        let snapshot = path.join(super::super::FILE);
        let original = fs::read(&snapshot)?;
        let invalid: &[&[u8]] = &[
            br#"{"added":"first","added":"second"}"#,
            br#"{"added":"first","BAD":"entry"}"#,
            br#"{"added":"first"} {}"#,
            br#"{"added":"first","broken":null}"#,
        ];
        for backup in invalid {
            assert!(merge(path, *backup, false).is_err());
        }
        let full: Memory = (0..MAX_ENTRIES)
            .map(|i| (format!("entry-{i}"), "x".to_owned()))
            .collect();
        let bytes = serde_json::to_vec(&full)?;
        let large: Memory = (0..8)
            .map(|i| (format!("entry-{i}"), "x".repeat(600)))
            .collect();
        for input in [bytes, serde_json::to_vec(&large)?, vec![b' '; 65537]] {
            for preview in [true, false] {
                assert!(merge(path, input.as_slice(), preview).is_err());
            }
        }
        let held = lock(path)?;
        assert!(merge(path, br#"{"added":"new"}"#.as_slice(), false).is_err());
        drop(held);
        assert_eq!(original, fs::read(snapshot)?);
        Ok(())
    }

    #[test]
    fn transfer_merges_only_new_keys_and_preserves_local_settings() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("new-workspace");
        let file = dir.path().join("memory.json");
        let source = dir.path();
        super::super::set(source, "units", "距離用公里\n時間用 24 小時制")?;
        super::super::set(source, "lang", "繁體中文")?;
        export(source, &file)?;
        assert!(export(source, &file).is_err());
        let bytes = fs::read(&file)?;
        assert_eq!(
            merge(&path, bytes.as_slice(), true)?.added,
            ["lang", "units"]
        );
        assert!(!path.exists());
        super::super::set(&path, "lang", "日本語")?;
        super::super::set_chats_enabled(&path, false)?;
        super::super::set_plans_enabled(&path, true)?;
        let report = merge(&path, bytes.as_slice(), false)?;
        assert_eq!(report.conflicts, ["lang"]);
        assert_eq!(report.added, ["units"]);
        assert_eq!(load(&path)?["lang"], "日本語");
        assert_eq!(load(&path)?["units"], load(source)?["units"]);
        assert!(!super::super::chats_enabled(&path)? && super::super::plans_enabled(&path)?);
        let again = merge(&path, bytes.as_slice(), false)?;
        assert!(again.added.is_empty());
        assert_eq!(again.identical, ["units"]);
        Ok(())
    }
}
