//! 讀取 SCSI 區塊裝置公開的 SMART 資料，包括經 SAT 或 USB 橋接的磁碟。
use serde::Serialize;
use serde_json::Value;
use std::{
    fs, io,
    os::unix::fs::{FileTypeExt, MetadataExt},
    path::Path,
    process::Command,
    time::{Duration, Instant},
};

const SLEEPING: i32 = 200;
const POWER_UNKNOWN: i32 = 201;
const TIMEOUT: Duration = Duration::from_secs(2);

pub enum Error {
    Io(io::Error),
    DeviceChanged,
    ToolMissing,
    Sleeping,
    PowerUnknown,
    Unsupported,
    QueryFailed,
}

impl From<io::Error> for Error {
    fn from(error: io::Error) -> Self {
        Self::Io(error)
    }
}

#[derive(Debug, Serialize)]
pub struct SmartDisk {
    pub protocol: &'static str,
    pub passed: Option<bool>,
    pub partial: bool,
    pub temperature_celsius: Option<i64>,
    pub power_on_hours: Option<u64>,
    pub power_cycles: Option<u64>,
    pub reallocated_sectors: Option<u64>,
    pub pending_sectors: Option<u64>,
    pub uncorrectable_sectors: Option<u64>,
    pub grown_defects: Option<u64>,
    pub media_errors: Option<u64>,
    pub percentage_used: Option<u64>,
    pub exit_status: u8,
}

impl SmartDisk {
    pub fn state(&self) -> &'static str {
        if self.passed == Some(false) || self.exit_status & 0x08 != 0 {
            "critical"
        } else if self.exit_status & 0x30 != 0
            || self.pending_sectors.unwrap_or_default() > 0
            || self.uncorrectable_sectors.unwrap_or_default() > 0
        {
            "warning"
        } else if self.percentage_used.is_some_and(|percent| percent >= 100) {
            "worn"
        } else if self.partial {
            "partial"
        } else if self.passed == Some(true) {
            "quiet"
        } else {
            "unknown"
        }
    }
}

fn attribute(document: &Value, id: u64, name: &str) -> Option<u64> {
    document["ata_smart_attributes"]["table"]
        .as_array()?
        .iter()
        .find(|item| item["id"].as_u64() == Some(id) && item["name"] == name)?
        .get("raw")?
        .get("value")?
        .as_u64()
}

fn decode(code: i32, json: &[u8]) -> Result<SmartDisk, Error> {
    match code {
        SLEEPING => return Err(Error::Sleeping),
        POWER_UNKNOWN => return Err(Error::PowerUnknown),
        _ => (),
    }
    let exit_status = u8::try_from(code).map_err(|_| Error::QueryFailed)?;
    let document: Value = serde_json::from_slice(json).map_err(|_| Error::QueryFailed)?;
    if document["smartctl"]["exit_status"].as_u64() != Some(u64::from(exit_status)) {
        return Err(Error::QueryFailed);
    }
    if document["smartctl"]["messages"]
        .as_array()
        .is_some_and(|messages| {
            messages
                .iter()
                .filter_map(|message| message["string"].as_str())
                .any(|message| {
                    message.contains("Permission denied")
                        || message.contains("Operation not permitted")
                })
        })
    {
        return Err(Error::Io(io::ErrorKind::PermissionDenied.into()));
    }
    if exit_status & 1 != 0 {
        return Err(Error::QueryFailed);
    }
    let protocol = match document["device"]["protocol"].as_str() {
        Some("ATA") => "ATA",
        Some("SCSI") => "SCSI",
        Some("NVMe") => "NVMe",
        _ => "SMART",
    };
    let nvme = &document["nvme_smart_health_information_log"];
    let report = SmartDisk {
        protocol,
        passed: document["smart_status"]["passed"].as_bool(),
        partial: exit_status & 0x06 != 0,
        temperature_celsius: document["temperature"]["current"].as_i64(),
        power_on_hours: document["power_on_time"]["hours"].as_u64(),
        power_cycles: document["power_cycle_count"].as_u64(),
        reallocated_sectors: attribute(&document, 5, "Reallocated_Sector_Ct"),
        pending_sectors: attribute(&document, 197, "Current_Pending_Sector"),
        uncorrectable_sectors: attribute(&document, 198, "Offline_Uncorrectable"),
        grown_defects: document["scsi_grown_defect_list"].as_u64(),
        media_errors: nvme["media_errors"].as_u64(),
        percentage_used: nvme["percentage_used"]
            .as_u64()
            .or_else(|| document["scsi_percentage_used_endurance_indicator"].as_u64()),
        exit_status,
    };
    let has_counters = [
        report.power_on_hours,
        report.power_cycles,
        report.reallocated_sectors,
        report.pending_sectors,
        report.uncorrectable_sectors,
        report.grown_defects,
        report.media_errors,
        report.percentage_used,
    ]
    .into_iter()
    .any(|value| value.is_some());
    if report.passed.is_none()
        && exit_status & 0x38 == 0
        && !has_counters
        && report.temperature_celsius.is_none()
    {
        return Err(Error::Unsupported);
    }
    Ok(report)
}

#[derive(PartialEq, Eq)]
struct Identity {
    sysfs_inode: u64,
    node_inode: u64,
    rdev: u64,
    diskseq: Option<u64>,
}

