//! 以桌面帳號預覽本機 Git 差異。輸出可依雜湊續讀。
use super::{FileName, Repository, commit, history::valid_id};
use crate::files::file_checksum::revision_token;
use anyhow::{Context, Result, bail, ensure};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::{
    ffi::{OsStr, OsString},
    fs,
    io::{BufWriter, Write},
    os::unix::ffi::{OsStrExt, OsStringExt},
    path::{Path, PathBuf},
    process::Command,
    sync::atomic::AtomicBool,
    time::Instant,
};

mod lines;

const VIEW_LINES: usize = 64;
const PATCH_LIMIT: u64 = 4 * 1024 * 1024;

const DEFAULT_CONTEXT: u8 = 3;

struct Request<'a> {
    scope: &'a str,
    context_lines: u8,
    ignore_space_change: bool,
    file: &'a Path,
    original: Option<&'a Path>,
    commit: Option<&'a str>,
    start: usize,
    anchor: Option<&'a str>,
}

#[derive(Serialize)]
struct Line<'a> {
    kind: &'static str,
    text: std::borrow::Cow<'a, str>,
    truncated: bool,
    old_line: Option<u64>,
    new_line: Option<u64>,
}

#[derive(Serialize)]
struct Diff<'a> {
    scope: &'a str,
    context_lines: u8,
    ignore_space_change: bool,
    file: FileName,
    filters_disabled: bool,
    start: usize,
    total: usize,
    next_start: Option<usize>,
    additions: usize,
    deletions: usize,
    hunk_count: usize,
    hunks_before: usize,
    previous_hunk_start: Option<usize>,
    next_hunk_start: Option<usize>,
    anchor: String,
    lines: Vec<Line<'a>>,
}

pub(super) fn valid_file(path: &Path) -> bool {
    let raw = path.as_os_str().as_bytes();
    raw.len() < 4096
        && raw
            .split(|b| *b == b'/')
            .all(|part| !matches!(part, b"" | b"." | b".." | b".git") && !part.contains(&0))
}

struct Patch {
    bytes: Vec<u8>,
    filters_disabled: bool,
    editor_version: Option<String>,
}

fn current_editor_version(path: &Path) -> Option<String> {
    let metadata = fs::symlink_metadata(path).ok()?;
    (metadata.is_file() && metadata.len() <= 64 * 1024).then(|| revision_token(&metadata))
}

fn matches_current_file(repo: &Repository<'_>, path: &Path, patch: &[u8]) -> Result<bool> {
    let mut headers = patch
        .split(|&byte| byte == b'\n')
        .filter(|line| line.starts_with(b"diff --"));
    if headers.next().is_none() || headers.next().is_some() {
        return Ok(false);
    }
    let Some(index) = patch
        .split(|&byte| byte == b'\n')
        .take_while(|line| !line.starts_with(b"@@"))
        .find_map(|line| line.strip_prefix(b"index "))
    else {
        return Ok(false);
    };
    let Some(target) = std::str::from_utf8(index)?
        .split_once("..")
        .and_then(|(_, objects)| objects.split_ascii_whitespace().next())
        .filter(|id| valid_id(id))
    else {
        return Ok(false);
    };
    let (status, hash) = repo.run(
        repo.command()?
            .args(["hash-object", "--no-filters", "--"])
            .arg(path),
        256,
    )?;
    Ok(status.success() && hash.strip_suffix(b"\n") == Some(target.as_bytes()))
}

fn patch_config(command: &mut Command, root: &Path) {
    command.current_dir(root).args([
        "--no-replace-objects",
        "--literal-pathspecs",
        "-c",
        "core.quotePath=true",
        "-c",
        "diff.suppressBlankEmpty=false",
    ]);
}

fn patch_options(command: &mut Command, context_lines: u8, ignore_space_change: bool) {
    if ignore_space_change {
        command.arg("--ignore-space-change");
    }
    command.arg(format!("--unified={context_lines}"));
    command.args([
        "--patch",
        "--full-index",
        "--no-color",
        "--no-ext-diff",
        "--no-textconv",
        "--no-relative",
        "--src-prefix=a/",
        "--dst-prefix=b/",
        "--inter-hunk-context=0",
        "--diff-algorithm=myers",
        "--submodule=short",
        "--output-indicator-new=+",
        "--output-indicator-old=-",
        "--output-indicator-context= ",
    ]);
}

