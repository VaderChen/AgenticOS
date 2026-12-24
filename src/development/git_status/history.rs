//! Git 提交紀錄供桌面、命令列及 Agent 共用。
use super::{FileName, Repository, view_label};
use anyhow::{Context, Result, ensure};
use serde::{Deserialize, Serialize};
use std::{ffi::OsStr, os::unix::ffi::OsStrExt, path::PathBuf};
use std::{io::Write, path::Path, sync::atomic::AtomicBool, time::Instant};

const PAGE: usize = 32;
const AGENT_PAGE: usize = 16;
const VIEW_LIMIT: usize = 256;
const MAX_OFFSET: usize = 200_000;

#[derive(Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub enum HistoryFilter {
    All,
    FirstParent,
    Merges,
    NoMerges,
    Roots,
    Branches,
    Remotes,
    Tags,
    Stashes,
    Ahead,
    Behind,
}

impl std::str::FromStr for HistoryFilter {
    type Err = anyhow::Error;
    fn from_str(s: &str) -> Result<Self> {
        Ok(match s {
            "all" => Self::All,
            "first-parent" => Self::FirstParent,
            "tags" => Self::Tags,
            "stashes" => Self::Stashes,
            "ahead" => Self::Ahead,
            "behind" => Self::Behind,
            "branches" => Self::Branches,
            "remotes" => Self::Remotes,
            "merges" => Self::Merges,
            "no-merges" => Self::NoMerges,
            "roots" => Self::Roots,
            _ => anyhow::bail!("Git 提交篩選須為 all、first-parent、merges、no-merges、roots、branches、remotes、tags、stashes、ahead 或 behind"),
        })
    }
}

#[derive(Clone, Serialize)]
struct Commit {
    id: String,
    committed_at: String,
    author: String,
    subject: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    branch: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    current: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    upstream: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    tag: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    tag_id: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    annotation: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    stash: Option<Stash>,
}

#[derive(Clone, Serialize)]
struct Stash {
    selector: String,
    base: String,
    index: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    untracked: Option<String>,
}

#[derive(Serialize)]
pub struct History {
    #[serde(skip_serializing_if = "Option::is_none")]
    filter: Option<HistoryFilter>,
    repository: FileName,
    #[serde(skip_serializing_if = "Option::is_none")]
    file: Option<FileName>,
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
            branch: None,
            current: None,
            upstream: None,
            tag: None,
            tag_id: None,
            annotation: None,
            stash: None,
        });
    }
    Ok(commits)
}

fn log(repo: &Repository<'_>) -> Result<std::process::Command> {
    let mut command = repo.command()?;
    command.current_dir(OsStr::from_bytes(&repo.root)).args([
        "--literal-pathspecs",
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
        "-z",
    ]);
    Ok(command)
}

const LOG_FORMAT: &str = "--format=tformat:%H%x00%cI%x00%an%x00%s";

fn pin_refs(report: &mut History, data: &[u8]) -> Result<()> {
    use sha2::{Digest, Sha256};
    let digest = format!("{:x}", Sha256::digest(&data));
    ensure!(
        report.anchor.as_ref().is_none_or(|id| id == &digest),
        "參照清單已變更，請重新整理"
    );
    report.anchor = Some(digest);
    Ok(())
}

