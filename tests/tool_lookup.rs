use agenticos::{
    agent::Agent,
    models::auth::Api,
    models::responses::{Model, Round},
    session::Session,
    store::Store,
    device::voice::Microphone,
    wire::{Wire, read_frame, write_frame},
};
use anyhow::{Result, ensure};
use serde_json::{Value, json};
use std::{net::Shutdown, os::unix::net::UnixStream, thread, time::Duration};

#[test]
fn tool_log_watch_reports_checkpoints_and_merges_with_stable_references() -> Result<()> {
    use std::{fs, io::{BufRead, BufReader}, process::{Child, Command, Stdio}, sync::mpsc};

    struct Watcher(Child);
    impl Drop for Watcher {
        fn drop(&mut self) {
            let _ = self.0.kill();
            let _ = self.0.wait();
        }
    }

    let directory = tempfile::tempdir()?;
    let mut store = Store::open(directory.path())?;
    let thread_id = store.desktop.current.clone();
    let record = |thread: &str, run: &str, call: &str, name: &str, text: &str| {
        json!({"Thread": thread, "Run": run, "Call": call, "Name": name,
            "Arguments": "cli {\"token\":\"argument fixture\"}", "Result": text})
    };
    let other = store.update(|desktop| {
        desktop.observations.push(serde_json::from_value(record(
            &thread_id, "past", "first", "disk_latency", "old result fixture",
        ))?);
        desktop.observations.push(serde_json::from_value(record(
            &thread_id, "past", "second", "network_status", "initial result fixture",
        ))?);
        desktop.new_thread();
        let other = desktop.current.clone();
        desktop.current.clone_from(&thread_id);
        Ok(other)
    })?;
    let mut child = Watcher(Command::new(env!("CARGO_BIN_EXE_agenticos"))
        .args(["--tool-log", "--watch", "--json", "--limit", "1", "--data-dir"])
        .arg(directory.path())
        .stdout(Stdio::piped())
        .spawn()?);
    let stdout = child.0.stdout.take().unwrap();
    let (send, receive) = mpsc::channel();
    let reader = thread::spawn(move || {
        for line in BufReader::new(stdout).lines() {
            if send.send(line).is_err() {
                break;
            }
        }
    });
    let next = || -> Result<Value> {
        let line = receive.recv_timeout(Duration::from_secs(15))??;
        assert!(!line.contains("argument fixture") && !line.contains("result fixture"));
        Ok(serde_json::from_str(&line)?)
    };
    let publish = |path: &str, value: &Value| -> Result<()> {
        let mut staged = tempfile::NamedTempFile::new_in(directory.path())?;
        serde_json::to_writer(&mut staged, value)?;
        staged.persist(directory.path().join(path))?;
        Ok(())
    };
    let initial = next()?;
    assert_eq!(initial["event"], "existing");
    assert_eq!(initial["name"], "network_status");
    let checkpoint = record(&thread_id, "live", "read", "cpu_activity", "read result fixture");
    let private = record(&thread_id, "live", "private", "vault_check", "private result fixture");
    publish("pending-reply.json", &json!({"thread":thread_id,"run":"live"}))?;
    publish("pending-reply-tools.json", &json!([checkpoint, private,
        record(&other, "live", "other", "outside", "outside result fixture")]))?;
    let reading = next()?;
    assert_eq!(reading["event"], "recorded");
    assert_eq!(reading["name"], "cpu_activity");
    assert_eq!(reading["checkpoint"], true);
    let vault = next()?;
    assert_eq!(vault["name"], "vault_check");
    assert_eq!(vault["result_available"], false);
    store.update(|desktop| {
        desktop.observations.push(serde_json::from_value(checkpoint)?);
        desktop.observations.push(serde_json::from_value(private)?);
        Ok(())
    })?;
    let committed = next()?;
    assert_eq!(committed["event"], "updated");
    assert_eq!(committed["reference"], reading["reference"]);
    assert_eq!(committed["checkpoint"], false);
    assert_eq!(next()?["reference"], vault["reference"]);
    fs::remove_file(directory.path().join("pending-reply-tools.json"))?;
    fs::remove_file(directory.path().join("pending-reply.json"))?;
    store.update(|desktop| {
        desktop.current.clone_from(&other);
        desktop.observations.push(serde_json::from_value(record(
            &other, "other", "outside", "other_chat", "outside result fixture",
        ))?);
        desktop.observations.push(serde_json::from_value(record(
            &thread_id, "live", "last", "memory_status", "last result fixture",
        ))?);
        Ok(())
    })?;
    let final_event = next()?;
    assert_eq!(final_event["name"], "memory_status");
    assert_eq!(final_event["thread_id"], thread_id);
    let result = Command::new(env!("CARGO_BIN_EXE_agenticos"))
        .args(["--tool-log", "--thread", &thread_id, "--result", reading["reference"].as_str().unwrap(), "--data-dir"])
        .arg(directory.path())
        .output()?;
    assert!(result.status.success());
    assert!(String::from_utf8(result.stdout)?.contains("read result fixture"));
    drop(child);
    reader.join().unwrap();

    let mut filtered = Watcher(Command::new(env!("CARGO_BIN_EXE_agenticos"))
        .args(["--tool-log", "--watch", "--json", "--thread", &thread_id,
               "--contains", "read result fixture", "--data-dir"])
        .arg(directory.path())
        .stdout(Stdio::piped())
        .spawn()?);
    let reader = BufReader::new(filtered.0.stdout.take().unwrap());
    let (send, receive) = mpsc::channel();
    let worker = thread::spawn(move || {
        if let Some(line) = reader.lines().next() { let _ = send.send(line); }
    });
    let line = receive.recv_timeout(Duration::from_secs(15))??;
    let matching: Value = serde_json::from_str(&line)?;
    assert_eq!(matching["event"], "existing");
    assert_eq!(matching["name"], "cpu_activity");
    assert_eq!(matching["match_offset"], 0);
    assert!(!line.contains("read result fixture"));
    drop(filtered);
    worker.join().unwrap();
    Ok(())
}

