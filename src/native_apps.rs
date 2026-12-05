//! Linux 使用者空間的原生 App，由裝置上的工具鏈建置。
use crate::{apps, store::Desktop};
use anyhow::{Context, Result, ensure};
use serde_json::{Value, json};
use sha2::{Digest, Sha256};
use std::{
    fs::{self, File, OpenOptions},
    io::{Read, Write},
    os::unix::fs::{OpenOptionsExt, PermissionsExt},
    path::{Path, PathBuf},
    process::Command,
};

const JAIL: &str = "/opt/agenticos/agenticos-jail";
const ROOT: &str = "/var/lib/agenticos-dev/sysroot";
const CURRENT: &str = "/var/lib/agenticos-dev/toolchains/current";
const ARTIFACTS: &str = "/var/lib/agenticos-dev/native-apps";
fn sysroot() -> PathBuf {
    fs::canonicalize(CURRENT).unwrap_or_else(|_| PathBuf::from(ROOT))
}
pub fn available() -> bool {
    cfg!(target_os = "linux")
        && Path::new(JAIL).is_file()
        && ["gcc", "g++", "rustc"]
            .iter()
            .any(|name| sysroot().join("usr/bin").join(name).is_file())
}
fn command(work: &Path, action: &str, input: &[u8]) -> Result<String> {
    let mut stdin = tempfile::tempfile()?;
    stdin.write_all(input)?;
    use std::io::{Seek, SeekFrom};
    stdin.seek(SeekFrom::Start(0))?;
    let mut stdout = tempfile::tempfile()?;
    let mut stderr = tempfile::tempfile()?;
    let result = Command::new(JAIL)
        .args([sysroot().as_path(), work, Path::new(action)])
        .env_clear()
        .stdin(stdin)
        .stdout(stdout.try_clone()?)
        .stderr(stderr.try_clone()?)
        .status()?;
    let read = |f: &mut File, max: u64| -> Result<String> {
        f.seek(SeekFrom::Start(0))?;
        let mut buf = vec![];
        f.take(max).read_to_end(&mut buf)?;
        Ok(String::from_utf8_lossy(&buf).trim_end().to_string())
    };
    ensure!(
        result.success(),
        "App 程序結束 {:?} {}",
        result.code(),
        read(&mut stderr, 2048)?
    );
    read(&mut stdout, 32769)
}
fn base() -> Result<PathBuf> {
    ensure!(available(), "本機開發工具鏈尚未就緒");
    let p = PathBuf::from(ARTIFACTS);
    fs::create_dir_all(&p)?;
    fs::set_permissions(&p, fs::Permissions::from_mode(0o700))?;
    Ok(p)
}
pub fn build(
    d: &mut Desktop,
    id: &str,
    lang: &str,
    en: &str,
    zh: &str,
    source: &str,
) -> Result<Value> {
    let (file, compiler) = match lang {
        "c" => ("main.c", "gcc"),
        "cpp" => ("main.cpp", "g++"),
        "rust" => ("main.rs", "rustc"),
        _ => anyhow::bail!("不支援的原始碼語言"),
    };
    ensure!(
        !source.is_empty() && source.len() <= 65536 && apps::valid_id(id),
        "原始碼、App ID 或語言不符"
    );
    let manifest=apps::parse(&json!({"format":1,"id":id,"name":{"en":en,"zh-TW":zh},
        "fields":[{"id":"output","kind":"text","label":{"en":"Output","zh-TW":"輸出","ja":"出力","ko":"출력"}}],
        "actions":[{"id":"run","target":"output","op":"set","value":"$input","label":{"en":"Run","zh-TW":"執行","ja":"実行","ko":"실행"}}]}).to_string())?;
    if let Some(p) = d.apps.get(id) {
        ensure!(
            p.native.is_some() && manifest.extends_translations(&p.manifest),
            "package_id_in_use"
        );
    }
    let root = base()?;
    ensure!(
        sysroot().join("usr/bin").join(compiler).is_file(),
        "編譯器 {compiler} 尚未安裝"
    );
    let mut h = Sha256::new();
    h.update(std::env::consts::ARCH);
    h.update([0]);
    h.update(lang);
    h.update([0]);
    h.update(source);
    let digest = format!("{:x}", h.finalize());
    let dest = root.join(&digest);
    if !dest.is_dir() {
        let work = tempfile::Builder::new()
            .prefix(".build-")
            .tempdir_in(&root)?;
        fs::write(work.path().join(file), source)?;
        fs::set_permissions(work.path().join(file), fs::Permissions::from_mode(0o644))?;
        command(work.path(), lang, b"")?;
        let artifact = tempfile::Builder::new()
            .prefix(".artifact-")
            .tempdir_in(&root)?;
        let mut binary = OpenOptions::new()
            .read(true)
            .custom_flags(libc::O_NOFOLLOW)
            .open(work.path().join("program"))?;
        let meta = binary.metadata()?;
        ensure!(
            meta.is_file() && meta.len() > 0 && meta.len() <= 33554432,
            "編譯器未產生有效執行檔"
        );
        let mut out = File::create(artifact.path().join("program"))?;
        std::io::copy(&mut binary, &mut out)?;
        out.sync_all()?;
        let mut source_file = File::create(artifact.path().join(file))?;
        source_file.write_all(source.as_bytes())?;
        source_file.sync_all()?;
        File::open(artifact.path())?.sync_all()?;
        if let Err(err) = fs::rename(artifact.path(), &dest) {
            let already_published =
                matches!(err.raw_os_error(), Some(libc::EEXIST | libc::ENOTEMPTY))
                    && dest.join("program").is_file()
                    && dest.join(file).is_file();
            if !already_published {
                return Err(err.into());
            }
        }
        File::open(&root)?.sync_all()?;
    }
    if let Some(existing) = d.apps.get_mut(id) {
        existing.manifest = manifest;
    } else {
        d.design(manifest)?;
    }
    d.apps.get_mut(id).context("缺少已建置套件")?.native = Some(digest);
    Ok(json!({"package":id,"compiler":compiler,"built_on":std::env::consts::ARCH}))
}
pub fn run(d: &mut Desktop, id: &str, input: &str) -> Result<()> {
    let p = d.apps.get_mut(id).context("unknown_package")?;
    ensure!(p.installed, "not_installed");
    let hash = p.native.as_deref().context("不是原生套件")?;
    ensure!(
        hash.len() == 64 && hash.bytes().all(|b| b.is_ascii_hexdigit()),
        "原生套件識別值不符"
    );
    let root = base()?;
    let work = tempfile::Builder::new().prefix(".run-").tempdir_in(&root)?;
    fs::copy(root.join(hash).join("program"), work.path().join("program"))?;
    fs::set_permissions(
        work.path().join("program"),
        fs::Permissions::from_mode(0o555),
    )?;
    let text = command(work.path(), "run", format!("{input}\n").as_bytes())?;
    if let Some(raw) = text.strip_prefix("AGENTICOS/VIEW/1\n") {
        ensure!(raw.len() <= 32700, "App 視圖過大");
        let view: apps::AppView = serde_json::from_str(raw)?;
        ensure!(
            !matches!(view, apps::AppView::System { .. }),
            "原生 App 不可呼叫系統面板"
        );
        view.validate()?;
        p.rendered_view = Some(view);
        p.values.entry("output".into()).or_default().text.clear();
    } else {
        p.rendered_view = None;
        p.values.entry("output".into()).or_default().text = text.chars().take(3000).collect();
    }
    Ok(())
}
