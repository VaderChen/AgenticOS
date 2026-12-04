//! 透過桌面與獨立本機程序之間的管道管理金庫。只將畫面所需的中繼資料回傳桌面。
use super::*;

const PAGE: usize = 8;

#[derive(Debug)]
struct Cancelled;
impl std::fmt::Display for Cancelled {
    fn fmt(&self, out: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        out.write_str("金庫操作已取消")
    }
}
impl std::error::Error for Cancelled {}

struct Dialog<R, W> {
    input: R,
    output: W,
}

impl<R: BufRead, W: Write> Dialog<R, W> {
    fn send(&mut self, line: std::fmt::Arguments<'_>) -> Result<()> {
        writeln!(self.output, "{line}")?;
        self.output.flush()?;
        Ok(())
    }

    fn read(&mut self, tabs: bool) -> Result<Zeroizing<String>> {
        let mut bytes = Zeroizing::new(Vec::new());
        (&mut self.input)
            .take((MAX_SECRET + 3) as u64)
            .read_until(b'\n', &mut bytes)?;
        if bytes.is_empty() || bytes.as_slice() == b"!\n" {
            return Err(Cancelled.into());
        }
        ensure!(
            bytes.len() <= MAX_SECRET + 2
                && bytes.first() == Some(&b'=')
                && bytes.last() == Some(&b'\n'),
            "金庫欄位格式或長度無效"
        );
        let value = std::str::from_utf8(&bytes[1..bytes.len() - 1])?;
        ensure!(
            !value
                .chars()
                .any(|c| c.is_control() && !(tabs && c == '\t')),
            "金庫欄位含無效字元"
        );
        Ok(Zeroizing::new(value.to_owned()))
    }

    fn prompt(&mut self, id: &str) -> Result<Zeroizing<String>> {
        self.send(format_args!("P\t{id}"))?;
        self.read(false)
    }

    fn confirm(&mut self, id: &str) -> Result<()> {
        if self.prompt(id)?.as_str() != "yes" {
            return Err(Cancelled.into());
        }
        Ok(())
    }

    fn target(&mut self, name: &str, entry: &Entry) -> Result<()> {
        match entry {
            Entry::Https { url, .. } => self.send(format_args!("D\t{name}\thttps\t{url}")),
            Entry::Ip { address } => self.send(format_args!("D\t{name}\tip\t{address}")),
            Entry::Ssh { remote, .. } | Entry::Sftp { remote, .. } => self.send(format_args!(
                "D\t{name}\t{}\t{}\t{}",
                entry.kind(),
                remote.host,
                remote.port
            )),
        }
    }
}

impl<R: BufRead, W: Write> Form for Dialog<R, W> {
    fn field(&mut self, id: &str, _: &str, _: bool) -> Result<Zeroizing<String>> {
        self.prompt(id)
    }
}

fn persist(
    vault: &Vault,
    entries: &Entries,
    phrase: &str,
    version: Option<(u64, u64)>,
) -> Result<(u64, u64)> {
    let _lock = vault.lock()?;
    let same = match version {
        Some(version) => vault.still_current(version),
        None => fs::symlink_metadata(vault.dir.join("vault.aos"))
            .is_err_and(|e| e.kind() == io::ErrorKind::NotFound),
    };
    ensure!(
        same && !Path::new(LOCK_MARK).exists(),
        "金庫已鎖定或已由另一程序修改"
    );
    vault.save(entries, phrase.as_bytes())?;
    let image = fs::symlink_metadata(vault.dir.join("vault.aos"))?;
    Ok((image.dev(), image.ino()))
}

