//! 桌面與 Agent 共用 Linux getfacl 的參數與工具位置。
use crate::process::{bounded_output, executable, stop_with_parent};
use std::{
    io::{self, ErrorKind},
    path::Path,
    process::Command,
    time::{Duration, Instant},
};

pub(crate) fn configure(command: &mut Command, path: &Path, show_header: bool) {
    command.env_remove("POSIXLY_CORRECT");
    if !show_header {
        command.arg("-c");
    }
    command.args(["-pn", "--"]).arg(path);
}

pub fn entries(path: &Path) -> io::Result<String> {
    let program = executable("getfacl").ok_or(ErrorKind::Unsupported)?;
    let mut command = Command::new(program);
    command
        .env_clear()
        .env("PATH", "/usr/local/bin:/usr/bin:/bin")
        .env("LC_ALL", "C");
    configure(&mut command, path, false);
    stop_with_parent(&mut command);
    let (status, bytes) = bounded_output(
        &mut command,
        &[],
        None,
        32 * 1024,
        Some(Instant::now() + Duration::from_secs(10)),
    )
    .map_err(io::Error::other)?;
    if !status.success() {
        return Err(io::Error::other("getfacl 未能讀取存取控制清單"));
    }
    String::from_utf8(bytes).map_err(io::Error::other)
}
