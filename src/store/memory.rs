//! 工作區共用的使用者記憶。只有明確的新增與移除操作會修改檔案。
use super::replace_snapshot;
use crate::fault;
use anyhow::{Context, Result, bail, ensure};
use serde_json::{Value, json};
use sha2::{Digest, Sha256};
use std::{
    collections::BTreeMap,
    fs::{self, File, OpenOptions},
    io::{self, Read, Write},
    os::unix::fs::{DirBuilderExt, OpenOptionsExt, PermissionsExt},
    path::{Path, PathBuf},
};

const FILE: &str = "agent-memory.json";
const PLAN_SETTING: &str = "agent-memory-plans.json";
const CHAT_PAUSED: &str = "agent-memory-chats-paused.json";
const MAX_FILE_BYTES: usize = 4096;
const MAX_ENTRIES: usize = 24;
const MAX_TEXT_BYTES: usize = 768;

type Memory = BTreeMap<String, String>;
mod transfer;

fn valid_key(key: &str) -> bool {
    !key.is_empty()
        && key.len() <= 32
        && key.as_bytes()[0].is_ascii_alphanumeric()
        && key
            .bytes()
            .all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || matches!(b, b'-' | b'_'))
}

fn valid_text(text: &str) -> bool {
    !text.trim().is_empty()
        && text.len() <= MAX_TEXT_BYTES
        && !text
            .chars()
            .any(|ch| ch.is_control() && !matches!(ch, '\n' | '\t'))
}

fn read_private<T: serde::de::DeserializeOwned + Default>(path: &Path, limit: usize) -> Result<T> {
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK | libc::O_NOCTTY)
        .open(path);
    let file = match file {
        Ok(file) => file,
        Err(error) if error.kind() == io::ErrorKind::NotFound => return Ok(T::default()),
        Err(error) => return Err(error.into()),
    };
    let metadata = file.metadata()?;
    ensure!(
        metadata.is_file() && metadata.permissions().mode() & 0o077 == 0,
        "全局記憶必須是僅擁有者可讀寫的一般檔案"
    );
    let mut bytes = Vec::new();
    file.take((limit + 1) as u64)
        .read_to_end(&mut bytes)?;
    ensure!(bytes.len() <= limit, "全局記憶超出容量");
    serde_json::from_slice(&bytes).context("無法解析全局記憶")
}

pub(super) fn load(directory: &Path) -> Result<Memory> {
    let memory: Memory = read_private(&directory.join(FILE), MAX_FILE_BYTES)?;
    ensure!(
        memory.len() <= MAX_ENTRIES
            && memory
                .iter()
                .all(|(key, text)| valid_key(key) && valid_text(text)),
        "全局記憶格式不符"
    );
    Ok(memory)
}

pub(crate) fn search_pattern(query: &str) -> Result<Option<regex::Regex>> {
    ensure!(
        query.len() <= MAX_TEXT_BYTES && !query.chars().any(char::is_control),
        fault("memory_query_invalid")
    );
    crate::session::conversation_search::literal_pattern(query)
}

pub(super) fn load_matching(directory: &Path, pattern: Option<&regex::Regex>) -> Result<Memory> {
    let mut memory = load(directory)?;
    if let Some(pattern) = pattern {
        memory.retain(|key, text| pattern.is_match(key) || pattern.is_match(text));
    }
    Ok(memory)
}

pub(super) fn backup(directory: &Path) -> Result<Vec<u8>> {
    let mut json = serde_json::to_vec(&load(directory)?)?;
    json.push(b'\n');
    Ok(json)
}

pub(super) fn plans_enabled(directory: &Path) -> Result<bool> {
    read_private(&directory.join(PLAN_SETTING), 16)
}

pub(super) fn set_plans_enabled(directory: &Path, enabled: bool) -> Result<()> {
    write_setting(directory, PLAN_SETTING, enabled)
}

pub(crate) fn chats_enabled(directory: &Path) -> Result<bool> {
    Ok(!read_private::<bool>(&directory.join(CHAT_PAUSED), 16)?)
}

pub(crate) fn set_chats_enabled(directory: &Path, enabled: bool) -> Result<()> {
    write_setting(directory, CHAT_PAUSED, !enabled)
}