// Stash 的序號會隨新增及刪除移動。以整份 reflog 的摘要固定續頁，
// 檢視差異時只用已取得的提交 ID，不再解析可能改變的 stash@{n}。
fn stashes(repo: &Repository<'_>, mut report: History, limit: usize) -> Result<History> {
    let (status, _) = repo.run(
        repo.command()?.args(["show-ref", "--verify", "--quiet", "refs/stash"]),
        256,
    )?;
    if status.code() == Some(1) {
        pin_refs(&mut report, &[])?;
        return Ok(report);
    }
    ensure!(status.success(), "無法確認 Git 擱置紀錄");
    let (status, data) = repo.run(
        log(repo)?.args([
            "--walk-reflogs",
            "--format=tformat:%H%x00%cI%x00%an%x00%gs%x00%P",
            "refs/stash",
            "--",
        ]),
        8 * 1024 * 1024,
    )?;
    ensure!(status.success(), "無法讀取 Git 擱置紀錄");
    pin_refs(&mut report, &data)?;
    if data.is_empty() {
        return Ok(report);
    }
    let mut fields = data.strip_suffix(b"\0").context("擱置紀錄不完整")?.split(|&b| b == 0);
    let mut number = 0;
    while let Some(id) = fields.next() {
        let date = fields.next().context("缺少擱置日期")?;
        let author = fields.next().context("缺少擱置作者")?;
        let subject = fields.next().context("缺少擱置說明")?;
        let parents = fields.next().context("缺少擱置來源")?;
        let pos = number;
        number += 1;
        if pos < report.start {
            continue;
        }
        if report.commits.len() == limit {
            report.more = true;
            report.next_start = (pos <= MAX_OFFSET).then_some(pos);
            break;
        }
        let id = std::str::from_utf8(id)?;
        let parents: Vec<_> = std::str::from_utf8(parents)?.splitn(4, ' ').collect();
        ensure!(
            valid_id(id) && matches!(parents.len(), 2 | 3) && parents.iter().all(|p| valid_id(p)),
            "Git 擱置來源無效"
        );
        report.commits.push(Commit {
            id: id.to_owned(),
            committed_at: field(date),
            author: field(author),
            subject: field(subject),
            stash: Some(Stash {
                selector: format!("stash@{{{pos}}}"),
                base: parents[0].to_owned(),
                index: parents[1].to_owned(),
                untracked: parents.get(2).map(|s| (*s).to_owned()),
            }),
            branch: None,
            current: None,
            upstream: None,
            tag: None,
            tag_id: None,
            annotation: None,
        });
    }
    Ok(report)
}

fn branches(repo: &Repository<'_>, mut report: History, limit: usize) -> Result<History> {
    // 多個分支可能指向同一提交。續頁須比對整份清單，包含目前分支與追蹤設定。
    let remote = report.filter == Some(HistoryFilter::Remotes);
    let (namespace, format) = if remote {
        // 僅讀本機追蹤參照。先排除 origin/HEAD 等符號連結及非提交物件，再套用分頁。
        ("refs/remotes/", "--format=%(symref)%00%(objecttype)%00%(objectname)%00%(committerdate:iso-strict)%00%(authorname)%00%(refname:strip=2)%00 %00%00%(subject)%00")
    } else {
        ("refs/heads/", "--format=%(objectname)%00%(committerdate:iso-strict)%00%(authorname)%00%(refname:strip=2)%00%(HEAD)%00%(upstream:short)%00%(subject)%00")
    };
    let (code, data) = repo.run(
        repo.command()?.args([
            "--no-replace-objects", "for-each-ref", "--sort=refname", format, namespace,
        ]),
        8 * 1024 * 1024,
    )?;
    ensure!(code.success(), "無法讀取 Git 分支");
    pin_refs(&mut report, &data)?;
    for line in data
        .split_inclusive(|&b| b == b'\n')
        .filter_map(|line| if remote { line.strip_prefix(b"\0commit\0") } else { Some(line) })
        .skip(report.start)
        .take(limit + 1)
    {
        if report.commits.len() == limit {
            report.more = true;
            report.next_start = Some(report.start + limit).filter(|&n| n <= MAX_OFFSET);
            break;
        }
        let row = line.strip_suffix(b"\0\n").context("Git 分支紀錄不完整")?;
        let fields: Vec<_> = row.splitn(7, |&b| b == 0).collect();
        let [id, date, author, name, head, upstream, subject] = fields.as_slice() else {
            anyhow::bail!("Git 分支紀錄無效");
        };
        let id = std::str::from_utf8(id)?;
        ensure!(
            valid_id(id) && !name.is_empty() && matches!(*head, b"*" | b" "),
            "Git 分支資料無效"
        );
        report.commits.push(Commit {
            id: id.to_owned(),
            committed_at: field(date),
            author: field(author),
            branch: Some(String::from_utf8_lossy(name).into_owned()),
            current: (!remote).then_some(*head == b"*"),
            upstream: (!upstream.is_empty())
                .then(|| String::from_utf8_lossy(upstream).into_owned()),
            subject: field(subject),
            tag: None,
            tag_id: None,
            annotation: None,
            stash: None,
        });
    }
    Ok(report)
}

