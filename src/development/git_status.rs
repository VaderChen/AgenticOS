//! 以 Git 的穩定格式讀取本機工作樹狀態。
use crate::process::{bounded_output, executable, stop_with_parent};
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::{
    collections::BTreeSet,
    env,
    ffi::OsStr,
    io::Write,
    os::unix::ffi::OsStrExt,
    path::{Path, PathBuf},
    process::Command,
    sync::atomic::AtomicBool,
    time::{Duration, Instant},
};

mod blame;
mod commit;
mod diff;
mod history;
pub(crate) use blame::blame_as_desktop;
pub use blame::blame_command;
pub(crate) use commit::commit_as_desktop;
pub use commit::{inspect_commit, write_commit_view};
pub(crate) use diff::diff_as_desktop;
pub use diff::diff_command;
pub(crate) use history::{filtered_history_as_desktop, history_as_desktop};
pub use history::{
    HistoryFilter, HistoryQuery, inspect_history, inspect_history_query, write_history_view,
    write_history_view_query,
};

#[derive(Debug)]
pub struct GitUnavailable;

impl std::fmt::Display for GitUnavailable {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str("找不到可執行的 Git")
    }
}

const MAX_ENTRIES: usize = 24;
const MAX_VIEW_ENTRIES: usize = 256;
const TIMEOUT: Duration = Duration::from_secs(10);

#[derive(Serialize)]
struct FileName {
    path: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    path_hex: Option<String>,
}

impl FileName {
    fn hex(&self) -> String {
        self.path_hex
            .clone()
            .unwrap_or_else(|| crate::monitor::process_location::hex_path(Path::new(&self.path)))
    }

    fn new(bytes: &[u8]) -> Self {
        let path = Path::new(OsStr::from_bytes(bytes));
        Self {
            path: path.to_string_lossy().into_owned(),
            path_hex: path
                .to_str()
                .is_none()
                .then(|| crate::monitor::process_location::hex_path(path)),
        }
    }
}

#[derive(Serialize)]
struct Change {
    #[serde(flatten)]
    name: FileName,
    #[serde(skip_serializing_if = "Option::is_none")]
    original: Option<FileName>,
    kind: &'static str,
    index_status: Option<char>,
    worktree_status: Option<char>,
    submodule: bool,
}

#[derive(Default, Serialize)]
struct Counts {
    changed_paths: usize,
    staged: usize,
    unstaged: usize,
    untracked_paths: usize,
    conflicts: usize,
}

#[derive(Clone, Copy, Default, Deserialize, Serialize, PartialEq, Eq)]
#[serde(rename_all = "lowercase")]
pub enum StatusFilter {
    #[default]
    All,
    Staged,
    Unstaged,
    Untracked,
    Conflicts,
}

impl std::str::FromStr for StatusFilter {
    type Err = anyhow::Error;
    fn from_str(value: &str) -> Result<Self> {
        Self::deserialize(serde_json::Value::String(value.into()))
            .context("Git 分類須為 all、staged、unstaged、untracked 或 conflicts")
    }
}

#[derive(Default, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct StatusQuery {
    pub filter: StatusFilter,
    #[serde(default)]
    pub start: usize,
    pub anchor: Option<String>,
}

impl Counts {
    fn matching(&self, filter: StatusFilter) -> usize {
        match filter {
            StatusFilter::All => self.changed_paths,
            StatusFilter::Staged => self.staged,
            StatusFilter::Unstaged => self.unstaged,
            StatusFilter::Untracked => self.untracked_paths,
            StatusFilter::Conflicts => self.conflicts,
        }
    }
}

#[derive(Serialize)]
pub struct Status {
    filter: StatusFilter,
    matched_paths: usize,
    repository: FileName,
    branch: Option<String>,
    head: Option<String>,
    upstream: Option<String>,
    ahead: Option<u32>,
    behind: Option<u32>,
    detached: bool,
    unborn: bool,
    filters_disabled: bool,
    counts: Counts,
    start: usize,
    next_start: Option<usize>,
    anchor: String,
    omitted: usize,
    changes: Vec<Change>,
}

#[cfg(test)]
fn parse(root: &[u8], data: &[u8], filters_disabled: bool, limit: usize) -> Result<Status> {
    parse_page(root, data, filters_disabled, limit, &StatusQuery::default())
}

