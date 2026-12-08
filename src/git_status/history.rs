//! Git 提交紀錄供桌面、命令列及 Agent 共用。
use super::{FileName, Repository, view_label};
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{io::Write, path::Path, sync::atomic::AtomicBool, time::Instant};

const PAGE: usize = 32;
const AGENT_PAGE: usize = 16;
const VIEW_LIMIT: usize = 256;
const MAX_OFFSET: usize = 200_000;

#[derive(Serialize)]
struct Commit {
    id: String,
    committed_at: String,
    author: String,
    subject: String,
}

#[derive(Serialize)]
pub struct History {
    repository: FileName,
    anchor: Option<String>,
    start: usize,
    next_start: Option<usize>,
    more: bool,
    commits: Vec<Commit>,
}

pub(super) fn valid_id(id: &str) -> bool {
    matches!(id.len(), 40 | 64) && id.bytes().all(|b| b.is_ascii_hexdigit())
}

fn field(text: &[u8]) -> String {
    view_label(&String::from_utf8_lossy(text))
}

fn parse(output: &[u8], limit: usize) -> Result<Vec<Commit>> {
    if output.is_empty() {
        return Ok(Vec::new());
    }
    let output = output
        .strip_suffix(b"\0")
        .context("Git 提交紀錄未完整結束")?;
    let mut fields = output.split(|&byte| byte == 0);
    let mut commits = Vec::new();
    while let Some(raw) = fields.next() {
        let id = std::str::from_utf8(raw)?;
        ensure!(
            valid_id(id) && commits.len() < limit,
            "Git 提交紀錄識別碼無效"
        );
        let committed_at = field(fields.next().context("缺少 Git 提交日期")?);
        let author = field(fields.next().context("缺少 Git 提交作者")?);
        let subject = field(fields.next().context("缺少 Git 提交主旨")?);
        commits.push(Commit {
            id: id.to_owned(),
            committed_at,
            author,
            subject,
        });
    }
    Ok(commits)
}

fn read(
    repo: &Repository<'_>,
    start: usize,
    pinned: Option<&str>,
    limit: usize,
) -> Result<History> {
    ensure!(
        start <= MAX_OFFSET && (start == 0 || pinned.is_some()),
        "續讀紀錄需要起始索引及版本識別碼"
    );
    ensure!(pinned.is_none_or(valid_id), "Git 版本識別碼無效");
    let mut report = History {
        repository: FileName::new(&repo.root),
        anchor: pinned.map(str::to_owned),
        start,
        next_start: None,
        more: false,
        commits: Vec::new(),
    };
    if report.anchor.is_none() {
        let (code, value) = repo.run(
            repo.command()?.args([
                "--no-replace-objects",
                "rev-parse",
                "--verify",
                "--quiet",
                "HEAD^{commit}",
            ]),
            256,
        )?;
        if code.code() == Some(1) && value.is_empty() {
            return Ok(report);
        }
        ensure!(code.success(), "無法讀取目前的 Git 提交");
        let head = std::str::from_utf8(&value)?.trim_end();
        ensure!(valid_id(head), "Git 未回傳有效的目前提交");
        report.anchor = Some(head.to_owned());
    }
    let head = report.anchor.as_deref().context("缺少 Git 版本識別碼")?;
    let (code, output) = repo.run(
        repo.command()?
            .args([
                "--no-pager",
                "--no-replace-objects",
                "log",
                "--no-show-signature",
                "--no-notes",
                "--no-color",
                "--no-decorate",
                "--no-patch",
                "--no-ext-diff",
                "--no-textconv",
                "--encoding=UTF-8",
                "--format=tformat:%H%x00%cI%x00%an%x00%s",
                "-z",
            ])
            .arg(format!("--skip={start}"))
            .arg(format!("--max-count={}", limit + 1))
            .args([head, "--"]),
        4 * 1024 * 1024,
    )?;
    ensure!(code.success(), "無法讀取 Git 提交紀錄");
    report.commits = parse(&output, limit + 1)?;
    report.more = report.commits.len() > limit;
    report.commits.truncate(limit);
    if report.more && start + limit <= MAX_OFFSET {
        report.next_start = Some(start + limit);
    }
    Ok(report)
}

pub fn inspect_history(path: &Path, start: usize, anchor: Option<&str>) -> Result<History> {
    read(
        &Repository::open(path, false, None, None)?,
        start,
        anchor,
        PAGE,
    )
}

pub(crate) fn history_as_desktop(
    path: &Path,
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
) -> Result<History> {
    read(
        &Repository::open(path, true, until, stop)?,
        0,
        None,
        AGENT_PAGE,
    )
}

pub fn write_history_view(path: &Path, mut output: impl Write) -> Result<()> {
    let report = read(
        &Repository::open(path, false, None, None)?,
        0,
        None,
        VIEW_LIMIT,
    )?;
    writeln!(output, "g1\t{}", u8::from(report.more))?;
    let path = &report.repository.path;
    let root = report
        .repository
        .path_hex
        .unwrap_or_else(|| crate::monitor::process_location::hex_path(Path::new(path)));
    writeln!(output, "{}\t{}", root, view_label(path))?;
    for row in report.commits {
        writeln!(
            output,
            "{}\t{}\t{}\t{}",
            row.id, row.committed_at, row.author, row.subject
        )?;
    }
    Ok(())
}
