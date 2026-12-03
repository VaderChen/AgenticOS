//! 經簽章的發行索引與桌面更新交易。檢查只取中繼資料，確認碼綁定具體套件集合。
use anyhow::{Context, Result, bail, ensure};
use reqwest::{Url, blocking::Client, redirect::Policy};
use ring::signature;
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::{
    collections::{BTreeMap, BTreeSet},
    fs::{self, File},
    io::{BufRead, BufReader, Read, Write},
    os::fd::AsRawFd,
    path::Path,
    process::{Command, Stdio},
    time::{Duration, Instant},
};
use tempfile::{Builder, NamedTempFile};

const SOURCE: &str = include_str!("../../../linux/installer/release-url");
const STATE: &str = "/run/agenticos-ota";
const DATA: &str = "/var/lib/agenticos-dev/ota";
const TRUST: &str = "/etc/agenticos/ota-public.der";
const MEDIA_DIR: &str = "/run/agenticos-enroll";

struct UpdateTools {
    catalog_key: Vec<u8>,
    board: &'static str,
    from_media: bool,
}

impl UpdateTools {
    fn open() -> Result<Self> {
        if std::env::current_exe()? != Path::new(MEDIA_DIR).join("agenticos") {
            return Ok(Self {
                catalog_key: fs::read(TRUST)?,
                board: "/opt/agenticos/board-update",
                from_media: false,
            });
        }
        use std::os::unix::fs::MetadataExt;
        let dir = fs::symlink_metadata(MEDIA_DIR)?;
        ensure!(
            dir.is_dir() && dir.uid() == 0 && dir.mode() & 0o077 == 0,
            "首次更新目錄必須由 root 專用"
        );
        let catalog_key = fs::read(Path::new(MEDIA_DIR).join("ota-public.der"))?;
        match fs::read(TRUST) {
            Ok(key) => ensure!(key == catalog_key, "首次更新媒體與系統的簽章金鑰不符"),
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => (),
            Err(e) => return Err(e.into()),
        }
        Ok(Self {
            catalog_key,
            board: "/run/agenticos-enroll/board-update",
            from_media: true,
        })
    }

    fn apk_keyring(&self, work: &Path) -> Result<Option<std::path::PathBuf>> {
        if !self.from_media {
            return Ok(None);
        }
        let dir = work.join("keys");
        fs::create_dir(&dir)?;
        let media_key = fs::read(Path::new(MEDIA_DIR).join("keys/package.rsa.pub"))?;
        for key in fs::read_dir("/etc/apk/keys")? {
            let key = key?;
            let path = key.path();
            if path.extension().is_none_or(|e| e != "pub") || !path.is_file() {
                continue;
            }
            let bytes = fs::read(path)?;
            if key.file_name() == "package.rsa.pub" {
                ensure!(media_key == bytes, "首次更新媒體與系統的 APK 金鑰不符");
            } else {
                fs::write(dir.join(key.file_name()), bytes)?;
            }
        }
        fs::write(dir.join("package.rsa.pub"), media_key)?;
        Ok(Some(dir))
    }
}

#[derive(Deserialize)]
struct Catalog {
    schema_version: u32,
    latest: String,
    releases: Vec<Release>,
}
#[derive(Deserialize)]
struct Release {
    version: String,
    sequence: u64,
    packages: BTreeMap<String, Vec<Artifact>>,
}
#[derive(Deserialize, Serialize, Clone)]
struct Artifact {
    name: String,
    version: String,
    kind: String,
    path: String,
    size: u64,
    sha256: String,
}
struct Plan {
    items: Vec<Artifact>,
    version: String,
    token: String,
    sequence: u64,
    bytes: u64,
}

