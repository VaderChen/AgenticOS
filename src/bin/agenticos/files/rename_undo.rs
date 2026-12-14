//! 記錄最近完成的更名，復原時以原始檔名字元及核心回報的檔案身分再次核對。
use super::{favorites, file_error, hex, validate_file_names, SELECTION_LIMIT};
use rustix::{
    fd::AsFd,
    fs::{self, AtFlags, Mode, OFlags, RenameFlags, Stat},
    io::Errno,
};
use serde::{Deserialize, Serialize};
use std::{
    collections::{HashMap, HashSet},
    ffi::{OsStr, OsString},
    fs::File,
    io::{self, ErrorKind, Read, Write},
    path::{Path, PathBuf},
};

const DB: &str = "file-renames.json";
const BATCH_LIMIT: usize = 16;
const FILE_LIMIT: usize = 4 * 1024 * 1024;

#[derive(Clone, Copy, Debug, Deserialize, Eq, PartialEq, Serialize)]
struct Identity {
    device: u64,
    inode: u64,
}

impl From<&Stat> for Identity {
    fn from(stat: &Stat) -> Self {
        Self {
            device: stat.st_dev,
            inode: stat.st_ino,
        }
    }
}

#[derive(Clone, Copy, Debug, Deserialize, Eq, PartialEq, Serialize)]
struct Revision {
    identity: Identity,
    modified: (i64, i64),
    changed: (i64, i64),
    mode: u32,
    size: i64,
}

impl From<&Stat> for Revision {
    fn from(stat: &Stat) -> Self {
        Self {
            identity: stat.into(),
            modified: (stat.st_mtime, stat.st_mtime_nsec as i64),
            changed: (stat.st_ctime, stat.st_ctime_nsec as i64),
            mode: stat.st_mode,
            size: stat.st_size,
        }
    }
}

impl Revision {
    fn matches_restored(self, original: Self) -> bool {
        // 更名會更新 ctime。用其餘欄位確認重開前已復原的檔案。
        Self {
            changed: original.changed,
            ..self
        } == original
    }
}

pub(super) struct RenameMove<'a> {
    pub index: usize,
    pub source: &'a OsStr,
    pub target: &'a OsStr,
    pub occupied: bool,
}

#[derive(Debug, PartialEq, Eq)]
pub(super) struct RenameStep {
    pub index: usize,
    pub requires: Option<usize>,
}

/* 來源與目標各自唯一，因此每個空名稱只會解開一條更名序列。 */
pub(super) fn schedule(moves: Vec<RenameMove<'_>>) -> Vec<RenameStep> {
    let mut waiting = HashMap::new();
    let mut ready = Vec::new();
    for item in moves {
        if item.occupied {
            waiting.insert(item.target, item);
        } else {
            ready.push(item);
        }
    }
    let mut order = Vec::new();
    for mut item in ready {
        let mut requires = None;
        loop {
            order.push(RenameStep {
                index: item.index,
                requires,
            });
            let Some(next) = waiting.remove(item.source) else {
                break;
            };
            requires = Some(item.index);
            item = next;
        }
    }
    order
}

#[derive(Debug, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub(super) struct Entry {
    before: String,
    after: String,
    stamp: Revision,
}

impl Entry {
    fn names(&self) -> io::Result<(OsString, OsString)> {
        let (before, after) = (
            favorites::decode_raw(&self.before),
            favorites::decode_raw(&self.after),
        );
        let (before, after) = before.zip(after).ok_or(ErrorKind::InvalidData)?;
        validate_file_names(&[before.as_os_str(), after.as_os_str()])
            .map_err(|_| ErrorKind::InvalidData)?;
        Ok((before, after))
    }
}

#[derive(Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
struct Batch {
    id: String,
    directory: String,
    folder: Identity,
    entries: Vec<Entry>,
}

#[derive(Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
struct Database {
    version: u8,
    batches: Vec<Batch>,
}

fn valid_id(id: &str) -> bool {
    id.len() == 32 && id.bytes().all(|byte| byte.is_ascii_hexdigit())
}

