#[cfg(target_os = "linux")]
#[path = "agenticos/airdrop.rs"]
mod airdrop;
#[path = "agenticos/ota.rs"]
mod ota;
#[path = "agenticos/graphics_drivers.rs"]
mod graphics_drivers;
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
#[path = "agenticos/android.rs"]
mod android;
#[cfg(target_os = "linux")]
#[path = "agenticos/desktop_controls.rs"]
mod desktop_controls;
#[cfg(target_os = "linux")]
#[path = "agenticos/media_cover.rs"]
mod media_cover;
#[cfg(target_os = "linux")]
#[path = "agenticos/streaming.rs"]
mod streaming;
#[cfg(target_os = "linux")]
#[path = "agenticos/terminal_layout.rs"]
mod terminal_layout;
#[cfg(target_os = "linux")]
#[path = "agenticos/file_layout.rs"]
mod file_layout;
#[cfg(target_os = "linux")]
#[path = "agenticos/layout_storage.rs"]
mod layout_storage;
#[cfg(target_os = "linux")]
#[path = "agenticos/world_clock.rs"]
mod world_clock;
#[cfg(target_os = "linux")]
#[path = "agenticos/screenshot.rs"]
mod screenshot;
#[cfg(target_os = "linux")]
#[path = "agenticos/screen_record.rs"]
mod screen_record;
#[cfg(target_os = "linux")]
#[path = "agenticos/wallpaper.rs"]
mod wallpaper;
#[cfg(target_os = "linux")]
#[path = "agenticos/day_cycle.rs"]
mod day_cycle;
#[cfg(target_os = "linux")]
#[path = "agenticos/theme_profile.rs"]
mod theme_profile;
#[cfg(target_os = "linux")]
#[path = "agenticos/video.rs"]
mod video;
#[cfg(target_os = "linux")]
#[path = "agenticos/vnc_share.rs"]
mod vnc_share;
#[cfg(target_os = "linux")]
#[path = "agenticos/vnc_viewer.rs"]
mod vnc_viewer;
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

fn local_bridge() -> agenticos::agent::local_tools::Bridge {
    use agenticos::agent::local_tools::Bridge;
    #[cfg(not(target_os = "linux"))]
    return Bridge { manifest: || None, dispatch: |_| anyhow::bail!("需要 Linux 桌面") };
    #[cfg(target_os = "linux")]
    Bridge {
        manifest: open::system_tool_manifest,
        dispatch: |raw| {
            use std::io::Read;
            let request = format!("mcp\t{raw}");
            let socket = open::desktop_channel(b'P', request.as_bytes())
                .map_err(|(_, message)| anyhow::Error::msg(message))?;
            let mut data = String::new();
            socket.take(8193).read_to_string(&mut data)?;
            match data.as_str() {
                "b" => anyhow::bail!("桌面忙碌"),
                "x" => anyhow::bail!("桌面請求已逾期"),
                "\x04" => anyhow::bail!("需要已解鎖的桌面"),
                _ => Ok(serde_json::from_str(data.strip_prefix("m\t")
                    .context("未確認工具執行狀態，請先查閱工具紀錄")?)?),
            }
        }
    }
}

