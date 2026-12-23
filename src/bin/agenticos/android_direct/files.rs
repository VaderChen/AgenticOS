//! 應用程式的目錄與檔案只存在這個工作階段。APK 提供的路徑不進入主機 I/O。
use super::*;

const ENTRY_LIMIT: usize = 2048;
pub(super) const ROOT: &str = "/data/user/0";
pub(super) const DEVICE: &str = "/data/user_de/0";
const FILE_LIMIT: u64 = 16 * 1024 * 1024;
const FILE: &str = "Ljava/io/File;";
pub(super) const LINK: &str = "Ljava/nio/file/LinkOption;";
const FS: &str = "Ljava/nio/file/FileSystem;";
const PROVIDER: &str = "Ljava/nio/file/spi/FileSystemProvider;";
const SYSTEMS: &str = "Ljava/nio/file/FileSystems;";
const PATH: &str = "Ljava/nio/file/Path;";
const FILES: &str = "Ljava/nio/file/Files;";
const ATTR: &str = "Ljava/nio/file/attribute/BasicFileAttributes;";
const TIME: &str = "Ljava/nio/file/attribute/FileTime;";

pub(super) const COPY: &str = "Ljava/nio/file/StandardCopyOption;";
const AFD: &str = "Landroid/content/res/AssetFileDescriptor;";
const PFD: &str = "Landroid/os/ParcelFileDescriptor;";
const FD: &str = "Ljava/io/FileDescriptor;";
const RANDOM: &str = "Ljava/io/RandomAccessFile;";
const INPUT: &str = "Ljava/io/FileInputStream;";
const OUTPUT: &str = "Ljava/io/FileOutputStream;";
pub(super) const MAP_MODE: &str = "Ljava/nio/channels/FileChannel$MapMode;";
const CHANNEL: &str = "Ljava/nio/channels/FileChannel;";
const LOCK: &str = "Ljava/nio/channels/FileLock;";
use std::cell::RefCell;
#[derive(Default)]
pub(super) struct Content {
    pub(super) bytes: Vec<u8>,
    locks: Vec<(u32, u32, std::ops::Range<u64>)>,
    pub(super) modified: u64,
    accessed: u64,
}
pub(super) struct Stream {
    data: Rc<RefCell<Content>>,
    pos: Rc<std::cell::Cell<usize>>,
    append: bool,
    writable: bool,
    channel: u32,
}
#[derive(Clone)]
pub(super) struct Entry {
    pub(super) directory: bool,
    pub(super) cache_group: bool,
    mode: u32,
    inode: u64,
    created: u64,
    modified: u64,
    pub(super) data: Rc<RefCell<Content>>,
}

pub(super) fn handles(m: &Member) -> bool {
    matches!(
        m.owner.as_str(),
        RANDOM
            | FD
            | AFD
            | PFD
            | INPUT
            | OUTPUT
            | CHANNEL
            | LOCK
            | SYSTEMS
            | FS
            | PROVIDER
            | PATH
            | FILES
            | ATTR
            | TIME
            | "Ljava/nio/file/Paths;"
    ) && !matches!(
        m.name.as_str(),
        "getClass" | "equals" | "hashCode" | "toString"
    ) || m.owner == PATH && m.name == "toString"
        || m.owner == FILE
            && matches!(
                m.name.as_str(),
                "length" | "lastModified" | "setLastModified"
            )
}

pub(super) fn timestamp() -> Result<u64> {
    Ok(std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)?
        .as_millis() as u64)
}

fn path_of(joined: &str) -> Result<String> {
    ensure!(
        joined.len() <= 4096 && !joined.contains('\0'),
        "目錄路徑不合法"
    );
    let path = joined
        .split('/')
        .filter(|s| !s.is_empty())
        .collect::<Vec<_>>()
        .join("/");
    Ok(if joined.starts_with('/') {
        format!("/{path}")
    } else {
        path
    })
}

pub(super) const OBSERVER: &str = "Landroid/os/FileObserver;";
#[derive(Default)]
pub(super) struct Observers {
    active: std::collections::BTreeMap<u32, Rc<RefCell<Content>>>,
    queue: u32,
}
impl App {
    pub(super) fn watch_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少 FileObserver")?;
        match (m.name.as_str(), m.sig.as_str(), rest) {
            ("<init>", "(Ljava/lang/String;)V" | "(Ljava/io/File;)V", [file])
            | ("<init>", "(Ljava/lang/String;I)V" | "(Ljava/io/File;I)V", [file, _]) => {
                if *file == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少監看路徑");
                }
                let path = path_of(&self.obj(*file)?.text)?;
                self.charge(path.len())?;
                let obj = self.obj_mut(id)?;
                obj.text = path;
                obj.scalar = u64::from(rest.get(1).copied().unwrap_or(0xfff) & 0xfff);
            }
            ("startWatching", "()V", []) => {
                let Some(entry) = self.entries.get(&self.obj(id)?.text) else {
                    return Ok(0);
                };
                if !self.file_observers.active.contains_key(&id) {
                    ensure!(self.file_observers.active.len() < 256, "檔案監看數超限");
                    self.file_observers.active.insert(id, entry.data.clone());
                }
            }
            ("stopWatching", "()V", []) => {
                self.file_observers.active.remove(&id);
            }
            _ => bail!("尚未支援此 FileObserver 操作"),
        }
        Ok(0)
    }
    fn file_event(&mut self, path: &str, event: u32) -> Result<()> {
        if self.file_observers.active.is_empty() {
            return Ok(());
        }
        let exact = self.entries.get(path);
        let parent = path
            .rsplit_once('/')
            .and_then(|(p, n)| self.entries.get(p).map(|e| (e, n)));
        let mut notifications = vec![];
        for (&observer, data) in &self.file_observers.active {
            let mask = self.obj(observer)?.scalar as u32;
            if event & mask == 0 {
                continue;
            }
            if !matches!(event, 0x40 | 0x80 | 0x100 | 0x200)
                && exact.is_some_and(|e| Rc::ptr_eq(&e.data, data))
            {
                notifications.push((observer, None));
            } else if event < 0x400
                && let Some((p, n)) = parent
                && Rc::ptr_eq(&p.data, data)
            {
                notifications.push((observer, Some(n)));
            }
        }
        if event == 0x400
            && let Some(e) = exact
        {
            self.file_observers
                .active
                .retain(|_, d| !Rc::ptr_eq(d, &e.data));
        }
        for (id, name) in notifications {
            if self.file_observers.queue == 0 {
                let ty = "Landroid/os/HandlerThread;";
                let thread = self.named(ty, "")?;
                let label = self.string("FileObserver")?;
                self.handler_thread(
                    &Member::new(ty, "<init>", "(Ljava/lang/String;)V"),
                    &[thread, label],
                )?;
                self.handler_thread(&Member::new(ty, "start", "()V"), &[thread])?;
                self.file_observers.queue = self.handler_thread(
                    &Member::new(ty, "getLooper", "()Landroid/os/Looper;"),
                    &[thread],
                )?;
            }
            let name = if let Some(n) = name {
                self.string(n)?
            } else {
                0
            };
            let queue = self
                .loops
                .get_mut(&self.file_observers.queue)
                .context("缺少檔案監看佇列")?;
            queue.push(concurrent::Task::FileEvent(id, event, name), 0, false)?;
        }
        Ok(())
    }
    fn content_event(&mut self, data: &Rc<RefCell<Content>>, event: u32) -> Result<()> {
        if !self.file_observers.active.is_empty()
            && let Some(path) = self
                .entries
                .iter()
                .find_map(|(p, e)| Rc::ptr_eq(&e.data, data).then(|| p.clone()))
        {
            self.file_event(&path, event)?;
        }
        Ok(())
    }
}

