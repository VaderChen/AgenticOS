//! AgenticOS 的主機服務及客體通訊。
pub mod agent;
pub mod desktop_controls;
pub mod apps;
mod document_editor;
mod workbench_apps;
pub mod daily_workspace;
pub mod auth;
pub mod calculator;
pub mod world_time;
pub mod matter;
pub mod table_mask;
pub mod table_tools;
pub mod text_diff;
#[cfg(target_os = "linux")]
pub mod uart;
pub mod rea;
pub mod regex_lab;
pub mod checksums;
pub mod bill_split;
pub mod list_compare;
mod fixed_decimal;
pub mod trip_cost;
pub mod table_reports;
pub mod usage_report;
pub mod gantt;
pub mod frame_report;
pub mod reports;
pub mod mail_merge;
pub mod table_compare;
pub mod inference_report;
pub mod log_viewer;
pub mod version_compare;
pub mod raid_capacity;
pub mod batch_plan;
pub mod energy_cost;
pub mod url_inspect;
pub mod xml_inspect;
pub mod meeting_poll;
pub mod unit_price;
pub mod recipe;
pub use daily_workspace::meal_plan;
mod daily;
pub mod percentage;
pub mod weighted_average;
pub mod cron_preview;
pub mod board_replay;
pub mod mines_hint;
pub mod starlight;
pub mod permission_mode;
pub mod online_agents;
pub mod break_even;
pub mod image_size;
pub mod subnet;
pub mod timesheet;
pub mod workdays;
pub mod color_contrast;
pub mod uuid_tools;
pub mod codec;
pub mod json_tools;
#[cfg(target_os = "linux")]
pub mod spreadsheet;
#[cfg(target_os = "linux")]
pub mod office;
#[cfg(target_os = "linux")]
pub mod document_write;
#[cfg(target_os = "linux")]
mod office_output;
pub mod characters;
mod claude;
#[cfg(target_os = "linux")]
mod desktop_account;
#[cfg(any(target_os = "linux", test))]
pub mod window_layout;
mod directory_watch;
pub mod editor_location;
#[cfg(any(target_os = "linux", test))]
pub mod terminal_tabs;
#[cfg(any(target_os = "linux", test))]
pub mod terminal_draft;
#[cfg(any(target_os = "linux", test))]
mod single_line;
#[cfg(any(target_os = "linux", test))]
pub mod timer_control;
#[cfg(any(target_os = "linux", test))]
pub mod stopwatch_control;
#[cfg(any(target_os = "linux", test))]
pub mod alarm_control;
#[cfg(any(target_os = "linux", test))]
pub mod media_speed;
#[cfg(any(target_os = "linux", test))]
pub mod media_volume;
#[cfg(any(target_os = "linux", test))]
pub mod media_fullscreen;
#[cfg(any(target_os = "linux", test))]
pub mod media_visual;
#[cfg(any(target_os = "linux", test))]
pub mod media_modes;
pub mod file_handler;
#[cfg(any(target_os = "linux", target_os = "macos"))]
pub mod directory_compare;
#[cfg(target_os = "linux")]
pub mod file_acl;
pub mod file_checksum;
#[cfg(target_os = "linux")]
pub mod checksum_manifest;
#[cfg(target_os = "linux")]
pub mod firewall;
pub mod file_bytes;
pub mod file_range;
pub mod file_compare;
#[cfg(target_os = "linux")]
pub mod version_tools;
#[cfg(target_os = "linux")]
pub mod git_status;
mod games;
mod local_ai;
#[cfg(target_os = "linux")]
pub mod local_ai_api;
pub mod provider;
pub mod hardware;
pub mod host_lookup;
#[cfg(target_os = "linux")]
pub mod network_ping;
#[cfg(target_os = "linux")]
pub mod network_tcp;
#[cfg(target_os = "linux")]
pub mod network_tls;
#[cfg(target_os = "linux")]
pub mod network_trace;
pub mod http;
pub mod machine;
#[cfg(target_os = "linux")]
pub mod audio_devices;
pub mod spatial_audio;
pub mod mailto;
pub mod native_apps;
#[cfg(target_os = "linux")]
pub mod pdf_preview;
pub mod plans;
#[cfg(target_os = "linux")]
pub mod printing;
mod process;
mod prompt_usage;
#[cfg(target_os = "linux")]
pub use process::worker_address_space;
pub mod responses;
pub mod session;
pub mod store;
mod tool_outcome;
mod tool_result;
pub use tool_result::profile as tool_profile;
pub mod transform;
pub mod update_history;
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
pub const INPUT_METHODS: [&str; 6] = [
    "abc", "cangjie", "zhuyin", "smart-zhuyin", "japanese-romaji", "korean-romaja",
];
fn valid_language(lang: &str) -> bool {
    LANGUAGES.contains(&lang)
}
pub mod monitor;
pub mod file_category;
#[cfg(target_os = "linux")]
pub mod mount_scope;
