//! 官方 App 持有登入狀態。只讀取狀態命令，對話與工具的權限仍由 AgenticOS 管理。
use crate::{
    process,
    models::responses::{self, Model, Round},
};
use anyhow::{Context, Result, bail, ensure};
use serde_json::{Value, json};
use std::{
    path::PathBuf,
    process::Command,
    sync::{Arc, atomic::AtomicBool},
    time::{Duration, Instant},
};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum Client {
    Codex,
    Claude,
    Antigravity,
}

#[cfg(target_os = "linux")]
#[path = "desktop_mcp.rs"]
mod desktop_mcp;

impl Client {
    pub fn parse(id: &str) -> Result<Self> {
        match id {
            "codex" => Ok(Self::Codex),
            "claude" => Ok(Self::Claude),
            "agy" => Ok(Self::Antigravity),
            _ => bail!("未知的帳號工具"),
        }
    }
    pub fn command(self) -> &'static str {
        match self {
            Self::Codex => "codex",
            Self::Claude => "claude",
            Self::Antigravity => "agy",
        }
    }
    pub fn label(self) -> &'static str {
        match self {
            Self::Codex => "OpenAI Codex",
            Self::Claude => "Claude Code",
            Self::Antigravity => "Google Antigravity",
        }
    }
    fn launch(self) -> Result<Option<Command>> {
        #[cfg(target_os = "linux")]
        let home = crate::desktop::desktop_account::command()?.1;
        #[cfg(not(target_os = "linux"))]
        let home = PathBuf::from(std::env::var_os("HOME").context("找不到個人資料夾")?);
        let mut dirs = vec![
            home.join(".local/bin"),
            PathBuf::from("/usr/local/bin"),
            PathBuf::from("/usr/bin"),
            PathBuf::from("/bin"),
        ];
        #[cfg(target_os="macos")]
        dirs.extend(["/opt/homebrew/bin","/Applications/ChatGPT.app/Contents/Resources/codex-cli/CodexCLI.app/Contents/MacOS"].map(PathBuf::from));
        #[cfg(target_os = "linux")]
        dirs.push(PathBuf::from("/opt/agenticos/bin"));
        let Some(path) = dirs
            .iter()
            .map(|d| d.join(self.command()))
            .find(|p| super::executable(p))
        else {
            return Ok(None);
        };
        #[cfg(target_os = "linux")]
        let mut cmd = crate::desktop::desktop_account::command_for(&path)?.0;
        #[cfg(not(target_os = "linux"))]
        let mut cmd = {
            let mut c = Command::new(path);
            c.env_clear().env("HOME", &home);
            c
        };
        cmd.current_dir(&home)
            .env("PATH", std::env::join_paths(dirs)?)
            .env("LANG", "C.UTF-8")
            .env("NO_COLOR", "1");
        Ok(Some(cmd))
    }
    // 與 terminal.c 的 admin_agent 同步。只有桌面入口及明確的桌面狀態查詢使用此設定。
    fn desktop_admin(self) -> bool {
        #[cfg(not(target_os = "linux"))]
        return false;
        #[cfg(target_os = "linux")]
        {
            use std::io::Read;
            use std::os::unix::fs::{MetadataExt, OpenOptionsExt};
            if unsafe { libc::geteuid() } != 0 {
                return false;
            }
            let dir = std::path::Path::new("/etc/agenticos");
            if !dir.symlink_metadata().is_ok_and(|m| m.is_dir() && m.uid() == 0 && m.mode() & 0o022 == 0) {
                return false;
            }
            let Ok(file) = std::fs::OpenOptions::new()
                .read(true)
                .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK)
                .open(dir.join("desktop-agent-root"))
            else { return false };
            if !file.metadata().is_ok_and(|m| m.is_file() && m.uid() == 0 && m.mode() & 0o022 == 0) {
                return false;
            }
            let mut value = Vec::new();
            file.take(16).read_to_end(&mut value).is_ok()
                && value.strip_suffix(b"\n").unwrap_or(&value) == self.command().as_bytes()
        }
    }

    fn desktop_command(self) -> Result<Option<Command>> {
        self.command_for_scope(self.desktop_admin())
    }

    fn command_for_scope(self, admin: bool) -> Result<Option<Command>> {
        #[cfg(not(target_os = "linux"))]
        debug_assert!(!admin);
        #[cfg(target_os = "linux")]
        if admin {
            use std::os::unix::fs::MetadataExt;
            let id = self.command();
            let path = PathBuf::from("/usr/local/bin").join(id);
            for item in path.ancestors().chain([std::path::Path::new("/root")]) {
                let meta = std::fs::symlink_metadata(item)?;
                ensure!(meta.uid() == 0 && meta.mode() & 0o022 == 0
                    && if item == path { meta.is_file() && meta.mode() & 0o111 != 0 } else { meta.is_dir() },
                    "管理模式需要系統安裝的官方程式與受保護的目錄");
            }
            let mut app = Command::new(path);
            app.env_clear().current_dir("/root").env("HOME","/root")
                .env("USER","root").env("LOGNAME","root").env("LANG","C.UTF-8")
                .env("PATH","/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin");
            return Ok(Some(app));
        }
        self.launch()
    }

    #[cfg(target_os="linux")]
    pub(crate) fn interactive(self, login: bool) -> Result<()> {
        use std::os::unix::process::CommandExt;
        let mut cmd = if !login && unsafe { libc::geteuid() } == 0 {
            let admin = self.desktop_admin();
            ensure!(admin, "尚未授權此桌面 Agent");
            self.command_for_scope(admin)?.context("找不到官方 Agent")?
        } else {
            self.launch()?.context("找不到官方 Agent")?
        };
        if login {
            if matches!(self, Self::Claude) {
                cmd.arg("auth");
            }
            cmd.arg("login");
        } else if let Err(e) = desktop_mcp::configure(self, &mut cmd) {
            eprintln!("本機工具未能連線，仍可使用官方 Agent。{e}");
        }
        Err(cmd.env_remove("NO_COLOR")
            .env("TERM", "xterm-256color")
            .env("COLORTERM", "truecolor")
            .env("SHELL", "/bin/sh")
            .exec()
            .into())
    }
    #[cfg(any(target_os="linux", test))]
    #[cfg_attr(not(target_os="linux"), allow(dead_code))]
    pub(crate) fn program(self) -> Option<PathBuf> {
        self.launch().ok().flatten().map(|c| PathBuf::from(c.get_program()))
    }
    #[cfg(any(target_os = "linux", test))]
    pub(crate) fn runnable(self) -> bool {
        Self::check_version(self.launch())
    }
    pub(crate) fn desktop_runnable(self) -> bool {
        Self::check_version(self.desktop_command())
    }
    fn check_version(command: Result<Option<Command>>) -> bool {
        let Ok(Some(mut cmd)) = command else { return false };
        process::bounded_output_with_stderr(
            cmd.arg("--version"), None, 32768, Instant::now() + Duration::from_secs(12)
        ).is_ok_and(|(status, _, _)| status.success())
    }
    pub fn login(self) -> &'static str {
        self.check_login(self.launch())
    }
    pub(crate) fn desktop_login(self) -> &'static str {
        self.desktop_status().1
    }
    pub(crate) fn desktop_status(self) -> (&'static str, &'static str) {
        let admin = self.desktop_admin();
        let scope = if admin { "root" } else { "user" };
        (scope, self.check_login(self.command_for_scope(admin)))
    }
    fn check_login(self, command: Result<Option<Command>>) -> &'static str {
        let mut cmd = match command {
            Ok(Some(c)) => c,
            Ok(None) => return "missing",
            Err(_) => return "unknown",
        };
        let args: &[&str] = match self {
            Self::Codex => &["login", "status"],
            Self::Claude => &["auth", "status", "--json"],
            Self::Antigravity => &["login", "--status"],
        };
        let Ok((status, stdout, stderr)) = process::bounded_output_with_stderr(
            cmd.args(args),
            None,
            32768,
            Instant::now() + Duration::from_secs(5),
        ) else {
            return "unknown";
        };
        self.classify(status.success(), &stdout, &stderr)
    }
    fn classify(self, success: bool, out: &[u8], err: &[u8]) -> &'static str {
        if self == Self::Claude {
            let Ok(v) = serde_json::from_slice::<Value>(out) else {
                return "unknown";
            };
            return match (v["loggedIn"].as_bool(), v["authMethod"].as_str()) {
                (Some(false), _) => "signed-out",
                (Some(true), Some("claude.ai" | "oauth")) if success => "signed-in",
                (Some(true), Some("api_key" | "apiKey" | "api-key")) => "key",
                _ => "unknown",
            };
        }
        let text = format!(
            "{}\n{}",
            String::from_utf8_lossy(out),
            String::from_utf8_lossy(err)
        )
        .to_ascii_lowercase();
        if text.contains("not logged in")
            || text.contains("not signed in")
            || text.contains("not authenticated")
        {
            return "signed-out";
        }
        if text.contains("api key") || text.contains("api_key") {
            return "key";
        }
        if success
            && (text.contains("logged in")
                || text.contains("signed in")
                || text.contains("authenticated as"))
        {
            "signed-in"
        } else {
            "unknown"
        }
    }
    pub fn model(self) -> Box<dyn Model> {
        Box::new(AccountModel {
            free_hand: false,
            client: self,
            stop: None,
            until: None,
        })
    }
}