fn load(path: &Path) -> io::Result<Database> {
    let file = match favorites::open_regular(path, false) {
        Ok(file) => file,
        Err(error) if error.kind() == ErrorKind::NotFound => {
            return Ok(Database {
                version: 1,
                batches: Vec::new(),
            });
        }
        Err(error) => return Err(error),
    };
    let mut data = Vec::new();
    file.take((FILE_LIMIT + 1) as u64).read_to_end(&mut data)?;
    if data.len() > FILE_LIMIT {
        return Err(ErrorKind::FileTooLarge.into());
    }
    let db: Database = serde_json::from_slice(&data).map_err(|_| ErrorKind::InvalidData)?;
    let mut seen = HashSet::new();
    if db.version != 1
        || db.batches.len() > BATCH_LIMIT
        || db.batches.iter().any(|batch| {
            let mut before_names = HashSet::new();
            let mut after_names = HashSet::new();
            !seen.insert(&batch.directory)
                || !valid_id(&batch.id)
                || favorites::decode(&batch.directory).is_none()
                || batch.entries.is_empty()
                || batch.entries.len() > SELECTION_LIMIT
                || batch.entries.iter().any(|entry| {
                    !entry.names().is_ok_and(|(before, after)| {
                        before_names.insert(before) && after_names.insert(after)
                    })
                })
        })
    {
        return Err(ErrorKind::InvalidData.into());
    }
    Ok(db)
}

fn store(path: &Path, db: &mut Database) -> io::Result<()> {
    let directory = path.parent().ok_or(ErrorKind::InvalidInput)?;
    let mut pending = tempfile::NamedTempFile::new_in(directory)?;
    loop {
        let data = serde_json::to_vec(db).map_err(io::Error::other)?;
        if data.len() <= FILE_LIMIT {
            pending.write_all(&data)?;
            break;
        }
        if db.batches.len() <= 1 {
            return Err(ErrorKind::FileTooLarge.into());
        }
        db.batches.remove(0);
    }
    pending.as_file().sync_all()?;
    pending.persist(path).map_err(|error| error.error)?;
    File::open(directory)?.sync_all()
}

pub(super) fn open_folder(path: &Path) -> io::Result<(PathBuf, rustix::fd::OwnedFd, Stat)> {
    let dir = std::fs::canonicalize(path)?;
    let fd = fs::open(
        &dir,
        OFlags::PATH | OFlags::DIRECTORY | OFlags::NOFOLLOW | OFlags::CLOEXEC,
        Mode::empty(),
    )?;
    let stat = fs::fstat(&fd)?;
    Ok((dir, fd, stat))
}

pub(super) fn changed(
    fd: &impl AsFd,
    before: &OsStr,
    after: &OsStr,
    original: &Stat,
) -> Option<Entry> {
    let current = fs::statat(fd, after, AtFlags::SYMLINK_NOFOLLOW).ok()?;
    let stamp = Revision::from(&current);
    (stamp.identity == Identity::from(original)).then(|| Entry {
        before: hex(before),
        after: hex(after),
        stamp,
    })
}

pub(super) fn remember(directory: &Path, folder: &Stat, entries: Vec<Entry>) -> Option<String> {
    if entries.is_empty() {
        return None;
    }
    let id = uuid::Uuid::new_v4().simple().to_string();
    let save = || -> io::Result<()> {
        if directory.as_os_str().len() >= favorites::PATH_LIMIT {
            return Err(ErrorKind::InvalidInput.into());
        }
        favorites::with_lock(&favorites::config_dir()?, DB, |path| {
            let mut db = load(path)?;
            let directory = hex(directory.as_os_str());
            db.batches.retain(|batch| batch.directory != directory);
            db.batches.push(Batch {
                id: id.clone(),
                directory,
                folder: folder.into(),
                entries,
            });
            if db.batches.len() > BATCH_LIMIT {
                db.batches.remove(0);
            }
            store(path, &mut db)
        })
    };
    if let Err(error) = save() {
        eprintln!("無法記錄本次更名供日後復原：{error}");
        return None;
    }
    Some(id)
}

fn undo_error(kind: ErrorKind) -> io::Error {
    match kind {
        ErrorKind::AlreadyExists => io::Error::new(kind, "原名已被使用，請先處理名稱衝突"),
        ErrorKind::StaleNetworkFileHandle => {
            io::Error::new(kind, "更名紀錄或項目已變更，請重新查詢狀態")
        }
        _ => kind.into(),
    }
}

