//! 檔案的讀取、比對、校驗與目錄監看。
#[cfg(target_os = "linux")]
pub mod checksum_manifest;
#[cfg(any(target_os = "linux", target_os = "macos"))]
pub mod directory_compare;
pub(crate) mod directory_watch;
#[cfg(target_os = "linux")]
pub mod file_acl;
pub mod file_bytes;
pub mod file_category;
pub mod file_checksum;
pub mod file_compare;
pub mod file_handler;
pub mod file_range;
#[cfg(target_os = "linux")]
pub mod mount_scope;