// Git 的合併衝突在 --patch-with-raw 模式只傳回路徑；核對單一路徑後再取合併差異。
fn combined_patch(
    repo: &Repository<'_>,
    root: &Path,
    file: &Path,
    context_lines: u8,
    ignore_space_change: bool,
) -> Result<Vec<u8>> {
    let (mut command, _) = repo.command_without_filters()?;
    patch_config(&mut command, root);
    command.args(["diff", "--cc", "--ignore-submodules=dirty"]);
    patch_options(&mut command, context_lines, ignore_space_change);
    let (status, bytes) = repo.run(command.arg("--").arg(file), PATCH_LIMIT)?;
    let mut headers = bytes
        .split(|&b| b == b'\n')
        .filter(|line| line.starts_with(b"diff --"));
    let name = file.as_os_str().as_bytes();
    ensure!(
        status.success()
            && (bytes.is_empty()
                || headers
                    .next()
                    .and_then(|line| line.strip_prefix(b"diff --cc "))
                    .is_some_and(|label| label == name || label == quoted_path(name).as_bytes())
                    && headers.next().is_none()),
        "Git 衝突差異已變更，請重新讀取"
    );
    Ok(bytes)
}

fn quoted_path(path: &[u8]) -> String {
    let mut quoted = String::with_capacity(path.len() + 2);
    quoted.push('"');
    for byte in path {
        match byte {
            b'"' => quoted.push_str("\\\""),
            b'\\' => quoted.push_str("\\\\"),
            b'\n' => quoted.push_str("\\n"),
            b'\r' => quoted.push_str("\\r"),
            b'\t' => quoted.push_str("\\t"),
            7 => quoted.push_str("\\a"),
            8 => quoted.push_str("\\b"),
            11 => quoted.push_str("\\v"),
            12 => quoted.push_str("\\f"),
            b' '..=b'~' => quoted.push(char::from(*byte)),
            byte => quoted.push_str(&format!("\\{byte:03o}")),
        }
    }
    quoted.push('"');
    quoted
}

fn patch(repo: &Repository<'_>, request: &Request<'_>, editor: bool) -> Result<Patch> {
    let Request {
        scope,
        file,
        original,
        commit: id,
        context_lines,
        ignore_space_change,
        ..
    } = *request;
    ensure!(context_lines <= 100, "Git 差異前後行數須介於 0 與 100 之間");
    ensure!(
        valid_file(file) && original.is_none_or(valid_file),
        "請指定工作樹根目錄下的檔案相對路徑"
    );
    ensure!(
        matches!(scope, "staged" | "unstaged" | "untracked" | "commit"),
        "Git 比較來源無效"
    );
    ensure!(
        id.is_some() == (scope == "commit"),
        "提交差異須提供完整提交識別碼"
    );
    ensure!(
        original.is_none() || matches!(scope, "staged" | "commit"),
        "更名前路徑只可用於已暫存或提交差異"
    );

    let root = Path::new(OsStr::from_bytes(&repo.root));
    let current = root.join(file);
    let before = if editor {
        current_editor_version(&current)
    } else {
        None
    };
    let (mut command, filters_disabled) = if matches!(scope, "unstaged" | "untracked") {
        repo.command_without_filters()?
    } else {
        (repo.command()?, false)
    };
    if scope == "untracked" {
        let (status, listed) = repo.run(
            repo.command()?
                .current_dir(root)
                .args([
                    "--literal-pathspecs",
                    "ls-files",
                    "-z",
                    "--others",
                    "--exclude-standard",
                    "--",
                ])
                .arg(file),
            64 * 1024,
        )?;
        ensure!(
            status.success() && listed.strip_suffix(b"\0") == Some(file.as_os_str().as_bytes()),
            "未追蹤差異須指定單一未忽略的檔案"
        );
    }
    patch_config(&mut command, root);
    let parent_and_commit = id.map(|id| commit::resolve(repo, id)).transpose()?;
    if parent_and_commit.is_some() {
        command.args(["diff-tree", "-r", "--root", "--no-commit-id"]);
    } else {
        command.arg("diff");
        match scope {
            "staged" => {
                command.arg("--cached");
            }
            "untracked" => {
                command.arg("--no-index");
            }
            _ => {}
        }
    }
    patch_options(&mut command, context_lines, ignore_space_change);
    if scope != "untracked" {
        command.args([
            "--patch-with-raw",
            "-z",
            "--find-renames=50%",
            "-l1000",
            "--ignore-submodules=dirty",
        ]);
    }
    if let Some((commit, parent)) = &parent_and_commit {
        command.args(parent.as_ref()).arg(commit);
    }
    command.arg("--");
    if scope == "untracked" {
        // 保留相對路徑，同時避免名為「-」的檔案被當成標準輸入。
        if file == Path::new("-") {
            command.args(["/dev/null", "./-"]);
        } else {
            command.arg("/dev/null").arg(file);
        }
    } else {
        command.arg(file).args(original);
    }
    let (status, mut bytes) = repo.run(&mut command, PATCH_LIMIT)?;
    ensure!(
        status.success() || (scope == "untracked" && status.code() == Some(1)),
        "無法讀取 Git 差異"
    );
    // --patch-with-raw -z 在只剩被忽略的空白時可能只輸出分隔符。
    if ignore_space_change && scope != "untracked" && bytes == [0] {
        bytes.clear();
    }
    if scope != "untracked" && !bytes.is_empty() {
        match patch_offset(&bytes, file, original)? {
            Some(offset) => {
                bytes.drain(..offset);
            }
            None if scope == "unstaged" => {
                bytes = combined_patch(repo, root, file, context_lines, ignore_space_change)?
            }
            None => bytes.clear(),
        }
    }
    let editor_version = before.filter(|version| {
        !bytes.is_empty()
            && (matches!(scope, "unstaged" | "untracked")
                || matches_current_file(repo, &current, &bytes).unwrap_or(false))
            && current_editor_version(&current).as_ref() == Some(version)
    });
    Ok(Patch {
        bytes,
        filters_disabled,
        editor_version,
    })
}