struct Discovery<'a> {
    round: u8,
    namespace: &'a str,
    query: &'a str,
    name: &'a str,
    args: Value,
    expected: &'a str,
    result: Value,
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
                assert!(
                    has(self.namespace, self.name),
                    "查詢 `{}` 未提供 {}.{}：{}",
                    self.query, self.namespace, self.name, h.last().unwrap()["output"]
                );
                let output: Value =
                    serde_json::from_str(h.last().unwrap()["output"].as_str().unwrap())?;
                let matches = output["matches"].as_array().unwrap();
                if self.namespace == "cli" {
                    assert_eq!(matches[0]["tool"]["name"], self.name, "{}", self.query);
                }
                assert!(matches.iter().any(|m| m["namespace"] == self.namespace && m["tool"]["name"] == self.name));
                (self.namespace, self.name, self.args.clone())
            }
            _ => {
                let output: Value =
                    serde_json::from_str(h.last().unwrap()["output"].as_str().unwrap())?;
                let stdout = output["stdout"].as_str().map_or_else(|| output.to_string(), str::to_owned);
                if self.expected.is_empty() {
                    assert!(stdout.is_empty());
                } else {
                    assert!(stdout.contains(self.expected), "工具 {} 的回傳不含 {:?}：{output}", self.name, self.expected);
                }
                self.result = output;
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

#[cfg(any(target_os = "macos", target_os = "linux"))]
#[test]
fn terminal_tool_lookup_exposes_the_registered_schema_without_opening_a_store() -> Result<()> {
    let home = tempfile::tempdir()?;
    let lookup = |query: &str, limit: &str| -> Result<Value> {
        let output = std::process::Command::new(env!("CARGO_BIN_EXE_agenticos"))
            .env("HOME", home.path())
            .args(["--find-tools", query, "--limit", limit, "--json"])
            .output()?;
        ensure!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
        Ok(serde_json::from_slice(&output.stdout)?)
    };
    let by_alias = lookup("cli:執行身分", "1")?;
    let exact = lookup("cli__current_identity", "1")?;
    assert_eq!(by_alias["matches"], exact["matches"]);
    assert_eq!(exact["matches"][0]["tool"]["name"], "current_identity");
    assert!(exact["system_catalog_available"].is_null());
    let browse = lookup("desktop:", "1")?;
    assert_eq!(browse["matches"].as_array().map(Vec::len), Some(1));
    assert_eq!(browse["more"], true);
    let language = lookup("desktop.set_language", "1")?;
    assert_eq!(language["matches"][0]["tool"]["parameters"]["properties"]["language"]["enum"],
               json!(["en", "zh-TW", "ja", "ko"]));
    assert_eq!(lookup("cli.no_such_tool", "1")?["matches"], json!([]));
    #[cfg(target_os = "linux")]
    for query in [
        "查詢副檔名的預設開啟程式",
        "compatible apps for file extension",
        "default app for file extension",
        "拡張子の既定のアプリ",
        "확장자 기본 앱",
    ] {
        let tool = &lookup(query, "1")?["matches"][0]["tool"];
        assert_eq!(tool["name"], "host_default_app");
        assert_eq!(tool["parameters"]["required"], json!(["extension"]));
    }
    #[cfg(target_os = "linux")]
    for (query, name, params) in [
        ("這個檔案可以用什麼開啟", "host_file_open_info", json!(["path"])),
        ("在檔案管理員選取這個檔案", "host_file_present", json!(["action", "path"])),
        ("顯示檔案延伸屬性", "host_file_xattrs", json!(["path", "start"])),
        ("檔案大小合計", "host_file_selection_info", json!(["paths_json"])),
        ("combined size of these files", "host_file_selection_info", json!(["paths_json"])),
        ("選択ファイルの合計サイズ", "host_file_selection_info", json!(["paths_json"])),
        ("선택한 파일 크기 합계", "host_file_selection_info", json!(["paths_json"])),
    ] {
        let result = lookup(query, "1")?;
        let tool = &result["matches"][0]["tool"];
        assert_eq!(tool["name"], name);
        assert_eq!(tool["parameters"]["required"], params);
        if name == "host_file_present" {
            let actions = tool["parameters"]["properties"]["action"]["enum"].as_array().unwrap();
            for handler in agenticos::files::file_handler::FileHandler::ALL {
                assert!(actions.contains(&json!(handler.name())));
            }
        }
    }
    assert!(!home.path().join(".local/share/agenticos").exists());
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn file_xattrs_lists_sizes_and_pages_without_values() -> Result<()> {
    use rustix::fs::{XattrFlags, setxattr};
    use std::{ffi::OsStr, os::unix::ffi::OsStrExt, process::Command};
    let dir = tempfile::tempdir()?;
    let file = dir.path().join("資料.txt");
    std::fs::write(&file, b"file data")?;
    for i in 0..35 {
        let name = format!("user.test-{i:02}");
        setxattr(&file, name.as_str(), b"private value", XattrFlags::empty())?;
    }
    let raw = OsStr::from_bytes(b"user.z-\xff\t");
    setxattr(&file, raw, b"", XattrFlags::empty())?;
    let run = |path: &std::path::Path, start: &str| {
        Command::new(env!("CARGO_BIN_EXE_agenticos"))
            .args(["--files", "xattrs-json"])
            .arg(path)
            .arg(start)
            .output()
    };
    let page = |start| -> Result<Value> {
        let out = run(&file, start)?;
        ensure!(out.status.success(), "{}", String::from_utf8_lossy(&out.stderr));
        ensure!(!String::from_utf8_lossy(&out.stdout).contains("private value"));
        Ok(serde_json::from_slice(&out.stdout)?)
    };
    let first = page("0")?;
    assert_eq!(first["total"], 36);
    assert_eq!(first["next_start"], 32);
    assert_eq!(first["attributes"].as_array().unwrap().len(), 32);
    assert_eq!(first["attributes"][0], json!({"name":"user.test-00","bytes":13}));
    let second = page("32")?;
    assert!(second["next_start"].is_null());
    assert_eq!(second["attributes"][3], json!({"name":"user.z-��","name_hex":"757365722e7a2dff09","bytes":0}));
    assert!(!run(&file, "37")?.status.success());
    let link = dir.path().join("連結");
    std::os::unix::fs::symlink(&file, &link)?;
    assert!(!run(&link, "0")?.status.success());
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn local_open_handlers_share_desktop_compatibility_and_preferences() -> Result<()> {
    use std::{ffi::OsStr, fs, os::unix::ffi::OsStrExt, process::Command};
    let home = tempfile::tempdir()?;
    let note = home.path().join("記事.MD");
    let opaque = home.path().join("binary.MD");
    fs::write(&note, "# Hello\n")?;
    fs::write(&opaque, b"\0\xff\x02")?;
    let files = |args: &[&OsStr]| -> Result<Vec<u8>> {
        let output = Command::new(env!("CARGO_BIN_EXE_agenticos"))
            .env("HOME", home.path())
            .arg("--files")
            .args(args)
            .output()?;
        ensure!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
        Ok(output.stdout)
    };
    let choices = |path: &std::path::Path| -> Result<Value> {
        Ok(serde_json::from_slice(&files(&["open-handlers".as_ref(), path.as_os_str()])?)?)
    };
    for ext in ["CSV", "tsv", "json"] {
        let path = home.path().join(format!("報表.{ext}"));
        fs::write(&path, "[[\"001\"]]")?;
        let info = choices(&path)?;
        assert_eq!(info["compatible_apps"], json!(["preview","text-editor","document-editor","table"]));
        assert_ne!(info["default_dispatch"], "table");
        files(&["default-app".as_ref(), path.as_os_str(), "table".as_ref()])?;
        assert_eq!(choices(&path)?["default_dispatch"], "table");
        fs::write(&path, vec![b'x'; 256*1024+1])?;
        assert_ne!(choices(&path)?["default_dispatch"], "table");
        fs::write(&path, b"\0bad")?;
        assert_eq!(choices(&path)?["compatible_apps"], json!([]));
    }
    let csv = home.path().join("測試.csv");
    let body = b"col,y\r\n\"a\r\nb\",1";
    fs::write(&csv, body)?;
    let raw = files(&["--ui".as_ref(), "table-read".as_ref(), csv.as_os_str()])?;
    assert_eq!(raw.splitn(4, |b| *b == b'\n').nth(3), Some(body.as_slice()));
    let target = home.path().join("匯出.CSV");
    let export = |ext: &str, content: &[u8]| -> Result<Vec<u8>> {
        use std::{io::Write, process::Stdio};
        let mut child = Command::new(env!("CARGO_BIN_EXE_agenticos"))
            .env("HOME", home.path())
            .args(["--files", "--ui", "table-copy"])
            .arg(&target).arg(ext).arg(content.len().to_string())
            .stdin(Stdio::piped()).stdout(Stdio::piped()).spawn()?;
        child.stdin.take().unwrap().write_all(content)?;
        Ok(child.wait_with_output()?.stdout)
    };
    assert!(export("json", body)?.starts_with(b"E\t"));
    assert!(!target.exists());
    assert!(export("csv", body)?.starts_with(b"S\t"));
    assert!(export("csv", b"replace")?.starts_with(b"E\t"));
    assert_eq!(fs::read(target)?, body);
    let initial = choices(&note)?;
    assert_eq!(initial["compatible_apps"], json!(["preview", "text-editor", "document-editor"]));
    assert_eq!(initial["default_dispatch"], "document-editor");
    assert_eq!(initial["configured_app"], Value::Null);
    let path_hex: String = note.as_os_str().as_bytes().iter().map(|byte| format!("{byte:02x}")).collect();
    assert_eq!(initial["path_hex"], path_hex);
    let ui = files(&["--ui".as_ref(), "open-handlers".as_ref(), note.as_os_str()])?;
    assert_eq!(String::from_utf8(ui)?, format!("O\tptd\t{}\n", initial["path_hex"].as_str().unwrap()));
    files(&["default-app".as_ref(), note.as_os_str(), "text-editor".as_ref()])?;
    assert_eq!(choices(&note)?["default_dispatch"], "text-editor");
    let unexpected_content = choices(&opaque)?;
    assert_eq!(unexpected_content["compatible_apps"], json!([]));
    assert_eq!(unexpected_content["configured_app"], "text-editor");
    assert_eq!(unexpected_content["default_dispatch"], "document-editor");
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "須由沒有開啟圖形桌面的非 root Linux 測試帳號執行"]
fn local_file_requests_report_acknowledgement_rejection_and_missing_reply() -> Result<()> {
    use std::{
        fs, io::{self, Read, Write},
        os::{linux::net::SocketAddrExt, unix::{ffi::OsStrExt, fs::symlink, net::{SocketAddr, UnixListener}}},
        path::Path, process::Command, time::Instant,
    };
    let uid = unsafe { libc::geteuid() };
    ensure!(uid != 0, "請由測試桌面帳號執行");
    let home = tempfile::tempdir()?;
    let note = home.path().join("example.MD");
    let link = home.path().join("broken-link");
    fs::write(&note, "# Test\n")?;
    symlink(home.path().join("missing"), &link)?;
    let command = || {
        let mut cmd = Command::new(env!("CARGO_BIN_EXE_agenticos"));
        cmd.env("HOME", home.path());
        cmd
    };
    let result = |action: &str, path: &Path| -> Result<Value> {
        let output = command().args(["--open-result", action]).arg(path).output()?;
        ensure!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
        Ok(serde_json::from_slice(&output.stdout)?)
    };
    assert_eq!(result("open", &note)?["execution_state"], "not_dispatched");
    let configured = command().args(["--files", "default-app"]).arg(&note).arg("text-editor").output()?;
    assert!(configured.status.success());
    let name = format!("agenticos-open-v1-{uid}");
    let listener = UnixListener::bind_addr(&SocketAddr::from_abstract_name(name.as_bytes())?)?;
    listener.set_nonblocking(true)?;
    let note_real = note.canonicalize()?;
    let link_real = link.parent().unwrap().canonicalize()?.join("broken-link");
    let expected = [
        (b't', note_real.clone(), Some(0)),
        (b'v', link_real.clone(), Some(4)),
        (b'p', note_real.clone(), None),
        (b't', note_real.clone(), Some(0)),
        (b'v', link_real, Some(0)),
        (b'p', note_real, Some(0)),
    ];
    let desktop = thread::spawn(move || -> Result<()> {
        for (action, path, reply) in expected {
            let until = Instant::now() + Duration::from_secs(5);
            let mut stream = loop {
                match listener.accept() {
                    Ok((stream, _)) => break stream,
                    Err(error) if error.kind() == io::ErrorKind::WouldBlock && Instant::now() < until => {
                        thread::sleep(Duration::from_millis(10));
                    }
                    Err(error) => return Err(error.into()),
                }
            };
            stream.set_read_timeout(Some(Duration::from_secs(3)))?;
            let mut bytes = Vec::new();
            stream.read_to_end(&mut bytes)?;
            assert_eq!(bytes.first(), Some(&action));
            assert_eq!(&bytes[1..], path.as_os_str().as_bytes());
            if let Some(reply) = reply { stream.write_all(&[reply])?; }
        }
        Ok(())
    });
    assert_eq!(result("paint", &note)?["execution_state"], "not_dispatched");
    assert_eq!(result("open", &note)?["desktop_acknowledged"], true);
    assert_eq!(result("reveal", &link)?["error"], "desktop_file_request_rejected");
    assert_eq!(result("preview", &note)?["execution_state"], "outcome_unknown");
    assert!(command().arg("--open").arg(&note).status()?.success());
    assert!(command().arg("--reveal").arg(&link).status()?.success());
    assert!(command().args(["--open-with", "preview"]).arg(&note).status()?.success());
    desktop.join().unwrap()?;
    Ok(())
}

#[test]
fn searches_the_same_saved_tool_result_from_cli_and_agent() -> Result<()> {
    use std::process::Command;

    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let thread = store.desktop.current.clone();
    let query = "測試標記🌊";
    let text = json!({"stdout": format!("{}{}", "早期資料".repeat(4000),
        (1..=6).map(|i| format!("第{i}筆{query}\n")).collect::<String>())}).to_string();
    store.update(|desktop| {
        let record = |thread: &str, call: &str, name: &str| {
            serde_json::from_value(json!({"Thread": thread, "Run": "past", "Call": call,
                "Name": name, "Arguments": "desktop {}", "Result": text}))
        };
        desktop.observations.push(record(&thread, "large", "system_info")?);
        desktop.observations.push(record(&thread, "private", "vault_check")?);
        desktop.new_thread();
        desktop.observations.push(record(&desktop.current, "other", "system_info")?);
        desktop.current.clone_from(&thread);
        Ok(())
    })?;
    drop(store);

    let run = |args: &[&str]| {
        Command::new(env!("CARGO_BIN_EXE_agenticos"))
            .args(["--tool-log", "--json", "--data-dir"])
            .arg(dir.path())
            .args(args)
            .output()
    };
    let parse = |args: &[&str]| -> Result<Value> {
        let output = run(args)?;
        ensure!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
        Ok(serde_json::from_slice(&output.stdout)?)
    };
    let list = parse(&["--name", "system_info"])?;
    let reference = list["entries"][0]["reference"].as_str().unwrap();
    let output_list = parse(&["--contains", query])?;
    let output_rows = output_list["entries"].as_array().unwrap();
    assert_eq!(output_rows.len(), 1);
    assert_eq!(output_rows[0]["reference"], reference);
    assert_eq!(output_rows[0]["match_offset"], json!(text.find(query)));
    assert_eq!(parse(&["--contains", query, "--offset", "1"])?["entries"], json!([]));
    assert_eq!(parse(&["--contains", query, "--state", "failed"])?["total"], 0);
    let first = parse(&["--result", reference, "--contains", query])?;
    let next = first["next_offset"].as_str().unwrap();
    let last = parse(&["--result", "history:past:large", "--contains", query, "--offset", next])?;
    assert_eq!(first["matches"].as_array().unwrap().len(), 4);
    assert_eq!(last["matches"].as_array().unwrap().len(), 2);
    assert!(last["next_offset"].is_null());
    let offsets: Vec<_> = first["matches"].as_array().unwrap().iter()
        .chain(last["matches"].as_array().unwrap()).map(|hit| hit["offset"].as_u64().unwrap() as usize).collect();
    assert_eq!(offsets, text.match_indices(query).map(|(i, _)| i).collect::<Vec<_>>());
    let tail = parse(&["--result", reference, "--contains", query, "--offset", "end"])?;
    let previous = tail["next_offset"].as_str().unwrap();
    assert!(previous.starts_with("before:"));
    let head = parse(&["--offset", previous, "--result", reference, "--contains", query])?;
    assert!(head["next_offset"].is_null());
    let reversed = tail["matches"].as_array().unwrap().iter()
        .chain(head["matches"].as_array().unwrap()).map(|hit| hit["offset"].as_u64().unwrap() as usize);
    assert!(reversed.eq(offsets.iter().copied().rev()));
    assert_eq!(parse(&["--result", reference, "--contains", "沒有這個字串"])?["matches"], json!([]));
    assert!(parse(&["--result", reference, "--page", "1"])?["output"].as_str().unwrap().contains("早期資料"));
    let invalid_offset = (text.find('早').unwrap() + 1).to_string();
    for args in [
        vec!["--result", "history:past:private", "--contains", query, "--offset", "end"],
        vec!["--result", "history:past:other", "--contains", query, "--offset", previous],
        vec!["--contains", query, "--offset", "end"],
        vec!["--result", reference, "--offset", "end"],
        vec!["--result", reference, "--contains", query, "--offset", "before:-1"],
        vec!["--result", reference, "--contains", query, "--offset", "end", "--offset", "0"],
        vec!["--result", "history:past:private", "--contains", query],
        vec!["--result", "history:past:other", "--contains", query],
        vec!["--result", reference, "--contains", ""],
        vec!["--result", reference, "--contains", query, "--offset", invalid_offset.as_str()],
        vec!["--result", reference, "--contains", query, "--page", "1"],
    ] {
        let rejected = run(&args)?;
        assert!(!rejected.status.success() && rejected.stdout.is_empty());
    }

    let (socket, _peer) = UnixStream::pair()?;
    let mut wire = Wire::new(socket)?;
    let mut store = Store::open(dir.path())?;
    let mut agent = Agent::new(&mut store, &mut wire, &Value::Null, &[]);
    let mut model = Discovery {
        round: 0,
        namespace: "desktop",
        query: "搜尋工具結果",
        name: "search_tool_result",
        args: json!({"call_id":"history:past:large","query":query,"offset":next}),
        expected: "第5筆",
        result: Value::Null,
    };
    assert_eq!(agent.answer(&mut model, vec![])?, "完成");
    assert_eq!(model.result["matches"], last["matches"]);
    assert!(model.result["next_offset"].is_null());
    drop(agent);
    let mut agent = Agent::new(&mut store, &mut wire, &Value::Null, &[]);
    let mut backward = Discovery {
        round: 0, namespace: "desktop", query: "從尾端搜尋工具結果", name: "search_tool_result",
        args: json!({"call_id":"history:past:large","query":query,"offset":"end"}),
        expected: "第6筆", result: Value::Null,
    };
    assert_eq!(agent.answer(&mut backward, vec![])?, "完成");
    assert_eq!(backward.result["matches"], tail["matches"]);
    assert_eq!(backward.result["next_offset"], previous);
    drop(agent);
    let mut agent = Agent::new(&mut store, &mut wire, &Value::Null, &[]);
    let mut across = Discovery {
        round: 0, namespace: "desktop", query: "search across tool outputs", name: "find_tool_results",
        args: json!({"tool":"", "query":query, "cursor":"0"}), expected: "第1筆", result: Value::Null,
    };
    assert_eq!(agent.answer(&mut across, vec![])?, "完成");
    assert_eq!(across.result["entries"].as_array().unwrap().len(), 1);
    let hit = &across.result["entries"][0];
    assert_eq!(hit["result_ref"], "history:past:large");
    assert_eq!(hit["output_match"]["offset"], output_rows[0]["match_offset"]);
    drop(agent);
    drop(store);
    let store = Store::open(dir.path())?;
    assert!(store.desktop.observations.iter().all(|record| !matches!(record.name.as_str(), "search_tool_result" | "find_tool_results")));
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn filtered_file_search_is_discoverable_and_uses_the_files_cli() -> Result<()> {
    let program = env!("CARGO_BIN_EXE_agenticos");
    let folder = tempfile::Builder::new().prefix("aos-file-criteria-").tempdir()?;
    let pdf = folder.path().join("Monthly report.PDF");
    std::fs::write(&pdf, "")?;
    std::fs::write(folder.path().join("Monthly report.txt"), "")?;
    let nested = folder.path().join("nested");
    std::fs::create_dir(&nested)?;
    std::fs::write(nested.join("Monthly report.pdf"), "")?;
    for query in ["依副檔名找檔案", "只在同一掛載搜尋", "limit file search depth"] {
        let output = std::process::Command::new(program)
            .args(["--find-tools", query, "--limit", "1", "--json"]).output()?;
        ensure!(output.status.success(), "工具搜尋失敗");
        let catalog: Value = serde_json::from_slice(&output.stdout)?;
        assert_eq!(catalog["matches"][0]["tool"]["name"], "host_filtered_search", "{query}");
        assert_eq!(catalog["matches"][0]["tool"]["parameters"]["required"], json!(["path","query"]));
    }
    let output = std::process::Command::new(program)
        .args(["--files", "search-filtered-json"]).arg(folder.path())
        .arg("scope:volume depth:1 kind:file ext:pdf monthly report").output()?;
    ensure!(output.status.success(), "條件搜尋 CLI 失敗");
    let report: Value = serde_json::from_slice(&output.stdout)?;
    assert_eq!(report["matches"], json!([{"path":pdf,"kind":"file"}]));
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn default_app_extension_uses_existing_preferences() -> Result<()> {
    use std::process::Command;
    let home = tempfile::tempdir()?;
    let file = home.path().join("測試.MD");
    std::fs::write(&file, b"## fixture\n")?;
    let run = |args: &[&str]| -> Result<String> {
        let output = Command::new(env!("CARGO_BIN_EXE_agenticos"))
            .env("HOME", home.path())
            .arg("--files")
            .args(args)
            .output()?;
        ensure!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
        Ok(String::from_utf8(output.stdout)?.trim_end().to_owned())
    };
    run(&["default-app", file.to_str().unwrap(), "text-editor"])?;
    let result = run(&["default-app-extension", ".mD", "--json"])?;
    let result: Value = serde_json::from_str(&result)?;
    assert_eq!(result, json!({"app":"text-editor","extension":"md"}));
    // 保持原有設定格式，升級及回復版本都能讀取。
    let store = home.path().join(".config/agenticos/file-associations");
    let entry = std::fs::read_dir(store)?.next().unwrap()?.path();
    assert_eq!(std::fs::read(&entry)?, b"t\n");
    let choices = |extension: &str| -> Result<Value> {
        Ok(serde_json::from_str(&run(&["default-app-extension", extension, "--choices"])?)?)
    };
    assert_eq!(choices(".mD")?, json!({
        "extension":"md","app":"text-editor","choices":["preview","text-editor","document-editor"],
    }));
    assert_eq!(choices(".MP4")?["choices"], json!(["media-player"]));
    assert_eq!(choices(".PDF")?["choices"], json!(["preview"]));
    assert_eq!(choices("jpg")?["choices"], json!(["preview","paint"]));
    assert_eq!(choices("unknown-extension")?["choices"], json!([]));
    assert!(run(&["default-app-extension", "../md"]).is_err());
    assert!(run(&["default-app-extension", "md", "media-player"]).is_err());
    assert!(run(&["default-app-extension", "unknown-extension", "preview"]).is_err());
    assert_eq!(std::fs::read(&entry)?, b"t\n");
    assert_eq!(run(&["default-app-extension", "mD", "preview"])?, "preview");
    assert_eq!(run(&["default-app", file.to_str().unwrap()])?, "preview");
    assert_eq!(std::fs::read(&entry)?, b"p\n");
    run(&["default-app-extension", ".MD", "system"])?;
    assert_eq!(run(&["default-app", file.to_str().unwrap()])?, "system");
    assert!(!entry.exists());
    Ok(())
}

#[cfg(any(target_os = "macos", target_os = "linux"))]
#[test]
fn discover_current_identity() -> Result<()> {
    let result = std::process::Command::new("id")
        .env("LC_ALL", "C")
        .output()?;
    ensure!(result.status.success());
    let current = std::str::from_utf8(&result.stdout)?.trim_end();
    assert!(current.starts_with(&format!("uid={}", unsafe { libc::getuid() })));
    assert!(current.contains(&format!(" gid={}", unsafe { libc::getgid() })));
    for query in [
        "Agent 工具目前的執行身分與所屬群組是什麼",
        "which user and groups do Agent tools run as",
        "show this process UID and GID",
        "whoami",
        "id",
        "cli.current_identity",
        "cli__current_identity",
        "cli:id",
    ] {
        discover(query, "current_identity", json!({}), current)?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn discovers_and_reads_the_print_queue() -> Result<()> {
    let report = discover_result("查列印佇列", "print_queue", json!({}), "\"state\"")?;
    assert!(matches!(report["state"].as_str(), Some("ready" | "client_missing" | "unavailable")));
    assert!(report["printers"].is_array() && report["jobs"].is_array());
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn discovers_print_history_and_keeps_other_accounts_private() -> Result<()> {
    let filtered=discover_result("查列印失敗", "print_history_filter", json!({"filter":"attention"}), "\"counts\"")?;
    let matches=filtered["jobs"].as_array().unwrap();
    assert_eq!(filtered["filter"],"attention");
    assert_eq!(filtered["counts"]["attention"],matches.len());
    assert!(matches.iter().all(|j|matches!(j["outcome"].as_str(),Some("errors"|"warnings"|"aborted"))));
    if let Ok(id)=std::env::var("AGENTICOS_TEST_OTHER_PRINT_JOB") {
        assert!(matches.iter().all(|job|job["id"]!=id));
    }
    for query in ["查列印紀錄", "show print history"] {
        let report = discover_result(query, "print_history", json!({}), "\"state\"")?;
        assert!(matches!(report["state"].as_str(), Some("ready" | "client_missing" | "unavailable")));
        let jobs = report["jobs"].as_array().expect("列印紀錄應回傳工作清單");
        if let Ok(id) = std::env::var("AGENTICOS_TEST_PRINT_JOB") {
            let job = jobs.iter().find(|job| job["id"] == id).expect("找不到測試列印工作");
            assert_eq!(job["outcome"], "cancelled");
            assert!(job["completed_at"].as_str().is_some_and(|value| value.len() == 19));
            assert!(job["bytes"].is_u64());
            assert_eq!(job.as_object().map(|fields| fields.len()), Some(4));
        }
        if let Ok(id) = std::env::var("AGENTICOS_TEST_OTHER_PRINT_JOB") {
            assert!(jobs.iter().all(|job| job["id"] != id));
        }
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Git 與非特權桌面帳號"]
fn discover_git_worktree_status() -> Result<()> {
    let repo = tempfile::tempdir()?;
    let git = |args: &[&str]| -> Result<()> {
        ensure!(std::process::Command::new("git").current_dir(repo.path()).args(args).status()?.success());
        Ok(())
    };
    git(&["init", "-q", "-b", "main"])?;
    std::fs::write(repo.path().join("已暫存.txt"), b"a")?;
    git(&["add", "--", "已暫存.txt"])?;
    std::fs::write(repo.path().join("未追蹤.txt"), b"b")?;
    let index = repo.path().join(".git/index");
    let before = std::fs::read(&index)?;
    discover(
        "查 Git 工作樹有沒有未暫存或未追蹤的檔案",
        "host_git_status",
        json!({"path":repo.path()}),
        r#""untracked_paths":1"#,
    )?;
    for n in 0..25 {
        std::fs::write(repo.path().join(format!("file-{n:02}")), b"fixture")?;
    }
    let status = |args: &[&str]| std::process::Command::new(env!("CARGO_BIN_EXE_agenticos"))
        .arg("--git-status").arg(repo.path()).args(args).output();
    let first: Value = serde_json::from_slice(&status(&[])?.stdout)?;
    assert_eq!(first["next_start"], 24);
    assert_eq!(first["omitted"], 3);
    let anchor = first["anchor"].as_str().unwrap();
    let tail: Value = serde_json::from_slice(&status(&["24", anchor])?.stdout)?;
    assert_eq!(tail["counts"], first["counts"]);
    assert_eq!(tail["start"], 24);
    assert_eq!(tail["next_start"], Value::Null);
    assert_eq!(tail["omitted"], 0);
    assert_eq!(tail["changes"].as_array().unwrap().len(), 3);
    let agent = discover_result(
        "續讀 Git 工作樹變更", "host_git_status_page",
        json!({"path":repo.path(), "start":"24", "anchor":anchor}), "file-24",
    )?;
    assert_eq!(agent, tail);
    for args in [&["24"][..], &["27", anchor], &["24", "bad"]] {
        let result = status(args)?;
        assert!(!result.status.success() && result.stdout.is_empty());
    }
    let filtered: Value = serde_json::from_slice(&status(&["--filter", "untracked"])?.stdout)?;
    assert_eq!(filtered["counts"], first["counts"]);
    assert_eq!(filtered["filter"], "untracked");
    assert_eq!(filtered["matched_paths"], 26);
    assert_eq!(filtered["next_start"], 24);
    assert_eq!(filtered["omitted"], 2);
    let token = filtered["anchor"].as_str().unwrap();
    assert_ne!(anchor, token);
    let rest: Value = serde_json::from_slice(&status(&["--filter","untracked","24",token])?.stdout)?;
    assert_eq!(rest["changes"].as_array().unwrap().len(), 2);
    assert_eq!(rest["next_start"], Value::Null);
    let request = json!({"filter":"untracked","start":24,"anchor":token});
    let agent = discover_result(
        "篩選 Git 工作樹變更", "host_git_status_filter",
        json!({"path":repo.path(), "request":request.to_string()}), "file-24",
    )?;
    assert_eq!(agent, rest);
    for args in [&["--filter","bad"][..], &["--filter","untracked","24",anchor], &["24",token]] {
        let result = status(args)?;
        assert!(!result.status.success() && result.stdout.is_empty());
    }
    std::fs::write(repo.path().join("已暫存.txt"), b"changed")?;
    for filter in ["staged", "unstaged", "conflicts"] {
        let page: Value = serde_json::from_slice(&status(&["--filter", filter])?.stdout)?;
        assert_eq!(page["counts"]["changed_paths"], 27);
        if filter == "conflicts" {
            assert_eq!(page["changes"],json!([]));
        } else {
            assert_eq!(page["matched_paths"],1);
            assert_eq!(page["changes"][0]["path"],"已暫存.txt");
        }
    }
    std::fs::write(repo.path().join("已暫存.txt"), b"a")?;
    std::fs::rename(repo.path().join("file-00"),repo.path().join("file-99"))?;
    let stale = status(&["24", anchor])?;
    assert!(!stale.status.success() && stale.stdout.is_empty());
    assert!(String::from_utf8_lossy(&stale.stderr).contains("已變更"));
    assert_eq!(std::fs::read(index)?, before);
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Git 與非特權桌面帳號"]
fn discover_git_history_and_pin_continuations_to_the_original_head() -> Result<()> {
    use std::process::Command;
    let repo = tempfile::tempdir()?;
    let git = |args: &[&str]| -> Result<()> {
        let output = Command::new("git").current_dir(repo.path())
            .args(["-c", "user.email=fixture@example.test", "-c", "user.name=測試作者"])
            .args(args).output()?;
        ensure!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
        Ok(())
    };
    git(&["init", "-q"])?;
    for index in 0..34 {
        git(&["commit", "-q", "--allow-empty", "-m", &format!("測試提交 {index:02}")])?;
    }
    let read = |args: &[&str]| -> Result<Value> {
        let output = Command::new(env!("CARGO_BIN_EXE_agenticos"))
            .arg("--git-history").arg(repo.path()).args(args).output()?;
        ensure!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
        Ok(serde_json::from_slice(&output.stdout)?)
    };
    let first = read(&[])?;
    let commits = first["commits"].as_array().unwrap();
    assert_eq!(commits.len(), 32);
    assert_eq!(commits[0]["subject"], "測試提交 33");
    assert_eq!(commits[0]["author"], "測試作者");
    assert_eq!(first["next_start"], 32);
    assert_eq!(first["anchor"], commits[0]["id"]);
    let agent = discover_result("查 Git 提交紀錄", "host_git_history", json!({"path":repo.path()}), "測試提交 33")?;
    assert_eq!(agent["commits"], json!(commits[..16]));
    git(&["commit", "-q", "--allow-empty", "-m", "翻頁期間的提交"])?;
    let page = discover_result(
        "續讀 Git 提交紀錄", "host_git_history_page",
        json!({"path":repo.path(), "start":agent["next_start"].to_string(), "anchor":agent["anchor"]}),
        "測試提交 17",
    )?;
    assert_eq!(page["commits"], json!(commits[16..]));
    assert_eq!(page["anchor"], first["anchor"]);
    assert_eq!(page["next_start"], 32);
    let continued = read(&["32", first["anchor"].as_str().unwrap()])?;
    assert_eq!(continued["commits"][0]["subject"], "測試提交 01");
    assert_eq!(continued["commits"][1]["subject"], "測試提交 00");
    assert_eq!(continued["next_start"], Value::Null);
    assert_eq!(read(&[])?["commits"][0]["subject"], "翻頁期間的提交");
    let file = "報表[1].txt";
    std::fs::write(repo.path().join("old"), "固定內容")?;
    git(&["add", "old"])?;
    git(&["commit", "-qm", "原始內容"])?;
    git(&["mv", "old", file])?;
    git(&["commit", "-qm", "移動檔案"])?;
    std::fs::write(repo.path().join("報表1.txt"), "略過")?;
    git(&["add", "."])?;
    git(&["commit", "-qm", "無關變更"])?;
    let history = read(&["--file", file])?;
    assert_eq!(history["commits"].as_array().unwrap().len(), 2);
    assert_ne!(history["anchor"], history["commits"][0]["id"]);
    assert_eq!(history["commits"][1]["subject"], "原始內容");
    assert!(read(&["--file", "../old"]).is_err());
    let filtered = discover_result(
        "查 Git 檔案歷史", "host_git_file_history",
        json!({"path":repo.path(), "request":json!({"file":file}).to_string()}), "原始內容",
    )?;
    assert_eq!(filtered, history);
    let origins = discover_result(
        "查 Git 行號作者", "host_git_blame",
        json!({"path":repo.path(), "request":json!({"file":file,"first":1,"count":8}).to_string()}), "原始內容",
    )?;
    assert_eq!(origins["anchor"],history["anchor"]);
    assert_eq!(origins["ranges"][0]["id"],history["commits"][1]["id"]);
    assert_eq!(origins["ranges"][0]["original_file"]["path"],"old");
    assert_eq!(origins["ranges"][0]["count"],1);
    let mut request = json!({"scope":"commit","file":"old","commit":origins["ranges"][0]["id"]});
    let diff = discover_result(
        "查看 Git 檔案差異", "host_git_diff",
        json!({"path":repo.path(), "request":request.to_string()}), "addition",
    )?;
    let index = diff["lines"].as_array().unwrap().iter()
        .position(|row| row["kind"] == "addition").unwrap();
    request["start"] = diff["start"].clone();
    request["anchor"] = diff["anchor"].clone();
    request["origin"] = json!(index);
    let traced = discover_result(
        "查差異行來源", "host_git_diff",
        json!({"path":repo.path(), "request":request.to_string()}), "原始內容",
    )?;
    assert_eq!(traced["anchor"], diff["anchor"]);
    assert_eq!(traced["origin"], index);
    assert_eq!(traced["attribution"]["ranges"][0]["id"], origins["ranges"][0]["id"]);
    let older = read(&["--file",file,"1",history["anchor"].as_str().unwrap()])?;
    assert_eq!(older["commits"][0],history["commits"][1]);
    git(&["branch", "topic"])?;
    git(&["checkout", "-qb", "trunk"])?;
    git(&["commit", "-q", "--allow-empty", "-m", "主線工作"])?;
    git(&["checkout", "-q", "topic"])?;
    git(&["commit", "-q", "--allow-empty", "-m", "側線工作"])?;
    git(&["checkout", "-q", "trunk"])?;
    git(&["merge", "--no-ff", "-qm", "整合功能", "topic"])?;
    git(&["commit", "-q", "--allow-empty", "-m", "最新版本"])?;
    let merges = read(&["--filter","merges"])?;
    assert_ne!(merges["anchor"],merges["commits"][0]["id"]);
    assert_eq!(merges["commits"].as_array().unwrap().len(),1);
    let query = |request: Value| json!({"path":repo.path(),"request":request.to_string()});
    let found = discover_result("篩選 Git 合併提交", "host_git_history_filter", query(json!({"filter":"merges"})), "整合功能")?;
    assert_eq!(merges,found);
    let branches = read(&["--filter", "branches"])?;
    let listed = discover_result("列出 Git 本機分支", "host_git_history_filter",
        query(json!({"filter":"branches"})), "trunk")?;
    assert_eq!(listed, branches);
    let current = listed["commits"].as_array().unwrap().iter().find(|r| r["current"] == true).unwrap();
    assert_eq!(current["branch"], "trunk");
    assert_eq!(current["subject"], "最新版本");
    git(&["tag", "-a", "v1.0", "-m", "正式發布"])?;
    let tags = read(&["--filter", "tags"])?;
    let tagged = discover_result("列出 Git 版本標籤", "host_git_history_filter",
        query(json!({"filter":"tags"})), "正式發布")?;
    assert_eq!(tagged, tags);
    assert_eq!(tagged["commits"][0]["id"], current["id"]);
    assert_eq!(tagged["commits"][0]["tag"], "v1.0");
    let line = read(&["--filter","first-parent"])?;
    assert_eq!(line["commits"][2]["subject"],"主線工作");
    assert!(line["commits"].as_array().unwrap().iter().all(|c|c["subject"]!="側線工作"));
    assert!(read(&["--filter","--all"]).is_err());
    assert!(read(&["--filter","merges","--file",file]).is_err());
    git(&["commit", "-q", "--allow-empty", "-m", "更新主線"])?;
    let pinned=read(&["--filter","first-parent","16",line["anchor"].as_str().unwrap()])?;
    assert_eq!(pinned["commits"][0],line["commits"][16]);
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Git 與非特權桌面帳號"]
fn discover_git_commit_changes_with_root_merge_and_rename() -> Result<()> {
    use std::{fs, process::Command};
    let repo = tempfile::tempdir()?;
    let git = |args: &[&str]| -> Result<String> {
        let output = Command::new("git").current_dir(repo.path())
            .args(["-c", "user.email=fixture@example.test", "-c", "user.name=測試作者"])
            .args(args).output()?;
        ensure!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
        Ok(String::from_utf8(output.stdout)?.trim_end().to_owned())
    };
    let read = |id: &str, start: &str| -> Result<Value> {
        let output = Command::new(env!("CARGO_BIN_EXE_agenticos"))
            .arg("--git-commit").arg(repo.path()).args([id, start]).output()?;
        ensure!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
        Ok(serde_json::from_slice(&output.stdout)?)
    };
    git(&["init", "-q", "-b", "main"])?;
    fs::write(repo.path().join("原名.txt"), b"fixture")?;
    git(&["add", "--", "原名.txt"])?;
    git(&["commit", "-qm", "root"])?;
    let root = git(&["rev-parse", "HEAD"])?;
    let first = read(&root, "0")?;
    assert_eq!(first["first_parent"], Value::Null);
    assert_eq!(first["changes"], json!([{"path":"原名.txt","status":"A"}]));
    git(&["checkout", "-qb", "renamed"])?;
    git(&["mv", "--", "原名.txt", "新\t名.txt"])?;
    git(&["commit", "-qm", "rename"])?;
    git(&["checkout", "-q", "main"])?;
    git(&["commit", "-q", "--allow-empty", "-m", "empty main"])?;
    let first_parent = git(&["rev-parse", "HEAD"])?;
    assert_eq!(read(&first_parent, "0")?["total"], 0);
    git(&["merge", "-q", "--no-ff", "-m", "merge", "renamed"])?;
    let merge = git(&["rev-parse", "HEAD"])?;
    let report = read(&merge, "0")?;
    assert_eq!(report["first_parent"], first_parent);
    assert_eq!(report["changes"], json!([{"path":"新\t名.txt","original":{"path":"原名.txt"},"status":"R"}]));
    assert_eq!(read(&merge, "1")?["changes"], json!([]));
    let tool = discover_result(
        "這筆 Git 提交改了哪些檔案", "host_git_commit_changes",
        json!({"path":repo.path(),"commit":merge,"start":"0"}), "原名.txt",
    )?;
    assert_eq!(tool, report);
    for index in 0..33 {
        fs::write(repo.path().join(format!("page-{index:02}")), b"fixture")?;
    }
    git(&["add", "."])?;
    git(&["commit", "-qm", "pagination"])?;
    let id = git(&["rev-parse", "HEAD"])?;
    let page = read(&id, "0")?;
    assert_eq!(page["total"], 33);
    assert_eq!(page["next_start"], 32);
    assert_eq!(page["changes"].as_array().unwrap().len(), 32);
    let last = read(&id, "32")?;
    let agent = discover_result(
        "這筆 Git 提交改了哪些檔案", "host_git_commit_changes",
        json!({"path":repo.path(),"commit":id,"start":"32"}), "page-32",
    )?;
    assert_eq!(agent, last);
    let desktop = |start: &str| Command::new(env!("CARGO_BIN_EXE_agenticos"))
        .arg("--git-commit-ui").arg(repo.path()).args([&id, start]).output();
    let tail = desktop("32")?;
    assert!(tail.status.success());
    let wire = String::from_utf8(tail.stdout)?;
    assert!(wire.starts_with(&format!("d3\t{id}\t33\t32\n")));
    assert_eq!(wire.lines().count(), 2);
    assert!(wire.ends_with("\tpage-32\t\n"));
    for invalid in ["33", "-1", "18446744073709551615"] {
        let result = desktop(invalid)?;
        assert!(!result.status.success() && result.stdout.is_empty());
    }
    assert_eq!(last["changes"], json!([{"path":"page-32","status":"A"}]));
    assert_eq!(last["next_start"], Value::Null);
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn discover_process_socket_endpoints() -> Result<()> {
    let listener = std::net::TcpListener::bind((std::net::Ipv4Addr::LOCALHOST, 0))?;
    let endpoint = listener.local_addr()?.to_string();
    for question in [
        "列出這個 PID 的 TCP 通訊端與本機端點",
        "查這個 PID 目前連到哪裡",
        "show TCP and UDP socket endpoints for a specific PID",
    ] {
        discover(
            question,
            "process_sockets",
            json!({"pid": std::process::id().to_string(), "cursor": "0"}),
            &endpoint,
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn discover_network_connections_with_live_endpoints() -> Result<()> {
    use agenticos::monitor::connections::{self, Filter};
    use std::net::{Ipv4Addr, Ipv6Addr, TcpListener, TcpStream, UdpSocket};
    use std::process::Command;

    let listener = TcpListener::bind((Ipv4Addr::LOCALHOST, 0))?;
    let local = listener.local_addr()?;
    let client = TcpStream::connect(local)?;
    let (_accepted, peer) = listener.accept()?;
    let udp = UdpSocket::bind((Ipv4Addr::LOCALHOST, 0))?;
    let duplicate = udp.try_clone()?;
    let datagram = udp.local_addr()?;
    let page = connections::read(Filter::Listeners, "0", connections::GUI_SIZE, &|| Ok(()))?;
    assert!(page.network_namespace.is_some());
    let entry = page.entries.iter().find(|row| row.local == Some(datagram)).unwrap();
    assert_eq!(entry.state, "UNCONN");
    assert_eq!(entry.visible_owner_count, 1);
    assert_eq!(entry.owners[0].pid, std::process::id());
    assert_eq!(entry.remote, None);
    let next = connections::read(Filter::Tcp, "0", 1, &|| Ok(()))?;
    let cursor = next.next_cursor.as_deref().unwrap();
    assert!(connections::read(Filter::Udp, cursor, 1, &|| Ok(())).is_err());
    assert_eq!(connections::read(Filter::Tcp, cursor, 1, &|| Ok(()))?.entries.len(), 1);
    let tcp = connections::read(Filter::Tcp, "0", connections::GUI_SIZE, &|| Ok(()))?;
    assert!(tcp.entries.iter().any(|row| row.local == Some(local) &&
        row.remote == Some(peer) && row.state == "ESTABLISHED"));
    assert_eq!(client.peer_addr()?, local);
    assert_eq!(duplicate.local_addr()?, datagram);
    if let Ok(ipv6) = TcpListener::bind((Ipv6Addr::LOCALHOST, 0)) {
        let page = connections::read(Filter::Tcp, "0", connections::GUI_SIZE, &|| Ok(()))?;
        let address = ipv6.local_addr()?;
        assert!(page.entries.iter().any(|row| row.protocol == "tcp6" && row.local == Some(address)));
    }

    let output = Command::new(env!("CARGO_BIN_EXE_agenticos-monitor"))
        .args(["connections", "udp", "--json"])
        .output()?;
    ensure!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
    let result: Value = serde_json::from_slice(&output.stdout)?;
    assert!(result["entries"].as_array().unwrap().iter().any(|row| row["local"] == datagram.to_string()));

    for question in [
        "整台裝置的網路連線",
        "system-wide TCP UDP endpoints",
        "現在のネットワーク接続一覧",
        "현재 네트워크 연결 목록",
    ] {
        discover(
            question,
            "network_connections",
            json!({"filter":"tcp","cursor":"0"}),
            &local.to_string(),
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn discover_process_identity() -> Result<()> {
    let pid = std::process::id().to_string();
    for question in [
        "查這個 PID 的執行身分、NoNewPrivs 和 Seccomp 沙箱狀態",
        "Inspect PID seccomp mode, capabilities and effective UID",
    ] {
        discover(
            question,
            "process_identity",
            json!({"pid":pid}),
            &format!("\"effective\":{}", unsafe { libc::geteuid() }),
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn discover_system_file_handles() -> Result<()> {
    let maximum = std::fs::read_to_string("/proc/sys/fs/file-max")?
        .trim()
        .parse::<u64>()?;
    for query in [
        "查整台主機的核心檔案表與系統開檔上限",
        "how many system-wide file handles are allocated",
        "ENFILE file table exhaustion",
        "ENFILE",
        "fs.file-nr",
        "Please check fs.file-nr.",
        "/proc/sys/fs/file-max",
    ] {
        discover(
            query,
            "system_file_handles",
            json!({}),
            &format!("\"maximum\":{maximum}"),
        )?;
    }
    Ok(())
}

#[cfg(any(target_os = "macos", target_os = "linux"))]
#[test]
#[ignore = "需要系統解析器 getent 或 dscacheutil 及本機 localhost 紀錄"]
fn discover_host_resolution() -> Result<()> {
    let command = env!("CARGO_BIN_EXE_agenticos-monitor");
    let output = std::process::Command::new(command)
        .args(["resolve-host", "localhost", "--json"])
        .output()?;
    ensure!(output.status.success());
    let report: Value = serde_json::from_slice(&output.stdout)?;
    assert_eq!(report["hostname"], "localhost");
    let addresses = report["addresses"].as_array().unwrap();
    assert!(addresses.iter().any(|address| address == "127.0.0.1"));
    let expected = addresses.iter().map(|address| address.as_str().unwrap()).collect::<Vec<_>>().join("\n") + "\n";
    for query in [
        "查詢主機名稱解析",
        "resolve a hostname with the system DNS resolver",
    ] {
        discover(
            query,
            "resolve_host",
            json!({"hostname":"localhost"}),
            &expected,
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn discovers_tcp_endpoint_diagnostics() -> Result<()> {
    let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
    let endpoint = listener.local_addr()?.to_string();
    let checked = discover_result(
        "測試指定 TCP 連接埠是否可達",
        "network_tcp",
        json!({"endpoint":endpoint}),
        "\"connected\"",
    )?;
    assert_eq!(checked["connected"], true);
    assert_eq!(checked["attempts"][0]["address"], endpoint);
    assert_eq!(checked["attempts"][0]["state"], "connected");
    assert!(checked["attempts"][0]["source"].as_str().unwrap().starts_with("127.0.0.1:"));
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要由 AOS_TLS_TEST_PORT 指定已載入測試 CA 的 TLS 測試服務"]
fn discovers_tls_certificate_diagnostics() -> Result<()> {
    let port = std::env::var("AOS_TLS_TEST_PORT")?;
    let checked = discover_result(
        "查 HTTPS 憑證何時到期",
        "network_tls",
        json!({"endpoint":format!("tls.smoke:{port}")}),
        "\"trusted\"",
    )?;
    assert_eq!(checked["state"], "trusted");
    assert_eq!(checked["protocol"], "TLS 1.3");
    assert_eq!(checked["leaf_certificate"]["sha256"].as_str().unwrap().len(), 64);
    assert!(checked["leaf_certificate"]["not_after"].as_str().unwrap().ends_with('Z'));
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn discovers_the_same_dns_configuration_as_the_monitor_cli() -> Result<()> {
    let label = std::process::Command::new(env!("CARGO_BIN_EXE_agenticos-monitor"))
        .args(["dns-config", "--json"])
        .output()?;
    ensure!(label.status.success());
    let from_cli: Value = serde_json::from_slice(&label.stdout)?;
    let expected = serde_json::to_value(agenticos::monitor::dns::read()?)?;
    assert_eq!(from_cli, expected);
    for query in [
        "查系統 DNS 伺服器設定與搜尋網域",
        "show configured resolv.conf nameservers",
    ] {
        discover(query, "dns_config", json!({}), "\"nameservers\"")?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn discover_clock_synchronization() -> Result<()> {
    for query in [
        "查系統時鐘同步狀態和偏移",
        "系統時間不準，網路校時有生效嗎？",
        "check the kernel clock drift and NTP synchronization",
        "adjtimex STA_UNSYNC",
    ] {
        discover(query, "clock_status", json!({}), "\"utc_time\"")?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn discover_process_control_groups() -> Result<()> {
    let pid = std::process::id();
    if !std::path::Path::new("/proc/self/cgroup").is_file() {
        return Ok(());
    }
    for query in [
        "查詢程序所屬控制群組",
        "show process cgroup membership",
        "/proc/PID/cgroup",
    ] {
        discover(
            query,
            "process_cgroups",
            json!({"pid":pid.to_string()}),
            &format!("\"pid\":{pid}"),
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux 與已安裝的 agenticos-monitor"]
fn discover_process_control_group_limits() -> Result<()> {
    let fixture = std::env::var("AOS_TEST_CGROUP_PID").ok();
    let pid: u32 = if let Some(pid) = &fixture {
        pid.parse()?
    } else {
        std::process::id()
    };
    let direct = std::process::Command::new("agenticos-monitor")
        .args(["cgroups", &pid.to_string(), "--limits", "--json"])
        .output()?;
    ensure!(direct.status.success(), "{}", String::from_utf8_lossy(&direct.stderr));
    let direct: Value = serde_json::from_slice(&direct.stdout)?;
    for query in [
        "查這個 PID 的 CPU 額度與記憶體上限",
        "show cgroup CPU and memory limits for this PID",
        "この PID の CPU 割り当てとメモリ上限",
        "이 PID의 CPU 할당량과 메모리 한도",
    ] {
        let result = discover_result(
            query,
            "process_cgroup_limits",
            json!({"pid":pid.to_string()}),
            "\"cpu_quota\"",
        )?;
        assert_eq!(result["pid"], pid);
        assert_eq!(result["start_ticks"], direct["start_ticks"]);
        assert_eq!(result["memberships"], direct["memberships"]);
        let limits = &result["limits"];
        assert_eq!(limits["cpu_quota"], direct["limits"]["cpu_quota"]);
        assert_eq!(limits["memory_limit_bytes"], direct["limits"]["memory_limit_bytes"]);
        assert!(limits["partial"].is_boolean());
        if fixture.is_some() {
            assert_eq!(limits["cpu_quota"]["quota_usec"], 25000);
            assert_eq!(limits["cpu_quota"]["period_usec"], 100000);
            assert_eq!(limits["cpu_quota"]["parent_levels"], 1);
            assert_eq!(limits["memory_limit_bytes"], 67108864);
            assert!(limits["memory_current_bytes"].as_u64().is_some());
            assert_eq!(limits["partial"], false);
        }
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux iproute2 nstat 與核心網路協定計數"]
fn discover_nstat() -> Result<()> {
    for (query, protocol, key) in [
        ("查詢 TCP 重傳次數", "tcp", "TcpRetransSegs"),
        ("UDP receive buffer errors", "udp", "UdpRcvbufErrors"),
        ("IP丟棄", "ip", "IpInDiscards"),
        ("ICMP錯誤", "icmp", "IcmpInErrors"),
    ] {
        discover(query, "nstat", json!({"protocol":protocol}), key)?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn tcp_activity_measures_local_connections_and_is_discoverable() -> Result<()> {
    use std::{
        net::{Ipv4Addr, TcpListener, TcpStream},
        process::{Command, Stdio},
        time::Instant,
    };

    let monitor = env!("CARGO_BIN_EXE_agenticos-monitor");
    let listener = TcpListener::bind((Ipv4Addr::LOCALHOST, 0))?;
    let local = listener.local_addr()?;
    let mut query = Command::new(monitor)
        .args(["tcp-activity", "--json"])
        .stdout(Stdio::piped())
        .spawn()?;
    let started = Instant::now();
    while query.try_wait()?.is_none() && started.elapsed() < Duration::from_secs(5) {
        let client = TcpStream::connect(local)?;
        let (server, _) = listener.accept()?;
        drop((client, server));
        thread::sleep(Duration::from_millis(15));
    }
    assert!(query.try_wait()?.is_some(), "TCP 取樣未在五秒內完成");
    let output = query.wait_with_output()?;
    ensure!(output.status.success());
    let report: Value = serde_json::from_slice(&output.stdout)?;
    assert_eq!(report["scope"], "current_network_namespace");
    assert!(report["sample_ms"].as_u64().unwrap() >= 1000);
    assert!(report["current_established"].is_u64());
    for name in ["ActiveOpens", "PassiveOpens", "InSegs", "OutSegs"] {
        let count = &report["tcp"][name];
        let increase = count["increase"].as_u64().unwrap();
        assert!(increase > 0 && count["total"].as_u64().unwrap() >= increase);
    }
    assert!(report["tcp"].get("CurrEstab").is_none());

    for question in [
        "取樣 TCP 重送速率與監聽佇列溢位",
        "sample TCP activity and listen queue overflows",
    ] {
        discover(question, "tcp_activity", json!({}), "\"sample_ms\"")?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn udp_activity_detects_receive_buffer_pressure_for_ipv4_and_ipv6() -> Result<()> {
    use std::{
        net::{Ipv4Addr, Ipv6Addr, SocketAddr, UdpSocket},
        os::fd::AsRawFd,
        process::{Command, Stdio},
        time::Instant,
    };

    let v4 = UdpSocket::bind((Ipv4Addr::LOCALHOST, 0))?;
    let v6 = UdpSocket::bind((Ipv6Addr::LOCALHOST, 0));
    let v6 = match v6 {
        Ok(socket) => Some(socket),
        Err(error) if matches!(error.raw_os_error(), Some(libc::EAFNOSUPPORT | libc::EADDRNOTAVAIL)) => None,
        Err(error) => return Err(error.into()),
    };
    let v4_sender = UdpSocket::bind((Ipv4Addr::LOCALHOST, 0))?;
    let v6_sender = v6.as_ref().map(|_| UdpSocket::bind((Ipv6Addr::LOCALHOST, 0))).transpose()?;
    let unbound = UdpSocket::bind((Ipv4Addr::LOCALHOST, 0))?;
    let closed_port = unbound.local_addr()?;
    drop(unbound);
    let buffer_size: libc::c_int = 4096;
    let mut sockets = vec![(&v4, &v4_sender, "ipv4")];
    if let Some((receiver, sender)) = v6.as_ref().zip(v6_sender.as_ref()) {
        sockets.push((receiver, sender, "ipv6"));
    }
    for (receiver, _, _) in &sockets {
        receiver.set_nonblocking(true)?;
        let result = unsafe {
            libc::setsockopt(
                receiver.as_raw_fd(), libc::SOL_SOCKET, libc::SO_RCVBUF,
                std::ptr::from_ref(&buffer_size).cast(), size_of_val(&buffer_size) as libc::socklen_t,
            )
        };
        ensure!(result == 0, "無法限制測試 socket 緩衝區");
    }
    let endpoints = sockets.iter().map(|(receiver, _, _)| receiver.local_addr())
        .collect::<std::io::Result<Vec<SocketAddr>>>()?;
    let mut query = Command::new(env!("CARGO_BIN_EXE_agenticos-monitor"))
        .args(["udp-activity", "--json"])
        .stdout(Stdio::piped())
        .spawn()?;
    let started = Instant::now();
    let payload = [0u8; 768];
    while query.try_wait()?.is_none() && started.elapsed() < Duration::from_secs(5) {
        for ((receiver, sender, _), address) in sockets.iter().zip(&endpoints) {
            for _ in 0..40 {
                sender.send_to(&payload, address)?;
            }
            let mut data = [0u8; 768];
            while receiver.recv(&mut data).is_ok() {}
        }
        v4_sender.send_to(b"fixture", closed_port)?;
        thread::sleep(Duration::from_millis(20));
    }
    assert!(query.try_wait()?.is_some(), "UDP 取樣未在五秒內完成");
    let output = query.wait_with_output()?;
    ensure!(output.status.success());
    let report: Value = serde_json::from_slice(&output.stdout)?;
    assert_eq!(report["scope"], "current_network_namespace");
    assert!(report["sample_ms"].as_u64().unwrap() >= 1000);
    for (_, _, family) in sockets {
        assert!(report[family]["error"].is_null());
        for field in ["InDatagrams", "OutDatagrams", "RcvbufErrors"] {
            let value = &report[family]["counters"][field];
            let increase = value["increase"].as_u64().unwrap();
            assert!(increase > 0 && value["total"].as_u64().unwrap() >= increase);
        }
    }
    assert!(report["ipv4"]["counters"]["NoPorts"]["increase"].as_u64().unwrap() > 0);
    for question in ["取樣 UDP 接收緩衝區丟包率", "sample UDP activity and receive buffer drops"] {
        discover(question, "udp_activity", json!({}), "\"sample_ms\"")?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn cpu_activity_reports_per_core_use_and_frequency_policies() -> Result<()> {
    use std::process::Command;

    let monitor = env!("CARGO_BIN_EXE_agenticos-monitor");
    let output = Command::new(monitor)
        .args(["cpu-activity", "--sample", "--json"])
        .output()?;
    ensure!(
        output.status.success(),
        "{}",
        String::from_utf8_lossy(&output.stderr)
    );
    let report: Value = serde_json::from_slice(&output.stdout)?;
    assert_eq!(report["scope"], "kernel_visible_cpus");
    let overall = &report["overall"];
    assert!((0.0..=100.0).contains(&overall["busy_percent"].as_f64().unwrap()));
    let total: f64 = overall.as_object().unwrap().values().filter_map(Value::as_f64).sum();
    assert!((total - 100.).abs() < 1e-6);
    assert!(report["sample_ms"].as_u64().unwrap() >= 1000);
    let cpus = report["cpus"].as_array().unwrap();
    assert!((1..=16).contains(&cpus.len()));
    assert!(cpus.windows(2).all(|pair| pair[0]["cpu"].as_u64() < pair[1]["cpu"].as_u64()));
    assert!(cpus.iter().any(|cpu| cpu["usage"].is_object()));
    for cpu in cpus {
        if let Some(usage) = cpu["usage"].as_object() {
            let sum: f64 = usage.values().filter_map(Value::as_f64).sum();
            assert!((sum - 100.).abs() < 1e-6);
        }
        if let Some(id) = cpu["frequency_policy"].as_str() {
            assert!(
                report["frequency_policies"]
                    .as_array()
                    .unwrap()
                    .iter()
                    .any(|policy| policy["id"] == id)
            );
        }
    }
    for query in [
        "查各核心時脈與 CPU 調頻策略",
        "show per-core clocks and CPUFreq governor",
        "CPU周波数とCPUガバナー",
        "CPU클럭과 주파수 조정",
    ] {
        discover(
            query,
            "cpu_activity",
            json!({"cursor":"0", "mode":"snapshot"}),
            "\"frequency_policies\"",
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux iproute2 ss 與本機回送介面"]
fn discover_listening_ports() -> Result<()> {
    use std::net::{TcpListener, UdpSocket};

    let tcp = TcpListener::bind(("127.0.0.1", 0))?;
    let udp = UdpSocket::bind(("127.0.0.1", 0))?;
    for (query, address) in [
        ("哪個程序占用這個連接埠？", tcp.local_addr()?),
        (
            "which process is listening on a local UDP port",
            udp.local_addr()?,
        ),
    ] {
        discover(
            query,
            "listening_ports",
            json!({"port": address.port().to_string()}),
            &address.to_string(),
        )?;
    }
    discover(
        "list local listening ports",
        "listening_ports",
        json!({"port":"all"}),
        "LISTEN",
    )?;
    discover("cli.ss", "ss", json!({}), "Total:")
}

#[cfg(target_os = "linux")]
#[test]
fn firewall_status_is_discoverable_and_read_only() -> Result<()> {
    for query in [
        "目前防火牆有啟用嗎",
        "防火牆攔截了多少封包",
        "show inbound firewall status",
        "cli.firewall_status",
    ] {
        let summary = discover_result(query, "firewall_status", json!({}), "\"observation\"")?;
        assert!(summary.get("active").is_some() && summary.get("configured_manual_rule_count").is_some());
        assert!(summary["active"].is_boolean() || summary["active"].is_null());
        assert!(summary["configured_manual_rule_count"].is_number() || summary["configured_manual_rule_count"].is_null());
        assert!(summary.get("blocked").is_some() && summary.get("paused_manual_rule_count").is_some());
        if std::env::var_os("AOS_TEST_FIREWALL_ACTIVE").is_some() {
            assert_eq!(summary["observation"], "recent");
            assert_eq!(summary["active"], true);
            assert!(summary["blocked"]["packets"].as_u64().unwrap_or(0) > 0);
            assert!(summary["blocked"]["bytes"].as_u64().unwrap_or(0) >= summary["blocked"]["packets"].as_u64().unwrap());
            assert_eq!(summary["paused_manual_rule_count"], 0);
            assert!(summary["applied_exceptions"]["ipmi"].as_u64().unwrap_or(0) > 0);
            assert!(summary["applied_exceptions"]["redfish"].as_u64().unwrap_or(0) > 0);
        }
        for private in ["rules", "destination", "source", "port"] {
            assert!(summary.get(private).is_none(), "{summary}");
        }
    }
    Ok(())
}

fn discover(query: &str, name: &str, args: Value, expected: &str) -> Result<()> {
    discover_result(query, name, args, expected).map(drop)
}

fn discover_result(query: &str, name: &str, args: Value, expected: &str) -> Result<Value> {
    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let (sock, _client) = UnixStream::pair()?;
    let mut wire = Wire::new(sock)?;
    let mut agent = Agent::new(&mut store, &mut wire, &Value::Null, &[]);
    let mut model = Discovery {
        round: 0, namespace: "cli", query, name, args, expected, result: Value::Null,
    };
    assert_eq!(agent.answer(&mut model, vec![json!({"role":"user","content":"幫我一下"})])?, "完成");
    Ok(model.result)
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
            result: Value::Null,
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
#[ignore = "需先建置兩種映像並安裝 QEMU 與對應韌體"]
fn discover_guest_file_search() -> Result<()> {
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
        wire.kernel_call("mkdir", "/工作", "")?;
        wire.kernel_call("write", "/工作/紀錄", "標題\n正常\t完成\n正常\t完成")?;
        let mut agent = Agent::new(&mut store, &mut wire, &Value::Null, &catalog);
        let mut model = Discovery {
            round: 0,
            namespace: "system",
            query: "搜尋工作區檔案內容",
            name: "file_search",
            args: json!({"path":"/工作","query":"正常\t完成"}),
            expected: "/工作/紀錄\t2\t2",
            result: Value::Null,
        };
        assert_eq!(
            agent.answer(
                &mut model,
                vec![json!({"role":"user","content":"幫我核對一下"})]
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

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要已安裝 util-linux 的 namei"]
fn discover_path_components() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let file = dir.path().join("測試 檔案");
    std::fs::write(&file, [])?;
    discover("查路徑逐層權限", "namei", json!({"path":file}), "測試 檔案")?;
    let link = dir.path().join("dangling");
    std::os::unix::fs::symlink("missing file", &link)?;
    discover(
        "broken symlink",
        "namei",
        json!({"path":link}),
        "missing file - No such file or directory",
    )
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要支援 POSIX ACL 的暫存目錄及 getfacl、setfacl"]
fn discover_file_acls() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let status = std::process::Command::new("setfacl")
        .args(["-m", "u:12345:rwx,m::r-x,d:u:12345:r-x", "--"])
        .arg(dir.path())
        .status()?;
    ensure!(status.success(), "無法設定測試用目錄的 ACL");
    for (query, expected) in [
        ("檔案存取控制清單", "#effective:r-x"),
        ("default ACL", "default:user:12345:r-x"),
    ] {
        discover(query, "getfacl", json!({"path":dir.path()}), expected)?;
    }
    Ok(())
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
fn discover_kernel_parameter() -> Result<()> {
    let max_pid = std::fs::read_to_string("/proc/sys/kernel/pid_max")?;
    for (query, key) in [
        ("查程序編號上限", "kernel.pid_max"),
        ("sysctl", "kernel/pid_max"),
    ] {
        discover(query, "sysctl", json!({"key":key}), max_pid.trim_end())?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要運作中的 OpenRC、systemd 或 BusyBox init"]
fn discover_system_service_status() -> Result<()> {
    use agenticos::monitor::services::Manager;
    use anyhow::Context;
    let expected = match Manager::detect().context("需要系統服務管理器")? {
        Manager::OpenRc => "Runlevel:",
        Manager::Systemd => ".service",
        Manager::Busybox => "configuration",
    };
    discover("查服務運作狀態", "service_status", json!({}), expected)
}

#[cfg(target_os = "linux")]
#[test]
fn discover_system_pressure() -> Result<()> {
    for query in [
        "檢查核心資源壓力",
        "查詢可執行工作與阻塞工作",
        "show scheduler load and tasks blocked on I/O",
    ] {
        discover(query, "system_pressure", json!({}), "procs_running ")?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要安裝 Linux 系統工具 agenticos-monitor"]
fn discover_kvm_status() -> Result<()> {
    for query in [
        "查詢硬體虛擬化能力與 KVM 權限",
        "check Linux KVM API access for hardware virtualization",
    ] {
        discover(
            query,
            "kvm_status",
            json!({}),
            "\"vm_creation_tested\":false",
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn discover_process_namespaces() -> Result<()> {
    let pid = std::process::id().to_string();
    for (entry, kind) in [("mnt", "mnt"), ("net", "net"), ("pid_for_children", "pid")] {
        let path = format!("/proc/{pid}/ns/{entry}");
        let target = match std::fs::read_link(path) {
            Ok(target) => target,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound && entry != "mnt" => continue,
            Err(e) => return Err(e.into()),
        };
        let expected = target
            .to_str()
            .and_then(|s| s.strip_prefix(&format!("{kind}:[")))
            .and_then(|s| s.strip_suffix(']'))
            .unwrap()
            .parse::<u64>()?;
        discover(
            "查程序的命名空間編號",
            "process_namespaces",
            json!({"pid":pid}),
            &format!("\"name\":\"{entry}\",\"inode\":{expected}"),
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要安裝 Linux 系統工具 agenticos-monitor"]
fn discover_task_scheduling() -> Result<()> {
    let pid = std::process::id().to_string();
    for (query, field) in [
        ("查這個執行緒的 CPU 親和性與排程策略", "allowed_cpus"),
        (
            "show CPU affinity and scheduling policy for this thread",
            "allowed_cpus",
        ),
        ("查這個執行緒的磁碟 I/O 優先序", "io_priority"),
        (
            "show this thread's configured I/O scheduling priority",
            "io_priority",
        ),
    ] {
        discover(query, "task_scheduling", json!({"pid":pid}), field)?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要安裝 Linux 系統工具 agenticos-ext4-copy"]
fn discover_ext4_copy_help() -> Result<()> {
    for query in [
        "如何建立 ext4 稀疏副本",
        "how to compact an offline ext4 image",
    ] {
        discover(
            query,
            "ext4_copy_help",
            json!({}),
            "agenticos-ext4-copy SOURCE.ext4 NEW.ext4",
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要安裝 Linux 系統工具 agenticos-monitor"]
fn discover_network_rates() -> Result<()> {
    let result = discover_result("即時網路流量與每秒收發封包", "network_rates", json!({}), "rx_packets_per_second")?;
    let report: Value = serde_json::from_str(result["stdout"].as_str().unwrap())?;
    assert!(report["elapsed_seconds"].as_f64().unwrap() >= 1.);
    let lo = report["interfaces"].as_array().unwrap().iter()
        .find(|r| r["interface"] == "lo").unwrap();
    assert!(lo["rx_packets_per_second"].is_u64() && lo["tx_bytes_per_second"].is_u64());
    Ok(())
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
#[ignore = "需要 Linux sysfs 與已安裝的 agenticos-monitor"]
fn discover_network_link_status() -> Result<()> {
    for (query, interface) in [
        ("查乙太網路協商速率、網路雙工與載波切換", ""),
        ("read the link speed, duplex and carrier of loopback lo", "lo"),
    ] {
        discover(
            query,
            "network_link_status",
            json!({"interface":interface,"cursor":"0"}),
            "\"carrier_changes\":",
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 WLAN 介面、金鑰管理類型與訊號量測的隔離測試資料"]
fn discover_wifi_signal_quality() -> Result<()> {
    discover(
        "查 Wi-Fi 的訊雜比 SNR 與平均訊號",
        "network_link_status",
        json!({"interface":"wlan0","cursor":"0"}),
        "\"signal_to_noise_db\":22",
    )
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux softnet_stat 與已安裝的 agenticos-monitor"]
fn discover_network_receive() -> Result<()> {
    for query in [
        "查各 CPU 的網路接收壓力和軟中斷",
        "核心網路丟包和網路接收佇列",
        "NET_RX receive backlog and softnet drops",
        "softnet_stat time_squeeze",
    ] {
        discover(
            query,
            "network_receive",
            json!({"mode":"snapshot","cursor":"0"}),
            "\"scope\":\"kernel\"",
        )?;
    }
    discover(
        "每核網路接收預算的變化",
        "network_receive",
        json!({"mode":"sample","cursor":"0"}),
        "\"compared_cpus\":",
    )
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要安裝 Linux 系統工具 agenticos-monitor 且可讀取核心中斷表"]
fn discover_interrupt_load() -> Result<()> {
    discover(
        "查詢軟中斷排行和各 CPU 的 NET_RX 次數",
        "interrupt_load",
        json!({"kind":"soft","filter":"NET_RX","cpu":"all","mode":"sample"}),
        "\"id\":\"NET_RX\"",
    )?;
    discover(
        "找出硬體中斷來源與 effective IRQ affinity",
        "interrupt_load",
        json!({"kind":"hard","filter":"","cpu":"all","mode":"snapshot"}),
        "\"effective_affinity\":",
    )
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需有讀取 Linux 核心日誌的權限"]
fn discover_kernel_log() -> Result<()> {
    for query in ["查核心日誌的驅動錯誤", "dmesg kernel warnings"] {
        discover(
            query,
            "kernel_log",
            json!({"filter":"","level":"all","lines":"3"}),
            "\"source\":\"kernel_ring\"",
        )?;
    }
    Ok(())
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
    )?;
    for query in [
        "查這個 PID 的累積讀寫與讀寫呼叫數",
        "show cumulative read_bytes and write_bytes for this PID",
        "how many bytes has this PID read and written since it started",
    ] {
        discover(
            query,
            "process_status",
            json!({"pid":pid.to_string()}),
            "I/O\t",
        )?;
    }
    for query in [
        "查這個程序累積缺頁次數與已回收子程序的缺頁",
        "show cumulative minor and major page faults including waited-for children",
        "PID のページフォールトの累計",
        "PID 페이지 폴트 누계",
    ] {
        discover(
            query,
            "process_status",
            json!({"pid":pid.to_string()}),
            "\ncmajflt:\t",
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux procfs 與已安裝的 agenticos-monitor"]
fn discover_process_gpu() -> Result<()> {
    let pid = std::process::id().to_string();
    for query in [
        "查指定程序的 GPU 使用率與顯示記憶體",
        "GPU engine and VRAM for a Linux process",
        "DRM fdinfo GPU per-process usage",
    ] {
        discover(
            query,
            "process_gpu",
            json!({"pid":pid,"mode":"snapshot","cursor":"0"}),
            "\"clients\":",
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn discover_process_open_files() -> Result<()> {
    use agenticos::monitor::descriptors::read_page;
    use std::{collections::BTreeSet, fs::File, os::fd::AsRawFd};
    let dir = tempfile::tempdir()?;
    let path = dir.path().join(format!("開啟檔案-{}", "\n".repeat(230)));
    let file = File::create(&path)?;
    let pid = std::process::id().to_string();
    let (socket, _) = UnixStream::pair()?;
    let (pipe, _writer) = std::io::pipe()?;
    let handles: Vec<_> = (0..70)
        .map(|_| file.try_clone())
        .collect::<std::io::Result<_>>()?;
    let wanted: BTreeSet<_> = handles.iter().map(|f| f.as_raw_fd() as u32).collect();
    let mut seen = BTreeSet::new();
    let mut cursor = "0".to_owned();
    let mut pages = 0;
    let mut saw_socket = false;
    let mut saw_pipe = false;
    loop {
        let page = read_page(&pid, &cursor)?;
        pages += 1;
        assert!(page.entries.len() <= 32 && serde_json::to_vec(&page)?.len() <= 32768);
        for entry in page.entries {
            if entry.fd == socket.as_raw_fd() as u32 {
                saw_socket = entry.target.starts_with("socket:[");
            }
            if entry.fd == pipe.as_raw_fd() as u32 {
                saw_pipe = entry.target.starts_with("pipe:[");
            }
            if wanted.contains(&entry.fd) {
                assert!(seen.insert(entry.fd));
                assert_eq!(std::path::Path::new(&entry.target), path);
            }
        }
        let Some(next) = page.next_cursor else { break };
        assert!(cursor != next && pages < 256);
        assert!(read_page(&pid, &format!("1:{next}")).is_err());
        cursor = next;
    }
    assert_eq!(seen, wanted);
    assert!(pages > 3 && saw_socket && saw_pipe);
    for invalid in ["0", "-1", "+1", "../1", "4294967295"] {
        assert!(read_page(invalid, "0").is_err());
    }
    assert!(read_page("2147483647", "0").is_err());
    for query in [
        "列出程序開啟的檔案",
        "list open file descriptors for a process",
    ] {
        discover(
            query,
            "process_open_files",
            json!({"pid":pid, "cursor":"0"}),
            "\"entries\"",
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn discover_process_file_descriptor() -> Result<()> {
    use std::{io::{Seek, SeekFrom}, os::fd::AsRawFd};
    let mut target = tempfile::NamedTempFile::new()?;
    target.as_file_mut().seek(SeekFrom::Start(4271))?;
    for query in ["檔案描述元詳情與檔案位移", "file descriptor details and flags"] {
        discover(
            query,
            "process_file_descriptor",
            json!({"pid":std::process::id().to_string(),"fd":target.as_file().as_raw_fd().to_string()}),
            "\"position_bytes\":4271",
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn open_files_console_and_json_pages() -> Result<()> {
    use std::{
        fs::File,
        os::{fd::AsRawFd, unix::process::CommandExt},
        process::{Command, Stdio},
    };
    let dir = tempfile::tempdir()?;
    let path = dir.path().join("繁體中文\n換行\t\u{1b}[31m\\尾");
    let file = File::create(&path)?;
    let handles: Vec<_> = (0..40)
        .map(|_| file.try_clone())
        .collect::<std::io::Result<_>>()?;
    let fds: Vec<_> = handles.iter().map(AsRawFd::as_raw_fd).collect();
    let mut fixture = Command::new("cat");
    fixture.stdin(Stdio::piped()).stdout(Stdio::null());
    // 只讓測試用子程序繼承這些開檔，避免平行測試改變查詢中的頁面。
    unsafe {
        fixture.pre_exec(move || {
            for &fd in &fds {
                if libc::fcntl(fd, libc::F_SETFD, 0) < 0 {
                    return Err(std::io::Error::last_os_error());
                }
            }
            Ok(())
        });
    }
    let mut child = fixture.spawn()?;
    let pid = child.id().to_string();
    let monitor = env!("CARGO_BIN_EXE_agenticos-monitor");
    let invoke = |cursor: Option<&str>, json: bool| -> Result<String> {
        let mut cmd = Command::new(monitor);
        cmd.args(["open-files", &pid]).args(cursor);
        if json {
            cmd.arg("--json");
        }
        let out = cmd.output()?;
        ensure!(
            out.status.success(),
            "{}",
            String::from_utf8_lossy(&out.stderr)
        );
        Ok(String::from_utf8(out.stdout)?)
    };
    let mut cursor = None;
    let mut files = 0;
    let mut pages = 0;
    loop {
        let raw: Value = serde_json::from_str(&invoke(cursor.as_deref(), true)?)?;
        let text = invoke(cursor.as_deref(), false)?;
        assert_eq!(raw["pid"], child.id());
        assert!(text.starts_with("FD\t目標\n") && !text.contains('\u{1b}'));
        for row in raw["entries"].as_array().unwrap() {
            if row["target"].as_str() == path.to_str() {
                files += 1;
                let entry = format!("{}\t{}", row["fd"], path.to_str().unwrap().escape_debug());
                assert!(entry.contains("繁體中文") && text.lines().any(|line| line == entry));
            }
        }
        pages += 1;
        if let Some(next) = raw["next_cursor"].as_str() {
            assert!(text.ends_with(&format!(
                "下一頁  agenticos-monitor open-files {pid} {next}\n"
            )));
            assert!(pages < 64);
            cursor = Some(next.to_owned());
        } else {
            assert!(text.ends_with("最後一頁\n"));
            break;
        }
    }
    drop(child.stdin.take());
    assert!(child.wait()?.success());
    assert_eq!(files, 40);
    assert!(pages >= 2);
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux 與已安裝的 agenticos-monitor"]
fn discover_memory_cgroup() -> Result<()> {
    for query in [
        "這個容器記憶體限額是多少",
        "控制群組記憶體不足的 OOM 次數",
        "which cgroup memory limit applies to this container",
        "memory.events oom_kill",
        "memory-cgroup",
    ] {
        discover(query, "memory_cgroup", json!({}), "\"status\":")?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux 與已安裝的 agenticos-monitor"]
fn discover_pid_memory_cgroup() -> Result<()> {
    let pid = std::process::id();
    let expected = format!("\"pid\":{pid}");
    for query in [
        "查指定 PID 所在群組的記憶體上限",
        "指定程序 OOM 事件和 cgroup 記憶體節流",
        "show cgroup memory limit and OOM events for a specific PID",
    ] {
        discover(
            query,
            "process_memory_cgroup",
            json!({"pid":pid.to_string()}),
            &expected,
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux 與已安裝的 agenticos-monitor"]
fn discover_cpu_cgroup() -> Result<()> {
    for query in [
        "目前容器 CPU 限額和節流次數",
        "目前容器的 CPU 額度與節流次數",
        "which cgroup CPU quota applies to this container",
        "show CPU bandwidth throttling for this cgroup",
        "cpu.stat nr_throttled",
        "cpu-cgroup",
    ] {
        discover(query, "cpu_cgroup", json!({}), "\"visible_bandwidth\":")?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux 與已安裝的 agenticos-monitor"]
fn discover_io_cgroup() -> Result<()> {
    for query in [
        "目前容器磁碟限速和寫入用量",
        "查指定 PID 的控制群組磁碟限速",
        "which cgroup block I/O limit applies to this container",
        "io.stat io.max io.pressure",
        "io-cgroup",
    ] {
        discover(
            query,
            "io_cgroup",
            json!({"pid":"self","cursor":"0"}),
            "\"reached_visible_mount_root\":",
        )?;
    }
    discover(
        "查指定 PID 的控制群組磁碟限速",
        "io_cgroup",
        json!({"pid":std::process::id().to_string(),"cursor":"0"}),
        &format!("\"pid\":{}", std::process::id()),
    )
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux procfs 與已安裝的 agenticos-monitor"]
fn discover_mount_policy() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let link = dir.path().join("核心資訊 連結");
    std::os::unix::fs::symlink("/proc/version", &link)?;
    for query in [
        "查這個路徑是唯讀掛載還是底層唯讀",
        "查掛載傳播與共享掛載",
        "is the read-only flag on the mount or the superblock?",
        "show mount propagation peer group",
        "EROFS",
        "mount-policy",
    ] {
        discover(
            query,
            "mount_policy",
            json!({"path":link}),
            "\"filesystem_type\":\"proc\"",
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux 與已安裝的 agenticos-monitor"]
fn discover_cgroup_pressure() -> Result<()> {
    let pid = std::process::id();
    for query in [
        "查指定 PID 的程序群組等待壓力",
        "sample cgroup PSI stalls for CPU and memory",
        "cgroup-pressure",
    ] {
        discover(
            query,
            "cgroup_pressure",
            json!({"pid":pid.to_string(),"mode":"snapshot"}),
            &format!("\"pid\":{pid}"),
        )?;
    }
    discover(
        "容器資源壓力",
        "cgroup_pressure",
        json!({"pid":"self","mode":"sample"}),
        "\"sample\":",
    )
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux 與已安裝的 agenticos-monitor"]
fn identical_samples_share_results_only_between_ordering_barriers() -> Result<()> {
    struct SamplingModel(u8);

    impl Model for SamplingModel {
        fn round(
            &mut self,
            history: &[Value],
            _: &[Value],
            _: &str,
            _: &mut dyn FnMut(&str) -> Result<()>,
        ) -> Result<Round> {
            let call = |id: &str, namespace: &str, name: &str, args: Value| {
                json!({"type":"function_call","call_id":id,"namespace":namespace,
                    "name":name,"arguments":args.to_string()})
            };
            let sample = |id: &str, pid: &str| {
                call(
                    id,
                    "cli",
                    "cgroup_pressure",
                    json!({"pid":pid,"mode":"snapshot"}),
                )
            };
            let expected = ["a", "b", "pid", "c", "d", "e", "language", "after"];
            let items = if self.0 == 0 {
                vec![
                    sample("a", "self"),
                    sample("b", "self"),
                    sample("pid", &std::process::id().to_string()),
                    sample("c", "self"),
                    sample("d", "self"),
                    sample("e", "self"),
                    call(
                        "language",
                        "desktop",
                        "set_language",
                        json!({"language":"zh-TW"}),
                    ),
                    sample("after", "self"),
                ]
            } else {
                let outputs: Vec<_> = history
                    .iter()
                    .filter(|item| item["type"] == "function_call_output")
                    .collect();
                assert_eq!(
                    outputs[..expected.len()]
                        .iter()
                        .map(|item| item["call_id"].as_str().unwrap())
                        .collect::<Vec<_>>(),
                    expected
                );
                let value = |index: usize| -> Result<Value> {
                    Ok(serde_json::from_str(outputs[index]["output"].as_str().unwrap())?)
                };
                let pid = |index: usize| -> Result<u64> {
                    let output = value(index)?;
                    let report: Value = serde_json::from_str(output["stdout"].as_str().unwrap())?;
                    Ok(report["pid"].as_u64().unwrap())
                };
                let first = value(0)?;
                for i in [1, 3, 4, 5] {
                    let mut reused = value(i)?;
                    let source = reused.as_object_mut().unwrap().remove("sample_from_call_id");
                    assert_eq!(source, Some(json!("a")));
                    assert_eq!(first, reused);
                }
                assert_eq!(pid(2)?, u64::from(std::process::id()));
                assert_ne!(pid(0)?, pid(7)?);
                if self.0 == 1 {
                    vec![sample("next-round", "self")]
                } else {
                    assert_eq!(outputs[8]["call_id"], "next-round");
                    assert_ne!(pid(7)?, pid(8)?);
                    return Ok(Round {
                        text: "完成".into(),
                        items: vec![],
                    });
                }
            };
            self.0 += 1;
            Ok(Round {
                text: String::new(),
                items,
            })
        }
    }

    let dir = tempfile::tempdir()?;
    let mut store = Store::open(dir.path())?;
    let (sock, _client) = UnixStream::pair()?;
    let mut wire = Wire::new(sock)?;
    let mut agent = Agent::new(&mut store, &mut wire, &Value::Null, &[]);
    assert_eq!(
        agent.answer(
            &mut SamplingModel(0),
            vec![json!({"role":"user","content":"查 cgroup-pressure，並切換介面語言"})],
        )?,
        "完成"
    );
    assert_eq!(store.desktop.language, "zh-TW");
    assert_eq!(store.desktop.observations.len(), 9);
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要有 findmnt 與 procfs 的 Linux"]
fn discover_mount_for_a_path() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let path = dir.path().join("-測試 掛載點");
    std::os::unix::fs::symlink("/proc/self/status", &path)?;
    for (query, path) in [
        ("查檔案所在掛載點", path.as_path()),
        (
            "find the containing mountpoint for this path",
            std::path::Path::new("/proc/self/status"),
        ),
    ] {
        discover(query, "mount_for_path", json!({"path":path}), "/proc")?;
    }
    Ok(())
}

#[test]
fn discover_allocated_disk_usage() -> Result<()> {
    use std::os::unix::fs::{MetadataExt, symlink};
    let dir = tempfile::tempdir()?;
    let tree = dir.path().join("磁碟 空間");
    std::fs::create_dir(&tree)?;
    let data = tree.join("-資料");
    std::fs::write(&data, [0x5a; 32768])?;
    let file = std::fs::OpenOptions::new().write(true).open(&data)?;
    file.set_len(1024 * 1024)?;
    // 等延遲配置完成，再以磁區計數和外部 du 比較。
    file.sync_all()?;
    std::fs::hard_link(&data, tree.join("重複連結"))?;
    let outside = dir.path().join("外部檔案");
    std::fs::write(&outside, [0x61; 16384])?;
    let link = tree.join("符號連結");
    symlink(&outside, &link)?;
    let mut blocks = 0;
    for path in [&tree, &data, &link] {
        blocks += path.symlink_metadata()?.blocks();
    }
    let expected = format!("{}\t", blocks.div_ceil(2));
    for query in [
        "查資料夾佔用空間與目錄大小",
        "這個資料夾實際佔了多少磁碟空間",
        "allocated disk space for a directory",
    ] {
        discover(query, "du", json!({"path":tree}), &expected)?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需安裝新版 agenticos-monitor 至系統工具路徑"]
fn discover_directory_disk_usage() -> Result<()> {
    let tree = tempfile::tempdir()?;
    let largest = tree.path().join("主要目錄");
    std::fs::create_dir(&largest)?;
    std::fs::write(largest.join("資料"), [0x5a; 65536])?;
    std::fs::write(tree.path().join("小檔案"), b"one")?;
    for query in [
        "列出磁碟占用排行",
        "rank disk usage by largest subdirectories",
    ] {
        discover(
            query,
            "directory_disk_usage",
            json!({"path":tree.path(),"limit":"1"}),
            "\"largest\":[{\"name\":\"主要目錄\"",
        )?;
    }
    for query in ["找出占用空間最多的大型檔案", "find the largest files in subdirectories"] {
        let result = discover_result(
            query,
            "directory_largest_files",
            json!({"path":tree.path(),"limit":"1"}),
            "主要目錄/資料",
        )?;
        assert_eq!(result["largest_files"][0]["name"], "主要目錄/資料");
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需安裝新版 agenticos-monitor 至系統工具路徑並使用一般帳號"]
fn discover_duplicate_files() -> Result<()> {
    use std::{ffi::OsStr, fs, os::unix::{ffi::OsStrExt, fs::symlink}, process::Command};
    let fixture = tempfile::tempdir()?;
    let root = fixture.path().join("重複檔案");
    let child = root.join("內層");
    fs::create_dir_all(&child)?;
    let original = root.join("a.txt");
    fs::write(&original,b"same bytes")?;
    fs::write(child.join(OsStr::from_bytes(b"b\xff.txt")),b"same bytes")?;
    fs::write(root.join("不同內容"),b"diff bytes")?;
    fs::write(root.join("空檔"),b"")?;
    fs::write(child.join("另一空檔"),b"")?;
    fs::hard_link(&original,child.join("硬連結"))?;
    symlink(&original,child.join("符號連結"))?;
    let cli = Command::new(env!("CARGO_BIN_EXE_agenticos-monitor"))
        .arg("disk-duplicates").arg(&root).args(["--json", "--progress"]).output()?;
    assert!(cli.status.success(),"{}",String::from_utf8_lossy(&cli.stderr));
    assert!(String::from_utf8_lossy(&cli.stderr).contains("已掃描"));
    let cli: Value = serde_json::from_slice(&cli.stdout)?;
    assert_eq!(cli["groups_found"],1);
    assert_eq!(cli["duplicate_logical_bytes"],10);
    assert_eq!(cli["skipped_hard_links"],1);
    assert_eq!(cli["read_errors"],0);
    assert_eq!(cli["limited"],false);
    let group = &cli["groups"][0];
    assert_eq!(group["copies"],2);
    assert!(group["files"].as_array().unwrap().iter().any(|file| file["path_hex"] == "e585a7e5b1a42f62ff2e747874"));
    let agent = discover_result("找出重複檔案", "directory_duplicate_files", json!({"path":root}), "b�.txt")?;
    assert_eq!(agent,cli);
    if let Some(mount_fixture) = std::env::var_os("AOS_DUPLICATES_BIND_FIXTURE") {
        let output = Command::new(env!("CARGO_BIN_EXE_agenticos-monitor"))
            .arg("disk-duplicates").arg(mount_fixture).arg("--json").output()?;
        assert!(output.status.success(),"{}",String::from_utf8_lossy(&output.stderr));
        let report: Value = serde_json::from_slice(&output.stdout)?;
        assert_eq!(report["skipped_mounts"],1);
        assert_eq!(report["groups_found"],0);
        assert_eq!(report["read_errors"],0);
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn directory_disk_usage_counts_allocated_blocks() -> Result<()> {
    use std::{
        fs::{self, File},
        io::Write,
        os::unix::{
            ffi::OsStrExt,
            fs::{MetadataExt, symlink},
        },
        process::Command,
    };

    let fixture = tempfile::tempdir()?;
    let root = fixture.path().join("磁碟用量");
    let directory = root.join("最大的\n資料夾");
    let nested = directory.join("內層");
    fs::create_dir_all(&nested)?;
    let large = nested.join("內容");
    let mut file = File::create(&large)?;
    file.write_all(&[0x5a; 65536])?;
    file.sync_all()?;
    let small = root.join(".隱藏檔案");
    let mut sparse = File::create(&small)?;
    sparse.write_all(b"one")?;
    sparse.set_len(16 * 1024 * 1024)?;
    sparse.sync_all()?;
    fs::hard_link(&small, directory.join("硬連結"))?;
    let outside = fixture.path().join("外部");
    fs::write(&outside, [0x7c; 32768])?;
    let link = root.join(std::ffi::OsStr::from_bytes(b"link\xff"));
    symlink(&outside, &link)?;

    let monitor = std::env::var_os("AGENTICOS_TEST_MONITOR")
        .unwrap_or_else(|| env!("CARGO_BIN_EXE_agenticos-monitor").into());
    let measure = |limit: &str, files: bool| -> Result<Value> {
        let out = Command::new(&monitor)
            .arg("disk-usage")
            .arg(&root)
            .args([limit, "--json"])
            .args(files.then_some("--files"))
            .output()?;
        ensure!(
            out.status.success(),
            "{}",
            String::from_utf8_lossy(&out.stderr)
        );
        Ok(serde_json::from_slice(&out.stdout)?)
    };
    let report = measure("16", false)?;
    assert!(report.get("largest_files").is_none());
    assert_eq!(report["read_errors"], 0);
    assert_eq!(report["entries"], 3);
    assert_eq!(report["duplicate_links"], 1);
    let blocks = [&root, &directory, &nested, &large, &small, &link]
        .iter()
        .try_fold(0, |sum, path| {
            Ok::<_, std::io::Error>(sum + path.symlink_metadata()?.blocks())
        })?;
    assert_eq!(report["allocated_bytes"], blocks * 512);
    assert_eq!(report["largest"][0]["name"], "最大的\n資料夾");
    assert_eq!(report["largest"][0]["kind"], "directory");
    let ranked = report["largest"].as_array().unwrap();
    assert!(ranked.iter().any(|row| row["name"] == ".隱藏檔案"));
    assert!(
        ranked
            .iter()
            .any(|row| row["kind"] == "symlink" && row["name_base64"] == "bGlua/8=")
    );

    let limited = measure("1", false)?;
    assert_eq!(limited["allocated_bytes"], report["allocated_bytes"]);
    assert_eq!(limited["largest"], json!([ranked[0]]));
    assert!(measure("17", false).is_err());
    let files = measure("16", true)?;
    assert_eq!(files["allocated_bytes"], report["allocated_bytes"]);
    assert_eq!(files["largest"], report["largest"]);
    assert_eq!(files["files_count"], 2);
    assert_eq!(files["largest_files"][0]["name"], "最大的\n資料夾/內層/內容");
    assert_eq!(files["largest_files"][0]["allocated_bytes"], large.metadata()?.blocks() * 512);
    assert_eq!(files["largest_files"][1]["allocated_bytes"], small.metadata()?.blocks() * 512);
    assert_eq!(measure("1", true)?["largest_files"], json!([files["largest_files"][0]]));
    let root_identity = root.metadata()?;
    let ui = Command::new(&monitor)
        .arg("disk-usage")
        .arg(&root)
        .arg("--ui-summary")
        .arg(format!("{}:{}", root_identity.dev(), root_identity.ino()))
        .output()?;
    assert!(ui.status.success());
    let ui = String::from_utf8(ui.stdout)?;
    let mut lines = ui.lines();
    assert_eq!(
        lines.next(),
        Some(format!("U\t{}\t3\t0\t0\t0", blocks * 512).as_str())
    );
    assert_eq!(lines.next(), Some("R"));
    let items: Vec<_> = lines
        .map(|line| line.split('\t').collect::<Vec<_>>())
        .collect();
    assert_eq!(items.len(), 3);
    assert_eq!(items[0][0], "d");
    assert_eq!(items[0][3], "最大的�資料夾");
    assert!(items[0][2].contains("0a"));
    assert!(
        items
            .iter()
            .any(|row| row[0] == "l" && row[2] == "6c696e6bff")
    );
    let alias = fixture.path().join("連結目錄");
    symlink(&root, &alias)?;
    let out = Command::new(monitor)
        .arg("disk-usage")
        .arg(alias.join(""))
        .arg("--json")
        .output()?;
    assert!(!out.status.success());
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn discover_process_resource_limits() -> Result<()> {
    let pid = std::process::id().to_string();
    let raw = std::fs::read_to_string(format!("/proc/{pid}/limits"))?;
    let open_files = raw
        .lines()
        .find(|line| line.starts_with("Max open files"))
        .unwrap();
    for query in [
        "查程序資源上限與開檔上限",
        "PID 123 的軟限制和硬限制是多少",
        "soft and hard resource limits for a PID",
    ] {
        discover(query, "process_limits", json!({"pid":pid}), open_files)?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要有 stat 的 Linux"]
fn discover_host_file_stat() -> Result<()> {
    use std::os::unix::fs::{MetadataExt, PermissionsExt, symlink};

    let dir = tempfile::tempdir()?;
    let file = dir.path().join("-測試 檔案");
    std::fs::write(&file, "測試\n")?;
    std::fs::set_permissions(&file, std::fs::Permissions::from_mode(0o640))?;
    std::fs::hard_link(&file, dir.path().join("同一檔案"))?;
    let link = dir.path().join("失效的連結");
    symlink("不存在的目標", &link)?;
    for (query, path, kind) in [
        ("查檔案權限與檔案修改時間", &file, "regular file"),
        (
            "inspect file metadata and ownership",
            &link,
            "symbolic link",
        ),
    ] {
        let meta = path.symlink_metadata()?;
        let expected = format!(
            "type={kind}\nsize_bytes={}\nmode={:o}\nuid={}\ngid={}\ninode={}\nlinks={}\nmtime_unix={}",
            meta.size(),
            meta.mode() & 0o7777,
            meta.uid(),
            meta.gid(),
            meta.ino(),
            meta.nlink(),
            meta.mtime()
        );
        discover(query, "host_file_stat", json!({"path":path}), &expected)?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要已安裝 pgrep 的 Linux"]
fn discover_process_by_name() -> Result<()> {
    let comm = std::fs::read_to_string("/proc/self/comm")?;
    let mut pattern = String::from("^");
    for c in comm.trim_end_matches('\n').chars() {
        if ".^$*+?()[]{}|\\".contains(c) {
            pattern.push('\\');
        }
        pattern.push(c);
    }
    pattern.push('$');
    discover(
        "依程序名稱查找 PID",
        "pgrep",
        json!({"pattern":pattern}),
        &format!("{} {}", std::process::id(), comm.trim_end_matches('\n')),
    )?;
    // 以選項字首開頭的比對式也只能作為名稱參數傳給 pgrep。
    discover("查找行程", "pgrep", json!({"pattern":"--help"}), "")
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需在有 /proc/locks 且已安裝 lslocks 的 Linux 執行"]
fn discover_file_locks() -> Result<()> {
    // discover 開啟 Store 後會持有 session.lock，足以驗證真正的鎖與路徑。
    for pid in ["all".to_owned(), std::process::id().to_string()] {
        discover(
            "列出檔案鎖持有者",
            "lslocks",
            json!({"pid":pid}),
            "session.lock",
        )?;
    }
    discover(
        "查指定 PID 的檔案鎖",
        "lslocks",
        json!({"pid":"2147483647"}),
        "",
    )
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要已安裝 pidstat 的 Linux"]
fn discover_thread_switches() -> Result<()> {
    discover(
        "查指定程序與執行緒的自願切換率",
        "pidstat",
        json!({"pid":std::process::id().to_string(),"metric":"switches"}),
        "nvcswch/s",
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
#[ignore = "需要 Linux 與已安裝的 agenticos-monitor"]
fn discover_thermal_status() -> Result<()> {
    for (query, section) in [
        ("查裝置離過熱門檻還有多少度", "trips"),
        ("顯示核心回報的冷卻裝置狀態", "cooling"),
        ("list CPU thermal zone trip point and cooling device bindings", "bindings"),
        ("查 hwmon 溫度通道原始值與感測器故障", "hwmon"),
        ("查風扇實際轉速、目標轉速和風扇警報", "fans"),
    ] {
        discover(
            query,
            "thermal_status",
            json!({"section":section,"cursor":"0"}),
            &format!("\"section\":\"{section}\""),
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux 與已安裝的 agenticos-monitor"]
fn discover_process_memory_maps() -> Result<()> {
    let pid = std::process::id().to_string();
    let output = discover_result(
        "查看這個程序的記憶體映射和虛擬位址區段",
        "process_memory_maps",
        json!({"pid":&pid,"cursor":"0"}),
        "\"mappings\":",
    )?;
    let report: Value = serde_json::from_str(output["stdout"].as_str().unwrap())?;
    assert_eq!(report["pid"], std::process::id());
    let mappings = report["mappings"].as_array().unwrap();
    assert!(!mappings.is_empty());
    assert!(mappings.iter().any(|row| {
        row["permissions"].as_str().is_some_and(|mode| mode.len() == 4)
            && row["size_bytes"].as_u64().unwrap_or(0) > 0
    }));
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux 與已安裝的 agenticos-monitor"]
fn discover_block_device_topology() -> Result<()> {
    let device = std::env::var("AOS_TEST_BLOCK_DEVICE").unwrap_or_else(|_| "all".into());
    let output = discover_result(
        "查看未掛載分割區和上層磁碟",
        "block_device_topology",
        json!({"device":&device,"cursor":"0"}),
        "\"devices\":",
    )?;
    let report: Value = serde_json::from_str(output["stdout"].as_str().unwrap())?;
    if device != "all" {
        let rows = report["devices"].as_array().unwrap();
        assert_eq!(rows.len(), 1);
        assert_eq!(rows[0]["name"], device);
        assert_eq!(rows[0]["kind"], "partition");
        assert_eq!(rows[0]["direct_mounts"]["count"], 0);
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux 與已安裝的 agenticos-monitor"]
fn discover_storage_health() -> Result<()> {
    discover(
        "看看 SSD 磨耗與 eMMC 壽命",
        "storage_health",
        json!({"device":"all","cursor":"0"}),
        "\"devices\":",
    )?;
    let report = discover_result(
        "查 SATA 硬碟的 SMART 健康",
        "storage_health",
        json!({"device":"all","cursor":"0"}),
        "\"devices\":",
    )?;
    if std::env::var_os("AOS_TEST_SATA_SMART").is_some() {
        let parsed: Value = serde_json::from_str(report["stdout"].as_str().unwrap())?;
        assert!(parsed["devices"].as_array().is_some_and(|devices| devices.iter().any(|device| {
            device["smartctl"]["protocol"] == "ATA" && device["smartctl"]["passed"] == true
        })));
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux 與已安裝的 agenticos-monitor"]
fn discover_battery_health() -> Result<()> {
    for query in ["查電池健康、最大容量與循環次數", "check battery health and cycle count"] {
        discover(query, "battery_health", json!({}), "[")?;
    }
    discover("電池電量", "power_status", json!({}), "CAPACITY")
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux 與已安裝的 agenticos-monitor"]
fn discovers_power_profile_without_modifying_it() -> Result<()> {
    let expected = std::process::Command::new("agenticos-monitor")
        .args(["power-profile", "--json"])
        .output()?;
    assert!(expected.status.success());
    let expected: Value = serde_json::from_slice(&expected.stdout)?;
    for query in ["查詢當前電源模式", "which power profile is active"] {
        let reply = discover_result(query, "power_profile", json!({}), "\"source\"")?;
        let actual: Value = serde_json::from_str(reply["stdout"].as_str().unwrap())?;
        assert_eq!(actual, expected);
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux 與已安裝的 agenticos-monitor"]
fn discovers_audio_devices_with_the_same_report_as_the_cli() -> Result<()> {
    let expected = std::process::Command::new("agenticos-monitor")
        .args(["audio-devices", "--json"])
        .output()?;
    assert!(expected.status.success());
    // 兩次查詢之間播放狀態可能已變化，只比對設定和端點，並各自驗證即時欄位。
    let check = |mut report: Value| -> Value {
        for direction in ["output", "input"] {
            let selected = &report[direction];
            let mode = if selected["preferred"].is_null() {
                "automatic"
            } else if selected["connected"] == true {
                "preferred"
            } else {
                "fallback"
            };
            assert_eq!(selected["mode"], mode);
        }
        for item in report["devices"].as_array_mut().unwrap() {
            let pcm = item.as_object_mut().unwrap().remove("pcm").unwrap();
            assert!(pcm["open_substreams"].is_null() || pcm["open_substreams"].is_u64());
            assert!(pcm["streams"].is_null() || pcm["streams"].is_array());
            if let Some(streams) = pcm["streams"].as_array() {
                assert_eq!(pcm["open_substreams"], streams.len());
            }
        }
        report
    };
    let expected = check(serde_json::from_slice(&expected.stdout)?);
    for query in [
        "列出目前可用的音訊裝置",
        "list audio inputs and outputs",
        "查詢 HRTF 空間音訊與硬體聲道數",
        "show HRTF audio channels and sample rate",
    ] {
        let reply = discover_result(query, "audio_devices", json!({}), "\"devices\"")?;
        let actual = check(serde_json::from_str(reply["stdout"].as_str().unwrap())?);
        assert_eq!(actual, expected);
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要已解鎖的 AgenticOS 桌面"]
fn exposes_mouse_keys_status_and_agent_catalog_entry() -> Result<()> {
    let run = |args: &[&str]| -> Result<Value> {
        let output = std::process::Command::new("agenticos").args(args).output()?;
        ensure!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
        Ok(serde_json::from_slice(&output.stdout)?)
    };
    let state = run(&["--mouse-keys", "--json"])?;
    assert!(state["enabled"].is_boolean());
    assert!(matches!(state["layout"].as_str(), Some("keypad" | "compact")));
    for query in ["查詢滑鼠鍵是否開啟", "is Mouse Keys enabled"] {
        let found = run(&["--find-tools", query, "--limit", "1", "--json"])?;
        let tool = &found["matches"][0]["tool"];
        assert_eq!(tool["name"], "desktop_mouse_keys");
        assert_eq!(tool["parameters"]["required"], json!([]));
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux 的 free 與 /proc/swaps"]
fn discover_host_memory_and_swap() -> Result<()> {
    discover("主機可用記憶體", "host_memory", json!({}), "Mem:")?;
    discover(
        "列出已啟用的交換裝置",
        "swap_devices",
        json!({}),
        "Priority",
    )
}

#[cfg(target_os = "linux")]
#[test]
fn discover_kernel_memory() -> Result<()> {
    let meminfo = std::fs::read_to_string("/proc/meminfo")?;
    discover(
        "核心記憶體裡有多少不可回收快取和髒頁",
        "kernel_memory",
        json!({}),
        if meminfo.contains("SUnreclaim:") {
            "SUnreclaim:"
        } else {
            "MemTotal:"
        },
    )?;
    discover(
        "check slab and writeback in meminfo",
        "kernel_memory",
        json!({}),
        if meminfo.contains("Writeback:") {
            "Writeback:"
        } else {
            "MemFree:"
        },
    )?;
    discover(
        "show the kernel memory breakdown",
        "kernel_memory",
        json!({}),
        "MemTotal:",
    )?;
    Ok(())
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

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要已安裝 agenticos-monitor 的 Linux"]
fn discover_process_states() -> Result<()> {
    let uid = unsafe { libc::geteuid() };
    let query=format!("uid:{uid} pid:{}",std::process::id());
    let result = discover_result("依名稱搜尋程序", "process_search",
        json!({"query":query,"filter":"all","cursor":"0"}), "next_cursor")?;
    let found: Value=serde_json::from_str(result["stdout"].as_str().unwrap())?;
    assert_eq!(found["total"],1);
    assert_eq!(found["entries"][0]["pid"],std::process::id());
    let result = discover_result("依使用者篩選程序", "process_by_uid",
        json!({"uid":uid.to_string(),"filter":"all","cursor":"0"}), "next_cursor")?;
    let scoped: Value = serde_json::from_str(result["stdout"].as_str().unwrap())?;
    assert_eq!(scoped["uid_filter"], uid);
    let rows = scoped["entries"].as_array().unwrap();
    assert!(!rows.is_empty() && rows.iter().all(|row| row["effective_uid"] == uid));
    for (question, group) in [
        ("依狀態篩選程序", "all"),
        ("list zombie processes", "zombie"),
        ("ゾンビプロセス一覧", "zombie"),
        ("좀비 프로세스 목록", "zombie"),
    ] {
        let result = discover_result(question, "process_states",
            json!({"filter":group,"cursor":"0"}), "next_cursor")?;
        let page: Value = serde_json::from_str(result["stdout"].as_str().unwrap())?;
        assert_eq!(page["filter"],group);
        let counts = page["counts"].as_object().unwrap();
        let total = counts.values().map(|n| n.as_u64().unwrap()).sum::<u64>();
        assert!(total > 0);
        assert_eq!(total, page["total"]);
        let rows = page["entries"].as_array().unwrap();
        if group=="zombie" {
            assert!(rows.iter().all(|row| row["state"]=="Z"));
        } else {
            assert!(!rows.is_empty());
        }
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要已安裝 agenticos-monitor 的 Linux"]
fn discover_filesystem_capacity_for_path() -> Result<()> {
    let result = discover_result(
        "查詢路徑可用空間與保留空間",
        "filesystem_capacity_for_path",
        json!({"path":"/"}),
        "\"restricted\"",
    )?;
    let report: Value = serde_json::from_str(result["stdout"].as_str().unwrap())?;
    for key in ["bytes", "inodes"] {
        let n = &report[key];
        if let (Some(free), Some(available)) = (n["free"].as_u64(), n["available"].as_u64()) {
            assert_eq!(n["restricted"].as_u64(), Some(free - available));
        }
    }
    for query in [
        "查這個路徑剩餘空間和一般使用者可用空間",
        "check reserved blocks and available inodes for a path",
    ] {
        discover(
            query,
            "filesystem_capacity_for_path",
            json!({"path":"/proc/self"}),
            "\"inodes\":null",
        )?;
    }
    Ok(())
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
fn discover_symbolic_link_paths() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let file = dir.path().join("資料");
    let link = dir.path().join("連結");
    std::os::unix::fs::symlink("資料", &link)?;
    discover("讀取符號連結", "readlink", json!({"path":link}), "資料\n")?;
    std::fs::write(&file, [])?;
    let resolved = file.canonicalize()?;
    discover(
        "解析實際路徑",
        "realpath",
        json!({"path":link}),
        resolved.to_str().unwrap(),
    )
}

#[test]
fn discover_host_file_sha256() -> Result<()> {
    let dir = tempfile::tempdir()?;
    let file = dir.path().join("-安裝 映像.bin");
    let bytes: Vec<_> = (0u8..=255).cycle().take(131_073).collect();
    std::fs::write(&file, bytes)?;
    let link = dir.path().join("目前版本");
    std::os::unix::fs::symlink(&file, &link)?;
    let digest = "59143c73fbc669c18bdeb36c7cfa13888c03a2d935b18d939c628692360c16ff\n";
    discover(
        "查詢檔案的 SHA-256",
        "host_file_sha256",
        json!({"path":file}),
        digest,
    )?;
    discover(
        "hash a binary file",
        "host_file_sha256",
        json!({"path":link}),
        digest,
    )?;
    std::fs::write(&file, [])?;
    discover(
        "file checksum",
        "host_file_sha256",
        json!({"path":file}),
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855\n",
    )
}

#[test]
fn discover_app_package_info_by_format_revision_or_tool_name() -> Result<()> {
    use sha2::{Digest, Sha256};

    let folder = tempfile::tempdir()?;
    let file = folder.path().join("計算機.AOSAPP");
    let raw = include_bytes!("../apps/calculator.aosapp");
    std::fs::write(&file, raw)?;
    let digest = format!("{:x}", Sha256::digest(raw));
    for query in [
        "這份 .aosapp 的套件版次與分類",
        "Inspect application package manifest metadata",
        "檢查應用程式套件是否有效",
        "cli.app_package_info",
    ] {
        discover(query, "app_package_info", json!({"path":file}), &digest)?;
    }
    Ok(())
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

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux 與已安裝的 iproute2"]
fn discover_selected_route_for_a_destination() -> Result<()> {
    let monitor = env!("CARGO_BIN_EXE_agenticos-monitor");
    for (flag, address) in [("-4", "127.0.0.1"), ("-6", "::1")] {
        let reference = std::process::Command::new("ip")
            .args([flag, "route", "get", address])
            .output()?;
        ensure!(reference.status.success(), "無法查本機回送路由");
        let expected = std::str::from_utf8(&reference.stdout)?;
        let plain = std::process::Command::new(monitor).args(["route-get", address]).output()?;
        assert!(plain.status.success());
        assert_eq!(plain.stdout, reference.stdout);
        let output = std::process::Command::new(monitor)
            .args(["route-get", address, "--json"]).output()?;
        assert!(output.status.success());
        let route: Value = serde_json::from_slice(&output.stdout)?;
        assert_eq!(route["destination"], address);
        assert_eq!(route["interface"], "lo");
        assert_eq!(route["source"], address);
        assert_eq!(route["gateway"], Value::Null);
        let report = discover_result(
            "查目的位址路由和出口介面",
            "ip_route_get",
            json!({"destination":address}),
            expected.lines().next().unwrap(),
        )?;
        assert_eq!(report["route"], route);
        assert_eq!(report["stdout"], expected);
    }
    for query in ["本機路由", "経路選択", "라우팅 경로 선택"] {
        let result = discover_result(query, "ip_route_get", json!({"destination":"127.0.0.1"}), "dev lo")?;
        assert_eq!(result["route"]["interface"], "lo");
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要有 iproute2 與回送介面的 Linux"]
fn discover_link_details() -> Result<()> {
    let mtu = std::fs::read_to_string("/sys/class/net/lo/mtu")?;
    discover(
        "查 lo 的網卡 MTU",
        "ip_link",
        json!({"interface":"lo"}),
        &format!("mtu {} ", mtu.trim()),
    )?;
    discover(
        "list network link qdisc and flags",
        "ip_link",
        json!({"interface":""}),
        "lo: <",
    )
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

#[cfg(target_os = "linux")]
#[test]
fn discover_process_threads() -> Result<()> {
    use agenticos::monitor::threads::read_page;
    use std::{collections::BTreeMap, sync::mpsc};
    let pid = std::process::id().to_string();
    let (ready, started) = mpsc::channel();
    let mut workers = Vec::new();
    for i in 0..36 {
        let name = format!("aos)\n工{i:02}");
        let (stop, stopped) = mpsc::channel::<()>();
        let ready = ready.clone();
        let worker = thread::Builder::new().name(name.clone()).spawn(move || {
            ready
                .send((unsafe { libc::gettid() } as u32, name))
                .unwrap();
            let _ = stopped.recv();
        })?;
        workers.push((stop, worker));
    }
    drop(ready);
    let mut wanted: BTreeMap<_, _> = (0..workers.len())
        .map(|_| started.recv().unwrap())
        .collect();
    let mut cursor = "0".to_owned();
    let mut pages = 0;
    loop {
        let page = read_page(&pid, &cursor)?;
        assert!(page.entries.len() <= 32 && serde_json::to_vec(&page)?.len() <= 32768);
        for task in page.entries {
            if task.name.starts_with("aos)") {
                assert_eq!(
                    wanted.remove(&task.tid).as_deref(),
                    Some(task.name.as_str())
                );
                assert!(!task.state.is_empty() && task.last_cpu.is_some());
                assert!(task.user_seconds >= 0.0 && task.system_seconds >= 0.0);
            }
        }
        pages += 1;
        let Some(next) = page.next_cursor else { break };
        assert_ne!(cursor, next);
        assert!(pages < 64);
        cursor = next;
    }
    assert!(wanted.is_empty() && pages >= 2);
    for (stop, worker) in workers {
        drop(stop);
        worker.join().unwrap();
    }
    for invalid in ["0", "../1", "-1", "2147483648"] {
        assert!(read_page(invalid, "0").is_err());
    }
    assert!(read_page(&pid, "task:0:0:2").is_err());
    for query in [
        "列出這個程序的執行緒清單與等待位置",
        "list threads and last CPU for a PID",
    ] {
        discover(
            query,
            "process_threads",
            json!({"pid":pid,"cursor":"0"}),
            "\"last_cpu\"",
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn discover_process_locations() -> Result<()> {
    let pid = std::process::id().to_string();
    for query in [
        "查這個程序的執行檔路徑和工作目錄",
        "show the current working directory and executable path for a PID",
    ] {
        discover(query, "process_locations", json!({"pid":pid}), "\"working_directory\"")?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要本版 agenticos-monitor 與可讀的 Linux procfs 記憶體統計"]
fn discover_process_memory() -> Result<()> {
    let peak = discover_result("process memory breakdown peak RSS VmHWM", "process_memory",
        json!({"pid":std::process::id().to_string()}), "\"peak_rss\"")?;
    let report: Value = serde_json::from_str(peak["stdout"].as_str().unwrap())?;
    assert!(report["kib"]["peak_rss"].is_u64() && report["kib"]["peak_virtual"].is_u64());
    for query in [
        "查詢程序記憶體分類：私有髒頁與 PSS",
        "memory breakdown including PSS and private dirty pages",
    ] {
        discover(
            query,
            "process_memory",
            json!({"pid":std::process::id().to_string()}),
            "\"pss\"",
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要本版 agenticos-monitor 與可讀的 Linux procfs 程序紀錄"]
fn discover_process_tree() -> Result<()> {
    for (query, direction) in [
        ("查這個 PID 的所有子行程", "descendants"),
        ("列出這個程序的子孫行程與父 PID", "descendants"),
        (
            "show the process tree of descendants, including children and grandchildren",
            "descendants",
        ),
        ("沿著父程序鏈追查這個 PID 的祖先", "ancestors"),
        (
            "trace the ancestors of this PID and its parent chain",
            "ancestors",
        ),
    ] {
        discover(
            query,
            "process_tree",
            json!({"pid":std::process::id().to_string(),"direction":direction,"cursor":"0"}),
            &format!("\"direction\":\"{direction}\""),
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn discover_process_deleted_files() -> Result<()> {
    let pid = std::process::id().to_string();
    for query in [
        "查詢程序已刪除但仍開啟的檔案",
        "find deleted unlinked files still held by this PID",
    ] {
        discover(
            query,
            "process_deleted_files",
            json!({"pid":pid,"cursor":"0"}),
            "\"scanned_fds\"",
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn deleted_files_reports_allocation_after_last_unlink() -> Result<()> {
    use agenticos::monitor::{descriptors, unlinked_files::read_page};
    use std::{
        collections::BTreeSet,
        fs::{self, File},
        io::Write,
        os::{fd::AsRawFd, unix::fs::MetadataExt},
    };

    let tmp = tempfile::tempdir()?;
    let misleading = tmp.path().join("ordinary (deleted)");
    let linked = File::create(&misleading)?;
    let hardlink = tmp.path().join("remaining");
    fs::hard_link(&misleading, &hardlink)?;
    fs::remove_file(&misleading)?;
    let named = File::create(&misleading)?;
    let (pipe, _writer) = std::io::pipe()?;
    let (socket, _peer) = UnixStream::pair()?;
    let _padding: Vec<_> = (0..140)
        .map(|_| named.try_clone())
        .collect::<std::io::Result<_>>()?;
    let dir = tmp.path().join("a".repeat(180));
    fs::create_dir(&dir)?;
    let path = dir.join("b".repeat(120));
    let mut removed = File::create(&path)?;
    removed.write_all(b"held")?;
    removed.set_len(32 << 20)?;
    removed.sync_all()?;
    fs::remove_file(&path)?;
    let copies: Vec<_> = (0..35)
        .map(|_| removed.try_clone())
        .collect::<std::io::Result<_>>()?;
    let expected: BTreeSet<_> = copies
        .iter()
        .chain([&removed])
        .map(|f| f.as_raw_fd() as u32)
        .collect();
    let exclude = [
        linked.as_raw_fd(),
        named.as_raw_fd(),
        pipe.as_raw_fd(),
        socket.as_raw_fd(),
    ];
    let meta = removed.metadata()?;
    assert!(meta.blocks() * 512 < meta.size() && meta.nlink() == 0);
    let pid = std::process::id().to_string();
    let mut seen = BTreeSet::new();
    let mut cursor = String::from("0");
    let mut pages = 0;
    loop {
        let page = read_page(&pid, &cursor)?;
        pages += 1;
        assert!(
            page.scanned_fds <= 128
                && page.entries.len() <= 16
                && serde_json::to_vec(&page)?.len() < 32768
        );
        for row in page.entries {
            assert!(!exclude.contains(&(row.fd as i32)));
            if expected.contains(&row.fd) {
                assert!(seen.insert(row.fd));
                assert_eq!(row.inode, meta.ino().to_string());
                assert_eq!(row.size_bytes, meta.size());
                assert_eq!(row.allocated_bytes, Some(meta.blocks() * 512));
                assert_eq!(
                    row.device,
                    format!(
                        "{}:{}",
                        rustix::fs::major(meta.dev()),
                        rustix::fs::minor(meta.dev())
                    )
                );
                assert!(
                    row.truncated
                        && row
                            .target
                            .as_deref()
                            .is_some_and(|s| s.contains(&"a".repeat(160)))
                );
            }
        }
        let Some(next) = page.next_cursor else { break };
        assert!(pages < 128 && next != cursor);
        assert!(descriptors::read_page(&pid, &next).is_err());
        assert!(read_page(&pid, next.strip_prefix("unlinked:").unwrap()).is_err());
        cursor = next;
    }
    assert_eq!(seen, expected);
    assert!(pages >= 4);
    assert!(read_page("../", "0").is_err());
    assert!(read_page("2147483647", "0").is_err());
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux 的 /proc/diskstats 與 agenticos-monitor"]
fn discover_disk_latency() -> Result<()> {
    let table = std::fs::read_to_string("/proc/diskstats")?;
    let device = table
        .lines()
        .find_map(|row| row.split_ascii_whitespace().nth(2))
        .expect("需有可見的 Linux 區塊裝置");
    for query in [
        "查這個裝置的磁碟延遲、忙碌率與平均佇列深度",
        "check read and write await and queue depth of a block device",
    ] {
        discover(
            query,
            "disk_latency",
            json!({"device":device}),
            "\"read_await_ms\"",
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux 與已安裝的 agenticos-monitor"]
fn discover_top_io_processes() -> Result<()> {
    for query in [
        "哪個程序正在讀寫磁碟？",
        "磁碟讀寫排行",
        "busiest storage readers and writers",
        "which process is using the most disk I/O right now",
        "プロセス別ディスクI/O",
        "프로세스 디스크 I/O 순위",
        "iotop",
        "top-io",
    ] {
        discover(
            query,
            "top_io_processes",
            json!({}),
            "\"compared_processes\":",
        )?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要區塊檔案系統的測試目錄與已建置的 monitor"]
fn rank_live_storage_io() -> Result<()> {
    use std::{
        io::{Read, Seek, Write},
        process::{Command, Stdio},
        time::Instant,
    };
    let mut scratch = tempfile::tempfile_in(std::env::var("AGENTICOS_TEST_IO_DIR")?)?;
    let mut monitor = Command::new(env!("CARGO_BIN_EXE_agenticos-monitor"))
        .args(["top-io", "--json"])
        .stdout(Stdio::piped())
        .spawn()?;
    let until = Instant::now() + Duration::from_secs(12);
    let mut bytes = vec![0x33; 1024 * 1024];
    while monitor.try_wait()?.is_none() {
        if Instant::now() >= until {
            monitor.kill()?;
            monitor.wait()?;
            anyhow::bail!("程序 I/O 取樣逾時");
        }
        scratch.rewind()?;
        scratch.write_all(&bytes)?;
        scratch.sync_data()?;
        rustix::fs::fadvise(&scratch, 0, None, rustix::fs::Advice::DontNeed)?;
        scratch.rewind()?;
        scratch.read_exact(&mut bytes)?;
        thread::sleep(Duration::from_millis(80));
    }
    let output = monitor.wait_with_output()?;
    ensure!(output.status.success());
    let report: Value = serde_json::from_slice(&output.stdout)?;
    let me = std::process::id();
    let rows = report["processes"].as_array().unwrap();
    let row = rows
        .iter()
        .find(|r| r["pid"] == me)
        .expect("排行應包含執行儲存讀寫的測試程序");
    let elapsed = row["elapsed_seconds"].as_f64().unwrap();
    for (delta, rate) in [
        ("read_bytes", "read_bytes_per_sec"),
        ("write_bytes", "write_bytes_per_sec"),
    ] {
        let n = row[delta].as_u64().unwrap();
        assert!(n >= 1024 * 1024, "{row}");
        assert!((row[rate].as_f64().unwrap() * elapsed - n as f64).abs() < 0.01);
    }
    println!("{row}");
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux 的 vmstat 核心計數與 agenticos-monitor"]
fn discover_memory_reclaim() -> Result<()> {
    for q in [
        "配置停滯和直接回收的速率",
        "背景回收與直接掃描頁數",
        "compare kswapd and direct page reclaim",
        "pgscan_direct and allocstall",
        "memory-reclaim",
    ] {
        discover(q, "memory_reclaim", json!({}), "\"pgsteal_direct\"")?;
    }
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
#[ignore = "需要 Linux 的交換裝置清單與 agenticos-monitor"]
fn discover_swap_status() -> Result<()> {
    for query in [
        "查交換讀入速率和 zram 占用 RAM",
        "zram compression ratio",
        "swap-status",
    ] {
        discover(
            query,
            "swap_status",
            json!({"mode":"snapshot","cursor":"0"}),
            "\"used_bytes\"",
        )?;
    }
    Ok(())
}