fn parse_page(
    root: &[u8],
    data: &[u8],
    filters_disabled: bool,
    limit: usize,
    query: &StatusQuery,
) -> Result<Status> {
    let start = query.start;
    let filter = query.filter;
    // 同一個 HEAD 下，暫存區、未追蹤路徑與排序仍可能改變。
    let mut digest = Sha256::new();
    digest.update(root);
    digest.update([0, u8::from(filters_disabled)]);
    if filter != StatusFilter::All {
        digest.update(serde_json::to_vec(&filter)?);
        digest.update([0]);
    }
    digest.update(data);
    let anchor = format!("{:x}", digest.finalize());
    ensure!(
        query.anchor.as_deref().is_none_or(|value| value == anchor),
        "Git 工作樹狀態已變更，請從第一頁重新讀取"
    );
    let mut status = Status {
        filter,
        matched_paths: 0,
        repository: FileName::new(root),
        branch: None,
        head: None,
        upstream: None,
        ahead: None,
        behind: None,
        detached: false,
        unborn: false,
        filters_disabled,
        counts: Counts::default(),
        start,
        next_start: None,
        anchor,
        omitted: 0,
        changes: Vec::new(),
    };
    let mut records = data
        .strip_suffix(b"\0")
        .context("Git 工作樹狀態缺少結束標記")?
        .split(|b| *b == 0);
    while let Some(record) = records.next() {
        if let Some(header) = record.strip_prefix(b"# ") {
            let Some((key, value)) = std::str::from_utf8(header)?.split_once(' ') else {
                continue;
            };
            match key {
                "branch.head" if value == "(detached)" => status.detached = true,
                "branch.head" => status.branch = Some(value.into()),
                "branch.oid" if value == "(initial)" => status.unborn = true,
                "branch.oid" => status.head = Some(value.into()),
                "branch.upstream" => status.upstream = Some(value.into()),
                "branch.ab" => {
                    let (ahead, behind) = value.split_once(' ').context("Git 分支同步資訊錯誤")?;
                    status.ahead = Some(
                        ahead
                            .strip_prefix('+')
                            .context("Git ahead 格式錯誤")?
                            .parse()?,
                    );
                    status.behind = Some(
                        behind
                            .strip_prefix('-')
                            .context("Git behind 格式錯誤")?
                            .parse()?,
                    );
                }
                _ => {}
            }
            continue;
        }
        // 先更新整棵工作樹的統計，只有分類計數增加時才佔用該分類的頁面位置。
        let before = status.counts.matching(filter);
        let change = parse_change(record, &mut records, &mut status.counts)?;
        status.counts.changed_paths += 1;
        if before >= start
            && status.changes.len() < limit
            && status.counts.matching(filter) > before
        {
            status.changes.push(change.into_owned());
        }
    }
    status.matched_paths = status.counts.matching(filter);
    ensure!(
        start == 0 || start < status.matched_paths,
        "Git 工作樹起始索引超出範圍"
    );
    let end = start + status.changes.len();
    status.omitted = status.matched_paths - end;
    status.next_start = (status.omitted > 0).then_some(end);
    ensure!(
        status.branch.is_some() || status.detached,
        "Git 未回傳分支狀態"
    );
    Ok(status)
}

struct RawChange<'a> {
    path: &'a [u8],
    original: Option<&'a [u8]>,
    kind: &'static str,
    index_status: Option<char>,
    worktree_status: Option<char>,
    submodule: bool,
}

impl RawChange<'_> {
    fn into_owned(self) -> Change {
        Change {
            name: FileName::new(self.path),
            original: self.original.map(FileName::new),
            kind: self.kind,
            index_status: self.index_status,
            worktree_status: self.worktree_status,
            submodule: self.submodule,
        }
    }
}

