use agenticos::{
    agent::Agent,
    apps,
    models::auth::{Api, INVOKE},
    machine::data_volume,
    models::responses::read_stream,
    store::Store,
    device::voice::transcribe,
    wire::{self, Wire},
};
use anyhow::{Context, Result, ensure};
use base64::{Engine, engine::general_purpose::URL_SAFE_NO_PAD};
use chrono::Utc;
use jsonwebtoken::{Algorithm, EncodingKey, Header, encode};
use rsa::{RsaPrivateKey, pkcs1::EncodeRsaPrivateKey, traits::PublicKeyParts};
use serde_json::{Value, json};
use sha2::{Digest, Sha256};
use std::{
    collections::HashMap,
    fs,
    io::{Cursor, Seek, SeekFrom, Write},
    os::unix::{fs::PermissionsExt, net::UnixStream},
    path::Path,
    sync::{Arc, mpsc},
    thread,
    time::Duration,
};
use tempfile::tempdir;
use tiny_http::{Response, Server};
use url::{Url, form_urlencoded};

#[test]
fn aosapp_revision_lifecycle() -> Result<()> {
    let dir = tempdir()?;
    let mut store = Store::open(dir.path())?;
    store.seed(Path::new("."))?;
    let id = "studio.counter";
    let previous = store.desktop.apps[id].manifest.clone();
    assert_eq!(previous.revision, 1);
    let mut next = previous.clone();
    next.revision = 2;
    store.update(|d| {
        d.install(id, true)?;
        d.apps.get_mut(id).unwrap().invoke("up", "")?;
        d.design(next.clone())?;
        d.design(next.clone())?;
        Ok(())
    })?;
    store.seed(Path::new("."))?;
    assert!(store.update(|d| d.design(previous)).is_err());
    let mut conflict = next.clone();
    conflict.name.insert("en".into(), "Other".into());
    assert!(store.update(|d| d.design(conflict)).is_err());
    let mut incompatible = next;
    incompatible.revision = 3;
    incompatible.fields[0].kind = "list".into();
    assert!(store.update(|d| d.design(incompatible)).is_err());
    store.update(|d| d.install(id, false))?;
    drop(store);
    let mut store = Store::open(dir.path())?;
    assert!(!store.desktop.apps[id].installed);
    store.update(|d| d.install(id, true))?;
    assert_eq!(store.desktop.apps[id].values["count"].number, 1);
    assert_eq!(store.desktop.apps[id].manifest.revision, 2);
    Ok(())
}

#[test]
fn web_assets_share_snapshots_and_detach_only_changed_fields() -> Result<()> {
    let tmp = tempdir()?;
    let mut store = Store::open(tmp.path())?;
    let mut app = apps::parse(include_str!("../apps/calculator.aosapp"))?;
    let id = app.id.clone();
    let Some(apps::AppView::Web { html, script }) = &mut app.view else {
        unreachable!()
    };
    Arc::make_mut(html).push_str(&" ".repeat(128 * 1024));
    Arc::make_mut(script).push_str(&" ".repeat(128 * 1024));
    let (original_html, original_script) = (html.clone(), script.clone());
    store.update(|d| d.design(app))?;
    let path = tmp.path().join("desktop.json");
    let before = fs::read(&path)?;
    let result: Result<()> = store.update(|d| {
        let app = &mut d.apps.get_mut(&id).unwrap().manifest;
        let Some(apps::AppView::Web { html, script }) = &mut app.view else {
            unreachable!()
        };
        assert!(Arc::ptr_eq(html, &original_html) && Arc::ptr_eq(script, &original_script));
        Arc::make_mut(script).push_str("/* 取消 */");
        assert!(Arc::ptr_eq(html, &original_html) && !Arc::ptr_eq(script, &original_script));
        anyhow::bail!("取消交易")
    });
    assert!(result.is_err());
    assert_eq!(fs::read(&path)?, before);
    store.update(|d| {
        let app = &mut d.apps.get_mut(&id).unwrap().manifest;
        let Some(apps::AppView::Web { html, script }) = &mut app.view else {
            unreachable!()
        };
        assert!(Arc::ptr_eq(script, &original_script));
        Arc::make_mut(html).push_str("<!-- 更新 -->");
        assert!(!Arc::ptr_eq(html, &original_html) && Arc::ptr_eq(script, &original_script));
        Ok(())
    })?;
    drop(store);
    let disk: Value = serde_json::from_slice(&fs::read(&path)?)?;
    let view = &disk["Apps"][&id]["Manifest"]["view"];
    assert_eq!(view["html"], format!("{original_html}<!-- 更新 -->"));
    assert_eq!(view["script"], original_script.as_str());
    let reopened = Store::open(tmp.path())?;
    let app = &reopened.desktop.apps[&id].manifest;
    assert!(app.view == Some(serde_json::from_value(view.clone())?));
    Ok(())
}

