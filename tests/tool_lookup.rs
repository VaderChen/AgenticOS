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

struct Discovery<'a> {
    round: u8,
    namespace: &'a str,
    query: &'a str,
    name: &'a str,
    args: Value,
    expected: &'a str,
}
impl Model for Discovery<'_> {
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
        let (ns, name, args) = match self.round {
            0 => {
                assert!(!has(self.namespace, self.name));
                ("desktop", "find_tools", json!({"query":self.query}))
            }
            1 => {
                assert!(has(self.namespace, self.name));
                let output: Value =
                    serde_json::from_str(h.last().unwrap()["output"].as_str().unwrap())?;
                let matches = output["matches"].as_array().unwrap();
                if self.namespace == "cli" {
                    assert_eq!(matches[0]["tool"]["name"], self.name);
                }
                assert!(matches.iter().any(|m| m["namespace"] == self.namespace && m["tool"]["name"] == self.name));
                (self.namespace, self.name, self.args.clone())
            }
            _ => {
                let output: Value =
                    serde_json::from_str(h.last().unwrap()["output"].as_str().unwrap())?;
                let stdout = output["stdout"].as_str().unwrap();
                if self.expected.is_empty() {
                    assert!(stdout.is_empty());
                } else {
                    assert!(stdout.contains(self.expected));
                }
                return Ok(Round {
                    text: "完成".into(),
                    items: vec![],
                });
            }
        };
        self.round += 1;
        Ok(Round {
            text: String::new(),
            items: vec![
                json!({"type":"function_call","call_id":self.round.to_string(),"namespace":ns,"name":name,"arguments":args.to_string()}),
            ],
        })
    }
}
fn discover(query: &str, name: &str, args: Value, expected: &str) -> Result<()> {
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let (sock, _client) = UnixStream::pair()?;
    let mut wire = Wire::new(sock)?;
    let mut agent = Agent::new(&mut store, &mut wire, &Value::Null, &[]);
    assert_eq!(
        agent.answer(
            &mut Discovery {
                round: 0,
                namespace: "cli",
                query,
                name,
                args,
                expected
            },
            vec![json!({"role":"user","content":"幫我一下"})]
        )?,
        "完成"
    );
    Ok(())
}

#[test]
#[ignore = "需先建置兩種映像並安裝 QEMU 與對應韌體"]
fn discover_guest_file_checksum() -> Result<()> {
    use agenticos::{
        agent::kernel_tools,
        machine::{Arch, Guest},
    };
    let root = std::env::current_dir()?;
    for arch in Arch::BOTH {
        let dir = tempfile::tempdir()?;
        let mut store = Store::open(dir.path())?;
        let (_guest, socket) = Guest::start(&root, arch, dir.path(), true)?;
        let mut wire = Wire::new(socket)?;
        let deadline = std::time::Instant::now() + Duration::from_secs(40);
        let catalog = loop {
            let frame = wire.next_frame(Some(deadline))?;
            if frame.0 == b't' {
                break kernel_tools(&frame.1)?;
            }
        };
        wire.kernel_call("write", "/sample", "123456789")?;
        let mut agent = Agent::new(&mut store, &mut wire, &Value::Null, &catalog);
        let mut model = Discovery {
            round: 0,
            namespace: "system",
            query: "檔案完整性",
            name: "crc32",
            args: json!({"path":"/sample"}),
            expected: "cbf43926",
        };
        assert_eq!(
            agent.answer(
                &mut model,
                vec![json!({"role":"user","content":"幫我一下"})]
            )?,
            "完成"
        );
    }
    Ok(())
}

#[test]
fn deferred_cli_can_be_found_and_executed() -> Result<()> {
    discover(
        "grep",
        "grep",
        json!({"text":"平板正常\n桌面正常\n","pattern":"平板"}),
        "平板正常\n",
    )
}

