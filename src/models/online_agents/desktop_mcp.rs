//! 官方互動介面共用桌面帳號的 MCP。非互動推論仍由原本的工具迴圈派送。
use super::Client;
use anyhow::{Context, Result, ensure};
use serde_json::{Value, json};
use std::process::Command;

const BIN: &str = "/opt/agenticos/agenticos";
const ARGS: [&str; 2] = ["--mcp", "--desktop-agent"];

pub(super) fn configure(client: Client, cmd: &mut Command) -> Result<()> {
    match client {
        Client::Codex => {
            // 只覆寫這個工作階段的伺服器項目，保留其他伺服器及使用者指令。
            cmd.args([
                "-c",
                &format!(
                    "mcp_servers.agenticos={{command={:?},args={},tool_timeout_sec=1830}}",
                    BIN,
                    json!(ARGS)
                ),
            ]);
        }
        Client::Claude => {
            let config = json!({"mcpServers":{"agenticos":{"command":BIN,"args":ARGS}}});
            cmd.arg("--mcp-config").arg(config.to_string());
        }
        Client::Antigravity => {
            // agy 的 --settings 不載入 MCP。交由官方命令新增缺少的項目，不覆蓋使用者停用或自訂的設定。
            let home = cmd.get_current_dir().context("缺少桌面個人目錄")?;
            let path = home.join(".gemini/config/mcp_config.json");
            if path.try_exists()? {
                let data: Value = serde_json::from_reader(std::fs::File::open(path)?)?;
                ensure!(data.is_object(), "MCP 設定格式錯誤");
                if data["mcpServers"].get("agenticos").is_some() {
                    return Ok(());
                }
            }
            let mut add = client.launch()?.context("找不到 Antigravity")?;
            let (status, _, _) = crate::process::bounded_output_with_stderr(
                add.args(["mcp", "add", "agenticos", "--", BIN]).args(ARGS),
                None,
                16384,
                std::time::Instant::now() + std::time::Duration::from_secs(6),
            )?;
            ensure!(status.success(), "無法加入 AgenticOS MCP");
        }
    }
    Ok(())
}
