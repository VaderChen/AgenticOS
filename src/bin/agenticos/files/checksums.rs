use agenticos::checksum_manifest::{self, Event, Problem, Summary};
use serde::Serialize;
use std::{
    ffi::OsStr,
    io::{self, Write},
    path::Path,
};

const DESKTOP_ROWS: usize = 256;

pub(super) fn desktop(path: &Path, identity: (u64, u64), out: &mut impl Write) -> io::Result<()> {
    let mut rows = 0;
    let mut previous = None;
    writeln!(
        out,
        "N\t{}",
        super::label(path.file_name().ok_or(io::ErrorKind::InvalidInput)?)
    )?;
    let summary = checksum_manifest::verify(path, Some(identity), |event| {
        match event {
            Event::Progress { checked, total } => {
                previous = None;
                writeln!(out, "H\t{checked}\t{total}")?;
            }
            Event::Reading { read, total } => {
                let percent = if total == 0 {
                    0
                } else {
                    (u128::from(read) * 100 / u128::from(total)).min(99)
                };
                if previous == Some(percent) {
                    return Ok(());
                }
                previous = Some(percent);
                writeln!(out, "B\t{percent}")?;
            }
            Event::Issue {
                line,
                path,
                problem,
            } if rows < DESKTOP_ROWS => {
                let kind = match problem {
                    Problem::Mismatch => 'c',
                    Problem::Missing => 'l',
                    Problem::Blocked => 's',
                    Problem::InvalidLine => 't',
                    Problem::Unreadable => 'u',
                };
                let label = path.map_or_else(|| format!("#{line}"), super::label);
                writeln!(out, "I\t{kind}\t{label}")?;
                rows += 1;
            }
            Event::Issue { .. } => return Ok(()),
        }
        out.flush()
    })?;
    writeln!(
        out,
        "F\t{}\t{}\t{}\t0",
        summary.entries,
        summary.mismatched,
        summary.entries - summary.matched - summary.mismatched
    )
}

#[derive(Serialize)]
struct Issue {
    line: usize,
    path: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    path_hex: Option<String>,
    problem: Problem,
}

#[derive(Serialize)]
struct Report {
    #[serde(flatten)]
    summary: Summary,
    verified: bool,
    issues_truncated: bool,
    issues: Vec<Issue>,
}

pub(super) fn report(
    path: &Path,
    limit: usize,
    json: bool,
    out: &mut impl Write,
) -> io::Result<()> {
    let mut issues = Vec::new();
    let summary = checksum_manifest::verify(path, None, |event| {
        if let Event::Issue {
            line,
            path,
            problem,
        } = event
            && issues.len() < limit
        {
            issues.push(Issue {
                line,
                path: path.map(|name| name.to_string_lossy().into_owned()),
                path_hex: path.filter(|name| name.to_str().is_none()).map(super::hex),
                problem,
            });
        }
        Ok(())
    })?;
    let unresolved = summary.entries - summary.matched;
    let report = Report {
        verified: unresolved == 0,
        issues_truncated: issues.len() < unresolved,
        summary,
        issues,
    };
    if json {
        serde_json::to_writer(&mut *out, &report).map_err(io::Error::other)?;
        return writeln!(out);
    }
    for issue in &report.issues {
        let state = match issue.problem {
            Problem::Mismatch => "SHA-256 不符",
            Problem::Missing => "檔案缺失",
            Problem::Blocked => "路徑或檔案類型不支援",
            Problem::InvalidLine => "格式無效",
            Problem::Unreadable => "無法驗證",
        };
        let path = issue
            .path
            .as_deref()
            .map(|path| super::label(OsStr::new(path)))
            .unwrap_or_default();
        writeln!(out, "第 {} 行  {state}  {path}", issue.line)?;
    }
    writeln!(
        out,
        "已驗證 {} 項，其中 {} 項相符",
        report.summary.entries, report.summary.matched
    )?;
    if report.issues_truncated {
        writeln!(
            out,
            "另有 {} 筆問題未列出",
            unresolved - report.issues.len()
        )?;
    }
    if report.verified {
        Ok(())
    } else {
        out.flush()?;
        Err(io::Error::other("校驗清單含未通過的項目"))
    }
}
