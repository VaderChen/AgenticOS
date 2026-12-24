use crate::{
    plans::report::heading_text,
    store::{BranchOrigin, Message, ReplyPreview, Thread, null_default},
};
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use std::{
    env,
    fs::{File, OpenOptions},
    io::{self, BufReader, Read, Write},
    os::unix::fs::OpenOptionsExt,
    path::{Path, PathBuf},
};

fn messages(thread: &Thread) -> impl Iterator<Item = &Message> {
    thread
        .messages
        .iter()
        .filter(|message| message.visible())
}

fn markdown(out: &mut impl Write, thread: &Thread, language: &str, include_incomplete: bool) -> io::Result<()> {
    let (title, user, assistant) = match language {
        "zh-TW" => ("對話紀錄", "使用者", "助理"),
        "ja" => ("会話履歴", "ユーザー", "アシスタント"),
        "ko" => ("대화 기록", "사용자", "어시스턴트"),
        _ => ("Conversation", "User", "Assistant"),
    };
    let name = heading_text(&thread.title);
    writeln!(
        out,
        "# {}\n",
        if name.trim().is_empty() {
            title
        } else {
            name.trim()
        }
    )?;
    for message in messages(thread) {
        let speaker = if message.role == "user" {
            user
        } else {
            assistant
        };
        writeln!(out, "## {speaker}\n\n{}\n", message.content)?;
    }
    if let Some(preview) = include_incomplete.then(|| thread.incomplete_reply()).flatten() {
        let (heading, limit) = match language {
            "zh-TW" => ("未完成的回覆", "只保留這則回覆的開頭。"),
            "ja" => ("未完了の応答", "この応答の冒頭のみ保存されました。"),
            "ko" => ("완료되지 않은 응답", "이 응답의 앞부분만 저장되었습니다."),
            _ => ("Incomplete response", "Only the beginning of this response was saved."),
        };
        writeln!(out, "## {heading}\n")?;
        if preview.truncated {
            writeln!(out, "{limit}\n")?;
        }
        for line in preview.text.lines() {
            writeln!(out, "> {line}")?;
        }
    }
    Ok(())
}

#[derive(Default, Deserialize)]
#[serde(default, rename_all = "PascalCase")]
pub(super) struct Snapshot {
    pub(super) current: String,
    language: String,
    #[serde(deserialize_with = "null_default")]
    pub(super) threads: Vec<Thread>,
}

pub(super) fn open_snapshot(directory: &Path) -> Result<File> {
    // 服務以原子更名提交對話，直接讀取目前檔案可與正在執行的服務並用。
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK | libc::O_NOCTTY)
        .open(directory.join("desktop.json"))
        .context("無法開啟對話存檔")?;
    ensure!(file.metadata()?.is_file(), "對話存檔須為一般檔案");
    Ok(file)
}

pub(super) fn snapshot(directory: &Path) -> Result<Snapshot> {
    Ok(serde_json::from_reader(BufReader::new(open_snapshot(directory)?))?)
}