#[test]
fn discover_delimited_fields() -> Result<()> {
    discover(
        "請根據分隔文字擷取欄位",
        "cut",
        json!({"text":"node\t平板\t32\t正常\nshort\t測試\nvm\t桌面\t64\t啟動\n","delimiter":"\t","fields":"2,4-"}),
        "平板\t正常\n測試\n桌面\t啟動\n",
    )
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要提供 PSI 的 Linux 核心"]
fn discover_system_pressure() -> Result<()> {
    discover(
        "檢查核心資源壓力",
        "system_pressure",
        json!({}),
        "cpu some avg10=",
    )
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要安裝 Linux 系統工具 agenticos-monitor"]
fn discover_network_counters() -> Result<()> {
    discover(
        "檢查網卡錯誤和封包丟棄",
        "network_counters",
        json!({}),
        "RX_DROPPED",
    )
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需在已安裝系統工具的 Linux 執行"]
fn discover_process_status() -> Result<()> {
    let pid = std::process::id();
    discover(
        "指定程序的父程序與執行緒數",
        "process_status",
        json!({"pid":pid.to_string()}),
        &format!("\n{pid}\t"),
    )
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需在已安裝系統工具的 Linux 執行"]
fn discover_device_sensors() -> Result<()> {
    discover(
        "檢查裝置溫度和 GPU 時脈",
        "hardware_sensors",
        json!({}),
        "SENSOR",
    )
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要具有可讀取 hwmon 晶片的 Linux"]
fn discover_hwmon() -> Result<()> {
    discover("檢查風扇轉速", "sensors", json!({}), "Adapter:")
}

#[cfg(target_os = "linux")]
#[test]
fn discover_filesystem_inodes() -> Result<()> {
    let output = std::process::Command::new("df")
        .arg("-Pi")
        .env("LC_ALL", "C")
        .output()?;
    ensure!(output.status.success(), "無法讀取 inode 用量");
    let report = String::from_utf8(output.stdout)?;
    let header = report.lines().next().unwrap();
    ensure!(
        header.contains("Inodes") && report.lines().nth(1).is_some(),
        "缺少掛載點的 inode 統計"
    );
    discover("檢查可用索引節點", "filesystem_inodes", json!({}), header)
}

#[test]
#[ignore = "需要提供模組清單的 Linux 核心及 lsmod"]
fn discover_kernel_modules() -> Result<()> {
    discover("列出已載入的核心模組", "lsmod", json!({}), "Module")
}

#[test]
fn discover_log_slices_and_checksum() -> Result<()> {
    discover(
        "前幾行",
        "head",
        json!({"text":"中\r\n後","lines":"1"}),
        "中\r\n",
    )?;
    discover(
        "最後幾行",
        "tail",
        json!({"text":"前\n尾","lines":"1"}),
        "尾",
    )?;
    discover(
        "校驗碼",
        "sha256sum",
        json!({"text":""}),
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855  -\n",
    )
}

#[test]
#[ignore = "需要 Linux 與已安裝的 iproute2"]
fn discover_routing_and_neighbor_tables() -> Result<()> {
    for (query, name, args, scope) in [
        (
            "預設閘道",
            "ip_route",
            &["route", "show", "table", "all", "default"][..],
            Some("default"),
        ),
        (
            "路由表",
            "ip_route",
            &["route", "show", "table", "all"][..],
            Some("all"),
        ),
        ("路由規則", "ip_rule", &["rule", "show"][..], None),
        ("鄰居快取", "ip_neigh", &["neigh", "show"][..], None),
    ] {
        for (flag, family) in [("-4", "ipv4"), ("-6", "ipv6")] {
            let reference = std::process::Command::new("ip")
                .arg(flag)
                .args(args)
                .output()?;
            ensure!(reference.status.success(), "無法讀取路由資料");
            let result = String::from_utf8(reference.stdout)?;
            let mut params = json!({"family":family});
            if let Some(scope) = scope {
                params["scope"] = json!(scope);
            }
            // 路由有效期限與鄰居狀態可在兩次查詢間改變，比對第一筆的目的地或規則優先序。
            discover(
                query,
                name,
                params,
                result.split_whitespace().next().unwrap_or(""),
            )?;
        }
    }
    Ok(())
}

#[test]
fn discover_system_configuration() -> Result<()> {
    let value = std::process::Command::new("getconf")
        .arg("PAGESIZE")
        .output()?;
    let expected = String::from_utf8(value.stdout)?;
    ensure!(
        value.status.success() && expected.trim().parse::<usize>()? > 0,
        "無效的分頁大小"
    );
    discover(
        "記憶體分頁大小",
        "getconf",
        json!({"variable":"PAGESIZE"}),
        &expected,
    )
}

#[test]
#[ignore = "需要已安裝系統工具的 Linux"]
fn discover_host_processors_and_usb() -> Result<()> {
    for (query, tool) in [("可用處理器數", "nproc"), ("USB 周邊", "lsusb")] {
        let reference = std::process::Command::new(tool).output()?;
        ensure!(reference.status.success(), "命令執行失敗");
        discover(
            query,
            tool,
            json!({}),
            &String::from_utf8(reference.stdout)?,
        )?;
    }
    Ok(())
}

#[test]
#[ignore = "需要有 PCI 裝置並已安裝 pciutils 的 Linux"]
fn discover_pci_devices() -> Result<()> {
    discover("PCIe 裝置", "lspci", json!({}), "[")
}

#[test]
#[ignore = "需在已安裝系統工具的 AgenticOS Linux 上執行"]
fn installed_system_utilities() -> Result<()> {
    discover("處理器用量排行", "top_cpu_processes", json!({}), "CPU_%")?;
    discover("程序記憶體", "top_memory_processes", json!({}), "RSS_KiB")?;
    discover("電池電量", "power_status", json!({}), "CAPACITY")?;
    discover("剩餘磁碟空間", "filesystem_usage", json!({}), "Filesystem")?;
    discover("平均負載", "system_load", json!({}), "load average")?;
    discover("虛擬記憶體", "vmstat", json!({}), "swpd")?;
    discover("磁碟吞吐量", "iostat", json!({}), "Device")?;
    discover("每核使用率", "mpstat", json!({}), "CPU")?;
    discover("掛載點", "findmnt", json!({}), "TARGET")?;
    discover("lscpu", "lscpu", json!({}), "Architecture")?;
    discover("區塊裝置", "list_block_devices", json!({}), "MOUNTPOINT")?;
    discover("json 格式化", "jq", json!({"text":"{\"a\":1}"}), "\"a\": 1")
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
