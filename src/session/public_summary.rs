//! 僅轉送模型公開摘要，在本次前景回覆結束時移除暫存檔。
use crate::responses::SummarySink;
use std::{
    io::Write,
    path::PathBuf,
    sync::{Arc, Mutex},
    time::{Duration, Instant},
};

struct Summary {
    file: PathBuf,
    text: String,
    saved: Option<Instant>,
}

impl Drop for Summary {
    fn drop(&mut self) {
        let _ = std::fs::remove_file(&self.file);
    }
}

impl Summary {
    fn append(&mut self, part: &str) -> std::io::Result<()> {
        if part.is_empty() {
            return Ok(());
        }
        self.text.push_str(part);
        if self.text.len() > 8192 {
            let cut = self.text.ceil_char_boundary(self.text.len() - 8192);
            self.text.drain(..cut);
        }
        if self
            .saved
            .is_some_and(|t| t.elapsed() < Duration::from_millis(250))
            && !part.ends_with('\n')
        {
            return Ok(());
        }
        let mut temp = tempfile::NamedTempFile::new_in(self.file.parent().unwrap())?;
        temp.write_all(self.text.as_bytes())?;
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
    writer(PathBuf::from(format!("/run/agenticos-summary-{uuid}")))
}

fn writer(file: PathBuf) -> SummarySink {
    let summary = Mutex::new(Summary {
        file,
        text: String::new(),
        saved: None,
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
    send("準備中");
    assert_eq!(std::fs::read_to_string(&path)?, "準備中");
    send(&format!("{}\n", "摘要".repeat(2000)));
    assert!(std::fs::read_to_string(&path)?.len() <= 8192);
    drop(send);
    assert!(!path.exists());
    Ok(())
}
