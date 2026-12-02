#[cfg(target_os = "linux")]
mod bluez;
mod protocol;

fn main() {
    let args: Vec<_> = std::env::args().skip(1).collect();
    #[cfg(target_os = "linux")]
    if args == ["--wait-controller"] || args == ["--wait-controller", "--power-off"] {
        if let Err(e) = bluez::wait_controller(args.len() == 2) {
            eprintln!("藍牙控制器：{e}");
            std::process::exit(1);
        }
        return;
    }
    if args != ["--ui"] {
        eprintln!("用法：agenticos-bluetooth --ui");
        std::process::exit(2);
    }
    #[cfg(target_os = "linux")]
    if let Err(err) = bluez::run() {
        eprintln!("藍牙服務：{err}");
        protocol::Snapshot::default().emit();
        protocol::result("refresh", Err("unavailable"));
        std::process::exit(1);
    }
    #[cfg(not(target_os = "linux"))]
    {
        protocol::Snapshot::default().emit();
        protocol::result("refresh", Err("not_supported"));
    }
}