fn tags(repo: &Repository<'_>, mut report: History, limit: usize) -> Result<History> {
    use std::collections::BTreeMap;
    const BOUND: u64 = 8 * 1024 * 1024;
    let (code, data) = repo.run(
        repo.command()?.args([
            "--no-replace-objects",
            "for-each-ref",
            "--sort=-version:refname",
            "--format=%(objectname)%00%(refname:strip=2)%00%(subject)%00",
            "refs/tags/",
        ]),
        BOUND,
    )?;
    ensure!(code.success(), "無法讀取 Git 版本標籤");
    pin_refs(&mut report, &data)?;
    if data.is_empty() {
        return Ok(report);
    }

    // 只傳入完整物件編號。一次解析多層附註標籤，排除指向檔案或目錄的標籤後再分頁。
    let rows = || data.split_inclusive(|&b| b == b'\n');
    let mut input = Vec::new();
    for row in rows() {
        let id = std::str::from_utf8(row.split(|&b| b == 0).next().unwrap_or_default())?;
        ensure!(valid_id(id), "Git 標籤物件編號無效");
        writeln!(input, "{id}^{{}}")?;
    }
    let (code, objects) = super::bounded_output(
        repo.command()?.args([
            "--no-replace-objects",
            "cat-file",
            "--batch-check=%(objectname) %(objecttype)",
        ]),
        &input,
        repo.stop,
        BOUND,
        repo.deadline,
    )?;
    ensure!(code.success(), "無法解析 Git 標籤");
    let mut targets = std::str::from_utf8(&objects)?.lines();
    let mut page = Vec::new();
    let mut index = 0;
    for row in rows() {
        let (target, kind) = targets
            .next()
            .and_then(|s| s.split_once(' '))
            .context("Git 標籤目標不完整")?;
        ensure!(valid_id(target), "Git 標籤目標無效");
        if matches!(kind, "tree" | "blob") {
            continue;
        }
        ensure!(kind == "commit", "Git 標籤目標類型無效");
        if index >= report.start && page.len() < limit {
            let raw = row.strip_suffix(b"\0\n").context("Git 標籤紀錄不完整")?;
            let mut fields = raw.splitn(3, |&b| b == 0);
            let id = std::str::from_utf8(fields.next().context("缺少標籤編號")?)?;
            let name = fields.next().context("缺少標籤名稱")?;
            let subject = fields.next().context("缺少標籤主旨")?;
            page.push((target, id, name, subject));
        }
        index += 1;
    }
    ensure!(targets.next().is_none(), "Git 標籤數目不符");
    if page.is_empty() {
        return Ok(report);
    }
    report.more = index > report.start + limit;
    if report.more && report.start + limit <= MAX_OFFSET {
        report.next_start = Some(report.start + limit);
    }
    // 僅查當頁提交。多個標籤可共用同一提交，輸出仍按版本順序排列。
    let mut command = log(repo)?;
    command
        .args(["--no-walk=unsorted", LOG_FORMAT])
        .args(page.iter().map(|row| row.0))
        .arg("--");
    let (code, output) = repo.run(&mut command, BOUND)?;
    ensure!(code.success(), "無法讀取標籤提交");
    let commits: BTreeMap<_, _> = parse(&output, limit)?
        .into_iter()
        .map(|c| (c.id.clone(), c))
        .collect();
    for (target, id, name, subject) in page {
        let mut commit = commits.get(target).context("找不到標籤提交")?.clone();
        commit.tag = Some(String::from_utf8_lossy(name).into_owned());
        commit.tag_id = Some(id.to_owned());
        commit.annotation = (id != target).then(|| field(subject));
        report.commits.push(commit);
    }
    Ok(report)
}