fn atomic(dir: &Path, name: &str, bytes: &[u8]) -> Result<()> {
    let mut f = NamedTempFile::new_in(dir)?;
    f.write_all(bytes)?;
    f.as_file().sync_all()?;
    f.persist(dir.join(name))?;
    Ok(())
}
fn status(state: &str, percent: u64, plan: Option<&Plan>, msg: &str) -> Result<()> {
    let (version, token, bytes) = plan
        .map(|p| (p.version.as_str(), p.token.as_str(), p.bytes))
        .unwrap_or(("", "", 0));
    let items = plan
        .map(|p| {
            p.items
                .iter()
                .map(|a| format!("{} {}", a.name, a.version))
                .collect::<Vec<_>>()
                .join(", ")
        })
        .unwrap_or_default();
    let msg = msg.replace(['\r', '\n', '\t'], " ");
    atomic(
        Path::new(STATE),
        "status",
        format!("{state}\n{percent}\n{version}\n{token}\n{bytes}\n{items}\n{msg}\n").as_bytes(),
    )
}
fn client() -> Result<Client> {
    Ok(Client::builder()
        .https_only(true)
        .redirect(Policy::none())
        .connect_timeout(Duration::from_secs(10))
        .timeout(Duration::from_secs(3600))
        .build()?)
}
fn address(path: &str) -> Result<Url> {
    ensure!(
        !path.is_empty()
            && path.split('/').all(|s| !s.is_empty()
                && !s.starts_with('.')
                && s.bytes()
                    .all(|b| b.is_ascii_alphanumeric() || b"-_.".contains(&b))),
        "下載路徑無效"
    );
    Ok(Url::parse(SOURCE.trim())?.join(path)?)
}
fn fetch_small(net: &Client, path: &str, max: u64) -> Result<Vec<u8>> {
    let mut bytes = Vec::new();
    net.get(address(path)?)
        .send()?
        .error_for_status()?
        .take(max + 1)
        .read_to_end(&mut bytes)?;
    ensure!(bytes.len() as u64 <= max, "版本索引超過大小限制");
    Ok(bytes)
}
fn metadata(bytes: &[u8], sig: &[u8], key: &[u8]) -> Result<Release> {
    signature::UnparsedPublicKey::new(&signature::RSA_PKCS1_2048_8192_SHA256, key)
        .verify(bytes, sig)
        .map_err(|_| anyhow::anyhow!("版本索引簽章無效"))?;
    let catalog: Catalog = serde_json::from_slice(bytes)?;
    ensure!(catalog.schema_version == 1, "版本索引格式不相容");
    catalog
        .releases
        .into_iter()
        .find(|r| r.version == catalog.latest)
        .context("找不到最新發行版")
}
fn output(program: &str, args: &[&str]) -> Result<String> {
    let out = Command::new(program).args(args).output()?;
    ensure!(
        out.status.success(),
        "{program} 查詢失敗：{}",
        String::from_utf8_lossy(&out.stderr)
    );
    Ok(String::from_utf8(out.stdout)?.trim().to_owned())
}
fn installed() -> Result<BTreeMap<String, String>> {
    let db = fs::read_to_string("/lib/apk/db/installed")?;
    let mut pkgs = BTreeMap::new();
    for entry in db.split("\n\n") {
        if let (Some(name), Some(ver)) = (
            entry.lines().find_map(|s| s.strip_prefix("P:")),
            entry.lines().find_map(|s| s.strip_prefix("V:")),
        ) {
            pkgs.insert(name.to_owned(), ver.to_owned());
        }
    }
    Ok(pkgs)
}
fn plan(release: Release, tools: &UpdateTools) -> Result<Plan> {
    let arch = output("apk", &["--print-arch"])?;
    let pkgs = installed()?;
    let board = match fs::read_to_string("/etc/tablet-board") {
        Ok(s) => Some(s.trim().to_owned()),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => None,
        Err(e) => return Err(e.into()),
    };
    let flavor = output("uname", &["-r"])?;
    let image = format!("/boot/vmlinuz-{}", flavor.rsplit('-').next().unwrap_or(""));
    let owner = if board.is_none() && Path::new(&image).exists() {
        Some(output("apk", &["info", "-Wq", &image])?)
    } else {
        None
    };
    let mut seen = BTreeSet::new();
    let mut items = Vec::new();
    let mut bytes = 0u64;
    for item in release.packages.get(&arch).context("版本沒有此架構")? {
        ensure!(seen.insert(&item.name), "重複的套件名稱");
        let should_update = match item.kind.as_str() {
            "board-kernel"
                if board.as_deref() == Some("BOARD=TB-X705F") && item.name == "tb-x705f-boot" =>
            {
                let state: serde_json::Value =
                    serde_json::from_str(&output(tools.board, &["status"])?)?;
                state["highest_seen"].as_u64().context("缺少板級核心版本")?
                    < item.version.parse::<u64>()?
            }
            "board-kernel" => false,
            "kernel" if owner.as_ref() != Some(&item.name) => false,
            "kernel" | "ui" | "tools" | "optional" => match pkgs.get(&item.name) {
                Some(current) => output("apk", &["version", "-t", current, &item.version])? == "<",
                None => {
                    matches!(item.kind.as_str(), "ui" | "tools")
                        && Path::new("/opt/agenticos/agenticos-desktop").is_file()
                }
            },
            _ => bail!("未知的元件類型"),
        };
        if !should_update {
            continue;
        }
        // 舊的網路 APK 會沿手動安裝的符號連結寫入封存版本。
        if tools.from_media
            && item.name == "agenticos-network"
            && Path::new("/usr/local/libexec/agenticos-network").is_symlink()
        {
            ensure!(
                output("apk", &["version", "-t", &item.version, "0.1.0-r4"])? != "<",
                "目前發行的工具套件尚未支援從手動安裝版本升級"
            );
        }
        address(&item.path)?;
        ensure!(
            item.size > 0
                && item.sha256.len() == 64
                && item.sha256.bytes().all(|b| b.is_ascii_hexdigit()),
            "套件資訊不全"
        );
        bytes = bytes.checked_add(item.size).context("套件總容量無效")?;
        items.push(item.clone());
    }
    let token = format!(
        "{:x}",
        Sha256::digest(serde_json::to_vec(&(
            &release.version,
            release.sequence,
            &items
        ))?)
    );
    Ok(Plan {
        items,
        version: release.version,
        sequence: release.sequence,
        token,
        bytes,
    })
}
fn checked_catalog(fresh: bool, tools: &UpdateTools) -> Result<Release> {
    let dir = Path::new(STATE);
    let (bytes, sig) = if fresh {
        let net = client()?;
        (
            fetch_small(&net, "versions.json", 1024 * 1024)?,
            fetch_small(&net, "versions.json.sig", 1024)?,
        )
    } else {
        (
            fs::read(dir.join("versions.json"))?,
            fs::read(dir.join("versions.json.sig"))?,
        )
    };
    let release = metadata(&bytes, &sig, &tools.catalog_key)?;
    let floor = match fs::read_to_string(Path::new(DATA).join("sequence")) {
        Ok(s) => s.trim().parse::<u64>()?,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => 0,
        Err(e) => return Err(e.into()),
    };
    ensure!(release.sequence >= floor, "來源版本低於已安裝紀錄");
    if fresh {
        atomic(dir, "versions.json", &bytes)?;
        atomic(dir, "versions.json.sig", &sig)?;
    }
    Ok(release)
}
fn install_progress(cmd: &mut Command, p: &Plan, offset: u64, span: u64) -> Result<()> {
    let mut child = cmd.stdout(Stdio::piped()).spawn()?;
    let reader = BufReader::new(child.stdout.take().context("沒有安裝進度通道")?);
    let mut last = offset;
    for line in reader.lines() {
        let line = line?;
        let Some((a, b)) = line
            .split_whitespace()
            .next()
            .and_then(|x| x.split_once('/'))
        else {
            continue;
        };
        if let (Ok(done), Ok(total)) = (a.parse::<u64>(), b.parse::<u64>())
            && total > 0
            && done <= total
        {
            let value = (offset + span * done / total).min(99);
            if value > last {
                status("installing", value, Some(p), "")?;
                last = value;
            }
        }
    }
    ensure!(child.wait()?.success(), "安裝失敗，請檢查更新紀錄");
    Ok(())
}
fn apply(p: &Plan, tools: &UpdateTools) -> Result<()> {
    ensure!(!p.items.is_empty(), "目前沒有可安裝的更新");
    let base = Path::new(DATA);
    fs::create_dir_all(base)?;
    let work = Builder::new().prefix("download-").tempdir_in(base)?;
    let net = client()?;
    let mut total = 0;
    let mut packages = Vec::new();
    let mut board = None;
    let mut last = Instant::now();
    let mut buf = [0; 65536];
    status("downloading", 0, Some(p), "")?;
    for item in &p.items {
        let file = work
            .path()
            .join(item.path.rsplit('/').next().context("缺少檔名")?);
        let mut response = net.get(address(&item.path)?).send()?.error_for_status()?;
        let mut out = File::create_new(&file)?;
        let mut hash = Sha256::new();
        let mut received = 0;
        loop {
            let n = response.read(&mut buf)?;
            if n == 0 {
                break;
            }
            received += n as u64;
            ensure!(received <= item.size, "套件超出公告大小");
            out.write_all(&buf[..n])?;
            hash.update(&buf[..n]);
            if last.elapsed() >= Duration::from_millis(180) {
                status(
                    "downloading",
                    (total + received) * 100 / p.bytes,
                    Some(p),
                    "",
                )?;
                last = Instant::now();
            }
        }
        ensure!(
            received == item.size && format!("{:x}", hash.finalize()) == item.sha256,
            "{} 完整性校驗失敗",
            item.name
        );
        out.sync_all()?;
        total += received;
        if item.kind == "board-kernel" {
            board = Some(file)
        } else {
            packages.push(file)
        }
    }
    status("downloading", 100, Some(p), "")?;
    if p.items.iter().any(|a| a.kind == "kernel")
        && fs::read_to_string("/etc/fstab")?
            .lines()
            .filter(|l| !l.trim_start().starts_with('#'))
            .any(|l| l.split_whitespace().nth(1) == Some("/boot"))
    {
        ensure!(
            Command::new("mountpoint")
                .args(["-q", "/boot"])
                .status()?
                .success(),
            "開機分割區尚未掛載"
        );
    }
    let keys = tools.apk_keyring(work.path())?;
    let apk = || {
        let mut cmd = Command::new("apk");
        if let Some(path) = &keys {
            cmd.arg("--keys-dir").arg(path);
        }
        cmd
    };
    let mut cmd = apk();
    cmd.args([
        "--no-network",
        "--repositories-file",
        "/dev/null",
        "--wait",
        "60",
        "--no-progress",
        "--progress-fd",
        "1",
        "add",
    ])
    .args(&packages);
    if !packages.is_empty() {
        let check = apk()
            .args([
                "--no-network",
                "--repositories-file",
                "/dev/null",
                "--simulate",
                "add",
            ])
            .args(&packages)
            .status()?;
        ensure!(check.success(), "套件相依性檢查失敗");
        let verify = apk().arg("verify").args(&packages).status()?;
        ensure!(verify.success(), "APK 簽章無效");
    }
    if let Some(file) = &board {
        ensure!(
            Command::new(tools.board)
                .args(["verify", "/agenticos/release.pub", "TB-X705F"])
                .arg(file)
                .status()?
                .success(),
            "板級核心簽章無效"
        );
    }
    status("installing", 0, Some(p), "")?;
    let span = match (packages.is_empty(), board.is_some()) {
        (true, _) => 0,
        (false, true) => 50,
        (false, false) => 100,
    };
    if !packages.is_empty() {
        install_progress(&mut cmd, p, 0, span)?;
    }
    if let Some(file) = board {
        install_progress(
            Command::new(tools.board).arg("apply-progress").arg(file),
            p,
            span,
            100 - span,
        )?;
    }
    atomic(base, "sequence", p.sequence.to_string().as_bytes())?;
    status("done", 100, Some(p), "")
}
pub fn run(args: Vec<String>) -> Result<()> {
    fs::create_dir_all(STATE)?;
    let lock = File::options()
        .write(true)
        .create(true)
        .truncate(false)
        .open(Path::new(STATE).join("lock"))?;
    ensure!(
        unsafe { libc::flock(lock.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) } == 0,
        "另一個更新作業進行中"
    );
    let result = (|| -> Result<()> {
        let tools = UpdateTools::open()?;
        match args
            .iter()
            .map(String::as_str)
            .collect::<Vec<_>>()
            .as_slice()
        {
            ["check"] => {
                status("checking", 0, None, "")?;
                let p = plan(checked_catalog(true, &tools)?, &tools)?;
                status(
                    if p.items.is_empty() {
                        "current"
                    } else {
                        "available"
                    },
                    0,
                    Some(&p),
                    "",
                )?;
                println!("{} · {} 個更新元件", p.version, p.items.len());
            }
            ["apply", token] => {
                let p = plan(checked_catalog(false, &tools)?, &tools)?;
                ensure!(p.token == *token, "待更新內容已改變，請重新檢查並確認");
                apply(&p, &tools)?;
            }
            _ => bail!("用法：--ota check 或 --ota apply <已確認的計畫識別碼>"),
        }
        Ok(())
    })();
    if let Err(e) = &result {
        status("error", 0, None, &format!("{e:#}"))?;
    }
    result
}