impl App {
    // 先核對整棵子樹，所有檢查成功後才改名。已開啟的串流仍指向原來的內容。
    fn rename_entry(
        &mut self,
        source: &str,
        target: &str,
        replace: bool,
    ) -> Result<Option<&'static str>> {
        let Some(entry) = self.entries.get(source) else {
            return Ok(Some("Ljava/nio/file/NoSuchFileException;"));
        };
        let dir = entry.directory;
        let writable = |p: &str| self.owned_path(p);
        if !writable(source) || !writable(target) {
            return Ok(Some("Ljava/nio/file/AccessDeniedException;"));
        }
        if source == target {
            return Ok(None);
        }
        let parent = |path: &str| {
            path.rsplit_once('/')
                .and_then(|(p, _)| self.entries.get(p))
                .filter(|e| e.directory)
        };
        let (Some(old), Some(new)) = (parent(source), parent(target)) else {
            return Ok(Some("Ljava/nio/file/NoSuchFileException;"));
        };
        let prefix = format!("{source}/");
        if old.mode & 0o200 == 0 || new.mode & 0o200 == 0 || target.starts_with(&prefix) {
            return Ok(Some("Ljava/nio/file/AccessDeniedException;"));
        }
        if let Some(other) = self.entries.get(target) {
            if !replace || other.directory != dir {
                return Ok(Some("Ljava/nio/file/FileAlreadyExistsException;"));
            }
            let dest = format!("{target}/");
            if dir && self.entries.keys().any(|p| p.starts_with(&dest)) {
                return Ok(Some("Ljava/nio/file/DirectoryNotEmptyException;"));
            }
        }
        let mut paths = vec![(source.to_owned(), target.to_owned())];
        if dir {
            for key in self.entries.keys().filter(|p| p.starts_with(&prefix)) {
                let to = format!("{target}{}", &key[source.len()..]);
                if to.len() > 4096 {
                    return Ok(Some("Ljava/nio/file/FileSystemException;"));
                }
                paths.push((key.clone(), to));
            }
        }
        self.charge(target.len().saturating_sub(source.len()) * paths.len())?;
        let now = timestamp()?;
        for (from, to) in paths {
            let entry = self.entries.remove(&from).context("移動來源遺失")?;
            self.entries.insert(to, entry);
        }
        self.changed_parent(source, now);
        self.changed_parent(target, now);
        self.file_event(source, 0x40)?;
        self.file_event(target, 0x80)?;
        self.file_event(target, 0x800)?;
        Ok(None)
    }
    pub(super) fn session_dex_file(&self, name: &str) -> Result<Option<Rc<RefCell<Content>>>> {
        let path = path_of(name)?;
        if !self.owned_path(&path) {
            return Ok(None);
        }
        Ok(self
            .entries
            .get(&path)
            .filter(|e| e.mode & 0o400 != 0 && !e.directory)
            .map(|e| e.data.clone()))
    }
    fn changed_parent(&mut self, path: &str, now: u64) {
        if let Some((parent, _)) = path.rsplit_once('/')
            && let Some(entry) = self.entries.get_mut(parent)
        {
            entry.modified = now;
        }
    }
    fn add_entry(&mut self, path: &str, directory: bool) -> Result<bool> {
        if self.entries.contains_key(path) {
            return Ok(false);
        }
        ensure!(
            self.entries.len() < ENTRY_LIMIT && path.len() <= 4096,
            "檔案過多或路徑過長"
        );
        self.charge(path.len() + 64)?;
        let now = timestamp()?;
        self.entries.insert(
            path.into(),
            Entry {
                directory,
                cache_group: false,
                mode: if directory { 0o700 } else { 0o600 },
                inode: rand::random(),
                created: now,
                modified: now,
                data: Rc::new(RefCell::new(Content {
                    modified: now,
                    accessed: now,
                    ..Default::default()
                })),
            },
        );
        self.changed_parent(path, now);
        self.file_event(path, 0x100)?;
        Ok(true)
    }
    pub(super) fn directory(&mut self, path: &str) -> Result<bool> {
        self.add_entry(path, true)
    }
    pub(super) fn os_error<T>(&mut self, op: &str, code: u32, reason: &str) -> Result<T> {
        let ty = "Landroid/system/ErrnoException;";
        let err = self.named(ty, &format!("{op} failed: {reason}"))?;
        self.capture_stack(err)?;
        self.put_instance_field(err, &Member::new(ty, "errno", "I"), code.into())?;
        self.throw(err)
    }
    pub(super) fn stat_vfs(&mut self, id: u32) -> Result<u32> {
        if id == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少檔案路徑");
        }
        let path = path_of(&self.text(id)?)?;
        if path != "/" && path != "/data" && !self.entries.contains_key(&path) {
            return self.os_error("statvfs", 2, "ENOENT");
        }
        let (total, free) = self.volume_bytes();
        let slots = ENTRY_LIMIT.saturating_sub(self.entries.len()) as u64;
        let ty = "Landroid/system/StructStatVfs;";
        let stat = self.named(ty, "")?;
        for (name, val) in [
            ("f_bsize", 4096),
            ("f_frsize", 4096),
            ("f_blocks", total / 4096),
            ("f_bfree", free / 4096),
            ("f_bavail", free / 4096),
            ("f_files", ENTRY_LIMIT as u64),
            ("f_ffree", slots),
            ("f_favail", slots),
            ("f_fsid", 1),
            ("f_flag", 0),
            ("f_namemax", 255),
        ] {
            self.put_instance_field(stat, &Member::new(ty, name, "J"), val)?;
        }
        Ok(stat)
    }
    pub(super) fn stat_private(&mut self, id: u32) -> Result<u32> {
        if id == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少檔案路徑");
        }
        let path = path_of(&self.text(id)?)?;
        let Some(entry) = self.entries.get(&path) else {
            return self.os_error("stat", 2, "ENOENT");
        };
        let uid = self.process_uid();
        let (size, modified, accessed) = if entry.directory {
            (0, entry.modified, entry.modified)
        } else {
            let data = entry.data.borrow();
            (data.bytes.len() as u64, data.modified, data.accessed)
        };
        let mode = entry.mode | if entry.directory { 0o040000 } else { 0o100000 };
        let fields = [
            ("st_dev", "J", 1),
            ("st_ino", "J", entry.inode),
            ("st_nlink", "J", 1),
            ("st_mode", "I", mode.into()),
            ("st_uid", "I", uid.into()),
            ("st_gid", "I", uid.into()),
            ("st_size", "J", size),
            ("st_blksize", "J", 4096),
            ("st_blocks", "J", size.div_ceil(512)),
            ("st_atime", "J", accessed / 1000),
            ("st_mtime", "J", modified / 1000),
            ("st_ctime", "J", entry.modified / 1000),
        ];
        let ty = "Landroid/system/StructStat;";
        let stat = self.named(ty, "")?;
        for (name, sig, value) in fields {
            self.put_instance_field(stat, &Member::new(ty, name, sig), value)?;
        }
        Ok(stat)
    }
    pub(super) fn chmod_private(&mut self, path: u32, mode: u32) -> Result<u32> {
        if path == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少檔案路徑");
        }
        let name = self.text(path)?;
        if !self.owned_path(&name) {
            return self.os_error("chmod", 1, "EPERM");
        }
        // 工作階段只存在擁有者，不對其他套件或主機變更存取權。
        if let Some(e) = self.entries.get_mut(&name) {
            e.mode = mode & 0o777;
        } else if !self.change_db_mode(&name, mode) {
            return self.os_error("chmod", 2, "ENOENT");
        }
        Ok(0)
    }
    pub(super) fn owned_path(&self, path: &str) -> bool {
        let Some(pkg) = self.package.metadata["package"].as_str() else {
            return false;
        };
        [ROOT, DEVICE]
            .iter()
            .any(|root| path.starts_with(&format!("{root}/{pkg}/")))
            && !path.split('/').any(|n| matches!(n, "." | ".."))
    }
    pub(super) fn device_storage(&self, context: u32) -> Result<bool> {
        self.has_context_flag(context, &self.services.device_storage)
    }
    pub(super) fn is_restricted(&self, context: u32) -> Result<bool> {
        self.has_context_flag(context, &self.services.restricted_contexts)
    }
    fn has_context_flag(
        &self,
        mut context: u32,
        flags: &std::collections::HashSet<u32>,
    ) -> Result<bool> {
        for _ in 0..32 {
            if context == 0 {
                return Ok(false);
            }
            if flags.contains(&context) {
                return Ok(true);
            }
            context = self.obj(context)?.base_context;
        }
        bail!("環境委派過深")
    }
    pub fn data_dir(&mut self, name: &str) -> Result<u32> {
        self.context_dir(0, name)
    }
    pub(super) fn context_dir(&mut self, context: u32, name: &str) -> Result<u32> {
        let package = self.package.metadata["package"]
            .as_str()
            .context("缺少套件名稱")?;
        ensure!(
            !package.is_empty()
                && package
                    .bytes()
                    .all(|c| c.is_ascii_alphanumeric() || b"_.".contains(&c)),
            "套件名稱不合法"
        );
        let root = if self.device_storage(context)? {
            DEVICE
        } else {
            ROOT
        };
        let dir = format!("{root}/{package}");
        self.directory(&dir)?;
        let sub = match name {
            "getDataDir" => return self.named(FILE, &dir),
            "getDatabasePath" => "databases",
            "getFilesDir" => "files",
            "getCacheDir" => "cache",
            "getCodeCacheDir" => "code_cache",
            "getNoBackupFilesDir" => "no_backup",
            _ => bail!("未知的資料目錄"),
        };
        let path = format!("{dir}/{sub}");
        self.directory(&path)?;
        self.named(FILE, &path)
    }
    pub(super) fn private_path(
        &mut self,
        context: u32,
        method: &str,
        filename: u32,
    ) -> Result<u32> {
        if filename == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少檔案名稱");
        }
        let name = self.obj(filename)?.text.clone();
        if method == "getDatabasePath" && name.starts_with('/') {
            return self.named(FILE, &path_of(&name)?);
        }
        if name.contains('/') || matches!(name.as_str(), "." | "..") {
            return self.exception(
                "Ljava/lang/IllegalArgumentException;",
                "檔案名稱不可含有路徑",
            );
        }
        let dir = self.context_dir(
            context,
            if method == "getDatabasePath" {
                method
            } else {
                "getFilesDir"
            },
        )?;
        let path = path_of(&format!("{}/{}", self.obj(dir)?.text, name))?;
        self.named(FILE, &path)
    }
    pub(super) fn context_file(&mut self, name: &str, sig: &str, args: &[u32]) -> Result<u32> {
        let (filename, mode) = match (name, sig, args) {
            ("fileList", "()[Ljava/lang/String;", [_]) => {
                let dir = self.context_dir(args[0], "getFilesDir")?;
                return self.file_api("list", &[dir]);
            }
            ("openFileInput", "(Ljava/lang/String;)Ljava/io/FileInputStream;", [_, f])
            | ("deleteFile", "(Ljava/lang/String;)Z", [_, f]) => (*f, 0),
            ("openFileOutput", "(Ljava/lang/String;I)Ljava/io/FileOutputStream;", [_, f, mode])
            | ("getDir", "(Ljava/lang/String;I)Ljava/io/File;", [_, f, mode]) => (*f, *mode),
            _ => bail!("不支援此檔案操作 {name}{sig}"),
        };
        if mode & 3 != 0
            && self.package.metadata["target_sdk"]
                .as_u64()
                .or_else(|| self.package.metadata["min_sdk"].as_u64())
                .unwrap_or(1)
                >= 24
        {
            return self.exception("Ljava/lang/SecurityException;", "不允許共用私有檔案");
        }
        if name == "getDir" {
            let leaf = if filename == 0 {
                "null".to_owned()
            } else {
                self.obj(filename)?.text.clone()
            };
            if leaf.contains('/') {
                return self.exception(
                    "Ljava/lang/IllegalArgumentException;",
                    "目錄名稱不可含有路徑",
                );
            }
            let root = self.context_dir(args[0], "getDataDir")?;
            let path = path_of(&format!("{}/app_{leaf}", self.obj(root)?.text))?;
            self.directory(&path)?;
            return self.named(FILE, &path);
        }
        let path = self.private_path(args[0], name, filename)?;
        if name == "deleteFile" {
            return self.file_api("delete", &[path]);
        }
        let write = name == "openFileOutput";
        let stream = self.named(if write { OUTPUT } else { INPUT }, "")?;
        self.open_stream(stream, path, write, mode & 0x8000 != 0)?;
        Ok(stream)
    }
    pub(super) fn filtered_files(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let [dir, filter] = *args else {
            bail!("檔案篩選參數無效")
        };
        let files = m.name == "listFiles";
        let by_name = match (files, m.sig.as_str()) {
            (true, "(Ljava/io/FileFilter;)[Ljava/io/File;") => false,
            (true, "(Ljava/io/FilenameFilter;)[Ljava/io/File;")
            | (false, "(Ljava/io/FilenameFilter;)[Ljava/lang/String;") => true,
            _ => bail!("無效的檔案篩選器原型"),
        };
        if filter == 0 {
            return self.file_api(&m.name, &[dir]);
        }
        // 先取得目錄快照，讓篩選器可在回呼中修改同工作階段的目錄。
        let source = self.file_api(if by_name { "list" } else { "listFiles" }, &[dir])?;
        if source == 0 {
            return Ok(0);
        }
        let accept = if by_name {
            Member::new(
                "Ljava/io/FilenameFilter;",
                "accept",
                "(Ljava/io/File;Ljava/lang/String;)Z",
            )
        } else {
            Member::new("Ljava/io/FileFilter;", "accept", "(Ljava/io/File;)Z")
        };
        let mut items = Vec::new();
        for value in self.obj(source)?.items.clone() {
            let accepted = if by_name {
                self.invoke(&accept, &[filter, dir, value], 0x72)?
            } else {
                self.invoke(&accept, &[filter, value], 0x72)?
            };
            if accepted != 0 {
                let item = if files && by_name {
                    let child = self.named(FILE, "")?;
                    self.file_api("<init>", &[child, dir, value])?;
                    child
                } else {
                    value
                };
                items.push(item);
            }
        }
        let array = self.array(
            if files {
                "[Ljava/io/File;"
            } else {
                "[Ljava/lang/String;"
            },
            items.len(),
        )?;
        self.obj_mut(array)?.items = items;
        Ok(array)
    }
    pub fn file_api(&mut self, name: &str, args: &[u32]) -> Result<u32> {
        let this = *args.first().context("缺少 File 物件")?;
        if name == "createTempFile" {
            let [prefix, suffix, ..] = args else {
                bail!("缺少暫存檔參數")
            };
            if *prefix == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少暫存檔前綴");
            }
            let prefix = self.text(*prefix)?;
            if prefix.encode_utf16().count() < 3 {
                return self.exception("Ljava/lang/IllegalArgumentException;", "暫存檔前綴過短");
            }
            let prefix = prefix.rsplit('/').next().unwrap_or_default();
            let suffix = if *suffix == 0 {
                ".tmp".to_owned()
            } else {
                self.text(*suffix)?
            };
            let dir = match args.get(2) {
                Some(&id) if id != 0 => id,
                _ => self.data_dir("getCacheDir")?,
            };
            let folder = self.text(dir)?;
            if !self
                .entries
                .get(&folder)
                .is_some_and(|e| e.directory && e.mode & 0o200 != 0)
                || prefix.contains('\0')
                || suffix.contains(['\0', '/'])
                || prefix.len() + suffix.len() > 235
            {
                return self.exception("Ljava/io/IOException;", "暫存檔名稱或目錄無效");
            }
            for _ in 0..32 {
                let path = format!("{folder}/{prefix}{}{suffix}", rand::random::<u64>());
                if !self.owned_path(&path) || path.len() > 4096 {
                    break;
                }
                if self.add_entry(&path, false)? {
                    return self.named(FILE, &path);
                }
            }
            return self.exception("Ljava/io/IOException;", "無法建立暫存檔");
        }
        if name == "deleteOnExit" && args.len() == 1 {
            // 工作階段終止即回收所有應用程式檔案。
            return Ok(0);
        }
        if name == "<init>" {
            if matches!(args, [_, 0] | [_, _, 0]) {
                return self.exception("Ljava/lang/NullPointerException;", "未提供檔案名稱");
            }
            let joined = match args {
                [_, id] if matches!(self.obj(*id)?.ty.as_str(), "Ljava/lang/String;") => {
                    self.obj(*id)?.text.clone()
                }
                [_, parent, id] => {
                    let dir = if *parent == 0 {
                        ""
                    } else {
                        &self.obj(*parent)?.text
                    };
                    let file = &self.obj(*id)?.text;
                    if dir.is_empty() {
                        file.clone()
                    } else {
                        format!("{dir}/{file}")
                    }
                }
                _ => bail!("不支援的檔案原型"),
            };
            let path = path_of(&joined)?;
            self.charge(path.len())?;
            self.obj_mut(this)?.text = path;
            return Ok(0);
        }
        let path = self.obj(this)?.text.clone();
        let parent = path
            .rsplit_once('/')
            .map(|(p, _)| if p.is_empty() { "/" } else { p });
        let writable = self.owned_path(&path);
        let dir = self.entries.get(&path).is_some_and(|e| e.directory);
        let file = !dir && self.entries.contains_key(&path);
        match name {
            "hashCode" if args.len() == 1 => Ok(services::string_hash(&path) ^ 1234321),
            "equals" if args.len() == 2 => Ok(self.equal(this, args[1]).into()),
            "compareTo" if args.len() == 2 => {
                if args[1] == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少檔案");
                }
                let other = self.obj(args[1])?;
                if other.ty != FILE {
                    return self.exception("Ljava/lang/ClassCastException;", "需要檔案");
                }
                Ok(path.encode_utf16().cmp(other.text.encode_utf16()) as i32 as u32)
            }
            "listFiles" | "list" if args.len() == 1 => {
                if !dir || self.entries[&path].mode & 0o400 == 0 {
                    return Ok(0);
                }
                let prefix = format!("{path}/");
                let mut names: Vec<_> = self
                    .entries
                    .keys()
                    .filter_map(|s| s.strip_prefix(&prefix))
                    .filter(|s| !s.is_empty() && !s.contains('/'))
                    .map(str::to_owned)
                    .collect();
                names.sort_unstable();
                let files = name == "listFiles";
                let id = self.array(
                    if files {
                        "[Ljava/io/File;"
                    } else {
                        "[Ljava/lang/String;"
                    },
                    names.len(),
                )?;
                for (i, base) in names.into_iter().enumerate() {
                    let value = if files {
                        self.named(FILE, &format!("{prefix}{base}"))?
                    } else {
                        self.string(&base)?
                    };
                    self.obj_mut(id)?.items[i] = value;
                }
                Ok(id)
            }
            "toPath" => self.named(PATH, &path),
            "getPath" | "toString" => self.string(&path),
            "getCanonicalFile" | "getCanonicalPath" if path.starts_with('/') => {
                // 工作階段檔案系統沒有符號連結，不能呼叫主機的 canonicalize。
                let mut parts = Vec::new();
                for part in path.split('/') {
                    match part {
                        "" | "." => (),
                        ".." => {
                            parts.pop();
                        }
                        _ => parts.push(part),
                    }
                }
                let canonical = format!("/{}", parts.join("/"));
                if name == "getCanonicalFile" {
                    self.named(FILE, &canonical)
                } else {
                    self.string(&canonical)
                }
            }
            "getAbsoluteFile" | "getAbsolutePath" => {
                let absolute = if path.starts_with('/') {
                    path
                } else {
                    format!("/{path}")
                };
                if name == "getAbsoluteFile" {
                    self.named(FILE, &absolute)
                } else {
                    self.string(&absolute)
                }
            }
            "isAbsolute" => Ok(path.starts_with('/') as u32),
            "getName" => self.string(path.rsplit('/').next().unwrap_or("")),
            "getParent" | "getParentFile" => match parent {
                Some(p) if path != "/" => self.named(
                    if name == "getParent" {
                        "Ljava/lang/String;"
                    } else {
                        FILE
                    },
                    p,
                ),
                _ => Ok(0),
            },
            "isDirectory" => Ok(dir as u32),
            "isFile" => Ok(file as u32),
            "exists" => Ok((dir || file) as u32),
            "canRead" => Ok(self
                .entries
                .get(&path)
                .is_some_and(|e| e.mode & 0o400 != 0)
                .into()),
            "canWrite" => Ok((writable
                && self.entries.get(&path).is_some_and(|e| e.mode & 0o200 != 0))
            .into()),
            "canExecute" => Ok(self
                .entries
                .get(&path)
                .is_some_and(|e| e.mode & 0o100 != 0)
                .into()),
            "setReadable" | "setWritable" | "setExecutable" | "setReadOnly" => {
                if !writable {
                    return Ok(0);
                }
                let Some(entry) = self.entries.get_mut(&path) else {
                    return Ok(0);
                };
                let mut mask = match name {
                    "setReadable" => 0o444,
                    "setExecutable" => 0o111,
                    _ => 0o222,
                };
                if name != "setReadOnly" && args.get(2) != Some(&0) {
                    mask &= 0o700
                }
                if name == "setReadOnly" || args.get(1) == Some(&0) {
                    entry.mode &= !mask
                } else {
                    entry.mode |= mask
                }
                Ok(1)
            }
            "mkdir" | "mkdirs" | "createNewFile" if !writable || dir || file => Ok(0),
            "mkdir" | "createNewFile"
                if !parent.is_some_and(|p| self.entries.get(p).is_some_and(|e| e.directory)) =>
            {
                Ok(0)
            }
            "mkdirs" => {
                let mut parts = vec![path.as_str()];
                let mut cursor = path.as_str();
                while let Some((next, _)) = cursor.rsplit_once('/') {
                    if self.entries.get(next).is_some_and(|e| e.directory) {
                        break;
                    }
                    if matches!(next, ROOT | DEVICE)
                        || self.entries.contains_key(next)
                        || parts.len() >= 64
                    {
                        return Ok(0);
                    }
                    parts.push(next);
                    cursor = next;
                }
                for dir in parts.into_iter().rev() {
                    self.directory(dir)?;
                }
                Ok(1)
            }
            "mkdir" => Ok(self.directory(&path)? as u32),
            "createNewFile" => Ok(self.add_entry(&path, false)? as u32),
            "renameTo" if args.len() == 2 => {
                if args[1] == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少目標檔案");
                }
                let dest = self.obj(args[1])?;
                ensure!(dest.ty == FILE, "需要目標檔案");
                let target = dest.text.clone();
                Ok(self.rename_entry(&path, &target, true)?.is_none().into())
            }
            "delete" => {
                let prefix = format!("{path}/");
                if !writable || self.entries.keys().any(|p| p.starts_with(&prefix)) {
                    return Ok(0);
                }
                if self.entries.contains_key(&path) {
                    self.file_event(&path, 0x200)?;
                    self.file_event(&path, 0x400)?;
                    self.entries.remove(&path);
                    self.changed_parent(&path, timestamp()?);
                    return Ok(1);
                }
                Ok(0)
            }
            _ => bail!("尚未支援此檔案操作"),
        }
    }
}