// 字面路徑規格仍會比對目錄下的後代。從同一次比較的原始清單核對精確檔名。
fn patch_offset(bytes: &[u8], file: &Path, original: Option<&Path>) -> Result<Option<usize>> {
    let mut fields = bytes.split(|&b| b == 0);
    let mut offset = 0;
    let mut found = false;
    let mut combined = false;
    loop {
        let meta = fields.next().context("Git 差異缺少路徑終止標記")?;
        offset += meta.len() + 1;
        if meta.is_empty() {
            ensure!(
                found && (offset <= bytes.len() || combined),
                "Git 差異找不到指定的檔案"
            );
            return Ok((offset <= bytes.len()).then_some(offset));
        }
        ensure!(meta.starts_with(b":"), "Git 差異格式無效");
        let combined_record = meta.starts_with(b"::");
        combined |= combined_record;
        let status = meta
            .rsplit(|&b| b == b' ')
            .next()
            .and_then(|code| code.first());
        let path_count = if !combined_record && matches!(status, Some(b'R' | b'C')) {
            2
        } else {
            1
        };
        for _ in 0..path_count {
            let name = fields
                .next()
                .filter(|name| !name.is_empty())
                .context("Git 差異缺少檔名")?;
            let matches = name == file.as_os_str().as_bytes();
            ensure!(
                matches || original.is_some_and(|old| name == old.as_os_str().as_bytes()),
                "Git 差異包含指定檔案以外的路徑"
            );
            found |= matches;
            offset += name.len() + 1;
        }
    }
}

