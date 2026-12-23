//! 只從目前的 APK、已驗證的分割檔和工作階段私有 ZIP 取資料。對外提供的路徑不交給主機開檔。
use super::*;

#[derive(Clone)]
pub(super) enum AssetPath {
    Package(usize),
    Local(Rc<std::cell::RefCell<files::Content>>),
}
impl App {
    fn add_asset_path(&mut self, id: u32, key: u32) -> Result<u32> {
        if key == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少資產路徑");
        }
        let name = self.text(key)?;
        let paths = self.asset_paths.get(&id).context("已關閉資產管理器")?;
        if let Some(index) = paths.iter().position(|(n, _)| n == &name) {
            return Ok(index as u32 + 1);
        }
        ensure!(paths.len() < 64, "資產路徑過多");
        let path = if let Some(n) =
            (0..=self.package.splits.len()).find(|&i| self.apk_path(i).is_ok_and(|s| s == name))
        {
            AssetPath::Package(n)
        } else if let Some(file) = self.session_dex_file(&name)? {
            {
                let data = file.borrow();
                let raw = std::io::Cursor::new(data.bytes.as_slice());
                let Ok(zip) = zip::ZipArchive::new(raw) else {
                    return Ok(0);
                };
                ensure!(zip.len() <= 65536, "資產項目過多");
            }
            AssetPath::Local(file)
        } else {
            return Ok(0);
        };
        self.charge(name.len() + 64)?;
        let entries = self.asset_paths.get_mut(&id).unwrap();
        entries.push((name, path));
        Ok(entries.len() as u32)
    }
    fn asset_xml(&mut self, id: u32, cookie: u32, path: u32) -> Result<u32> {
        if path == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "未提供 XML 檔名");
        }
        let name = self.text(path)?;
        if name.split('/').any(|v| matches!(v, "" | "." | "..")) {
            return self.exception("Ljava/io/FileNotFoundException;", &name);
        }
        let paths: Vec<_> = if id == self.asset_manager {
            (0..=self.package.splits.len())
                .map(AssetPath::Package)
                .collect()
        } else {
            let Some(registered) = self.asset_paths.get(&id) else {
                return self.exception("Ljava/lang/IllegalStateException;", "資產管理器已關閉");
            };
            registered.iter().map(|(_, p)| p.clone()).collect()
        };
        for (i, source) in paths.into_iter().enumerate().rev() {
            if cookie != 0 && i + 1 != cookie as usize {
                continue;
            }
            let bytes = match source {
                AssetPath::Package(n) => {
                    let archive = self.archive_mut(n)?;
                    if archive.index_for_name(&name).is_none() {
                        continue;
                    }
                    package::read(archive, &name, 4 * 1024 * 1024)?
                }
                AssetPath::Local(file) => {
                    let data = file.borrow();
                    let raw = std::io::Cursor::new(data.bytes.as_slice());
                    let Ok(mut archive) = zip::ZipArchive::new(raw) else {
                        continue;
                    };
                    let Some(bytes) = local_bytes(&mut archive, &name, 4 * 1024 * 1024)? else {
                        continue;
                    };
                    bytes
                }
            };
            return self.open_binary_xml(bytes);
        }
        self.exception("Ljava/io/FileNotFoundException;", &name)
    }
}

fn local_bytes(
    zip: &mut zip::ZipArchive<std::io::Cursor<&[u8]>>,
    name: &str,
    limit: u64,
) -> Result<Option<Vec<u8>>> {
    use std::io::Read;
    if zip.index_for_name(name).is_none() {
        return Ok(None);
    }
    let entry = zip.by_name(name)?;
    let len = entry.size();
    ensure!(len <= limit, "壓縮檔項目過大");
    let mut bytes = Vec::with_capacity(len as usize);
    entry.take(len + 1).read_to_end(&mut bytes)?;
    ensure!(bytes.len() as u64 == len, "壓縮檔項目長度不符");
    Ok(Some(bytes))
}
const STREAM: &str = "Ljava/io/ByteArrayInputStream;";
pub(super) const ASSET_MANAGER: &str = "Landroid/content/res/AssetManager;";
pub(super) const ASSET_STREAM: &str = "Landroid/content/res/AssetManager$AssetInputStream;";
#[derive(Clone, Copy)]
pub(super) struct Asset {
    part: usize,
    index: usize,
    pub(super) len: usize,
    pub(super) stored: bool,
}
pub(super) struct AssetStream {
    asset: Asset,
    mark: u64,
    start: usize,
}
const ENTRY: &str = "Ljava/util/zip/ZipEntry;";