fn parse_change<'a>(
    record: &'a [u8],
    records: &mut impl Iterator<Item = &'a [u8]>,
    counts: &mut Counts,
) -> Result<RawChange<'a>> {
    if let Some(path) = record.strip_prefix(b"? ") {
        counts.untracked_paths += 1;
        return Ok(RawChange {
            path,
            original: None,
            kind: "untracked",
            index_status: None,
            worktree_status: None,
            submodule: false,
        });
    }
    // 固定欄位讀完後，路徑保留原有的空格、換行及非 UTF-8 位元組。
    let skip = match record.first() {
        Some(b'1') => 5,
        Some(b'2') => 6,
        Some(b'u') => 7,
        _ => anyhow::bail!("Git 回傳未知的檔案狀態"),
    };
    let mut fields = record.splitn(skip + 4, |b| *b == b' ');
    let entry = fields.next().context("Git 記錄缺少類型")?;
    let &[index, worktree] = fields.next().context("Git 記錄缺少狀態")? else {
        anyhow::bail!("Git 檔案狀態格式錯誤");
    };
    let submodule = fields.next().is_some_and(|field| field.starts_with(b"S"));
    let path = fields
        .nth(skip)
        .filter(|path| !path.is_empty())
        .context("Git 記錄缺少檔案路徑")?;
    let (kind, original) = match entry {
        b"1" => ("tracked", None),
        b"2" => {
            let from = records
                .next()
                .filter(|path| !path.is_empty())
                .context("Git 更名記錄缺少原始路徑")?;
            let kind = if index == b'C' || worktree == b'C' {
                "copied"
            } else {
                "renamed"
            };
            (kind, Some(from))
        }
        b"u" => ("conflict", None),
        _ => anyhow::bail!("Git 記錄類型格式錯誤"),
    };
    if kind == "conflict" {
        counts.conflicts += 1;
    } else {
        counts.staged += usize::from(index != b'.');
        counts.unstaged += usize::from(worktree != b'.');
    }
    Ok(RawChange {
        path,
        original,
        kind,
        index_status: (index != b'.').then_some(char::from(index)),
        worktree_status: (worktree != b'.').then_some(char::from(worktree)),
        submodule,
    })
}

pub fn inspect(path: &Path) -> Result<Status> {
    inspect_page(path, 0, None)
}

pub fn inspect_page(path: &Path, start: usize, anchor: Option<&str>) -> Result<Status> {
    inspect_query(
        path,
        &StatusQuery {
            start,
            anchor: anchor.map(str::to_owned),
            ..Default::default()
        },
    )
}

pub fn inspect_query(path: &Path, query: &StatusQuery) -> Result<Status> {
    read(path, false, None, None, MAX_ENTRIES, query)
}

pub fn write_view(path: &Path, out: &mut impl Write) -> Result<()> {
    write_view_page(path, 0, None, out)
}

pub fn write_view_page(
    path: &Path,
    start: usize,
    anchor: Option<&str>,
    out: &mut impl Write,
) -> Result<()> {
    write_view_query(
        path,
        &StatusQuery {
            start,
            anchor: anchor.map(str::to_owned),
            ..Default::default()
        },
        out,
    )
}

pub fn write_view_query(path: &Path, query: &StatusQuery, out: &mut impl Write) -> Result<()> {
    let status = read(path, false, None, None, MAX_VIEW_ENTRIES, query)?;
    let counts = &status.counts;
    let flags = (if status.detached {
        1
    } else if status.unborn {
        2
    } else {
        0
    }) | (if status.filters_disabled { 4 } else { 0 })
        | (if status.ahead.is_some() && status.behind.is_some() {
            8
        } else {
            0
        });
    writeln!(
        out,
        "v3\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}",
        status.anchor,
        status.start,
        counts.staged,
        counts.unstaged,
        counts.untracked_paths,
        counts.conflicts,
        status.omitted,
        flags,
        status.ahead.unwrap_or(0),
        status.behind.unwrap_or(0)
    )?;
    let root = status.repository.hex();
    writeln!(out, "{}\t{}", root, view_label(&status.repository.path))?;
    writeln!(
        out,
        "{}\t{}\t{}",
        view_label(status.branch.as_deref().unwrap_or("")),
        status
            .head
            .as_deref()
            .unwrap_or("")
            .chars()
            .take(12)
            .collect::<String>(),
        view_label(status.upstream.as_deref().unwrap_or(""))
    )?;
    for change in status.changes {
        let (index, worktree) = if change.kind == "untracked" {
            ('.', '?')
        } else {
            (
                change.index_status.unwrap_or('.'),
                change.worktree_status.unwrap_or('.'),
            )
        };
        let conflict = if change.kind == "conflict" { '!' } else { '.' };
        writeln!(
            out,
            "{index}{worktree}{conflict}\t{}\t{}\t{}\t{}",
            change.name.hex(),
            change
                .original
                .as_ref()
                .map_or_else(String::new, FileName::hex),
            view_label(&change.name.path),
            change
                .original
                .as_ref()
                .map_or_else(String::new, |name| view_label(&name.path))
        )?;
    }
    Ok(())
}