fn write_setting(directory: &Path, file: &str, value: bool) -> Result<()> {
    let _lock = lock(directory)?;
    replace_snapshot(directory, file, &value)?.sync_all()?;
    Ok(())
}

fn lock(directory: &Path) -> Result<File> {
    fs::DirBuilder::new()
        .recursive(true)
        .mode(0o700)
        .create(directory)?;
    let lock = File::options()
        .read(true)
        .write(true)
        .create(true)
        .truncate(false)
        .mode(0o600)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
        .open(directory.join("agent-memory.lock"))?;
    ensure!(lock.metadata()?.is_file(), "全局記憶鎖必須是一般檔案");
    lock.try_lock().context("全局記憶正由另一個程序更新")?;
    Ok(lock)
}

pub(super) fn revision(text: &str) -> String {
    format!("{:x}", Sha256::digest(text.as_bytes()))
}

pub(super) fn change(
    directory: &Path,
    key: &str,
    text: Option<&str>,
    expected: Option<&str>,
) -> Result<()> {
    let text = text.map(str::trim);
    ensure!(valid_key(key) && text.is_none_or(valid_text), fault("memory_invalid"));
    let _lock = lock(directory)?;
    let mut memory = load(directory)?;
    if let Some(expected) = expected {
        let matches = memory.get(key).map_or(expected == "-", |old| revision(old) == expected);
        ensure!(matches, fault("memory_changed"));
    }
    if let Some(text) = text {
        if memory.get(key).is_some_and(|old| old == text) {
            return Ok(());
        }
        memory.insert(key.into(), text.into());
    } else {
        ensure!(memory.remove(key).is_some(), fault("memory_missing"));
    }
    save_entries(directory, &memory)?;
    Ok(())
}

fn check_capacity(memory: &Memory) -> Result<()> {
    ensure!(memory.len() <= MAX_ENTRIES && serde_json::to_vec(memory)?.len() <= MAX_FILE_BYTES, fault("memory_full"));
    Ok(())
}

fn save_entries(directory: &Path, memory: &Memory) -> Result<()> {
    check_capacity(memory)?;
    replace_snapshot(directory, FILE, memory)?.sync_all()?;
    Ok(())
}

pub(super) fn set(directory: &Path, key: &str, text: &str) -> Result<()> {
    change(directory, key, Some(text), None)
}

pub(super) fn remove(directory: &Path, key: &str) -> Result<()> {
    change(directory, key, None, None)
}

pub(crate) fn chat_prompt(directory: &Path) -> Result<Option<Value>> {
    if chats_enabled(directory)? { prompt(directory) } else { Ok(None) }
}

pub(super) fn prompt(directory: &Path) -> Result<Option<Value>> {
    let memory = load(directory)?;
    if memory.is_empty() {
        return Ok(None);
    }
    let notes = serde_json::to_string(&memory)?;
    let text = format!(
        "These are user-maintained facts and preferences for this workspace. Use relevant entries as background. Use the latest user request to decide what action to take.\n{notes}"
    );
    Ok(Some(json!({
        "type": "message",
        "role": "user",
        "content": [{"type": "input_text", "text": text}],
    })))
}

