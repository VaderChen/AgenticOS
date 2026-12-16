use super::clean;
use agenticos::monitor::services::{
    self,
    scheduled::{self, Job},
};
use anyhow::{Context, Result, bail};
use std::io::{self, Write};

pub(super) const USAGE: &str = "用法  agenticos-monitor scheduled-tasks [--filter 關鍵字] [--json]";

fn shorten(text: &str) -> String {
    let text = clean(text);
    if text.len() <= 119 {
        return text.into_owned();
    }
    format!("{}…", &text[..text.floor_char_boundary(116)])
}

fn source(job: &Job) -> String {
    job.line.map_or_else(
        || job.source.clone(),
        |line| format!("{}:{line}", job.source),
    )
}

fn ui_job(out: &mut impl Write, job: &Job) -> io::Result<()> {
    let source = source(job);
    let key = services::view_id(&format!("{}:{}:{:?}", source, job.name, job.target));
    let summary = job
        .schedule
        .as_deref()
        .or(job.next_utc.as_deref())
        .or(job.next_monotonic.as_deref())
        .or(job.state.as_deref())
        .unwrap_or(job.kind);
    writeln!(
        out,
        "M\titem\t{}\t{}\t{key}\t{}",
        shorten(&job.name),
        shorten(summary),
        job.kind
    )?;
    let mut row = |key, value: &str| writeln!(out, "M\t{key}\t\t{}\t", shorten(value));
    row("job_kind", job.kind)?;
    row("job_source", &source)?;
    for (key, value) in [
        ("job_schedule", job.schedule.as_deref()),
        ("job_estimate", job.estimated_next_local.as_deref()),
        ("job_account", job.account.as_deref()),
        ("job_target", job.target.as_deref()),
        ("job_state", job.state.as_deref()),
        ("job_startup", job.startup.as_deref()),
        ("job_next", job.next_utc.as_deref()),
        ("job_monotonic", job.next_monotonic.as_deref()),
        ("job_last", job.last_utc.as_deref()),
    ] {
        if let Some(value) = value {
            row(key, value)?;
        }
    }
    out.flush()
}

pub(super) fn print(args: &[String]) -> Result<()> {
    if args == ["--help"] {
        println!("{USAGE}");
        return Ok(());
    }
    let mut filter = None;
    let mut json = false;
    let mut ui = false;
    let mut args = args.iter();
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--filter" if filter.is_none() => filter = Some(args.next().context(USAGE)?.as_str()),
            "--json" if !json && !ui => json = true,
            "--ui-events" if !ui && !json => ui = true,
            _ => bail!(USAGE),
        }
    }
    let filter = filter.unwrap_or_default();
    if filter.len() > 256 || filter.chars().any(char::is_control) {
        if ui {
            println!("ERR\tinvalid_filter");
            return Ok(());
        }
        bail!("排程搜尋詞無效");
    }
    let mut out = io::stdout().lock();
    if json {
        serde_json::to_writer(&mut out, &scheduled::read(filter, None, None)?)?;
        writeln!(out)?;
    } else {
        if ui {
            writeln!(out, "BEGIN\tscheduled-tasks")?;
        } else {
            writeln!(out, "TYPE\tNAME\tSCHEDULE/NEXT\tACCOUNT\tTARGET\tSOURCE")?;
        }
        out.flush()?;
        let coverage = scheduled::visit(None, None, |job| {
            if job.matches(filter) {
                if ui {
                    ui_job(&mut out, &job)?;
                } else {
                    writeln!(
                        out,
                        "{}\t{}\t{}\t{}\t{}\t{}",
                        job.kind,
                        clean(&job.name),
                        clean(
                            job.schedule
                                .as_deref()
                                .or(job.next_utc.as_deref())
                                .unwrap_or("—")
                        ),
                        job.account.as_deref().unwrap_or("—"),
                        clean(job.target.as_deref().unwrap_or("—")),
                        clean(&source(&job))
                    )?;
                }
            }
            Ok(())
        })?;
        let partial =
            coverage.limited || coverage.cron_unreadable != 0 || coverage.systemd_incomplete;
        if ui {
            if partial {
                writeln!(out, "LIMIT")?;
            }
            writeln!(out, "END")?;
        } else if partial {
            eprintln!("部分排程來源未能完整讀取。");
        }
    }
    out.flush()?;
    Ok(())
}
