use serde::Serialize;
use std::{
    fs::OpenOptions,
    io,
    os::{
        fd::AsRawFd,
        unix::fs::{FileTypeExt, OpenOptionsExt},
    },
    path::Path,
};

const API_VERSION: i32 = 12; // Linux KVM API 自 2.6.22 起固定為 12。
const GET_API_VERSION: libc::Ioctl = libc::_IO(0xae, 0);

#[derive(Serialize)]
struct Report {
    status: &'static str,
    stage: &'static str,
    api_version: Option<i32>,
    errno: Option<i32>,
    vm_creation_tested: bool,
}

fn error(stage: &'static str, err: io::Error) -> Report {
    let errno = err.raw_os_error();
    let status = match (stage, errno) {
        ("open", Some(libc::ENOENT)) => "not_found",
        (_, Some(libc::EACCES | libc::EPERM)) => "permission_denied",
        ("open", Some(libc::ENODEV | libc::ENXIO)) => "device_unavailable",
        ("get_api_version", Some(libc::ENOTTY)) => "not_kvm",
        ("get_api_version", _) => "ioctl_error",
        _ => "open_error",
    };
    Report {
        status,
        stage,
        api_version: None,
        errno,
        vm_creation_tested: false,
    }
}

fn version(value: i32) -> Report {
    Report {
        status: if value == API_VERSION {
            "api_verified"
        } else {
            "api_version_mismatch"
        },
        stage: "get_api_version",
        api_version: Some(value),
        errno: None,
        vm_creation_tested: false,
    }
}

fn probe(path: &Path) -> Report {
    // 使用與虛擬機啟動器相同的開啟權限，僅送出無參數的版本查詢。
    let fd = match OpenOptions::new()
        .read(true)
        .write(true)
        .custom_flags(libc::O_NONBLOCK | libc::O_NOCTTY)
        .open(path)
    {
        Ok(fd) => fd,
        Err(e) => return error("open", e),
    };
    match fd.metadata() {
        Ok(meta) if !meta.file_type().is_char_device() => {
            return Report {
                status: "not_kvm",
                stage: "device_type",
                api_version: None,
                errno: None,
                vm_creation_tested: false,
            };
        }
        Err(e) => return error("device_type", e),
        _ => {}
    }
    // 檔案描述元由本函式持有，KVM_GET_API_VERSION 只回傳整數，不傳遞指標或配置 VM。
    let value = unsafe { libc::ioctl(fd.as_raw_fd(), GET_API_VERSION, 0) };
    if value < 0 {
        error("get_api_version", io::Error::last_os_error())
    } else {
        version(value)
    }
}

pub(super) fn print(json: bool) -> anyhow::Result<()> {
    let report = probe(Path::new("/dev/kvm"));
    // 查詢者與瀏覽器服務可能使用不同的帳號，保留本次探測的有效 UID。
    let effective_uid = unsafe { libc::geteuid() };
    if json {
        #[derive(Serialize)]
        struct Query {
            effective_uid: libc::uid_t,
            #[serde(flatten)]
            report: Report,
        }
        serde_json::to_writer(
            io::stdout().lock(),
            &Query {
                effective_uid,
                report,
            },
        )?;
        println!();
    } else {
        let description = match report.status {
            "api_verified" => "核心已回應 KVM API 版本查詢",
            "api_version_mismatch" => "核心回報的 KVM API 版本與預期不符",
            "not_found" => "目前環境找不到 /dev/kvm",
            "permission_denied" => "目前身分或環境政策拒絕存取",
            "device_unavailable" => "KVM 裝置驅動無法開啟",
            "not_kvm" => "此節點未提供 KVM API",
            "ioctl_error" => "KVM 版本查詢失敗",
            _ => "無法開啟或檢查 KVM 裝置",
        };
        println!("{description}");
        println!("有效 UID\t{effective_uid}");
        if let Some(v) = report.api_version {
            println!("API 版本\t{v}");
        }
        if let Some(e) = report.errno {
            println!("{}\t{}", report.stage, io::Error::from_raw_os_error(e));
        }
        println!("VM 與 vCPU 建立測試\t未執行");
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn kvm_status_distinguishes_versions_errors_and_non_kvm_nodes() {
        assert_eq!(GET_API_VERSION, 0xae00);
        let current = version(12);
        assert_eq!(
            (
                current.status,
                current.api_version,
                current.vm_creation_tested
            ),
            ("api_verified", Some(12), false)
        );
        assert_eq!(
            (version(13).status, version(13).api_version),
            ("api_version_mismatch", Some(13))
        );
        for (stage, errno, status) in [
            ("open", libc::EACCES, "permission_denied"),
            ("open", libc::ENXIO, "device_unavailable"),
            ("get_api_version", libc::EPERM, "permission_denied"),
            ("get_api_version", libc::EIO, "ioctl_error"),
        ] {
            let row = error(stage, io::Error::from_raw_os_error(errno));
            assert_eq!(
                (row.stage, row.status, row.errno, row.api_version),
                (stage, status, Some(errno), None)
            );
        }
        let null = probe(Path::new("/dev/null"));
        assert_eq!(
            (null.status, null.stage, null.errno),
            ("not_kvm", "get_api_version", Some(libc::ENOTTY))
        );
        let tmp = tempfile::tempdir().unwrap();
        let path = tmp.path().join("node");
        assert_eq!(probe(&path).status, "not_found");
        std::fs::write(&path, b"preserved").unwrap();
        assert_eq!(probe(&path).stage, "device_type");
        assert_eq!(std::fs::read(path).unwrap(), b"preserved");
    }
}