fn preview<'a>(
    request: &Request<'a>,
    patch: &'a [u8],
    filters_disabled: bool,
    limit: usize,
    line_limit: usize,
) -> Result<Diff<'a>> {
    let mut hash = Sha256::new();
    if request.ignore_space_change {
        hash.update(b"ignore-space-change\0");
    }
    hash.update(patch);
    let anchor = format!("{:x}", hash.finalize());
    ensure!(
        request
            .anchor
            .as_deref()
            .is_none_or(|expected| expected == anchor),
        "Git 差異已變更，請從第一頁重新讀取"
    );
    ensure!(
        request.start == 0 || request.anchor.is_some(),
        "續讀 Git 差異時須提供 anchor"
    );
    let mut reader = lines::Rows::default();
    let mut lines = Vec::new();
    let mut total = 0;
    let (mut additions, mut deletions) = (0, 0);
    let (mut hunk_count, mut hunks_before) = (0, 0);
    let (mut previous_hunk_start, mut next_hunk_start) = (None, None);
    let end = request.start.saturating_add(limit);
    for (index, raw) in patch.split_inclusive(|&byte| byte == b'\n').enumerate() {
        let raw = raw.strip_suffix(b"\n").unwrap_or(raw);
        let (kind, position) = reader.read(raw);
        // 與行號共用一次解析，僅記住本頁兩側最近的區塊。
        match kind {
            "addition" => additions += 1,
            "deletion" => deletions += 1,
            "hunk" => {
                hunk_count += 1;
                if index < request.start {
                    hunks_before += 1;
                    previous_hunk_start = Some(index);
                } else if index >= end && next_hunk_start.is_none() {
                    next_hunk_start = Some(index);
                }
            }
            _ => {}
        }
        total += 1;
        if index >= request.start && lines.len() < limit {
            let text = String::from_utf8_lossy(raw);
            let mut end = text.len().min(line_limit);
            while !text.is_char_boundary(end) {
                end -= 1;
            }
            let truncated = end < text.len();
            let text = if truncated {
                text[..end].to_owned().into()
            } else {
                text
            };
            lines.push(Line {
                kind,
                text,
                truncated,
                old_line: position.old,
                new_line: position.new,
            });
        }
    }
    ensure!(request.start <= total, "Git 差異的起始索引超出範圍");
    Ok(Diff {
        scope: request.scope,
        context_lines: request.context_lines,
        ignore_space_change: request.ignore_space_change,
        file: FileName::new(request.file.as_os_str().as_bytes()),
        filters_disabled,
        start: request.start,
        total,
        additions,
        deletions,
        hunk_count,
        hunks_before,
        previous_hunk_start,
        next_hunk_start,
        next_start: (request.start + lines.len() < total).then_some(request.start + lines.len()),
        anchor,
        lines,
    })
}

