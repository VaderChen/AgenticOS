//! 為安裝精靈與 OTA 選擇同一份 Linux 圖形驅動套件。
use anyhow::{Result, ensure};
use std::{collections::BTreeSet, fs, path::Path, process::Command};

const PROFILES: &str = include_str!("../../../linux/installer/graphics-apk.tsv");

struct Profile {
    id: &'static str,
    arch: &'static str,
    device: &'static str,
    drivers: &'static str,
    packages: &'static str,
}

fn profiles(arch: &str) -> impl Iterator<Item = Profile> + '_ {
    PROFILES.lines().filter_map(move |line| {
        if line.is_empty() || line.starts_with('#') {
            return None;
        }
        let mut fields = line.split('\t');
        let profile = Profile {
            id: fields.next()?,
            arch: fields.next()?,
            device: fields.next()?,
            drivers: fields.next()?,
            packages: fields.next()?,
        };
        (profile.arch == "any" || profile.arch == arch).then_some(profile)
    })
}

fn detect(
    sys: &Path,
    arch: &str,
    mut resolve_drivers: impl FnMut(&str) -> Option<String>,
) -> BTreeSet<&'static str> {
    let profiles: Vec<_> = profiles(arch).collect();
    let mut matched = BTreeSet::new();
    for (bus, prefix) in [("pci", "pci:"), ("platform", "of:"), ("virtio", "virtio:")] {
        if bus == "platform" && arch != "aarch64" {
            continue;
        }
        let Ok(devices) = fs::read_dir(sys.join("bus").join(bus).join("devices")) else {
            continue;
        };
        for entry in devices.flatten() {
            let device = entry.path();
            let identity = match bus {
                "pci" => {
                    if !fs::read_to_string(device.join("class"))
                        .is_ok_and(|value| value.trim().starts_with("0x03"))
                    {
                        continue;
                    }
                    fs::read_to_string(device.join("vendor"))
                }
                "virtio" => fs::read_to_string(device.join("device"))
                    .map(|identity| format!("virtio:{}", identity.trim())),
                _ => fs::read_to_string(device.join("of_node/compatible")),
            };
            let Ok(identity) = identity else { continue };
            let Some(profile) = profiles.iter().find(|profile| match bus {
                "platform" => {
                    profile.device.contains(',')
                        && identity
                            .split('\0')
                            .any(|part| part.starts_with(profile.device))
                }
                _ => identity.trim() == profile.device,
            }) else {
                continue;
            };
            if matched.contains(profile.id) {
                continue;
            }
            let expects = |name: &str| profile.drivers.split(',').any(|driver| driver == name);
            let bound = fs::read_link(device.join("driver"));
            let compatible = if let Ok(bound) = bound {
                // 已有指定的驅動（例如 VFIO 或 NVIDIA 官方驅動）時尊重現況。
                bound
                    .file_name()
                    .and_then(|name| name.to_str())
                    .is_some_and(expects)
            } else {
                // 韌體欠缺時裝置可能尚未綁定，只解析別名，不載入核心模組。
                fs::read_to_string(device.join("modalias")).is_ok_and(|value| {
                    let alias = value.trim();
                    alias.starts_with(prefix)
                        && alias.len() <= 512
                        && alias.bytes().all(|byte| byte.is_ascii_graphic())
                        && resolve_drivers(alias)
                            .is_some_and(|drivers| drivers.split_whitespace().any(expects))
                })
            };
            if compatible {
                matched.insert(profile.id);
            }
        }
    }
    matched
}

pub(super) fn detected(arch: &str) -> BTreeSet<&'static str> {
    // P10 有獨立的 KGSL／Adreno 驅動與開機映像。
    if fs::read_to_string("/etc/tablet-board").is_ok_and(|value| value.trim() == "BOARD=TB-X705F") {
        return BTreeSet::new();
    }
    detect(Path::new("/sys"), arch, |alias| {
        let output = Command::new("modprobe").args(["-R", alias]).output().ok()?;
        output
            .status
            .success()
            .then(|| String::from_utf8_lossy(&output.stdout).into_owned())
    })
}

