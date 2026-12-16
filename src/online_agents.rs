//! 預設僅盤點 CLI，指定登入查詢時才執行官方狀態命令。
pub(crate) mod account;
use anyhow::{Result, bail};
use serde_json::{Value, json};
use std::{
    env,
    ffi::CString,
    io::{self, Write},
    os::unix::ffi::OsStrExt,
    path::{Path, PathBuf},
};

const CLIENTS: [(&str, &str); 3] = [
    ("Google Antigravity", "agy"),
    ("Claude Code", "claude"),
    ("OpenAI Codex", "codex"),
];

fn executable(path: &Path) -> bool {
    if !path.is_file() {
        return false;
    }
    let Ok(path) = CString::new(path.as_os_str().as_bytes()) else {
        return false;
    };
    // 只查詢執行權限，路徑的生命週期涵蓋整次呼叫。
    unsafe { libc::access(path.as_ptr(), libc::X_OK) == 0 }
}

#[derive(serde::Serialize)]
struct Client {
    name: &'static str,
    command: &'static str,
    executable_found: bool,
}

fn inventory(dirs: &[PathBuf]) -> Vec<Client> {
    CLIENTS
        .iter()
        .map(|&(name, command)| {
            let found = dirs
                .iter()
                .any(|dir| dir.is_absolute() && executable(&dir.join(command)));
            Client {
                name,
                command,
                executable_found: found,
            }
        })
        .collect()
}

pub fn status() -> Value {
    json!({"os":env::consts::OS,"architecture":env::consts::ARCH,"agents":installed(),"authentication_checked":false})
}

fn installed() -> Vec<Client> {
    let mut dirs = env::var_os("PATH")
        .map(|p| env::split_paths(&p).collect::<Vec<_>>())
        .unwrap_or_default();
    if let Some(home) = env::var_os("HOME") {
        dirs.push(PathBuf::from(home).join(".local/bin"));
    }
    dirs.extend(["/usr/local/bin", "/usr/bin", "/bin"].map(PathBuf::from));
    #[cfg(target_os = "macos")]
    dirs.push("/opt/homebrew/bin".into());
    inventory(&dirs)
}

pub fn cli(args: &[String]) -> Result<()> {
    const HELP: &str = "agenticos --online-agents [--json | --login-status ID | --desktop-login-status ID]\nID 可用 agy、claude 或 codex。預設只盤點執行檔。--login-status 查詢一般帳號，--desktop-login-status 依目前權限查詢桌面 Agent 的登入狀態。";
    let mut out = io::stdout().lock();
    match args {
        [flag] if flag == "--help" || flag == "-h" => writeln!(out, "{HELP}")?,
        [flag, id] if flag == "--desktop-login-status" => {
            let app = account::Client::parse(id)?;
            let (scope, login) = app.desktop_status();
            writeln!(out, "{}", json!({"command":app.command(),"scope":scope,"login":login}))?;
        }
        [flag, id] if flag == "--login-status" => {
            let app = account::Client::parse(id)?;
            writeln!(
                out,
                "{}",
                json!({"command":app.command(),"login":app.login()})
            )?;
        }
        [flag] if flag == "--json" => writeln!(out, "{}", status())?,
        [] => {
            for row in installed() {
                writeln!(
                    out,
                    "{} ({})\t{}",
                    row.name,
                    row.command,
                    if row.executable_found {
                        "找到執行檔"
                    } else {
                        "未找到執行檔"
                    }
                )?;
            }
            writeln!(out, "未檢查登入狀態。")?;
        }
        _ => bail!("{HELP}"),
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{
        fs,
        os::unix::fs::{PermissionsExt, symlink},
    };

    #[test]
    fn inspect_without_launching() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let bin = dir.path();
        let script = bin.join("fixture");
        fs::write(&script, b"#!/bin/sh\ntouch \"$0.launched\"\n")?;
        fs::set_permissions(&script, fs::Permissions::from_mode(0o755))?;
        symlink(&script, bin.join("agy"))?;
        fs::create_dir(bin.join("claude"))?;
        fs::write(bin.join("codex"), b"data")?;
        fs::set_permissions(bin.join("codex"), fs::Permissions::from_mode(0o644))?;
        let dirs = [bin.to_owned()];
        let rows = inventory(&dirs);
        assert!(
            rows.iter()
                .all(|r| r.executable_found == (r.command == "agy"))
        );
        assert!(!bin.join("agy.launched").exists());
        fs::remove_file(script)?;
        assert!(inventory(&dirs).iter().all(|r| !r.executable_found));
        Ok(())
    }
}
