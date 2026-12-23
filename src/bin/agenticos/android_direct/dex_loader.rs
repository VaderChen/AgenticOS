//! 只載入應用程式在本次執行寫入虛擬目錄的 DEX 或封裝檔。
//! 沿用 APK 的延遲解碼、編譯快取與執行額度，不開啟任何主機路徑。
use super::*;
use std::io::{Cursor, Read};
pub(super) const LOADER: &str = "Ldalvik/system/DexClassLoader;";
pub(super) const PATH: &str = "Ldalvik/system/PathClassLoader;";
pub(super) const BASE: &str = "Ldalvik/system/BaseDexClassLoader;";
const EXTERNAL_LIMIT: usize = 16 * 1024 * 1024;

fn decode(bytes: &[u8], mut left: usize, max: usize) -> Result<Vec<Vec<u8>>> {
    if bytes.starts_with(b"dex\n") {
        ensure!(bytes.len() <= left && max != 0, "額外 DEX 超過上限");
        return Ok(vec![bytes.to_vec()]);
    }
    let mut zip = zip::ZipArchive::new(Cursor::new(bytes))?;
    ensure!(zip.len() <= 4096, "類別封裝檔項目過多");
    let mut files = vec![];
    for number in 1..=max + 1 {
        let name = if number == 1 {
            "classes.dex".to_owned()
        } else {
            format!("classes{number}.dex")
        };
        if zip.index_for_name(&name).is_none() {
            break;
        }
        ensure!(number <= max, "DEX 過多");
        let entry = zip.by_name(&name)?;
        let len = usize::try_from(entry.size())?;
        ensure!(len <= left, "額外 DEX 過大");
        let mut contents = Vec::with_capacity(len);
        entry.take(len as u64 + 1).read_to_end(&mut contents)?;
        ensure!(len == contents.len(), "額外 DEX 長度不符");
        left -= len;
        files.push(contents);
    }
    Ok(files)
}
impl App {
    pub(super) fn ensure_package_dex(&mut self, i: usize) -> Result<()> {
        if i < self.dex.len() {
            return Ok(());
        }
        let (index, name) = &self.sources[i];
        let archive = if *index == 0 {
            &mut self.package.archive
        } else {
            &mut self.package.splits[index - 1].1
        };
        let data = package::read(
            archive,
            name,
            (192 * 1024 * 1024 - self.size).min(48 * 1024 * 1024),
        )?;
        self.size += data.len() as u64;
        self.dex.push(Dex::new(data)?);
        Ok(())
    }
    pub(super) fn path_loader(&mut self, args: &[u32]) -> Result<u32> {
        let (id, path, parent) = match *args {
            [id, path, parent] | [id, path, _, parent] | [id, path, _, _, parent] => {
                (id, path, parent)
            }
            _ => bail!("DEX 類別載入器參數無效"),
        };
        ensure!(
            self.delegated_loaders.len() < 4096 && !self.known_loader(id),
            "類別載入器數量或父關係無效"
        );
        self.charge(32)?;
        // librarySearchPath 不會擴張原生庫權限。原生助手僅能取得已授權的套件庫。
        self.load_private_dex(id, path, parent)?;
        self.delegated_loaders.insert(id, parent);
        Ok(0)
    }
    pub(super) fn find_loader_class(
        &mut self,
        loader: u32,
        name: u32,
        loaded_only: bool,
    ) -> Result<u32> {
        if name == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少類別名稱");
        }
        let value = self.obj(name)?.text.clone();
        let ty = descriptor(&value);
        if !ty.starts_with("L@") && !value.starts_with('[') {
            if loaded_only {
                if let Some(&cls) = self.class_values.get(&ty)
                    && self.defining_loader(&ty)? == loader
                {
                    return Ok(cls);
                }
            } else if !self.provided(&ty)
                && let Some(&(index, _)) = self.find_class(&ty)?
                && index >= self.sources.len()
                && self.runtime_loaders[index - self.sources.len()] == loader
            {
                return self.class_value(&ty);
            }
        }
        if loaded_only {
            Ok(0)
        } else {
            self.exception("Ljava/lang/ClassNotFoundException;", &value)
        }
    }
    fn load_private_dex(&mut self, id: u32, path: u32, parent: u32) -> Result<()> {
        if path == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少 DEX 路徑");
        }
        ensure!(self.known_loader(parent), "未知的父載入器");
        let paths = self.obj(path)?.text.clone();
        ensure!(
            paths.len() <= 4096 && paths.split(':').count() <= 16,
            "類別路徑過多"
        );
        self.obj_mut(id)?.listener = parent;
        let mut left = EXTERNAL_LIMIT;
        let mut loaded = Vec::new();
        for path in paths.split(':') {
            let Some(file) = self.session_dex_file(path)? else {
                continue;
            };
            let contents = file.borrow();
            let max = 64usize
                .saturating_sub(self.sources.len() + self.runtime_loaders.len() + loaded.len());
            // 不存在或格式無效的檔案不提供任何類別，loadClass 時再報找不到。
            let Ok(entries) = decode(&contents.bytes, left, max) else {
                continue;
            };
            for data in entries {
                let size = data.len();
                left -= size;
                if let Ok(dex) = Dex::new(data) {
                    loaded.push((size, dex))
                }
            }
        }
        if !loaded.is_empty() {
            for index in self.dex.len()..self.sources.len() {
                self.ensure_package_dex(index)?;
            }
            ensure!(
                self.size + (EXTERNAL_LIMIT - left) as u64 <= 192 * 1024 * 1024,
                "DEX 總大小超限"
            );
            for (len, dex) in loaded {
                self.size += len as u64;
                self.dex.push(dex);
                self.runtime_loaders.push(id);
            }
        }
        Ok(())
    }
    pub(super) fn known_loader(&self, id: u32) -> bool {
        [0, self.boot_loader, self.system_loader, self.class_loader].contains(&id)
            || self.runtime_loaders.contains(&id)
            || self.delegated_loaders.contains_key(&id)
    }

    // 系統類別路徑與每個套件的程式碼分隔，兩者只共用平台類別。
    pub(super) fn boot_loader(&mut self) -> Result<u32> {
        if self.boot_loader == 0 {
            self.boot_loader = self.named("Ljava/lang/ClassLoader;", "")?;
        }
        Ok(self.boot_loader)
    }
    pub(super) fn system_loader(&mut self) -> Result<u32> {
        if self.system_loader == 0 {
            let boot = self.boot_loader()?;
            self.system_loader = self.named("Ljava/lang/ClassLoader;", "")?;
            self.obj_mut(self.system_loader)?.listener = boot;
        }
        Ok(self.system_loader)
    }
    pub(super) fn package_loader(&mut self) -> Result<u32> {
        if self.class_loader == 0 {
            let boot = self.boot_loader()?;
            self.class_loader = self.named("Ljava/lang/ClassLoader;", "")?;
            self.obj_mut(self.class_loader)?.listener = boot;
        }
        Ok(self.class_loader)
    }
    pub(super) fn defining_loader(&mut self, ty: &str) -> Result<u32> {
        if ty.len() == 1 {
            return Ok(0);
        }
        let ty = ty.trim_start_matches('[');
        if ty.len() == 1 || self.provided(ty) {
            return self.boot_loader();
        }
        if !self.runtime_loaders.is_empty()
            && ty.starts_with('L')
            && let Some(&(idx, _)) = self.find_class(ty)?
            && idx >= self.sources.len()
        {
            return Ok(self.runtime_loaders[idx - self.sources.len()]);
        }
        self.package_loader()
    }
    pub(super) fn visible_to_loader(&mut self, mut loader: u32, ty: &str) -> Result<bool> {
        if loader == 0 {
            return Ok(false);
        }
        let Some(&(idx, _)) = self.find_class(ty)? else {
            return Ok(false);
        };
        let required = if idx < self.sources.len() {
            self.package_loader()?
        } else {
            self.runtime_loaders[idx - self.sources.len()]
        };
        for _ in 0..=64 {
            if required == loader {
                return Ok(true);
            }
            if [0, self.boot_loader, self.system_loader, self.class_loader].contains(&loader) {
                return Ok(false);
            }
            if let Some(&parent) = self.delegated_loaders.get(&loader) {
                loader = parent;
                continue;
            }
            let parent = self.obj(loader)?;
            ensure!(parent.ty == LOADER, "不支援外部類別載入器");
            loader = parent.listener;
        }
        bail!("類別載入器鏈過長")
    }
}