#[test]
fn bundled_web_style_upgrade_preserves_installed_apps() -> Result<()> {
    let tmp = tempdir()?;
    let mut store = Store::open(tmp.path())?;
    let mut old = apps::parse(include_str!("../apps/calculator.aosapp"))?;
    let Some(apps::AppView::Web { html, .. }) = old.view.as_mut() else {
        unreachable!()
    };
    let start = html.find("<style>").unwrap() + "<style>".len();
    let end = html.find("</style>").unwrap();
    Arc::make_mut(html).replace_range(start..end, r##"
*{box-sizing:border-box}body{margin:0;background:#f7f8fa;color:#172330;font:600 18px system-ui,sans-serif}main{max-width:510px;margin:0 auto;padding:12px}output{display:block;padding:8px 12px;text-align:right;font-size:38px;font-variant-numeric:tabular-nums;overflow:hidden}section{display:grid;grid-template-columns:repeat(4,1fr);gap:6px}button{font:inherit;min-height:44px;border:1px solid #d4d9e0;background:white;color:inherit;border-radius:9px}button:focus-visible{outline:3px solid #1566b7}button:active{background:#c8dbf3}button:last-child{background:#1659ad;color:white}button[data-key="0"]{grid-column:span 2}"##);
    let id = old.id.clone();
    store.update(|d| {
        d.design(old)?;
        d.install(&id, true)
    })?;
    store.seed(Path::new("."))?;
    let package = &store.desktop.apps[&id];
    assert!(package.installed);
    assert!(package.manifest == apps::parse(include_str!("../apps/calculator.aosapp"))?);
    store.update(|d| {
        let package = d.apps.get_mut(&id).unwrap();
        if let Some(apps::AppView::Web { script, .. }) = &mut package.manifest.view {
            Arc::make_mut(script).push_str("/* 自訂 */");
        }
        Ok(())
    })?;
    let custom = store.desktop.apps[&id].manifest.clone();
    store.seed(Path::new("."))?;
    assert!(store.desktop.apps[&id].manifest == custom);
    let bundled = apps::parse(include_str!("../apps/calculator.aosapp"))?;
    assert_eq!(
        store.update(|d| d.design(bundled)).unwrap_err().to_string(),
        "package_id_in_use"
    );
    Ok(())
}

#[test]
fn bundled_conflicts_preserve_data_and_allow_desktop_startup() -> Result<()> {
    use std::os::unix::fs::MetadataExt;
    let dir = tempdir()?;
    let root = tempdir()?;
    let bundles = root.path().join("apps");
    fs::create_dir(&bundles)?;
    let mut store = Store::open(dir.path())?;
    store.seed(Path::new("."))?;
    let counter = "studio.counter";
    let notes = "studio.notebook";
    let calc = "system.calculator";
    store.update(|d| {
        d.install(counter, true)?;
        d.apps.get_mut(counter).unwrap().invoke("up", "")?;
        d.install(notes, true)?;
        d.apps.get_mut(notes).unwrap().invoke("save", "保留記事")?;
        d.apps.get_mut(calc).unwrap().native = Some("local".into());
        d.apps.remove("studio.paint");
        Ok(())
    })?;
    let mut incompatible = store.desktop.apps[notes].manifest.clone();
    incompatible.revision += 1;
    incompatible.fields[0].id = "newentries".into();
    for action in &mut incompatible.actions {
        action.target = "newentries".into();
    }
    for id in [counter, notes, calc] {
        let mut next = store.desktop.apps[id].manifest.clone();
        if id == notes {
            next = incompatible.clone();
        } else if id == calc {
            next.revision += 1;
        } else {
            next.name.insert("en".into(), "Changed".into());
        }
        fs::write(bundles.join(format!("{id}.aosapp")), serde_json::to_vec(&next)?)?;
    }
    assert_eq!(
        store.update(|d| d.design(incompatible)).unwrap_err().to_string(),
        "incompatible_app_fields"
    );
    let before = serde_json::to_value(&store.desktop.apps)?;
    drop(store);
    let mut store = Store::open(dir.path())?;
    store.seed(root.path())?;
    assert!(store.desktop.apps["studio.paint"].installed);
    let path = dir.path().join("desktop.json");
    let snapshot = fs::metadata(&path)?.ino();
    drop(store);
    let mut store = Store::open(dir.path())?;
    store.seed(root.path())?;
    assert_eq!(snapshot, fs::metadata(&path)?.ino());
    for id in [counter, notes, calc] {
        assert_eq!(before[id], serde_json::to_value(&store.desktop.apps[id])?);
    }
    Ok(())
}

#[test]
fn previous_workspace_round_trip() -> Result<()> {
    let tmp = tempdir()?;
    let dir = tmp.path();
    for name in ["desktop.json", "identity.json"] {
        fs::copy(
            Path::new("tests/fixtures/legacy").join(name),
            dir.join(name),
        )?;
    }
    let mut s = Store::open(dir)?;
    assert!(Store::open(dir).is_err());
    s.seed(Path::new("."))?;
    assert_eq!(s.desktop.language, "zh-TW");
    assert_eq!(s.desktop.voice, "en");
    assert_eq!(s.desktop.current, "2");
    assert_eq!(s.desktop.threads[0].messages[0].content, "跨版本對話");
    assert!(s.desktop.active()?.messages.is_empty());
    assert_eq!(s.desktop.observations[0].run, "old-run");
    assert_eq!(s.identity.client, "oaiapp_test");
    assert_eq!(s.identity.tokens.refresh_token, "fixture-refresh");
    assert_eq!(
        s.identity.tokens.expires_at,
        "2030-07-08T02:01:00.123456789Z"
    );
    assert_eq!(s.desktop.apps["studio.counter"].values["count"].number, 1);
    assert!(
        s.update(|d| d
            .apps
            .get_mut("studio.notebook")
            .unwrap()
            .invoke("undo", ""))
            .is_err()
    );
    s.update(|d| {
        d.install("studio.notebook", true)?;
        d.apps.get_mut("studio.counter").unwrap().invoke("up", "")?;
        Ok(())
    })?;
    s.set_identity(s.identity.clone())?;
    drop(s);
    let s = Store::open(dir)?;
    assert_eq!(s.desktop.apps["studio.counter"].values["count"].number, 2);
    assert_eq!(
        s.desktop.apps["studio.notebook"].values["entries"].list,
        ["保留原有記事"]
    );
    assert_eq!(s.identity.subject, "test-subject");
    for file in ["desktop.json", "identity.json"] {
        assert_eq!(
            fs::metadata(dir.join(file))?.permissions().mode() & 0o777,
            0o600
        );
    }
    let p = data_volume(dir)?;
    let mut f = fs::File::options().write(true).open(&p)?;
    f.seek(SeekFrom::Start(512))?;
    f.write_all(b"keep")?;
    drop(f);
    assert_eq!(&fs::read(data_volume(dir)?)?[512..516], b"keep");
    let raw = fs::read_to_string("apps/counter.aosapp")?;
    assert!(apps::parse(&raw.replacen("\"add\"", "\"shell\"", 1)).is_err());
    Ok(())
}
#[test]
#[ignore = "需先建置兩種映像並安裝 QEMU 與對應韌體"]
fn boot_previous_data_volume() -> Result<()> {
    use agenticos::machine::{Arch, Guest};
    use flate2::read::GzDecoder;
    use std::time::Instant;

    let dir = tempdir()?;
    let root = std::env::current_dir()?;
    let mut source = GzDecoder::new(fs::File::open(
        "tests/fixtures/legacy/system-volume.img.gz",
    )?);
    let mut volume = fs::File::create(dir.path().join("system-volume.img"))?;
    std::io::copy(&mut source, &mut volume)?;
    volume.sync_all()?;
    drop(volume);
    for arch in Arch::BOTH {
        let (_guest, socket) = Guest::start(&root, arch, dir.path(), true)?;
        let mut wire = Wire::new(socket)?;
        let deadline = Instant::now() + Duration::from_secs(40);
        loop {
            let frame = wire.next_frame(Some(deadline))?;
            if frame.0 == b't' {
                agenticos::agent::kernel_tools(&frame.1)?;
                assert!(
                    frame
                        .1
                        .lines()
                        .any(|line| line.starts_with("crc32\tpath\t"))
                );
                break;
            }
        }
        assert_eq!(
            wire.kernel_call("cat", "/prior/note", "")?,
            "移轉前的磁碟內容"
        );
        assert_eq!(wire.kernel_call("crc32", "/prior/note", "")?, "523fad73");
    }
    Ok(())
}
#[test]
fn interrupted_stream_and_utf8_frame_boundaries() -> Result<()> {
    for raw in [
        r#"{"type":"response.output_text.delta","delta":"partial"}"#,
        r#"{"type":"response.failed","response":{"error":{"code":"rate_limit_exceeded"}}}"#,
    ] {
        assert!(read_stream(format!("data: {raw}\n\n").as_bytes(), &mut |_| Ok(())).is_err());
    }
    let mut out = vec![0, 0xa5, 0xa5];
    wire::write_frame(&mut out, b'D', &"話".repeat(7000))?;
    let f = wire::read_frame(&mut Cursor::new(out))?;
    assert_eq!(f.0, b'D');
    assert_eq!(f.1, "話".repeat(16384 / 3));
    Ok(())
}
#[test]
fn shutdown_cancels_pending_responses() -> Result<()> {
    use agenticos::models::responses::{Model, Responses};
    use std::{
        io::{BufRead, BufReader},
        net::TcpListener,
        sync::atomic::Ordering,
    };

    for send_headers in [false, true] {
        let listener = TcpListener::bind(("127.0.0.1", 0))?;
        let base = format!("http://{}", listener.local_addr()?);
        let (arrived, received) = mpsc::channel();
        let (hold, release) = mpsc::channel::<()>();
        let server = thread::spawn(move || -> Result<()> {
            let (mut socket, _) = listener.accept()?;
            socket.set_read_timeout(Some(Duration::from_secs(5)))?;
            let mut first = String::new();
            BufReader::new(&socket).read_line(&mut first)?;
            ensure!(
                first.starts_with("POST /responses "),
                "未收到 Responses 要求"
            );
            if send_headers {
                socket.write_all(b"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\ndata: {\"type\":\"response.output_text.delta\",\"delta\":\"ok\"}\n\n")?;
                socket.flush()?;
            }
            arrived.send(())?;
            let _ = release.recv_timeout(Duration::from_secs(5));
            Ok(())
        });
        let api = Api::new()?;
        let mut model = Responses::new(api.client, &base, "fixture".into(), "test".into());
        let (streamed, chunk) = mpsc::channel();
        let (finished, result) = mpsc::channel();
        let worker = thread::spawn(move || {
            let reply = model.round(&[], &[], "en", &mut |text| {
                streamed.send(text.to_owned())?;
                Ok(())
            });
            let _ = finished.send(reply.is_err());
        });
        received.recv_timeout(Duration::from_secs(4))?;
        if send_headers {
            assert_eq!(chunk.recv_timeout(Duration::from_secs(4))?, "ok");
        }
        api.stop.store(true, Ordering::Release);
        assert!(result.recv_timeout(Duration::from_secs(2))?);
        drop(hold);
        worker.join().expect("模型執行緒中斷");
        server.join().expect("HTTP 測試服務中斷")?;
    }
    Ok(())
}
fn params(text: &[u8]) -> HashMap<String, String> {
    form_urlencoded::parse(text).into_owned().collect()
}
#[test]
fn oauth_and_responses_keep_one_workspace() -> Result<()> {
    let server = Server::http("127.0.0.1:0").map_err(|e| anyhow::anyhow!("{e}"))?;
    let base = format!("http://{}", server.server_addr());
    let issuer = base.clone();
    let key = RsaPrivateKey::new(&mut rand::rngs::OsRng, 2048)?;
    let (query_tx, query_rx) = mpsc::channel::<HashMap<String, String>>();
    let server_thread = thread::spawn(move || -> Result<()> {
        let mut rounds = 0;
        loop {
            let mut request = server
                .recv_timeout(Duration::from_secs(12))?
                .context("缺少測試 HTTP 請求")?;
            let path = request.url().to_owned();
            let mut data = String::new();
            request.as_reader().read_to_string(&mut data)?;
            let form = params(data.as_bytes());
            if path.starts_with("/v1/") {
                assert_eq!(
                    request
                        .headers()
                        .iter()
                        .find(|h| h.field.equiv("Authorization"))
                        .unwrap()
                        .value
                        .as_str(),
                    "Bearer token-2"
                );
            }
            let reply = match path.as_str() {
                "/api/accounts/oauth/token" if form["grant_type"] == "refresh_token" => {
                    assert_eq!(form["refresh_token"], "refresh-1");
                    json!({"access_token":"token-2","refresh_token":"refresh-2","expires_in":3600})
                        .to_string()
                }
                "/api/accounts/oauth/token" => {
                    let q = query_rx.recv_timeout(Duration::from_secs(5))?;
                    let digest = Sha256::digest(form["code_verifier"].as_bytes());
                    assert_eq!(q["code_challenge"], URL_SAFE_NO_PAD.encode(digest));
                    assert_eq!(form["redirect_uri"], q["redirect_uri"]);
                    assert_eq!(form["client_id"], "oaiapp_fixture");
                    let mut header = Header::new(Algorithm::RS256);
                    header.kid = Some("fixture".into());
                    let now = Utc::now().timestamp();
                    let claims = json!({
                        "iss": issuer, "aud": "oaiapp_fixture", "sub": "test", "iat": now,
                        "exp": now + 180, "nonce": q["nonce"], "email": "fixture@example.invalid"
                    });
                    let signing_key = EncodingKey::from_rsa_der(key.to_pkcs1_der()?.as_bytes());
                    let jwt = encode(&header, &claims, &signing_key)?;
                    json!({
                        "id_token": jwt, "access_token": "token-1", "refresh_token": "refresh-1",
                        "expires_in": 10, "scope": INVOKE
                    })
                    .to_string()
                }
                "/.well-known/jwks.json" => json!({"keys":[{
                    "kty": "RSA", "kid": "fixture", "alg": "RS256", "use": "sig",
                    "n": URL_SAFE_NO_PAD.encode(key.n().to_bytes_be()),
                    "e": URL_SAFE_NO_PAD.encode(key.e().to_bytes_be())
                }]})
                .to_string(),
                "/v1/models" => {
                    json!({"models":[{"slug":"private"},{"slug":"eligible","visibility":"list"}]})
                        .to_string()
                }
                "/v1/responses" => {
                    let body: Value = serde_json::from_str(&data)?;
                    assert_eq!(body["store"], false);
                    assert_eq!(body["stream"], true);
                    assert_eq!(body["model"], "eligible");
                    assert_eq!(body["tools"][0]["name"], "desktop");
                    rounds += 1;
                    let locale = if rounds < 3 { "en" } else { "zh-TW" };
                    assert!(
                        body["instructions"]
                            .as_str()
                            .unwrap()
                            .contains(&format!("The current system locale is {locale}."))
                    );
                    let input = body["input"].as_array().unwrap();
                    let call = |id: &str, arguments: &str| {
                        json!({
                            "type":"function_call", "namespace":"desktop", "name":"set_language",
                            "arguments":arguments, "call_id":id
                        })
                    };
                    let (prefix, items) = match rounds {
                        1 => (
                            "",
                            json!([
                                call("discarded", r#"{"language":"ja"}"#),
                                call("truncated", r#"{"language":"#),
                            ]),
                        ),
                        2 => {
                            assert!(input.iter().all(|item| item["type"] != "function_call"));
                            let correction = input.last().unwrap();
                            assert_eq!(correction["role"], "developer");
                            assert!(
                                correction["content"]
                                    .as_str()
                                    .unwrap()
                                    .contains("No calls in the rejected batch")
                            );
                            let change = call("dup", r#"{"language":"zh-TW"}"#);
                            ("", json!([change, change]))
                        }
                        3 | 4 => {
                            for kind in ["function_call", "function_call_output"] {
                                assert_eq!(
                                    input.iter().filter(|item| item["type"] == kind).count(),
                                    1
                                );
                            }
                            assert_eq!(input.last().unwrap()["type"], "function_call_output");
                            assert!(input.iter().all(|item| item["role"] != "developer"));
                            if rounds == 3 {
                                request.respond(Response::empty(503))?;
                                continue;
                            }
                            (
                                "data: {\"type\":\"response.output_text.delta\",\"delta\":\"完成\"}\n\n",
                                json!([]),
                            )
                        }
                        _ => anyhow::bail!("多出未預期的模型回合"),
                    };
                    let done = json!({"type":"response.completed","response":{"output":items}});
                    format!("{prefix}data: {done}\n\n")
                }
                "/.well-known/openid-configuration" => {
                    json!({"revocation_endpoint":format!("{issuer}/revoke")}).to_string()
                }
                "/revoke" => {
                    assert_eq!(form["token"], "refresh-2");
                    assert_eq!(rounds, 4);
                    request.respond(Response::from_string(""))?;
                    break;
                }
                p => anyhow::bail!("未知的測試路徑 {p}"),
            };
            request.respond(Response::from_string(reply))?;
        }
        Ok(())
    });
    let dir = tempdir()?;
    let mut store = Store::open(dir.path())?;
    let current = store.desktop.current.clone();
    let host = store.identity.host.clone();
    let mut api = Api::new()?;
    api.issuer = base.clone();
    api.resource = format!("{base}/v1");
    let (callback_tx, callback_rx) = mpsc::channel();
    api.login(&mut store, |link| {
        let url = Url::parse(link)?;
        let q = params(url.query().unwrap().as_bytes());
        assert_eq!(q["client_id"], "dynamic_agent_client");
        assert_eq!(q["ext_agent_host_id"], host);
        query_tx.send(q.clone())?;
        thread::spawn(move || {
            let res = (|| -> Result<()> {
                for (state, status) in [("wrong", 400), (q["state"].as_str(), 200)] {
                    let mut redirect = Url::parse(&q["redirect_uri"])?;
                    redirect.query_pairs_mut().extend_pairs([
                        ("code", "code"),
                        ("client_id", "oaiapp_fixture"),
                        ("state", state),
                    ]);
                    ensure!(
                        reqwest::blocking::get(redirect)?.status().as_u16() == status,
                        "callback 狀態不符"
                    );
                }
                Ok(())
            })();
            let _ = callback_tx.send(res);
        });
        Ok(())
    })?;
    callback_rx.recv_timeout(Duration::from_secs(5))??;
    let mut model = api.model(&mut store)?;
    let (port, _guest) = UnixStream::pair()?;
    let mut wire = Wire::new(port)?;
    assert_eq!(
        Agent::new(&mut store, &mut wire, &Value::Null, &[]).answer(
            &mut model,
            vec![json!({"role":"user","content":"請切換語言"})]
        )?,
        "完成"
    );
    assert_eq!(store.desktop.language, "zh-TW");
    assert_eq!(store.desktop.observations.len(), 1);
    api.logout(&mut store)?;
    server_thread.join().expect("HTTP 測試服務中斷")?;
    assert!(store.identity.tokens.access_token.is_empty());
    assert_eq!(store.desktop.current, current);
    assert_eq!(store.desktop.threads.len(), 1);
    Ok(())
}
#[test]
#[ignore = "需先建置語音輔助程式、模型及中英文樣本"]
fn native_bilingual_speech() -> Result<()> {
    for (lang, file, expected) in [
        ("en", "en", "open a new conversation"),
        ("zh-TW", "zh", "請打開新的對話"),
    ] {
        let pcm = fs::read(format!("build/voice-{file}.pcm"))?;
        let out = transcribe(Path::new("."), lang, &pcm, &Default::default())?;
        assert_eq!(out, expected, "{lang}");
        println!("{lang} {out}");
    }
    Ok(())
}

#[test]
fn multi_frame_reply_preserves_unicode_and_tail() -> Result<()> {
    let (writer, mut reader) = UnixStream::pair()?;
    let mut wire = Wire::new(writer)?;
    let expected = format!("{}最後一行", "繁中 Markdown $x^2$\n".repeat(2000));
    let message = expected.clone();
    let sender = thread::spawn(move || wire.send_text(b'_', b')', &message));
    let mut received = String::new();
    while received.len() < expected.len() {
        let frame = wire::read_frame(&mut reader)?;
        assert_eq!(frame.0, if received.is_empty() { b'_' } else { b')' });
        received += &frame.1;
    }
    sender.join().expect("傳送執行緒應正常完成")?;
    assert_eq!(received, expected);
    Ok(())
}

#[cfg(target_os = "linux")]
#[test]
fn microphone_cues_surround_capture_once() -> Result<()> {
    use agenticos::device::voice::{Microphone, Voice};
    use std::sync::{Arc, atomic::AtomicBool};
    let root = tempdir()?;
    let dir = root.path().join("voice");
    fs::create_dir_all(dir.join("en/am"))?;
    fs::write(dir.join("en/am/final.mdl"), [])?;
    fs::write(
        dir.join("listen.wav"),
        include_bytes!("../assets/voice/listen.wav"),
    )?;
    fs::write(
        dir.join("done.wav"),
        include_bytes!("../assets/voice/done.wav"),
    )?;
    for (name, script) in [
        (
            "play",
            "cat > current.wav\nif cmp -s current.wav listen.wav; then echo start; elif cmp -s current.wav done.wav; then echo end; else exit 1; fi >> events",
        ),
        (
            "capture",
            "echo open >> events\ntrap 'echo close >> events; exit 0' INT TERM\nprintf '\\000\\000'\nif [ -f auto ]; then sleep 0.4; echo close >> events; else while :; do sleep 0.05; done; fi",
        ),
        ("decode", "cat >/dev/null; echo '{\"text\":\"test\"}'"),
    ] {
        let path = dir.join(name);
        fs::write(
            &path,
            format!("#!/bin/sh\ncd \"$(dirname \"$0\")\" || exit 1\n{script}\n"),
        )?;
        fs::set_permissions(path, fs::Permissions::from_mode(0o755))?;
    }
    let mut voice = Voice::new(root.path(), Arc::new(AtomicBool::new(false)));
    assert!(!dir.join("events").exists());
    voice.start("en")?;
    assert_eq!(voice.stop()?, "test");
    voice.cancel();
    voice.start("en")?;
    voice.cancel();
    fs::write(dir.join("auto"), [])?;
    voice.start("en")?;
    for _ in 0..50 {
        if voice.speech_ended() {
            break;
        }
        thread::sleep(Duration::from_millis(25));
    }
    assert!(voice.speech_ended());
    assert_eq!(voice.stop()?, "test");
    assert_eq!(
        fs::read_to_string(dir.join("events"))?,
        "start\nopen\nclose\nend\n".repeat(3)
    );
    Ok(())
}