fn identity(sysfs: &Path, node: &Path) -> Result<Identity, Error> {
    let meta = fs::symlink_metadata(node)?;
    let rdev = meta.rdev();
    let number = format!("{}:{}", libc::major(rdev), libc::minor(rdev));
    if !meta.file_type().is_block_device()
        || fs::read_to_string(sysfs.join("dev"))?.trim() != number
    {
        return Err(Error::DeviceChanged);
    }
    let diskseq = match fs::read_to_string(sysfs.join("diskseq")) {
        Ok(value) => Some(value.trim().parse().map_err(|_| Error::DeviceChanged)?),
        Err(error) if error.kind() == io::ErrorKind::NotFound => None,
        Err(error) => return Err(error.into()),
    };
    Ok(Identity {
        sysfs_inode: fs::metadata(sysfs)?.ino(),
        node_inode: meta.ino(),
        rdev,
        diskseq,
    })
}

pub fn read(sysfs: &Path, node: &Path) -> Result<SmartDisk, Error> {
    let before = identity(sysfs, node)?;
    let program = ["/usr/sbin/smartctl", "/sbin/smartctl"]
        .into_iter()
        .map(Path::new)
        .find(|path| path.is_file())
        .ok_or(Error::ToolMissing)?;
    let canonical = fs::canonicalize(sysfs)?;
    let native_ata = canonical
        .iter()
        .filter_map(|part| part.to_str())
        .any(|part| {
            part.strip_prefix("ata").is_some_and(|port| {
                !port.is_empty() && port.bytes().all(|byte| byte.is_ascii_digit())
            })
        });
    let mut command = Command::new(program);
    command.env_clear().env("LC_ALL", "C").args([
        "--json",
        "--info",
        "--health",
        "--attributes",
        "--quietmode=noserial",
    ]);
    if native_ata {
        // 使用核心已辨認的傳輸類型，避免自動偵測先發出喚醒磁碟的命令。
        command.args(["--device", "sat"]);
    }
    command
        .arg(format!("--nocheck=standby,{SLEEPING},{POWER_UNKNOWN}"))
        .arg(node);
    crate::process::stop_with_parent(&mut command);
    let (status, output, _) = crate::process::bounded_output_with_stderr(
        &mut command,
        None,
        64 * 1024,
        Instant::now() + TIMEOUT,
    )
    .map_err(|_| Error::QueryFailed)?;
    if identity(sysfs, node)? != before {
        return Err(Error::DeviceChanged);
    }
    decode(status.code().ok_or(Error::QueryFailed)?, &output)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ata_attributes_and_status_do_not_infer_vendor_specific_sector_counts() {
        let json = br#"{
            "smartctl":{"exit_status":0},"device":{"protocol":"ATA"},
            "smart_status":{"passed":true},"temperature":{"current":36},
            "power_on_time":{"hours":800},
            "ata_smart_attributes":{"table":[
                {"id":5,"name":"Vendor_NAND_Counter","raw":{"value":99}},
                {"id":197,"name":"Current_Pending_Sector","raw":{"value":2}},
                {"id":198,"name":"Offline_Uncorrectable","raw":{"value":0}}
            ]}
        }"#;
        let disk = decode(0, json).ok().unwrap();
        assert_eq!(disk.temperature_celsius, Some(36));
        assert_eq!(disk.power_on_hours, Some(800));
        assert_eq!(disk.state(), "warning");
        assert_eq!(disk.reallocated_sectors, None);
        assert_eq!(disk.pending_sectors, Some(2));
        assert_eq!(disk.uncorrectable_sectors, Some(0));
    }

    #[test]
    fn partial_scsi_records_and_nvme_bridge_failures_keep_their_health_status() {
        let json = br#"{
            "smartctl":{"exit_status":4},"device":{"protocol":"SCSI"},
            "smart_status":{"passed":true},"scsi_grown_defect_list":7
        }"#;
        let disk = decode(4, json).ok().unwrap();
        assert_eq!(disk.state(), "partial");
        assert_eq!(disk.grown_defects, Some(7));
        assert_eq!(disk.temperature_celsius, None);

        let json = br#"{
            "smartctl":{"exit_status":8},"device":{"protocol":"NVMe"},"smart_status":{"passed":false},
            "nvme_smart_health_information_log":{"percentage_used":90,"media_errors":3}
        }"#;
        let disk = decode(8, json).ok().unwrap();
        assert_eq!(disk.state(), "critical");
        assert_eq!(disk.percentage_used, Some(90));
        assert_eq!(disk.media_errors, Some(3));
    }

    #[test]
    fn standby_unsupported_and_denied_are_separate_from_healthy() {
        assert!(matches!(decode(SLEEPING, b""), Err(Error::Sleeping)));
        assert!(matches!(
            decode(POWER_UNKNOWN, b""),
            Err(Error::PowerUnknown)
        ));
        assert!(matches!(
            decode(
                2,
                br#"{"smartctl":{"exit_status":2},"device":{"protocol":"SCSI"}}"#
            ),
            Err(Error::Unsupported)
        ));
        assert!(matches!(
            decode(2, br#"{"smartctl":{"exit_status":2,"messages":[{"string":"Permission denied"}]}}"#),
            Err(Error::Io(error)) if error.kind() == io::ErrorKind::PermissionDenied
        ));
        assert!(matches!(decode(0, b"not JSON"), Err(Error::QueryFailed)));
    }
}
