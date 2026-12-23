//! 工作階段限定的已驗簽套件。SDK 僅在選用匯入階段執行一次。
//! 所有清單及執行中的檔案都來自相同的私有快照，不以檔名或外部 JSON 判斷簽署者。
use super::*;
use base64::{Engine, engine::general_purpose::STANDARD};
use std::{
    io::{Seek, SeekFrom},
    path::PathBuf,
};
pub(super) const SIGNATURE: &str = "Landroid/content/pm/Signature;";
pub(super) const SIGNING: &str = "Landroid/content/pm/SigningInfo;";
const SIGNATURES: &str = "[Landroid/content/pm/Signature;";
const LIMIT: u64 = 1536 * 1024 * 1024;

#[derive(Clone, PartialEq, Eq)]
struct Certificates {
    current: Vec<Vec<u8>>,
    previous: Vec<Vec<u8>>,
}
pub(super) struct Entry {
    pub(super) uid: u32,
    pub(super) manifest: Vec<u8>,
    pub(super) package: Option<Rc<package::Package>>,
    certificates: Certificates,
    pub(super) code: bool,
    // 提供者在獨立的套件環境執行。僅保留本次驗簽用的私有快照，不重開來源路徑。
    pub(super) resources: Rc<std::cell::RefCell<resources::External>>,
    catalog: Option<Rc<package::Package>>,
    process: Option<package::Package>,
    pub(super) loader: u32,
}
fn read_certs(text: &str) -> Result<Vec<Vec<u8>>> {
    if text.is_empty() {
        return Ok(Vec::new());
    }
    ensure!(
        text.len() <= 512 * 1024 && text.split(',').count() <= 32,
        "簽署者資料過大"
    );
    text.split(',')
        .map(|item| {
            let cert = STANDARD.decode(item)?;
            ensure!((1..=65536).contains(&cert.len()), "憑證長度有誤");
            Ok(cert)
        })
        .collect()
}
fn certificates(line: &str) -> Result<Certificates> {
    let (current, history) = line.split_once('|').context("無法解析 SDK 驗簽結果")?;
    let mut current = read_certs(current)?;
    current.sort();
    let previous = read_certs(history)?;
    ensure!(
        !current.is_empty()
            && (previous.is_empty() || (current.len() == 1 && previous.last() == current.first())),
        "簽署者和輪替紀錄不符"
    );
    Ok(Certificates { current, previous })
}