fn resolve_tip(repo: &Repository<'_>, revision: &str) -> Result<Option<String>> {
    let (code, value) = repo.run(
        repo.command()?.args([
            "--no-replace-objects",
            "rev-parse",
            "--verify",
            "--quiet",
            revision,
        ]),
        256,
    )?;
    // 無追蹤設定和分離的 HEAD 也可能由 Git 回傳 128。
    if value.is_empty() && (code.code() == Some(1)
        || (revision == "@{upstream}^{commit}" && code.code() == Some(128)))
    {
        return Ok(None);
    }
    ensure!(code.success(), "無法讀取 Git 分支提交");
    let id = std::str::from_utf8(&value)?.trim_end();
    ensure!(valid_id(id), "Git 未回傳有效的分支提交");
    Ok(Some(id.to_owned()))
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct HistoryQuery {
    pub filter: HistoryFilter,
    pub message: Option<String>,
    pub author: Option<String>,
    #[serde(default)]
    pub start: usize,
    pub anchor: Option<String>,
}

impl HistoryQuery {
    fn page(filter: HistoryFilter, start: usize, anchor: Option<&str>) -> Self {
        Self {
            filter,
            message: None,
            author: None,
            start,
            anchor: anchor.map(str::to_owned),
        }
    }

    fn searching(&self) -> bool {
        self.message.is_some() || self.author.is_some()
    }

    fn validate_search(&self, file: Option<&Path>) -> Result<()> {
        if !self.searching() {
            return Ok(());
        }
        // 先過濾提交可能略過更名所在的提交，讓 --follow 漏掉更名前的歷史。
        ensure!(file.is_none(), "請在提交紀錄中搜尋，檔案歷史需保留更名鏈");
        ensure!(
            !matches!(self.filter, HistoryFilter::Branches | HistoryFilter::Remotes
                | HistoryFilter::Tags | HistoryFilter::Stashes),
            "分支、標籤與擱置清單不適用提交搜尋"
        );
        for term in [&self.message, &self.author].into_iter().flatten() {
            ensure!(
                !term.trim().is_empty() && term.len() <= 2048 && !term.contains(char::is_control),
                "Git 搜尋條件須為非空白單行文字，最多 2048 位元組"
            );
        }
        Ok(())
    }
}

fn read(
    repo: &Repository<'_>,
    file: Option<&Path>,
    limit: usize,
    query: &HistoryQuery,
) -> Result<History> {
    query.validate_search(file)?;
    let (filter, start, pinned) = (query.filter, query.start, query.anchor.as_deref());
    ensure!(
        file.is_none() || filter == HistoryFilter::All,
        "檔案歷史不可合併使用提交篩選"
    );
    ensure!(
        start <= MAX_OFFSET && (start == 0 || pinned.is_some()),
        "續讀紀錄需要起始索引及版本識別碼"
    );
    ensure!(pinned.is_none_or(valid_id), "Git 版本識別碼無效");
    ensure!(
        file.is_none_or(super::diff::valid_file),
        "請使用工作樹根目錄下的相對檔名"
    );
    let mut report = History {
        filter: (filter != HistoryFilter::All).then_some(filter),
        file: file.map(|p| FileName::new(p.as_os_str().as_bytes())),
        repository: FileName::new(&repo.root),
        anchor: pinned.map(str::to_owned),
        start,
        next_start: None,
        more: false,
        commits: Vec::new(),
    };
    if filter == HistoryFilter::Stashes {
        return stashes(repo, report, limit);
    }
    if filter == HistoryFilter::Tags {
        return tags(repo, report, limit);
    }
    if matches!(filter, HistoryFilter::Branches | HistoryFilter::Remotes) {
        return branches(repo, report, limit);
    }
    let comparing = matches!(filter, HistoryFilter::Ahead | HistoryFilter::Behind);
    let mut range = None;
    if comparing || report.anchor.is_none() {
        let Some(head) = resolve_tip(repo, "HEAD^{commit}")? else {
            ensure!(pinned.is_none(), "目前分支已變更，請重新整理");
            return Ok(report);
        };
        if comparing {
            let Some(upstream) = resolve_tip(repo, "@{upstream}^{commit}")? else {
                ensure!(pinned.is_none(), "上游分支已變更，請重新整理");
                return Ok(report);
            };
            // 使用已解析的提交，避免讀取期間分支移動使分頁混入其他版本。
            let revisions = if filter == HistoryFilter::Ahead {
                format!("{upstream}..{head}")
            } else {
                format!("{head}..{upstream}")
            };
            pin_refs(&mut report, revisions.as_bytes())?;
            range = Some(revisions);
        } else {
            report.anchor = Some(head);
        }
    }
    let head = range.as_deref().or(report.anchor.as_deref()).context("缺少 Git 版本識別碼")?;
    let mut command = log(repo)?;
    let format = LOG_FORMAT;
    if let Some(path) = file {
        // Git 的 --follow 在比對檔名之前套用 --skip，續頁必須依符合的提交計數。
        let count = start + limit + 1;
        command
            .args(["--follow", "--find-renames"])
            .arg(format!("--max-count={count}"));
        if start == 0 {
            command.arg(format).args([head, "--"]).arg(path);
        } else {
            let (status, ids) = repo.run(
                command.args(["--format=tformat:%H", head, "--"]).arg(path),
                count as u64 * 65,
            )?;
            ensure!(status.success(), "無法讀取 Git 檔案歷史");
            let width = head.len() + 1;
            ensure!(ids.len() % width == 0, "Git 檔案歷史未完整結束");
            if ids.len() / width <= start {
                return Ok(report);
            }
            command = log(repo)?;
            command.args(["--no-walk=unsorted", format]);
            for row in ids.chunks_exact(width).skip(start) {
                let id = std::str::from_utf8(&row[..width - 1])?;
                ensure!(
                    row[width - 1] == 0 && valid_id(id),
                    "Git 提交紀錄識別碼無效"
                );
                command.arg(id);
            }
            command.arg("--");
        }
    } else {
        // 直接由 Git 在分頁前比對，以固定字串避免設定或使用者輸入改變比對語法。
        if query.searching() {
            command.args(["--fixed-strings", "--regexp-ignore-case"]);
            if let Some(text) = &query.message {
                command.arg(format!("--grep={text}"));
            }
            if let Some(text) = &query.author {
                command.arg(format!("--author={text}"));
            }
        }
        match filter {
            HistoryFilter::FirstParent => {
                command.arg("--first-parent");
            }
            HistoryFilter::Merges => {
                command.arg("--merges");
            }
            HistoryFilter::NoMerges => {
                command.arg("--no-merges");
            }
            HistoryFilter::Roots => {
                command.arg("--max-parents=0");
            }
            HistoryFilter::All | HistoryFilter::Branches | HistoryFilter::Remotes | HistoryFilter::Tags | HistoryFilter::Stashes
            | HistoryFilter::Ahead | HistoryFilter::Behind => {}
        }
        command
            .arg(format)
            .arg(format!("--skip={start}"))
            .arg(format!("--max-count={}", limit + 1))
            .args([head, "--"]);
    }
    let (code, output) = repo.run(&mut command, 4 * 1024 * 1024)?;
    ensure!(code.success(), "無法讀取 Git 提交紀錄");
    report.commits = parse(&output, limit + 1)?;
    report.more = report.commits.len() > limit;
    report.commits.truncate(limit);
    if report.more && start + limit <= MAX_OFFSET {
        report.next_start = Some(start + limit);
    }
    Ok(report)
}

pub fn inspect_history(
    path: &Path,
    file: Option<&Path>,
    start: usize,
    anchor: Option<&str>,
    filter: HistoryFilter,
) -> Result<History> {
    inspect_history_query(path, file, &HistoryQuery::page(filter, start, anchor))
}

pub fn inspect_history_query(
    path: &Path,
    file: Option<&Path>,
    query: &HistoryQuery,
) -> Result<History> {
    read(&Repository::open(path, false, None, None)?, file, PAGE, query)
}

pub(crate) fn filtered_history_as_desktop(
    path: &Path,
    request: &str,
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
) -> Result<History> {
    let query: HistoryQuery = serde_json::from_str(request).context("Git 提交篩選查詢格式錯誤")?;
    read(&Repository::open(path, true, until, stop)?, None, AGENT_PAGE, &query)
}

pub(crate) fn history_as_desktop(
    path: &Path,
    start: usize,
    anchor: Option<&str>,
    request: Option<&str>,
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
) -> Result<History> {
    #[derive(Deserialize)]
    #[serde(deny_unknown_fields)]
    struct Query {
        file: Option<PathBuf>,
        file_hex: Option<String>,
        #[serde(default)]
        start: usize,
        anchor: Option<String>,
    }
    let query = request.map(serde_json::from_str::<Query>).transpose()?;
    let file = match &query {
        None => None,
        Some(q) => Some(match (&q.file, &q.file_hex) {
            (Some(path), None) => path.clone(),
            (None, Some(hex)) => super::diff::path_from_hex(hex)?,
            _ => anyhow::bail!("請指定一個檔案路徑或十六進位檔名"),
        }),
    };
    let (start, anchor) = query
        .as_ref()
        .map_or((start, anchor), |q| (q.start, q.anchor.as_deref()));
    read(
        &Repository::open(path, true, until, stop)?,
        file.as_deref(),
        AGENT_PAGE,
        &HistoryQuery::page(HistoryFilter::All, start, anchor),
    )
}

pub fn write_history_view(
    file: Option<&Path>,
    path: &Path,
    start: usize,
    anchor: Option<&str>,
    filter: HistoryFilter,
    output: impl Write,
) -> Result<()> {
    write_history_view_query(file, path, &HistoryQuery::page(filter, start, anchor), output)
}

pub fn write_history_view_query(
    file: Option<&Path>,
    path: &Path,
    query: &HistoryQuery,
    mut output: impl Write,
) -> Result<()> {
    let report = read(&Repository::open(path, false, None, None)?, file, VIEW_LIMIT, query)?;
    let continuation = match (report.more, report.next_start) {
        (false, _) => 0,
        (true, Some(_)) => 1,
        (true, None) => 2,
    };
    if file.is_some() || query.filter != HistoryFilter::All || query.searching() {
        writeln!(
            output,
            "g2\t{continuation}\t{}",
            report.anchor.as_deref().unwrap_or_default()
        )?;
    } else {
        writeln!(output, "g1\t{continuation}")?;
    }
    let path = &report.repository.path;
    let root = report
        .repository
        .path_hex
        .unwrap_or_else(|| crate::monitor::process_location::hex_path(Path::new(path)));
    writeln!(
        output,
        "{}\t{}",
        root,
        view_label(report.file.as_ref().map_or(path, |f| &f.path))
    )?;
    for mut row in report.commits {
        if let Some(stash) = row.stash {
            row.subject = format!("{}\t{}\t{}   {}", stash.index, stash.untracked.unwrap_or_default(), stash.selector, row.subject);
        }
        if let Some(name) = row.tag {
            let label = row
                .annotation
                .as_deref()
                .filter(|a| !a.is_empty())
                .unwrap_or(&row.subject);
            row.subject = format!("{}   {label}", view_label(&name));
        }
        if let Some(name) = row.branch {
            let mark = if row.current == Some(true) { "* " } else { "" };
            let tracking = row
                .upstream
                .map(|u| format!(" → {}", view_label(&u)))
                .unwrap_or_default();
            row.subject = format!("{mark}{}{tracking}   {}", view_label(&name), row.subject);
        }
        writeln!(
            output,
            "{}\t{}\t{}\t{}",
            row.id, row.committed_at, row.author, row.subject
        )?;
    }
    Ok(())
}
