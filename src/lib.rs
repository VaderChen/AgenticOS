//! AgenticOS 的主機服務及客體通訊。
pub mod agent;
pub mod apps;
pub mod calc;
pub mod data;
pub mod desktop;
pub mod development;
pub mod device;
pub mod documents;
pub mod files;
pub mod games;
pub mod http;
pub mod machine;
pub mod models;
pub mod monitor;
pub mod network;
pub mod plans;
mod process;
pub mod session;
pub mod store;
mod tool_outcome;
mod tool_result;
#[cfg(target_os = "linux")]
pub mod vault;
pub mod wire;
pub mod workspace;
#[cfg(target_os = "linux")]
pub use process::worker_address_space;
pub use tool_result::profile as tool_profile;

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
pub const INPUT_METHODS: [&str; 6] = [
    "abc", "cangjie", "zhuyin", "smart-zhuyin", "japanese-romaji", "korean-romaja",
];
fn valid_language(lang: &str) -> bool {
    LANGUAGES.contains(&lang)
}
