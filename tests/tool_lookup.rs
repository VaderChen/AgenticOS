use agenticos::{
    agent::Agent,
    auth::Api,
    responses::{Model, Round},
    session::Session,
    store::Store,
    voice::Microphone,
    wire::{Wire, read_frame, write_frame},
};
use anyhow::{Result, ensure};
use serde_json::{Value, json};
use std::{net::Shutdown, os::unix::net::UnixStream, thread, time::Duration};

struct Discovery(u8);
impl Model for Discovery {
    fn round(
        &mut self,
        h: &[Value],
        tools: &[Value],
        _: &str,
        _: &mut dyn FnMut(&str) -> Result<()>,
    ) -> Result<Round> {
        let has = |ns: &str, name: &str| {
            tools.iter().any(|t| {
                t["name"] == ns
                    && t["tools"]
                        .as_array()
                        .unwrap()
                        .iter()
                        .any(|s| s["name"] == name)
            })
        };
        assert!(has("desktop", "find_tools"));
        let (ns, name, args) = match self.0 {
            0 => {
                assert!(!has("cli", "grep"));
                ("desktop", "find_tools", json!({"query":"grep"}))
            }
            1 => {
                assert!(has("cli", "grep"));
                let output: Value =
                    serde_json::from_str(h.last().unwrap()["output"].as_str().unwrap())?;
                assert_eq!(output["matches"][0]["tool"]["name"], "grep");
                (
                    "cli",
                    "grep",
                    json!({"text":"平板正常\n桌面正常\n","pattern":"平板"}),
                )
            }
            _ => {
                let output: Value =
                    serde_json::from_str(h.last().unwrap()["output"].as_str().unwrap())?;
                assert_eq!(output["stdout"], "平板正常\n");
                return Ok(Round {
                    text: "完成".into(),
                    items: vec![],
                });
            }
        };
        self.0 += 1;
        Ok(Round {
            text: String::new(),
            items: vec![
                json!({"type":"function_call","call_id":self.0.to_string(),"namespace":ns,"name":name,"arguments":args.to_string()}),
            ],
        })
    }
}
#[test]
fn deferred_cli_can_be_found_and_executed() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let (sock, _client) = UnixStream::pair()?;
    let mut wire = Wire::new(sock)?;
    let mut agent = Agent::new(&mut store, &mut wire, &Value::Null, &[]);
    assert_eq!(
        agent.answer(
            &mut Discovery(0),
            vec![json!({"role":"user","content":"幫我一下"})]
        )?,
        "完成"
    );
    Ok(())
}

struct Silent;
impl Microphone for Silent {
    fn start(&mut self, _: &str) -> Result<()> {
        anyhow::bail!("測試不使用麥克風")
    }
    fn stop(&mut self) -> Result<String> {
        anyhow::bail!("測試不使用麥克風")
    }
}
#[test]
#[ignore = "需於有網路與裝置模型憑證的平板執行"]
fn p10_weather_and_cli() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let store = Store::open(dir.path())?;
    let (host, mut ui) = UnixStream::pair()?;
    ui.set_read_timeout(Some(Duration::from_secs(120)))?;
    let mut session = Session::new(store, Api::new()?, Wire::new(host)?, Box::new(Silent));
    session.load_linux_provider()?;
    ensure!(session.provider.is_some(), "缺少平板憑證");
    let worker = thread::spawn(move || session.serve());
    write_frame(&mut ui, b'G', "zh-TW")?;
    for question in [
        "請問新竹天氣如何",
        "請用 curl 存取 https://example.com/，告訴我 HTTP 狀態碼。",
    ] {
        write_frame(&mut ui, b'Q', question)?;
        loop {
            let frame = read_frame(&mut ui)?;
            if frame.0 == b'K' {
                break;
            }
            ensure!(
                frame.0 != b'S' || frame.1 == "ready" || frame.1 == "working",
                "{}",
                frame.1
            );
        }
    }
    ui.shutdown(Shutdown::Both)?;
    drop(ui);
    worker.join().unwrap()?;
    let store = Store::open(dir.path())?;
    let log = &store.desktop.observations;
    for o in log {
        println!("工具 {} {}", o.name, o.arguments);
    }
    let rows = |name: &str| -> Vec<Value> {
        log.iter()
            .filter(|o| o.name == name)
            .map(|o| serde_json::from_str(&o.result).unwrap())
            .collect()
    };
    for result in rows("get_weather") {
        println!(
            "天氣狀態 {} {} {}",
            result["status"], result["place"]["id"], result["current"]
        );
    }
    for m in &store.desktop.active()?.messages {
        if m.role == "assistant" {
            println!("助理 {}", m.content);
        }
    }
    ensure!(
        rows("get_weather")
            .iter()
            .any(|v| v["place"]["id"] == 1675151 && v["current"]["temperature_2m"].is_number()),
        "未取得新竹市天氣"
    );
    ensure!(
        rows("curl").iter().any(|v| v["http_status"] == 200),
        "未取得 HTTP 200"
    );
    Ok(())
}
