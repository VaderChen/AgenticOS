//! NVIDIA 官方驅動的字元裝置對應與運算程序記憶體快照。
use super::super::gpu_devices::pci_address;
use std::{
    collections::BTreeMap,
    fs::{self, File},
    io::Read,
    os::unix::fs::MetadataExt,
    path::{Path, PathBuf},
    process::Command,
    time::{Duration, Instant},
};

pub(super) const MAJOR: u32 = 195;
// 核心 include/linux/proc_ns.h 的 PROC_PID_INIT_INO。
const INITIAL_PID_NAMESPACE: u64 = 0xefff_fffc;

pub(super) fn device_minors(root: &Path) -> BTreeMap<u32, String> {
    let Ok(entries) = fs::read_dir(root) else {
        return BTreeMap::new();
    };
    entries
        .take(64)
        .flatten()
        .filter_map(|entry| {
            let pci = pci_address(entry.file_name().to_str()?)?;
            let mut info = String::new();
            File::open(entry.path().join("information"))
                .ok()?
                .take(4096)
                .read_to_string(&mut info)
                .ok()?;
            let minor = info.lines().find_map(|line| {
                line.strip_prefix("Device Minor:")?
                    .trim()
                    .parse::<u32>()
                    .ok()
            })?;
            (minor < 254).then_some((minor, pci))
        })
        .collect()
}

pub(super) fn executable() -> Option<PathBuf> {
    // nvidia-smi 回報主機 PID，容器的 PID 不能直接同表配對。
    fs::metadata("/proc/self/ns/pid")
        .ok()
        .filter(|metadata| metadata.ino() == INITIAL_PID_NAMESPACE)?;
    crate::process::executable("nvidia-smi")
}

pub(super) fn reading_deadline() -> Instant {
    Instant::now() + Duration::from_millis(800)
}

pub(super) fn compute_bytes(
    executable: &Path,
    sysfs: &Path,
    address: &str,
    pid: u32,
    deadline: Instant,
) -> Option<u64> {
    let device = sysfs.join("bus/pci/devices").join(address);
    if fs::read_link(device.join("driver")).ok()?.file_name()? != "nvidia"
        || fs::read_to_string(device.join("power/runtime_status"))
            .is_ok_and(|state| matches!(state.trim(), "suspended" | "suspending"))
    {
        return None;
    }
    let mut command = Command::new(executable);
    crate::process::stop_with_parent(&mut command);
    command.env_clear().env("LC_ALL", "C").args([
        "--id",
        address,
        "--query-compute-apps=pid,used_gpu_memory",
        "--format=csv,noheader,nounits",
    ]);
    let (status, output) =
        crate::process::bounded_output(&mut command, &[], None, 64 * 1024, Some(deadline)).ok()?;
    if !status.success() {
        return None;
    }
    parse_memory(std::str::from_utf8(&output).ok()?, pid)
}

fn parse_memory(csv: &str, pid: u32) -> Option<u64> {
    let mut matching = csv.lines().filter_map(|line| {
        let (id, value) = line.split_once(',')?;
        (id.trim().parse::<u32>().ok()? == pid).then(|| value.trim())
    });
    let value = matching.next()?;
    // 同張卡若對同一個 PID 回傳多列，無法從這兩欄判斷是否重複計量。
    if matching.next().is_some() {
        return None;
    }
    value.parse::<u64>().ok()?.checked_mul(1024 * 1024)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::{PermissionsExt, symlink};

    #[test]
    fn report_preserves_zero_and_ignores_other_or_ambiguous_processes() {
        let csv = "3, 8192\n19, 63\n21, 0\n24, [N/A]\n25, 8\n25, 16\n";
        assert_eq!(parse_memory(csv, 19), Some(63 * 1024 * 1024));
        assert_eq!(parse_memory(csv, 21), Some(0));
        for missing in [24, 25, 26] {
            assert_eq!(parse_memory(csv, missing), None);
        }
        assert_eq!(parse_memory("21, 18446744073709551615\n", 21), None);
    }

    #[test]
    fn selects_pci_adapter_and_skips_a_suspended_gpu() -> anyhow::Result<()> {
        let temp = tempfile::tempdir()?;
        let root = temp.path();
        let source = root.join("gpus/00000000:02:00.0");
        fs::create_dir_all(&source)?;
        fs::write(
            source.join("information"),
            "Model: 測試\nDevice Minor: \t 7\n",
        )?;
        let mapping = device_minors(&root.join("gpus"));
        let address = &mapping[&7];
        assert_eq!(address, "0000:02:00.0");

        let node = root.join("bus/pci/devices").join(address);
        fs::create_dir_all(node.join("power"))?;
        symlink("/sys/bus/pci/drivers/nvidia", node.join("driver"))?;
        let runtime = node.join("power/runtime_status");
        fs::write(&runtime, "active\n")?;
        let executable = root.join("nvidia-smi");
        let marker = root.join("queried");
        fs::write(
            &executable,
            concat!(
                "#!/bin/sh\n",
                "[ \"$1 $2 $3 $4\" = '--id 0000:02:00.0 --query-compute-apps=pid,used_gpu_memory --format=csv,noheader,nounits' ] || exit 2\n",
                ": > \"${0%/*}/queried\"\n",
                "printf '%s\\n' '4, 900' '7, 256'\n",
            ),
        )?;
        fs::set_permissions(&executable, fs::Permissions::from_mode(0o700))?;
        assert_eq!(
            compute_bytes(&executable, root, address, 7, reading_deadline()),
            Some(256 * 1024 * 1024)
        );
        fs::remove_file(&marker)?;
        fs::write(runtime, "suspended\n")?;
        assert_eq!(
            compute_bytes(&executable, root, address, 7, reading_deadline()),
            None
        );
        assert!(!marker.exists());
        Ok(())
    }
}