fn interact(vault: &Vault, dialog: &mut Dialog<impl BufRead, impl Write>) -> Result<()> {
    let payload = dialog.read(true)?;
    let draft = if payload.is_empty() {
        None
    } else {
        let fields: Vec<_> = payload.split('\t').collect();
        let [alias, kind, endpoint, port] = fields.as_slice() else {
            bail!("金庫請求格式無效")
        };
        let draft = Draft::validate(alias, kind, endpoint, port)?;
        dialog.send(format_args!("D\t{alias}\t{kind}\t{endpoint}\t{port}"))?;
        dialog.confirm("review")?;
        Some(draft)
    };
    let (phrase, mut entries, mut version) = loop {
        ensure!(!Path::new(LOCK_MARK).exists(), "請先解鎖桌面");
        let exists = vault.dir.join("vault.aos").exists();
        let phrase = dialog.prompt(if exists { "unlock" } else { "new_phrase" })?;
        if phrase.is_empty()
            || (!exists
                && (phrase.chars().count() < 12
                    || dialog.prompt("repeat_phrase")?.as_str() != phrase.as_str()))
        {
            dialog.send(format_args!("E\tphrase"))?;
            continue;
        }
        match vault.open(phrase.as_bytes()) {
            Ok((entries, version)) if exists == version.is_some() => {
                break (phrase, entries, version);
            }
            _ => dialog.send(format_args!("E\tunlock"))?,
        }
    };
    if let Some(draft) = draft {
        if let Some(entry) = entries.get(draft.alias) {
            if !draft.matches(entry) {
                dialog.send(format_args!("E\tconflict"))?;
                return Ok(());
            }
        } else {
            let entry = provision(dialog, Some(&draft))?;
            entries.insert(draft.alias.to_owned(), entry);
            version = Some(persist(vault, &entries, &phrase, version)?);
            dialog.send(format_args!("S\tsaved"))?;
        }
        let entry = entries.remove(draft.alias).context("找不到該金庫項目")?;
        if matches!(entry, Entry::Ip { .. }) {
            return Ok(());
        }
        dialog.target(draft.alias, &entry)?;
        dialog.confirm("grant")?;
        drop(phrase);
        drop(entries);
        return lease(vault, version, draft.alias, &entry, dialog);
    }
    let mut offset: usize = 0;
    loop {
        ensure!(!Path::new(LOCK_MARK).exists(), "請先解鎖桌面");
        offset = offset.min(entries.len().saturating_sub(1) / PAGE * PAGE);
        dialog.send(format_args!("M"))?;
        for (alias, entry) in entries.iter().skip(offset).take(PAGE) {
            dialog.send(format_args!("L\t{alias}\t{}", entry.kind()))?;
        }
        dialog.send(format_args!(
            "V\t{}\t{}",
            u8::from(offset > 0),
            u8::from(offset + PAGE < entries.len())
        ))?;
        let action = dialog.read(true)?;
        let (command, name) = action.split_once('\t').unwrap_or((&action, ""));
        if command == "next" && offset + PAGE < entries.len() {
            offset += PAGE;
            continue;
        }
        if command == "prev" {
            offset = offset.saturating_sub(PAGE);
            continue;
        }
        if command == "grant" && valid_name(name) {
            if let Some(entry) = entries
                .get(name)
                .filter(|entry| !matches!(entry, Entry::Ip { .. }))
            {
                dialog.target(name, entry)?;
                match dialog.confirm("grant") {
                    Ok(()) => {
                        let entry = entries.remove(name).context("找不到該金庫項目")?;
                        drop(phrase);
                        drop(entries);
                        return lease(vault, version, name, &entry, dialog);
                    }
                    Err(e) if e.is::<Cancelled>() => continue,
                    Err(e) => return Err(e),
                }
            }
        }
        let result = (|| -> Result<()> {
            match command {
                "add" | "edit" => {
                    let name = if command == "add" {
                        dialog.prompt("alias")?.to_string()
                    } else {
                        name.to_owned()
                    };
                    let name = name.trim();
                    ensure!(valid_name(name), "金庫項目名稱無效");
                    if let Some(entry) = entries.get(name) {
                        dialog.target(name, entry)?;
                        dialog.confirm("replace")?;
                    }
                    let entry = provision(dialog, None)?;
                    let old = entries.insert(name.to_owned(), entry);
                    match persist(vault, &entries, &phrase, version) {
                        Ok(next) => version = Some(next),
                        Err(e) => {
                            entries.remove(name);
                            if let Some(old) = old {
                                entries.insert(name.to_owned(), old);
                            }
                            return Err(e);
                        }
                    }
                    dialog.send(format_args!("S\tsaved"))?;
                }
                "delete" | "details" => {
                    let entry = entries.get(name).context("找不到該金庫項目")?;
                    dialog.target(name, entry)?;
                    if command == "details" {
                        dialog.prompt("details")?;
                        return Ok(());
                    }
                    dialog.confirm("delete")?;
                    let entry = entries.remove(name).context("找不到該金庫項目")?;
                    match persist(vault, &entries, &phrase, version) {
                        Ok(next) => version = Some(next),
                        Err(e) => {
                            entries.insert(name.to_owned(), entry);
                            return Err(e);
                        }
                    }
                    dialog.send(format_args!("S\tdeleted"))?;
                }
                _ => bail!("金庫操作無效"),
            }
            Ok(())
        })();
        if let Err(error) = result
            && !error.is::<Cancelled>()
        {
            dialog.send(format_args!("E\toperation"))?;
        }
    }
}

fn lease(
    vault: &Vault,
    version: Option<(u64, u64)>,
    name: &str,
    entry: &Entry,
    dialog: &mut Dialog<impl BufRead, impl Write>,
) -> Result<()> {
    serve_with_notice(
        vault,
        version.context("找不到已儲存的金庫")?,
        name,
        entry,
        || dialog.send(format_args!("A\t{name}")),
    )?;
    dialog.send(format_args!("S\tlocked"))
}

pub(super) fn run(vault: &Vault) -> Result<()> {
    let mut dialog = Dialog {
        input: io::stdin().lock(),
        output: io::stdout().lock(),
    };
    if let Err(error) = interact(vault, &mut dialog)
        && !error.is::<Cancelled>()
    {
        // 禁止把包含使用者欄位、路徑或第三方錯誤的訊息寫到畫面協定或日誌。
        dialog.send(format_args!("E\toperation"))?;
    }
    Ok(())
}
