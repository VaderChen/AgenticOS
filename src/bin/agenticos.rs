#[path = "agenticos/ota.rs"]
mod ota;
#[cfg(target_os = "linux")]
#[path = "agenticos/files.rs"]
mod files;
#[cfg(target_os = "linux")]
#[path = "agenticos/screenshot.rs"]
mod screenshot;
use agenticos::{
    auth::Api,
    machine::{Arch, Guest},
    session::Session,
    store::Store,
    voice::Voice,
    wire::Wire,
};
use anyhow::{Context, Result, bail, ensure};
use signal_hook::{
    consts::{SIGCHLD, SIGHUP, SIGINT, SIGTERM},
    iterator::{Handle, Signals},
};
use std::{env, net::Shutdown, path::PathBuf, sync::atomic::Ordering, thread};

struct NotifyOnExit(Handle);

impl Drop for NotifyOnExit {
    fn drop(&mut self) {
        self.0.close();
    }
}

fn launch() -> Result<()> {
    #[cfg(target_os = "linux")]
    if env::args_os().nth(1).is_some_and(|arg| arg == "--files") {
        return files::run(env::args_os().skip(2).collect());
    }
    let mut arch = Arch::native();
    let mut linux = false;
    let mut args = env::args().skip(1);
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--linux-desktop" => linux = true,
            #[cfg(target_os = "linux")]
            "--screenshot-encode" => return screenshot::encode(args),
            "--plan-report" => return agenticos::plans::report::cli(args),
            #[cfg(target_os = "linux")]
            "--plan-report-save" => {
                let id = args.next().context("缺少計畫識別碼")?;
                ensure!(args.next().is_none(), "多餘的報告參數");
                return agenticos::plans::report::save_from_stdin(&id);
            }
            "--provider-setup" => return agenticos::provider::setup(args.collect()),
            "--ota" => return ota::run(args.collect()),
            #[cfg(target_os = "linux")]
            "--vault" => return agenticos::vault::run(args.collect()),
            #[cfg(target_os = "linux")]
            "--vault-gui" => return agenticos::vault::run_gui(),
            "--version" => {
                println!("AgenticOS {}", include_str!("../../VERSION").trim());
                return Ok(());
            }
            "-h" | "-help" | "--help" => {
                println!(
                    "AgenticOS\n  --linux-desktop   啟動 Linux 原生桌面\n  --arch X64|ARM64    選擇客體架構，預設 {}",
                    Arch::native().name()
                );
                #[cfg(target_os = "linux")]
                println!("  --files --help     垃圾桶與 Linux 檔案操作說明");
                println!("  --plan-report --list|計畫識別碼 [資料目錄]    列出計畫或輸出 Markdown 報告");
                println!("  --plan-report --compare 計畫識別碼 [資料目錄]    與來源計畫比較驗收");
                return Ok(());
            }
            "-arch" | "--arch" => arch = args.next().context("缺少架構名稱")?.parse()?,
            _ => {
                if let Some(v) = arg.strip_prefix("--arch=").or(arg.strip_prefix("-arch=")) {
                    arch = v.parse()?
                } else {
                    bail!("未知參數 {arg}")
                }
            }
        }
    }
    let root = env::current_dir()?;
    let dir = PathBuf::from(env::var_os("HOME").context("找不到本機使用者目錄")?)
        .join(".local/share/agenticos");
    let mut store = Store::open(&dir)?;
    // 在啟動桌面前訂閱，讓立即退出的子程序也能喚醒監督迴圈。
    let mut signals = Signals::new([SIGCHLD, SIGINT, SIGTERM, SIGHUP])?;
    let (mut guest, socket) = if linux {
        Guest::linux_desktop(&root, &dir)?
    } else {
        Guest::start(&root, arch, &dir, false)?
    };
    store.seed(&root)?;
    let api = Api::new()?;
    let stop = api.stop.clone();
    let shutdown = socket.try_clone()?;
    let mut session = Session::new(
        store,
        api,
        Wire::new(socket)?,
        Box::new(Voice::new(&root, stop.clone())),
    );
    if linux {
        session.load_linux_provider()?;
    }
    let notify = NotifyOnExit(signals.handle());
    let worker = thread::spawn(move || {
        let _notify = notify;
        session.serve()
    });
    let mut interrupted = false;
    for signal in signals.forever() {
        if signal != SIGCHLD {
            interrupted = true;
            break;
        }
        if guest.child.try_wait()?.is_some() {
            break;
        }
    }
    let exit = guest.child.try_wait()?;
    stop.store(true, Ordering::Release);
    drop(guest);
    let _ = shutdown.shutdown(Shutdown::Both);
    let outcome = worker
        .join()
        .map_err(|_| anyhow::anyhow!("主機服務異常結束"))?;
    if interrupted {
        return Ok(());
    }
    if let Some(s) = exit {
        ensure!(s.success(), "桌面執行環境結束狀態 {s}");
    }
    outcome
}
fn main() {
    if let Err(e) = launch() {
        eprintln!("{e:#}");
        std::process::exit(1);
    }
}
