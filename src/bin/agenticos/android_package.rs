//! XAPK 只依 split_apks 的 base 身分開啟。路徑永不交給檔案系統。
use super::*;
use std::io::{Seek, SeekFrom};

pub type Archive = zip::ZipArchive<File>;
pub struct Package {
    pub archive: Archive,
    pub metadata: Value,
    pub manifest_bytes: u64,
    pub installed_bytes: u64,
    pub splits: Vec<(String, Archive)>,
}

pub fn read<R: Read + Seek>(
    archive: &mut zip::ZipArchive<R>,
    name: &str,
    limit: u64,
) -> Result<Vec<u8>> {
    let mut file = archive
        .by_name(name)
        .with_context(|| format!("APK 缺少 {name}"))?;
    let size = file.size();
    ensure!(size <= limit, "{name} 過大");
    let mut data = Vec::new();
    (&mut file).take(size + 1).read_to_end(&mut data)?;
    ensure!(data.len() as u64 == size, "{name} 長度有誤");
    Ok(data)
}
fn manifest(archive: &mut Archive) -> Result<(Value, u64)> {
    let mut file = archive
        .by_name("AndroidManifest.xml")
        .context("缺少 AndroidManifest.xml")?;
    let size = file.size();
    let mut header = [0; 8];
    file.read_exact(&mut header)?;
    ensure!(
        header[..4] == [3, 0, 8, 0]
            && u32::from_le_bytes(header[4..].try_into()?) as u64 == size
            && size > 8,
        "無效的 Android 二進位清單"
    );
    let mut meta = Value::Null;
    if size <= 4 * 1024 * 1024 {
        let mut data = header.to_vec();
        file.take(size - 7).read_to_end(&mut data)?;
        ensure!(data.len() as u64 == size, "清單長度錯誤");
        meta = manifest_info::metadata(&data).unwrap_or_default();
    }
    Ok((meta, size))
}
impl Package {
    pub fn open(path: &Path) -> Result<Self> {
        let is = |suffix: &str| {
            path.extension()
                .is_some_and(|e| e.eq_ignore_ascii_case(suffix))
        };
        ensure!(
            path.is_file() && (is("apk") || is("xapk")),
            "請指定一般 APK 或 XAPK 檔案"
        );
        let source = File::open(path)?;
        let installed_bytes = source.metadata()?.len();
        let mut archive = Archive::new(source).context("不是 Android 套件或檔案已損毀")?;
        let mut splits = Vec::new();
        if is("xapk") {
            let doc: Value =
                serde_json::from_slice(&read(&mut archive, "manifest.json", 1024 * 1024)?)?;
            let name = doc["package_name"].as_str().context("XAPK 缺少套件名稱")?;
            let entries = doc["split_apks"]
                .as_array()
                .context("XAPK 缺少 split_apks")?;
            ensure!((1..=64).contains(&entries.len()), "XAPK 分割數量無效");
            let mut remaining = 768 * 1024 * 1024u64;
            let mut base = None;
            let mut files = std::collections::HashSet::new();
            let mut ids = std::collections::HashSet::new();
            let mut version = match &doc["version_code"] {
                Value::Null => None,
                v => Some(
                    v.as_u64()
                        .or_else(|| v.as_str()?.parse().ok())
                        .context("XAPK 版本碼格式錯誤")?,
                ),
            };
            for entry in entries {
                let file = entry["file"].as_str().context("XAPK 缺少檔名")?;
                let id = entry["id"].as_str().context("XAPK 缺少分割識別碼")?;
                ensure!(
                    !id.is_empty()
                        && id.len() <= 256
                        && file.ends_with(".apk")
                        && !file.contains(['/', '\\'])
                        && files.insert(file)
                        && ids.insert(id),
                    "XAPK 項目不合法或重複"
                );
                let item = archive.by_name(file)?;
                let size = item.size();
                remaining = remaining.checked_sub(size).context("XAPK 展開過大")?;
                let mut temp = tempfile::tempfile()?;
                ensure!(
                    std::io::copy(&mut item.take(size + 1), &mut temp)? == size,
                    "XAPK 長度不符"
                );
                temp.seek(SeekFrom::Start(0))?;
                let mut nested = Archive::new(temp)?;
                let (meta, len) = manifest(&mut nested)?;
                ensure!(meta["package"] == name, "XAPK 套件名稱不符");
                let code = meta["version_code"].as_u64().context("XAPK 缺少版本碼")?;
                ensure!(*version.get_or_insert(code) == code, "XAPK 分割版本不一致");
                if id == "base" {
                    ensure!(meta["split"].is_null(), "XAPK 主程式識別碼不符");
                    base = Some((nested, meta, len));
                } else {
                    ensure!(meta["split"] == id, "XAPK 分割識別碼不符");
                    splits.push((id.to_owned(), nested));
                }
            }
            let (archive, metadata, manifest_bytes) = base.context("XAPK 缺少主程式")?;
            return Ok(Self {
                archive,
                metadata,
                manifest_bytes,
                installed_bytes: 768 * 1024 * 1024u64 - remaining,
                splits,
            });
        }
        let (metadata, manifest_bytes) = manifest(&mut archive)?;
        Ok(Self {
            archive,
            metadata,
            manifest_bytes,
            installed_bytes,
            splits,
        })
    }
}