fn stat(fd: &impl AsFd, name: &OsStr) -> io::Result<Option<Revision>> {
    match fs::statat(fd, name, AtFlags::SYMLINK_NOFOLLOW) {
        Ok(stat) => Ok(Some((&stat).into())),
        Err(Errno::NOENT) => Ok(None),
        Err(error) => Err(error.into()),
    }
}

struct UndoPlan {
    names: Vec<(OsString, OsString)>,
    ready: Vec<RenameStep>,
    occupied: usize,
    changed: usize,
}

fn inspect(fd: &impl AsFd, batch: &Batch) -> io::Result<UndoPlan> {
    let names = batch
        .entries
        .iter()
        .map(Entry::names)
        .collect::<io::Result<Vec<_>>>()?;
    let originals: HashSet<_> = names.iter().map(|(before, _)| before.as_os_str()).collect();
    let mut moves = Vec::new();
    let mut changed = 0;
    for (index, ((before, after), entry)) in names.iter().zip(&batch.entries).enumerate() {
        let current = stat(fd, after)?;
        let original = stat(fd, before)?;
        if current == Some(entry.stamp) {
            moves.push(RenameMove {
                index,
                source: after,
                target: before,
                occupied: original.is_some(),
            });
        } else {
            // 已復原的項目以原名為準。更名後的名稱若也是同組原名，交由該項目檢查占用。
            let restored = original.is_some_and(|stamp| stamp.matches_restored(entry.stamp))
                && (current.is_none() || originals.contains(after.as_os_str()));
            if !restored {
                changed += 1;
            }
        }
    }
    let pending = moves.len();
    let ready = schedule(moves);
    Ok(UndoPlan {
        names,
        occupied: pending - ready.len(),
        ready,
        changed,
    })
}

#[derive(Default, Serialize)]
struct Status<'a> {
    id: Option<&'a str>,
    ready: usize,
    occupied: usize,
    changed: usize,
}

pub(super) fn status(
    directory: &Path,
    ui: bool,
    json: bool,
    out: &mut impl Write,
) -> io::Result<()> {
    let (directory, fd, folder) = open_folder(directory)?;
    let db = load(&favorites::config_dir()?.join(DB))?;
    let key = hex(directory.as_os_str());
    let mut status = Status::default();
    if let Some(batch) = db.batches.iter().find(|batch| batch.directory == key) {
        status.id = Some(&batch.id);
        if batch.folder == Identity::from(&folder) {
            let plan = inspect(&fd, batch)?;
            status.ready = plan.ready.len();
            status.occupied = plan.occupied;
            status.changed = plan.changed;
        } else {
            status.changed = batch.entries.len();
        }
    }
    let id = status.id.unwrap_or("-");
    if json {
        serde_json::to_writer(&mut *out, &status).map_err(io::Error::other)?;
        writeln!(out)
    } else if ui {
        writeln!(
            out,
            "G\t{id}\t{}\t{}\t{}",
            status.ready, status.occupied, status.changed
        )
    } else {
        writeln!(
            out,
            "更名紀錄\t{id}\n可復原\t{}\n原名已使用\t{}\n項目已變更\t{}",
            status.ready, status.occupied, status.changed
        )
    }
}