fn launch() -> Result<()> {
    #[cfg(target_os = "linux")]
    match env::args_os().nth(1).as_deref().and_then(std::ffi::OsStr::to_str) {
        Some("--apple-app-library") => {
            use std::os::{fd::FromRawFd, unix::net::UnixStream};
            use std::path::Path;

            let root = Path::new("/opt/agenticos");
            let mut store = Store::open(Path::new("/var/lib/agenticos/apple-app-library"))?;
            store.seed(root)?;
            let api = Api::local_only();
            let mic = Voice::new(root, api.stop.clone());
            let socket = unsafe { UnixStream::from_raw_fd(0) };
            Session::new(store, api, Wire::new(socket)?, Box::new(mic)).serve_apple_app_library()?;
            return Ok(());
        }
        Some("--files") => return files::run(env::args_os().skip(2).collect()),
        Some("--print") => {
            let args = env::args_os().skip(2).collect::<Vec<_>>();
            return match args.as_slice() {
                [mode, rest @ ..] if mode == "open" => open::print_center(rest),
                _ => agenticos::printing::command(&args),
            };
        }
        Some(mode @ ("--svn" | "--svn-ui")) => return agenticos::version_tools::svn_command(&env::args_os().skip(2).collect::<Vec<_>>(), mode=="--svn-ui"),
        Some(mode @ ("--file-diff" | "--file-merge")) => return agenticos::version_tools::documents(&env::args_os().skip(2).collect::<Vec<_>>(), mode=="--file-merge"),
        Some("--git-blame") => return agenticos::git_status::blame_command(&env::args_os().skip(2).collect::<Vec<_>>()),
        Some(mode @ ("--git-diff" | "--git-diff-ui")) => {
            return agenticos::git_status::diff_command(&env::args_os().skip(2).collect::<Vec<_>>(), mode == "--git-diff-ui");
        }
        Some(mode @ ("--git-status" | "--git-status-ui")) => {
            let mut args = env::args_os().skip(2);
            let directory = args.next().context("請指定 Git 工作樹中的絕對目錄路徑")?;
            let mut args = args.peekable();
            let mut query = agenticos::git_status::StatusQuery::default();
            if args.peek().is_some_and(|arg| arg == "--filter") {
                args.next();
                query.filter = args.next().and_then(|arg| arg.into_string().ok())
                    .context("請指定 Git 工作樹分類")?.parse()?;
            }
            if let Some(value) = args.next() {
                query.start = value.to_str().and_then(|value| value.parse().ok())
                    .context("Git 工作樹起始索引無效")?;
                query.anchor = args.next().map(|arg| arg.into_string()
                    .map_err(|_| anyhow::anyhow!("Git 工作樹清單識別碼無效"))).transpose()?;
            }
            ensure!(args.next().is_none(), "用法 agenticos {mode} 絕對目錄路徑 [--filter 分類] [起始索引 清單識別碼]");
            let directory = std::path::Path::new(&directory);
            if mode == "--git-status-ui" {
                use std::io::{BufWriter, Write};
                let mut output = BufWriter::new(std::io::stdout().lock());
                agenticos::git_status::write_view_query(directory, &query, &mut output)?;
                output.flush()?;
            } else {
                let report = agenticos::git_status::inspect_query(directory, &query)?;
                println!("{}", serde_json::to_string(&report)?);
            }
            return Ok(());
        }
        Some(mode @ ("--git-history" | "--git-history-ui")) => {
            let mut args = env::args_os().skip(2).peekable();
            let directory = args.next().context("請指定 Git 工作樹中的絕對目錄路徑")?;
            let directory = std::path::Path::new(&directory);
            let filter = if args.next_if(|arg| arg == "--filter").is_some() {
                args.next().and_then(|s| s.into_string().ok()).context("請指定提交篩選")?.parse()?
            } else { agenticos::git_status::HistoryFilter::All };
            let file = if args.next_if(|arg| arg == "--file").is_some() {
                Some(std::path::PathBuf::from(args.next().context("請指定相對檔名")?))
            } else { None };
            let start = args.next().map(|value| {
                value.to_str().and_then(|value| value.parse::<usize>().ok())
                    .context("Git 提交紀錄起始索引無效")
            }).transpose()?.unwrap_or(0);
            let anchor = args.next();
            let anchor = anchor.as_ref().map(|value| value.to_str().context("Git 版本識別碼無效")).transpose()?;
            ensure!(args.next().is_none(), "用法 agenticos {mode} 絕對目錄路徑 [--file 相對檔名 | --filter first-parent|merges|no-merges|roots|branches|remotes|tags|stashes|ahead|behind|all] [起始索引 版本識別碼]");
            if mode == "--git-history-ui" {
                use std::io::{BufWriter, Write};
                let mut output = BufWriter::new(std::io::stdout().lock());
                agenticos::git_status::write_history_view(file.as_deref(), directory, start, anchor, filter, &mut output)?;
                output.flush()?;
            } else {
                let report = agenticos::git_status::inspect_history(directory, file.as_deref(), start, anchor, filter)?;
                println!("{}", serde_json::to_string(&report)?);
            }
            return Ok(());
        }
        Some(mode @ ("--git-commit" | "--git-commit-ui")) => {
            use std::io::{BufWriter, Write};
            const USAGE: &str = "用法 agenticos --git-commit 絕對目錄路徑 完整提交識別碼 [起始索引]";
            let mut args = env::args_os().skip(2);
            let directory = args.next().context(USAGE)?;
            let directory = std::path::Path::new(&directory);
            let id = args.next().context(USAGE)?;
            let id = id.to_str().context("Git 提交識別碼無效")?;
            let start = args.next().map(|value| {
                value.to_str().and_then(|value| value.parse::<usize>().ok())
                    .context("Git 變更路徑起始索引無效")
            }).transpose()?.unwrap_or(0);
            ensure!(args.next().is_none(), "{USAGE}");
            if mode == "--git-commit-ui" {
                let mut output = BufWriter::new(std::io::stdout().lock());
                agenticos::git_status::write_commit_view(directory, id, start, &mut output)?;
                output.flush()?;
            } else {
                let report = agenticos::git_status::inspect_commit(directory, id, start)?;
                println!("{}", serde_json::to_string(&report)?);
            }
            return Ok(());
        }
        Some("--session-image-worker") => return agenticos::session::images::worker(),
        Some("--paint-file") => return paint_file::run(&env::args_os().skip(2).collect::<Vec<_>>()),
        Some("--widget-daily") => return agenticos::daily_workspace::widget_snapshot(
            &env::args().nth(2).unwrap_or_default(),
            &env::args().nth(3).unwrap_or_default(),
            &files::recents::latest_name().unwrap_or_default(),
        ),
        Some("--widget-fx") => return agenticos::daily_workspace::widget_exchange_rate(),
        Some("--office") => return agenticos::office::run(&env::args_os().skip(2).collect::<Vec<_>>(), false),
        Some("--office-ui") => return agenticos::office::run(&env::args_os().skip(2).collect::<Vec<_>>(), true),
        Some("--spreadsheet" | "--spreadsheet-ui") => {
            return agenticos::spreadsheet::run(&env::args_os().skip(2).collect::<Vec<_>>(),
                env::args_os().nth(1).as_deref() == Some(std::ffi::OsStr::new("--spreadsheet-ui")));
        }
        Some("--weather-ui") => return agenticos::daily_workspace::run(true),
        Some("--mail-ui") => return agenticos::vault::mail_ui(&env::args_os().skip(2).collect::<Vec<_>>()),
        Some("--browser-audio-pcm") => {
            let mut args = env::args().skip(2);
            let profile = args.next();
            ensure!(args.next().is_none(), "音訊橋接有多餘參數");
            return agenticos::voice::browser_audio(profile.as_deref());
        }
        Some("--streaming-webview") => {
            let mut args = env::args().skip(2);
            let service = args.next().context("需要影音服務識別碼")?;
            ensure!(args.next().is_none(), "影音 WebView 有多餘參數");
            return streaming::run(&service);
        }
        Some(service @ ("--netflix" | "--spotify")) => return open::streaming(service, &env::args_os().skip(2).collect::<Vec<_>>()),
        Some("--mail") => return open::mail(&env::args_os().skip(2).collect::<Vec<_>>()),
        Some("--android-worker") => return android::worker(env::args_os().nth(2).context("缺少 APK")?),
        Some("--android") => return android::run(env::args_os().skip(2).collect()),
        Some("--open") => open::run(env::args_os().skip(2).collect()),
        Some("--reveal") => return open::reveal(&env::args_os().skip(2).collect::<Vec<_>>()),
        Some("--open-with") => open::run_with(&env::args_os().skip(2).collect::<Vec<_>>()),
        Some("--open-result") => return open::run_result(&env::args_os().skip(2).collect::<Vec<_>>()),
        Some("--video") => return video::run(env::args_os().skip(2).collect()),
        Some("--vnc-share-worker") => return vnc_share::run(),
        Some("--vnc-viewer-worker") => return vnc_viewer::run(),
        Some("--screenshot") => return screenshot::request(env::args_os().skip(2)),
        Some("--screenshot-encode") => return screenshot::encode(env::args_os().skip(2)),
        Some("--screen-record") => return screenshot::request_recording(env::args_os().skip(2)),
        Some("--screen-record-encode") => return screenshot::encode_recording(env::args_os().skip(2)),
        Some("--wallpaper") => return wallpaper::command(env::args_os().skip(2).collect()),
        Some("--day-cycle-render") => return day_cycle::render(),
        Some("--wallpaper-render") => return wallpaper::worker(env::args_os().skip(2).collect()),
        Some("--theme") => return theme_profile::command(&env::args_os().skip(2).collect::<Vec<_>>()),
        #[cfg(target_os = "linux")]
        Some("--media-cover") => return media_cover::run(),
        #[cfg(target_os = "linux")]
        Some("--keep-awake") => return open::keep_awake(&env::args_os().skip(2).collect::<Vec<_>>()),
        _ => {}
    }
    let mut arch = Arch::native();
    let mut linux = false;
    let mut args = env::args().skip(1);
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--linux-desktop" => linux = true,
            "--calendar-ics" => {
                let path = args.next();
                ensure!(args.next().is_none(), "用法  agenticos --calendar-ics [新檔.ics 的絕對路徑]");
                return agenticos::daily_workspace::export_ics(path.as_deref().map(std::path::Path::new));
            }
            "--calendar" | "--calendar-ui" => {
                ensure!(args.next().is_none(), "請透過標準輸入提供日曆 JSON");
                return agenticos::daily_workspace::run(false);
            }
            "--audio-spatial" => return agenticos::spatial_audio::run(&args.collect::<Vec<_>>()),
            "--transform" => return agenticos::transform::cli(&args.collect::<Vec<_>>()),
            "--mcp" | "--local-tool" => return agenticos::agent::local_tools::cli(local_bridge(), &arg, &args.collect::<Vec<_>>()),
            #[cfg(target_os="linux")]
            "--uart" => {
                let params = args.collect::<Vec<_>>();
                if params == ["open"] { return open::open_uart(); }
                return agenticos::uart::cli(&params);
            }
            "--rea" => return agenticos::rea::cli(&args.collect::<Vec<_>>()),
            "--regex" => return agenticos::regex_lab::cli(&args.collect::<Vec<_>>()),
            "--regex-ui" => return agenticos::regex_lab::ui(),
            "--checksums" => return agenticos::checksums::cli(&args.collect::<Vec<_>>()),
            "--cron-preview" => return agenticos::cron_preview::cli(&args.collect::<Vec<_>>()),
            "--compare-lists" => return agenticos::list_compare::cli(&args.collect::<Vec<_>>()),
            "--recipe-scale" => return agenticos::recipe::cli(&args.collect::<Vec<_>>()),
            "--percentage" => return agenticos::percentage::cli(&args.collect::<Vec<_>>()),
            "--weighted-average" => return agenticos::weighted_average::cli(&args.collect::<Vec<_>>()),
            "--trip-cost" => return agenticos::trip_cost::cli(&args.collect::<Vec<_>>()),
            "--compare-versions" => return agenticos::version_compare::cli(&args.collect::<Vec<_>>()),
            "--raid-capacity" => return agenticos::raid_capacity::cli(&args.collect::<Vec<_>>()),
            "--energy-cost" => return agenticos::energy_cost::cli(&args.collect::<Vec<_>>()),
            "--url-inspect" => return agenticos::url_inspect::cli(&args.collect::<Vec<_>>()),
            "--unit-price" => return agenticos::unit_price::cli(&args.collect::<Vec<_>>()),
            "--split-bill" => return agenticos::bill_split::cli(&args.collect::<Vec<_>>()),
            "--board-replay" => return agenticos::board_replay::cli(&args.collect::<Vec<_>>()),
            "--mines-hint" => return agenticos::mines_hint::cli(&args.collect::<Vec<_>>()),
            "--starlight-hint" => return agenticos::starlight::cli(&args.collect::<Vec<_>>()),
            "--workdays" => return agenticos::workdays::cli(&args.collect::<Vec<_>>()),
            "--timesheet" => return agenticos::timesheet::cli(&args.collect::<Vec<_>>()),
            "--provider-manager" => {
                let options = args.collect::<Vec<_>>();
                match options.split_first() {
                    Some((action, flags)) if action=="profile" && (flags.is_empty() || flags==["--json"]) => {
                        println!("{}",local_bridge().provider_profile()?);
                        return Ok(());
                    }
                    #[cfg(target_os = "linux")]
                    Some((action, flags)) if action=="send" => return open::reply_send(flags),
                    _ => bail!("用法 agenticos --provider-manager profile [--json] 或 send 對話識別碼|--new --stdin [--wait 秒] [--json]"),
                }
            }
            "--online-agents" => return agenticos::online_agents::cli(&args.collect::<Vec<_>>()),
            "--image-size" => return agenticos::image_size::cli(&args.collect::<Vec<_>>()),
            "--subnet" => return agenticos::subnet::cli(&args.collect::<Vec<_>>()),
            "--permissions" => return agenticos::permission_mode::cli(&args.collect::<Vec<_>>()),
            "--color-contrast" => return agenticos::color_contrast::cli(&args.collect::<Vec<_>>()),
            "--uuid" => return agenticos::uuid_tools::cli(&args.collect::<Vec<_>>()),
            "--text-patch" => return agenticos::text_diff::patch_cli(&args.collect::<Vec<_>>()),
            "--text-diff" => return agenticos::text_diff::cli(&args.collect::<Vec<_>>()),
            "--table" => return agenticos::table_tools::cli(&args.collect::<Vec<_>>()),
            "--codec" => return agenticos::codec::cli(&args.collect::<Vec<_>>()),
            "--json-tools" => return agenticos::json_tools::cli(&args.collect::<Vec<_>>()),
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
            "--apps" => return agenticos::apps::catalog::cli(args),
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
            "--notification-schedule" => {
                return open::notification_schedule(&args.collect::<Vec<_>>());
            }
            #[cfg(target_os = "linux")]
            "--screen-saver" => return open::screen_saver(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--screen-idle" => return open::screen_idle(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--startup-apps" => return open::startup_apps(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--display-color" => return open::display_color(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--night-light" => return open::night_light(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--display-motion" => return open::display_motion(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--magnifier" => return open::magnifier(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--timer" => return open::timer(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--stopwatch" => return open::stopwatch(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--alarm" => return open::alarm(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--world-clock" => return world_clock::run(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--alarm-cue" if args.next().is_none() => return agenticos::voice::alarm_cue(),
            #[cfg(target_os = "linux")]
            "--windows" => return open::windows(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--settings" => return open::settings(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--shortcuts" => return open::shortcuts(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--recent-files" => {
                ensure!(args.next().is_none(), "用法  agenticos --recent-files");
                return open::show_recent_files();
            }
            #[cfg(target_os = "linux")]
            "--device-levels" => return open::device_levels(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--mouse" => return open::mouse(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--touchpad" => return open::touchpad(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--key-repeat" => return open::key_repeat(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--slow-keys" => return open::keyboard_filter(&args.collect::<Vec<_>>(), false),
            #[cfg(target_os = "linux")]
            "--bounce-keys" => return open::keyboard_filter(&args.collect::<Vec<_>>(), true),
            #[cfg(target_os = "linux")]
            "--sticky-keys" => return open::sticky_keys(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--mouse-keys" => return open::mouse_keys(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--language-settings" => return open::language_settings(&args.collect::<Vec<_>>()),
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
            "--terminal-open" => return open::terminal_open(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--terminal-tabs" => return open::terminal_tabs(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--terminal-panes" => return open::terminal_panes(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--yourdesk" => return open::yourdesk(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--media-queue" => return open::media_queue::run(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--focus-timer" => return desktop_controls::focus(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--widgets" | "--on-screen-keyboard" => return desktop_controls::run(arg=="--widgets",&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--dock" => return open::dock(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--terminal-layout" => return terminal_layout::run(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--file-layout" => return file_layout::run(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--file-tabs" => return open::file_tabs(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--selected-files" => return open::selected_files(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--file-selection" => return open::file_selection(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--file-transfers" => return open::file_transfers(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--slide-show" => return open::slide_show(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--editor-lines" => return open::editor_lines(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--editor-position" => return open::editor_position(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--display-info" => {
                const USAGE: &str = "用法  agenticos --display-info [--retry] [--json]\n       agenticos --display-info --help";
                let options: Vec<_> = args.collect();
                let options: Vec<_> = options.iter().map(String::as_str).collect();
                return match options.as_slice() {
                    [] => open::display_info(false),
                    ["--json"] => open::display_info(true),
                    ["--retry"] => open::retry_graphics(false),
                    ["--retry", "--json"] | ["--json", "--retry"] => open::retry_graphics(true),
                    ["--help"] => { println!("{USAGE}"); Ok(()) }
                    _ => bail!("{USAGE}"),
                };
            }
            #[cfg(target_os = "linux")]
            "--airdrop" => return airdrop::run(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--clipboard-text" => return open::clipboard_text(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--browser-performance" => return open::browser_performance(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--browser-status" => return open::browser_status(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--browser-open" => return open::browser_open(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--clipboard-history" => return open::clipboard_history(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--video" => return video::run(args.map(Into::into).collect()),
            "--plan-report" => return agenticos::plans::report::cli(args),
            "--plan-status" => return agenticos::plans::status::cli(args),
            "--plan-evidence" => return agenticos::plans::evidence::cli(args),
            #[cfg(target_os = "linux")]
            "--firewall" => return agenticos::firewall::cli(args),
            #[cfg(target_os = "linux")]
            "--local-ai-api" => return agenticos::local_ai_api::cli(args.collect()),
            #[cfg(target_os = "linux")]
            "--local-ai-pool" => {
                let action = args.next().unwrap_or_else(|| "status".to_owned());
                if args.next().is_some() { bail!("用法 agenticos --local-ai-pool [status|text|image|all]"); }
                println!("{}", agenticos::session::images::pool_control(&action)?);
                return Ok(());
            }
            #[cfg(target_os = "linux")]
            "--local-ai-budget" => {
                let budget = agenticos::monitor::inference_budget();
                match args.next().as_deref() {
                    Some("--launcher") if args.next().is_none() =>
                        println!("{} {}", budget.cache_ram_mib, budget.threads.unwrap_or(0)),
                    None => println!("{}", serde_json::to_string(&budget)?),
                    _ => bail!("用法 agenticos --local-ai-budget [--launcher]"),
                }
                return Ok(());
            }
            #[cfg(target_os = "linux")]
            "--local-ai-status" => {
                return agenticos::provider::local_status_cli(&args.collect::<Vec<_>>());
            }
            #[cfg(target_os = "linux")]
            "--local-ai-benchmark" => {
                return agenticos::provider::local_benchmark_cli(&args.collect::<Vec<_>>());
            }
            #[cfg(target_os = "linux")]
            "--plan-control" => return open::plan_control(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--color-meter" => return open::color_meter(&args.collect::<Vec<_>>()),
            "--conversation-export" => return agenticos::session::export_conversation_cli(args),
            "--conversation-history" => return agenticos::session::conversation_history_cli(args),
            "--conversation-context" => return agenticos::session::conversation_context_cli(args),
            "--global-memory" => return agenticos::store::global_memory_cli(args),
            "--conversation-search" => return agenticos::session::conversation_search_cli(args),
            #[cfg(target_os = "linux")]
            "--conversation-edit" => return open::conversation_edit(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--conversation-archive" => return open::conversation_archive(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--conversation-read-state" => return open::conversation_read_state(&args.collect::<Vec<_>>()),
            #[cfg(not(target_os = "linux"))]
            "--conversation-read-state" => return agenticos::session::conversation_read_state_cli(args),
            #[cfg(target_os = "linux")]
            "--conversation-fork" => return open::conversation_fork(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--conversation-open" => return open::conversation_open(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--conversation-compact" => return open::conversation_compact(&args.collect::<Vec<_>>()),
            "--reply-status" => return agenticos::session::reply_status_cli(args),
            "--reply-history" => return agenticos::session::reply_history_cli(args),
            #[cfg(target_os = "linux")]
            "--reply-follow" => {
                let connect = if unsafe { libc::geteuid() } == 0 { None } else { Some(open::reply_follow_channel) };
                return agenticos::session::reply_follow_cli(args, connect.map(|connect| connect as _));
            }
            #[cfg(not(target_os = "linux"))]
            "--reply-follow" => return agenticos::session::reply_follow_cli(args, None),
            #[cfg(target_os = "linux")]
            "--reply-profile" => {
                if args.collect::<Vec<_>>() != ["--json"] { bail!("用法 agenticos --reply-profile --json"); }
                println!("{}",local_bridge().provider_profile()?);
                return Ok(());
            }
            #[cfg(target_os = "linux")]
            "--reply-live" => return open::reply_activity(&args.collect::<Vec<_>>(),false),
            #[cfg(target_os = "linux")]
            "--reply-stop" => return open::reply_activity(&args.collect::<Vec<_>>(),true),
            #[cfg(target_os = "linux")]
            "--reply-send" => return open::reply_send(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--reply-followup" => return open::reply_followup(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--reply-steer" => return open::reply_steer(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--reply-question" => return open::reply_question(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--reply-resume" => return open::reply_resume(&args.collect::<Vec<_>>()),
            #[cfg(target_os = "linux")]
            "--reply-queue" => return open::reply_queue(&args.collect::<Vec<_>>()),
            "--tool-log" => return agenticos::session::tool_log_cli(args),
            "--find-tools" => {
                #[cfg(target_os = "linux")]
                let manifest = open::system_tool_manifest;
                #[cfg(not(target_os = "linux"))]
                let manifest = || None;
                return agenticos::agent::find_tools_cli(args, manifest);
            }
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
            "--memory-backup-save" => {
                ensure!(args.next().is_none(), "多餘的備份參數");
                return agenticos::plans::report::save_memory_backup_from_stdin();
            }
            #[cfg(target_os = "linux")]
            "--conversation-export-save" => {
                let id = args.next().context("缺少對話識別碼")?;
                ensure!(args.next().is_none(), "多餘的匯出參數");
                return agenticos::plans::report::save_conversation_from_stdin(&id);
            }
            #[cfg(target_os = "linux")]
            "--tool-result-export-save" => {
                let id = args.next().context("缺少對話識別碼")?;
                ensure!(args.next().is_none(), "多餘的匯出參數");
                return agenticos::plans::report::save_tool_result_from_stdin(&id);
            }
            #[cfg(target_os = "linux")]
            "--tool-audit-export-save" => {
                let id = args.next().context("缺少對話識別碼")?;
                ensure!(args.next().is_none(), "多餘的匯出參數");
                return agenticos::plans::report::save_tool_audit_from_stdin(&id);
            }
            #[cfg(target_os = "linux")]
            "--guest-file-export-save" => {
                let name = args.next().context("缺少成果檔名")?;
                ensure!(args.next().is_none(), "多餘的匯出參數");
                return agenticos::plans::report::save_guest_file_from_stdin(&name);
            }
            #[cfg(target_os = "linux")]
            "--guest-output-folder-save" => {
                ensure!(args.next().is_none(), "多餘的匯出參數");
                return agenticos::plans::report::save_guest_folder_from_stdin();
            }
            "--provider-setup" => {
                let options = args.collect::<Vec<_>>();
                #[cfg(target_os = "linux")]
                if let [action, scope, id] = options.as_slice()
                    && action == "account-run" && scope == "installed"
                    && agenticos::provider::path().try_exists().unwrap_or(true)
                {
                    let profile = local_bridge().provider_profile()?;
                    if profile["group"] != "account" || profile["provider"] != id.as_str() {
                        bail!("桌面供應商已切換，請重新開啟目前的 Agent");
                    }
                }
                return agenticos::provider::setup(options);
            }
            "--ota" => return ota::run(args.collect()),
            "--graphics-drivers" => return graphics_drivers::run(&args.collect::<Vec<_>>()),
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
                println!("  --plan-evidence --help 查閱背景計畫已保存的證據原文");
                #[cfg(target_os = "linux")]
                println!("  --firewall --help   查看及設定入站防火牆");
                #[cfg(target_os = "linux")]
                println!("  --local-ai-api --help   管理本地 AI 對外 API");
                #[cfg(target_os = "linux")]
                println!("  --local-ai-pool         桌面帳號查詢 CUDA 模型池，指定 text、image 或 all 卸載閒置模型");
                #[cfg(target_os = "linux")]
                println!("  --local-ai-budget       查看目前推論啟動建議值");
                #[cfg(target_os = "linux")]
                println!("  --local-ai-status       查看本地模型與推論後端");
                #[cfg(target_os = "linux")]
                println!("  --local-ai-benchmark    量測本地模型的首段文字延遲與生成速度");
                println!("  --transform --help   串接 JSON 與 JSONL 批次取欄、排版、編解碼與 SHA-256");
                println!("  --mcp                啟動全系統 MCP，支援 --allow、--deny、--page-size、--parallel-queries 和 --defer-tools 按需搜尋");
                println!("  --local-tool --help  列出或呼叫本機工具");
                #[cfg(target_os="linux")]
                println!("  --uart --help        UART 串列埠與收發工作階段");
                println!("  --rea --help         REA 反組譯檔案或十六進位資料");
                println!("  --regex --help       比對文字、檢查捕獲群組及預覽取代");
                println!("  --checksums --help   計算與比對 SHA-256、CRC-32");
                println!("  --cron-preview       向前或向後推算 cron 排程時刻");
                println!("  --compare-lists      核對兩份清單的缺漏、重複次數與來源列號");
                println!("  --recipe-scale       依份數換算食材用量，保留精確分數");
                println!("  --percentage         計算占比、增減幅與反推原值");
                println!("  --weighted-average   計算加權平均、總分區間與達標所需分數");
                println!("  --trip-cost          估算行車費用、比較車輛與同行分攤");
                println!("  --compare-versions   比較語意化版本並列出可更新版本");
                println!("  --raid-capacity      比較磁碟陣列可用容量及備援開銷");
                println!("  --energy-cost        估算家電用電量、待機耗電與電費");
                println!("  --url-inspect      離線檢視網址與移除查詢參數");
                println!("  --unit-price         比較折後單價與買足需求的整組金額");
                println!("  --split-bill         多人代墊、按份分帳及結清建議");
                println!("  --board-replay       重播圍棋或五子棋棋譜，核對盤面與勝負");
                println!("  --mines-hint         從公開盤面推導踩地雷提示");
                println!("  --starlight-hint         計算星光迴路最短解，或用 --moves 試走");
                println!("  --workdays           計算工作日與推算到期日");
                println!("  --timesheet          合計跨日班次工時與休息分鐘");
                println!("  --provider-manager   查詢目前供應商或透過桌面傳送對話");
                println!("  --online-agents      檢查線上 Agent 的 CLI 執行檔");
                println!("  --image-size         計算圖片比例、留白與裁切範圍");
                println!("  --subnet             離線計算 IPv4 或 IPv6 網段、檢查位址與比對網段");
                println!("  --permissions        換算、比較檔案權限或預覽 umask");
                println!("  --color-contrast     計算前景色與背景色的文字對比");
                println!("  --uuid --help        產生、檢查、批次轉換 UUID 或找出重複值");
                println!("  --text-diff --help   逐行比對兩份文字，輸出統一格式差異");
                println!("  --table --help       跨表查找、轉換、轉置或去重 CSV、TSV 和 JSON 表格");
                println!("  --codec --help       轉換文字、Base64、十六進位、URL 元件及原始位元組");
                println!("  --json-tools --help  驗證與轉換 JSON／JSONL、產生與套用 JSON Patch、排版、依 JSON Pointer 取值或列出鍵名");
                println!("  --calculate --help   計算算式或開啟原生計算機");
                println!("  --characters --help 查閱字元、特殊符號及 Unicode 碼位");
                println!("  --audio-spatial --help  虛擬 7.1 雙耳處理與逐喇叭測試");
                println!("  --apps --help       搜尋應用程式庫與安裝狀態");
                #[cfg(target_os = "linux")]
                {
                    println!("  --plan-control --help 建立、開啟及控制背景計畫");
                    println!("  --reply-question --help 查閱或回答前景 Agent 提問");
                    println!("  --color-meter --help 開啟螢幕取色器或讀取已選色值");
                    println!("  --screenshot --help 擷取圖形桌面，支援選區、倒數、PNG 與剪貼簿");
                    println!("  --screen-record --help 錄製全螢幕或區域為 MKV");
                    println!("  --wallpaper --help 設定桌布與顯示桌面");
                    println!("  --files --help     垃圾桶與 Linux 檔案操作說明");
                    println!("  --svn status|info|diff 絕對目錄  以 JSON 讀取本機 SVN 工作副本");
                    println!("  --file-diff 左檔 右檔  輸出統一差異格式");
                    println!("  --file-merge 本機檔 共同基底 傳入檔  輸出三方合併結果，衝突時回傳 1");
                    println!("  --git-status 路徑 [--filter 分類] [起始索引 清單識別碼]  以 JSON 讀取 Git 分支與工作樹狀態");
                    println!("  --git-blame 絕對目錄 相對檔名 起始行 行數 [提交編號]  追查已提交行的作者及來源，每次至多 32 行");
                    println!("  --git-history 路徑 [--file 相對檔名 | --filter first-parent|merges|no-merges|roots|branches|remotes|tags|stashes|ahead|behind|all]  以 JSON 讀取 Git 提交紀錄");
                    println!("  --git-diff 目錄 來源 檔案 [--context 前後行數] [--page 起始索引 anchor [--origin 頁內索引]]  預覽 Git 差異或追查行來源");
                    println!("  --git-commit 路徑 提交識別碼 [起始索引]  以 JSON 讀取提交的變更路徑");
                    println!("  --open 路徑        用桌面應用程式開啟本機檔案");
                    println!("  --mail             開啟郵件 App");
                    println!("  --spreadsheet --help   讀取或另存 Excel 活頁簿");
                    println!("  --office --help   讀取或另存 Word 文件與 PowerPoint 簡報");
                    println!("  --spotify          開啟 Spotify 音樂 App");
                    println!("  --netflix          開啟 Netflix 影音 App");
                    println!("  --android --help   檢查或開啟 Android APK");
                    println!("  --open-with --help 選擇這次開啟檔案的桌面應用程式");
                    println!("  --open-result --help 用 JSON 回報桌面是否接受檔案開啟要求");
                    println!("  --editor-position  查閱文字編輯器目前的行號與欄號");
                    println!("  --reveal [--follow-link] 路徑  在檔案管理員中選取項目或符號連結的目標");
                    println!("  --browser-performance [--json]  取樣一秒的瀏覽器畫面更新與桌面重繪");
                    println!("  --browser-status [--wait] [--json]  查詢瀏覽器狀態，可等待首張畫面");
                    println!("  --browser-open 網址 | --stdin | --tabs  在 Chrome 開啟網頁，--tabs 每行一個網址");
                    println!("  --clipboard-history --help  開啟、篩選、查詢或清除剪貼簿記錄");
                    println!("  --airdrop --help          附近裝置探索與 AirDrop 傳輸");
                    println!("  --clipboard-text --help    從終端機讀寫桌面剪貼簿文字");
                    println!("  --display-info      查閱桌面合成器和螢幕輸出，可用 --retry 重試 Vulkan");
                    println!("  --graphics-drivers  列出相容的圖形設定，可加 --packages 列出套件");
                    println!("  --terminal-directory 查閱目前終端機分頁的本機工作資料夾");
                    println!("  --notification-mode 查閱桌面目前的勿擾模式");
                    println!("  --notification-schedule --help  查閱、新增或移除勿擾排程");
                    println!("  --screen-saver       水族箱螢幕保護與動畫桌布");
                    println!("  --screen-idle        查閱或調整閒置熄屏時間與鎖定");
                    println!("  --keep-awake --help  暫停閒置熄屏或跟隨命令執行期間");
                    println!("  --startup-apps      查看或設定開機時開啟的內建應用程式");
                    println!("  --ota history       查看本機的系統更新紀錄（可加 --json）");
                    println!("  --display-color     查閱、設定或切換色彩濾鏡");
                    println!("  --display-motion    查閱或設定減少動態效果");
                    println!("  --magnifier        查閱、設定或切換桌面放大鏡");
                    println!("  --timer              列出、建立、暫停、繼續、延長、重新開始或移除倒數計時器");
                    println!("  --stopwatch --help   查看碼表、開始、暫停、繼續、分圈、歸零或匯出 CSV");
                    println!("  --alarm --help       開啟、查詢、排定或停止鬧鐘");
                    println!("  --windows --help     查閱與排列視窗、管理虛擬桌面");
                    println!("  --settings --help    查找、開啟或列出系統設定頁面");
                    println!("  --shortcuts --help   列出或搜尋桌面鍵盤快捷鍵");
                    println!("  --recent-files       開啟最近開啟的檔案");
                    println!("  --device-levels      查詢或調整桌面音量與背光亮度");
                    println!("  --mouse --help       查詢或調整指標速度與捲動方向");
                    println!("  --touchpad --help    查詢觸控板與調整觸控手勢");
                    println!("  --key-repeat --help  查詢或調整實體按鍵的重複輸入");
                    println!("  --slow-keys --help  查詢或調整慢速鍵及按鍵接受延遲");
                    println!("  --bounce-keys --help  查詢或調整防連按及重按間隔");
                    println!("  --sticky-keys --help  查詢或調整暫留按鍵");
                    println!("  --mouse-keys --help  查詢或調整鍵盤指標控制");
                    println!("  --language-settings  切換桌面語言、輸入法或查閱語音設定");
                    println!("  --terminal-open [-]  開啟新終端機分頁，- 從標準輸入預填單行草稿，等待手動執行");
                    println!("  --terminal-tabs [--json | --status-json | reopen | move-left ID | move-right ID | move-to ID 位置 [--json]]  查閱、排序或重新開啟終端機分頁");
                    println!("  --terminal-panes zoom|restore|swap|move new|分頁識別碼  調整目前的分割窗格");
                    println!("  --media-queue --help  查閱、加入、切換、重排與移除播放項目");
                    println!("  --focus-timer [status | start | pause | resume | reset | set-5 | set-15 | set-25 | set-45 | set-60] [--json]  控制桌面番茄鐘");
                    println!("  --widgets [list | show ID | hide ID | place ID COL ROW COLS ROWS] [--json]  查閱與調整桌面 Widget");
                    println!("  --on-screen-keyboard [status | show | hide] [--json]  查閱或切換螢幕鍵盤");
                    println!("  --dock [--json | move ID before|after ID]  查閱或重排 Dock 釘選項目");
                    println!("  --terminal-layout save|open|show [--json]  儲存、開啟或查閱終端機配置");
                    println!("  --file-tabs --help   查閱、切換、排列、複製、關閉或重開檔案分頁");
                    println!("  --selected-files [續讀游標] [--json] 查詢一般資料夾的已選名稱");
                    println!("  --file-selection [status | on | off | info | all | invert | clear | same-extension | same-category | same-size | larger | smaller | newer | older | same-day | same-stem | files | folders | empty-files | no-extension | today | yesterday | this-week | last-week | this-month | last-month | hidden | links] [--json] 調整檔案勾選");
                    println!("  --file-transfers --help   查閱、暫停、繼續或取消檔案傳輸");
                    println!("  --video --help     Vulkan 影片生成");
                }
                println!("  --plan-report --list|計畫識別碼 [資料目錄]    列出計畫或輸出 Markdown 報告");
                println!("  --plan-report --compare 計畫識別碼 [資料目錄]    與來源計畫比較驗收");
                println!("  --conversation-export [--json] [--include-incomplete] --list|--current|對話識別碼 [資料目錄]    列出或匯出已保存的對話");
                println!("  --conversation-context --help   預覽對話上下文與摘要");
                println!("  --global-memory --help    管理、備份或還原跨對話的記憶");
                println!("  --conversation-search --help    搜尋一般、待接續或已封存的對話");
                println!("  --conversation-history --help   分頁查閱已儲存的對話訊息");
                #[cfg(target_os = "linux")]
                println!("  --conversation-edit --help   重新命名或刪除指定對話");
                #[cfg(target_os = "linux")]
                println!("  --conversation-archive --help   封存或還原指定對話");
                println!("  --conversation-read-state --help   查詢或更新對話的已讀狀態");
                #[cfg(target_os = "linux")]
                println!("  --conversation-fork --help      建立可從指定歷史訊息接續的對話分支");
                #[cfg(target_os = "linux")]
                println!("  --conversation-open --help      在桌面開啟對話或指定訊息");
                #[cfg(target_os = "linux")]
                println!("  --conversation-compact start|reset ID [--json]   壓縮較早的對話上下文或清除摘要");
                println!("  --reply-status --help  查詢待接續或已記錄的回覆");
                println!("  --reply-history --help   查閱回覆嘗試的結果或等待指定執行結束");
                println!("  --reply-follow --help    追蹤單次回覆的進度並取得完整文字");
                #[cfg(target_os = "linux")]
                println!("  --reply-profile --json  查詢目前模型的思維強度選項\n  --reply-live [--json]  查詢目前執行中的回覆與工具\n  --reply-stop 執行識別碼  向指定回覆送出停止要求");
                #[cfg(target_os = "linux")]
                println!("  --reply-steer 執行識別碼 --stdin [--json]  為指定回覆補充指示");
                #[cfg(target_os = "linux")]
                println!("  --reply-send 對話識別碼|--new --stdin [--effort none|on|low|medium|high|xhigh] [--wait 秒] [--json]  在既有或新對話送出提問");
                println!("  --reply-send --fork 來源對話 --at 訊息序號 --stdin [--wait 秒] [--json]  修改歷史提問並在分支送出");
                #[cfg(target_os = "linux")]
                println!("  --reply-followup --help  排入、查看或移除下一則提問");
                #[cfg(target_os = "linux")]
                println!("  --reply-resume --help  接續目前的回覆，或開啟指定對話並接續");
                #[cfg(target_os = "linux")]
                println!("  --reply-queue --help  移出或恢復待接續回覆");
                #[cfg(target_os = "linux")]
                println!("  --world-clock --help  開啟世界時鐘、查詢各時區時間及管理常用清單");
                println!("  --tool-log --help    查閱工具紀錄、檢查點與結果");
                println!("  --find-tools --help  查找 Agent 工具名稱與參數");
                #[cfg(target_os = "linux")]
                println!("  --print --help       查詢印表機與列印紀錄、送印及取消工作");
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