pub(super) fn path_from_hex(value: &str) -> Result<PathBuf> {
    ensure!(
        value.len() % 2 == 0 && value.len() < 8192 && value.bytes().all(|b| b.is_ascii_hexdigit()),
        "Git 檔名的十六進位格式錯誤"
    );
    let bytes = (0..value.len())
        .step_by(2)
        .map(|i| u8::from_str_radix(&value[i..i + 2], 16))
        .collect::<Result<Vec<_>, _>>()?;
    Ok(OsString::from_vec(bytes).into())
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct ToolRequest {
    scope: String,
    context_lines: Option<u8>,
    #[serde(default)]
    ignore_space_change: bool,
    file: Option<PathBuf>,
    file_hex: Option<String>,
    original: Option<PathBuf>,
    original_hex: Option<String>,
    commit: Option<String>,
    #[serde(default)]
    start: usize,
    anchor: Option<String>,
    origin: Option<usize>,
}

pub(crate) fn diff_as_desktop(
    path: &Path,
    request: &str,
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
) -> Result<serde_json::Value> {
    ensure!(request.len() <= 32 * 1024, "Git 差異請求過長");
    let args: ToolRequest = serde_json::from_str(request)?;
    ensure!(
        args.file.is_some() != args.file_hex.is_some()
            && !(args.original.is_some() && args.original_hex.is_some()),
        "請使用路徑或十六進位檔名擇一指定檔案"
    );
    let file = args
        .file
        .or(args.file_hex.as_deref().map(path_from_hex).transpose()?)
        .context("缺少 Git 檔名")?;
    let original = args.original.or(args
        .original_hex
        .as_deref()
        .map(path_from_hex)
        .transpose()?);
    let request = Request {
        scope: &args.scope,
        context_lines: args.context_lines.unwrap_or(DEFAULT_CONTEXT),
        ignore_space_change: args.ignore_space_change,
        file: &file,
        original: original.as_deref(),
        commit: args.commit.as_deref(),
        start: args.start,
        anchor: args.anchor.as_deref(),
    };
    let repo = Repository::open(path, true, until, stop)?;
    let patch = patch(&repo, &request, false)?;
    let report = preview(&request, &patch.bytes, patch.filters_disabled, 32, 512)?;
    if let Some(index) = args.origin {
        return line_origin(repo, &request, &patch.bytes, &report, index);
    }
    Ok(serde_json::to_value(report)?)
}

fn write_view(out: &mut impl Write, report: &Diff<'_>, version: Option<&str>) -> Result<()> {
    writeln!(
        out,
        "p3\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}",
        report.anchor,
        report.start,
        report.total,
        u8::from(report.filters_disabled),
        report.additions,
        report.deletions,
        report.hunk_count,
        report.hunks_before,
        // 傳輸時以零表示沒有區塊，其他位置加一。
        report.previous_hunk_start.map_or(0, |n| n + 1),
        report.next_hunk_start.map_or(0, |n| n + 1),
        version.unwrap_or("")
    )?;
    for line in &report.lines {
        let kind = match line.kind {
            "hunk" => 'h',
            "addition" => '+',
            "deletion" => '-',
            "context" => ' ',
            _ => '=',
        };
        write!(
            out,
            "{kind}\t{}\t{}\t",
            line.old_line.unwrap_or(0),
            line.new_line.unwrap_or(0)
        )?;
        for c in line.text.chars() {
            if c == '\t' {
                out.write_all(b"    ")?;
            } else if c.is_control()
                || matches!(c, '\u{202a}'..='\u{202e}' | '\u{2066}'..='\u{2069}')
            {
                out.write_all("�".as_bytes())?;
            } else {
                write!(out, "{c}")?;
            }
        }
        if line.truncated {
            out.write_all("…".as_bytes())?;
        }
        out.write_all(b"\n")?;
    }
    Ok(())
}

// 以同一份差異的行號追溯，避免工作樹更新後仍使用畫面上的舊座標。
fn line_origin(
    repo: Repository<'_>,
    request: &Request<'_>,
    bytes: &[u8],
    report: &Diff<'_>,
    index: usize,
) -> Result<serde_json::Value> {
    ensure!(request.anchor.is_some(), "追查來源需要差異識別碼");
    let line = report.lines.get(index).context("行號不在此頁")?;
    let old = request.original.unwrap_or(request.file);
    let (file, number, revision) = if let Some(id) = request.commit {
        if let Some(number) = line.new_line {
            (request.file, number, id.to_owned())
        } else {
            let (_, parent) = commit::resolve(&repo, id)?;
            (
                old,
                line.old_line.context("缺少原始行號")?,
                parent.context("缺少父提交")?,
            )
        }
    } else {
        let number = line.old_line.context("尚未提交的新增行")?;
        // 未暫存差異的舊側可能已含暫存修改，只有內容與 HEAD 相同才可沿用行號。
        let base = bytes
            .split(|b| *b == b'\n')
            .take_while(|row| !row.starts_with(b"@@"))
            .find_map(|row| row.strip_prefix(b"index "))
            .and_then(|row| row.split(|b| *b == b'.').next())
            .filter(|id| matches!(id.len(), 40 | 64))
            .context("無法確認舊版內容")?;
        let (code, value) = repo.run(
            repo.command()?.args([
                "--no-replace-objects",
                "rev-parse",
                "--verify",
                "HEAD^{commit}",
            ]),
            256,
        )?;
        let id = std::str::from_utf8(&value)?.trim_end();
        ensure!(code.success() && valid_id(id), "無法確認目前提交");
        let mut spec = OsString::from(format!("{id}:"));
        spec.push(old);
        let (code, blob) = repo.run(
            repo.command()?
                .args(["--no-replace-objects", "rev-parse", "--verify"])
                .arg(spec),
            256,
        )?;
        ensure!(
            code.success() && blob.strip_suffix(b"\n") == Some(base),
            "舊版內容與 HEAD 不同"
        );
        (old, number, id.to_owned())
    };
    let result = super::blame::inspect(repo, file, number.try_into()?, 1, Some(&revision))?;
    Ok(serde_json::json!({
        "anchor": report.anchor, "start": report.start, "origin": index,
        "old_line": line.old_line, "new_line": line.new_line,
        "kind": line.kind, "attribution": result,
    }))
}

fn write_origin(result: &serde_json::Value) -> Result<()> {
    let span = &result["attribution"]["ranges"][0];
    let id = span["id"].as_str().context("無來源提交")?;
    let author = span["author"].as_str().context("無作者")?;
    let subject = span["subject"].as_str().context("無主旨")?;
    let path = super::view_label(
        span["original_file"]["path"]
            .as_str()
            .context("無來源檔名")?,
    );
    let label = format!(
        "{} · {author} · {subject}\t{path}:{}\t{id}",
        &id[..12],
        span["original_first"]
    );
    println!(
        "{}",
        label.replace(
            [
                '\u{202a}', '\u{202b}', '\u{202c}', '\u{202d}', '\u{202e}', '\u{2066}', '\u{2067}',
                '\u{2068}', '\u{2069}'
            ],
            "�"
        )
    );
    Ok(())
}

pub fn diff_command(args: &[OsString], ui: bool) -> Result<()> {
    const USAGE: &str = "用法 agenticos --git-diff 目錄 staged|unstaged|untracked|commit 檔案 [--commit 提交] [--from 舊檔名] [--context 行數] [--ignore-space-change] [--page 起始索引 anchor [--origin 頁內索引]]";
    let [directory, scope, file, options @ ..] = args else {
        bail!("{USAGE}");
    };
    let mut original = None;
    let mut commit = None;
    let mut anchor = None;
    let mut start = 0;
    let mut origin = None;
    let mut context_lines = None;
    let mut ignore_space_change = false;
    let mut options = options.iter();
    while let Some(option) = options.next() {
        match option.to_str() {
            Some("--origin") if origin.is_none() => {
                origin = Some(
                    options
                        .next()
                        .and_then(|v| v.to_str())
                        .context(USAGE)?
                        .parse::<usize>()?,
                );
            }
            Some("--commit") if commit.is_none() => {
                commit = Some(options.next().and_then(|s| s.to_str()).context(USAGE)?);
            }
            Some("--from") if original.is_none() => {
                original = Some(Path::new(options.next().context(USAGE)?));
            }
            Some("--ignore-space-change") if !ignore_space_change => ignore_space_change = true,
            Some("--context") if context_lines.is_none() => {
                let value = options.next().and_then(|s| s.to_str()).context(USAGE)?;
                context_lines = Some(value.parse::<u8>().context(USAGE)?);
            }
            Some("--page") if anchor.is_none() => {
                start = options
                    .next()
                    .and_then(|s| s.to_str())
                    .and_then(|s| s.parse().ok())
                    .context(USAGE)?;
                anchor = Some(options.next().and_then(|s| s.to_str()).context(USAGE)?);
            }
            _ => bail!("{USAGE}"),
        }
    }
    let decode = |label: &OsStr| -> Result<PathBuf> {
        if ui {
            path_from_hex(label.to_str().context("Git 檔名格式錯誤")?)
        } else {
            Ok(label.into())
        }
    };
    let file = decode(file)?;
    let original = original
        .map(|value| decode(value.as_os_str()))
        .transpose()?;
    let request = Request {
        scope: scope.to_str().context(USAGE)?,
        context_lines: context_lines.unwrap_or(DEFAULT_CONTEXT),
        ignore_space_change,
        file: &file,
        original: original.as_deref(),
        commit,
        start,
        anchor,
    };
    let repo = Repository::open(Path::new(directory), false, None, None)?;
    let patch = patch(&repo, &request, ui && origin.is_none())?;
    let report = preview(
        &request,
        &patch.bytes,
        patch.filters_disabled,
        VIEW_LINES,
        1024,
    )?;
    if let Some(index) = origin {
        let result = line_origin(repo, &request, &patch.bytes, &report, index)?;
        if ui {
            return write_origin(&result);
        }
        serde_json::to_writer(std::io::stdout().lock(), &result)?;
        println!();
        return Ok(());
    }
    let mut out = BufWriter::new(std::io::stdout().lock());
    if ui {
        write_view(&mut out, &report, patch.editor_version.as_deref())?;
    } else {
        serde_json::to_writer(&mut out, &report)?;
        writeln!(&mut out)?;
    }
    out.flush()?;
    Ok(())
}