use std::collections::BTreeMap;
type Counts = BTreeMap<String, usize>;
pub struct Inventory {
    pub abis: Counts,
    pub dex: usize,
    pub libraries: usize,
    pub mismatches: Counts,
    pub examples: Vec<Value>,
}
pub fn candidates(host: &str, arm32: bool) -> &'static [&'static str] {
    match host {
        "x86_64" => &["x86_64"],
        "arm64-v8a" if arm32 => &["arm64-v8a", "armeabi-v7a", "armeabi"],
        "arm64-v8a" => &["arm64-v8a"],
        _ => &[],
    }
}
pub fn select(abis: &Counts, issues: &Counts, host: &str, arm32: bool) -> Option<&'static str> {
    candidates(host, arm32)
        .iter()
        .copied()
        .find(|&abi| abis.contains_key(abi) && !issues.contains_key(abi))
}

#[cfg(feature = "android-reference")]
pub const ARM32: &str = "/opt/agenticos/agenticos-android-arm32";
#[cfg(feature = "android-reference")]
pub fn native_path() -> std::path::PathBuf {
    #[cfg(test)]
    if let Ok(path) = std::env::current_exe()
        && let Some(deps) = path.parent()
        && deps.ends_with("deps")
        && let Some(profile) = deps.parent()
    {
        return profile.join("agenticos-android-native");
    }
    #[cfg(all(target_os = "macos", target_arch = "aarch64"))]
    if let Ok(path) = std::env::current_exe() {
        return path.with_file_name("agenticos-android-native");
    }
    "/opt/agenticos/agenticos-android-native".into()
}
#[cfg(feature = "android-reference")]
pub fn native_present() -> bool {
    native_path().to_str().is_some_and(|s| executable(&s))
}
#[cfg(feature = "android-reference")]
pub fn arm32() -> bool {
    static SUPPORTED: std::sync::OnceLock<bool> = std::sync::OnceLock::new();
    *SUPPORTED.get_or_init(|| {
        if !cfg!(all(target_os = "linux", target_arch = "aarch64")) || !executable(&ARM32) {
            return false;
        }
        // 不讓 binfmt_misc 代為轉譯 ARM 指令。
        if Path::new("/proc/sys/fs/binfmt_misc/qemu-arm").exists() {
            return false;
        }
        Command::new(ARM32)
            .arg("--probe")
            .env_clear()
            .stdin(std::process::Stdio::null())
            .output()
            .is_ok_and(|v| v.status.success() && v.stdout == b"arm\n")
    })
}
impl Package {
    pub fn inventory(&mut self, full: bool) -> Result<Inventory> {
        let mut abis = std::collections::BTreeMap::new();
        let mut dex = 0;
        let mut libraries = 0;
        let mut mismatches = std::collections::BTreeMap::new();
        let mut examples = Vec::new();
        for archive in
            std::iter::once(&mut self.archive).chain(self.splits.iter_mut().map(|(_, a)| a))
        {
            for i in 0..archive.len() {
                let name = archive.name_for_index(i).context("APK 索引無效")?;
                if let Some(index) = name
                    .strip_prefix("classes")
                    .and_then(|v| v.strip_suffix(".dex"))
                    && (index.is_empty() || index.parse::<u32>().is_ok_and(|i| i >= 2))
                {
                    dex += 1;
                }
                if let Some((abi, file)) = name.strip_prefix("lib/").and_then(|s| s.split_once('/'))
                    && !file.contains('/')
                    && file.ends_with(".so")
                    && file.len() > 3
                    && (1..=32).contains(&abi.len())
                    && abi
                        .bytes()
                        .all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'_')
                {
                    libraries += 1;
                    ensure!(abis.len() < 32 || abis.contains_key(abi), "APK 架構數過多");
                    ensure!(libraries <= 4096, "APK 函式庫過多");
                    *abis.entry(abi.to_owned()).or_insert(0usize) += 1;
                    if !full && !candidates(host_abi(), true).contains(&abi) {
                        continue;
                    }
                    let abi = abi.to_owned();
                    let short = file.len() <= 96
                        && file
                            .bytes()
                            .all(|b| b.is_ascii_alphanumeric() || b"_.+-".contains(&b));
                    let label = if short {
                        file.to_owned()
                    } else {
                        format!("#{i}")
                    };

                    let mut header = [0; 20];
                    let actual = match archive.by_index(i) {
                        Ok(mut so) if so.size() >= 20 => {
                            if so.read_exact(&mut header).is_ok() {
                                elf_abi(&header)
                            } else {
                                "unreadable"
                            }
                        }
                        _ => "unreadable",
                    };
                    let expected = if abi == "armeabi" {
                        "armeabi-v7a"
                    } else {
                        abi.as_str()
                    };
                    if actual != expected || matches!(actual, "unknown" | "invalid" | "unreadable")
                    {
                        if examples.len() < 8 {
                            examples.push(json!({"abi":abi,"file":label,"actual":actual}));
                        }
                        *mismatches.entry(abi).or_insert(0usize) += 1;
                    }
                }
            }
        }

