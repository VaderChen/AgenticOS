use agenticos::monitor::file_users;
use anyhow::{Context, Result, ensure};
use std::{
    ffi::{OsStr, OsString},
    path::Path,
};

pub fn run(mut args: impl Iterator<Item = OsString>) -> Result<()> {
    const USAGE: &str = "用法：agenticos-monitor file-users 路徑 [--json]";
    let path = args.next().context(USAGE)?;
    let flag = args.next();
    let ui = flag.as_deref() == Some(OsStr::new("--ui"));
    let json = flag.as_deref() == Some(OsStr::new("--json"));
    let expected = if ui {
        let identity = args.next().context(USAGE)?;
        let (device, inode) = identity
            .to_str()
            .and_then(|s| s.split_once(':'))
            .context(USAGE)?;
        Some((device.parse()?, inode.parse()?))
    } else {
        None
    };
    ensure!(
        (flag.is_none() || ui || json) && args.next().is_none(),
        USAGE
    );
    let report = match file_users::read(Path::new(&path), expected) {
        Ok(report) => report,
        Err(error) if ui => {
            let code = match error.downcast_ref::<rustix::io::Errno>() {
                Some(&rustix::io::Errno::STALE) => "changed",
                Some(&rustix::io::Errno::NOENT) => "missing",
                Some(&rustix::io::Errno::ACCESS | &rustix::io::Errno::PERM) => "permission",
                _ => "io",
            };
            println!("E\t{code}");
            return Ok(());
        }
        Err(error) => return Err(error),
    };
    if json {
        println!("{}", serde_json::to_string(&report)?);
        return Ok(());
    }
    if ui {
        println!("U\t{}\t{}", report.inaccessible, u8::from(report.limited));
    } else {
        println!("PID\t程序\t檔案描述元數量\t工作目錄\t執行檔\t記憶體映射");
    }
    for row in report.entries {
        let roles = u8::from(row.working_directory)
            | u8::from(row.executable) << 1
            | u8::from(row.mapped) << 2;
        if ui {
            println!(
                "{}\t{}\t{}\t{}\t{}",
                row.pid, row.start_ticks, row.descriptors, roles, row.name
            );
        } else {
            let value = |present| if present { "是" } else { "—" };
            println!(
                "{}\t{}\t{}\t{}\t{}\t{}",
                row.pid,
                row.name,
                row.descriptors,
                value(row.working_directory),
                value(row.executable),
                value(row.mapped)
            );
        }
    }
    if !ui && (report.inaccessible > 0 || report.limited) {
        eprintln!(
            "部分結果，無法完整讀取的程序有 {} 個，達掃描上限：{}",
            report.inaccessible,
            if report.limited { "是" } else { "否" }
        );
    }
    Ok(())
}
