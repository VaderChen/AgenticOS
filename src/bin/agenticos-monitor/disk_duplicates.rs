//! 活動監視器與檔案總管的重複檔案顯示格式。
use agenticos::{
    data::reports::duplicates::{Page, Report, report, report_page},
    files::file_range::size_bounds,
    monitor::process_location::hex_path,
};
use anyhow::{Context, Result, ensure};
use std::{
    ffi::{OsStr, OsString},
    io::{self, ErrorKind, Write},
    path::PathBuf,
    time::Duration,
};

const USAGE: &str = "用法  agenticos-monitor disk-duplicates 絕對目錄 [--private] [--size 條件] [--summary | --offset 起點 --limit 筆數] [--json] [--progress]";

fn ui(report: &Report, out: &mut impl Write) -> io::Result<()> {
    writeln!(
        out,
        "D\t{}\t{}\t{}\t{}\t{}\t{}",
        report.groups_found,
        report.duplicate_logical_bytes,
        report.read_errors,
        report.skipped_mounts,
        u8::from(report.limited),
        report.groups.len()
    )?;
    for (index, group) in report.groups.iter().enumerate() {
        for member in &group.files {
            let label: String = member
                .path
                .chars()
                .map(|ch| if ch.is_control() { '�' } else { ch })
                .collect();
            writeln!(
                out,
                "F\t{}\t{}\t{}\t{}\t{}",
                index + 1,
                group.copies,
                group.file_bytes,
                hex_path(&member.relative),
                label
            )?;
        }
    }
    Ok(())
}

pub(super) fn run(mut args: impl Iterator<Item = OsString>) -> Result<()> {
    let path = PathBuf::from(args.next().context(USAGE)?);
    ensure!(path.is_absolute(), USAGE);
    let mode = args.next();
    if mode.as_deref() == Some(OsStr::new("--ui-report")) {
        let identity = args.next().context(USAGE)?;
        let (device, inode) = identity
            .to_str()
            .and_then(|id| id.split_once(':'))
            .context(USAGE)?;
        ensure!(args.next().is_none(), USAGE);
        let mut out = io::stdout().lock();
        let result = report(
            &path,
            Some((device.parse()?, inode.parse()?)),
            None,
            4,
            Duration::from_secs(100),
            &mut |report| {
                writeln!(
                    out,
                    "P\t{}\t{}",
                    report.entries_scanned, report.bytes_hashed
                )?;
                out.flush()
            },
        );
        match result {
            Ok(result) => ui(&result, &mut out)?,
            Err(error) => {
                let code = match error.kind() {
                    ErrorKind::StaleNetworkFileHandle => "changed",
                    ErrorKind::PermissionDenied => "permission",
                    ErrorKind::NotFound => "missing",
                    ErrorKind::InvalidInput => "invalid",
                    _ => "io",
                };
                writeln!(out, "E\t{code}")?;
            }
        }
        return Ok(());
    }
    let (mut json, mut progress, mut agent) = (false, false, false);
    let mut size = None;
    let mut page = Page::default();
    let mut flags = mode.into_iter().chain(args);
    while let Some(flag) = flags.next() {
        match flag.to_str() {
            Some("--size") if size.is_none() => {
                let value = flags.next().context(USAGE)?;
                size = Some(
                    size_bounds(value.to_str().context(USAGE)?.trim())
                        .context("檔案大小條件無效")?,
                );
            }
            Some(name @ ("--summary" | "--private")) => page.option(name, None)?,
            Some(name @ ("--offset" | "--limit")) => {
                let value = flags.next().context(USAGE)?;
                page.option(name, value.to_str())?;
            }
            Some("--json") if !json => json = true,
            Some("--progress") if !progress => progress = true,
            Some("--agent") if !agent => agent = true,
            _ => anyhow::bail!(USAGE),
        }
    }
    let (limit, seconds) = if agent { (3, 12) } else { (16, 100) };
    let result = report_page(
        &path,
        None,
        size.as_ref(),
        &page,
        limit,
        Duration::from_secs(seconds),
        &mut |result| {
            if progress {
                writeln!(
                    io::stderr().lock(),
                    "已掃描 {} 項 · 已讀取 {} B",
                    result.entries_scanned,
                    result.bytes_hashed
                )?;
            }
            Ok(())
        },
    )?;
    if json {
        println!("{}", serde_json::to_string(&result)?);
    } else {
        println!(
            "找到 {} 組 · 重複內容的邏輯大小 {} B · 讀取錯誤 {} · 略過掛載點 {}",
            result.groups_found,
            result.duplicate_logical_bytes,
            result.read_errors,
            result.skipped_mounts
        );
        if let Some(space) = &result.space {
            println!(
                "額外獨占 {} B · 共享 {} B · 未判定 {} 份 · 多重硬連結 {} 份",
                space.extra_private_bytes,
                space.shared_bytes,
                space.unclassified_files,
                space.linked_files
            );
        }
        if result.limited {
            println!("掃描達到上限，結果只涵蓋已檢查部分");
        }
        for (index, group) in result.groups.iter().enumerate() {
            println!(
                "#{} · {} 份 · 每份 {} B",
                result.offset.unwrap_or(0) + index + 1,
                group.copies,
                group.file_bytes
            );
            if let Some(space) = &group.space {
                println!(
                    "  額外獨占 {} B · 共享 {} B",
                    space.extra_private_bytes, space.shared_bytes
                );
            }
            for file in &group.files {
                println!("  {}", file.path.escape_debug());
                if let Some(hex) = &file.path_hex {
                    println!("    hex: {hex}");
                }
            }
        }
    }
    Ok(())
}
