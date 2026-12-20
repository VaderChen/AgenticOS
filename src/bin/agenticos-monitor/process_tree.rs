use super::{activity, clean};
use anyhow::{Context, Result, ensure};
use rustix::fs::{Mode, OFlags, openat};
use serde::Serialize;
use std::{collections::HashSet, fs::File, io, path::Path};

const PAGE_SIZE: usize = 32;

#[derive(Clone, Copy, PartialEq, Eq)]
struct Link {
    pid: u32,
    ppid: u32,
    start: u64,
}

fn stat<T>(
    directory: &File,
    pid: u32,
    buf: &mut [u8; 1024],
    select: impl FnOnce(Link, &str) -> T,
) -> io::Result<T> {
    let fd = openat(
        directory,
        format!("{pid}/stat"),
        OFlags::RDONLY | OFlags::CLOEXEC,
        Mode::empty(),
    )?;
    let data = activity::read_stat_file(File::from(fd), buf)?;
    let malformed = || {
        io::Error::new(
            io::ErrorKind::InvalidData,
            "無法解析程序的父 PID 或啟動時間",
        )
    };
    let (name, fields) = activity::split_stat(&data).ok_or_else(malformed)?;
    let mut fields = fields.split_ascii_whitespace();
    let ppid = fields
        .nth(1)
        .and_then(|s| s.parse().ok())
        .ok_or_else(malformed)?;
    let start = fields
        .nth(17)
        .and_then(|s| s.parse().ok())
        .ok_or_else(malformed)?;
    Ok(select(Link { pid, ppid, start }, name))
}

#[derive(Serialize)]
struct Row {
    pid: u32,
    ppid: u32,
    depth: u32,
    name: Option<String>,
    #[serde(skip_serializing_if = "std::ops::Not::not")]
    name_truncated: bool,
}

#[derive(Default, Serialize)]
struct Skipped {
    vanished: usize,
    unreadable: usize,
    changed: usize,
}
impl Skipped {
    fn record(&mut self, e: &io::Error) {
        if e.kind() == io::ErrorKind::NotFound || e.raw_os_error() == Some(libc::ESRCH) {
            self.vanished += 1;
        } else {
            self.unreadable += 1;
        }
    }
}

#[path = "process_tree_memory.rs"]
pub(super) mod memory;

fn short_name(name: &str) -> (String, bool) {
    let mut end = name.len().min(96);
    while !name.is_char_boundary(end) {
        end -= 1;
    }
    (clean(&name[..end]).into_owned(), end < name.len())
}

fn child_index(
    directory: &File,
    root: Link,
    buf: &mut [u8; 1024],
    skipped: &mut Skipped,
) -> Result<Vec<Link>> {
    let mut links = Vec::new();
    let mut pids = Vec::new();
    activity::collect_pids(directory, &mut pids)?;
    for child in pids {
        if child == root.pid {
            continue;
        }
        match stat(directory, child, buf, |link, _| link) {
            Ok(link) => links.push(link),
            Err(e) => skipped.record(&e),
        }
    }
    links.sort_unstable_by_key(|link| (link.ppid, link.pid));
    Ok(links)
}

fn push_children(
    links: &[Link],
    link: Link,
    depth: u32,
    pending: &mut Vec<(Link, u32)>,
    skipped: &mut Skipped,
) {
    let first = links.partition_point(|node| node.ppid < link.pid);
    let last = links.partition_point(|node| node.ppid <= link.pid);
    for &child in links[first..last].iter().rev() {
        if child.start >= link.start {
            pending.push((child, depth + 1));
        } else {
            skipped.changed += 1;
        }
    }
}

#[derive(Serialize)]
struct Page<'a> {
    pid: u32,
    direction: &'a str,
    entries: Vec<Row>,
    next_cursor: Option<String>,
    unresolved_parent: Option<u32>,
    skipped: Skipped,
}

