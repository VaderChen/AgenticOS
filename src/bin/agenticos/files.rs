//! 桌面檔案管理員和終端機共用的 Linux 檔案操作。
#[path = "files/archive.rs"]
mod archive;
#[path = "files/image_preview.rs"]
mod image_preview;
#[path = "files/info.rs"]
mod info;
#[path = "files/search.rs"]
mod search;
#[path = "files/transfer.rs"]
mod transfer;
#[path = "files/trash.rs"]
mod trash;
use rustix::fs::{CWD, RenameFlags, renameat_with};
use std::{
    ffi::{OsStr, OsString},
    fs::{self, OpenOptions},
    io::{self, BufRead, BufReader, ErrorKind, Read, Seek, Write},
    os::unix::{ffi::OsStrExt, fs::OpenOptionsExt},
    path::{Component, Path, PathBuf},
};

const PAGE: usize = 24;
const PREVIEW: usize = 8192;
const USAGE: &str = "請執行 agenticos --files --help 查看檔案與垃圾桶指令";
const HELP: &str = "一般 Linux 檔案操作\n  ls 目錄                         列出內容\n  find 目錄 -iname '*關鍵字*'       搜尋檔名\n  head -c 8192 檔案                預覽檔案開頭\n  mkdir 目錄                       新增資料夾\n  cp -Rn 來源 目的目錄              複製並保留同名項目\n  mv -n 來源 目的路徑               移動或更名並保留同名項目\n\nAgenticOS 垃圾桶\n  agenticos --files trash 路徑\n  agenticos --files trash-list [起始項目]\n  agenticos --files restore 項目識別碼";

struct Entry {
    name: OsString,
    kind: char,
    size: u64,
}

fn directory_entries(path: &Path) -> io::Result<Vec<Entry>> {
    let mut entries = Vec::new();
    for result in fs::read_dir(path)? {
        let item = result?;
        let kind = match item.file_type() {
            Ok(kind) => kind,
            Err(err) if err.kind() == ErrorKind::NotFound => continue,
            Err(err) => return Err(err),
        };
        let (kind, size) = if kind.is_dir() {
            ('d', 0)
        } else if kind.is_file() {
            let size = match item.metadata() {
                Ok(metadata) => metadata.len(),
                Err(err) if err.kind() == ErrorKind::NotFound => continue,
                Err(err) => return Err(err),
            };
            ('f', size)
        } else if kind.is_symlink() {
            ('l', 0)
        } else {
            ('o', 0)
        };
        entries.push(Entry {
            name: item.file_name(),
            kind,
            size,
        });
    }
    entries.sort_unstable_by(|a, b| (a.kind != 'd', &a.name).cmp(&(b.kind != 'd', &b.name)));
    Ok(entries)
}

fn write_listing(
    path: &Path,
    entries: &[Entry],
    start: usize,
    out: &mut impl Write,
    ui: bool,
) -> io::Result<()> {
    let total = entries.len();
    let last = total.saturating_sub(1);
    let start = if ui && start <= last {
        start
    } else {
        start.min(last / PAGE * PAGE)
    };
    if ui {
        writeln!(
            out,
            "L\t{}\t{start}\t{total}\t{}",
            hex(path.as_os_str()),
            label(path.as_os_str())
        )?;
    } else {
        writeln!(
            out,
            "{} · {}–{} / {total}",
            label(path.as_os_str()),
            start + usize::from(total > 0),
            (start + PAGE).min(total)
        )?;
    }
    for entry in entries.iter().skip(start).take(PAGE) {
        let name = label(&entry.name);
        if ui {
            writeln!(
                out,
                "{}\t{}\t{}\t{name}",
                entry.kind,
                entry.size,
                hex(&entry.name)
            )?;
        } else {
            writeln!(out, "{}\t{}\t{name}", entry.kind, entry.size)?;
        }
    }
    if !ui && start + PAGE < total {
        writeln!(out, "下一頁從 {} 開始", start + PAGE)?;
    }
    Ok(())
}

fn listing(path: &Path, start: usize, out: &mut impl Write, ui: bool) -> io::Result<()> {
    let path = fs::canonicalize(path)?;
    write_listing(&path, &directory_entries(&path)?, start, out, ui)
}