fn snapshot(
    dir: &Path,
    path: &Path,
    index: usize,
    remaining: &mut u64,
    files: &mut Vec<PathBuf>,
) -> Result<package::Package> {
    let ext = path
        .extension()
        .and_then(|v| v.to_str())
        .unwrap_or("")
        .to_ascii_lowercase();
    ensure!(
        path.is_file() && matches!(ext.as_str(), "apk" | "xapk"),
        "需要 APK 或 XAPK 檔案"
    );
    let copy = dir.join(format!("package{index}.{ext}"));
    let mut input = File::open(path)?;
    let size = input.metadata()?.len();
    ensure!(size <= *remaining, "匯入套件總長超限");
    let n = std::io::copy(
        &mut (&mut input).take(size + 1),
        &mut File::create_new(&copy)?,
    )?;
    ensure!(n == size, "匯入時檔案長度改變");
    *remaining -= n;
    let mut p = package::Package::open(&copy)?;
    let name = p.metadata["package"].as_str().context("缺少套件名稱")?;
    ensure!(
        name.len() <= 255
            && name.split('.').all(|part| !part.is_empty()
                && part.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_')),
        "無效套件名稱"
    );
    ensure!(p.metadata["split"].is_null(), "不可單獨安裝分割 APK");
    ensure!(files.len() + 1 + p.splits.len() <= 96, "匯入的 APK 過多");
    if ext == "apk" {
        files.push(copy);
    } else {
        ensure!(p.installed_bytes <= *remaining, "解開後的套件總長超限");
        *remaining -= p.installed_bytes;
        let mut export = |archive: package::Archive| -> Result<package::Archive> {
            let mut input = archive.into_inner();
            input.seek(SeekFrom::Start(0))?;
            let apk = dir.join(format!("part{}.apk", files.len()));
            std::io::copy(&mut input, &mut File::create_new(&apk)?)?;
            files.push(apk.clone());
            Ok(package::Archive::new(File::open(apk)?)?)
        };
        p.archive = export(p.archive)?;
        p.splits = p
            .splits
            .into_iter()
            .map(|(id, archive)| Ok((id, export(archive)?)))
            .collect::<Result<_>>()?;
    }
    Ok(p)
}

pub(super) fn prepare<'a>(path: &Path, mut args: &'a [OsString]) -> Result<(App, &'a [OsString])> {
    if !args.first().is_some_and(|s| s == "--verify-sdk") {
        ensure!(
            !args.first().is_some_and(|s| s == "--with-apk"
                || s == "--with-code-apk"
                || s == "--https-host"
                || s == "--https-endpoint"
                || s == "--https-path"),
            "查詢其他套件前須以 --verify-sdk 指定 Android Build Tools 目錄"
        );
        return Ok((App::load(path)?, args));
    }
    ensure!(
        unsafe { libc::geteuid() } != 0,
        "請使用一般桌面帳號匯入 APK"
    );
    let jar = Path::new(args.get(1).context("缺少 Android Build Tools 目錄")?)
        .join("lib/apksigner.jar")
        .canonicalize()?;
    let classpath = env::join_paths([jar])?;
    args = &args[2..];
    let mut paths = vec![path];
    let mut allow_code = vec![false];
    let mut code_abi = None;
    while args
        .first()
        .is_some_and(|s| s == "--with-apk" || s == "--with-code-apk")
    {
        allow_code.push(args[0] == "--with-code-apk");
        ensure!(paths.len() < 9, "額外套件上限為八份");
        paths.push(Path::new(args.get(1).context("缺少額外套件")?));
        args = &args[2..];
    }
    let dir = tempfile::tempdir()?;
    let mut files = vec![];
    let mut packages = vec![];
    let mut remaining = LIMIT;
    let mut names = std::collections::HashSet::new();
    for (index, path) in paths.into_iter().enumerate() {
        let mut p = snapshot(dir.path(), path, index, &mut remaining, &mut files)?;
        let name = p.metadata["package"].as_str().unwrap().to_owned();
        ensure!(names.insert(name.clone()), "工作階段套件名稱重複");
        if index != 0 {
            let inv = p.inventory(false)?;
            let selected =
                package::select(&inv.abis, &inv.mismatches, host_abi(), package::arm32());
            // 純 DEX 主套件也可載入已授權套件提供的同架構 JNI。
            if allow_code[index] && (code_abi.is_none() || selected == Some(host_abi())) {
                code_abi = selected;
            }
            ensure!(
                inv.libraries == 0 || selected.is_some(),
                "額外套件沒有同架構的原生庫"
            );
        }
        packages.push((name, p));
    }
    let src = dir.path().join("VerifyPackages.java");
    std::fs::write(&src, include_str!("VerifyPackages.java"))?;
    let java = env::var_os("JAVA_HOME")
        .map_or_else(|| PathBuf::from("java"), |p| Path::new(&p).join("bin/java"));
    let verified = Command::new(java)
        .arg("-Xmx384m")
        .arg("--class-path")
        .arg(classpath)
        .arg(src)
        .arg(PLATFORM_SDK.to_string())
        .args(&files)
        .stdin(std::process::Stdio::null())
        .output()
        .context("無法啟動 SDK 驗簽，請確認 JDK 已安裝")?;
    ensure!(
        verified.status.success(),
        "工作階段 APK 驗簽失敗，未啟動應用程式"
    );
    let mut rows = std::str::from_utf8(&verified.stdout)?.lines();
    let mut registry = HashMap::new();
    let mut primary = None;
    let mut files = files.iter();
    let needs_catalog = allow_code.iter().any(|v| *v);
    for (index, (name, mut p)) in packages.into_iter().enumerate() {
        let signers = certificates(rows.next().context("缺少主套件驗簽資料")?)?;
        for _ in &p.splits {
            ensure!(
                certificates(rows.next().context("缺少分割驗簽資料")?)? == signers,
                "分割套件簽署者不一致"
            );
        }
        let parts = files.by_ref().take(1 + p.splits.len()).collect::<Vec<_>>();
        ensure!(parts.len() == 1 + p.splits.len(), "快照數量不符");
        let duplicate = || -> Result<package::Package> {
            let open = |file: &Path| -> Result<package::Archive> {
                Ok(package::Archive::new(File::open(file)?)?)
            };
            Ok(package::Package {
                archive: open(parts[0])?,
                metadata: p.metadata.clone(),
                installed_bytes: p.installed_bytes,
                manifest_bytes: p.manifest_bytes,
                splits: p
                    .splits
                    .iter()
                    .zip(parts.iter().skip(1))
                    .map(|((id, _), path)| Ok((id.clone(), open(path)?)))
                    .collect::<Result<_>>()?,
            })
        };
        let resources = Rc::new(std::cell::RefCell::new(resources::External {
            package: duplicate()?,
            table: None,
        }));
        let catalog = if needs_catalog {
            Some(Rc::new(duplicate()?))
        } else {
            None
        };
        let process = if allow_code[index] {
            Some(duplicate()?)
        } else {
            None
        };
        let manifest = if index == 0 && !needs_catalog {
            Vec::new()
        } else {
            package::read(&mut p.archive, "AndroidManifest.xml", 4 * 1024 * 1024)?
        };
        let package = if index == 0 {
            primary = Some(p);
            None
        } else {
            Some(Rc::new(p))
        };
        registry.insert(
            name,
            Entry {
                package,
                manifest,
                uid: services::APP_UID + index as u32,
                certificates: signers,
                resources,
                code: allow_code[index],
                catalog,
                process,
                loader: 0,
            },
        );
    }
    ensure!(rows.next().is_none(), "驗簽結果數量不符");
    let mut app = App::from_package(primary.context("缺少主套件")?)?;
    app.selected = app.selected.or(code_abi);
    app.services.installed = registry;
    while args
        .first()
        .is_some_and(|s| s == "--https-host" || s == "--https-endpoint" || s == "--https-path")
    {
        ensure!(
            app.package.metadata["requested_permissions"]
                .as_array()
                .is_some_and(|m| m.iter().any(|s| s.as_str() == Some(web::INTERNET))),
            "主套件未宣告 INTERNET"
        );
        let value = args
            .get(1)
            .and_then(|s| s.to_str())
            .context("缺少 HTTPS 網域或節點")?;
        if args[0] == "--https-path" {
            app.web.exact_path(value)?
        } else if args[0] == "--https-endpoint" {
            app.web.endpoint(value)?
        } else {
            app.web.add(value)?
        }
        args = &args[2..];
    }
    app.web.probe()?;
    Ok((app, args))
}

