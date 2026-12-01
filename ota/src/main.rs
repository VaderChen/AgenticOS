mod boot_image;
mod fastboot;
mod package;
mod recovery;

use anyhow::{Result, bail, ensure};
use package::{MAX_IMAGE, Package, receive, regular};
use recovery::{CONFIG, Profile, Recovery};
use reqwest::{Certificate, Url, blocking::Client, redirect::Policy};
use std::{env, fs::File, io, path::Path, thread, time::Duration};

const HELP: &str = "AgenticOS 更新工具
  keygen <新金鑰目錄>
  linux-boot <原廠 boot> <原廠 recovery> <實機 recovery 識別值> <Linux initramfs.gz> <新 boot 映像>
  sign-boot <未簽署 boot> <擁有者 RSA PKCS8> <擁有者 X509 DER> <新的 AVB1 boot>
  pack <私鑰> <板型> <遞增版本> <裝置專用的 boot 映像> <新套件>
  verify <公鑰> <板型> <套件>
  extract <公鑰> <板型> <套件> <新的映像檔>
  bind-linux <板型設定> <新裝置指紋檔>    透過 USB 唯讀配對，供 Linux recovery 識別此平板
  usb-pair <板型設定> <公鑰> [已知可開機的簽章套件] <新救援目錄>
  usb-baseline <配對救援目錄> <已知可開機的簽章套件>    在主機離線加入救援版本
  usb-update <配對救援目錄> <更新套件>    寫入已配對實機的 boot 並重新啟動
  usb-restore <配對救援目錄>    寫入已配對實機的 boot 並重新啟動
  sandbox-init <新目錄> <板型> <公鑰> <普通檔案模擬的完整 boot>
  [--sandbox <目錄>] status | recover | rollback | confirm <版本>
  [--sandbox <目錄>] apply <套件或 -> | adopt <已開機驗證的套件或 -> | pull <HTTPS 網址>
  [--sandbox <目錄>] export <新的備份檔>
  auto     在獨立 recovery 啟動時回復中斷的交易，並從預設 HTTPS 網址取得更新";