fn page<'a>(procfs: &Path, pid: u32, direction: &'a str, cursor: &str) -> Result<Page<'a>> {
    ensure!(
        matches!(direction, "ancestors" | "descendants"),
        "方向應為 ancestors 或 descendants"
    );
    let directory = File::open(procfs)?;
    let mut buf = [0; 1024];
    let root = stat(&directory, pid, &mut buf, |link, _| link)
        .with_context(|| format!("無法讀取 PID {pid}，請確認程序仍在執行並具備權限"))?;
    let prefix = format!("tree:{direction}:{pid}:{}:", root.start);
    let offset = if cursor == "0" || cursor.is_empty() {
        0
    } else {
        cursor
            .strip_prefix(&prefix)
            .and_then(|s| s.parse::<u32>().ok())
            .filter(|n| *n > 0 && *n <= i32::MAX as u32)
            .context("程序樹分頁無效或 PID 已重用，請從第一頁查詢")? as usize
    };
    let mut page = Page {
        pid,
        direction,
        entries: Vec::new(),
        next_cursor: None,
        unresolved_parent: None,
        skipped: Skipped::default(),
    };
    // 只暫存可見程序的父子關係。每頁至多再讀 32 筆名稱。
    let links = if direction == "descendants" {
        child_index(&directory, root, &mut buf, &mut page.skipped)?
    } else {
        Vec::new()
    };
    let mut pending = vec![(root, 0)];
    let mut visited = HashSet::new();
    while let Some((link, depth)) = pending.pop() {
        if !visited.insert(link.pid) {
            page.skipped.changed += 1;
            continue;
        }
        if visited.len() > offset {
            if page.entries.len() == PAGE_SIZE {
                page.next_cursor = Some(format!("{prefix}{}", offset + PAGE_SIZE));
                break;
            }
            let mut row = Row {
                pid: link.pid,
                ppid: link.ppid,
                depth,
                name: None,
                name_truncated: false,
            };
            match stat(&directory, link.pid, &mut buf, |now, name| {
                if now != link {
                    return None;
                }
                Some(short_name(name))
            }) {
                Ok(Some((name, truncated))) => {
                    row.name = Some(name);
                    row.name_truncated = truncated;
                }
                Ok(None) => page.skipped.changed += 1,
                Err(e) => page.skipped.record(&e),
            }
            page.entries.push(row);
        }
        if direction == "ancestors" {
            if link.ppid == 0 {
                break;
            }
            match stat(&directory, link.ppid, &mut buf, |parent, _| parent) {
                Ok(parent) if parent.start <= link.start && !visited.contains(&parent.pid) => {
                    pending.push((parent, depth + 1))
                }
                other => {
                    if let Err(e) = other {
                        page.skipped.record(&e);
                    } else {
                        page.skipped.changed += 1;
                    }
                    page.unresolved_parent = Some(link.ppid);
                    break;
                }
            }
        } else {
            push_children(&links, link, depth, &mut pending, &mut page.skipped);
        }
    }
    // 多次讀取間 PID 可能被重用。先複核根身分，再交付這個根的整頁結果。
    let end = stat(&directory, pid, &mut buf, |node, _| node)
        .context("查詢過程中根程序已離開或無法讀取")?;
    ensure!(end.start == root.start, "查詢期間 PID 已重用，請重新查詢");
    ensure!(
        direction != "ancestors" || end.ppid == root.ppid,
        "查詢期間根程序的父 PID 已變更，請重新查詢"
    );
    Ok(page)
}