pub fn context_cli(mut args: impl Iterator<Item = String>) -> Result<()> {
    use crate::agent::{DIALOGUE_WINDOW_BYTES, LOCAL_DIALOGUE_WINDOW_BYTES, conversation_context};

    const USAGE: &str = "用法  agenticos --conversation-context [--thread 對話識別碼] [--summary] [--json] [--local] [--compare-bytes 4096,8192,16384] [--stdin-draft] [--data-dir 目錄]";
    let mut json = false;
    let mut local = false;
    let mut draft_input = false;
    let mut budgets = None;
    let mut directory = None;
    let mut thread_id = None;
    let mut show_summary = false;
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--json" if !json => json = true,
            "--local" if !local => local = true,
            "--stdin-draft" if !draft_input => draft_input = true,
            "--compare-bytes" if budgets.is_none() => {
                let values = args.next().context(USAGE)?;
                budgets = Some(values.split(',').take(8)
                    .map(|s| s.trim().parse::<usize>().context(USAGE))
                    .collect::<Result<Vec<_>>>()?);
            }
            "--data-dir" if directory.is_none() => directory = Some(PathBuf::from(args.next().context(USAGE)?)),
            "--thread" if thread_id.is_none() => thread_id = Some(args.next().context(USAGE)?),
            "--summary" if !show_summary => show_summary = true,
            "--help" | "-h" => {
                println!("{USAGE}");
                return Ok(());
            }
            _ => anyhow::bail!("{USAGE}"),
        }
    }
    let directory = match directory {
        Some(path) => path,
        None => default_data_directory()?,
    };
    let data = snapshot(&directory)?;
    let id = thread_id.as_deref().unwrap_or(&data.current);
    let thread = data.threads.iter().find(|thread| thread.id == id).context("找不到指定對話")?;
    let mut draft = String::new();
    if draft_input {
        io::stdin().lock().take(16 * 1024 + 1).read_to_string(&mut draft)?;
        ensure!(draft.len() <= 16 * 1024, "草稿超出 16 KiB");
    }
    let budget = if local { LOCAL_DIALOGUE_WINDOW_BYTES } else { DIALOGUE_WINDOW_BYTES };
    let memory = crate::store::load_global_memory_prompt(&directory)?;
    let context = conversation_context(&thread.messages, &draft, budget, memory.as_ref(), thread.checkpoint())?;
    let compaction_plan = super::context_compaction::plan(thread, &draft, memory.as_ref(), &context)?;
    let comparison = budgets.map(|values| super::context_compaction::compare(
        thread, &draft, memory.as_ref(), &context, &compaction_plan, values,
    )).transpose()?;
    let summary = show_summary.then(|| thread.checkpoint().map(|point| point.summary.as_str())).flatten();
    let mut out = io::stdout().lock();
    if json {
        #[derive(Serialize)]
        struct Report<'a> {
            #[serde(flatten)]
            context: crate::agent::ConversationContext,
            auto_compact: bool,
            compaction_plan: super::context_compaction::Plan,
            #[serde(skip_serializing_if = "Option::is_none")]
            comparison: Option<super::context_compaction::Comparison>,
            last_reply_usage: Option<&'a crate::models::prompt_usage::ReplyUsage>,
            conversation_usage: Option<crate::models::prompt_usage::ReplyUsage>,
            #[serde(skip_serializing_if = "Option::is_none")]
            local_inference: Option<serde_json::Value>,
            #[serde(skip_serializing_if = "Option::is_none")]
            summary: Option<&'a str>,
        }
        let last_reply_usage = thread.last_reply_usage.as_ref();
        serde_json::to_writer(&mut out, &Report {
            context, auto_compact: thread.auto_compact, compaction_plan, comparison, last_reply_usage, conversation_usage: thread.conversation_usage(), summary,
            local_inference: last_reply_usage.and_then(|usage| usage.inference.as_ref()).map(|sample| sample.report()),
        })?;
        writeln!(out)?;
    } else {
        writeln!(out, "歷史訊息  {} / {}", context.retained_history_messages, context.history_messages)?;
        writeln!(out, "透過摘要帶入  {} 則，略過完整原文  {} 則", context.summarized_history_messages, context.omitted_history_messages)?;
        writeln!(out, "自動摘要  {}，{}", if thread.auto_compact { "開啟" } else { "關閉" }, compaction_plan.description())?;
        if let Some(through) = context.compacted_through {
            writeln!(out, "已摘要至原始訊息第 {through} 則")?;
            if let Some(summary) = summary { writeln!(out, "{summary}")?; }
        }
        if context.recalled_history_messages > 0 {
            writeln!(out, "另附原文片段  {} 則（{}）",
                context.recalled_history_messages, context.recalled_read_cursors.join("、"))?;
        }
        writeln!(out, "對話預算  {} / {} 位元組", context.dialogue_bytes, context.budget_bytes)?;
        if let Some(report) = &comparison {
            writeln!(out, "比較容量（位元組）  已用  餘量  原文  摘要  略過  摘要計畫")?;
            for row in &report.items {
                writeln!(out, "{}  {}  {}  {}  {}  {}  {}", row.budget_bytes,
                    row.dialogue_bytes, row.remaining_bytes, row.retained_history_messages,
                    row.summarized_history_messages, row.omitted_history_messages,
                    row.compaction_plan.description())?;
            }
            if let Some(n) = report.smallest_fit_bytes {
                writeln!(out, "候選中不需額外摘要的最小容量  {n} 位元組")?;
            } else {
                writeln!(out, "候選容量皆需摘要或縮短內容")?;
            }
        }
        if context.global_memory_bytes > 0 {
            writeln!(out, "其中全局記憶  {} 位元組", context.global_memory_bytes)?;
        }
        if context.draft_included { writeln!(out, "已計入標準輸入的草稿")?; }
        let total = thread.conversation_usage();
        for (label, usage) in [("最近回覆", thread.last_reply_usage.as_ref()), ("本對話累計", total.as_ref())] {
            let Some(usage) = usage else { continue };
            if usage.reported_rounds == 0 {
                writeln!(out, "{label}未回報輸入 token（0/{} 回合）", usage.rounds)?;
            } else {
                writeln!(out, "{label}的輸入 token  {}（{}/{} 回合）",
                    usage.input_tokens, usage.reported_rounds, usage.rounds)?;
            }
            if let Some(read) = usage.output {
                writeln!(out, "{label}的輸出 token  {}（{}/{} 回合）",
                    read.output_tokens, read.reported_rounds, usage.rounds)?;
                if read.reasoning_rounds > 0 {
                    writeln!(out, "其中推理 token  {} / {}（{} 個回合回報）",
                        read.reasoning_tokens, read.reasoning_base_tokens, read.reasoning_rounds)?;
                }
            }
            if let Some(cache) = usage.cache {
                writeln!(out, "快取讀取 token  {} / {}（{} 個回合回報）",
                    cache.cached_tokens, cache.input_tokens, cache.reported_rounds)?;
            } else {
                writeln!(out, "供應商未回報快取讀值")?;
            }
        }
        if let Some(sample) = thread.last_reply_usage.as_ref().and_then(|usage| usage.inference.as_ref()) {
            let [model, backend] = sample.display_values();
            let [first, prompt, generation] = sample.display_metrics();
            write!(out, "本地推論  {model}")?;
            if backend != "-" {
                write!(out, " · {backend}")?;
            }
            writeln!(out)?;
            for (label, value, unit) in [
                ("首段文字", first, "ms"),
                ("提示處理", prompt, "token/s"),
                ("文字生成", generation, "token/s"),
            ] {
                if value == "-" {
                    writeln!(out, "{label}  —")?;
                } else {
                    writeln!(out, "{label}  {value} {unit}")?;
                }
            }
        }
    }
    Ok(())
}