pub(super) fn undo(
    directory: &Path,
    id: &OsStr,
    format: super::rename_batch::Output,
    out: &mut impl Write,
) -> io::Result<()> {
    let id = id
        .to_str()
        .filter(|id| valid_id(id))
        .ok_or(ErrorKind::InvalidInput)?;
    let (directory, fd, folder) = open_folder(directory)?;
    let key = hex(directory.as_os_str());
    let (restored, remaining, failure) =
        favorites::with_lock(&favorites::config_dir()?, DB, |path| {
            let mut db = load(path)?;
            let index = db
                .batches
                .iter()
                .position(|batch| batch.directory == key && batch.id == id)
                .ok_or_else(|| undo_error(ErrorKind::StaleNetworkFileHandle))?;
            let batch = &mut db.batches[index];
            if batch.folder != Identity::from(&folder) {
                return Err(undo_error(ErrorKind::StaleNetworkFileHandle));
            }
            // 先核對全批。已經還原的項目可在程序中斷後安全略過。
            let UndoPlan {
                names,
                ready,
                occupied,
                changed,
            } = inspect(&fd, batch)?;
            if changed != 0 {
                return Err(undo_error(ErrorKind::StaleNetworkFileHandle));
            }
            if occupied != 0 {
                return Err(undo_error(ErrorKind::AlreadyExists));
            }
            let mut restored = 0;
            let mut failure = None;
            for step in &ready {
                let (before, after) = &names[step.index];
                let expected = batch.entries[step.index].stamp;
                let result = match stat(&fd, after) {
                    Ok(Some(stamp)) if stamp == expected => {
                        fs::renameat_with(&fd, after, &fd, before, RenameFlags::NOREPLACE)
                            .map_err(io::Error::from)
                    }
                    Ok(_) => Err(ErrorKind::StaleNetworkFileHandle.into()),
                    Err(error) => Err(error),
                };
                if let Err(error) = result {
                    failure = Some(error.kind());
                    break;
                }
                restored += 1;
                let identity = expected.identity;
                if let Ok(Some(current)) = stat(&fd, before) {
                    // 同一 inode 的其他硬連結也會隨更名更新 ctime。
                    if current.identity == identity {
                        for entry in &mut batch.entries {
                            if entry.stamp.identity == identity {
                                entry.stamp.changed = current.changed;
                            }
                        }
                    }
                }
            }
            let remaining = ready.len() - restored;
            if remaining == 0 {
                db.batches.remove(index);
            } else {
                let pending: HashSet<_> = ready[restored..].iter().map(|step| step.index).collect();
                let mut row = 0;
                batch.entries.retain(|_| {
                    let keep = pending.contains(&row);
                    row += 1;
                    keep
                });
            }
            store(path, &mut db)?;
            Ok((restored, remaining, failure))
        })?;
    if matches!(format, super::rename_batch::Output::Json) {
        let result = serde_json::json!({
            "restored": restored, "remaining": remaining, "error": failure.map(file_error),
        });
        writeln!(out, "{result}")
    } else if matches!(format, super::rename_batch::Output::Ui) {
        writeln!(
            out,
            "U\t{restored}\t{remaining}\t{}",
            failure.map(file_error).unwrap_or("-")
        )
    } else {
        writeln!(out, "已復原 {restored} 項，剩餘 {remaining} 項。")?;
        out.flush()?;
        failure.map_or(Ok(()), |kind| Err(undo_error(kind)))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn chained_rename_undo_identifies_names_already_restored_after_restart() -> io::Result<()> {
        let directory = tempfile::tempdir()?;
        let (path, fd, folder) = open_folder(directory.path())?;
        let mut entries = Vec::new();
        for index in 1..=3 {
            let before = format!("照片-{index}.txt");
            let after = format!("照片-{}.txt", index + 1);
            std::fs::write(path.join(&after), index.to_string())?;
            let stamp = stat(&fd, OsStr::new(&after))?.unwrap();
            entries.push(Entry {
                before: hex(OsStr::new(&before)),
                after: hex(OsStr::new(&after)),
                stamp,
            });
        }
        let batch = Batch {
            id: uuid::Uuid::new_v4().simple().to_string(),
            directory: hex(path.as_os_str()),
            folder: (&folder).into(),
            entries,
        };
        let plan = inspect(&fd, &batch)?;
        assert_eq!(plan.ready.iter().map(|step| step.index).collect::<Vec<_>>(), [0, 1, 2]);
        assert_eq!((plan.occupied, plan.changed), (0, 0));
        std::fs::rename(path.join("照片-2.txt"), path.join("照片-1.txt"))?;
        std::fs::rename(path.join("照片-3.txt"), path.join("照片-2.txt"))?;
        let reopened = inspect(&fd, &batch)?;
        assert_eq!(reopened.ready, [RenameStep { index: 2, requires: None }]);
        assert_eq!((reopened.occupied, reopened.changed), (0, 0));
        std::fs::write(path.join("照片-3.txt"), "外部檔案")?;
        let blocked = inspect(&fd, &batch)?;
        assert!(blocked.ready.is_empty());
        assert_eq!((blocked.occupied, blocked.changed), (1, 0));
        Ok(())
    }
}
