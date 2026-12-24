//! 以提交為基準追查行號。增量格式只傳遞來源資訊，不載入原始碼行。
use super::{FileName, Repository, diff, history::valid_id, view_label};
use anyhow::{Context, Result, bail, ensure};
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
    collections::HashMap,
    ffi::{OsStr, OsString},
    os::unix::ffi::OsStrExt,
    path::{Path, PathBuf},
    sync::atomic::AtomicBool,
    time::Instant,
};

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Query {
    file: Option<PathBuf>,
    file_hex: Option<String>,
    first: u32,
    count: u32,
    anchor: Option<String>,
}

// Git 的增量格式以 C 字串表示含定位字元或特殊位元組的路徑。
fn filename(raw: &[u8]) -> Result<FileName> {
    ensure!(!raw.is_empty(), "Git 缺少來源檔名");
    if !raw.starts_with(b"\"") {
        return Ok(FileName::new(raw));
    }
    let mut bytes = raw[1..]
        .strip_suffix(b"\"")
        .context("Git 來源檔名不完整")?
        .iter()
        .copied();
    let mut decoded = Vec::new();
    while let Some(c) = bytes.next() {
        decoded.push(if c != b'\\' {
            c
        } else {
            match bytes.next().context("檔名跳脫字元不完整")? {
                b'a' => 7,
                b'b' => 8,
                b't' => 9,
                b'n' => 10,
                b'v' => 11,
                b'f' => 12,
                b'r' => 13,
                v @ (b'\\' | b'"') => v,
                v @ b'0'..=b'3' => {
                    let mut n = v - b'0';
                    for _ in 0..2 {
                        let digit = bytes
                            .next()
                            .filter(|b| matches!(b, b'0'..=b'7'))
                            .context("檔名八進位格式錯誤")?;
                        n = n * 8 + (digit - b'0');
                    }
                    n
                }
                _ => bail!("Git 來源檔名格式錯誤"),
            }
        });
    }
    Ok(FileName::new(&decoded))
}

fn ranges(data: &[u8], first: u32, count: u32, width: usize) -> Result<Vec<Value>> {
    let mut rows = data
        .strip_suffix(b"\n")
        .context("Git 行號紀錄不完整")?
        .split(|b| *b == b'\n');
    let mut commits = HashMap::new();
    let mut result = Vec::new();
    while let Some(header) = rows.next() {
        let mut fields = std::str::from_utf8(header)?.split_ascii_whitespace();
        let id = fields.next().context("缺少提交編號")?;
        let mut number = || {
            fields
                .next()
                .context("缺少行號")?
                .parse::<u32>()
                .context("行號無效")
        };
        let original = number()?;
        let line = number()?;
        let length = number()?;
        ensure!(
            valid_id(id)
                && id.len() == width
                && fields.next().is_none()
                && original > 0
                && length > 0
                && length <= count
                && result.len() < count as usize,
            "Git 行號區間無效"
        );
        let mut author = None;
        let mut subject = None;
        let path = loop {
            let row = rows.next().context("缺少來源檔名")?;
            if let Some(value) = row.strip_prefix(b"filename ") {
                break filename(value)?;
            }
            if let Some(value) = row.strip_prefix(b"author ") {
                author = Some(view_label(&String::from_utf8_lossy(value)));
            }
            if let Some(value) = row.strip_prefix(b"summary ") {
                subject = Some(view_label(&String::from_utf8_lossy(value)));
            }
        };
        if let Some(name) = author {
            commits.insert(id, (name, subject.unwrap_or_default()));
        }
        let (author, subject) = commits.get(id).context("缺少提交作者")?;
        result.push(json!({"first":line,"count":length,"original_first":original,"original_file":path,"id":id,"author":author,"subject":subject}));
    }
    result.sort_unstable_by_key(|r| r["first"].as_u64());
    let mut next = u64::from(first);
    for span in &result {
        ensure!(span["first"] == next, "Git 行號不連續");
        next += span["count"].as_u64().unwrap();
    }
    ensure!(
        next <= u64::from(first) + u64::from(count),
        "Git 行號超出範圍"
    );
    Ok(result)
}

pub(super) fn inspect(
    repo: Repository<'_>,
    file: &Path,
    first: u32,
    count: u32,
    anchor: Option<&str>,
) -> Result<Value> {
    ensure!(diff::valid_file(file), "請使用工作樹根目錄下的相對檔名");
    ensure!(
        first > 0 && (1..=32).contains(&count) && first <= i32::MAX as u32 - count,
        "起始行須從 1 開始，每次查詢 1 至 32 行"
    );
    ensure!(anchor.is_none_or(valid_id), "請指定完整提交編號");
    let rev = format!("{}^{{commit}}", anchor.unwrap_or("HEAD"));
    let (code, out) = repo.run(
        repo.command()?.args([
            "--no-replace-objects",
            "rev-parse",
            "--verify",
            "--quiet",
            &rev,
        ]),
        256,
    )?;
    let head = std::str::from_utf8(&out)?.trim_end();
    ensure!(
        code.success() && valid_id(head) && anchor.is_none_or(|id| head.eq_ignore_ascii_case(id)),
        "查無指定的 Git 提交"
    );
    let mut cmd = repo.command()?;
    cmd.current_dir(OsStr::from_bytes(&repo.root))
        .args([
            "--literal-pathspecs",
            "--no-pager",
            "--no-replace-objects",
            "-c",
            "core.quotePath=true",
            "blame",
            "--no-textconv",
            "--incremental",
            "-L",
            &format!("{first},+{count}"),
            head,
            "--",
        ])
        .arg(file);
    let (status, bytes) = repo.run(&mut cmd, 512 * 1024)?;
    ensure!(status.success(), "無法追查提交中的指定檔案與行號");
    let spans = ranges(&bytes, first, count, head.len())?;
    Ok(
        json!({"anchor":head,"repository":FileName::new(&repo.root),"file":FileName::new(file.as_os_str().as_bytes()),"ranges":spans}),
    )
}

pub(crate) fn blame_as_desktop(
    path: &Path,
    request: &str,
    until: Option<Instant>,
    stop: Option<&AtomicBool>,
) -> Result<Value> {
    let q: Query = serde_json::from_str(request)?;
    let file = match (q.file, q.file_hex) {
        (Some(p), None) => p,
        (None, Some(h)) => diff::path_from_hex(&h)?,
        _ => bail!("請指定一個檔名或十六進位檔名"),
    };
    inspect(
        Repository::open(path, true, until, stop)?,
        &file,
        q.first,
        q.count,
        q.anchor.as_deref(),
    )
}

pub fn blame_command(args: &[OsString]) -> Result<()> {
    let [dir, file, first, count, rest @ ..] = args else {
        bail!("用法 agenticos --git-blame 絕對目錄 相對檔名 起始行 行數 [提交編號]")
    };
    let anchor = match rest {
        [] => None,
        [id] => Some(id.to_str().context("提交編號無效")?),
        _ => bail!("參數過多"),
    };
    let report = inspect(
        Repository::open(Path::new(dir), false, None, None)?,
        Path::new(file),
        first.to_str().context("起始行無效")?.parse()?,
        count.to_str().context("行數無效")?.parse()?,
        anchor,
    )?;
    println!("{report}");
    Ok(())
}
