use crate::{
    package::{MAX_IMAGE, receive, regular, save},
    recovery::{Profile, storage_id},
};
use anyhow::{Context, Result, bail, ensure};
use serde::{Deserialize, Serialize};
use std::{
    env, fs,
    io::{Cursor, Write},
    os::unix::fs::{DirBuilderExt, OpenOptionsExt},
    path::Path,
    process::{Command, Output},
    thread,
    time::{Duration, Instant},
};
use tempfile::NamedTempFile;

#[derive(Serialize, Deserialize)]
struct Binding {
    fastboot_serial: String,
}
#[derive(Serialize, Deserialize)]
struct LastAttempt {
    version: u64,
    digest: String,
}
fn tool(name: &str) -> Command {
    Command::new(env::var_os(name.to_uppercase()).unwrap_or_else(|| name.into()))
}
fn run(cmd: &mut Command) -> Result<Output> {
    let out = cmd.output()?;
    ensure!(
        out.status.success(),
        "工具失敗：{}",
        String::from_utf8_lossy(&out.stderr).trim()
    );
    Ok(out)
}
fn adb_value(args: &[&str]) -> Result<String> {
    let out = run(tool("adb").arg("-d").args(args))?;
    Ok(String::from_utf8(out.stdout)?.trim().into())
}
pub fn bind_linux(profile: &Path, out: &Path) -> Result<()> {
    let profile = Profile::trusted(profile)?;
    ensure!(
        adb_value(&["shell", "getprop", "ro.product.device"])?
            .eq_ignore_ascii_case(&profile.android_device),
        "USB 裝置型號不符"
    );
    let by_name = profile.boot_device.to_str().context("無效的 boot 路徑")?;
    ensure!(
        by_name.starts_with("/dev/block/")
            && by_name
                .bytes()
                .all(|c| c.is_ascii_alphanumeric() || b"/_-.".contains(&c)),
        "無效的 boot 裝置設定"
    );
    let boot = adb_value(&["shell", "readlink", "-f", by_name])?;
    let name = Path::new(&boot)
        .file_name()
        .and_then(|s| s.to_str())
        .context("無法解析 boot 裝置")?;
    ensure!(
        name.bytes().all(|c| c.is_ascii_alphanumeric()),
        "無效的區塊裝置名稱"
    );
    let cid = adb_value(&[
        "shell",
        "cat",
        &format!("/sys/class/block/{name}/../device/cid"),
    ])?;
    save(
        out,
        format!("{}\n", storage_id(&profile.board, &cid)?).as_bytes(),
        false,
    )?;
    println!("已核對 {} 並儲存 Linux 救援所需的裝置指紋。", profile.board);
    Ok(())
}
fn fb(serial: &str) -> Command {
    let mut cmd = tool("fastboot");
    cmd.args(["-s", serial]);
    cmd
}
fn devices() -> Result<Vec<(String, String)>> {
    let result = run(tool("fastboot").args(["devices", "-l"]))?;
    Ok(String::from_utf8(result.stdout)?
        .lines()
        .filter_map(|l| {
            let mut w = l.split_whitespace();
            let sn = w.next()?;
            if w.next() != Some("fastboot") {
                return None;
            }
            Some((
                sn.into(),
                w.find(|s| s.starts_with("usb:")).unwrap_or("").into(),
            ))
        })
        .collect())
}
fn getvar(sn: &str, key: &str) -> Result<String> {
    let out = run(fb(sn).args(["getvar", key]))?;
    let prefix = format!("{key}:");
    [out.stderr, out.stdout]
        .iter()
        .flat_map(|b| std::str::from_utf8(b).unwrap_or("").lines())
        .find_map(|s| s.trim().strip_prefix(&prefix).map(|v| v.trim().to_owned()))
        .context("Fastboot 回覆缺少欄位")
}
fn validate(sn: &str, profile: &Profile) -> Result<()> {
    ensure!(
        devices()?.iter().any(|d| d.0 == sn),
        "找不到配對的 USB Fastboot 裝置"
    );
    ensure!(
        getvar(sn, "product")? == profile.fastboot_product && getvar(sn, "unlocked")? == "yes",
        "Bootloader 平台或解鎖狀態不符"
    );
    let size = getvar(sn, "partition-size:boot")?;
    ensure!(
        u64::from_str_radix(size.strip_prefix("0x").context("無效的分割區容量")?, 16)?
            == profile.boot_bytes,
        "boot 分割區容量不符"
    );
    Ok(())
}
fn known_good(path: &Path, key: &[u8], profile: &Profile) -> Result<Vec<u8>> {
    let bundle = regular(path, profile.boot_bytes.min(MAX_IMAGE) + 4096)?;
    receive(
        Cursor::new(&bundle),
        key,
        &profile.board,
        profile.boot_bytes,
    )?;
    Ok(bundle)
}
pub fn set_baseline(kit: &Path, good: &Path) -> Result<()> {
    let _: Binding = serde_json::from_slice(&regular(&kit.join("binding.json"), 2048)?)?;
    let p = Profile::trusted(&kit.join("board.json"))?;
    let key = regular(&kit.join("release.pub"), 32)?;
    save(&kit.join("good.aos"), &known_good(good, &key, &p)?, false)
}
pub fn pair(profile: &Path, public: &Path, good: Option<&Path>, kit: &Path) -> Result<()> {
    ensure!(!kit.try_exists()?, "救援目錄已存在");
    let raw = regular(profile, 2048)?;
    let profile: Profile = serde_json::from_slice(&raw)?;
    let key = regular(public, 32)?;
    ensure!(key.len() == 32, "公鑰長度不符");
    let bundle = good
        .map(|path| known_good(path, &key, &profile))
        .transpose()?;
    ensure!(
        adb_value(&["shell", "getprop", "ro.product.device"])?
            .eq_ignore_ascii_case(&profile.android_device),
        "ADB 裝置型號不符"
    );
    let port = adb_value(&["get-devpath"])?;
    ensure!(
        port.starts_with("usb:") && port.len() > 4,
        "需要可辨識實體埠的 USB ADB 連線"
    );
    run(tool("adb").args(["-d", "reboot", "bootloader"]))?;
    let until = Instant::now() + Duration::from_secs(45);
    let sn = loop {
        if let Some((sn, _)) = devices()?.into_iter().find(|d| d.1 == port) {
            break sn;
        }
        if Instant::now() >= until {
            bail!("指定 USB 埠未進入 Fastboot，請在平板選擇正常開機");
        }
        thread::sleep(Duration::from_millis(300));
    };
    let verified = validate(&sn, &profile);
    let reboot = run(fb(&sn).arg("reboot"));
    verified?;
    reboot?;
    let until = Instant::now() + Duration::from_secs(150);
    loop {
        if adb_value(&["get-devpath"])
            .as_ref()
            .is_ok_and(|p| p == &port)
            && adb_value(&["shell", "getprop", "sys.boot_completed"])
                .as_deref()
                .ok()
                == Some("1")
            && adb_value(&["shell", "getprop", "ro.product.device"])
                .is_ok_and(|d| d.eq_ignore_ascii_case(&profile.android_device))
        {
            break;
        }
        ensure!(Instant::now() < until, "平板尚未回到可確認的 Android");
        thread::sleep(Duration::from_secs(1));
    }
    let parent = crate::package::directory(kit);
    let tmp = tempfile::tempdir_in(parent)?;
    save(&tmp.path().join("board.json"), &raw, false)?;
    save(&tmp.path().join("release.pub"), &key, false)?;
    if let Some(bundle) = bundle {
        save(&tmp.path().join("good.aos"), &bundle, false)?;
    }
    save(
        &tmp.path().join("binding.json"),
        &serde_json::to_vec(&Binding {
            fastboot_serial: sn,
        })?,
        false,
    )?;
    // kit 內只含此配對裝置的回復套件與公開驗章金鑰。
    fs::DirBuilder::new().mode(0o700).create(kit)?;
    if let Err(e) = fs::rename(tmp.path(), kit) {
        let _ = fs::remove_dir(kit);
        return Err(e.into());
    }
    fs::File::open(parent)?.sync_all()?;
    Ok(())
}
pub fn flash(kit: &Path, candidate: Option<&Path>) -> Result<()> {
    let lock = fs::OpenOptions::new()
        .write(true)
        .create(true)
        .truncate(false)
        .mode(0o600)
        .open(kit.join("lock"))?;
    lock.try_lock().context("另一個 USB 更新正在執行")?;
    let p = Profile::trusted(&kit.join("board.json"))?;
    let binding: Binding = serde_json::from_slice(&regular(&kit.join("binding.json"), 2048)?)?;
    let key = regular(&kit.join("release.pub"), 32)?;
    let good = receive(
        fs::File::open(kit.join("good.aos"))
            .context("請先執行 usb-baseline 加入已知可開機的救援套件")?,
        &key,
        &p.board,
        p.boot_bytes,
    )?;
    let pkg = if let Some(path) = candidate {
        let next = receive(fs::File::open(path)?, &key, &p.board, p.boot_bytes)?;
        ensure!(
            next.manifest.version > good.manifest.version,
            "更新版本須高於救援套件"
        );
        let journal = kit.join("last-attempt.json");
        if journal.try_exists()? {
            let last: LastAttempt = serde_json::from_slice(&regular(&journal, 2048)?)?;
            ensure!(
                next.manifest.version > last.version
                    || next.manifest.version == last.version && next.manifest.sha256 == last.digest,
                "USB 版本倒退或同版內容不符"
            );
        }
        next
    } else {
        good
    };
    validate(&binding.fastboot_serial, &p)?;
    let mut image = NamedTempFile::new()?;
    image.write_all(&pkg.image)?;
    image.as_file().set_len(p.boot_bytes)?;
    image.flush()?;
    image.as_file().sync_all()?;
    if candidate.is_some() {
        save(
            &kit.join("last-attempt.json"),
            &serde_json::to_vec(&LastAttempt {
                version: pkg.manifest.version,
                digest: pkg.manifest.sha256,
            })?,
            true,
        )?;
    }
    run(fb(&binding.fastboot_serial)
        .args(["flash", "boot"])
        .arg(image.path()))?;
    run(fb(&binding.fastboot_serial).arg("reboot"))?;
    println!("Fastboot 已接受配對裝置的 boot 映像並重新啟動，請核對實際開機結果。");
    Ok(())
}