fn config(sandbox: Option<&Path>) -> &Path {
    sandbox.unwrap_or(Path::new(CONFIG))
}
fn local_package(source: &str, key: &[u8], p: &Profile) -> Result<Package> {
    if source == "-" {
        receive(io::stdin().lock(), key, &p.board, p.boot_bytes)
    } else {
        receive(File::open(source)?, key, &p.board, p.boot_bytes)
    }
}
fn https(endpoint: &str, config: &Path) -> Result<reqwest::blocking::Response> {
    let url = Url::parse(endpoint)?;
    ensure!(
        url.scheme() == "https"
            && url.has_host()
            && url.username().is_empty()
            && url.password().is_none()
            && url.fragment().is_none(),
        "更新來源需為 HTTPS 網址"
    );
    let mut client = Client::builder()
        .https_only(true)
        .redirect(Policy::none())
        .connect_timeout(Duration::from_secs(12))
        .timeout(Duration::from_secs(180));
    let ca = config.join("ca.pem");
    if ca.try_exists()? {
        client = client.add_root_certificate(Certificate::from_pem(&regular(&ca, 65536)?)?);
    }
    let response = client.build()?.get(url).send()?;
    ensure!(
        response.status() == reqwest::StatusCode::OK,
        "更新端點回覆 {}",
        response.status()
    );
    Ok(response)
}
fn apply(sandbox: Option<&Path>, source: &str, network: bool, auto: bool) -> Result<()> {
    let dir = config(sandbox);
    let profile = Profile::trusted(&dir.join("board.json"))?;
    let key = regular(&dir.join("release.pub"), 32)?;
    // 接收時不佔用目標或交易鎖，斷線不會干擾另一條救援通道。
    let package: Package = if network {
        receive(
            https(source, dir)?,
            &key,
            &profile.board,
            profile.boot_bytes,
        )?
    } else {
        local_package(source, &key, &profile)?
    };
    let mut device = Recovery::open(sandbox)?;
    ensure!(
        device.key == key
            && device.profile.board == profile.board
            && device.profile.boot_bytes == profile.boot_bytes,
        "接收期間裝置設定已變更"
    );
    device.recover()?;
    if auto && !device.eligible(package.manifest.version) {
        return Ok(());
    }
    let version = package.manifest.version;
    device.apply(package)?;
    println!("版本 {version} 已寫入並讀回核對，等待實際開機確認。");
    Ok(())
}
fn auto() -> Result<()> {
    let mut repaired = false;
    loop {
        if !repaired {
            match Recovery::open(None).and_then(|mut r| r.recover()) {
                Ok(()) => repaired = true,
                Err(e) => {
                    eprintln!("等候 recovery 掛載備份區或回復交易：{e:#}");
                    thread::sleep(Duration::from_secs(10));
                    continue;
                }
            }
        }
        let channel = Path::new(CONFIG).join("channel");
        if !channel.try_exists()? {
            return Ok(());
        }
        let source = String::from_utf8(regular(&channel, 2048)?)?;
        match apply(None, source.trim(), true, true) {
            Ok(()) => return Ok(()),
            Err(e) => {
                eprintln!("網路更新未完成，將重試：{e:#}");
                thread::sleep(Duration::from_secs(30));
            }
        }
    }
}
fn main() -> Result<()> {
    let args: Vec<String> = env::args().skip(1).collect();
    let (sandbox, args) = match args.as_slice() {
        [flag, dir, rest @ ..] if flag == "--sandbox" => (Some(Path::new(dir)), rest),
        x => (None, x),
    };
    let words: Vec<&str> = args.iter().map(String::as_str).collect();
    match words.as_slice() {
        [] | ["-h" | "--help"] => println!("{HELP}"),
        ["sign-boot", boot, key, cert, out] if sandbox.is_none() => {
            boot_image::sign(boot.as_ref(), key.as_ref(), cert.as_ref(), out.as_ref())?
        }
        ["linux-boot", boot, recovery, id, root, out] if sandbox.is_none() => boot_image::repack(
            boot.as_ref(),
            recovery.as_ref(),
            id,
            root.as_ref(),
            out.as_ref(),
        )?,
        ["keygen", dir] if sandbox.is_none() => package::keygen(dir.as_ref())?,
        ["pack", key, board, v, src, out] if sandbox.is_none() => {
            package::pack(key.as_ref(), board, v.parse()?, src.as_ref(), out.as_ref())?
        }
        ["bind-linux", profile, out] if sandbox.is_none() => {
            fastboot::bind_linux(profile.as_ref(), out.as_ref())?
        }
        ["usb-pair", prof, key, kit] if sandbox.is_none() => {
            fastboot::pair(prof.as_ref(), key.as_ref(), None, kit.as_ref())?
        }
        ["usb-pair", prof, key, good, kit] if sandbox.is_none() => fastboot::pair(
            prof.as_ref(),
            key.as_ref(),
            Some(good.as_ref()),
            kit.as_ref(),
        )?,
        ["usb-baseline", kit, good] if sandbox.is_none() => {
            fastboot::set_baseline(kit.as_ref(), good.as_ref())?
        }
        ["usb-restore", kit] if sandbox.is_none() => fastboot::flash(kit.as_ref(), None)?,
        ["usb-update", kit, pkg] if sandbox.is_none() => {
            fastboot::flash(kit.as_ref(), Some(pkg.as_ref()))?
        }
        ["verify", key, board, file] | ["extract", key, board, file, _] if sandbox.is_none() => {
            let p = receive(
                File::open(file)?,
                &regular(key.as_ref(), 32)?,
                board,
                MAX_IMAGE,
            )?;
            if let ["extract", _, _, _, out] = words.as_slice() {
                package::save(out.as_ref(), &p.image, false)?;
            }
            println!("{}", serde_json::to_string(&p.manifest)?);
        }
        ["sandbox-init", dir, board, key, base] if sandbox.is_none() => {
            recovery::sandbox_init(dir.as_ref(), board, key.as_ref(), base.as_ref())?
        }
        ["auto"] if sandbox.is_none() => auto()?,
        ["apply", source] => apply(sandbox, source, false, false)?,
        ["pull", url] => apply(sandbox, url, true, false)?,
        ["adopt", source] => {
            let mut device = Recovery::open(sandbox)?;
            let pkg = local_package(source, &device.key, &device.profile)?;
            device.adopt(pkg)?;
            println!("已核對完整 boot 內容並登記為可開機版本。");
        }
        ["status"] => println!(
            "{}",
            serde_json::to_string_pretty(&Recovery::open(sandbox)?.state)?
        ),
        ["rollback"] => Recovery::open(sandbox)?.rollback()?,
        ["confirm", v] => Recovery::open(sandbox)?.confirm(v.parse()?)?,
        ["recover"] => Recovery::open(sandbox)?.recover()?,
        ["export", out] => Recovery::open(sandbox)?.export(Path::new(out))?,
        _ => bail!("參數不符\n{HELP}"),
    }
    Ok(())
}
