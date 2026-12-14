//! 即使驅動尚未建立網路介面，也可檢查 PCI 與無線開關。
use anyhow::Result;
use serde::Serialize;
use std::{
    ffi::CString,
    fs,
    io::{BufRead, BufReader},
    path::{Path, PathBuf},
};

#[derive(Serialize)]
struct Controller {
    slot: String,
    pci_id: Option<String>,
    driver: Option<String>,
    interfaces: Vec<String>,
    state: &'static str,
    modules: Vec<Module>,
}
#[derive(Serialize)]
struct Module {
    name: String,
    loaded: bool,
}
#[derive(Serialize)]
struct Switch {
    id: String,
    soft_blocked: Option<bool>,
    hard_blocked: Option<bool>,
}
#[derive(Serialize)]
struct Report {
    wireless_interfaces: Vec<String>,
    pci_candidates: Option<Vec<Controller>>,
    wlan_switches: Option<Vec<Switch>>,
    aliases_available: bool,
    truncated: bool,
}
fn read(p: &Path, key: &str) -> Option<String> {
    Some(fs::read_to_string(p.join(key)).ok()?.trim().to_owned())
}
fn entries(p: &Path) -> std::io::Result<Vec<PathBuf>> {
    let mut v = fs::read_dir(p)?
        .map(|e| e.map(|x| x.path()))
        .collect::<std::io::Result<Vec<_>>>()?;
    v.sort_unstable();
    Ok(v)
}
fn name(p: &Path) -> String {
    p.file_name()
        .unwrap_or_default()
        .to_string_lossy()
        .into_owned()
}
fn bit(p: &Path, key: &str) -> Option<bool> {
    match read(p, key)?.as_str() {
        "1" => Some(true),
        "0" => Some(false),
        _ => None,
    }
}
fn id(p: &Path, key: &str) -> Option<u16> {
    u16::from_str_radix(read(p, key)?.strip_prefix("0x")?, 16).ok()
}
fn diagnose(sys: &Path, aliases: &Path) -> Result<Report> {
    const LIMIT: usize = 32;
    let mut truncated = false;
    let mut wireless_interfaces = entries(&sys.join("class/net"))?
        .into_iter()
        .filter(|p| p.join("phy80211").exists() || p.join("wireless").is_dir())
        .map(|p| name(&p))
        .collect::<Vec<_>>();
    let wlan_switches = entries(&sys.join("class/rfkill")).ok().map(|paths| {
        let mut v = paths
            .iter()
            .filter(|p| read(p, "type").as_deref() == Some("wlan"))
            .map(|p| Switch {
                id: name(p),
                soft_blocked: bit(p, "soft"),
                hard_blocked: bit(p, "hard"),
            })
            .collect::<Vec<_>>();
        truncated |= v.len() > LIMIT;
        v.truncate(LIMIT);
        v
    });
    let mut pending = Vec::new();
    let mut pci_candidates = entries(&sys.join("bus/pci/devices")).ok().map(|paths| {
        let mut v = Vec::new();
        for p in paths {
            let Some(class) = read(&p, "class") else {
                continue;
            };
            let mut interfaces = wireless_interfaces
                .iter()
                .filter(|i| p.join("net").join(i).exists())
                .cloned()
                .collect::<Vec<_>>();
            interfaces.truncate(LIMIT);
            // 0280 也可能是其他網路控制器，不據此認定是 Wi-Fi。
            if interfaces.is_empty() && !class.starts_with("0x0280") && !class.starts_with("0x0d") {
                continue;
            }
            if v.len() == LIMIT {
                truncated = true;
                break;
            }
            let driver = fs::read_link(p.join("driver")).ok().map(|d| name(&d));
            let state = if !interfaces.is_empty() {
                "interface_present"
            } else if driver.is_some() {
                "bound_no_interface"
            } else {
                "unbound"
            };
            if driver.is_none()
                && let Some(alias) = read(&p, "modalias").and_then(|a| CString::new(a).ok())
            {
                pending.push((v.len(), alias));
            }
            let pci_id = id(&p, "vendor")
                .zip(id(&p, "device"))
                .map(|(a, b)| format!("{a:04x}:{b:04x}"));
            v.push(Controller {
                slot: name(&p),
                pci_id,
                driver,
                interfaces,
                state,
                modules: vec![],
            });
        }
        v
    });
    truncated |= wireless_interfaces.len() > LIMIT;
    wireless_interfaces.truncate(LIMIT);
    let mut aliases_available = aliases.is_file();
    if !pending.is_empty()
        && let Some(devices) = pci_candidates.as_mut()
    {
        aliases_available = match fs::File::open(aliases) {
            Err(_) => false,
            Ok(file) => {
                for line in BufReader::new(file).lines() {
                    let line = line?;
                    let Some(rest) = line.strip_prefix("alias pci:") else {
                        continue;
                    };
                    let Some((pattern, module)) = rest.split_once(' ') else {
                        continue;
                    };
                    let module = module.trim().replace('-', "_");
                    if !module
                        .bytes()
                        .all(|b| b.is_ascii_alphanumeric() || b == b'_')
                        || module.is_empty()
                    {
                        continue;
                    }
                    let pattern = CString::new(format!("pci:{pattern}"))?;
                    for (i, alias) in &pending {
                        // 兩個字串都由 CString 持有，呼叫期間有效。
                        if unsafe { libc::fnmatch(pattern.as_ptr(), alias.as_ptr(), 0) } != 0 {
                            continue;
                        }
                        let list = &mut devices[*i].modules;
                        if list.iter().any(|m| m.name == module) {
                            continue;
                        }
                        if list.len() == 8 {
                            truncated = true;
                            continue;
                        }
                        list.push(Module {
                            name: module.clone(),
                            loaded: sys.join("module").join(&module).is_dir(),
                        });
                    }
                }
                true
            }
        }
    }
    Ok(Report {
        wireless_interfaces,
        pci_candidates,
        wlan_switches,
        aliases_available,
        truncated,
    })
}
// 桌面只需一行。若有多張候選卡，不任意挑選其中一張。
fn ui_event(report: &Report) -> String {
    let switches = report.wlan_switches.as_deref().unwrap_or_default();
    if !switches.is_empty() && switches.iter().all(|s| s.hard_blocked == Some(true)) {
        return "hard".into();
    }
    if !switches.is_empty() && switches.iter().all(|s| s.soft_blocked == Some(true)) {
        return "soft".into();
    }
    if report.wireless_interfaces.is_empty()
        && !report.truncated
        && let Some([d]) = report.pci_candidates.as_deref()
        && let Some(id) = &d.pci_id
    {
        let module = match d.modules.as_slice() {
            [m] => Some(&m.name),
            _ => None,
        };
        let driver = d.driver.as_ref().or(module).map_or("", String::as_str);
        return format!("{}\t{}\t{}", d.state, id, driver);
    }
    "none".into()
}