fn folders(path: &Path, start: usize, out: &mut impl Write) -> io::Result<()> {
    let mut names = Vec::new();
    for entry in fs::read_dir(path)? {
        let entry = entry?;
        match entry.file_type() {
            Ok(kind) if kind.is_dir() => names.push(entry.file_name()),
            Ok(_) => {}
            Err(err) if err.kind() == ErrorKind::NotFound => {}
            Err(err) => return Err(err),
        }
    }
    names.sort_unstable();
    let end = start.saturating_add(PAGE);
    let next = if end < names.len() { end } else { 0 };
    writeln!(out, "F\t{next}")?;
    for name in names.iter().skip(start).take(PAGE) {
        writeln!(out, "{}\t{}", hex(name), label(name))?;
    }
    Ok(())
}

fn preview_page(
    path: &Path,
    current: &OsStr,
    forward: bool,
    out: &mut impl Write,
) -> io::Result<()> {
    let path = fs::canonicalize(path)?;
    let entries = directory_entries(&path)?;
    // 以檔名為準，即使檔案已刪除或有新檔插入，仍可找到相鄰位置。
    let index = if forward {
        entries
            .iter()
            .position(|e| matches!(e.kind, 'f' | 'l') && e.name.as_os_str() > current)
    } else {
        entries
            .iter()
            .rposition(|e| matches!(e.kind, 'f' | 'l') && e.name.as_os_str() < current)
    };
    if let Some(index) = index {
        writeln!(out, "P\t{}", index % PAGE)?;
        write_listing(&path, &entries, index / PAGE * PAGE, out, true)
    } else {
        writeln!(out, "N")
    }
}

fn label(value: &OsStr) -> String {
    value
        .to_string_lossy()
        .chars()
        .map(|c| if c.is_control() { '�' } else { c })
        .collect()
}

fn hex(value: &OsStr) -> String {
    let raw = value.as_bytes();
    let digits = b"0123456789abcdef";
    let mut result = String::with_capacity(raw.len() * 2);
    for byte in raw {
        result.push(digits[(byte >> 4) as usize].into());
        result.push(digits[(byte & 15) as usize].into());
    }
    result
}

fn preview(path: &Path, out: &mut impl Write, ui: bool, fit: Option<(u32, u32)>) -> io::Result<()> {
    if !fs::symlink_metadata(path)?.is_file() {
        return Err(ErrorKind::Unsupported.into());
    }
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NONBLOCK | libc::O_NOFOLLOW)
        .open(path)?;
    if !file.metadata()?.is_file() {
        return Err(ErrorKind::Unsupported.into());
    }
    let mut file = BufReader::new(file);
    if ui && let Some(format) = image_preview::format(file.fill_buf()?) {
        match image_preview::write(&mut file, format, fit, out) {
            // 部分檔案簽章是 ASCII 開頭。解碼失敗時仍可檢查是否為既有的文字預覽。
            Err(err) if err.kind() == ErrorKind::InvalidData => file.rewind()?,
            result => return result,
        }
    }
    let mut bytes = Vec::new();
    file.take((PREVIEW + 1) as u64).read_to_end(&mut bytes)?;
    let truncated = bytes.len() > PREVIEW;
    bytes.truncate(PREVIEW);
    let text = match std::str::from_utf8(&bytes) {
        Ok(text) => text,
        Err(err) if err.error_len().is_none() && truncated => {
            std::str::from_utf8(&bytes[..err.valid_up_to()]).expect("有效 UTF-8 前綴")
        }
        Err(_) => return Err(ErrorKind::InvalidData.into()),
    };
    if text
        .chars()
        .any(|c| c.is_control() && !matches!(c, '\n' | '\r' | '\t'))
    {
        return Err(ErrorKind::InvalidData.into());
    }
    if ui {
        writeln!(out, "V\t{}", u8::from(truncated))?;
    }
    out.write_all(text.as_bytes())?;
    if truncated && !ui {
        writeln!(out, "\n只顯示開頭 {PREVIEW} 位元組")?;
    }
    Ok(())
}

