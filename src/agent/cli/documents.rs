//! 與文件編輯器使用相同的桌面帳號、版本識別與原子寫入協定。
use anyhow::{Context, Result, bail, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
    path::Path,
    sync::atomic::AtomicBool,
    time::{Duration, Instant},
};

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Page {
    #[serde(default)]
    offset: usize,
    revision: Option<String>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Create {
    text: String,
    #[serde(default)]
    bom: bool,
    #[serde(default)]
    crlf: bool,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Edit {
    revision: String,
    start: usize,
    end: usize,
    text: String,
}

pub(super) fn run(
    name: &str,
    path: &str,
    raw: &str,
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
) -> Result<Value> {
    ensure!(Path::new(path).is_absolute(), "請指定文件絕對路徑");
    ensure!(raw.len() <= 512 * 1024, "文件要求過長");
    let deadline = Instant::now() + Duration::from_secs(10);
    let deadline = until.map_or(deadline, |t| t.min(deadline));
    let invoke = |action: &str, parameter: Option<&str>, text: &str| -> Result<String> {
        ensure!(
            Instant::now() < deadline
                && !stop.is_some_and(|s| s.load(std::sync::atomic::Ordering::Acquire)),
            "操作已取消或逾時"
        );
        let (mut cmd, _) = crate::desktop::desktop_account::command()?;
        cmd.args(["--files", "--ui", action, path]);
        if let Some(p) = parameter {
            ensure!(
                text.len() <= 512 * 1024 && !text.contains('\r'),
                "請使用 LF 換行，文件上限為 512 KiB"
            );
            cmd.arg(p).arg(text.len().to_string());
        }
        let (status, data) = crate::process::bounded_output(
            &mut cmd,
            text.as_bytes(),
            stop,
            544 * 1024,
            Some(deadline),
        )?;
        ensure!(status.success(), "文件程序未完成");
        let reply = String::from_utf8(data)?;
        if let Some(code) = reply.strip_prefix("E\t") {
            bail!("文件操作失敗（{}）", code.trim());
        }
        Ok(reply)
    };
    let write = |action: &str, parameter: &str, text: &str| -> Result<Value> {
        let result = invoke(action, Some(parameter), text)?;
        let (status, revision) = result
            .lines()
            .next()
            .and_then(|line| line.split_once('\t'))
            .context("儲存回覆無效")?;
        ensure!(matches!(status, "S" | "U"), "文件未儲存");
        Ok(json!({"saved":true,"synced":status=="S","revision":revision,"bytes":text.len()}))
    };
    if name == "document_create" {
        let c: Create = serde_json::from_str(raw)?;
        let format = u8::from(c.bom) + 2 * u8::from(c.crlf);
        return write("document-copy", &format.to_string(), &c.text);
    }
    let mut data = invoke("document-read", None, "")?;
    let mut lines = data.splitn(4, '\n');
    let (revision, format) = lines
        .next()
        .and_then(|s| s.strip_prefix("T\t"))
        .and_then(|s| s.split_once('\t'))
        .context("文件版本無效")?;
    let format = format.parse::<u8>()?;
    let revision = revision.to_owned();
    let text = lines.nth(2).context("文件內容無效")?;
    if name == "document_read" {
        let page: Page = serde_json::from_str(raw)?;
        ensure!(
            page.offset == 0 || page.revision.is_some(),
            "續讀請提供 revision"
        );
        ensure!(
            page.revision.is_none_or(|r| r == revision),
            "文件已變更，請重新讀取"
        );
        ensure!(
            text.is_char_boundary(page.offset),
            "讀取起點不是有效的 UTF-8 邊界"
        );
        let mut end = (page.offset + 4096).min(text.len());
        while !text.is_char_boundary(end) {
            end -= 1;
        }
        return Ok(
            json!({"revision":revision,"bytes":text.len(),"bom":format&1!=0,"crlf":format&2!=0,
            "offset":page.offset,"next_offset":(end<text.len()).then_some(end),"text":&text[page.offset..end]}),
        );
    }
    ensure!(name == "document_update", "未知文件操作");
    let edit: Edit = serde_json::from_str(raw)?;
    ensure!(edit.revision == revision, "文件已變更，請重新讀取");
    ensure!(
        text.get(edit.start..edit.end).is_some(),
        "編輯範圍超出文件或切斷 UTF-8 字元"
    );
    let prefix = data.len() - text.len();
    data.drain(..prefix);
    data.replace_range(edit.start..edit.end, &edit.text);
    write("document-save", &revision, &data)
}