pub(super) fn print(args: &[String]) -> Result<()> {
    let json = args.last().is_some_and(|s| s == "--json");
    let args = &args[..args.len() - usize::from(json)];
    ensure!(
        (2..=3).contains(&args.len()),
        "用法：agenticos-monitor process-tree PID ancestors|descendants [CURSOR] [--json]"
    );
    let pid = activity::positive_pid(&args[0])?;
    let page = page(
        Path::new("/proc"),
        pid,
        &args[1],
        args.get(2).map_or("0", String::as_str),
    )?;
    if json {
        println!("{}", serde_json::to_string(&page)?);
        return Ok(());
    }
    println!("深度\tPID\tPPID\t名稱");
    for row in page.entries {
        println!(
            "{}\t{}\t{}\t{}{}",
            row.depth,
            row.pid,
            row.ppid,
            row.name.as_deref().unwrap_or("（無法讀取）"),
            if row.name_truncated { "…" } else { "" }
        );
    }
    if let Some(parent) = page.unresolved_parent {
        println!("未能繼續追查父 PID {parent}");
    }
    if page.skipped.vanished + page.skipped.unreadable + page.skipped.changed > 0 {
        println!(
            "取樣期間已退出 {}、無法讀取 {}、關係變更 {}",
            page.skipped.vanished, page.skipped.unreadable, page.skipped.changed
        );
    }
    if let Some(cursor) = page.next_cursor {
        println!(
            "下一頁  agenticos-monitor process-tree {pid} {} {cursor}",
            page.direction
        );
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    fn task(root: &Path, pid: u32, ppid: u32, start: u64, name: &str) -> Result<()> {
        let path = root.join(pid.to_string());
        fs::create_dir_all(&path)?;
        // state、PPID，欄 5 至 21 共 17 個數值，接著是啟動時間。
        fs::write(
            path.join("stat"),
            format!("{pid} ({name}) S {ppid} {}{start} 0 0\n", "0 ".repeat(17)),
        )?;
        Ok(())
    }

    #[test]
    fn paginates_wide_tree_and_preserves_kernel_tasks() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let root = dir.path();
        task(root, 2, 0, 1, "kthreadd")?;
        for pid in 30..670 {
            task(root, pid, 2, u64::from(pid), "kworker/u:1")?;
        }
        task(root, 900, 30, 900, "nested)\nworker")?;
        task(root, 901, 30, 901, &"測".repeat(60))?;
        fs::create_dir(root.join("910"))?;
        fs::create_dir(root.join("911"))?;
        fs::write(root.join("911/stat"), "invalid")?;
        let mut cursor = "0".to_string();
        let mut seen = HashSet::new();
        let mut first_next = None;
        loop {
            let result = page(root, 2, "descendants", &cursor)?;
            assert!(result.entries.len() <= 32 && serde_json::to_vec(&result)?.len() < 32768);
            assert_eq!(result.skipped.vanished, 1);
            assert_eq!(result.skipped.unreadable, 1);
            for row in result.entries {
                assert!(seen.insert(row.pid));
                match row.pid {
                    2 => assert_eq!(
                        (row.ppid, row.depth, row.name.as_deref()),
                        (0, 0, Some("kthreadd"))
                    ),
                    900 => assert_eq!(
                        (row.ppid, row.depth, row.name.as_deref()),
                        (30, 2, Some("nested) worker"))
                    ),
                    901 => assert!(row.name_truncated && row.name.unwrap().len() == 96),
                    _ => assert_eq!((row.ppid, row.depth), (2, 1)),
                }
            }
            let Some(next) = result.next_cursor else {
                break;
            };
            first_next.get_or_insert(next.clone());
            assert_ne!(next, cursor);
            cursor = next;
        }
        assert_eq!(seen.len(), 643);
        let cursor = first_next.unwrap();
        assert!(page(root, 2, "ancestors", &cursor).is_err());
        assert!(page(root, 30, "descendants", &cursor).is_err());
        task(root, 2, 0, 1000, "reused")?;
        assert!(page(root, 2, "descendants", &cursor).is_err());
        Ok(())
    }

    #[test]
    fn traces_deep_ancestors_and_stops_on_missing_or_changed_parent() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let root = dir.path();
        for pid in 1..=75 {
            task(root, pid, pid - 1, u64::from(pid), "task")?;
        }
        let mut cursor = "0".to_string();
        let mut depth = 0;
        loop {
            let result = page(root, 75, "ancestors", &cursor)?;
            for row in result.entries {
                assert_eq!(
                    (row.pid, row.ppid, row.depth),
                    (75 - depth, 74u32.saturating_sub(depth), depth)
                );
                depth += 1;
            }
            let Some(next) = result.next_cursor else {
                break;
            };
            cursor = next;
        }
        assert_eq!(depth, 75);
        fs::remove_file(root.join("74/stat"))?;
        let result = page(root, 75, "ancestors", "0")?;
        assert_eq!(
            (
                result.entries.len(),
                result.unresolved_parent,
                result.skipped.vanished
            ),
            (1, Some(74), 1)
        );
        task(root, 74, 0, 1000, "reused")?;
        let result = page(root, 75, "ancestors", "0")?;
        assert_eq!(
            (
                result.entries.len(),
                result.unresolved_parent,
                result.skipped.changed
            ),
            (1, Some(74), 1)
        );
        task(root, 74, 75, 75, "cycle")?;
        let result = page(root, 75, "ancestors", "0")?;
        assert_eq!(
            (
                result.entries.len(),
                result.unresolved_parent,
                result.skipped.changed
            ),
            (2, Some(75), 1)
        );
        assert!(page(root, 999, "ancestors", "0").is_err());
        assert!(page(root, 75, "invalid", "0").is_err());
        Ok(())
    }

    #[test]
    fn respects_proc_record_permissions() -> Result<()> {
        use std::os::unix::fs::PermissionsExt;

        let dir = tempfile::tempdir()?;
        let root = dir.path();
        task(root, 1, 0, 1, "init")?;
        task(root, 20, 1, 20, "private")?;
        task(root, 21, 20, 21, "child")?;
        let hidden = root.join("20/stat");
        fs::set_permissions(&hidden, fs::Permissions::from_mode(0))?;
        if File::open(&hidden).is_err_and(|err| err.kind() == io::ErrorKind::PermissionDenied) {
            assert!(page(root, 20, "ancestors", "0").is_err());
            let parents = page(root, 21, "ancestors", "0")?;
            assert_eq!(parents.unresolved_parent, Some(20));
            assert_eq!(parents.skipped.unreadable, 1);
            let children = page(root, 1, "descendants", "0")?;
            assert_eq!(children.entries.len(), 1);
            assert_eq!(children.skipped.unreadable, 1);
        }
        Ok(())
    }
}