// NIO 與 java.io.File 查詢相同的工作階段檔案表。屬性物件保留查詢當下的快照。
impl App {
    pub(super) fn nio_api(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let value = match (m.owner.as_str(), m.name.as_str(), m.sig.as_str(), args) {
            (SYSTEMS, "getDefault", "()Ljava/nio/file/FileSystem;", [])
            | (PATH, "getFileSystem", "()Ljava/nio/file/FileSystem;", [_]) => {
                if self.file_system == 0 {
                    let fs = self.named(FS, "")?;
                    let provider = self.named(PROVIDER, "file")?;
                    self.obj_mut(fs)?.listener = provider;
                    self.file_system = fs;
                }
                self.file_system
            }
            (PROVIDER, "getFileSystem", "(Ljava/net/URI;)Ljava/nio/file/FileSystem;", [_, id])
            | (SYSTEMS, "getFileSystem", "(Ljava/net/URI;)Ljava/nio/file/FileSystem;", [id])
            | (PROVIDER, "getPath", "(Ljava/net/URI;)Ljava/nio/file/Path;", [_, id])
            | ("Ljava/nio/file/Paths;", "get", "(Ljava/net/URI;)Ljava/nio/file/Path;", [id]) => {
                if *id == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少檔案 URI");
                }
                let Some(s) = uri::private_file_uri(&self.obj(*id)?.text) else {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "非本機檔案 URI");
                };
                if m.name == "getFileSystem" {
                    if s != "/" {
                        return self
                            .exception("Ljava/lang/IllegalArgumentException;", "檔案系統限根目錄");
                    }
                    return self.nio_api(
                        &Member::new(SYSTEMS, "getDefault", "()Ljava/nio/file/FileSystem;"),
                        &[],
                    );
                }
                if s.as_bytes().contains(&0) {
                    return self
                        .exception("Ljava/nio/file/InvalidPathException;", "路徑含有空字元");
                }
                self.named(PATH, &path_of(&s)?)?
            }
            (FS, "provider", "()Ljava/nio/file/spi/FileSystemProvider;", [fs]) => {
                self.obj(*fs)?.listener
            }
            (FS, "isOpen", "()Z", [_]) => 1,
            (FS, "isReadOnly", "()Z", [_]) => 0,
            (FS, "getSeparator", "()Ljava/lang/String;", [_]) => self.string("/")?,
            (FS, "close", "()V", [_]) => {
                return self.exception(
                    "Ljava/lang/UnsupportedOperationException;",
                    "無法關閉預設檔案系統",
                );
            }
            (PROVIDER, "getScheme", "()Ljava/lang/String;", [_]) => self.string("file")?,
            (
                PROVIDER,
                "readAttributes",
                "(Ljava/nio/file/Path;Ljava/lang/Class;[Ljava/nio/file/LinkOption;)Ljava/nio/file/attribute/BasicFileAttributes;",
                [_, ..],
            ) => return self.nio_api(&Member::new(FILES, &m.name, &m.sig), &args[1..]),
            (
                PROVIDER,
                "move",
                "(Ljava/nio/file/Path;Ljava/nio/file/Path;[Ljava/nio/file/CopyOption;)V",
                [_, src, dst, opts],
            ) => {
                self.nio_api(&Member::new(FILES,"move","(Ljava/nio/file/Path;Ljava/nio/file/Path;[Ljava/nio/file/CopyOption;)Ljava/nio/file/Path;"),&[*src,*dst,*opts])?;
                0
            }
            (
                FS,
                "getPath",
                "(Ljava/lang/String;[Ljava/lang/String;)Ljava/nio/file/Path;",
                [_, first, more],
            )
            | (
                "Ljava/nio/file/Paths;",
                "get",
                "(Ljava/lang/String;[Ljava/lang/String;)Ljava/nio/file/Path;",
                [first, more],
            ) => {
                if *first == 0 || *more == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少路徑");
                }
                let mut joined = self.obj(*first)?.text.clone();
                for &part in &self.obj(*more)?.items {
                    if part == 0 {
                        return self.exception("Ljava/lang/NullPointerException;", "缺少路徑片段");
                    }
                    let s = &self.obj(part)?.text;
                    if !s.is_empty() {
                        if !joined.is_empty() {
                            joined.push('/');
                        }
                        ensure!(joined.len() + s.len() <= 4096, "路徑過長");
                        joined.push_str(s);
                    }
                }
                if joined.contains('\0') {
                    return self
                        .exception("Ljava/nio/file/InvalidPathException;", "路徑含有空字元");
                }
                self.named(PATH, &path_of(&joined)?)?
            }
            (PATH, "toString", "()Ljava/lang/String;", [id]) => {
                self.string(&self.obj(*id)?.text.clone())?
            }
            (PATH, "toFile", "()Ljava/io/File;", [id]) => {
                self.named(FILE, &self.obj(*id)?.text.clone())?
            }
            (PATH, "isAbsolute", "()Z", [id]) => self.obj(*id)?.text.starts_with('/') as u32,
            (
                FILES,
                "readAttributes",
                "(Ljava/nio/file/Path;Ljava/lang/Class;[Ljava/nio/file/LinkOption;)Ljava/nio/file/attribute/BasicFileAttributes;",
                [id, ty, opts],
            ) => {
                if args.contains(&0) || self.obj(*opts)?.items.contains(&0) {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少檔案屬性參數");
                }
                ensure!(self.obj(*ty)?.text == ATTR, "尚未支援此檔案屬性");
                for &opt in &self.obj(*opts)?.items {
                    ensure!(
                        self.obj(opt)?.ty == LINK && self.obj(opt)?.text == "NOFOLLOW_LINKS",
                        "未知的連結選項"
                    );
                }
                let path = self.obj(*id)?.text.clone();
                let Some(entry) = self.entries.get(&path).cloned() else {
                    return self.exception("Ljava/nio/file/NoSuchFileException;", &path);
                };
                let attr = self.named(ATTR, "")?;
                self.obj_mut(attr)?.scalar = entry.directory as u64;
                let contents = entry.data.borrow();
                self.obj_mut(attr)?.id = contents.bytes.len() as u32;
                for millis in [
                    entry.created,
                    entry.modified.max(contents.modified),
                    contents.accessed,
                ] {
                    let time = self.named(TIME, "")?;
                    self.obj_mut(time)?.scalar = millis;
                    self.obj_mut(attr)?.items.push(time);
                }
                attr
            }
            (ATTR, kind, "()Z", [id]) => match kind {
                "isDirectory" => self.obj(*id)?.scalar as u32,
                "isRegularFile" => (self.obj(*id)?.scalar == 0) as u32,
                "isSymbolicLink" | "isOther" => 0,
                _ => bail!("未知檔案類型查詢"),
            },
            (ATTR, "size", "()J", [id]) => self.obj(*id)?.id,
            (FILE, "lastModified", "()J", [id]) => {
                return Ok(self.entries.get(&self.obj(*id)?.text).map_or(0, |e| {
                    if e.directory {
                        e.modified
                    } else {
                        e.data.borrow().modified
                    }
                }));
            }
            (FILE, "setLastModified", "(J)Z", [id, _, _]) => {
                let value = api::pair(args, 1)?;
                if (value as i64) < 0 {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "時間不可為負");
                }
                let path = self.obj(*id)?.text.clone();
                let Some(e) = self.entries.get_mut(&path) else {
                    return Ok(0);
                };
                if e.directory {
                    e.modified = value;
                } else {
                    e.data.borrow_mut().modified = value;
                }
                1
            }
            (FILE, "length", "()J", [id]) => self
                .entries
                .get(&self.obj(*id)?.text)
                .map_or(0, |e| e.data.borrow().bytes.len() as u32),
            (FD, "valid", "()Z", [id]) => {
                self.streams.contains_key(&self.obj(*id)?.listener) as u32
            }
            (FD, "sync", "()V", [id]) => {
                // 所有寫入已直接反映在工作階段記憶體。沒有主機描述符或持久儲存裝置。
                if !self.streams.contains_key(&self.obj(*id)?.listener) {
                    return self.exception("Ljava/io/SyncFailedException;", "檔案已關閉");
                }
                0
            }
            (
                FILES,
                "move",
                "(Ljava/nio/file/Path;Ljava/nio/file/Path;[Ljava/nio/file/CopyOption;)Ljava/nio/file/Path;",
                [src, dst, options],
            ) => {
                let mut replace = false;
                for &option in &self.obj(*options)?.items {
                    let o = self.obj(option)?;
                    ensure!(o.ty == COPY, "未知的檔案移動選項");
                    match o.text.as_str() {
                        "REPLACE_EXISTING" => replace = true,
                        "ATOMIC_MOVE" => (),
                        _ => {
                            return self.exception(
                                "Ljava/lang/UnsupportedOperationException;",
                                "不支援此移動選項",
                            );
                        }
                    }
                }
                let source = self.obj(*src)?.text.clone();
                let target = self.obj(*dst)?.text.clone();
                if let Some(error) = self.rename_entry(&source, &target, replace)? {
                    let path = if self.entries.contains_key(&source) {
                        &target
                    } else {
                        &source
                    };
                    return self.exception(error, path);
                }
                *dst
            }
            (AFD, name, sig, [id]) => {
                let pfd = self.obj(*id)?.listener;
                match (name, sig) {
                    ("getStartOffset", "()J") => return Ok(0),
                    ("getLength" | "getDeclaredLength", "()J") => return Ok(self.obj(*id)?.scalar),
                    ("getParcelFileDescriptor", "()Landroid/os/ParcelFileDescriptor;") => pfd,
                    ("getFileDescriptor", "()Ljava/io/FileDescriptor;") | ("close", "()V") => {
                        return self.stream_api(&Member::new(PFD, name, sig), &[pfd]);
                    }
                    ("createInputStream", "()Ljava/io/FileInputStream;") => {
                        if !self.streams.contains_key(&pfd) {
                            return self.exception("Ljava/io/IOException;", "資產描述符已關閉");
                        }
                        let stream = self.named(INPUT, "")?;
                        self.obj_mut(stream)?.base_context = pfd;
                        stream
                    }
                    ("createOutputStream", "()Ljava/io/FileOutputStream;") => {
                        return self.exception("Ljava/io/IOException;", "唯讀資產");
                    }
                    ("getExtras", "()Landroid/os/Bundle;") => 0,
                    _ => bail!("未支援此資產描述符操作"),
                }
            }
            (PFD, "open", "(Ljava/io/File;I)Landroid/os/ParcelFileDescriptor;", [file, mode]) => {
                if *mode != 0x10000000 {
                    return self.exception("Ljava/io/FileNotFoundException;", "僅提供唯讀描述符");
                }
                let id = self.named(PFD, "")?;
                self.open_stream(id, *file, false, false)?;
                id
            }
            (
                PFD,
                "dup",
                "(Ljava/io/FileDescriptor;)Landroid/os/ParcelFileDescriptor;"
                | "()Landroid/os/ParcelFileDescriptor;",
                [fd],
            ) => {
                let stream = if m.sig.starts_with("()") {
                    *fd
                } else {
                    self.obj(*fd)?.listener
                };
                let Some(s) = self.streams.get(&stream) else {
                    return self.exception("Ljava/io/IOException;", "無效檔案描述符");
                };
                if s.writable {
                    return self.exception("Ljava/io/IOException;", "不可複製有寫入權限的描述符");
                }
                self.read_handle(s.data.clone(), s.pos.clone())?
            }
            (PFD | RANDOM | INPUT | OUTPUT | CHANNEL | LOCK, _, _, _) => {
                return self.stream_api(m, args);
            }
            (ATTR, "fileKey", "()Ljava/lang/Object;", [_]) => 0,
            (ATTR, kind, "()Ljava/nio/file/attribute/FileTime;", [id]) => {
                let i = match kind {
                    "creationTime" => 0,
                    "lastModifiedTime" => 1,
                    "lastAccessTime" => 2,
                    _ => bail!("未知檔案時間查詢"),
                };
                *self.obj(*id)?.items.get(i).context("缺少檔案時間")?
            }
            (TIME, "toMillis", "()J", [id]) => return Ok(self.obj(*id)?.scalar),
            _ => bail!("尚未支援此檔案操作"),
        };
        Ok(value.into())
    }
}