pub(crate) fn default_data_directory() -> Result<PathBuf> {
    Ok(PathBuf::from(env::var_os("HOME").context("找不到個人資料夾")?).join(".local/share/agenticos"))
}

#[derive(Serialize)]
struct Entry<'a> {
    id: &'a str,
    title: &'a str,
    message_count: usize,
    #[serde(skip_serializing_if = "std::ops::Not::not")]
    archived: bool,
    #[serde(skip_serializing_if = "Option::is_none")]
    origin: Option<&'a BranchOrigin>,
}

fn summary(thread: &Thread) -> Entry<'_> {
    Entry {
        id: &thread.id,
        title: &thread.title,
        message_count: messages(thread).count(),
        archived: thread.archived,
        origin: thread.origin.as_ref(),
    }
}

fn output(out: &mut impl Write, data: &Snapshot, id: &str, json: bool, include_incomplete: bool) -> Result<()> {
    if id == "--list" {
        let entries = data.threads.iter().rev().map(summary);
        if json {
            serde_json::to_writer(&mut *out, &entries.collect::<Vec<_>>())?;
            writeln!(out)?;
        } else {
            for entry in entries {
                let title = entry.title.replace(char::is_control, " ");
                writeln!(out, "{}\t{}\t{title}", entry.id, entry.message_count)?;
            }
        }
        return Ok(());
    }
    let id = if id == "--current" { &data.current } else { id };
    let thread = data
        .threads
        .iter()
        .find(|thread| thread.id == id)
        .context("找不到對話")?;
    if json {
        #[derive(Serialize)]
        struct Conversation<'a> {
            id: &'a str,
            title: &'a str,
            messages: Vec<&'a Message>,
            #[serde(skip_serializing_if = "std::ops::Not::not")]
            archived: bool,
            #[serde(skip_serializing_if = "Option::is_none")]
            origin: Option<&'a BranchOrigin>,
            #[serde(skip_serializing_if = "Option::is_none")]
            incomplete_reply: Option<&'a ReplyPreview>,
        }
        let body = Conversation {
            id: &thread.id,
            title: &thread.title,
            messages: messages(thread).collect(),
            archived: thread.archived,
            origin: thread.origin.as_ref(),
            incomplete_reply: include_incomplete.then(|| thread.incomplete_reply()).flatten(),
        };
        serde_json::to_writer(&mut *out, &body)?;
        writeln!(out)?;
    } else {
        markdown(out, thread, &data.language, include_incomplete)?;
    }
    Ok(())
}

pub fn cli(mut args: impl Iterator<Item = String>) -> Result<()> {
    const USAGE: &str =
        "用法  agenticos --conversation-export [--json] [--include-incomplete] --list|--current|對話識別碼 [資料目錄]";
    let mut json = false;
    let mut include_incomplete = false;
    let id = loop {
        let arg = args.next().context(USAGE)?;
        match arg.as_str() {
            "-h" | "--help" => {
                println!("{USAGE}");
                return Ok(());
            }
            "--json" if !json => json = true,
            "--include-incomplete" if !include_incomplete => include_incomplete = true,
            _ => break arg,
        }
    };
    ensure!(
        !id.starts_with('-') || matches!(id.as_str(), "--list" | "--current"),
        "{USAGE}"
    );
    let directory = match args.next() {
        Some(path) => PathBuf::from(path),
        None => default_data_directory()?,
    };
    ensure!(args.next().is_none(), "{USAGE}");
    ensure!(!include_incomplete || id != "--list", "{USAGE}");
    output(&mut io::stdout().lock(), &snapshot(&directory)?, &id, json, include_incomplete)
}

