//! 逐項搜尋本機檔名、UTF-8 文字或標籤，供桌面、終端機與 Agent 共用。
use super::{
    PREVIEW, hex, label, show_name,
    tags::{self, Tag},
};
use rustix::fs::{AtFlags, CWD, Dir, FileType, Mode, OFlags, fstat, fstatfs, openat, statat};
use serde_json::json;
use std::{
    ffi::{CStr, OsStr},
    fs::{self, File},
    io::{self, ErrorKind, Read, Write},
    os::{fd::AsFd, unix::ffi::OsStrExt},
    path::Path,
    time::{Duration, Instant},
};

const DIRECTORY: OFlags = OFlags::RDONLY
    .union(OFlags::DIRECTORY)
    .union(OFlags::NOFOLLOW)
    .union(OFlags::CLOEXEC);
const GUI_LIMIT: usize = 512;
const AGENT_LIMIT: usize = 64;
const MAX_TEXT_BYTES: usize = 2 * 1024 * 1024;

#[derive(Clone, Copy)]
struct SearchBudget {
    limit: usize,
    duration: Option<Duration>,
}

const HOME_BUDGET: SearchBudget = SearchBudget {
    limit: 16,
    duration: Some(Duration::from_secs(8)),
};

#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) enum Output {
    Desktop,
    Terminal,
    Agent,
}

impl Output {
    fn budget(self) -> SearchBudget {
        if self == Self::Agent {
            SearchBudget {
                limit: AGENT_LIMIT,
                duration: Some(Duration::from_secs(12)),
            }
        } else {
            SearchBudget {
                limit: GUI_LIMIT,
                duration: None,
            }
        }
    }
}

#[derive(Default)]
struct Summary {
    skipped: usize,
    limited: bool,
    timed_out: bool,
}

struct Folder {
    entries: Dir,
    identity: (u64, u64),
}

