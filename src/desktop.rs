//! 桌面視窗、終端機、計時與播放器的控制契約。
#[cfg(any(target_os = "linux", test))]
pub mod alarm_control;
#[cfg(target_os = "linux")]
pub(crate) mod desktop_account;
pub mod desktop_controls;
pub mod editor_location;
#[cfg(any(target_os = "linux", test))]
pub mod media_fullscreen;
#[cfg(any(target_os = "linux", test))]
pub mod media_modes;
#[cfg(any(target_os = "linux", test))]
pub mod media_speed;
#[cfg(any(target_os = "linux", test))]
pub mod media_visual;
#[cfg(any(target_os = "linux", test))]
pub mod media_volume;
#[cfg(any(target_os = "linux", test))]
pub(crate) mod single_line;
#[cfg(any(target_os = "linux", test))]
pub mod stopwatch_control;
#[cfg(any(target_os = "linux", test))]
pub mod terminal_draft;
#[cfg(any(target_os = "linux", test))]
pub mod terminal_tabs;
#[cfg(any(target_os = "linux", test))]
pub mod timer_control;
pub mod update_history;
#[cfg(any(target_os = "linux", test))]
pub mod window_layout;
#[cfg(any(target_os = "linux", test))]
pub mod workspace_name;