fn rename(path: &Path, name: &OsStr) -> io::Result<()> {
    let mut parts = Path::new(name).components();
    if parts.next() != Some(Component::Normal(name))
        || parts.next().is_some()
        || path.file_name().is_none()
    {
        return Err(ErrorKind::InvalidInput.into());
    }
    if path.file_name() == Some(name) {
        return fs::symlink_metadata(path).map(|_| ());
    }
    // 由核心在同一個操作檢查名稱衝突，避免更名覆蓋同時新建的檔案。
    let destination: PathBuf = path.with_file_name(name);
    renameat_with(CWD, path, CWD, &destination, RenameFlags::NOREPLACE).map_err(io::Error::from)
}

fn list_trash(start: usize, out: &mut impl Write, ui: bool) -> io::Result<()> {
    let items = trash::list()?;
    let total = items.len();
    let last = total.saturating_sub(1);
    let start = if ui && start <= last {
        start
    } else {
        start.min(last / PAGE * PAGE)
    };
    if ui {
        writeln!(out, "T\t{start}\t{total}")?;
    }
    for item in items.into_iter().skip(start).take(PAGE) {
        let name = label(&item.name);
        let location = item
            .original
            .as_deref()
            .map(|path| label(path.as_os_str()))
            .unwrap_or_default();
        if ui {
            let mut end = location.len().min(511);
            while !location.is_char_boundary(end) {
                end -= 1;
            }
            writeln!(
                out,
                "{}\t0\t{}\t{name}\t{}\t{}",
                item.kind,
                hex(OsStr::new(&item.key)),
                item.date,
                &location[..end]
            )?;
        } else {
            let path = if location.is_empty() {
                "原始位置不明"
            } else {
                &location
            };
            writeln!(out, "{}\t{}\t{}", item.key, item.date, path)?;
        }
    }
    if !ui && start + PAGE < total {
        writeln!(out, "下一頁從 {} 開始", start + PAGE)?;
    }
    Ok(())
}

fn execute(args: &[OsString], out: &mut impl Write, ui: bool) -> io::Result<()> {
    let invalid = || io::Error::new(ErrorKind::InvalidInput, USAGE);
    match args {
        [cmd, path, first] if ui && cmd == "archive-list" => {
            let first = first.to_str().and_then(|s| s.parse().ok()).ok_or_else(invalid)?;
            archive::listing(Path::new(path), first, out)
        }
        [cmd, path] if ui && cmd == "archive-pack" => archive::pack(Path::new(path), out),
        [cmd, path] if ui && cmd == "archive-unpack" => archive::unpack(Path::new(path), out),
        [cmd, path] if ui && cmd == "info" => info::path(Path::new(path), out),
        [cmd, key] if ui && cmd == "trash-info" => info::trashed(key, out),
        [cmd, root, query] if ui && cmd == "search" => search::run(Path::new(root), query, out),
        [cmd] if cmd == "list" => listing(Path::new("."), 0, out, ui),
        [cmd, path] if cmd == "list" => listing(Path::new(path), 0, out, ui),
        [cmd, path, start] if cmd == "list" || (ui && cmd == "folders") => {
            let start = start
                .to_str()
                .and_then(|s| s.parse().ok())
                .ok_or_else(invalid)?;
            if cmd == "folders" {
                folders(Path::new(path), start, out)
            } else {
                listing(Path::new(path), start, out, ui)
            }
        }
        [cmd, dir, name] if ui && (cmd == "preview-next" || cmd == "preview-previous") => {
            preview_page(Path::new(dir), name, cmd == "preview-next", out)
        }
        [cmd, path, extra @ ..]
            if cmd == "preview" || cmd == "open" || (ui && cmd == "preview-link") =>
        {
            let fit = match extra {
                [] => None,
                [size] if ui => Some(image_preview::viewport(size)?),
                _ => return Err(invalid()),
            };
            if cmd == "open" || cmd == "preview-link" {
                let path = fs::canonicalize(path)?;
                if cmd == "open" && fs::metadata(&path)?.is_dir() {
                    listing(&path, 0, out, ui)
                } else {
                    preview(&path, out, ui, fit)
                }
            } else {
                preview(Path::new(path), out, ui, fit)
            }
        }
        [cmd, path] if cmd == "mkdir" => {
            fs::create_dir(path)?;
            if ui {
                writeln!(out, "D")?;
            }
            Ok(())
        }
        [cmd, path, name] if cmd == "rename" => {
            rename(Path::new(path), name)?;
            if ui {
                writeln!(out, "D")?;
            }
            Ok(())
        }
        [cmd, from, to] if cmd == "copy" || cmd == "move" => {
            transfer::transfer(Path::new(from), Path::new(to), cmd == "move")?;
            if ui {
                writeln!(out, "D")?;
            }
            Ok(())
        }
        [cmd, path] if cmd == "trash" || cmd == "restore" => {
            if cmd == "trash" {
                trash::put(Path::new(path))?;
            } else {
                trash::restore(path)?;
            }
            if ui {
                writeln!(out, "D")?;
            }
            Ok(())
        }
        [cmd] if cmd == "trash-list" => list_trash(0, out, ui),
        [cmd, start] if cmd == "trash-list" => {
            let start = start
                .to_str()
                .and_then(|s| s.parse().ok())
                .ok_or_else(invalid)?;
            list_trash(start, out, ui)
        }
        _ => Err(invalid()),
    }
}

