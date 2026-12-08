use agenticos::monitor::connections::{self, Filter, Report};
use anyhow::{Result, bail};
use std::{
    io::{self, Write},
    net::SocketAddr,
};

fn endpoint(value: Option<SocketAddr>) -> String {
    value.map_or_else(|| "—".into(), |address| address.to_string())
}

fn queue(value: Option<u64>) -> String {
    value.map_or_else(|| "—".into(), |value| value.to_string())
}

fn write_ui(report: &Report, mut out: impl Write) -> io::Result<()> {
    for row in &report.entries {
        let owner = row.owners.first();
        let pid = owner.map_or_else(String::new, |owner| owner.pid.to_string());
        // GUI 的即時清單顯示一筆持有者，其餘依 JSON 查閱。
        let name = owner.map_or("", |owner| owner.name.as_str());
        let name = &name[..name.floor_char_boundary(31)];
        let start = owner.map_or_else(String::new, |owner| owner.start_ticks.to_string());
        writeln!(
            out,
            "M\tconnection\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}",
            endpoint(row.local),
            endpoint(row.remote),
            row.protocol,
            row.state,
            row.inode,
            row.socket_uid,
            queue(row.rx_queue),
            queue(row.tx_queue),
            pid,
            name,
            start,
        )?;
    }
    if report.next_cursor.is_some()
        || !report.unavailable_tables.is_empty()
        || !report.limited_tables.is_empty()
        || report.owner_scan_limited
    {
        writeln!(out, "LIMIT")?;
    }
    writeln!(out, "END")
}

pub(super) fn print(args: &[String]) -> Result<()> {
    let mode = args.last().map(String::as_str);
    let json = mode == Some("--json");
    let ui = mode == Some("--ui-events");
    let (filter, cursor) = match &args[..args.len() - usize::from(json || ui)] {
        [] => ("all", "0"),
        [filter] => (filter.as_str(), "0"),
        [filter, cursor] if !ui => (filter.as_str(), cursor.as_str()),
        _ => bail!("用法  agenticos-monitor connections [all|tcp|udp|listeners] [CURSOR] [--json]"),
    };
    let filter = Filter::parse(filter)?;
    let mut out = io::stdout().lock();
    if ui {
        writeln!(out, "BEGIN\tconnections")?;
        out.flush()?;
    }
    let size = if ui {
        connections::GUI_SIZE
    } else {
        connections::PAGE_SIZE
    };
    let report = connections::read(filter, cursor, size, &|| Ok(()))?;
    if ui {
        write_ui(&report, &mut out)?;
    } else if json {
        serde_json::to_writer(&mut out, &report)?;
        writeln!(out)?;
    } else {
        writeln!(out, "PROTO\tSTATE\tLOCAL\tREMOTE\tUID\tPID/NAME")?;
        for row in report.entries {
            let owners = row
                .owners
                .iter()
                .map(|owner| format!("{}/{}", owner.pid, owner.name))
                .collect::<Vec<_>>()
                .join(", ");
            writeln!(
                out,
                "{}\t{}\t{}\t{}\t{}\t{}",
                row.protocol,
                row.state,
                endpoint(row.local),
                endpoint(row.remote),
                row.socket_uid,
                owners
            )?;
        }
        if let Some(cursor) = report.next_cursor {
            writeln!(
                out,
                "下一頁  agenticos-monitor connections {filter} {cursor}",
                filter = filter.name()
            )?;
        }
        if !report.unavailable_tables.is_empty()
            || !report.limited_tables.is_empty()
            || report.owner_scan_limited
        {
            writeln!(
                out,
                "部分核心資料或程序無法完整讀取，可用 --json 查看狀態。"
            )?;
        }
    }
    out.flush()?;
    Ok(())
}