#[derive(Clone, Copy)]
enum Filter<'a> {
    Name(&'a OsStr),
    Content(&'a OsStr),
    Tag(Tag),
}

fn matches(name: &OsStr, query: &str) -> bool {
    let name = name.to_string_lossy();
    if name.is_ascii() && query.is_ascii() {
        name.as_bytes()
            .windows(query.len())
            .any(|part| part.eq_ignore_ascii_case(query.as_bytes()))
    } else {
        name.to_lowercase().contains(query)
    }
}

fn skip_kernel_fs(fd: &impl std::os::fd::AsFd) -> bool {
    // 從一般目錄跨入核心的虛擬資訊樹時，跳過其遞迴遍歷。
    fstatfs(fd).is_ok_and(|s| {
        matches!(
            s.f_type as libc::c_long,
            libc::PROC_SUPER_MAGIC
                | libc::SYSFS_MAGIC
                | libc::DEVPTS_SUPER_MAGIC
                | libc::CGROUP_SUPER_MAGIC
                | libc::CGROUP2_SUPER_MAGIC
        )
    })
}

pub(super) fn record(
    out: &mut impl Write,
    path: &Path,
    name: &OsStr,
    kind: char,
    line: Option<usize>,
) -> io::Result<()> {
    let parent = path.parent().unwrap_or(Path::new("/"));
    let folder = label(parent.as_os_str());
    let mut end = folder.len().min(511);
    while !folder.is_char_boundary(end) {
        end -= 1;
    }
    let encoded = hex(path.as_os_str());
    if let Some(line) = line {
        writeln!(
            out,
            "C\t{encoded}\t{line}\t{}\t{}",
            label(name),
            &folder[..end]
        )?;
    } else {
        writeln!(
            out,
            "R\t{kind}\t{encoded}\t{}\t{}",
            label(name),
            &folder[..end]
        )?;
    }
    out.flush()
}

fn read_candidate(
    bytes: &mut Vec<u8>,
    parent: impl AsFd,
    name: impl rustix::path::Arg,
) -> io::Result<bool> {
    // 即使檔案在走訪和開啟之間被替換，描述元也只能供一般檔案讀取。
    let fd = openat(
        parent,
        name,
        OFlags::RDONLY | OFlags::NOFOLLOW | OFlags::NONBLOCK | OFlags::CLOEXEC,
        Mode::empty(),
    )?;
    let metadata = fstat(&fd)?;
    if FileType::from_raw_mode(metadata.st_mode) != FileType::RegularFile {
        return Ok(false);
    }
    if metadata.st_size > MAX_TEXT_BYTES as i64 || skip_kernel_fs(&fd) {
        return Err(ErrorKind::FileTooLarge.into());
    }
    bytes.clear();
    File::from(fd)
        .take(MAX_TEXT_BYTES as u64 + 1)
        .read_to_end(bytes)?;
    if bytes.len() > MAX_TEXT_BYTES {
        return Err(ErrorKind::FileTooLarge.into());
    }
    Ok(!bytes.contains(&0))
}

fn first_line(
    bytes: &mut Vec<u8>,
    parent: impl AsFd,
    name: &CStr,
    query: &str,
) -> io::Result<Option<usize>> {
    if !read_candidate(bytes, parent, name)? {
        return Ok(None);
    }
    let folded;
    let normalized = if bytes.is_ascii() {
        if !query.is_ascii() {
            return Ok(None);
        }
        bytes.make_ascii_lowercase();
        std::str::from_utf8(bytes).map_err(io::Error::other)?
    } else {
        let Ok(text) = std::str::from_utf8(bytes) else {
            return Ok(None);
        };
        folded = text.to_lowercase();
        &folded
    };
    Ok(normalized
        .find(query)
        .map(|offset| line_number(normalized, offset)))
}

fn line_number(text: &str, offset: usize) -> usize {
    1 + text.as_bytes()[..offset]
        .iter()
        .filter(|&&byte| byte == b'\n')
        .count()
}

fn normalized_query(query: &OsStr, content: bool) -> io::Result<String> {
    query
        .to_str()
        .map(str::trim)
        .filter(|text| !text.is_empty() && (!content || !text.contains(['\0', '\n', '\r'])))
        .ok_or(ErrorKind::InvalidInput)
        .map(str::to_lowercase)
        .map_err(Into::into)
}

pub(super) fn matching_line(text: &str, query: &OsStr) -> io::Result<Option<usize>> {
    let query = normalized_query(query, true)?;
    let folded = text.to_lowercase();
    Ok(folded
        .find(&query)
        .map(|offset| line_number(&folded, offset)))
}

pub(super) fn preview(path: &Path, query: &OsStr, out: &mut impl Write) -> io::Result<()> {
    let query = normalized_query(query, true)?;
    let mut bytes = Vec::new();
    match read_candidate(&mut bytes, CWD, path) {
        Ok(true) => {}
        Ok(false) => return Err(ErrorKind::Unsupported.into()),
        Err(err) if err.raw_os_error() == Some(libc::ELOOP) => {
            return Err(ErrorKind::Unsupported.into());
        }
        Err(err) => return Err(err),
    }
    let text = std::str::from_utf8(&bytes).map_err(|_| ErrorKind::InvalidData)?;
    let folded = text.to_lowercase();
    let Some(offset) = folded.find(&query) else {
        return writeln!(out, "E\tmatch_gone");
    };
    let line = line_number(&folded, offset);
    let folded_column = folded[..offset]
        .rsplit_once('\n')
        .map_or(offset, |(_, tail)| tail.len());
    let remaining = text
        .splitn(line, '\n')
        .nth(line - 1)
        .expect("大小寫轉換保留換行");
    // Unicode 小寫轉換可能增加字元的位元組數，從原文換算偏移。
    let mut column = 0;
    let mut start = 0;
    if folded_column > 96 {
        for (index, ch) in remaining.char_indices() {
            if column >= folded_column.saturating_sub(48) {
                start = index;
                break;
            }
            column += ch.to_lowercase().map(char::len_utf8).sum::<usize>();
        }
    }
    let rest = &remaining[start..];
    let mut end = rest.len().min(PREVIEW);
    while !rest.is_char_boundary(end) {
        end -= 1;
    }
    let excerpt = &rest[..end];
    if excerpt
        .chars()
        .any(|ch| ch.is_control() && !matches!(ch, '\n' | '\r' | '\t'))
    {
        return Err(ErrorKind::InvalidData.into());
    }
    writeln!(
        out,
        "J\t{line}\t{}",
        u8::from(start != 0 || end < rest.len())
    )?;
    out.write_all(excerpt.as_bytes())
}

fn scan(
    root: &Path,
    filter: Filter<'_>,
    hide_dotfiles: bool,
    output: Output,
    budget: SearchBudget,
    mut emit: impl FnMut(&Path, &OsStr, char, Option<usize>) -> io::Result<()>,
) -> io::Result<Summary> {
    let query = match filter {
        Filter::Name(query) => normalized_query(query, false)?,
        Filter::Content(query) => normalized_query(query, true)?,
        Filter::Tag(_) => String::new(),
    };
    let mut path = fs::canonicalize(root)?;
    if output == Output::Agent
        && (!root.is_absolute()
            || path.components().any(
                |part| matches!(part,std::path::Component::Normal(name) if !show_name(name,true)),
            ))
    {
        return Err(ErrorKind::InvalidInput.into());
    }
    let root = openat(CWD, &path, DIRECTORY, Mode::empty())?;
    if (!matches!(filter, Filter::Name(_)) || output == Output::Agent) && skip_kernel_fs(&root) {
        return Err(ErrorKind::InvalidInput.into());
    }
    let stat = fstat(&root)?;
    let mut stack = vec![Folder {
        entries: Dir::new(root)?,
        identity: (stat.st_dev, stat.st_ino),
    }];
    let mut count = 0;
    let mut summary = Summary::default();
    let mut text = Vec::new();
    let cutoff = budget.duration.map(|duration| Instant::now() + duration);

    while let Some(folder) = stack.last_mut() {
        if cutoff.is_some_and(|end| Instant::now() >= end) {
            summary.timed_out = true;
            break;
        }
        let Some(item) = folder.entries.next() else {
            stack.pop();
            path.pop();
            continue;
        };
        let item = match item {
            Ok(item) => item,
            Err(_) => {
                summary.skipped += 1;
                continue;
            }
        };
        let name = item.file_name();
        let name_os = OsStr::from_bytes(name.to_bytes());
        if matches!(name.to_bytes(), b"." | b"..") || !show_name(name_os, hide_dotfiles) {
            continue;
        }
        let parent = folder.entries.fd()?;
        let kind = if item.file_type() == FileType::Unknown {
            match statat(parent, name, AtFlags::SYMLINK_NOFOLLOW) {
                Ok(stat) => FileType::from_raw_mode(stat.st_mode),
                Err(_) => {
                    summary.skipped += 1;
                    continue;
                }
            }
        } else {
            item.file_type()
        };
        let kind = match kind {
            FileType::Directory => 'd',
            FileType::RegularFile => 'f',
            FileType::Symlink => 'l',
            _ => continue,
        };
        path.push(name_os);
        let matched = match filter {
            Filter::Content(_) if kind == 'f' => {
                match first_line(&mut text, parent, name, &query) {
                    Ok(line) => line.map(Some),
                    Err(_) => {
                        summary.skipped += 1;
                        None
                    }
                }
            }
            Filter::Name(_) if matches(name_os, &query) => Some(None),
            Filter::Tag(tag) if kind != 'l' => match tags::contains(parent, name_os, tag) {
                Ok(true) => Some(None),
                Ok(false) => None,
                Err(_) => {
                    summary.skipped += 1;
                    None
                }
            },
            _ => None,
        };
        if let Some(line) = matched {
            if path.as_os_str().len() >= 4096
                || (output == Output::Agent && path.to_str().is_none())
            {
                summary.skipped += 1;
            } else {
                if count == budget.limit {
                    summary.limited = true;
                    break;
                }
                emit(&path, name_os, kind, line)?;
                count += 1;
            }
        }
        if kind == 'd' {
            let dev = folder.identity.0;
            let open =
                openat(parent, name, DIRECTORY, Mode::empty()).and_then(|fd| Ok((fstat(&fd)?, fd)));
            match open {
                Ok((stat, fd)) if stat.st_dev != dev && skip_kernel_fs(&fd) => (),
                Ok((stat, fd)) => {
                    let identity = (stat.st_dev, stat.st_ino);
                    if !stack.iter().any(|entry| entry.identity == identity) {
                        stack.push(Folder {
                            entries: Dir::new(fd)?,
                            identity,
                        });
                        continue;
                    }
                }
                Err(_) => summary.skipped += 1,
            }
        }
        path.pop();
    }
    Ok(summary)
}

pub(super) fn run(
    root: &Path,
    query: &OsStr,
    hide_dotfiles: bool,
    out: &mut impl Write,
) -> io::Result<()> {
    let result = scan(
        root,
        Filter::Name(query),
        hide_dotfiles,
        Output::Desktop,
        Output::Desktop.budget(),
        |path, name, kind, line| record(out, path, name, kind, line),
    )?;
    writeln!(out, "S\t{}\t{}", result.skipped, u8::from(result.limited))
}

pub(super) fn names_terminal(
    root: &Path,
    query: &OsStr,
    hide_dotfiles: bool,
    out: &mut impl Write,
) -> io::Result<()> {
    let result = scan(
        root,
        Filter::Name(query),
        hide_dotfiles,
        Output::Terminal,
        Output::Terminal.budget(),
        |path, _, _, _| writeln!(out, "{}", label(path.as_os_str())),
    )?;
    report_terminal_summary(&result);
    Ok(())
}

pub(super) fn names_json(root: &Path, query: &OsStr, out: &mut impl Write) -> io::Result<()> {
    names_json_with_budget(root, query, Output::Agent.budget(), out)
}

fn names_json_with_budget(
    root: &Path,
    query: &OsStr,
    budget: SearchBudget,
    out: &mut impl Write,
) -> io::Result<()> {
    let mut matches = Vec::new();
    let result = scan(
        root,
        Filter::Name(query),
        true,
        Output::Agent,
        budget,
        |path, _, kind, _| {
            let kind = match kind {
                'd' => "directory",
                'l' => "symlink",
                _ => "file",
            };
            matches.push(json!({"path":path,"kind":kind}));
            Ok(())
        },
    )?;
    write_matches_json(out, matches, &result)
}

pub(super) fn home(query: &OsStr, output: Output, out: &mut impl Write) -> io::Result<()> {
    let home = std::env::var_os("HOME")
        .map(std::path::PathBuf::from)
        .filter(|path| path.is_absolute())
        .ok_or(ErrorKind::InvalidInput)?;
    home_at(&home, query, output, out)
}

fn home_at(home: &Path, query: &OsStr, output: Output, out: &mut impl Write) -> io::Result<()> {
    if output == Output::Agent {
        return names_json_with_budget(home, query, HOME_BUDGET, out);
    }
    let result = scan(
        home,
        Filter::Name(query),
        true,
        output,
        HOME_BUDGET,
        |path, name, kind, line| match output {
            Output::Desktop => record(out, path, name, kind, line),
            _ => writeln!(out, "{}", label(path.as_os_str())),
        },
    )?;
    if output == Output::Desktop {
        writeln!(
            out,
            "S\t{}\t{}\t{}",
            result.skipped,
            u8::from(result.limited),
            u8::from(result.timed_out)
        )
    } else {
        if result.limited || result.timed_out {
            eprintln!("只顯示部分結果。可縮小搜尋範圍後再試。");
        }
        if result.skipped > 0 {
            eprintln!("略過或無法讀取 {} 項。", result.skipped);
        }
        Ok(())
    }
}

pub(super) fn content(
    root: &Path,
    query: &OsStr,
    hide_dotfiles: bool,
    output: Output,
    out: &mut impl Write,
) -> io::Result<()> {
    let mut matches = Vec::new();
    let result = scan(
        root,
        Filter::Content(query),
        hide_dotfiles,
        output,
        output.budget(),
        |path, name, kind, line| {
            let Some(number) = line else {
                return Err(ErrorKind::InvalidData.into());
            };
            match output {
                Output::Desktop => record(out, path, name, kind, line),
                Output::Terminal => writeln!(out, "{}:{number}", label(path.as_os_str())),
                Output::Agent => {
                    matches.push(json!({"path":path,"line":number}));
                    Ok(())
                }
            }
        },
    )?;
    match output {
        Output::Desktop => writeln!(out, "S\t{}\t{}", result.skipped, u8::from(result.limited)),
        Output::Terminal => {
            report_terminal_summary(&result);
            Ok(())
        }
        Output::Agent => write_matches_json(out, matches, &result),
    }
}

pub(super) fn tagged(
    root: &Path,
    tag: Tag,
    hide_dotfiles: bool,
    output: Output,
    out: &mut impl Write,
) -> io::Result<()> {
    let mut matches = Vec::new();
    let budget = SearchBudget {
        duration: Some(Duration::from_secs(12)),
        ..output.budget()
    };
    let result = scan(
        root,
        Filter::Tag(tag),
        hide_dotfiles,
        output,
        budget,
        |path, name, kind, line| match output {
            Output::Desktop => record(out, path, name, kind, line),
            Output::Terminal => writeln!(out, "{}", label(path.as_os_str())),
            Output::Agent => {
                let kind = if kind == 'd' { "directory" } else { "file" };
                matches.push(json!({"path":path,"kind":kind}));
                Ok(())
            }
        },
    )?;
    match output {
        Output::Desktop => writeln!(
            out,
            "S\t{}\t{}\t{}",
            result.skipped,
            u8::from(result.limited),
            u8::from(result.timed_out)
        ),
        Output::Terminal => {
            report_terminal_summary(&result);
            if result.timed_out {
                eprintln!("只顯示部分結果。標籤搜尋已達 12 秒上限。");
            }
            Ok(())
        }
        Output::Agent => write_matches_json(out, matches, &result),
    }
}

fn write_matches_json(
    out: &mut impl Write,
    matches: Vec<serde_json::Value>,
    result: &Summary,
) -> io::Result<()> {
    serde_json::to_writer(
        out,
        &json!({
            "matches":matches,"skipped":result.skipped,
            "limited":result.limited,"timed_out":result.timed_out,
        }),
    )
    .map_err(io::Error::other)
}

fn report_terminal_summary(result: &Summary) {
    if result.limited || result.skipped > 0 {
        eprintln!(
            "略過或無法讀取 {} 項。{}",
            result.skipped,
            if result.limited {
                "結果已達 512 項上限。"
            } else {
                ""
            }
        );
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn home_search_shares_a_visible_filename_budget_with_the_agent() -> io::Result<()> {
        let home = tempfile::Builder::new().prefix("aos-search-").tempdir()?;
        fs::create_dir(home.path().join("Work"))?;
        fs::create_dir(home.path().join(".private"))?;
        fs::write(home.path().join(".private/hidden-report.txt"), "")?;
        fs::write(home.path().join("memo.txt"), "report")?;
        let neighbor = tempfile::tempdir()?;
        fs::write(neighbor.path().join("outside-report.txt"), "")?;
        std::os::unix::fs::symlink(neighbor.path(), home.path().join("linked"))?;
        for index in 0..18 {
            fs::write(home.path().join(format!("Work/Report {index}.md")), "")?;
        }
        let query = OsStr::new("rEpOrT");
        let mut desktop = Vec::new();
        home_at(home.path(), query, Output::Desktop, &mut desktop)?;
        let desktop = String::from_utf8(desktop).unwrap();
        assert!(desktop.ends_with("S\t0\t1\t0\n"));
        assert_eq!(
            desktop.lines().filter(|row| row.starts_with("R\t")).count(),
            16
        );
        assert!(
            desktop
                .lines()
                .filter(|row| row.starts_with("R\t"))
                .all(|row| row.contains("Report "))
        );
        let mut agent = Vec::new();
        home_at(home.path(), query, Output::Agent, &mut agent)?;
        let agent: serde_json::Value = serde_json::from_slice(&agent)?;
        let matches = agent["matches"].as_array().unwrap();
        assert_eq!(matches.len(), 16);
        assert!(
            matches
                .iter()
                .all(|row| row["path"].as_str().unwrap().contains("/Work/Report "))
        );
        assert_eq!(agent["limited"], true);
        assert_eq!(agent["timed_out"], false);
        Ok(())
    }

    #[test]
    fn content_preview_starts_near_a_late_unicode_match() -> io::Result<()> {
        let home = tempfile::tempdir()?;
        let path = home.path().join("文件.txt");
        fs::write(&path, format!("開頭\r\n{}CAFÉ 結尾\r\n", "İ".repeat(5000)))?;
        let mut out = Vec::new();
        preview(&path, OsStr::new("café"), &mut out)?;
        let response = std::str::from_utf8(&out).unwrap();
        let (header, excerpt) = response.split_once('\n').unwrap();
        assert_eq!(header, "J\t2\t1");
        assert!(excerpt.find("CAFÉ 結尾").unwrap() < 96);
        assert!(!excerpt.contains("開頭"));

        out.clear();
        fs::write(&path, "此處已更改\n")?;
        preview(&path, OsStr::new("café"), &mut out)?;
        assert_eq!(out, b"E\tmatch_gone\n");

        let link = home.path().join("捷徑.txt");
        std::os::unix::fs::symlink(path, &link)?;
        assert_eq!(
            preview(&link, OsStr::new("café"), &mut out)
                .unwrap_err()
                .kind(),
            ErrorKind::Unsupported
        );
        Ok(())
    }

    #[test]
    fn content_search_reports_first_utf8_hit_without_binary_or_symlink_content() -> io::Result<()> {
        let home = tempfile::Builder::new()
            .prefix("content-search-")
            .tempdir()?;
        let external = tempfile::tempdir()?;
        fs::create_dir(home.path().join("子資料夾"))?;
        fs::write(
            home.path().join("子資料夾/筆記.txt"),
            "第一行\r\nCAFÉ 有內容\r\ncafé 再次出現",
        )?;
        fs::write(home.path().join("café-未命中.txt"), "不同文字")?;
        fs::write(home.path().join("binary"), b"caf\xc3\xa9\0")?;
        fs::write(home.path().join("invalid"), b"caf\xc3\xa9\n\xff")?;
        fs::write(home.path().join(".hidden"), "CAFÉ")?;
        File::create(home.path().join("large"))?.set_len((MAX_TEXT_BYTES + 1) as u64)?;
        fs::write(external.path().join("external.txt"), "CAFÉ")?;
        std::os::unix::fs::symlink(external.path(), home.path().join("外部資料夾"))?;
        std::os::unix::fs::symlink(
            external.path().join("external.txt"),
            home.path().join("外部檔案"),
        )?;

        let mut out = Vec::new();
        content(
            home.path(),
            OsStr::new("café"),
            true,
            Output::Agent,
            &mut out,
        )?;
        let reply: serde_json::Value = serde_json::from_slice(&out)?;
        assert_eq!(reply["matches"].as_array().unwrap().len(), 1);
        assert_eq!(reply["matches"][0]["line"], 2);
        assert_eq!(
            reply["matches"][0]["path"],
            json!(fs::canonicalize(home.path().join("子資料夾/筆記.txt"))?)
        );
        assert_eq!(reply["skipped"], 1);
        let json = std::str::from_utf8(&out).unwrap();
        assert!(!json.contains("有內容"));

        out.clear();
        content(
            home.path(),
            OsStr::new("café"),
            true,
            Output::Desktop,
            &mut out,
        )?;
        let record = std::str::from_utf8(&out).unwrap();
        assert!(record.starts_with("C\t") && record.contains("\t2\t筆記.txt\t"));
        assert_eq!(record.lines().last(), Some("S\t1\t0"));
        Ok(())
    }

    #[test]
    fn search_walks_subfolders_with_case_matching_and_leaves_symlinks_as_results() -> io::Result<()>
    {
        let home = tempfile::tempdir()?;
        let external = tempfile::tempdir()?;
        fs::create_dir(home.path().join("目錄"))?;
        fs::write(home.path().join("目錄/甲-report.txt"), "one")?;
        fs::write(home.path().join("REPORT.txt"), "two")?;
        fs::write(external.path().join("REPORT-secret.txt"), "three")?;
        std::os::unix::fs::symlink(external.path(), home.path().join("Report-link"))?;
        let mut out = Vec::new();
        run(home.path(), OsStr::new("rEpOrT"), false, &mut out)?;
        let text = String::from_utf8(out).unwrap();
        assert_eq!(
            text.lines().filter(|line| line.starts_with("R\t")).count(),
            3
        );
        assert!(
            text.contains("甲-report.txt")
                && text.contains("目錄")
                && text.contains("REPORT.txt")
                && text.contains("Report-link")
        );
        assert!(!text.contains("secret"));
        Ok(())
    }

    #[test]
    fn gui_stream_reports_limit_after_delivering_its_rows() -> io::Result<()> {
        let home = tempfile::tempdir()?;
        for index in 0..=GUI_LIMIT {
            fs::write(home.path().join(format!("report-{index}")), "")?;
        }
        let mut out = Vec::new();
        run(home.path(), OsStr::new("report-"), false, &mut out)?;
        let text = String::from_utf8(out).unwrap();
        assert_eq!(
            text.lines().filter(|line| line.starts_with("R\t")).count(),
            GUI_LIMIT
        );
        assert_eq!(text.lines().last(), Some("S\t0\t1"));
        Ok(())
    }
}