fn view_label(text: &str) -> String {
    let mut chars = text.chars();
    let mut label: String = chars
        .by_ref()
        .take(160)
        .map(|c| if c.is_control() { '�' } else { c })
        .collect();
    if chars.next().is_some() {
        label.push('…');
    }
    label
}

pub(crate) fn inspect_as_desktop(
    path: &Path,
    query: &StatusQuery,
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
) -> Result<Status> {
    read(path, true, until, stop, MAX_ENTRIES, query)
}

struct Repository<'a> {
    path: &'a Path,
    git: PathBuf,
    desktop: bool,
    deadline: Option<Instant>,
    stop: Option<&'a AtomicBool>,
    root: Vec<u8>,
}

impl<'a> Repository<'a> {
    fn open(
        path: &'a Path,
        desktop: bool,
        until: Option<Instant>,
        stop: Option<&'a AtomicBool>,
    ) -> Result<Self> {
        ensure!(path.is_absolute(), "請指定 Git 工作樹中的絕對目錄路徑");
        let git = executable("git").context(GitUnavailable)?;
        let deadline = Instant::now() + TIMEOUT;
        let mut repo = Self {
            path,
            git,
            desktop,
            deadline: Some(until.map_or(deadline, |end| end.min(deadline))),
            stop,
            root: Vec::new(),
        };
        let (code, root) = repo.run(
            repo.command()?.args(["rev-parse", "--show-toplevel"]),
            16 * 1024,
        )?;
        ensure!(code.success(), "無法讀取指定目錄的 Git 工作樹");
        let root = root
            .strip_suffix(b"\n")
            .filter(|root| root.starts_with(b"/"))
            .context("Git 未回傳工作樹的絕對路徑")?;
        repo.root.extend_from_slice(root);
        Ok(repo)
    }

    fn command(&self) -> Result<Command> {
        let mut command = if self.desktop {
            crate::desktop::desktop_account::command_for(&self.git)?.0
        } else {
            let mut command = Command::new(&self.git);
            command
                .env_clear()
                .envs(env::var_os("HOME").map(|home| ("HOME", home)));
            command
        };
        command
            .env("PATH", "/usr/local/bin:/usr/bin:/bin")
            .env("LC_ALL", "C")
            .env("GIT_ALLOW_PROTOCOL", "")
            .env("GIT_NO_LAZY_FETCH", "1")
            .args([
                "--no-optional-locks",
                "-c",
                "core.fsmonitor=false",
                "-c",
                "core.hooksPath=/dev/null",
            ])
            .current_dir(self.path);
        stop_with_parent(&mut command);
        Ok(command)
    }

    fn command_without_filters(&self) -> Result<(Command, bool)> {
        // 比對工作樹內容時，停用該儲存庫可設定的外部轉換指令。
        let (code, filters) = self.run(
            self.command()?.args([
                "config",
                "--null",
                "--name-only",
                "--get-regexp",
                r"^filter\..*\.(clean|process|required)$",
            ]),
            64 * 1024,
        )?;
        ensure!(
            code.success() || (code.code() == Some(1) && filters.is_empty()),
            "無法讀取 Git 轉換設定"
        );
        let mut drivers = BTreeSet::new();
        for key in filters.split(|b| *b == 0).filter(|key| !key.is_empty()) {
            let (driver, _) = std::str::from_utf8(key)?
                .rsplit_once('.')
                .context("Git 轉換設定格式錯誤")?;
            ensure!(
                driver.starts_with("filter.") && !driver.contains('='),
                "Git 轉換設定名稱無法停用"
            );
            drivers.insert(driver);
        }
        let mut command = self.command()?;
        for driver in &drivers {
            for setting in ["clean=", "process=", "required=false"] {
                command.arg("-c").arg(format!("{driver}.{setting}"));
            }
        }
        Ok((command, !drivers.is_empty()))
    }