#[cfg(target_os = "linux")]
pub(super) fn fits(thread: &Thread) -> bool {
    // 上限涵蓋標題及段落標記，避免為大型對話配置一份無法儲存的複本。
    messages(thread)
        .map(|message| message.content.len().saturating_add(64))
        .try_fold(
            thread.title.len().saturating_mul(2).saturating_add(64),
            |sum, bytes| {
                sum.checked_add(bytes)
                    .filter(|total| *total <= crate::plans::report::REPORT_LIMIT)
            },
        )
        .is_some_and(|size| size <= crate::plans::report::REPORT_LIMIT)
}

#[cfg(target_os = "linux")]
pub(super) fn save(
    thread: &Thread,
    language: &str,
    stop: &std::sync::atomic::AtomicBool,
) -> Result<String> {
    use crate::plans::report::{LocalReport, export_report};
    let mut data = Vec::new();
    markdown(&mut data, thread, language, false)?;
    export_report(LocalReport::Conversation, &thread.id, &data, stop)
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn conversation_exports_visible_messages_from_one_saved_snapshot() -> Result<()> {
        let home = tempfile::tempdir()?;
        let store = crate::store::Store::open(home.path())?;
        let text = json!({
            "Current": "selected", "Language": "zh-TW",
            "Threads": [
                {"ID": "previous", "Title": "其他對話\n名稱", "Messages": null},
                {"ID": "selected", "Title": "查詢 [系統]", "Messages": [
                    {"role": "user", "content": "先查看 2 TB"},
                    {"role": "assistant", "content": "結果\n\n```sh\ndf -h\n```"},
                    {"role": "tool", "content": "工具私密輸出"}
                ], "last_saved_run": "內部識別"}
            ],
            "Observations": [{"Result": "金庫內容"}]
        });
        std::fs::write(home.path().join("desktop.json"), serde_json::to_vec(&text)?)?;
        let data = snapshot(home.path())?;
        let mut out = Vec::new();
        output(&mut out, &data, "--current", false, false)?;
        let rendered = std::str::from_utf8(&out)?;
        assert!(rendered.starts_with("# 查詢 \\[系統\\]\n\n## 使用者"));
        assert!(rendered.contains("## 助理\n\n結果\n\n```sh\ndf -h\n```"));
        assert!(!rendered.contains("工具私密輸出"));
        out.clear();
        output(&mut out, &data, "selected", true, false)?;
        let value: serde_json::Value = serde_json::from_slice(&out)?;
        assert_eq!(
            value,
            json!({"id": "selected", "title": "查詢 [系統]",
             "messages": &text["Threads"][1]["Messages"].as_array().unwrap()[..2]})
        );
        out.clear();
        output(&mut out, &data, "--list", false, false)?;
        assert_eq!(
            std::str::from_utf8(&out)?,
            "selected\t2\t查詢 [系統]\nprevious\t0\t其他對話 名稱\n"
        );
        assert!(output(&mut out, &data, "missing", false, false).is_err());
        drop(store);
        Ok(())
    }

    #[test]
    fn incomplete_reply_export_requires_an_explicit_flag_and_preserves_history() -> Result<()> {
        let home = tempfile::tempdir()?;
        let mut store = crate::store::Store::open(home.path())?;
        let pending = store.begin_reply(store.desktop.current.clone(), Message {
            role: "user".into(), content: "列出待辦事項".into(),
        })?;
        let mut writer = crate::store::ReplyPreviewWriter::default();
        writer.append("等待核對 \0之後的文字", &store, &pending.run);
        store.recover_reply()?;
        let data = snapshot(home.path())?;
        let mut out = Vec::new();
        output(&mut out, &data, "--current", true, false)?;
        let value: serde_json::Value = serde_json::from_slice(&out)?;
        assert_eq!(value["messages"].as_array().unwrap().len(), 1);
        assert!(value.get("incomplete_reply").is_none());
        out.clear();
        output(&mut out, &data, "--current", true, true)?;
        let value: serde_json::Value = serde_json::from_slice(&out)?;
        assert_eq!(value["incomplete_reply"], json!({"text":"等待核對 �之後的文字","truncated":false}));
        assert_eq!(value["messages"].as_array().unwrap().len(), 1);
        out.clear();
        output(&mut out,&data,"--current",false,true)?;
        assert!(std::str::from_utf8(&out)?.contains("> 等待核對 �之後的文字"));
        Ok(())
    }
}