struct AccountModel {
    free_hand: bool,
    client: Client,
    stop: Option<Arc<AtomicBool>>,
    until: Option<Instant>,
}
impl Model for AccountModel {
    fn set_free_hand(&mut self, enabled: bool) { self.free_hand = enabled; }
    fn supports_effort(&self, _: &str) -> bool {
        false
    }
    fn set_deadline(&mut self, d: Option<Instant>) {
        self.until = d
    }
    fn set_cancel(&mut self, s: Arc<AtomicBool>) {
        self.stop = Some(s)
    }
    fn clear_cancel(&mut self) {
        self.stop = None
    }
    fn background(&self) -> Option<Box<dyn Model>> {
        Some(self.client.model())
    }
    fn round(
        &mut self,
        history: &[Value],
        groups: &[Value],
        language: &str,
        delta: &mut dyn FnMut(&str) -> Result<()>,
    ) -> Result<Round> {
        ensure!(
            self.client.login() == "signed-in",
            crate::fault("auth_error")
        );
        let mut command = self.client.launch()?.context("找不到官方 Agent 命令")?;
        let (tools, _) = responses::flat_tool_prefix(
            groups,
            |name, t| json!({"name":name,"description":t["description"],"parameters":t["parameters"]}),
        )?;
        let mut rules = responses::harness_prompt(language, self.free_hand);
        let messages = responses::local_history(history, &mut rules)?;
        let request = json!({"instructions":rules,"messages":messages,"available_tools":tools});
        let prompt = if self.free_hand {
            format!("Optional tool call format: a JSON object with agenticos_tool (available_tools name) and arguments (object of string values). Text replies are plain text.\n{request}")
        } else { format!(
            "Respond to the last user turn in this AgenticOS session. Use the supplied OS tools only. For a tool call return only a JSON object with agenticos_tool set to an exact available_tools name and arguments set to an object of string values. Otherwise reply with plain text. Do not execute commands yourself.\n{request}"
        ) };
        let input = match self.client {
            Client::Codex => {
                command.args([
                    "exec",
                    "--skip-git-repo-check",
                    "--ephemeral",
                    "--sandbox",
                    "read-only",
                    "-",
                ]);
                prompt
            }
            Client::Claude => {
                command.args([
                    "-p",
                    "--tools",
                    "",
                    "--strict-mcp-config",
                    "--no-session-persistence",
                ]);
                prompt
            }
            Client::Antigravity => {
                command.args([
                    "--input-format",
                    "stream-json",
                    "--output-format",
                    "stream-json",
                ]);
                format!("{}\n", json!({"event":"user","message":{"content":prompt}}))
            }
        };
        let (status, out) = process::bounded_output(
            &mut command,
            input.as_bytes(),
            self.stop.as_deref(),
            4 * 1024 * 1024,
            Some(
                self.until
                    .unwrap_or_else(|| Instant::now() + Duration::from_secs(300)),
            ),
        )?;
        ensure!(status.success(), "官方 Agent 執行失敗");
        let text = std::str::from_utf8(&out)?.trim();
        let response = if self.client == Client::Antigravity {
            text.lines()
                .filter_map(|l| serde_json::from_str::<Value>(l).ok())
                .find(|v| v["event"] == "result" && v["result"]["status"] == "SUCCESS")
                .and_then(|v| v["result"]["response"].as_str().map(str::to_owned))
                .context("未收到 Agent 結果")?
        } else {
            text.to_owned()
        };
        decode(response, &tools, delta)
    }
}
fn decode(
    text: String,
    tools: &[Value],
    delta: &mut dyn FnMut(&str) -> Result<()>,
) -> Result<Round> {
    ensure!(!text.trim().is_empty(), "Agent 沒有回應");
    if let Ok(v) = serde_json::from_str::<Value>(&text)
        && let Some(name) = v["agenticos_tool"].as_str()
    {
        ensure!(
            tools.iter().any(|t| t["name"] == name),
            "Agent 要求的工具不在本輪清單中"
        );
        let (namespace, tool) = name.split_once("__").context("工具分類無效")?;
        ensure!(v["arguments"].is_object(), "缺少工具參數");
        let call = json!({"type":"function_call","namespace":namespace,"name":tool,"arguments":v["arguments"].to_string(),"call_id":uuid::Uuid::new_v4().to_string()});
        return Ok(Round {
            text: String::new(),
            items: vec![call],
        });
    }
    delta(&text)?;
    Ok(Round {
        text,
        items: vec![],
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn login_states() {
        assert_eq!(
            Client::Claude.classify(true, br#"{"loggedIn":true,"authMethod":"claude.ai"}"#, b""),
            "signed-in"
        );
        assert_eq!(
            Client::Claude.classify(false, br#"{"loggedIn":false}"#, b""),
            "signed-out"
        );
        assert_eq!(
            Client::Codex.classify(true, b"", b"Logged in using an API key"),
            "key"
        );
        assert_eq!(
            Client::Codex.classify(true, b"", b"Logged in using ChatGPT"),
            "signed-in"
        );
        assert_eq!(
            Client::Antigravity.classify(false, b"Not signed in", b""),
            "signed-out"
        );
        assert_eq!(Client::Antigravity.classify(true, b"", b""), "unknown");
    }

    #[test]
    fn only_offered_tools_are_dispatched() -> Result<()> {
        let mut output = String::new();
        let mut delta = |text: &str| {
            output.push_str(text);
            Ok(())
        };
        let call = r#"{"agenticos_tool":"desktop__local_time","arguments":{}}"#;
        assert!(decode(call.into(), &[], &mut delta).is_err());
        let reply = decode(
            call.into(),
            &[json!({"name":"desktop__local_time"})],
            &mut delta,
        )?;
        assert_eq!(reply.items[0]["namespace"], "desktop");
        assert_eq!(reply.items[0]["name"], "local_time");
        assert_eq!(reply.items[0]["arguments"], "{}");
        assert!(reply.text.is_empty());
        decode("回答".into(), &[], &mut delta)?;
        assert_eq!(output, "回答");
        Ok(())
    }
}