fn resource_name(class: Option<&str>, name: &str) -> Option<String> {
    if name.is_empty() || name.len() > 4096 || name.contains(['\0', '\\']) {
        return None;
    }
    let path = match class {
        Some(_) if name.starts_with('/') => name[1..].to_string(),
        Some(ty) => match ty
            .trim_start_matches('[')
            .strip_prefix('L')
            .and_then(|s| s.rsplit_once('/'))
        {
            Some((package, _)) => format!("{package}/{name}"),
            None => name.to_owned(),
        },
        None => name.to_string(),
    };
    (!path.split('/').any(|s| matches!(s, "" | "." | ".."))).then_some(path)
}
fn zip_index<R: std::io::Read + std::io::Seek>(
    zip: &mut zip::ZipArchive<R>,
) -> Result<Vec<(String, u64)>> {
    ensure!(zip.len() <= 65536, "壓縮檔項目過多");
    let mut entries = Vec::with_capacity(zip.len());
    let mut total = 0;
    for i in 0..zip.len() {
        let file = zip.by_index_raw(i)?;
        total += file.name().len();
        ensure!(total <= 8 * 1024 * 1024, "壓縮檔索引過大");
        entries.push((file.name().to_owned(), file.size()));
    }
    Ok(entries)
}
impl App {
    fn zip_entries(&mut self, id: u32, entries: Vec<(String, u64)>) -> Result<u32> {
        self.charge(entries.len() * 4)?;
        let list = self.named("Ljava/util/Enumeration;", "")?;
        for (path, size) in entries.into_iter().rev() {
            let entry = self.named(ENTRY, &path)?;
            let obj = self.obj_mut(entry)?;
            obj.listener = id;
            obj.scalar = size;
            self.obj_mut(list)?.items.push(entry);
        }
        Ok(list)
    }
    fn archive_mut(&mut self, n: usize) -> Result<&mut package::Archive> {
        if n == 0 {
            return Ok(&mut self.package.archive);
        }
        Ok(&mut self
            .package
            .splits
            .get_mut(n - 1)
            .context("分割檔不存在")?
            .1)
    }
    pub fn apk_path(&self, n: usize) -> Result<String> {
        let name = self.package.metadata["package"]
            .as_str()
            .context("無套件名稱")?;
        ensure!(
            !name.is_empty()
                && name
                    .bytes()
                    .all(|b| b.is_ascii_alphanumeric() || b"_.".contains(&b)),
            "無效套件名稱"
        );
        let file = if n == 0 {
            "base.apk".to_owned()
        } else {
            format!("split_{n}.apk")
        };
        Ok(format!("/data/app/{name}/{file}"))
    }
    fn input_entry(&mut self, n: usize, path: &str) -> Result<u32> {
        let data = package::read(self.archive_mut(n)?, path, 8 * 1024 * 1024)?;
        self.charge(data.len())?;
        let stream = self.named(STREAM, "")?;
        self.obj_mut(stream)?.bytes = data;
        Ok(stream)
    }
    // 檔名只在已核對的 APK 中尋找，後載入的 split 優先。同名項目只出現一次。
    pub(super) fn asset_file(&mut self, name: &str) -> Result<Option<Asset>> {
        let Some(name) = resource_name(None, name) else {
            return Ok(None);
        };
        let path = format!("assets/{name}");
        for part in (0..=self.package.splits.len()).rev() {
            let archive = self.archive_mut(part)?;
            if let Some(index) = archive.index_for_name(&path) {
                let file = archive.by_index(index)?;
                let stored = file.compression() == zip::CompressionMethod::Stored;
                ensure!(
                    file.size() <= 64 * 1024 * 1024
                        && (!stored || file.size() == file.compressed_size()),
                    "資產長度超限或不符"
                );
                return Ok(Some(Asset {
                    part,
                    index,
                    len: file.size() as usize,
                    stored,
                }));
            }
        }
        Ok(None)
    }
    // 原生助手持有資料。父程序只依 ZIP 宣告的範圍循序傳送，最後讀到 EOF 並核對 CRC。
    pub(super) fn send_asset(&mut self, asset: Asset, out: &mut impl std::io::Write) -> Result<()> {
        let mut src = self.archive_mut(asset.part)?.by_index(asset.index)?;
        let n = std::io::copy(&mut (&mut src).take(asset.len as u64), out)?;
        ensure!(
            n == asset.len as u64 && src.read(&mut [0])? == 0,
            "資產解壓長度不符"
        );
        Ok(())
    }
    fn asset_page(&mut self, id: u32, requested: usize) -> Result<()> {
        use std::io::{Seek, SeekFrom};
        let info = self.asset_streams.get(&id).context("資產串流已關閉")?;
        let a = info.asset;
        let pos = self.obj(id)?.scalar as usize;
        let end = pos.saturating_add(requested).min(a.len);
        if pos == end || (pos >= info.start && end <= info.start + self.obj(id)?.bytes.len()) {
            return Ok(());
        }
        // 已儲存的區段支援定位。快取一頁供逐位元組讀取，長讀取只載入請求的範圍。
        ensure!(a.stored, "已解壓資產的緩衝區不完整");
        let n = (a.len - pos).min(requested.max(64 * 1024));
        let mut data = std::mem::take(&mut self.obj_mut(id)?.bytes);
        if n < data.len() {
            self.allocated -= data.len() - n;
            data.truncate(n);
            data.shrink_to_fit();
        } else if n > data.len() {
            self.charge(n - data.len())?;
        }
        data.resize(n, 0);
        let mut src = self.archive_mut(a.part)?.by_index_seek(a.index)?;
        ensure!(
            src.seek(SeekFrom::Start(pos as u64))? == pos as u64,
            "資產定位失敗"
        );
        src.read_exact(&mut data)?;
        self.obj_mut(id)?.bytes = data;
        self.asset_streams.get_mut(&id).unwrap().start = pos;
        Ok(())
    }
    pub(super) fn asset_stream(&mut self, name: &str, sig: &str, args: &[u32]) -> Result<u64> {
        let id = *args.first().context("缺少資產串流")?;
        if (name, sig) == ("close", "()V") {
            if self.asset_streams.remove(&id).is_some() {
                let len = std::mem::take(&mut self.obj_mut(id)?.bytes).len();
                self.allocated -= len;
            }
            return Ok(0);
        }
        let Some(info) = self.asset_streams.get(&id) else {
            return self.exception("Ljava/io/IOException;", "資產串流已關閉");
        };
        let pos = self.obj(id)?.scalar;
        let remaining = info.asset.len as u64 - pos;
        match (name, sig) {
            ("available", "()I") => return Ok(remaining),
            ("skip", "(J)J") => {
                let n = (api::pair(args, 1)? as i64).max(0) as u64;
                let step = remaining.min(n);
                self.obj_mut(id)?.scalar += step;
                return Ok(step);
            }
            ("markSupported", "()Z") => return Ok(1),
            ("mark", "(I)V") => self.asset_streams.get_mut(&id).unwrap().mark = pos,
            ("reset", "()V") => self.obj_mut(id)?.scalar = info.mark,
            ("read", _) => return self.read_entry(name, sig, args).map(u64::from),
            _ => bail!("尚未支援此資產串流操作"),
        }
        Ok(0)
    }
    pub(super) fn asset_names(&self, name: &str, files_only: bool) -> Result<Vec<String>> {
        let prefix = if name.is_empty() {
            "assets/".to_owned()
        } else if let Some(name) = resource_name(None, name) {
            format!("assets/{name}/")
        } else {
            return Ok(vec![]);
        };
        let mut names = std::collections::BTreeSet::new();
        let mut bytes = 0;
        for archive in
            std::iter::once(&self.package.archive).chain(self.package.splits.iter().map(|(_, a)| a))
        {
            for entry in archive.file_names() {
                let Some(suffix) = entry.strip_prefix(&prefix) else {
                    continue;
                };
                if files_only && suffix.contains('/') {
                    continue;
                }
                let child = suffix.split('/').next().unwrap_or("");
                if child.is_empty()
                    || child.len() > 4096
                    || child.contains(['\0', '\\'])
                    || matches!(child, "." | "..")
                {
                    continue;
                }
                if names.insert(child) {
                    bytes += child.len();
                    ensure!(
                        names.len() <= 8192 && bytes <= 1024 * 1024,
                        "APK 資產目錄過大"
                    );
                }
            }
        }
        Ok(names.into_iter().map(str::to_owned).collect())
    }
    pub(super) fn asset_api(&mut self, name: &str, sig: &str, args: &[u32]) -> Result<u32> {
        let id = *args.first().context("缺少資產管理器")?;
        match (name, sig, args) {
            ("<init>", "()V", [_]) => {
                self.asset_paths.insert(id, vec![]);
                return Ok(0);
            }
            ("addAssetPath", "(Ljava/lang/String;)I", [_, path]) => {
                return self.add_asset_path(id, *path);
            }
            ("openXmlResourceParser", _, [_, cookie, path]) => {
                return self.asset_xml(id, *cookie, *path);
            }
            ("openXmlResourceParser", _, [_, path]) => return self.asset_xml(id, 0, *path),
            ("close", "()V", [_]) if id != self.asset_manager => {
                self.asset_paths.remove(&id);
                return Ok(0);
            }
            _ => (),
        }
        ensure!(id != 0 && id == self.asset_manager, "無效資產管理器");
        if (name, sig) == ("close", "()V") {
            self.asset_manager = 0;
            return Ok(0);
        }
        let path = *args.get(1).context("缺少資產名稱")?;
        if path == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "資產名稱為空");
        }
        let key = self.obj(path)?.text.clone();
        match (name, sig) {
            ("openFd", "(Ljava/lang/String;)Landroid/content/res/AssetFileDescriptor;") => {
                let Some(asset) = self.asset_file(&key)?.filter(|a| a.stored) else {
                    return self
                        .exception("Ljava/io/FileNotFoundException;", "資產不存在或為壓縮項目");
                };
                self.charge(asset.len)?;
                let mut bytes = Vec::with_capacity(asset.len);
                self.send_asset(asset, &mut bytes)?;
                return self.asset_handle(bytes);
            }
            ("list", "(Ljava/lang/String;)[Ljava/lang/String;") => {
                let items = self.asset_names(&key, false)?;
                let out = self.array("[Ljava/lang/String;", items.len())?;
                for (i, item) in items.iter().enumerate() {
                    let s = self.string(item)?;
                    self.obj_mut(out)?.items[i] = s;
                }
                Ok(out)
            }
            (
                "open",
                "(Ljava/lang/String;)Ljava/io/InputStream;"
                | "(Ljava/lang/String;I)Ljava/io/InputStream;",
            ) => {
                if args.get(2).is_some_and(|&mode| mode > 3) {
                    return self.exception("Ljava/lang/IllegalArgumentException;", "無效存取模式");
                }
                let Some(asset) = self.asset_file(&key)? else {
                    return self.exception("Ljava/io/FileNotFoundException;", &key);
                };
                let stream = self.named(ASSET_STREAM, "")?;
                if !asset.stored {
                    self.charge(asset.len)?;
                    let mut data = Vec::with_capacity(asset.len);
                    self.send_asset(asset, &mut data)?;
                    self.obj_mut(stream)?.bytes = data;
                }
                self.asset_streams.insert(
                    stream,
                    AssetStream {
                        asset,
                        mark: 0,
                        start: 0,
                    },
                );
                Ok(stream)
            }
            _ => bail!("尚未支援此資產操作"),
        }
    }
    pub fn class_resource(&mut self, class: Option<&str>, key: &str, stream: bool) -> Result<u32> {
        let Some(path) = resource_name(class, key) else {
            return Ok(0);
        };
        let Some(n) = std::iter::once(&self.package.archive)
            .chain(self.package.splits.iter().map(|(_, a)| a))
            .position(|a| a.index_for_name(&path).is_some())
        else {
            return Ok(0);
        };
        if stream {
            return self.input_entry(n, &path);
        }
        let file = self.apk_path(n)?;
        let mut entry = url::Url::parse("file:///")?;
        entry.set_path(&path);
        let id = self.named(
            "Ljava/net/URL;",
            &format!("jar:file:{file}!{}", entry.path()),
        )?;
        let key = self.string(&path)?;
        let url = self.obj_mut(id)?;
        url.id = n as u32;
        url.listener = key;
        Ok(id)
    }
    pub fn resource_url(&mut self, id: u32, name: &str, sig: &str) -> Result<u32> {
        let url = self.obj(id)?;
        ensure!(
            url.listener != 0 && url.text.starts_with("jar:file:"),
            "只支援套件資源 URL"
        );
        let value = match (name, sig) {
            ("openStream", "()Ljava/io/InputStream;") => {
                return self.input_entry(url.id as usize, &self.obj(url.listener)?.text.clone());
            }
            ("toExternalForm" | "toString", "()Ljava/lang/String;") => url.text.clone(),
            ("getProtocol", "()Ljava/lang/String;") => "jar".into(),
            ("getPath" | "getFile", "()Ljava/lang/String;") => url.text[4..].into(),
            _ => bail!("尚未支援此資源 URL 操作"),
        };
        self.string(&value)
    }
    pub fn zip_api(&mut self, name: &str, sig: &str, args: &[u32]) -> Result<u32> {
        let id = *args.first().context("缺少壓縮檔接收者")?;
        let arg = || args.get(1).copied().context("缺少壓縮檔參數");
        if name == "<init>" && matches!(sig, "(Ljava/lang/String;)V" | "(Ljava/io/File;)V") {
            let path = &self.obj(arg()?)?.text;
            let path = if path.starts_with('/') {
                format!(
                    "/{}",
                    path.split('/')
                        .filter(|s| !s.is_empty())
                        .collect::<Vec<_>>()
                        .join("/")
                )
            } else {
                path.clone()
            };
            let Some(n) = (0..=self.package.splits.len())
                .find(|&i| self.apk_path(i).is_ok_and(|p| p == path))
            else {
                let Some(file) = self.session_dex_file(&path)? else {
                    return self.exception("Ljava/io/FileNotFoundException;", "無法開啟壓縮檔");
                };
                {
                    let data = file.borrow();
                    let Ok(zip) = zip::ZipArchive::new(std::io::Cursor::new(data.bytes.as_slice()))
                    else {
                        return self.exception("Ljava/util/zip/ZipException;", "無效 ZIP 檔案");
                    };
                    ensure!(zip.len() <= 65536, "壓縮檔項目過多");
                }
                self.charge(64 + path.len())?;
                self.obj_mut(id)?.text = path;
                self.local_zips.insert(id, file);
                return Ok(0);
            };
            self.obj_mut(id)?.id = (n + 1) as u32;
            return Ok(0);
        }
        if (name, sig) == ("close", "()V") {
            self.obj_mut(id)?.id = 0;
            self.local_zips.remove(&id);
            return Ok(0);
        }
        if let Some(file) = self.local_zips.get(&id).cloned() {
            let data = file.borrow();
            let Ok(mut zip) = zip::ZipArchive::new(std::io::Cursor::new(data.bytes.as_slice()))
            else {
                return self.exception("Ljava/util/zip/ZipException;", "無效 ZIP 檔案");
            };
            return match (name, sig) {
                ("getName", "()Ljava/lang/String;") => self.string(&self.obj(id)?.text.clone()),
                ("size", "()I") => Ok(zip.len() as u32),
                ("entries", "()Ljava/util/Enumeration;") => {
                    self.zip_entries(id, zip_index(&mut zip)?)
                }
                ("getEntry", "(Ljava/lang/String;)Ljava/util/zip/ZipEntry;") => {
                    let Some(path) = resource_name(None, &self.obj(arg()?)?.text) else {
                        return Ok(0);
                    };
                    if zip.index_for_name(&path).is_none() {
                        return Ok(0);
                    }
                    let size = zip.by_name(&path)?.size();
                    let entry = self.named(ENTRY, &path)?;
                    self.obj_mut(entry)?.listener = id;
                    self.obj_mut(entry)?.scalar = size;
                    Ok(entry)
                }
                ("getInputStream", "(Ljava/util/zip/ZipEntry;)Ljava/io/InputStream;") => {
                    let item = self.obj(arg()?)?;
                    ensure!(
                        item.ty == ENTRY && item.listener == id,
                        "壓縮檔項目來源不符"
                    );
                    if resource_name(None, &item.text).is_none() {
                        return Ok(0);
                    }
                    let Some(bytes) = local_bytes(&mut zip, &item.text, 8 * 1024 * 1024)? else {
                        return Ok(0);
                    };
                    self.charge(bytes.len())?;
                    let stream = self.named(STREAM, "")?;
                    self.obj_mut(stream)?.bytes = bytes;
                    Ok(stream)
                }
                _ => bail!("未支援此工作階段 ZIP 操作 {name}{sig}"),
            };
        }
        let Some(n) = self.obj(id)?.id.checked_sub(1).map(|n| n as usize) else {
            return self.exception("Ljava/lang/IllegalStateException;", "壓縮檔已關閉");
        };
        match (name, sig) {
            ("getEntry", "(Ljava/lang/String;)Ljava/util/zip/ZipEntry;") => {
                let Some(path) = resource_name(None, &self.obj(arg()?)?.text) else {
                    return Ok(0);
                };
                let archive = self.archive_mut(n)?;
                if archive.index_for_name(&path).is_none() {
                    return Ok(0);
                }
                let size = archive.by_name(&path)?.size();
                let entry = self.named(ENTRY, &path)?;
                let obj = self.obj_mut(entry)?;
                obj.listener = id;
                obj.scalar = size;
                Ok(entry)
            }
            ("getName", "()Ljava/lang/String;") => self.string(&self.apk_path(n)?),
            ("size", "()I") => Ok(self.archive_mut(n)?.len() as u32),
            ("entries", "()Ljava/util/Enumeration;") => {
                let entries = zip_index(self.archive_mut(n)?)?;
                self.zip_entries(id, entries)
            }
            ("getInputStream", "(Ljava/util/zip/ZipEntry;)Ljava/io/InputStream;") => {
                let item = self.obj(arg()?)?;
                ensure!(
                    item.ty == ENTRY && item.listener == id,
                    "壓縮檔項目來源不符"
                );
                if resource_name(None, &item.text).is_none() {
                    return Ok(0);
                }
                self.input_entry(n, &item.text.clone())
            }
            _ => bail!("尚未支援此壓縮檔操作"),
        }
    }
    // 分頁與一般串流共用換行規則。先收齊位元組再解碼，避免拆開 UTF-8 或 CRLF。
    fn line_bytes(&mut self, id: u32) -> Result<&[u8]> {
        let mut start = 0;
        if self.obj(id)?.ty == ASSET_STREAM {
            if !self.asset_streams.contains_key(&id) {
                return self.exception("Ljava/io/IOException;", "資產串流已關閉");
            }
            self.asset_page(id, 1)?;
            start = self.asset_streams[&id].start;
        }
        let src = self.obj(id)?;
        let offset = (src.scalar as usize)
            .checked_sub(start)
            .context("串流位置無效")?;
        if src.ty == STREAM && src.listener != 0 {
            let limit = *src.items.first().context("缺少輸入上限")? as usize;
            return self
                .obj(src.listener)?
                .bytes
                .get(offset..limit)
                .context("串流位置無效");
        }
        src.bytes.get(offset..).context("串流位置無效")
    }
    pub(super) fn read_text_line(&mut self, mut id: u32) -> Result<u32> {
        for _ in 0..32 {
            if id == 0 {
                return self.exception("Ljava/io/IOException;", "讀取器已關閉");
            }
            if self.obj(id)?.ty != "Ljava/io/BufferedInputStream;" {
                break;
            }
            id = self.obj(id)?.listener;
        }
        ensure!(
            matches!(
                self.obj(id)?.ty.as_str(),
                STREAM | ASSET_STREAM | "Ljava/io/FileInputStream;"
            ),
            "尚未支援此文字串流"
        );
        let mut line = Vec::new();
        loop {
            let bytes = self.line_bytes(id)?;
            if bytes.is_empty() {
                if line.is_empty() {
                    return Ok(0);
                }
                break;
            }
            let n = bytes
                .iter()
                .take(65537)
                .position(|&b| matches!(b, 10 | 13))
                .unwrap_or(bytes.len());
            ensure!(n <= 65536 - line.len(), "文字行超出字串長度限制");
            line.extend_from_slice(&bytes[..n]);
            let newline = bytes.get(n).copied();
            self.obj_mut(id)?.scalar += (n + usize::from(newline.is_some())) as u64;
            if let Some(ch) = newline {
                if ch == 13 && self.line_bytes(id)?.first() == Some(&10) {
                    self.obj_mut(id)?.scalar += 1;
                }
                break;
            }
        }
        self.string(&String::from_utf8_lossy(&line))
    }
    pub(super) fn clear_mark(&mut self, id: u32) -> Result<()> {
        let stream = self.obj_mut(id)?;
        stream.id = 0;
        stream.scalar = 0;
        let released = std::mem::take(&mut stream.bytes).len();
        self.allocated = self
            .allocated
            .checked_sub(released)
            .context("緩衝串流配額不符")?;
        Ok(())
    }
    // 未標記時直接交給來源。標記後只保留已讀前綴，讓不支援復位的來源也能重讀。
    // id 為標記上限加一，scalar 為前綴中下一個要回傳的位元組位置。
    pub(super) fn buffered_input(&mut self, name: &str, sig: &str, args: &[u32]) -> Result<u32> {
        let id = args[0];
        let input = self.obj(id)?;
        let source = input.listener;
        if name == "markSupported" && sig == "()Z" {
            return Ok(1);
        }
        if source == 0 {
            return self.exception("Ljava/io/IOException;", "串流已關閉");
        }
        ensure!(self.platform_depth < 32, "輸入串流過深");
        let pos = input.scalar as usize;
        let left = input
            .bytes
            .len()
            .checked_sub(pos)
            .context("緩衝串流位置錯誤")?;
        const INPUT: &str = "Ljava/io/InputStream;";
        let (array, start, len) = match (name, sig, args) {
            ("mark", "(I)V", [_, limit]) => {
                let input = self.obj_mut(id)?;
                input.bytes.drain(..pos);
                input.scalar = 0;
                input.id = (*limit as i32).max(0) as u32 + 1;
                self.allocated -= pos;
                return Ok(0);
            }
            ("reset", "()V", [_]) => {
                if input.id == 0 {
                    return self.exception("Ljava/io/IOException;", "標記不存在或已過期");
                }
                self.obj_mut(id)?.scalar = 0;
                return Ok(0);
            }
            ("available", "()I", [_]) => {
                let more = self.invoke(&Member::new(INPUT, name, sig), &[source], 0x6e)? as u32;
                return Ok(more.saturating_add(left as u32).min(i32::MAX as u32));
            }
            ("read", "()I", [_]) => (None, 0, 1),
            ("read", "([B)I", [_, a]) | ("read", "([BII)I", [_, a, _, _]) => {
                if *a == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少讀取陣列");
                }
                let dst = self.obj(*a)?;
                ensure!(dst.ty == "[B", "需要位元組陣列");
                let (off, n) = if args.len() == 4 {
                    (args[2] as usize, args[3] as usize)
                } else {
                    (0, dst.bytes.len())
                };
                if off.saturating_add(n) > dst.bytes.len() {
                    return self.exception("Ljava/lang/IndexOutOfBoundsException;", "陣列越界");
                }
                if n == 0 {
                    return Ok(0);
                }
                (Some(*a), off, n)
            }
            _ => bail!("緩衝串流原型不符"),
        };
        if left > 0 {
            let count = len.min(left);
            let result = if let Some(a) = array {
                let [src, dst] = self
                    .objects
                    .get_disjoint_mut([id as usize, a as usize])
                    .context("串流陣列無效")?;
                dst.bytes[start..start + count].copy_from_slice(&src.bytes[pos..pos + count]);
                count as u32
            } else {
                u32::from(input.bytes[pos])
            };
            self.obj_mut(id)?.scalar += count as u64;
            return Ok(result);
        }
        let value = if let Some(a) = array {
            self.invoke(
                &Member::new(INPUT, "read", "([BII)I"),
                &[source, a, start as u32, len as u32],
                0x6e,
            )? as u32
        } else {
            self.invoke(&Member::new(INPUT, "read", "()I"), &[source], 0x6e)? as u32
        };
        if value == u32::MAX {
            return Ok(value);
        }
        let count = if array.is_some() { value as usize } else { 1 };
        ensure!(
            count <= len && (array.is_some() || value <= 255),
            "來源讀取長度或資料無效"
        );
        let mark = self.obj(id)?.id;
        if mark == 0 {
            return Ok(value);
        }
        ensure!(
            self.obj(id)?.scalar as usize == pos && self.obj(id)?.bytes.len() == pos,
            "讀取時串流狀態改變"
        );
        if pos + count >= mark as usize {
            self.clear_mark(id)?;
        } else {
            ensure!(pos + count <= 4 * 1024 * 1024, "緩衝串流標記超過上限");
            self.charge(count)?;
            if let Some(a) = array {
                let [src, dst] = self
                    .objects
                    .get_disjoint_mut([a as usize, id as usize])
                    .context("串流陣列無效")?;
                dst.bytes
                    .extend_from_slice(&src.bytes[start..start + count]);
            } else {
                self.obj_mut(id)?.bytes.push(value as u8);
            }
            self.obj_mut(id)?.scalar += count as u64;
        }
        Ok(value)
    }
    pub fn read_entry(&mut self, name: &str, sig: &str, args: &[u32]) -> Result<u32> {
        let id = args[0];
        let src = self.obj(id)?;
        let offset = src.scalar as usize;
        let asset = self.asset_streams.get(&id).map(|r| r.asset);
        let backing = if src.ty == STREAM && src.listener != 0 {
            src.listener
        } else {
            id
        };
        let limit = if backing == id {
            asset.map_or(src.bytes.len(), |a| a.len)
        } else {
            *src.items.first().context("缺少輸入上限")? as usize
        };
        let remaining = limit.checked_sub(offset).context("串流位置無效")?;
        if name == "available" && sig == "()I" {
            return Ok(remaining as u32);
        }
        if name == "read" && sig == "()I" {
            if remaining == 0 {
                return Ok(u32::MAX);
            }
            if asset.is_some() {
                self.asset_page(id, 1)?;
            }
            let start = self.asset_streams.get(&id).map_or(0, |s| s.start);
            let b = self.obj(backing)?.bytes[offset - start];
            self.obj_mut(id)?.scalar += 1;
            return Ok(b.into());
        }
        let (dst, off, size) = match (name, sig, args) {
            ("read", "([B)I", [_, dst]) => (*dst, 0, self.obj(*dst)?.bytes.len()),
            ("read", "([BII)I", [_, dst, off, size]) => (*dst, *off as usize, *size as usize),
            _ => bail!("尚未支援此串流讀取"),
        };
        let array = self.obj(dst)?;
        if array.ty != "[B"
            || !off
                .checked_add(size)
                .is_some_and(|end| end <= array.bytes.len())
        {
            return self.exception("Ljava/lang/IndexOutOfBoundsException;", "位元組陣列越界");
        }
        if size == 0 {
            return Ok(0);
        }
        if remaining == 0 {
            return Ok(u32::MAX);
        }
        let count = size.min(remaining);
        if asset.is_some() {
            self.asset_page(id, count)?;
        }
        let start = self.asset_streams.get(&id).map_or(0, |s| s.start);
        if backing == dst {
            self.obj_mut(dst)?
                .bytes
                .copy_within(offset..offset + count, off);
            self.obj_mut(id)?.scalar += count as u64;
            return Ok(count as u32);
        }
        let [src, out] = self
            .objects
            .get_disjoint_mut([backing as usize, dst as usize])
            .map_err(|_| anyhow::anyhow!("串流目標無效"))?;
        out.bytes[off..off + count]
            .copy_from_slice(&src.bytes[offset - start..offset - start + count]);
        self.obj_mut(id)?.scalar += count as u64;
        Ok(count as u32)
    }
}
#[cfg(test)]
#[test]
fn names_are_archive_relative() {
    let class = Some("[Lorg/example/Main;");
    assert_eq!(
        resource_name(class, "a.txt").as_deref(),
        Some("org/example/a.txt")
    );
    assert_eq!(
        resource_name(class, "/assets/a.txt").as_deref(),
        Some("assets/a.txt")
    );
    for name in ["../a", "a/./b", "a//b", "/a", "b\\c", "a\0b"] {
        assert!(resource_name(None, name).is_none())
    }
}
