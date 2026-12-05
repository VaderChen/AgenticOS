//! AgenticOS 的主機服務及客體通訊。
pub mod agent;
pub mod apps;
pub mod auth;
mod claude;
pub mod file_checksum;
mod games;
pub mod provider;
pub mod hardware;
pub mod http;
pub mod machine;
pub mod native_apps;
pub mod plans;
mod process;
pub mod responses;
pub mod session;
pub mod store;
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