#[cfg(target_os = "linux")]
pub(super) fn print(args: &[String]) -> Result<()> {
    anyhow::ensure!(
        args.is_empty() || args == ["--json"] || args == ["--ui-events"],
        "用法：agenticos-monitor wifi-diagnostics [--json]"
    );
    let release = fs::read_to_string("/proc/sys/kernel/osrelease")?;
    let report = diagnose(
        Path::new("/sys"),
        &Path::new("/lib/modules")
            .join(release.trim())
            .join("modules.alias"),
    )?;
    if args == ["--ui-events"] {
        println!("{}", ui_event(&report));
        return Ok(());
    }
    if !args.is_empty() {
        println!("{}", serde_json::to_string(&report)?);
        return Ok(());
    }
    println!(
        "無線介面  {}",
        if report.wireless_interfaces.is_empty() {
            "未偵測到".into()
        } else {
            report.wireless_interfaces.join("、")
        }
    );
    if let Some(devices) = report.pci_candidates {
        if devices.is_empty() {
            println!("未偵測到 PCI 無線候選裝置");
        }
        for d in devices {
            let status = match d.state {
                "unbound" => "驅動未綁定",
                "bound_no_interface" => "已綁定，未建立無線介面",
                _ => "已建立無線介面",
            };
            println!(
                "PCI 候選裝置  {}  {}  {}  {}  {}",
                d.slot,
                d.pci_id.as_deref().unwrap_or("—"),
                status,
                d.driver.as_deref().unwrap_or("—"),
                d.interfaces.join("、")
            );
            for m in d.modules {
                println!(
                    "  候選模組  {}  {}",
                    m.name,
                    if m.loaded { "已載入" } else { "未載入" }
                )
            }
        }
    } else {
        println!("無法讀取 PCI 清單")
    }
    if !report.aliases_available {
        println!("無法讀取核心模組別名表")
    }
    let blocked = |v| match v {
        Some(true) => "封鎖",
        Some(false) => "未封鎖",
        None => "未知",
    };
    if let Some(switches) = report.wlan_switches {
        for s in switches {
            println!(
                "{}  硬體{}  軟體{}",
                s.id,
                blocked(s.hard_blocked),
                blocked(s.soft_blocked)
            )
        }
    } else {
        println!("無法讀取無線開關")
    }
    if report.truncated {
        println!("僅列出部分結果")
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::symlink;

    #[test]
    fn loaded_module_is_not_a_binding() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let root = dir.path();
        let aliases = root.join("modules.alias");
        let pci = root.join("bus/pci/devices");
        let slot = pci.join("0000:08:00.0");
        for d in [
            &slot,
            &pci.join("0000:07:00.0"),
            &root.join("class/net/eth0"),
            &root.join("module/mt7925e"),
        ] {
            fs::create_dir_all(d)?;
        }
        fs::write(pci.join("0000:07:00.0/class"), "0x020000")?;
        fs::write(slot.join("class"), "0x028000\n")?;
        fs::write(slot.join("vendor"), "0x14c3")?;
        fs::write(slot.join("device"), "0x7925")?;
        fs::write(
            slot.join("modalias"),
            "pci:v000014C3d00007925sv00001A3Bsd00006000bc02sc80i00\n",
        )?;
        fs::write(
            &aliases,
            "alias pci:v000014C3d00000717sv*sd*bc*sc*i* other\nalias pci:v000014C3d00007925sv*sd*bc*sc*i* mt7925e\n",
        )?;
        let report = diagnose(root, &aliases)?;
        assert_eq!(ui_event(&report), "unbound\t14c3:7925\tmt7925e");
        let v = report.pci_candidates.unwrap();
        assert_eq!(v.len(), 1);
        assert_eq!(v[0].pci_id.as_deref(), Some("14c3:7925"));
        assert_eq!(v[0].state, "unbound");
        assert_eq!(v[0].modules.len(), 1);
        assert!(v[0].modules[0].loaded);
        symlink(root.join("module/mt7925e"), slot.join("driver"))?;
        assert_eq!(
            diagnose(root, &aliases)?.pci_candidates.unwrap()[0].state,
            "bound_no_interface"
        );
        fs::create_dir_all(root.join("class/net/wlan0/wireless"))?;
        fs::create_dir_all(slot.join("net/wlan0"))?;
        let v = diagnose(root, &aliases)?.pci_candidates.unwrap();
        assert_eq!(v[0].state, "interface_present");
        assert_eq!(v[0].interfaces, ["wlan0"]);
        Ok(())
    }

    #[test]
    fn non_pci_and_blocked_radios() -> Result<()> {
        let dir = tempfile::tempdir()?;
        let root = dir.path();
        fs::create_dir_all(root.join("class/net/wlx0/phy80211"))?;
        for (id, kind) in [("rfkill0", "bluetooth"), ("rfkill1", "wlan")] {
            let p = root.join("class/rfkill").join(id);
            fs::create_dir_all(&p)?;
            fs::write(p.join("type"), kind)?;
            fs::write(p.join("hard"), "1")?;
        }
        let report = diagnose(root, &root.join("missing"))?;
        assert!(!report.aliases_available);
        assert!(report.pci_candidates.is_none());
        assert_eq!(report.wireless_interfaces, ["wlx0"]);
        assert_eq!(ui_event(&report), "hard");
        let v = report.wlan_switches.unwrap();
        assert_eq!(v.len(), 1);
        assert_eq!(v[0].hard_blocked, Some(true));
        assert_eq!(v[0].soft_blocked, None);
        Ok(())
    }
}