// 檔名指向內容，串流保留開啟當下的內容。刪除後同名重建不會接管先前的串流。
impl App {
    pub(super) fn atomic_file(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少 AtomicFile")?;
        if let ("<init>", "(Ljava/io/File;)V", [file]) = (m.name.as_str(), m.sig.as_str(), rest) {
            if *file == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少原始檔案");
            }
            ensure!(self.is_type(*file, FILE)?, "原始檔案型別不符");
            self.obj_mut(id)?.listener = *file;
            return Ok(0);
        }
        let file = self.obj(id)?.listener;
        let path = path_of(&self.obj(file)?.text)?;
        let temp = format!("{path}.new");
        match (m.name.as_str(), m.sig.as_str(), rest) {
            ("getBaseFile", "()Ljava/io/File;", []) => Ok(file),
            ("toString", "()Ljava/lang/String;", []) => self.string(&format!("AtomicFile[{path}]")),
            ("openRead", "()Ljava/io/FileInputStream;", []) | ("readFully", "()[B", []) => {
                let stream = self.named(INPUT, "")?;
                self.open_stream(stream, file, false, false)?;
                if m.name == "openRead" {
                    return Ok(stream);
                }
                let data = self.streams[&stream].data.clone();
                self.stream_api(&Member::new(INPUT, "close", "()V"), &[stream])?;
                let bytes = data.borrow();
                let result = self.array("[B", bytes.bytes.len())?;
                self.obj_mut(result)?.bytes.copy_from_slice(&bytes.bytes);
                Ok(result)
            }
            ("startWrite", "()Ljava/io/FileOutputStream;", []) => {
                if !self.owned_path(&path) || path.split('/').any(|s| matches!(s, "." | "..")) {
                    return self.exception("Ljava/io/FileNotFoundException;", "不可寫入此路徑");
                }
                if self.obj(id)?.id != 0
                    || self.entries.get(&temp).is_some_and(|entry| {
                        self.streams
                            .values()
                            .any(|s| s.writable && Rc::ptr_eq(&entry.data, &s.data))
                    })
                {
                    return self.exception("Ljava/io/IOException;", "檔案正在寫入");
                }
                if let Some((parent, _)) = path.rsplit_once('/')
                    && !self.entries.contains_key(parent)
                {
                    let dir = self.named(FILE, parent)?;
                    self.file_api("mkdirs", &[dir])?;
                }
                let tmp = self.named(FILE, &temp)?;
                let stream = self.named(OUTPUT, "")?;
                self.open_stream(stream, tmp, true, false)?;
                self.obj_mut(id)?.id = stream;
                Ok(stream)
            }
            ("finishWrite" | "failWrite", "(Ljava/io/FileOutputStream;)V", [stream]) => {
                if *stream == 0 {
                    return Ok(0);
                }
                if self.obj(id)?.id != *stream {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "串流與原子寫入不符");
                }
                let same = self
                    .streams
                    .get(stream)
                    .zip(self.entries.get(&temp))
                    .is_some_and(|(s, e)| Rc::ptr_eq(&s.data, &e.data));
                self.stream_api(&Member::new(OUTPUT, "close", "()V"), &[*stream])?;
                self.obj_mut(id)?.id = 0;
                if !same {
                    return self.exception("Ljava/io/IOException;", "暫存檔已更換或關閉");
                }
                if m.name == "finishWrite" {
                    if self.rename_entry(&temp, &path, true)?.is_some() {
                        return self.exception("Ljava/io/IOException;", "無法提交原子寫入");
                    }
                } else {
                    let tmp = self.named(FILE, &temp)?;
                    self.file_api("delete", &[tmp])?;
                }
                Ok(0)
            }
            ("delete", "()V", []) => {
                let tmp = self.named(FILE, &temp)?;
                self.file_api("delete", &[tmp])?;
                self.file_api("delete", &[file])?;
                Ok(0)
            }
            _ => bail!("尚未支援 AtomicFile 操作 {}", m.name),
        }
    }
    pub(super) fn open_stream(
        &mut self,
        id: u32,
        path: u32,
        writable: bool,
        append: bool,
    ) -> Result<u64> {
        if path == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少檔案");
        }
        let path = path_of(&self.obj(path)?.text)?;
        if writable {
            if !self.owned_path(&path)
                || path.split('/').any(|s| matches!(s, "." | ".."))
                || !path
                    .rsplit_once('/')
                    .is_some_and(|(p, _)| self.entries.get(p).is_some_and(|e| e.directory))
            {
                return self.exception("Ljava/io/FileNotFoundException;", "不可寫入此路徑");
            }
            self.add_entry(&path, false)?;
        }
        let Some(entry) = self.entries.get(&path).filter(|e| !e.directory) else {
            return self.exception("Ljava/io/FileNotFoundException;", &path);
        };
        if (writable && entry.mode & 0o200 == 0)
            || ((!writable || self.obj(id)?.ty == RANDOM) && entry.mode & 0o400 == 0)
        {
            return self.exception("Ljava/io/FileNotFoundException;", "工作階段檔案權限不足");
        }
        let data = entry.data.clone();
        if writable && !append && self.obj(id)?.ty != RANDOM {
            let mut content = data.borrow_mut();
            content.bytes.clear();
            content.modified = timestamp()?;
        }
        ensure!(
            self.streams.len() < 512 && !self.streams.contains_key(&id),
            "開啟的串流過多或重複開啟"
        );
        self.file_event(&path, 0x20)?;
        let channel = self.named(CHANNEL, "")?;
        self.obj_mut(channel)?.listener = id;
        self.obj_mut(id)?.listener = channel;
        let pos = if append { data.borrow().bytes.len() } else { 0 };
        self.streams.insert(
            id,
            Stream {
                data,
                pos: Rc::new(std::cell::Cell::new(pos)),
                append,
                writable,
                channel,
            },
        );
        Ok(0)
    }
    // 描述符只參照本 App 的串流。dup 共用讀取位置，兩個代號各自關閉。
    // 資產描述符只涵蓋該項目的唯讀快照，起點為零，不公開 APK 其他位元組。
    pub(super) fn asset_handle(&mut self, bytes: Vec<u8>) -> Result<u32> {
        let size = bytes.len();
        let pfd = self.read_handle(
            Rc::new(RefCell::new(Content {
                bytes,
                ..Default::default()
            })),
            Rc::new(std::cell::Cell::new(0)),
        )?;
        let id = self.named(AFD, "")?;
        let obj = self.obj_mut(id)?;
        obj.listener = pfd;
        obj.scalar = size as u64;
        Ok(id)
    }
    fn read_handle(
        &mut self,
        data: Rc<RefCell<Content>>,
        pos: Rc<std::cell::Cell<usize>>,
    ) -> Result<u32> {
        ensure!(self.streams.len() < 512, "開啟的串流過多");
        let id = self.named(PFD, "")?;
        let channel = self.named(CHANNEL, "")?;
        self.obj_mut(id)?.listener = channel;
        self.obj_mut(channel)?.listener = id;
        self.streams.insert(
            id,
            Stream {
                data,
                pos,
                writable: false,
                append: false,
                channel,
            },
        );
        Ok(id)
    }
    pub(super) fn transfer_file(&mut self, id: u32, to: &mut App) -> Result<u32> {
        if id == 0 {
            return Ok(0);
        }
        ensure!(self.obj(id)?.ty == PFD, "提供者傳回無效描述符");
        let s = self.streams.get(&id).context("檔案已關閉")?;
        ensure!(!s.writable, "僅支援唯讀描述符");
        // 跨工作階段只複製有上限的快照，避免分享來源的檔案鎖、路徑或寫入權限。
        let pos = s.pos.get();
        let data = {
            let file = s.data.borrow();
            ensure!(file.bytes.len() as u64 <= FILE_LIMIT, "提供者檔案過大");
            to.charge(file.bytes.len())?;
            Rc::new(RefCell::new(Content {
                bytes: file.bytes.clone(),
                ..Default::default()
            }))
        };
        self.stream_api(&Member::new(PFD, "close", "()V"), &[id])?;
        to.read_handle(data, Rc::new(std::cell::Cell::new(pos)))
    }
    pub(super) fn descriptor_bytes(&self, fd: u32, limit: usize) -> Result<Option<Vec<u8>>> {
        if fd == 0 {
            return Ok(None);
        }
        let descriptor = self.obj(fd)?;
        let source = descriptor.listener;
        let Some(open) = self.streams.get(&source) else {
            return Ok(None);
        };
        if descriptor.ty != FD || self.obj(source)?.id != fd || self.obj(source)?.ty == OUTPUT {
            return Ok(None);
        }
        let content = open.data.borrow();
        let Some(bytes) = content.bytes.get(usize::try_from(open.pos.get())?..) else {
            return Ok(None);
        };
        ensure!(bytes.len() <= limit, "描述符資料量超限");
        Ok(Some(bytes.to_vec()))
    }
    fn stream_api(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, tail) = args.split_first().context("缺少串流")?;
        if m.owner == INPUT
            && matches!(
                (m.name.as_str(), m.sig.as_str()),
                ("markSupported", "()Z") | ("mark", "(I)V") | ("reset", "()V")
            )
        {
            let base = Member::new("Ljava/io/InputStream;", &m.name, &m.sig);
            return self.api(&base, args).map(u64::from);
        }
        let (owner, name, sig) = (m.owner.as_str(), m.name.as_str(), m.sig.as_str());
        if name == "<init>" {
            return match (owner, sig, tail) {
                (INPUT, "(Ljava/io/FileDescriptor;)V", [fd]) => {
                    if *fd == 0 {
                        return self
                            .exception("Ljava/lang/NullPointerException;", "缺少檔案描述符");
                    }
                    let descriptor = self.obj(*fd)?;
                    let source = descriptor.listener;
                    if descriptor.ty != FD
                        || !self.streams.contains_key(&source)
                        || self.obj(source)?.id != *fd
                    {
                        return self.exception("Ljava/io/IOException;", "無效檔案描述符");
                    }
                    if self.obj(source)?.ty == OUTPUT {
                        return self.exception("Ljava/io/IOException;", "描述符無法讀取");
                    }
                    self.obj_mut(id)?.base_context = source;
                    Ok(0)
                }
                (INPUT | OUTPUT, "(Ljava/io/File;)V" | "(Ljava/lang/String;)V", [path]) => {
                    self.open_stream(id, *path, owner == OUTPUT, false)
                }
                (OUTPUT, "(Ljava/io/File;Z)V" | "(Ljava/lang/String;Z)V", [path, append]) => {
                    self.open_stream(id, *path, true, *append != 0)
                }
                (
                    RANDOM,
                    "(Ljava/io/File;Ljava/lang/String;)V"
                    | "(Ljava/lang/String;Ljava/lang/String;)V",
                    [path, mode],
                ) => {
                    let write = match self.obj(*mode)?.text.as_str() {
                        "r" => false,
                        "rw" => true,
                        "rws" | "rwd" => {
                            return self
                                .exception("Ljava/io/IOException;", "記憶體檔案不提供持久同步");
                        }
                        _ => {
                            return self.exception(
                                "Ljava/lang/IllegalArgumentException;",
                                "未知的開檔模式",
                            );
                        }
                    };
                    self.open_stream(id, *path, write, false)
                }
                _ => bail!("尚未支援此串流建構子"),
            };
        }
        let id = if owner == INPUT && self.obj(id)?.base_context != 0 {
            self.obj(id)?.base_context
        } else {
            id
        };
        let channel = if owner == CHANNEL {
            id
        } else {
            self.obj(id)?.listener
        };
        let stream = if owner == CHANNEL || owner == LOCK {
            self.obj(channel)?.listener
        } else {
            id
        };
        if owner == LOCK {
            let valid = self
                .streams
                .get(&stream)
                .is_some_and(|s| s.data.borrow().locks.iter().any(|(key, _, _)| *key == id));
            return match (name, sig) {
                ("isValid", "()Z") => Ok(valid.into()),
                ("isShared", "()Z") => Ok(self.obj(id)?.id.into()),
                ("position", "()J") => Ok(self.obj(id)?.scalar),
                ("size", "()J") => api::pair(&self.obj(id)?.items, 0),
                ("overlaps", "(JJ)Z") => {
                    let start = api::pair(tail, 0)?;
                    let len = api::pair(tail, 2)?;
                    let own = self.obj(id)?.scalar;
                    let size = api::pair(&self.obj(id)?.items, 0)?;
                    Ok((start < own + size && own < start.saturating_add(len)).into())
                }
                ("channel", "()Ljava/nio/channels/FileChannel;") => Ok(channel.into()),
                ("close" | "release", "()V") => {
                    if valid {
                        self.streams[&stream]
                            .data
                            .borrow_mut()
                            .locks
                            .retain(|(key, _, _)| *key != id);
                    }
                    Ok(0)
                }
                _ => bail!("尚未支援此檔案鎖操作"),
            };
        }
        match (owner, name, sig) {
            (INPUT | OUTPUT | RANDOM, "getChannel", "()Ljava/nio/channels/FileChannel;") => {
                return Ok(channel.into());
            }
            (PFD, "getStatSize", "()J") => {
                return Ok(self
                    .streams
                    .get(&id)
                    .map_or(u64::MAX, |s| s.data.borrow().bytes.len() as u64));
            }
            (PFD, "getFileDescriptor", "()Ljava/io/FileDescriptor;")
            | (RANDOM | INPUT | OUTPUT, "getFD", "()Ljava/io/FileDescriptor;") => {
                if self.obj(id)?.id == 0 {
                    let fd = self.named(FD, "")?;
                    self.obj_mut(fd)?.listener = id;
                    self.obj_mut(id)?.id = fd;
                }
                return Ok(self.obj(id)?.id.into());
            }
            (CHANNEL, "isOpen", "()Z") => return Ok(self.streams.contains_key(&stream).into()),
            (_, "close", "()V") => {
                if let Some(state) = self.streams.remove(&stream) {
                    let mut file = state.data.borrow_mut();
                    file.locks.retain(|(_, owner, _)| *owner != channel);
                    drop(file);
                    self.content_event(&state.data, if state.writable { 8 } else { 16 })?;
                }
                return Ok(0);
            }
            _ => (),
        }
        let Some(s) = self.streams.get(&stream) else {
            return self.exception(
                if owner == CHANNEL {
                    "Ljava/nio/channels/ClosedChannelException;"
                } else {
                    "Ljava/io/IOException;"
                },
                "檔案串流已關閉",
            );
        };
        ensure!(channel == s.channel, "串流與通道不符");
        let pos = s.pos.get();
        let data = s.data.clone();
        if (owner, name, sig)
            == (
                CHANNEL,
                "map",
                "(Ljava/nio/channels/FileChannel$MapMode;JJ)Ljava/nio/MappedByteBuffer;",
            )
        {
            let mode = *tail.first().context("缺少映射模式")?;
            if mode == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少映射模式");
            }
            let mode = self.obj(mode)?;
            ensure!(mode.ty == MAP_MODE, "檔案映射模式型別不符");
            let (readonly, private) = match mode.text.as_str() {
                "READ_ONLY" => (true, false),
                "READ_WRITE" => (false, false),
                "PRIVATE" => (false, true),
                _ => bail!("無效的檔案映射模式"),
            };
            let start = api::pair(tail, 1)?;
            let size = api::pair(tail, 3)?;
            if (start as i64) < 0 || (size as i64) < 0 || size > i32::MAX as u64 {
                return self.exception("Ljava/lang/IllegalArgumentException;", "檔案映射範圍無效");
            }
            if self.obj(stream)?.ty == OUTPUT {
                return self.exception(
                    "Ljava/nio/channels/NonReadableChannelException;",
                    "通道不可讀",
                );
            }
            if !readonly && !s.writable {
                return self.exception(
                    "Ljava/nio/channels/NonWritableChannelException;",
                    "通道不可寫",
                );
            }
            let end = start.saturating_add(size);
            if end > FILE_LIMIT {
                return self.exception("Ljava/io/IOException;", "超出單檔容量上限");
            }
            let old = data.borrow().bytes.len();
            if end > old as u64 {
                if !s.writable {
                    return self.exception("Ljava/io/IOException;", "唯讀通道無法擴充檔案");
                }
                self.charge(end as usize - old)?;
                let mut file = data.borrow_mut();
                file.bytes.resize(end as usize, 0);
                file.modified = timestamp()?;
            }
            // 映射共享內容而非路徑。關閉通道、重新建立同名檔案均不改變舊映射。
            let (base, content) = if private {
                self.charge(size as usize + size_of::<Content>())?;
                let bytes = data.borrow().bytes[start as usize..end as usize].to_vec();
                (
                    0,
                    Rc::new(RefCell::new(Content {
                        bytes,
                        ..Default::default()
                    })),
                )
            } else {
                (start as usize, data)
            };
            return self
                .mapped_buffer(content, base, size as usize, readonly)
                .map(u64::from);
        }
        let mut f = data.borrow_mut();
        match (owner, name, sig) {
            (RANDOM, "length", "()J") | (CHANNEL, "size", "()J") => return Ok(f.bytes.len() as u64),
            (RANDOM, "seek" | "setLength", "(J)V") => {
                let n = api::pair(tail, 0)?;
                if n > FILE_LIMIT {
                    return self.exception("Ljava/io/IOException;", "超出單檔容量上限");
                }
                let n = n as usize;
                let position = if name == "setLength" {
                    if !s.writable {
                        return self.exception("Ljava/io/IOException;", "唯讀檔案");
                    }
                    self.charge(n.saturating_sub(f.bytes.len()))?;
                    f.bytes.resize(n, 0);
                    f.modified = timestamp()?;
                    pos.min(n)
                } else {
                    n
                };
                self.streams
                    .get_mut(&id)
                    .context("檔案已關閉")?
                    .pos
                    .set(position);
                return Ok(0);
            }
            (RANDOM, "skipBytes", "(I)I") => {
                let limit = (*tail.first().context("缺少略過長度")? as i32).max(0) as usize;
                let skipped = limit.min(f.bytes.len().saturating_sub(pos));
                self.streams
                    .get_mut(&stream)
                    .context("串流已關閉")?
                    .pos
                    .set(pos + skipped);
                return Ok(skipped as u64);
            }
            (RANDOM, "readLine", "()Ljava/lang/String;") => {
                if pos >= f.bytes.len() {
                    return Ok(0);
                }
                let end = f.bytes[pos..]
                    .iter()
                    .position(|b| matches!(*b, 10 | 13))
                    .map_or(f.bytes.len(), |n| pos + n);
                let next = if f.bytes.get(end..end + 2) == Some(&[13, 10]) {
                    end + 2
                } else {
                    (end + 1).min(f.bytes.len())
                };
                let text: String = f.bytes[pos..end].iter().map(|&b| char::from(b)).collect();
                f.accessed = timestamp()?;
                self.streams
                    .get_mut(&stream)
                    .context("串流已關閉")?
                    .pos
                    .set(next);
                return self.string(&text).map(u64::from);
            }
            (RANDOM, "getFilePointer", "()J") | (CHANNEL, "position", "()J") => {
                return Ok(pos as u64);
            }
            (
                CHANNEL,
                "lock" | "tryLock",
                "()Ljava/nio/channels/FileLock;" | "(JJZ)Ljava/nio/channels/FileLock;",
            ) => {
                let (position, size, shared) = match tail {
                    [] => (0, i64::MAX as u64, false),
                    [_, _, _, _, share] => (api::pair(tail, 0)?, api::pair(tail, 2)?, *share != 0),
                    _ => bail!("檔案鎖參數錯誤"),
                };
                let Some(end) = position.checked_add(size).filter(|n| *n <= i64::MAX as u64) else {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "檔案鎖範圍無效");
                };
                if !shared && !s.writable {
                    return self.exception(
                        "Ljava/nio/channels/NonWritableChannelException;",
                        "唯讀通道",
                    );
                }
                if shared && self.obj(stream)?.ty == OUTPUT {
                    return self.exception(
                        "Ljava/nio/channels/NonReadableChannelException;",
                        "唯寫通道",
                    );
                }
                if f.locks
                    .iter()
                    .any(|(_, _, r)| r.start < end && position < r.end)
                {
                    return self.exception(
                        "Ljava/nio/channels/OverlappingFileLockException;",
                        "工作階段內已有重疊鎖",
                    );
                }
                self.charge(48)?;
                let lock = self.named(LOCK, "")?;
                let obj = self.obj_mut(lock)?;
                obj.listener = channel;
                obj.scalar = position;
                obj.id = shared.into();
                obj.items = vec![size as u32, (size >> 32) as u32];
                f.locks.push((lock, channel, position..end));
                return Ok(lock.into());
            }
            (OUTPUT, "flush", "()V") => return Ok(0),
            (INPUT, "available", "()I") => return Ok(f.bytes.len().saturating_sub(pos) as u64),
            _ => (),
        }
        let (array, start, len) = match (owner, name, sig, tail) {
            (INPUT | RANDOM, "read", "()I", []) | (OUTPUT | RANDOM, "write", "(I)V", [_]) => {
                (0, 0, 1)
            }
            (
                RANDOM,
                "readByte" | "readUnsignedByte" | "readBoolean",
                "()B" | "()I" | "()Z",
                [],
            )
            | (RANDOM, "writeByte" | "writeBoolean", "(I)V" | "(Z)V", [_]) => (0, 0, 1),
            (RANDOM, "readShort" | "readUnsignedShort" | "readChar", "()S" | "()I" | "()C", [])
            | (RANDOM, "writeShort" | "writeChar", "(I)V", [_]) => (0, 0, 2),
            (RANDOM, "readInt" | "readFloat", "()I" | "()F", [])
            | (RANDOM, "writeInt" | "writeFloat", "(I)V" | "(F)V", [_]) => (0, 0, 4),
            (RANDOM, "readLong" | "readDouble", "()J" | "()D", [])
            | (RANDOM, "writeLong" | "writeDouble", "(J)V" | "(D)V", [_, _]) => (0, 0, 8),
            (RANDOM, "readFully", "([B)V", [a])
            | (RANDOM, "readFully", "([BII)V", [a, _, _])
            | (INPUT | RANDOM, "read", "([B)I", [a])
            | (OUTPUT | RANDOM, "write", "([B)V", [a])
            | (INPUT | RANDOM, "read", "([BII)I", [a, _, _])
            | (OUTPUT | RANDOM, "write", "([BII)V", [a, _, _]) => {
                if *a == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少位元組陣列");
                }
                let array = self.obj(*a)?;
                ensure!(array.ty == "[B", "需要位元組陣列");
                let (start, len) = if tail.len() == 3 {
                    (tail[1] as usize, tail[2] as usize)
                } else {
                    (0, array.bytes.len())
                };
                if start.saturating_add(len) > array.bytes.len() {
                    return self.exception("Ljava/lang/IndexOutOfBoundsException;", "串流範圍越界");
                }
                (*a, start, len)
            }
            _ => bail!("尚未支援此檔案串流操作"),
        };
        if len == 0 {
            return Ok(0);
        }
        let (end, result) = if name.starts_with("write") {
            if !s.writable {
                return self.exception("Ljava/io/IOException;", "唯讀檔案");
            }
            let at = if s.append { f.bytes.len() } else { pos };
            let end = at + len;
            if end as u64 > FILE_LIMIT {
                return self.exception("Ljava/io/IOException;", "超出單檔容量上限");
            }
            if end > f.bytes.len() {
                self.charge(end - f.bytes.len())?;
                f.bytes.resize(end, 0);
            }
            if array == 0 {
                let value = if len == 8 {
                    api::pair(tail, 0)?
                } else {
                    u64::from(tail[0])
                };
                let value = match name {
                    "writeBoolean" => u64::from(value != 0),
                    "writeFloat" if f32::from_bits(value as u32).is_nan() => 0x7fc00000,
                    "writeDouble" if f64::from_bits(value).is_nan() => 0x7ff8000000000000,
                    _ => value,
                };
                f.bytes[at..end].copy_from_slice(&value.to_be_bytes()[8 - len..]);
            } else {
                f.bytes[at..end].copy_from_slice(&self.obj(array)?.bytes[start..start + len]);
            }
            f.modified = timestamp()?;
            (end, 0)
        } else {
            ensure!(
                owner == RANDOM || owner == INPUT && !s.writable,
                "串流方向錯誤"
            );
            if pos >= f.bytes.len() {
                if name != "read" {
                    return self.exception("Ljava/io/EOFException;", "已達檔尾");
                }
                return Ok(u32::MAX.into());
            }
            let end = (pos + len).min(f.bytes.len());
            f.accessed = timestamp()?;
            let count = if array == 0 {
                let value = f.bytes[pos..end]
                    .iter()
                    .fold(0u64, |v, &b| (v << 8) | u64::from(b));
                match name {
                    "readBoolean" => u64::from(value != 0),
                    "readByte" => value as i8 as u32 as u64,
                    "readShort" => value as i16 as u32 as u64,
                    _ => value,
                }
            } else {
                self.obj_mut(array)?.bytes[start..start + (end - pos)]
                    .copy_from_slice(&f.bytes[pos..end]);
                (end - pos) as u64
            };
            if name != "read" && end - pos != len {
                self.streams
                    .get_mut(&stream)
                    .context("串流已關閉")?
                    .pos
                    .set(end);
                return self.exception("Ljava/io/EOFException;", "未讀滿即到達檔尾");
            }
            (end, if name == "readFully" { 0 } else { count })
        };
        self.streams
            .get_mut(&stream)
            .context("串流已關閉")?
            .pos
            .set(end);
        drop(f);
        self.content_event(&data, if name.starts_with("write") { 2 } else { 1 })?;
        Ok(result)
    }
}