impl App {
    fn signature_objects(&mut self, certs: &[Vec<u8>]) -> Result<Vec<u32>> {
        let mut ids = Vec::new();
        for der in certs {
            self.charge(der.len() + 4)?;
            let id = self.named(SIGNATURE, "")?;
            self.obj_mut(id)?.bytes = der.clone();
            ids.push(id);
        }
        Ok(ids)
    }
    // 只在 SDK 已驗簽的工作階段提供偏好設定身分。主套件及能執行程式碼
    // 的額外套件都要匹配，不以路徑、顯示名稱或檔名推斷簽署者。
    // Android 9 的 checkSignatures 比對完整的現任簽署者集合。匯入時已排序，
    // 只查 SDK 驗簽快照，不能由 PackageInfo 可變欄位推定身分。
    pub(super) fn check_signatures(&self, by_uid: bool, a: u32, b: u32) -> Result<u32> {
        let lookup = |value| -> Result<Option<&Entry>> {
            let entries = &self.services.installed;
            if by_uid {
                Ok(entries.values().find(|e| e.uid == value))
            } else if value == 0 {
                Ok(None)
            } else {
                Ok(entries.get(&self.obj(value)?.text))
            }
        };
        Ok(match (lookup(a)?, lookup(b)?) {
            (Some(x), Some(y)) if x.certificates.current == y.certificates.current => 0,
            (Some(_), Some(_)) => -3i32 as u32,
            _ => -4i32 as u32,
        })
    }
    pub(super) fn settings_owner(&self) -> Result<String> {
        use sha2::{Digest, Sha256};
        let primary = self.package.metadata["package"]
            .as_str()
            .context("缺少主套件")?;
        ensure!(
            self.services.installed.contains_key(primary),
            "跨次保存設定須以 --verify-sdk 驗證主套件"
        );
        let mut keys = Vec::new();
        for (name, entry) in &self.services.installed {
            if entry.code || name == primary {
                for signer in &entry.certificates.current {
                    keys.push(format!(
                        "{}:{}:{:x}",
                        name == primary,
                        name,
                        Sha256::digest(signer)
                    ));
                }
            }
        }
        keys.sort();
        ensure!(!keys.is_empty(), "缺少已驗簽套件");
        Ok(keys.join("\n"))
    }
    fn signature_array(&mut self, ids: Vec<u32>) -> Result<u32> {
        let arr = self.array(SIGNATURES, ids.len())?;
        self.obj_mut(arr)?.items = ids;
        Ok(arr)
    }
    pub(super) fn package_signers(&mut self, info: u32, pkg: &str, flags: u32) -> Result<()> {
        if flags & 0x08000040 == 0 {
            return Ok(());
        }
        let certs = self
            .services
            .installed
            .get(pkg)
            .context("套件尚未驗簽，請以 --verify-sdk 指定 Android Build Tools 目錄")?
            .certificates
            .clone();
        let current = self.signature_objects(&certs.current)?;
        let history = if certs.previous.is_empty() {
            current.clone()
        } else {
            self.signature_objects(&certs.previous)?
        };
        if flags & 0x40 != 0 {
            let ids = if current.len() == 1 {
                vec![history[0]]
            } else {
                current.clone()
            };
            let signatures = self.signature_array(ids)?;
            self.put_instance_field(
                info,
                &Member::new(services::PACKAGE_INFO, "signatures", SIGNATURES),
                signatures.into(),
            )?;
        }
        if flags & 0x08000000 != 0 {
            let signing = self.named(SIGNING, "")?;
            let o = self.obj_mut(signing)?;
            o.items = current;
            o.high_words = history;
            self.put_instance_field(
                info,
                &Member::new(services::PACKAGE_INFO, "signingInfo", SIGNING),
                signing.into(),
            )?;
        }
        Ok(())
    }
    pub(super) fn signing_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少簽章物件")?;
        let value = self.obj(id)?;
        if m.owner == SIGNING {
            let multiple = value.items.len() > 1;
            return match (m.name.as_str(), rest) {
                ("hasMultipleSigners", []) => Ok(multiple.into()),
                ("hasPastSigningCertificates", []) => {
                    Ok((!multiple && value.high_words.len() > 1).into())
                }
                ("getSigningCertificateHistory", []) if multiple => Ok(0),
                ("getSigningCertificateHistory", []) => {
                    self.signature_array(value.high_words.clone())
                }
                ("getApkContentsSigners", []) => self.signature_array(value.items.clone()),
                _ => bail!("未支援的簽署者查詢"),
            };
        }
        match (m.name.as_str(), m.sig.as_str(), rest) {
            ("<init>", "([B)V", [input]) => {
                let bytes = self.obj(*input)?.bytes.clone();
                self.charge(bytes.len())?;
                self.obj_mut(id)?.bytes = bytes;
                Ok(0)
            }
            ("toByteArray", "()[B", []) => {
                let clone = value.bytes.clone();
                let array = self.array("[B", clone.len())?;
                self.obj_mut(array)?.bytes = clone;
                Ok(array)
            }
            ("toCharsString", "()Ljava/lang/String;", []) => {
                ensure!(value.bytes.len() <= 65536, "簽章長度超限");
                let hex = value
                    .bytes
                    .iter()
                    .map(|n| format!("{n:02x}"))
                    .collect::<String>();
                self.string(&hex)
            }
            ("hashCode", "()I", []) => Ok(value.bytes.iter().fold(1u32, |n, &v| {
                n.wrapping_mul(31).wrapping_add(v as i8 as u32)
            })),
            ("equals", "(Ljava/lang/Object;)Z", [other]) => Ok(self.equal(id, *other).into()),
            _ => bail!("未支援的簽章操作 {}", m.name),
        }
    }
}

