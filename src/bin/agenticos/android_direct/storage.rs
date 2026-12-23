//! 儲存服務只呈現應用程式的工作階段。外部儲存空間未掛載。
use super::files::{DEVICE, ROOT};
use super::*;
pub(super) const MANAGER: &str = "Landroid/os/storage/StorageManager;";
pub(super) const VOLUME: &str = "Landroid/os/storage/StorageVolume;";
pub(super) const STAT_MANAGER: &str = "Landroid/app/usage/StorageStatsManager;";
pub(super) const STAT_FS: &str = "Landroid/os/StatFs;";
pub(super) const STATS: &str = "Landroid/app/usage/StorageStats;";
const DEFAULT: &str = "41217664-9172-527a-b3d5-edabb50a7d69";
const EXTERNAL: &str = "/storage/emulated/0";
const UUID: &str = "Ljava/util/UUID;";
fn within(path: &str, root: &str) -> bool {
    !path.split('/').any(|s| s == "..")
        && (path == root || path.strip_prefix(root).is_some_and(|s| s.starts_with('/')))
}
impl App {
    // File 即時查詢配額，StatFs 保留建立或 restat 時的區塊快照。
    pub(super) fn volume_bytes(&self) -> (u64, u64) {
        let total = u64::from(MEMORY_MIB) * 1024 * 1024;
        (
            total,
            total.saturating_sub(self.allocated as u64) / 4096 * 4096,
        )
    }
    pub(super) fn stat_fs(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, rest) = args.split_first().context("缺少檔案或檔案系統")?;
        let (total, free) = self.volume_bytes();
        let valid = |s: &str| s == "/" || within(s, "/data");
        let op = m.name.as_str();
        if m.owner == "Ljava/io/File;" {
            return Ok(if !valid(&self.obj(id)?.text) {
                0
            } else if op == "getTotalSpace" {
                total
            } else {
                free
            });
        }
        if matches!(op, "<init>" | "restat") && m.sig == "(Ljava/lang/String;)V" {
            let &path = rest.first().context("缺少目錄")?;
            if path == 0 || !valid(&self.obj(path)?.text) {
                return self.exception(
                    "Ljava/lang/IllegalArgumentException;",
                    "目錄不在工作階段的資料區",
                );
            }
            self.obj_mut(id)?.scalar = free;
            return Ok(0);
        }
        let bytes = self.obj(id)?.scalar;
        Ok(match op {
            "getBlockCount" | "getBlockCountLong" => total / 4096,
            "getBlockSize" | "getBlockSizeLong" => 4096,
            "getTotalBytes" => total,
            "getAvailableBytes" | "getFreeBytes" => bytes,
            "getAvailableBlocks"
            | "getAvailableBlocksLong"
            | "getFreeBlocks"
            | "getFreeBlocksLong" => bytes / 4096,
            _ => bail!("未支援的儲存統計操作"),
        })
    }
    pub(super) fn data_uuid(&mut self) -> Result<u32> {
        let k = Member::new(MANAGER, "UUID_DEFAULT", UUID);
        if let Some(v) = self.statics.get(&k) {
            return Ok(*v as u32);
        }
        let id = self.named(UUID, DEFAULT)?;
        self.statics.insert(k, id.into());
        Ok(id)
    }
    fn storage_volume(&mut self) -> Result<u32> {
        if self.services.volume == 0 {
            self.services.volume = self.named(VOLUME, EXTERNAL)?;
        }
        Ok(self.services.volume)
    }
    pub(super) fn storage_api(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, tail) = args.split_first().context("缺少儲存服務物件")?;
        let name = m.name.as_str();
        let value = match (m.owner.as_str(), name, m.sig.as_str(), tail) {
            (MANAGER, "getStorageVolumes", "()Ljava/util/List;", []) => {
                let v = self.storage_volume()?;
                let list = self.named("Ljava/util/ArrayList;", "")?;
                self.obj_mut(list)?.items.push(v);
                list
            }
            (MANAGER, "getPrimaryStorageVolume", "()Landroid/os/storage/StorageVolume;", []) => {
                self.storage_volume()?
            }
            (
                MANAGER,
                "getStorageVolume",
                "(Ljava/io/File;)Landroid/os/storage/StorageVolume;",
                [file],
            ) => {
                if within(&self.text(*file)?, EXTERNAL) {
                    self.storage_volume()?
                } else {
                    0
                }
            }
            (MANAGER, "getUuidForPath", "(Ljava/io/File;)Ljava/util/UUID;", [file]) => {
                if !within(&self.text(*file)?, "/data") {
                    return self.exception("Ljava/io/IOException;", "無法取得儲存空間 UUID");
                }
                self.data_uuid()?
            }
            (MANAGER, "isAllocationSupported", "(Ljava/io/FileDescriptor;)Z", [_]) => 0,
            (MANAGER, "allocateBytes", "(Ljava/io/FileDescriptor;J)V", [_, _, _]) => {
                return self.exception("Ljava/io/IOException;", "工作階段不支援預留檔案空間");
            }
            (MANAGER, "setCacheBehaviorGroup", "(Ljava/io/File;Z)V", [file, on]) => {
                let path = self.text(*file)?;
                let Some(entry) = self.entries.get_mut(&path).filter(|e| e.directory) else {
                    return self.exception("Ljava/io/IOException;", "找不到快取目錄");
                };
                entry.cache_group = *on != 0;
                0
            }
            (MANAGER, "isCacheBehaviorGroup", "(Ljava/io/File;)Z", [file]) => {
                let Some(entry) = self.entries.get(&self.text(*file)?).filter(|e| e.directory)
                else {
                    return self.exception("Ljava/io/IOException;", "找不到快取目錄");
                };
                entry.cache_group as u32
            }
            (VOLUME, "getUuid" | "getDirectory", _, []) => 0,
            (VOLUME, "isPrimary" | "isEmulated", "()Z", []) => 1,
            (VOLUME, "isRemovable", "()Z", []) => 0,
            (VOLUME, "getState", "()Ljava/lang/String;", []) => self.string("unmounted")?,
            (VOLUME, "getDescription", "(Landroid/content/Context;)Ljava/lang/String;", [_]) => {
                self.string("內部共用儲存空間")?
            }
            (
                MANAGER | STAT_MANAGER,
                "getAllocatableBytes" | "getFreeBytes" | "getTotalBytes",
                "(Ljava/util/UUID;)J",
                [uuid],
            ) => {
                if self.obj(*uuid)?.text != DEFAULT {
                    return self.exception("Ljava/io/IOException;", "儲存空間不存在");
                }
                let (total, free) = self.volume_bytes();
                return Ok(if name == "getTotalBytes" { total } else { free });
            }
            (
                STAT_MANAGER,
                "queryStatsForPackage",
                "(Ljava/util/UUID;Ljava/lang/String;Landroid/os/UserHandle;)Landroid/app/usage/StorageStats;",
                [uuid, pkg, user],
            ) => {
                if self.obj(*uuid)?.text != DEFAULT {
                    return self.exception("Ljava/io/IOException;", "儲存空間不存在");
                }
                if self.obj(*user)?.scalar != 0 {
                    return self.exception("Ljava/lang/SecurityException;", "無法查詢其他使用者");
                }
                let package = self.text(*pkg)?;
                if self.package.metadata["package"] != package {
                    return self.exception(
                        "Landroid/content/pm/PackageManager$NameNotFoundException;",
                        "套件未安裝",
                    );
                }
                let mut data = 0;
                let mut cache = 0;
                let dirs = [ROOT, DEVICE].map(|root| format!("{root}/{package}/"));
                for (path, e) in &self.entries {
                    let Some(rel) = dirs.iter().find_map(|dir| path.strip_prefix(dir)) else {
                        continue;
                    };
                    let size = e.data.borrow().bytes.len() as u64;
                    data += size;
                    if rel.starts_with("cache/") || rel.starts_with("code_cache/") {
                        cache += size;
                    }
                }
                let stats = self.named(STATS, "")?;
                self.obj_mut(stats)?.scalar = data;
                self.obj_mut(stats)?.id = cache as u32;
                stats
            }
            (STATS, "getAppBytes", "()J", []) => return Ok(self.package.installed_bytes),
            (STATS, "getDataBytes", "()J", []) => return Ok(self.obj(id)?.scalar),
            (STATS, "getCacheBytes", "()J", []) => self.obj(id)?.id,
            _ => bail!("未支援的儲存服務操作 {name}{}", m.sig),
        };
        Ok(value.into())
    }
}
