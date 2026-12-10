use agenticos::monitor::file_users;
use anyhow::{Context, Result, ensure};
use std::{
    ffi::{OsStr, OsString},
    io::{self, Write},
    path::Path,
};

fn ui_row(output: &mut impl Write, prefix: &str, row: &file_users::User) -> io::Result<()> {
    let roles = u8::from(row.working_directory)
        | u8::from(row.executable) << 1
        | u8::from(row.mapped) << 2
        | u8::from(row.root_directory) << 3;
    writeln!(
        output,
        "{prefix}{}\t{}\t{}\t{}\t{}",
        row.pid, row.start_ticks, row.descriptors, roles, row.name
    )
}

pub fn run(mut args: impl Iterator<Item = OsString>, volume: bool) -> Result<()> {
    let usage = if volume {
        "用法：agenticos-monitor volume-users 資料夾絕對路徑 [--json]"
    } else {
        "用法：agenticos-monitor file-users 路徑 [--json]"
    };
    let path = args.next().context(usage)?;
    let flag = args.next();
    let ui = flag.as_deref() == Some(OsStr::new("--ui"));
    let json = flag.as_deref() == Some(OsStr::new("--json"));
    let expected = ui.then(|| args.next().context(usage)).transpose()?;
    let expected = expected
        .as_deref()
        .map(|s| s.to_str().context(usage))
        .transpose()?;
    ensure!(
        (flag.is_none() || ui || json) && args.next().is_none(),
        usage
    );
    let path = Path::new(&path);
    let mut output = io::stdout().lock();
    let scan = if volume {
        file_users::read_volume(path, expected.map(str::parse).transpose()?, |row| {
            if ui {
                ui_row(&mut output, "R\t", row)?;
                output.flush()?;
            }
            Ok(())
        })
    } else {
        let expected = expected
            .map(|identity| -> Result<_> {
                let (device, inode) = identity.split_once(':').context(usage)?;
                Ok((device.parse()?, inode.parse()?))
            })
            .transpose()?;
        file_users::read(path, expected)
    };
    let report = match scan {
        Ok(report) => report,
        Err(error) if ui => {
            let code = match error.downcast_ref::<rustix::io::Errno>() {
                Some(&rustix::io::Errno::STALE) => "changed",
                Some(&rustix::io::Errno::NOENT) => "missing",
                Some(&rustix::io::Errno::ACCESS | &rustix::io::Errno::PERM) => "permission",
                Some(&rustix::io::Errno::NOTSUP) if volume => "unsupported",
                _ => "io",
            };
            writeln!(output, "E\t{code}")?;
            return Ok(());
        }
        Err(error) => return Err(error),
    };
    if json {
        writeln!(output, "{}", serde_json::to_string(&report)?)?;
        return Ok(());
    }
    if let Some(mount) = report.mount_id.filter(|_| ui) {
        writeln!(
            output,
            "S\t{mount}\t{}\t{}",
            report.inaccessible,
            u8::from(report.limited)
        )?;
        return Ok(());
    }
    if ui {
        writeln!(
            output,
            "U\t{}\t{}",
            report.inaccessible,
            u8::from(report.limited)
        )?;
    } else {
        let root = if volume { "\t程序根目錄" } else { "" };
        writeln!(
            output,
            "PID\t程序\t檔案描述元數量\t工作目錄\t執行檔\t記憶體映射{root}"
        )?;
    }
    for row in report.entries {
        if ui {
            ui_row(&mut output, "", &row)?;
        } else {
            let value = |present| if present { "是" } else { "—" };
            write!(
                output,
                "{}\t{}\t{}\t{}\t{}\t{}",
                row.pid,
                row.name,
                row.descriptors,
                value(row.working_directory),
                value(row.executable),
                value(row.mapped)
            )?;
            if volume {
                write!(output, "\t{}", value(row.root_directory))?;
            }
            writeln!(output)?;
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