// 每個外部套件只在明確允許且收到 INCLUDE_CODE 後才載入。模組沒有主 APK
// 的類別載入器作為父層，兩邊同名的類別、靜態欄位和方法快取必須分開。
impl App {
    pub(super) fn context_for_package(&mut self, name: u32, flags: u32) -> Result<u32> {
        ensure!(flags & !7 == 0, "未支援此套件環境旗標");
        if name == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少套件名稱");
        }
        let target = self.obj(name)?.text.clone();
        let owner = self.package.metadata["package"]
            .as_str()
            .context("缺少主套件")?
            .to_owned();
        if target == owner {
            return self.named("Landroid/content/Context;", "");
        }
        let Some(entry) = self.services.installed.get(&target) else {
            return self.exception(
                "Landroid/content/pm/PackageManager$NameNotFoundException;",
                &target,
            );
        };
        let include = flags & 1 != 0;
        if include && !entry.code {
            return self.exception(
                "Landroid/content/pm/PackageManager$NameNotFoundException;",
                "未匯入此套件的程式碼",
            );
        }
        if include
            && flags & 2 == 0
            && entry.certificates.current != self.services.installed[&owner].certificates.current
        {
            return self.exception(
                "Ljava/lang/SecurityException;",
                "簽署者不同，無法包含程式碼",
            );
        }
        self.component_context(target, include)
    }
    fn component_context(&mut self, target: String, include: bool) -> Result<u32> {
        let entry = self
            .services
            .installed
            .get(&target)
            .context("找不到已驗簽的元件套件")?;
        ensure!(!include || entry.code, "未授權載入元件程式碼");
        let loader = if !include {
            0
        } else if entry.loader != 0 {
            entry.loader
        } else {
            self.load_package_code(&target)?
        };
        let context = self.named("Landroid/content/Context;", "")?;
        self.charge(64 + target.len())?;
        self.services
            .package_contexts
            .insert(context, (target, loader));
        Ok(context)
    }
    pub(super) fn provider_process(&mut self, name: &str) -> Result<Box<App>> {
        let archive = self
            .services
            .installed
            .get_mut(name)
            .filter(|e| e.code)
            .and_then(|e| e.process.take())
            .context("未匯入提供者程式碼")?;
        let mut app = Box::new(App::from_package(archive)?);
        app.locale = self.locale.clone();
        for (pkg, e) in &self.services.installed {
            app.services.installed.insert(
                pkg.clone(),
                Entry {
                    uid: e.uid,
                    manifest: e.manifest.clone(),
                    certificates: e.certificates.clone(),
                    package: if pkg == name { None } else { e.catalog.clone() },
                    resources: e.resources.clone(),
                    code: false,
                    loader: 0,
                    catalog: None,
                    process: None,
                },
            );
        }
        Ok(app)
    }
    fn load_package_code(&mut self, name: &str) -> Result<u32> {
        while self.dex.len() < self.sources.len() {
            self.ensure_package_dex(self.dex.len())?;
        }
        let boot = self.boot_loader()?;
        let loader = self.named(dex_loader::LOADER, "")?;
        self.obj_mut(loader)?.listener = boot;
        let entry = self
            .services
            .installed
            .get_mut(name)
            .context("缺少匯入的套件")?;
        let p = entry
            .package
            .as_mut()
            .and_then(Rc::get_mut)
            .context("套件仍在讀取中")?;
        let mut pending = vec![];
        let mut size = self.size;
        for archive in std::iter::once(&mut p.archive).chain(p.splits.iter_mut().map(|(_, a)| a)) {
            for i in 1..=65 {
                let path = if i == 1 {
                    "classes.dex".to_owned()
                } else {
                    format!("classes{i}.dex")
                };
                if archive.index_for_name(&path).is_none() {
                    break;
                }
                ensure!(self.dex.len() + pending.len() < 64, "DEX 數量超限");
                let data = package::read(
                    archive,
                    &path,
                    (192 * 1024 * 1024 - size).min(48 * 1024 * 1024),
                )?;
                size += data.len() as u64;
                let mut dex = Dex::new(data)?;
                dex.1 = loader;
                pending.push(dex);
            }
        }
        ensure!(!pending.is_empty(), "額外套件沒有 DEX");
        self.size = size;
        self.runtime_loaders
            .extend(std::iter::repeat_n(loader, pending.len()));
        self.dex.extend(pending);
        entry.loader = loader;
        Ok(loader)
    }
}