pub(super) fn run(args: &[String]) -> Result<()> {
    const USAGE: &str = "用法  agenticos --graphics-drivers [--packages]";
    if args == ["--help"] || args == ["-h"] {
        println!("{USAGE}");
        return Ok(());
    }
    ensure!(args.is_empty() || args == ["--packages"], "{USAGE}");
    let arch = std::env::consts::ARCH;
    let matched = detected(arch);
    if args.is_empty() {
        for profile in matched {
            println!("{profile}");
        }
    } else {
        let mut packages = BTreeSet::new();
        for profile in profiles(arch).filter(|profile| matched.contains(profile.id)) {
            packages.extend(profile.packages.split_ascii_whitespace());
        }
        for package in packages {
            println!("{package}");
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn finds_hybrid_pci_gpus_without_replacing_existing_bindings() -> Result<()> {
        let tree = tempfile::tempdir()?;
        let sys = tree.path().join("bus/pci/devices");
        let amd = sys.join("0000:c5:00.0");
        let intel = sys.join("0000:00:02.0");
        let nvidia = sys.join("0000:01:00.0");
        let audio = sys.join("0000:01:00.1");
        for (device, vendor, class) in [
            (&amd, "0x1002", "0x030000"),
            (&intel, "0x8086", "0x030000"),
            (&nvidia, "0x10de", "0x030200"),
            (&audio, "0x10de", "0x040300"),
        ] {
            fs::create_dir_all(device)?;
            fs::write(device.join("vendor"), format!("{vendor}\n"))?;
            fs::write(device.join("class"), class)?;
        }
        fs::write(amd.join("modalias"), "pci:v00001002d00001586bc03sc00i00\n")?;
        std::os::unix::fs::symlink("../../drivers/xe", intel.join("driver"))?;
        std::os::unix::fs::symlink("../../drivers/nvidia", nvidia.join("driver"))?;
        let check = |alias: &str| {
            assert!(alias.starts_with("pci:v00001002"));
            Some("amdgpu".into())
        };
        assert_eq!(
            detect(tree.path(), "x86_64", check),
            BTreeSet::from(["amd-vulkan", "intel-vulkan"])
        );
        assert_eq!(
            detect(tree.path(), "aarch64", check),
            BTreeSet::from(["amd-vulkan"])
        );
        fs::remove_file(nvidia.join("driver"))?;
        fs::write(nvidia.join("modalias"), "pci:v000010DEd00002803bc03sc02i00")?;
        assert_eq!(
            detect(tree.path(), "x86_64", |alias| {
                alias.starts_with("pci:v000010DE").then(|| "nouveau".into())
            }),
            BTreeSet::from(["intel-vulkan", "nvidia-vulkan"])
        );
        Ok(())
    }

    #[test]
    fn finds_device_tree_gpus_without_matching_unrelated_platform_drivers() -> Result<()> {
        let tree = tempfile::tempdir()?;
        let platform = tree.path().join("bus/platform/devices");
        for (id, compatible, driver) in [
            (
                "mali",
                "rockchip,rk3588-mali\0arm,mali-valhall-csf\0",
                "panthor",
            ),
            ("adreno", "qcom,adreno-740.1\0", "msm"),
            ("panel", "qcom,display-subsystem\0", "msm_drm"),
        ] {
            let device = platform.join(id);
            fs::create_dir_all(device.join("of_node"))?;
            fs::write(device.join("of_node/compatible"), compatible)?;
            if id == "mali" {
                fs::write(
                    device.join("modalias"),
                    "of:NgpuT(null)Carm,mali-valhall-csf",
                )?;
            } else {
                std::os::unix::fs::symlink(
                    format!("../../drivers/{driver}"),
                    device.join("driver"),
                )?;
            }
        }
        assert_eq!(
            detect(tree.path(), "aarch64", |alias| {
                assert!(alias.ends_with("arm,mali-valhall-csf"));
                Some("panthor".into())
            }),
            BTreeSet::from(["mali-vulkan", "snapdragon-vulkan"])
        );
        assert!(detect(tree.path(), "x86_64", |_| unreachable!()).is_empty());
        Ok(())
    }

    #[test]
    fn detects_virtio_gpu_without_treating_other_virtio_devices_as_graphics() -> Result<()> {
        let tree = tempfile::tempdir()?;
        let virtio = tree.path().join("bus/virtio/devices");
        let storage = virtio.join("virtio0");
        fs::create_dir_all(&storage)?;
        fs::write(storage.join("device"), "0x0002\n")?;
        assert!(detect(tree.path(), "x86_64", |_| unreachable!()).is_empty());
        let gpu = virtio.join("virtio1");
        fs::create_dir_all(&gpu)?;
        fs::write(gpu.join("device"), "0x0010\n")?;
        std::os::unix::fs::symlink("../drivers/virtio_gpu", gpu.join("driver"))?;
        for arch in ["aarch64", "x86_64"] {
            assert_eq!(
                detect(tree.path(), arch, |_| unreachable!()),
                BTreeSet::from(["virtio-vulkan"])
            );
        }
        Ok(())
    }
}