        Ok(Inventory {
            abis,
            dex,
            libraries,
            mismatches,
            examples,
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn prefer_native_and_never_mix() {
        let all = Counts::from([
            ("arm64-v8a".into(), 1),
            ("armeabi-v7a".into(), 2),
            ("x86_64".into(), 3),
            ("armeabi".into(), 4),
        ]);
        let none = Counts::new();
        assert_eq!(select(&all, &none, "x86_64", true), Some("x86_64"));
        assert_eq!(select(&all, &none, "arm64-v8a", true), Some("arm64-v8a"));
        let broken = Counts::from([("arm64-v8a".into(), 1), ("x86_64".into(), 1)]);
        assert_eq!(
            select(&all, &broken, "arm64-v8a", true),
            Some("armeabi-v7a")
        );
        assert_eq!(select(&all, &broken, "arm64-v8a", false), None);
        assert_eq!(select(&all, &broken, "x86_64", true), None);
        let legacy = Counts::from([("armeabi".into(), 1)]);
        assert_eq!(select(&legacy, &none, "arm64-v8a", true), Some("armeabi"));
        assert_eq!(select(&legacy, &none, "arm64-v8a", false), None);
        assert_eq!(select(&legacy, &none, "x86_64", true), None);
        assert_eq!(select(&none, &none, "x86_64", false), None);
    }
}
