#[path = "agenticos/ota.rs"]
mod ota;
#[cfg(target_os = "linux")]
#[path = "agenticos/files.rs"]
mod files;
#[cfg(target_os = "linux")]
#[path = "agenticos/paint_file.rs"]
mod paint_file;
#[cfg(target_os = "linux")]
#[path = "agenticos/open.rs"]
mod open;
#[cfg(target_os = "linux")]
#[path = "agenticos/screenshot.rs"]
mod screenshot;
#[cfg(target_os = "linux")]
#[path = "agenticos/video.rs"]
mod video;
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
    match env::args_os().nth(1).as_deref().and_then(std::ffi::OsStr::to_str) {
        Some("--files") => return files::run(env::args_os().skip(2).collect()),
        Some(mode @ ("--git-status" | "--git-status-ui")) => {
            let mut args = env::args_os().skip(2);
            let directory = args.next().context("請指定 Git 工作樹中的絕對目錄路徑")?;
            ensure!(
                args.next().is_none(),
                "用法 agenticos --git-status 絕對目錄路徑"
            );
            let directory = std::path::Path::new(&directory);
            if mode == "--git-status-ui" {
                use std::io::{BufWriter, Write};
                let mut output = BufWriter::new(std::io::stdout().lock());
                agenticos::git_status::write_view(directory, &mut output)?;
                output.flush()?;
            } else {
                let report = agenticos::git_status::inspect(directory)?;
                println!("{}", serde_json::to_string(&report)?);
            }
            return Ok(());
        }
        Some("--paint-file") => return paint_file::run(&env::args_os().skip(2).collect::<Vec<_>>()),
        Some("--mail-ui") => return agenticos::vault::mail_ui(),
        Some("--open") => open::run(env::args_os().skip(2).collect()),
        Some("--open-with") => open::run_with(&env::args_os().skip(2).collect::<Vec<_>>()),
        Some("--video") => return video::run(env::args_os().skip(2).collect()),
        Some("--screenshot") => return screenshot::request(env::args_os().skip(2)),
        Some("--screenshot-encode") => return screenshot::encode(env::args_os().skip(2)),
        _ => {}
    }
    let mut arch = Arch::native();
    let mut linux = false;
    let mut args = env::args().skip(1);
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--linux-desktop" => linux = true,
            "--calculate" => {
                let options: Vec<_> = args.collect();
                #[cfg(target_os = "linux")]
                if matches!(options.as_slice(), [option] if option == "--open") {
                    return open::calculator();
                }
                return agenticos::calculator::cli(&options);
            }
            "--characters" => {
                let options: Vec<_> = args.collect();
                #[cfg(target_os = "linux")]
                if matches!(options.as_slice(), [option] if option == "--open") {
                    return open::character_view();
                }
                return agenticos::characters::cli(options.into_iter());
            }
            #[cfg(target_os = "linux")]
            "--notification-mode" => {
                const USAGE: &str = "用法  agenticos --notification-mode [--json | --help]";
                let option = args.next();
                ensure!(args.next().is_none(), USAGE);
                return match option.as_deref() {
                    None => open::notification_mode(false),
                    Some("--json") => open::notification_mode(true),
                    Some("--help") => {
                        println!("{USAGE}");
                        Ok(())
                    }
                    _ => bail!("{USAGE}"),
                };
            }
            #[cfg(target_os = "linux")]
            "--screen-idle" => return open::screen_idle(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--display-color" => return open::display_color(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--magnifier" => return open::magnifier(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--timer" => return open::timer(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--stopwatch" => return open::stopwatch(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--windows" => return open::windows(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--terminal-directory" => {
                const USAGE: &str = "用法  agenticos --terminal-directory [--json | --help]";
                let option = args.next();
                ensure!(args.next().is_none(), USAGE);
                return match option.as_deref() {
                    None => open::terminal_directory(false),
                    Some("--json") => open::terminal_directory(true),
                    Some("--help") => { println!("{USAGE}"); Ok(()) }
                    _ => bail!("{USAGE}"),
                };
            }
            #[cfg(target_os = "linux")]
            "--terminal-tabs" => return open::terminal_tabs(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--display-info" => {
                const USAGE: &str = "用法  agenticos --display-info [--json | --help]";
                let option = args.next();
                ensure!(args.next().is_none(), USAGE);
                return match option.as_deref() {
                    None => open::display_info(false),
                    Some("--json") => open::display_info(true),
                    Some("--help") => { println!("{USAGE}"); Ok(()) }
                    _ => bail!("{USAGE}"),
                };
            }
            #[cfg(target_os = "linux")]
            "--clipboard-history" => {
                let option = args.next();
                ensure!(args.next().is_none() && option.as_deref().is_none_or(|flag| flag == "--help"),
                        "用法  agenticos --clipboard-history [--help]");
                if option.is_some() {
                    println!("agenticos --clipboard-history  開啟桌面的剪貼簿記錄視窗");
                    return Ok(());
                }
                return open::show_clipboard_history();
            }
            #[cfg(target_os = "linux")]
            "--video" => return video::run(args.map(Into::into).collect()),
            "--plan-report" => return agenticos::plans::report::cli(args),
            "--plan-status" => return agenticos::plans::status::cli(args),
            #[cfg(target_os = "linux")]
            "--plan-control" => return open::plan_control(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--color-meter" => return open::color_meter(&args.collect::<Vec<_>>()),
            "--conversation-export" => return agenticos::session::export_conversation_cli(args),
            "--conversation-context" => return agenticos::session::conversation_context_cli(args),
            "--conversation-search" => return agenticos::session::conversation_search_cli(args),
            "--tool-log" => return agenticos::session::tool_log_cli(args),
            "--notifications" => return agenticos::session::notifications_cli(args),
            "--bundled-apps-json" => {
                ensure!(args.next().is_none(), "多餘的內建應用程式參數");
                let entries = agenticos::apps::bundled_apps(std::path::Path::new("."))?
                    .into_iter()
                    .map(|(manifest, source)| {
                        let mut package = serde_json::to_string_pretty(&manifest)?;
                        package.push('\n');
                        agenticos::apps::parse(&package)?;
                        Ok(serde_json::json!({
                            "id": manifest.id,
                            "name": manifest.name,
                            "revision": manifest.revision,
                            "category": manifest.category(),
                            "package": package,
                            "source": source,
                        }))
                    })
                    .collect::<Result<Vec<_>>>()?;
                serde_json::to_writer(std::io::stdout().lock(), &entries)?;
                return Ok(());
            }
            #[cfg(target_os = "linux")]
            "--plan-report-save" => {
                let id = args.next().context("缺少計畫識別碼")?;
                ensure!(args.next().is_none(), "多餘的報告參數");
                return agenticos::plans::report::save_from_stdin(&id);
            }
            #[cfg(target_os = "linux")]
            "--conversation-export-save" => {
                let id = args.next().context("缺少對話識別碼")?;
                ensure!(args.next().is_none(), "多餘的匯出參數");
                return agenticos::plans::report::save_conversation_from_stdin(&id);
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
                println!("  --plan-status --help 查閱計畫進度與持續追蹤");
                println!("  --calculate --help   計算算式或開啟原生計算機");
                println!("  --characters --help 查閱字元、特殊符號及 Unicode 碼位");
                #[cfg(target_os = "linux")]
                {
                    println!("  --plan-control --help 建立、開啟及控制背景計畫");
                    println!("  --color-meter --help 開啟螢幕取色器或讀取已選色值");
                    println!("  --screenshot        擷取圖形桌面，儲存 PNG 或使用 --clipboard");
                    println!("  --files --help     垃圾桶與 Linux 檔案操作說明");
                    println!("  --git-status 路徑  以 JSON 讀取 Git 分支與工作樹狀態");
                    println!("  --open 路徑        用桌面應用程式開啟本機檔案");
                    println!("  --open-with --help 選擇這次開啟檔案的桌面應用程式");
                    println!("  --clipboard-history 開啟剪貼簿記錄");
                    println!("  --display-info      查閱桌面合成器和螢幕輸出");
                    println!("  --terminal-directory 查閱目前終端機分頁的本機工作資料夾");
                    println!("  --notification-mode 查閱桌面目前的勿擾模式");
                    println!("  --screen-idle        查閱或調整閒置熄屏時間與鎖定");
                    println!("  --display-color     查閱、設定或切換色彩濾鏡");
                    println!("  --magnifier        查閱、設定或切換桌面放大鏡");
                    println!("  --timer              列出、建立、暫停、繼續或移除倒數計時器");
                    println!("  --stopwatch --help   查看碼表、開始、暫停、繼續、分圈或歸零");
                    println!("  --windows --help     查閱視窗、設定置頂或排列位置");
                    println!("  --terminal-tabs [--json] 查閱終端機分頁與窗格");
                    println!("  --video --help     Vulkan 影片生成");
                }
                println!("  --plan-report --list|計畫識別碼 [資料目錄]    列出計畫或輸出 Markdown 報告");
                println!("  --plan-report --compare 計畫識別碼 [資料目錄]    與來源計畫比較驗收");
                println!("  --conversation-export [--json] [--include-incomplete] --list|--current|對話識別碼 [資料目錄]    列出或匯出已保存的對話");
                println!("  --conversation-context [--json] [--local] [--stdin-draft] [--data-dir 目錄]    預覽目前對話的上下文");
                println!("  --conversation-search 關鍵字 [--json] [--cursor 索引] [--data-dir 目錄]    搜尋已儲存的對話");
                println!("  --tool-log --help    查閱工具紀錄、檢查點與結果");
                println!("  --notifications [--unread] [--json] [--data-dir 目錄]    查閱桌面通知");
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
