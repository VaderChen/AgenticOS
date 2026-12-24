//! 轉送本機模型的即時推理文字或線上模型公開摘要，在本次前景回覆結束時移除暫存檔。
use crate::models::responses::{Progress, SummarySink};
use std::{
    path::PathBuf,
    sync::{Arc, Mutex},
    time::{Duration, Instant},
};

struct Summary {
    file: PathBuf,
    text: String,
    saved: Option<Instant>,
    thinking: bool,
    phase: &'static str,
}

impl Drop for Summary {
    fn drop(&mut self) {
        let _ = std::fs::remove_file(&self.file);
    }
}

impl Summary {
    fn append(&mut self, event: Progress<'_>) -> std::io::Result<()> {
        let part = match event {
            Progress::Thinking => { self.thinking = true; self.phase = "thinking"; "" }
            Progress::Answering => { self.phase = "answering"; "" }
            Progress::Summary(text) => text,
        };
        let first = self.text.is_empty();
        self.text.push_str(part);
        if self.text.len() > 8192 {
            let cut = self.text.ceil_char_boundary(self.text.len() - 8192);
            self.text.drain(..cut);
        }
        if self
            .saved
            .is_some_and(|t| t.elapsed() < Duration::from_millis(250))
            && !first && !part.is_empty() && !part.ends_with('\n')
        {
            return Ok(());
        }
        let mut temp = tempfile::NamedTempFile::new_in(self.file.parent().unwrap())?;
        serde_json::to_writer(&mut temp, &serde_json::json!({
            "summary": self.text, "phase": self.phase, "reasoned": self.thinking
        }))?;
        temp.persist(&self.file)?;
        self.saved = Some(Instant::now());
        Ok(())
    }
}

#[cfg(target_os = "linux")]
pub(super) fn sink(run: &str) -> SummarySink {
    let Ok(uuid) = uuid::Uuid::parse_str(run) else {
        return Arc::new(|_| {});
    };
    writer(PathBuf::from(format!("/run/agenticos-progress-{uuid}")))
}

fn writer(file: PathBuf) -> SummarySink {
    let summary = Mutex::new(Summary {
        file,
        text: String::new(),
        saved: None,
        phase: "",
        thinking: false,
    });
    Arc::new(move |part| {
        if let Ok(mut summary) = summary.lock() {
            let _ = summary.append(part);
        }
    })
}

#[test]
fn web_conversation_summary_cleanup() -> anyhow::Result<()> {
    let dir = tempfile::tempdir()?;
    let path = dir.path().join("summary");
    let send = writer(path.clone());
    let read = || -> anyhow::Result<serde_json::Value> { Ok(serde_json::from_slice(&std::fs::read(&path)?)?) };
    send(Progress::Thinking);
    assert_eq!(read()?["phase"],"thinking");
    send(Progress::Summary("準備中"));
    assert_eq!(read()?["summary"], "準備中");
    send(Progress::Answering);
    assert_eq!(read()?["summary"], "準備中");
    assert_eq!(read()?["reasoned"], true);
    send(Progress::Summary(&format!("{}\n", "摘要".repeat(2000))));
    assert!(read()?["summary"].as_str().unwrap().len() <= 8192);
    drop(send);
    assert!(!path.exists());
    Ok(())
}
