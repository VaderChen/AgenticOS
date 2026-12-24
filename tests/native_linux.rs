//! 需在具有原生開發工具鏈與隔離啟動器的 Linux 裝置執行。
#![cfg(target_os = "linux")]
use agenticos::{development::native_apps, store::Desktop};
use anyhow::{Result, ensure};

#[test]
#[ignore = "需要裝置上的 GCC、Rust 及 Linux 命名空間"]
fn compile_and_run_isolated_apps() -> Result<()> {
    let mut desktop = Desktop::default();
    for (id, lang, expected, source) in [
        (
            "smoke.gcc",
            "c",
            "GCC 實機",
            r#"#include <stdio.h>
#include <unistd.h>
#include <sys/socket.h>
int main(void) {
    char input[64];
    if (!getuid() || access("/etc/agenticos/provider.json", F_OK) == 0 ||
        socket(AF_INET, SOCK_STREAM, 0) >= 0 || !fgets(input, sizeof input, stdin)) return 3;
    printf("GCC %s", input); return 0;
}"#,
        ),
        (
            "smoke.rust",
            "rust",
            "Rust 實機",
            r#"use std::io::{self,BufRead}; fn main(){
    let input=io::stdin().lock().lines().next().unwrap().unwrap();
    println!("Rust {}",input);
}"#,
        ),
        (
            "smoke.cpp",
            "cpp",
            "C++ 實機",
            r#"#include <iostream>
#include <string>
#include <vector>
int main() { std::string line; std::getline(std::cin, line);
    std::vector<std::string> messages{"C++ " + line}; std::cout << messages.at(0) << '\n'; }"#,
        ),
    ] {
        native_apps::build(&mut desktop, id, lang, "Compiler test", "編譯測試", source)?;
        ensure!(
            native_apps::run(&mut desktop, id, "前置檢查").is_err(),
            "未安裝的 App 可執行"
        );
        desktop.install(id, true)?;
        native_apps::run(&mut desktop, id, "實機")?;
        let p = &desktop.apps[id];
        let out = &p.values["output"].text;
        assert_eq!(out, expected);
        println!("{id} {out}");
        desktop.install(id, false)?;
        assert!(native_apps::run(&mut desktop, id, "卸載").is_err());
    }
    let source = r##"#include <agenticos.h>
int main() { return agenticos_present(R"({"type":"web","html":"<p>SDK WebView</p>"})"); }"##;
    native_apps::build(
        &mut desktop,
        "smoke.cpp-web",
        "cpp",
        "Web view",
        "網頁視圖",
        source,
    )?;
    desktop.install("smoke.cpp-web", true)?;
    native_apps::run(&mut desktop, "smoke.cpp-web", "")?;
    ensure!(
        matches!(&desktop.apps["smoke.cpp-web"].rendered_view,
        Some(agenticos::apps::AppView::Web{html,..}) if html.as_str()=="<p>SDK WebView</p>"),
        "App SDK 未產生 WebView"
    );
    println!("C++ SDK 已交付 WebView");
    Ok(())
}

fn conversation_on_device(prompt: &str, timeout_seconds: u64) -> Result<(String, Desktop)> {
    use agenticos::{
        device::voice::Voice,
        models::auth::Api,
        session::Session,
        store::Store,
        wire::{Wire, read_frame, write_frame},
    };
    use std::{
        net::Shutdown,
        os::unix::net::UnixStream,
        path::Path,
        time::{Duration, Instant},
    };
    let temp = tempfile::tempdir()?;
    let mut store = Store::open(temp.path())?;
    store.seed(Path::new("/opt/agenticos"))?;
    let api = Api::new()?;
    let stop = api.stop.clone();
    let (host, mut client) = UnixStream::pair()?;
    let timeout = Duration::from_secs(timeout_seconds);
    client.set_read_timeout(Some(timeout))?;
    let mut sess = Session::new(
        store,
        api,
        Wire::new(host)?,
        Box::new(Voice::new(Path::new("/opt/agenticos"), stop)),
    );
    sess.load_linux_provider()?;
    ensure!(sess.provider.is_some(), "缺少 API profile");
    let thread = std::thread::spawn(move || sess.serve());
    write_frame(&mut client, b'H', "1")?;
    write_frame(&mut client, b'Q', prompt)?;
    let end = Instant::now() + timeout;
    let mut reply = String::new();
    while Instant::now() < end {
        let f = read_frame(&mut client)?;
        match f.0 {
            b'a' => reply = f.1,
            b'P' if f.1 == "0" => break,
            b'S' if f.1.ends_with("_error") => anyhow::bail!("Agent 狀態 {}", f.1),
            _ => {}
        }
    }
    client.shutdown(Shutdown::Both)?;
    thread.join().unwrap()?;
    Ok((reply, Store::open(temp.path())?.desktop.clone()))
}

