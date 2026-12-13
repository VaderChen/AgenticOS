//! 以單一已確認的 Git 提交讀取變更路徑。
use super::{FileName, Repository, history::valid_id, view_label};
use anyhow::{Context, Result, ensure};
use serde::Serialize;
use std::{io::Write, path::Path, sync::atomic::AtomicBool, time::Instant};

const PAGE: usize = 32;
const AGENT_PAGE: usize = 16;
const VIEW_LIMIT: usize = 256;

#[derive(Serialize)]
struct ChangedPath {
    #[serde(flatten)]
    name: FileName,
    #[serde(skip_serializing_if = "Option::is_none")]
    original: Option<FileName>,
    status: char,
}

#[derive(Serialize)]
pub struct CommitChanges {
    commit: String,
    first_parent: Option<String>,
    start: usize,
    total: usize,
    next_start: Option<usize>,
    changes: Vec<ChangedPath>,
}

pub(super) fn resolve(repo: &Repository<'_>, id: &str) -> Result<(String, Option<String>)> {
    ensure!(valid_id(id), "請使用完整的 Git 提交識別碼");
    let commit = id.to_ascii_lowercase();
    let (code, resolved) = repo.run(
        repo.command()?
            .args(["--no-replace-objects", "rev-parse", "--verify", "--quiet"])
            .arg(format!("{commit}^{{commit}}")),
        256,
    )?;
    ensure!(
        code.success() && resolved.strip_suffix(b"\n") == Some(commit.as_bytes()),
        "找不到指定的本機 Git 提交"
    );
    let (code, object) = repo.run(
        repo.command()?
            .args(["--no-replace-objects", "cat-file", "commit", &commit]),
        1024 * 1024,
    )?;
    ensure!(code.success(), "無法讀取 Git 提交");
    let first_parent = object
        .split(|&byte| byte == b'\n')
        .take_while(|line| !line.is_empty())
        .find_map(|line| line.strip_prefix(b"parent "))
        .map(std::str::from_utf8)
        .transpose()?;
    ensure!(first_parent.is_none_or(valid_id), "Git 父提交識別碼無效");
    Ok((commit, first_parent.map(str::to_owned)))
}

fn read(repo: &Repository<'_>, id: &str, start: usize, limit: usize) -> Result<CommitChanges> {
    let (commit, first_parent) = resolve(repo, id)?;
    let mut command = repo.command()?;
    command.args([
        "--no-replace-objects",
        "diff-tree",
        "-r",
        "--root",
        "--name-status",
        "-z",
        "--no-commit-id",
        "--no-relative",
        "--no-color",
        "--no-ext-diff",
        "--no-textconv",
        "--ignore-submodules=none",
        "--find-renames=50%",
        "-l1000",
    ]);
    if let Some(parent) = &first_parent {
        command.arg(parent);
    }
    let (code, output) = repo.run(command.args([&commit, "--"]), 4 * 1024 * 1024)?;
    ensure!(code.success(), "無法比較 Git 提交與它的第一個父提交");
    let mut report = CommitChanges {
        commit,
        first_parent,
        start,
        total: 0,
        next_start: None,
        changes: Vec::new(),
    };
    if !output.is_empty() {
        let mut fields = output
            .strip_suffix(b"\0")
            .context("Git 變更路徑未完整結束")?
            .split(|&byte| byte == 0);
        while let Some(status) = fields.next() {
            let (&kind, score) = status.split_first().context("缺少 Git 變更類型")?;
            let moved = matches!(kind, b'R' | b'C');
            ensure!(
                if moved {
                    !score.is_empty() && score.iter().all(u8::is_ascii_digit)
                } else {
                    matches!(kind, b'A' | b'D' | b'M' | b'T') && score.is_empty()
                },
                "Git 變更類型無效"
            );
            let mut path = fields
                .next()
                .filter(|name| !name.is_empty())
                .context("缺少 Git 變更路徑")?;
            let original = if moved {
                let source = path;
                path = fields
                    .next()
                    .filter(|name| !name.is_empty())
                    .context("缺少 Git 更名目的地")?;
                Some(source)
            } else {
                None
            };
            if report.total >= start && report.changes.len() < limit {
                report.changes.push(ChangedPath {
                    name: FileName::new(path),
                    original: original.map(FileName::new),
                    status: char::from(kind),
                });
            }
            report.total += 1;
        }
        report.next_start = start
            .checked_add(report.changes.len())
            .filter(|next| *next < report.total);
    }
    Ok(report)
}

pub fn inspect_commit(path: &Path, id: &str, start: usize) -> Result<CommitChanges> {
    read(&Repository::open(path, false, None, None)?, id, start, PAGE)
}

pub(crate) fn commit_as_desktop(
    path: &Path,
    id: &str,
    start: usize,
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
) -> Result<CommitChanges> {
    read(
        &Repository::open(path, true, until, stop)?,
        id,
        start,
        AGENT_PAGE,
    )
}

pub fn write_commit_view(
    path: &Path,
    id: &str,
    start: usize,
    mut output: impl Write,
) -> Result<()> {
    let report = read(
        &Repository::open(path, false, None, None)?,
        id,
        start,
        VIEW_LIMIT,
    )?;
    if start == 0 {
        writeln!(output, "d2\t{}\t{}", report.commit, report.total)?;
    } else {
        ensure!(start < report.total, "Git 變更路徑起始索引超出範圍");
        writeln!(output, "d3\t{}\t{}\t{}", report.commit, report.total, start)?;
    }
    for row in report.changes {
        let original = row
            .original
            .as_ref()
            .map(|file| view_label(&file.path))
            .unwrap_or_default();
        writeln!(
            output,
            "{}\t{}\t{}\t{}\t{}",
            row.status,
            row.name.hex(),
            row.original
                .as_ref()
                .map_or_else(String::new, FileName::hex),
            view_label(&row.name.path),
            original
        )?;
    }
    Ok(())
}
