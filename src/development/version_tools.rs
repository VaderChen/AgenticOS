//! 本機工作副本檢視及文字檔比對。App 與 Agent 僅執行固定的唯讀操作。
use crate::process::{bounded_output, executable, stop_with_parent};
use anyhow::{Context, Result, bail, ensure};
use serde_json::{Value, json};
use std::{
    ffi::OsString,
    os::unix::process::CommandExt,
    path::Path,
    process::Command,
    sync::atomic::AtomicBool,
    time::{Duration, Instant},
};

fn reader(program: &str, desktop: bool) -> Result<Command> {
    let path = executable(program).with_context(|| format!("請安裝系統工具 {program}"))?;
    let mut cmd = if desktop {
        crate::desktop::desktop_account::command_for(&path)?.0
    } else {
        let mut c = Command::new(path);
        c.env_clear();
        c
    };
    cmd.env("PATH", "/usr/local/bin:/usr/bin:/bin")
        .env("LC_ALL", "C.UTF-8");
    Ok(cmd)
}

fn capture(
    cmd: &mut Command,
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
    limit: u64,
) -> Result<(Option<i32>, String)> {
    let deadline = Instant::now() + Duration::from_secs(20);
    let (status, bytes) = bounded_output(
        cmd,
        &[],
        stop,
        limit,
        Some(until.map_or(deadline, |t| t.min(deadline))),
    )?;
    ensure!(!bytes.contains(&0), "請使用文字檔");
    Ok((
        status.code(),
        String::from_utf8(bytes).context("輸出須為 UTF-8 文字")?,
    ))
}

pub(crate) fn svn(
    path: &Path,
    action: &str,
    desktop: bool,
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
) -> Result<String> {
    ensure!(path.is_absolute(), "請指定 SVN 工作副本的絕對目錄");
    let mut cmd = reader("svn", desktop)?;
    stop_with_parent(&mut cmd);
    // 固定以 . 為目標，不把路徑當成網址或含有 @ 的 peg revision。
    cmd.current_dir(path).args([
        "--non-interactive",
        "--no-auth-cache",
        "--config-dir",
        "/proc/self/agenticos-svn",
    ]);
    match action {
        "status" => cmd.args(["status", "--ignore-externals"]),
        "info" => cmd.arg("info"),
        "diff" => cmd.args(["diff", "--internal-diff"]),
        _ => bail!("SVN 僅支援 status、info、diff"),
    };
    // SVN 在未納管的目錄執行 status 時可能只送出警告並回傳 0。
    let deadline = Instant::now() + Duration::from_secs(20);
    let (status, bytes, warnings) = crate::process::bounded_output_with_stderr(
        cmd.args(["--", "."]),
        stop,
        if desktop { 32768 } else { 1024 * 1024 },
        until.map_or(deadline, |t| t.min(deadline)),
    )?;
    ensure!(
        status.success() && warnings.is_empty(),
        "無法完整讀取 SVN 工作副本"
    );
    ensure!(!bytes.contains(&0), "工作副本包含非文字差異");
    String::from_utf8(bytes).context("輸出須為 UTF-8 文字")
}

pub fn svn_command(args: &[OsString], ui: bool) -> Result<()> {
    let [action, path] = args else {
        bail!("用法 agenticos --svn status|info|diff 絕對目錄")
    };
    let action = action.to_str().context("SVN 操作無效")?;
    let text = svn(Path::new(path), action, false, None, None)?;
    if ui {
        print!("{text}")
    } else {
        println!(
            "{}",
            json!({"action":action,"path":path.to_string_lossy(),"text":text})
        )
    }
    Ok(())
}

fn document_command(paths: &[OsString], desktop: bool) -> Result<Command> {
    let merge = paths.len() == 3;
    let mut cmd = reader(if merge { "diff3" } else { "diff" }, desktop)?;
    if desktop {
        stop_with_parent(&mut cmd);
    }
    if merge {
        cmd.args(["-m", "-L", "LOCAL", "-L", "BASE", "-L", "INCOMING"]);
    } else {
        cmd.arg("-u");
    }
    cmd.arg("--").args(paths);
    Ok(cmd)
}

pub fn documents(paths: &[OsString], merge: bool) -> Result<()> {
    if paths.len() != if merge { 3 } else { 2 } || paths.iter().any(|p| !Path::new(p).is_file()) {
        eprintln!("用法 agenticos --file-diff 左檔 右檔 或 --file-merge 本機檔 共同基底 傳入檔");
        std::process::exit(2);
    }
    let err = match document_command(paths, false) {
        Ok(mut cmd) => cmd.exec().into(),
        Err(err) => err,
    };
    eprintln!("{err}");
    std::process::exit(2)
}

pub(crate) fn merge(
    local: &str,
    base: &str,
    incoming: &str,
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
) -> Result<Value> {
    let paths = [local, base, incoming];
    ensure!(
        paths.iter().all(|s| Path::new(s).is_absolute()),
        "請使用絕對路徑"
    );
    let mut cmd = document_command(&paths.map(OsString::from), true)?;
    let (code, text) = capture(&mut cmd, until, stop, 32768)?;
    ensure!(matches!(code, Some(0 | 1)), "無法合併文字檔");
    Ok(json!({"conflicts":code==Some(1),"text":text}))
}