#[test]
#[ignore = "會透過已設定的 Wi-Fi 和供應商進行一次實際對話"]
fn wifi_responses_on_device() -> Result<()> {
    let state = std::fs::read_to_string("/run/agenticos-wifi/status")?;
    ensure!(state.starts_with("online "), "平板 Wi-Fi 尚未連線");
    let (reply, _) = conversation_on_device("Please reply with only P10-WIFI-OK.", 150)?;
    ensure!(reply.contains("P10-WIFI-OK"), "沒有收到指定驗收回覆");
    println!("Wi-Fi 已取得位址，平板的 Rust Agent 經 Responses API 收到 P10-WIFI-OK。");
    Ok(())
}

#[test]
#[ignore = "需要已啟動的本地推論服務及測試專用供應商設定"]
fn local_ai_responses_on_device() -> Result<()> {
    use agenticos::models::provider::{self, Kind, Provider};
    use anyhow::Context;

    let profile = Provider::load(&provider::path())?.context("缺少本地供應商設定")?;
    ensure!(profile.provider == Kind::Local, "驗證需使用本地 AI");
    let (reply, _) = conversation_on_device("Reply with only AGENTICOS-LOCAL-OK.", 330)?;
    ensure!(reply.contains("AGENTICOS-LOCAL-OK"), "沒有收到指定驗收回覆");
    println!("{} 已透過 AgenticOS 完成串流文字對話。", profile.model);
    Ok(())
}

#[test]
#[ignore = "需要已啟動的本地推論服務及測試專用供應商設定"]
fn local_ai_tool_on_device() -> Result<()> {
    use agenticos::models::provider::{self, Kind, Provider};
    use anyhow::Context;

    let profile = Provider::load(&provider::path())?.context("缺少本地供應商設定")?;
    ensure!(profile.provider == Kind::Local, "驗證需使用本地 AI");
    let (reply, desktop) = conversation_on_device(
        "請實際使用系統工具 local_time 讀取這台裝置的日期與 UTC 時差，再用繁體中文回答。",
        330,
    )?;
    ensure!(
        desktop
            .observations
            .iter()
            .any(|entry| entry.name == "local_time"),
        "本地模型未透過 Agent 執行日期查詢"
    );
    ensure!(!reply.is_empty(), "缺少日期查詢的回覆");
    println!("{} 已執行 Agent 系統工具並回覆。", profile.model);
    Ok(())
}

#[test]
#[ignore = "會透過已設定的供應商設計 App，需裝置工具鏈"]
fn agent_designs_native_app_on_device() -> Result<()> {
    let id = "smoke.agent-square";
    let (_, mut desktop) = conversation_on_device(
        "請幫我在這台裝置上用 C++ 設計、編譯並安裝一個 App，套件 ID 為 smoke.agent-square。從標準輸入讀取一個整數，只輸出它的平方。請用系統工具完成。",
        150,
    )?;
    for name in ["build_native_app", "install_app"] {
        ensure!(
            desktop.observations.iter().any(|o| o.name == name),
            "缺少工具呼叫 {name}"
        );
    }
    native_apps::run(&mut desktop, id, "13")?;
    ensure!(
        desktop.apps[id].values["output"].text.trim() == "169",
        "平方計算結果不符"
    );
    desktop.install(id, false)?;
    println!("平板的 Agent 已設計、編譯並安裝 C++ App，輸入 13 得到 169。");
    Ok(())
}