pub fn run(args: Vec<OsString>) -> anyhow::Result<()> {
    let ui = args.first().is_some_and(|arg| arg == "--ui");
    let mut out = io::BufWriter::new(io::stdout().lock());
    if args.is_empty() || (args.len() == 1 && (args[0] == "--help" || args[0] == "-h")) {
        writeln!(out, "{HELP}")?;
        out.flush()?;
        return Ok(());
    }
    let commands = &args[usize::from(ui)..];
    let archive = ui && commands.first().is_some_and(|cmd| {
        matches!(cmd.to_str(), Some("archive-list" | "archive-pack" | "archive-unpack"))
    });
    let result = if archive {
        archive::bound_worker_memory().and_then(|()| execute(commands, &mut out, ui))
    } else {
        execute(commands, &mut out, ui)
    };
    match result {
        Err(err) if ui => {
            let password = archive && matches!(
                err.get_ref().and_then(|cause| cause.downcast_ref::<zip::result::ZipError>()),
                Some(zip::result::ZipError::UnsupportedArchive(zip::result::ZipError::PASSWORD_REQUIRED))
            );
            let status = match err.kind() {
                ErrorKind::PermissionDenied => "permission",
                ErrorKind::AlreadyExists => "exists",
                ErrorKind::NotFound => "missing",
                ErrorKind::NotADirectory => "not_directory",
                ErrorKind::CrossesDevices => "cross_device",
                ErrorKind::StorageFull if archive => "archive_full",
                ErrorKind::FileTooLarge if archive => "archive_limit",
                ErrorKind::InvalidData if archive => "archive_invalid",
                ErrorKind::Unsupported if password => "archive_password",
                ErrorKind::Unsupported if archive => "archive_unsupported",
                ErrorKind::FileTooLarge => "preview_limits",
                ErrorKind::InvalidData | ErrorKind::Unsupported => "unsupported",
                ErrorKind::InvalidInput => "invalid",
                _ => "io",
            };
            writeln!(out, "E\t{status}")?;
        }
        result => result?,
    }
    out.flush()?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::ffi::OsStringExt;

    #[test]
    fn next_preview_page_can_follow_a_name_removed_from_the_directory() -> io::Result<()> {
        let home = tempfile::tempdir()?;
        for i in 0..PAGE + 2 {
            fs::write(home.path().join(format!("{i:03}")), "")?;
        }
        let removed = format!("{PAGE:03}");
        fs::remove_file(home.path().join(&removed))?;
        let mut page = Vec::new();
        preview_page(home.path(), OsStr::new(&removed), true, &mut page)?;
        let page = String::from_utf8(page).unwrap();
        assert!(page.starts_with("P\t0\nL\t"));
        assert!(page.contains(&format!("\t{PAGE}\t{}\t", PAGE + 1)));
        assert!(page.ends_with(&format!("\t{:03}\n", PAGE + 1)));
        Ok(())
    }

    #[test]
    fn browsing_and_renaming_preserve_names_and_never_replace_a_file() -> io::Result<()> {
        let home = tempfile::tempdir()?;
        let initial = home.path().join("報告.txt");
        let collision = home.path().join("保留.txt");
        fs::write(&initial, "內容")?;
        fs::write(&collision, "保留")?;
        fs::create_dir(home.path().join("文件"))?;
        let raw = OsString::from_vec(vec![b'x', b'\n', 0xff]);
        fs::write(home.path().join(&raw), "raw")?;
        let mut wire = Vec::new();
        listing(home.path(), 0, &mut wire, true)?;
        let view = std::str::from_utf8(&wire).unwrap();
        assert!(view.lines().nth(1).unwrap().starts_with("d\t"));
        assert!(view.contains("\t780aff\tx��\n"));
        assert_eq!(
            rename(&initial, OsStr::new("保留.txt")).unwrap_err().kind(),
            ErrorKind::AlreadyExists
        );
        assert_eq!(fs::read_to_string(&collision)?, "保留");
        rename(&initial, OsStr::new("新名稱.txt"))?;
        assert_eq!(fs::read_to_string(home.path().join("新名稱.txt"))?, "內容");
        assert_eq!(
            rename(&collision, OsStr::new("../保留.txt"))
                .unwrap_err()
                .kind(),
            ErrorKind::InvalidInput
        );
        Ok(())
    }

    #[test]
    fn preview_caps_text_without_cutting_utf8_or_opening_special_files() -> io::Result<()> {
        let home = tempfile::tempdir()?;
        let path = home.path().join("large.txt");
        fs::write(&path, "測".repeat(PREVIEW))?;
        let mut wire = Vec::new();
        preview(&path, &mut wire, true, None)?;
        assert!(wire.starts_with(b"V\t1\n"));
        assert!(std::str::from_utf8(&wire).is_ok());
        assert!(wire.len() < PREVIEW + 4);
        let link = home.path().join("link");
        std::os::unix::fs::symlink(path, &link)?;
        assert_eq!(
            preview(&link, &mut wire, true, None).unwrap_err().kind(),
            ErrorKind::Unsupported
        );
        let binary = home.path().join("image");
        fs::write(&binary, b"a\0b")?;
        assert_eq!(
            preview(&binary, &mut wire, true, None).unwrap_err().kind(),
            ErrorKind::InvalidData
        );
        Ok(())
    }

    #[test]
    fn copying_a_tree_preserves_symlinks_and_commits_without_replacing_items() -> io::Result<()> {
        let root = tempfile::tempdir()?;
        let source = root.path().join("來源");
        let target = root.path().join("目的");
        let child = source.join("子資料夾");
        fs::create_dir_all(&child)?;
        fs::create_dir(&target)?;
        let raw = OsString::from_vec(vec![b'a', 0xff]);
        fs::write(child.join(&raw), [0, 1, 255])?;
        std::os::unix::fs::symlink("子資料夾", source.join("連結"))?;
        assert_eq!(
            transfer::transfer(&source, &child, false)
                .unwrap_err()
                .kind(),
            ErrorKind::InvalidInput
        );
        transfer::transfer(&source, &target, false)?;
        let copied = target.join("來源");
        assert_eq!(fs::read(copied.join("子資料夾").join(raw))?, [0, 1, 255]);
        assert_eq!(fs::read_link(copied.join("連結"))?, Path::new("子資料夾"));
        for is_move in [false, true] {
            assert_eq!(
                transfer::transfer(&source, &target, is_move)
                    .unwrap_err()
                    .kind(),
                ErrorKind::AlreadyExists
            );
        }
        assert!(source.is_dir() && copied.is_dir());
        let movable = root.path().join("檔案");
        fs::write(&movable, "內容")?;
        transfer::transfer(&movable, &target, true)?;
        assert!(!movable.exists());
        assert_eq!(fs::read_to_string(target.join("檔案"))?, "內容");
        Ok(())
    }

    #[test]
    fn unsupported_source_leaves_no_partial_target() -> io::Result<()> {
        let root = tempfile::tempdir()?;
        let source = root.path().join("來源");
        let target = root.path().join("目的");
        fs::create_dir(&source)?;
        fs::create_dir(&target)?;
        fs::write(source.join("一般檔案"), "內容")?;
        let _socket = std::os::unix::net::UnixListener::bind(source.join("常駐程式.sock"))?;
        assert_eq!(
            transfer::transfer(&source, &target, false)
                .unwrap_err()
                .kind(),
            ErrorKind::Unsupported
        );
        assert!(fs::read_dir(&target)?.next().is_none());
        Ok(())
    }
}