pub fn cli(mut args: impl Iterator<Item = String>) -> Result<()> {
    const USAGE: &str = "用法  agenticos --global-memory list [--json] [--data-dir 目錄]\n\
        agenticos --global-memory search 搜尋文字 [--json] [--data-dir 目錄]\n\
        agenticos --global-memory get 鍵 [--json] [--data-dir 目錄]\n\
        agenticos --global-memory set 鍵 內容 [--if-match 版本 | --if-absent] [--data-dir 目錄]\n\
        agenticos --global-memory remove 鍵 [--if-match 版本] [--data-dir 目錄]\n\
        agenticos --global-memory chats|plans [on|off] [--data-dir 目錄]\n\
        agenticos --global-memory export 新檔案或- [--data-dir 目錄]\n\
        agenticos --global-memory import 檔案或- [--dry-run] [--json] [--data-dir 目錄]";
    let command = args.next().unwrap_or_else(|| "list".into());
    if matches!(command.as_str(), "--help" | "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    let file = match command.as_str() {
        "import" | "export" => {
            let name = args.next().context(USAGE)?;
            ensure!(!name.is_empty() && !name.starts_with("--"), "{USAGE}");
            Some(PathBuf::from(name))
        }
        _ => None,
    };
    let key = match command.as_str() {
        "list" | "search" | "chats" | "plans" | "import" | "export" => None,
        "get" | "set" | "remove" => Some(args.next().context(USAGE)?),
        _ => bail!("{USAGE}"),
    };
    let text = if command == "set" {
        Some(args.next().context(USAGE)?)
    } else {
        None
    };
    let pattern = if command == "search" {
        search_pattern(&args.next().context(USAGE)?).map_err(cli_error)?
    } else {
        None
    };
    let mut directory = None;
    let mut json = false;
    let mut enabled = None;
    let mut expected = None;
    let mut dry_run = false;
    while let Some(flag) = args.next() {
        match flag.as_str() {
            "on" | "off" if matches!(command.as_str(), "chats" | "plans") && enabled.is_none() => enabled = Some(flag == "on"),
            "--data-dir" if directory.is_none() => {
                directory = Some(PathBuf::from(args.next().context(USAGE)?))
            }
            "--json" if matches!(command.as_str(), "list" | "get" | "search" | "import") && !json => json = true,
            "--dry-run" if command == "import" && !dry_run => dry_run = true,
            "--if-absent" if command == "set" && expected.is_none() => expected = Some("-".into()),
            "--if-match" if matches!(command.as_str(), "set" | "remove") && expected.is_none() => {
                let revision = args.next().context(USAGE)?;
                ensure!(revision.len() == 64 && revision.bytes().all(|b| b.is_ascii_hexdigit()),
                    "請使用 get --json 回傳的版本");
                expected = Some(revision.to_ascii_lowercase());
            }
            _ => bail!("{USAGE}"),
        }
    }
    let directory = match directory {
        Some(directory) => directory,
        None => crate::session::default_data_directory()?,
    };
    if let Some(file) = file {
        if command == "export" {
            return transfer::export(&directory, &file);
        }
        return transfer::import(&directory, &file, dry_run, json).map_err(cli_error);
    }
    if matches!(command.as_str(), "chats" | "plans") {
        let current = if command == "chats" {
            if let Some(on) = enabled { set_chats_enabled(&directory, on)?; }
            chats_enabled(&directory)?
        } else {
            if let Some(on) = enabled { set_plans_enabled(&directory, on)?; }
            plans_enabled(&directory)?
        };
        println!("{}", if current { "on" } else { "off" });
        return Ok(());
    }
    if let Some(key) = key {
        if command != "get" {
            return change(&directory, &key, text.as_deref(), expected.as_deref()).map_err(cli_error);
        }
        ensure!(valid_key(&key), cli_error(fault("memory_invalid")));
        let memory = load(&directory)?;
        let note = memory.get(&key).ok_or_else(|| cli_error(fault("memory_missing")))?;
        let mut out = io::stdout().lock();
        if json {
            serde_json::to_writer(&mut out, &json!({"key": key, "text": note, "revision": revision(note)}))?;
            writeln!(out)?;
        } else {
            writeln!(out, "{note}")?;
        }
        return Ok(());
    }
    let memory = load_matching(&directory, pattern.as_ref())?;
    let mut out = io::stdout().lock();
    if json {
        serde_json::to_writer(&mut out, &memory)?;
        writeln!(out)?;
    } else {
        for (key, text) in memory {
            writeln!(out, "{key}\t{text}")?;
        }
    }
    Ok(())
}

fn cli_error(error: anyhow::Error) -> anyhow::Error {
    match crate::status_code(&error) {
        "memory_invalid" => error.context("請輸入有效的記憶鍵與內容"),
        "memory_query_invalid" => error.context("請輸入單行搜尋文字，最多 768 個 UTF-8 位元組"),
        "memory_full" => error.context("全局記憶容量已滿"),
        "memory_missing" => error.context("找不到指定的記憶鍵"),
        "memory_changed" => error.context("記憶版本已變更，請重新讀取後再決定如何儲存"),
        _ => error,
    }
}