    fn run(
        &self,
        command: &mut Command,
        limit: u64,
    ) -> Result<(std::process::ExitStatus, Vec<u8>)> {
        bounded_output(command, &[], self.stop, limit, self.deadline)
    }
}

fn read(
    path: &Path,
    desktop: bool,
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
    limit: usize,
    query: &StatusQuery,
) -> Result<Status> {
    let start = query.start;
    let anchor = query.anchor.as_deref();
    ensure!(
        start == 0 || anchor.is_some(),
        "續讀 Git 工作樹需要清單識別碼"
    );
    ensure!(
        anchor.is_none_or(|id| id.len() == 64 && id.bytes().all(|b| b.is_ascii_hexdigit())),
        "Git 工作樹清單識別碼無效"
    );
    let repo = Repository::open(path, desktop, until, stop)?;

    let (mut status, filters_disabled) = repo.command_without_filters()?;
    status.args([
        "status",
        "--porcelain=v2",
        "-z",
        "--branch",
        "--ahead-behind",
        "--untracked-files=normal",
        "--ignore-submodules=dirty",
        "--renames",
    ]);
    let (code, output) = repo.run(&mut status, 8 * 1024 * 1024)?;
    ensure!(code.success(), "無法取得 Git 工作樹狀態");
    parse_page(&repo.root, &output, filters_disabled, limit, query)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn separates_index_worktree_conflicts_and_literal_paths() -> Result<()> {
        let report = parse(
            b"/work/\xff",
            b"# branch.oid abc\0# branch.head main\0# branch.upstream origin/main\0# branch.ab +2 -3\0\
              1 MM N... 100644 100644 100644 abc def folder/two words\0\
              2 R. N... 100644 100644 100644 abc abc R100 renamed\nfile\0original\tfile\0\
              u UU N... 100644 100644 100644 100644 abc def cab collision\0? \xfffile\0",
            false,
            MAX_ENTRIES,
        )?;
        assert_eq!(
            report.repository.path_hex.as_deref(),
            Some("2f776f726b2fff")
        );
        assert_eq!(report.branch.as_deref(), Some("main"));
        assert_eq!((report.ahead, report.behind), (Some(2), Some(3)));
        assert_eq!(report.counts.changed_paths, 4);
        assert_eq!((report.counts.staged, report.counts.unstaged), (2, 1));
        assert_eq!(
            (report.counts.conflicts, report.counts.untracked_paths),
            (1, 1)
        );
        assert_eq!(report.changes[0].name.path, "folder/two words");
        assert_eq!(report.changes[1].name.path, "renamed\nfile");
        assert_eq!(
            report.changes[1].original.as_ref().unwrap().path,
            "original\tfile"
        );
        assert_eq!(
            report.changes[3].name.path_hex.as_deref(),
            Some("ff66696c65")
        );
        Ok(())
    }

    #[test]
    fn limits_paths_without_losing_totals_and_reports_empty_branches() -> Result<()> {
        let mut data = b"# branch.oid (initial)\0# branch.head trunk\0".to_vec();
        for i in 0..MAX_ENTRIES + 6 {
            data.extend_from_slice(format!("? new {i}\0").as_bytes());
        }
        let report = parse(b"/work", &data, false, MAX_ENTRIES)?;
        assert!(report.unborn && !report.detached && report.head.is_none());
        assert_eq!(report.counts.changed_paths, MAX_ENTRIES + 6);
        assert_eq!(report.changes.len(), MAX_ENTRIES);
        assert_eq!(report.omitted, 6);
        let report = parse(
            b"/work",
            b"# branch.oid abc\0# branch.head (detached)\0",
            false,
            MAX_ENTRIES,
        )?;
        assert!(report.detached && !report.unborn && report.branch.is_none());
        assert_eq!(report.counts.changed_paths, 0);
        assert!(
            parse(
                b"/work",
                b"# branch.head main\0? missing terminator",
                false,
                MAX_ENTRIES
            )
            .is_err()
        );
        Ok(())
    }
}
