//! 逐項回報目前帳號可見的檔名，供檔案視窗顯示。
use super::{hex, label, show_name};
use rustix::fs::{AtFlags, CWD, Dir, FileType, Mode, OFlags, fstat, fstatfs, openat, statat};
use std::{
    ffi::OsStr,
    fs,
    io::{self, ErrorKind, Write},
    os::unix::ffi::OsStrExt,
    path::Path,
};

const DIRECTORY: OFlags = OFlags::RDONLY
    .union(OFlags::DIRECTORY)
    .union(OFlags::NOFOLLOW)
    .union(OFlags::CLOEXEC);
const GUI_LIMIT: usize = 512;

struct Folder {
    entries: Dir,
    identity: (u64, u64),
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

fn record(out: &mut impl Write, path: &Path, name: &OsStr, kind: char) -> io::Result<()> {
    let parent = path.parent().unwrap_or(Path::new("/"));
    let folder = label(parent.as_os_str());
    let mut end = folder.len().min(511);
    while !folder.is_char_boundary(end) {
        end -= 1;
    }
    writeln!(
        out,
        "R\t{kind}\t{}\t{}\t{}",
        hex(path.as_os_str()),
        label(name),
        &folder[..end]
    )?;
    out.flush()
}

pub(super) fn run(
    root: &Path,
    query: &OsStr,
    hide_dotfiles: bool,
    out: &mut impl Write,
) -> io::Result<()> {
    let query = query
        .to_str()
        .map(str::trim)
        .filter(|text| !text.is_empty())
        .ok_or(ErrorKind::InvalidInput)?
        .to_lowercase();
    let mut path = fs::canonicalize(root)?;
    let root = openat(CWD, &path, DIRECTORY, Mode::empty())?;
    let stat = fstat(&root)?;
    let mut stack = vec![Folder {
        entries: Dir::new(root)?,
        identity: (stat.st_dev, stat.st_ino),
    }];
    let mut count = 0;
    let mut skipped = 0;
    let mut limited = false;

    while let Some(folder) = stack.last_mut() {
        let Some(item) = folder.entries.next() else {
            stack.pop();
            path.pop();
            continue;
        };
        let item = match item {
            Ok(item) => item,
            Err(_) => {
                skipped += 1;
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
                    skipped += 1;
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
        if matches(name_os, &query) {
            if path.as_os_str().len() >= 4096 {
                skipped += 1;
            } else {
                if count == GUI_LIMIT {
                    limited = true;
                    break;
                }
                record(out, &path, name_os, kind)?;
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
                Err(_) => skipped += 1,
            }
        }
        path.pop();
    }
    writeln!(out, "S\t{skipped}\t{}", u8::from(limited))
}

#[cfg(test)]
mod tests {
    use super::*;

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
