//! 平板的系統服務。一般 Linux 的桌面直接使用系統藍牙後端，不需要此閘道。
#[cfg(target_os = "linux")]
mod gateway;
#[cfg(target_os = "linux")]
mod input;

#[cfg(target_os = "linux")]
fn main() -> anyhow::Result<()> {
    gateway::run()
}
#[cfg(not(target_os = "linux"))]
fn main() {
    eprintln!("此系統使用平台原生的藍牙後端。");
}
