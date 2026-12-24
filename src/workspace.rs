//! 日曆、待辦、郵件與天氣等個人工作區 App。
pub(crate) mod daily;
pub mod daily_workspace;
pub mod mailto;
pub(crate) mod weather;
pub(crate) mod workbench_apps;
pub use daily_workspace::meal_plan;
