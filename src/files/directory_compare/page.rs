//! 依差異類別翻頁。只保留本頁的相對路徑，整體計數不受篩選影響。
use super::{Difference, Event, MAX_NAMES, Summary, compare};
use crate::{data::reports::scan::hex_path, tool_result::bounded_json_size};
use anyhow::{Context, Result, bail, ensure};
use serde::Serialize;
use std::{collections::BTreeMap, io, path::Path};

#[derive(Serialize)]
pub struct Row {
    path: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    path_hex: Option<String>,
    kind: Difference,
}

impl Row {
    pub fn new(path: &Path, kind: Difference) -> Self {
        Self {
            path: path.to_string_lossy().into_owned(),
            path_hex: path.to_str().is_none().then(|| hex_path(path)),
            kind,
        }
    }
}

#[derive(Serialize)]
struct Report {
    #[serde(flatten)]
    summary: Summary,
    counts: BTreeMap<&'static str, usize>,
    offset: usize,
    matched: usize,
    next_offset: Option<usize>,
    rows_truncated: bool,
    rows: Vec<Row>,
}

impl Difference {
    fn label(self) -> &'static str {
        match self {
            Self::LeftOnly => "left_only",
            Self::RightOnly => "right_only",
            Self::Content => "content",
            Self::Type => "type",
            Self::LinkTarget => "link_target",
            Self::Unchecked => "unchecked",
        }
    }
}

fn report(
    left: &Path,
    right: &Path,
    kind: &str,
    offset: usize,
    limit: usize,
) -> io::Result<Report> {
    use Difference::*;
    let mut counts: BTreeMap<_, _> = [LeftOnly, RightOnly, Content, Type, LinkTarget, Unchecked]
        .into_iter()
        .map(|k| (k.label(), 0))
        .collect();
    if !matches!(kind, "all" | "summary") && !counts.contains_key(kind)
        || offset > MAX_NAMES
        || !(1..=MAX_NAMES).contains(&limit)
        || (kind == "summary" && offset != 0)
    {
        return Err(io::ErrorKind::InvalidInput.into());
    }
    let mut rows = Vec::new();
    let mut matched = 0;
    // Mac 讀取上限為 2 MiB，Agent 的子程序通道為 512 KiB。為摘要保留空間。
    let mut budget: usize = if limit <= 16 { 480 * 1024 } else { 1900 * 1024 };
    let mut full = kind == "summary";
    let summary = compare(left, right, None, |event| {
        let Event::Difference(path, difference) = event else {
            return Ok(());
        };
        let label = difference.label();
        *counts.get_mut(label).unwrap() += 1;
        if kind != "all" && kind != "summary" && kind != label {
            return Ok(());
        }
        matched += 1;
        if full || matched <= offset || rows.len() >= limit {
            return Ok(());
        }
        let row = Row::new(path, difference);
        if let Some(size) = bounded_json_size(&row, budget.saturating_sub(1)) {
            budget -= size + 1;
            rows.push(row);
        } else {
            full = true;
        }
        Ok(())
    })?;
    let end = offset + rows.len();
    let next_offset = (kind != "summary" && end < matched).then_some(end);
    Ok(Report {
        summary,
        counts,
        offset,
        matched,
        next_offset,
        rows_truncated: matched > rows.len(),
        rows,
    })
}

pub fn page(
    left: &Path,
    right: &Path,
    kind: &str,
    offset: usize,
    limit: usize,
    out: impl io::Write,
) -> io::Result<()> {
    let result = report(left, right, kind, offset, limit)?;
    serde_json::to_writer(out, &result).map_err(io::Error::other)
}

pub fn cli(args: &[String]) -> Result<()> {
    let [left, right, options @ ..] = args else {
        bail!("請指定左右兩個資料夾")
    };
    let (mut offset, mut limit, mut kind) = (None, None, None);
    let mut flags = options.iter().map(String::as_str);
    while let Some(flag) = flags.next() {
        match flag {
            "--summary" if options.len() == 1 => kind = Some("summary"),
            "--kind" if kind.is_none() => {
                let filter = flags.next().context("缺少差異類別")?;
                ensure!(filter != "summary", "僅顯示統計請使用 --summary");
                kind = Some(filter);
            }
            "--offset" if offset.is_none() => {
                offset = Some(flags.next().context("缺少起點")?.parse()?)
            }
            "--limit" if limit.is_none() => {
                limit = Some(flags.next().context("缺少筆數")?.parse()?)
            }
            _ => bail!("請核對資料夾比較參數"),
        }
    }
    let mut out = io::BufWriter::new(io::stdout().lock());
    use io::Write;
    page(
        Path::new(left),
        Path::new(right),
        kind.unwrap_or("all"),
        offset.unwrap_or(0),
        limit.unwrap_or(100),
        &mut out,
    )?;
    writeln!(out)?;
    out.flush()?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{fs, os::unix::fs::symlink, os::unix::net::UnixListener};

    #[test]
    fn whole_counts_survive_filters_and_summary_keeps_paths_private() -> Result<()> {
        let root = tempfile::tempdir()?;
        let a = root.path().join("a");
        let b = root.path().join("b");
        for p in [&a, &b] {
            fs::create_dir_all(p.join("dir"))?;
        }
        for name in ["a", "b", "c"] {
            fs::write(a.join(name), b"x")?;
        }
        fs::write(b.join("secret-name"), b"secret")?;
        let mut bytes = vec![0; 131_073];
        fs::write(a.join("dir/file"), &bytes)?;
        bytes[131072] = 7;
        fs::write(b.join("dir/file"), &bytes)?;
        let first = report(&a, &b, "left_only", 0, 2)?;
        assert_eq!(
            (first.matched, first.next_offset, first.rows.len()),
            (3, Some(2), 2)
        );
        let second = report(&a, &b, "left_only", 2, 2)?;
        assert_eq!(second.next_offset, None);
        assert_eq!(second.rows[0].path, "c");
        assert_eq!(first.counts, second.counts);
        assert_eq!(first.counts["content"], 1);
        assert_eq!(first.counts["right_only"], 1);
        assert_eq!(first.summary.differences, 5);
        let summary = report(&a, &b, "summary", 0, 2)?;
        assert!(!serde_json::to_string(&summary)?.contains("secret"));
        assert_eq!(summary.counts, first.counts);
        assert_eq!(summary.next_offset, None);
        assert!(report(&a, &b, "x", 0, 2).is_err());
        assert!(report(&a, &b, "summary", 1, 1).is_err());
        assert!(report(&a, &b, "all", 0, 0).is_err());
        assert!(report(&a, &b, "all", MAX_NAMES + 1, 4).is_err());
        Ok(())
    }

    #[test]
    fn special_entries_never_claim_equality_or_follow_links() -> Result<()> {
        let root = tempfile::tempdir()?;
        let a = root.path().join("a");
        let b = root.path().join("b");
        for p in [&a, &b] {
            fs::create_dir(p)?;
            symlink("..", p.join("loop"))?;
        }
        let _a = UnixListener::bind(a.join("local"))?;
        let _b = UnixListener::bind(b.join("local"))?;
        let result = report(&a, &b, "unchecked", 0, 10)?;
        assert_eq!(result.summary.equal, None);
        assert_eq!(result.counts["unchecked"], 1);
        assert_eq!(result.summary.scanned, 2);
        let linked = root.path().join("linked");
        symlink(&a, &linked)?;
        assert!(report(&linked.join(""), &b, "all", 0, 10).is_err());
        Ok(())
    }
}
