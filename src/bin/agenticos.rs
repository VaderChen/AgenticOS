#[path = "agenticos/ota.rs"]
mod ota;
use agenticos::{
    auth::Api,
    machine::{Arch, Guest},
    session::Session,
    store::Store,
    voice::Voice,
    wire::Wire,
};
use anyhow::{Context, Result, bail, ensure};
use std::{env, net::Shutdown, path::PathBuf, sync::atomic::Ordering, thread, time::Duration};

fn launch() -> Result<()> {
    let mut arch = Arch::native();
    let mut linux = false;
    let mut args = env::args().skip(1);
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--linux-desktop" => linux = true,
            "--provider-setup" => return agenticos::provider::setup(args.collect()),
            "--ota" => return ota::run(args.collect()),
            "--version" => {
                println!("AgenticOS {}", include_str!("../../VERSION").trim());
                return Ok(());
            }
            "-h" | "-help" | "--help" => {
                println!(
                    "AgenticOS\n  --linux-desktop   啟動 Linux 原生桌面\n  --arch X64|ARM64    選擇客體架構，預設 {}",
                    Arch::native().name()
                );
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
    let (mut guest, socket) = if linux {
        Guest::linux_desktop(&root, &dir)?
    } else {
        Guest::start(&root, arch, &dir, false)?
    };
    store.seed(&root)?;
    let api = Api::new()?;
    let stop = api.stop.clone();
    let signal = stop.clone();
    ctrlc::set_handler(move || signal.store(true, Ordering::Release))?;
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
    let worker = thread::spawn(move || session.serve());
    let exit = loop {
        if let Some(s) = guest.child.try_wait()? {
            break Some(s);
        }
        if stop.load(Ordering::Acquire) || worker.is_finished() {
            break None;
        }
        thread::sleep(Duration::from_millis(50));
    };
    let interrupted = stop.swap(true, Ordering::AcqRel);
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
