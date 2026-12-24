//! 與供應商視窗共用站台控制程式，僅允許讀取狀態。
use anyhow::{Context, Result, ensure};
use serde_json::{Value, json};
use std::{
    net::SocketAddrV4,
    process::Command,
    sync::atomic::AtomicBool,
    time::{Duration, Instant},
};

pub(super) const CONTROL: &str = "/usr/local/sbin/agenticos-chat-web";

pub(super) fn read(until: Option<Instant>, stop: Option<&AtomicBool>) -> Result<Value> {
    let deadline = Instant::now() + Duration::from_secs(5);
    let (status, bytes) = crate::process::bounded_output(
        Command::new(CONTROL).arg("status"),
        &[],
        stop,
        1024,
        Some(until.map_or(deadline, |end| end.min(deadline))),
    )?;
    ensure!(status.success(), "無法查詢本站網頁對話服務");
    let report = parse(std::str::from_utf8(&bytes)?)?;
    Ok(json!({"exit_code":0,"stdout":report.to_string()}))
}

fn parse(output: &str) -> Result<Value> {
    let mut report = json!({});
    for line in output.lines() {
        let mut parts = line.split_ascii_whitespace();
        let url = parts.next().context("缺少服務網址")?;
        let (protocol, address) = url.split_once("://").context("無效服務網址")?;
        ensure!(
            matches!(protocol, "http" | "https") && report.get(protocol).is_none(),
            "無效或重複的服務"
        );
        let flag = |field: Option<&str>, name: &str| -> Result<bool> {
            Ok(field
                .and_then(|s| s.strip_prefix(name))
                .context("缺少服務狀態")?
                .parse()?)
        };
        let enabled = flag(parts.next(), "enabled=")?;
        let running = flag(parts.next(), "running=")?;
        ensure!(parts.next().is_none(), "多餘的服務欄位");
        // 舊版控制程式在無權讀取位址時會輸出空主機名稱。
        let endpoint = if let Some(port) = address.strip_prefix(':') {
            ensure!(port.parse::<u16>()? != 0, "無效服務連接埠");
            None
        } else {
            ensure!(
                address.parse::<SocketAddrV4>()?.port() != 0,
                "無效服務連接埠"
            );
            Some(url)
        };
        report[protocol] = json!({
            "url":endpoint, "enabled":enabled, "running":running,
            "startup_matches_runtime":enabled == running
        });
    }
    ensure!(
        report.get("http").is_some() && report.get("https").is_some(),
        "服務資料不完整"
    );
    Ok(report)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn web_chat_status_requires_both_protocols_and_exact_flags() -> Result<()> {
        let http = "http://192.0.2.1:8080 enabled=true running=false";
        let https = "https://:8443 enabled=false running=true";
        let report = parse(&format!("{https}\n{http}\n"))?;
        assert_eq!(report["http"]["enabled"], true);
        assert_eq!(report["http"]["running"], false);
        assert_eq!(report["https"]["running"], true);
        assert_eq!(report["https"]["startup_matches_runtime"], false);
        assert!(report["https"]["url"].is_null());
        for bad in [
            "",
            http,
            "http://x:8080 enabled=true running=true",
            "https://:8443 enabled=false running=?",
            "https://:8443 enabled=false running=false extra",
        ] {
            assert!(parse(&format!("{http}\n{bad}")).is_err());
        }
        Ok(())
    }
}
