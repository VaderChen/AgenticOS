//! AgenticOS 的主機服務及客體通訊。
pub mod agent;
pub mod apps;
mod document_editor;
mod workbench_apps;
pub mod auth;
pub mod calculator;
pub mod characters;
mod claude;
#[cfg(target_os = "linux")]
mod desktop_account;
#[cfg(target_os = "linux")]
pub mod directory_compare;
pub mod file_checksum;
pub mod file_bytes;
pub mod file_compare;
#[cfg(target_os = "linux")]
pub mod git_status;
mod games;
mod local_ai;
pub mod provider;
pub mod hardware;
pub mod host_lookup;
#[cfg(target_os = "linux")]
pub mod network_ping;
#[cfg(target_os = "linux")]
pub mod network_trace;
pub mod http;
pub mod machine;
pub mod native_apps;
pub mod plans;
mod process;
pub mod responses;
pub mod session;
pub mod store;
mod tool_outcome;
#[cfg(target_os = "linux")]
pub mod vault;
pub mod voice;
mod weather;
pub mod wire;

#[derive(Debug)]
struct Fault(&'static str);
impl std::fmt::Display for Fault {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(self.0)
    }
}
impl std::error::Error for Fault {}
fn fault(code: &'static str) -> anyhow::Error {
    Fault(code).into()
}
fn status_code(e: &anyhow::Error) -> &'static str {
    e.downcast_ref::<Fault>().map_or("api_error", |f| f.0)
}
pub const LANGUAGES: [&str; 4] = ["en", "zh-TW", "ja", "ko"];
fn valid_language(lang: &str) -> bool {
    LANGUAGES.contains(&lang)
}
pub mod monitor;
