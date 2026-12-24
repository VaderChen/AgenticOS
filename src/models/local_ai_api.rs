//! 以獨立憑證提供本機推論服務的相容 API。
pub(crate) mod load;
pub mod tokens;
use crate::{network::firewall, process::bounded_output, models::provider::LOCAL_BASE};
use anyhow::{Context, Result, bail, ensure};
use bytes::Bytes;
use futures_util::stream;
use http_body_util::{BodyExt, Full, Limited, StreamBody, combinators::UnsyncBoxBody};
use hyper::{
    Method, Request, Response, StatusCode,
    body::{Frame, Incoming},
    header::{AUTHORIZATION, CACHE_CONTROL, CONTENT_TYPE, HeaderValue, WWW_AUTHENTICATE},
    server::conn::http1,
    service::service_fn,
};
use hyper_util::rt::{TokioIo, TokioTimer};
use rand::{RngCore, rngs::OsRng};
use serde_json::{Value, json};
use std::{
    convert::Infallible,
    ffi::CStr,
    fs::{self, OpenOptions},
    io::{Read, Write},
    net::{Ipv4Addr, SocketAddr},
    os::{
        fd::AsRawFd,
        unix::fs::{MetadataExt, OpenOptionsExt, PermissionsExt},
    },
    path::Path,
    process::Command,
    sync::Arc,
    time::{Duration, Instant},
};
use subtle::ConstantTimeEq;
use tokio::{net::TcpListener, sync::Semaphore, time::timeout};
use zeroize::Zeroizing;

const SERVICE: &str = "agenticos-local-ai-api";
const ENGINE: &str = "agenticos-local-ai";
const RUNLEVEL: &str = "/etc/runlevels/default/agenticos-local-ai-api";
const SERVICE_FILE: &str = "/etc/init.d/agenticos-local-ai-api";
const ENGINE_KEY: &str = "/var/lib/agenticos-local-ai/api-key";
const EXTERNAL_KEY: &str = "/var/lib/agenticos-local-ai/external-api-key";
const REQUEST_LIMIT: usize = 4 * 1024 * 1024;
const GENERATION_TIMEOUT: Duration = Duration::from_secs(30 * 60);
pub(crate) const BIND: SocketAddr =
    SocketAddr::new(std::net::IpAddr::V4(Ipv4Addr::UNSPECIFIED), 17866);
pub(crate) const PROCESS_NAME: &str = "agenticos-aiapi";
const USAGE: &str = "用法  agenticos --local-ai-api status|on|off|key";

type Body = UnsyncBoxBody<Bytes, reqwest::Error>;

pub(crate) fn enabled() -> bool {
    Path::new(RUNLEVEL).is_symlink()
}

fn read_key(path: &str) -> Result<Zeroizing<String>> {
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_NOFOLLOW)
        .open(path)?;
    let mut key = Zeroizing::new(String::new());
    file.take(128).read_to_string(&mut key)?;
    let length = key.trim_end().len();
    key.truncate(length);
    ensure!(
        key.len() == 64 && key.bytes().all(|byte| byte.is_ascii_hexdigit()),
        "本地 AI API 金鑰格式無效"
    );
    Ok(key)
}

pub(crate) fn engine_key() -> Result<Zeroizing<String>> {
    read_key(ENGINE_KEY)
}

fn create_key() -> Result<()> {
    let path = Path::new(EXTERNAL_KEY);
    if path.exists() {
        read_key(EXTERNAL_KEY)?;
        return Ok(());
    }
    let group = fs::metadata(ENGINE_KEY)?.gid();
    let mut key = Zeroizing::new([0_u8; 32]);
    OsRng
        .try_fill_bytes(&mut *key)
        .map_err(|_| anyhow::anyhow!("無法取得系統亂數"))?;
    let mut file = tempfile::NamedTempFile::new_in(path.parent().unwrap())?;
    ensure!(
        unsafe { libc::fchown(file.as_file().as_raw_fd(), 0, group) } == 0,
        "無法設定本地 AI API 金鑰的群組"
    );
    file.as_file()
        .set_permissions(fs::Permissions::from_mode(0o640))?;
    for byte in key.iter() {
        write!(file, "{byte:02x}")?;
    }
    writeln!(file)?;
    file.as_file().sync_all()?;
    file.persist_noclobber(path)?;
    Ok(())
}

fn openrc(command: &str, args: &[&str]) -> Result<()> {
    let mut cmd = Command::new(command);
    let deadline = Instant::now() + Duration::from_secs(12);
    let (status, _) = bounded_output(cmd.args(args), b"", None, 32 * 1024, Some(deadline))?;
    ensure!(status.success(), "{command} {} 執行失敗", args.join(" "));
    Ok(())
}

fn engine_ready() -> bool {
    Path::new(SERVICE_FILE).is_file()
        && engine_key().is_ok()
        && openrc("/sbin/rc-service", &[ENGINE, "status"]).is_ok()
}

fn wait_for_listener(expected: bool) -> Result<()> {
    for _ in 0..40 {
        if firewall::local_ai_api_listening()? == expected {
            return Ok(());
        }
        std::thread::sleep(Duration::from_millis(50));
    }
    bail!("本地 AI 對外 API 未進入預期的監聽狀態");
}

fn set_enabled(on: bool) -> Result<()> {
    let lock = OpenOptions::new()
        .write(true)
        .create(true)
        .truncate(false)
        .mode(0o600)
        .custom_flags(libc::O_NOFOLLOW)
        .open("/run/agenticos-local-ai-api.lock")?;
    ensure!(
        unsafe { libc::flock(lock.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) } == 0,
        "另一項本地 AI API 設定正在執行"
    );
    if !on {
        if enabled() {
            openrc("/sbin/rc-update", &["del", SERVICE, "default"])?;
        }
        let stop = openrc("/sbin/rc-service", &[SERVICE, "stop"]);
        if let Err(error) = wait_for_listener(false) {
            return stop.and(Err(error));
        }
        return firewall::restore();
    }
    ensure!(engine_ready(), "請先安裝並啟動本地 AI");
    create_key()?;
    if !enabled() {
        openrc("/sbin/rc-update", &["add", SERVICE, "default"])?;
    }
    let result = openrc("/sbin/rc-service", &[SERVICE, "start"])
        .and_then(|()| wait_for_listener(true))
        .and_then(|()| firewall::restore());
    if result.is_err() {
        let unregister = openrc("/sbin/rc-update", &["del", SERVICE, "default"]);
        let stop = openrc("/sbin/rc-service", &[SERVICE, "stop"]);
        if unregister.is_err() || stop.is_err() {
            eprintln!("無法完整復原本地 AI 對外 API 的啟動設定");
        }
    }
    result
}

fn display_address() -> Option<Ipv4Addr> {
    let routes = fs::read_to_string("/proc/net/route").unwrap_or_default();
    let preferred = routes.lines().skip(1).find_map(|line| {
        let mut fields = line.split_whitespace();
        let name = fields.next()?;
        (fields.next()? == "00000000").then_some(name)
    });
    let mut list = std::ptr::null_mut();
    if unsafe { libc::getifaddrs(&mut list) } != 0 {
        return None;
    }
    let mut address = None;
    let mut ptr = list;
    while let Some(interface) = unsafe { ptr.as_ref() } {
        ptr = interface.ifa_next;
        if interface.ifa_flags & libc::IFF_UP as u32 == 0
            || interface.ifa_addr.is_null()
            || i32::from(unsafe { (*interface.ifa_addr).sa_family }) != libc::AF_INET
        {
            continue;
        }
        let ip = unsafe {
            (*interface.ifa_addr.cast::<libc::sockaddr_in>())
                .sin_addr
                .s_addr
        };
        let ip = Ipv4Addr::from(ip.to_ne_bytes());
        if ip.is_loopback() || ip.is_unspecified() || ip.is_link_local() {
            continue;
        }
        if !interface.ifa_name.is_null()
            && preferred.is_some_and(|name| {
                unsafe { CStr::from_ptr(interface.ifa_name) }.to_bytes() == name.as_bytes()
            })
        {
            address = Some(ip);
            break;
        }
        address.get_or_insert(ip);
    }
    unsafe { libc::freeifaddrs(list) };
    address
}

fn status(ui: bool) -> Result<()> {
    let on = enabled();
    let ready = engine_ready();
    let listening = on && firewall::local_ai_api_listening()?;
    let url = display_address().map(|ip| format!("http://{ip}:{}/v1", BIND.port()));
    if ui {
        println!(
            "S\t{}\t{}\t{}\t{}",
            u8::from(ready),
            u8::from(on),
            u8::from(listening),
            url.as_deref().unwrap_or("")
        );
        if listening && let Some(load) = load::read() {
            println!(
                "L\t{}\t{}\t{}\t{}\t{}\t{}\t{}",
                u8::from(load.busy),
                load.completed,
                load.failed,
                load.cancelled,
                load.busy_rejections,
                load.last_duration_ms
                    .map_or_else(|| "-".into(), |n| n.to_string()),
                load.last_http_status
                    .map_or_else(|| "-".into(), |n| n.to_string()),
            );
        }
    } else {
        println!(
            "對外 API：{}　監聽：{}　模型服務：{}",
            if on { "開啟" } else { "關閉" },
            if listening { "執行中" } else { "未執行" },
            if ready { "可用" } else { "未就緒" }
        );
        if let Some(url) = url {
            println!("{url}");
        }
    }
    Ok(())
}

pub fn cli(args: Vec<String>) -> Result<()> {
    let args: Vec<_> = args.iter().map(String::as_str).collect();
    match args.as_slice() {
        ["--help"] | [] => return Ok(println!("{USAGE}")),
        ["serve"] => return serve(),
        _ => (),
    }
    ensure!(
        unsafe { libc::geteuid() } == 0,
        "請以系統管理員身分管理本地 AI 對外 API"
    );
    let ui = args.last() == Some(&"--ui");
    match args.as_slice() {
        ["status"] | ["status", "--ui"] => status(ui),
        ["on" | "off"] | ["on" | "off", "--ui"] => {
            let result = set_enabled(args[0] == "on");
            let current = status(ui);
            result.and(current)
        }
        ["key"] | ["key", "--ui"] => {
            ensure!(enabled(), "請先開啟本地 AI 對外 API");
            let key = read_key(EXTERNAL_KEY)?;
            println!("{}{key}", if ui { "K\t" } else { "" }, key = key.as_str());
            Ok(())
        }
        _ => bail!("{USAGE}"),
    }
}

struct Gateway {
    key: Zeroizing<String>,
    upstream: &'static str,
    engine_key: &'static str,
    client: reqwest::Client,
    generation: Arc<load::Meter>,
    tokenizer: Semaphore,
}

fn error(status: StatusCode, message: &str, kind: &str) -> Response<Body> {
    json_response(status, json!({"error": {"message": message, "type": kind}}))
}

fn json_response(status: StatusCode, value: Value) -> Response<Body> {
    let body = Full::new(Bytes::from(value.to_string()));
    let mut response = Response::new(body.map_err(|never| match never {}).boxed_unsync());
    *response.status_mut() = status;
    response
        .headers_mut()
        .insert(CONTENT_TYPE, HeaderValue::from_static("application/json"));
    response
        .headers_mut()
        .insert(CACHE_CONTROL, HeaderValue::from_static("no-store"));
    if status == StatusCode::UNAUTHORIZED {
        response
            .headers_mut()
            .insert(WWW_AUTHENTICATE, HeaderValue::from_static("Bearer"));
    }
    response
}

// 只信任 TCP 對端。反向代理、跨站網頁與非本機 Host 仍須憑證。
fn authorized<B>(request: &Request<B>, peer: SocketAddr, key: &str) -> bool {
    let headers = request.headers();
    let local = peer.ip().to_canonical().is_loopback()
        && matches!(peer.ip().to_canonical(), std::net::IpAddr::V6(_) | std::net::IpAddr::V4(Ipv4Addr::LOCALHOST));
    if local && !headers.contains_key(AUTHORIZATION)
        && !headers.keys().any(|k| k == "forwarded" || k.as_str().starts_with("x-forwarded-") || k == "x-real-ip")
        && let Some(host) = headers.get("host").and_then(|h| h.to_str().ok())
        && let Ok(authority) = host.parse::<hyper::http::uri::Authority>()
        && matches!(authority.host().to_ascii_lowercase().as_str(), "127.0.0.1" | "localhost" | "[::1]")
        && !host.contains('@')
        && headers.get("origin").is_none_or(|origin| {
            origin == format!("http://{host}").as_str() || origin == format!("https://{host}").as_str()
        })
    {
        return true;
    }
    let Some((scheme, token)) = request
        .headers()
        .get(AUTHORIZATION)
        .and_then(|value| value.to_str().ok())
        .and_then(|value| value.split_once(' '))
    else {
        return false;
    };
    scheme.eq_ignore_ascii_case("bearer") && bool::from(token.as_bytes().ct_eq(key.as_bytes()))
}

fn inline_media(value: &Value) -> bool {
    match value {
        Value::Object(fields) => {
            let inline = match fields.get("type").and_then(Value::as_str) {
                Some("image_url" | "input_image") => fields
                    .get("image_url")
                    .and_then(|image| image.as_str().or_else(|| image.get("url")?.as_str()))
                    .is_some_and(|data| data.starts_with("data:image/")),
                Some(kind @ ("input_audio" | "input_video" | "video_url")) => fields
                    .get(kind)
                    .and_then(|media| media.get("data").or_else(|| media.get("url")))
                    .and_then(Value::as_str)
                    .is_some_and(|data| {
                        data.starts_with("data:audio/")
                            || data.starts_with("data:video/")
                            || (!data.is_empty()
                                && !data.starts_with("http")
                                && data.bytes().all(|byte| {
                                    byte.is_ascii_alphanumeric() || b"+/=".contains(&byte)
                                }))
                    }),
                _ => true,
            };
            inline && fields.values().all(inline_media)
        }
        Value::Array(items) => items.iter().all(inline_media),
        _ => true,
    }
}

async fn proxy(request: Request<Incoming>, gateway: Arc<Gateway>, peer: SocketAddr) -> Response<Body> {
    if !enabled() {
        return error(
            StatusCode::SERVICE_UNAVAILABLE,
            "The external API is disabled.",
            "server_error",
        );
    }
    if !authorized(&request, peer, &gateway.key) {
        return error(
            StatusCode::UNAUTHORIZED,
            "A valid API key is required.",
            "authentication_error",
        );
    }
    if request.method() == Method::GET && request.uri().path() == "/v1/metrics" {
        return json_response(StatusCode::OK, json!(gateway.generation.snapshot()));
    }
    let (path, generate) = match (request.method(), request.uri().path()) {
        (&Method::POST, "/v1/tokenize") => return tokens::handle(request, &gateway, "/tokenize").await,
        (&Method::POST, "/v1/detokenize") => return tokens::handle(request, &gateway, "/detokenize").await,
        (&Method::GET, "/v1/models") => ("/models", false),
        (&Method::POST, "/v1/chat/completions") => ("/chat/completions", true),
        (&Method::POST, "/v1/responses") => ("/responses", true),
        (&Method::POST, "/v1/completions") => ("/completions", true),
        _ => {
            return error(
                StatusCode::NOT_FOUND,
                "Unknown API endpoint.",
                "invalid_request_error",
            );
        }
    };
    if generate && !crate::models::local_ai::Feature::Chat.enabled() {
        return error(StatusCode::SERVICE_UNAVAILABLE, "Local chat is disabled.", "server_error");
    }
    let mut upstream = gateway.client.request(
        request.method().clone(),
        format!("{}{path}", gateway.upstream),
    );
    let mut generation = if generate {
        upstream = upstream.timeout(crate::models::local_ai::generation_timeout(GENERATION_TIMEOUT));
        let Some(mut permit) = gateway.generation.admit() else {
            return error(
                StatusCode::TOO_MANY_REQUESTS,
                "The model is busy. Retry after the current request finishes.",
                "rate_limit_error",
            );
        };
        let body = match timeout(
            Duration::from_secs(15),
            Limited::new(request.into_body(), REQUEST_LIMIT).collect(),
        )
        .await
        {
            Ok(Ok(body)) => body.to_bytes(),
            Ok(Err(error_value)) if error_value.is::<http_body_util::LengthLimitError>() => {
                permit.failed();
                return error(
                    StatusCode::PAYLOAD_TOO_LARGE,
                    "The request exceeds the 4 MiB limit.",
                    "invalid_request_error",
                );
            }
            _ => {
                permit.failed();
                return error(
                    StatusCode::BAD_REQUEST,
                    "Could not read the request body.",
                    "invalid_request_error",
                );
            }
        };
        let Ok(value) = serde_json::from_slice::<Value>(&body) else {
            permit.failed();
            return error(
                StatusCode::BAD_REQUEST,
                "Expected a JSON object.",
                "invalid_request_error",
            );
        };
        if !value.is_object() || !inline_media(&value) {
            permit.failed();
            return error(
                StatusCode::BAD_REQUEST,
                "Expected a JSON object with inline media data.",
                "invalid_request_error",
            );
        }
        upstream = upstream.json(&value);
        Some(permit)
    } else {
        None
    };
    let Ok(key) = read_key(gateway.engine_key) else {
        if let Some(meter) = &mut generation {
            meter.failed();
        }
        return error(
            StatusCode::SERVICE_UNAVAILABLE,
            "The local model is unavailable.",
            "server_error",
        );
    };
    let Ok(source) = upstream.bearer_auth(key.as_str()).send().await else {
        if let Some(meter) = &mut generation {
            meter.failed();
        }
        return error(
            StatusCode::SERVICE_UNAVAILABLE,
            "The local model is unavailable.",
            "server_error",
        );
    };
    let status = source.status();
    let kind = source.headers().get(CONTENT_TYPE).cloned();
    if let Some(meter) = &mut generation {
        meter.response(status.as_u16());
    }
    let stream = stream::try_unfold((source, generation), |(mut source, mut generation)| async {
        match source.chunk().await {
            Ok(Some(bytes)) => Ok(Some((Frame::data(bytes), (source, generation)))),
            Ok(None) => {
                if let Some(meter) = &mut generation {
                    meter.eof();
                }
                Ok(None)
            }
            Err(error) => {
                if let Some(meter) = &mut generation {
                    meter.failed();
                }
                Err(error)
            }
        }
    });
    let mut response = Response::new(StreamBody::new(stream).boxed_unsync());
    *response.status_mut() = status;
    if let Some(kind) = kind {
        response.headers_mut().insert(CONTENT_TYPE, kind);
    }
    response
        .headers_mut()
        .insert(CACHE_CONTROL, HeaderValue::from_static("no-store"));
    response
}

async fn listen(listener: TcpListener, gateway: Arc<Gateway>) -> Result<()> {
    let connections = Arc::new(Semaphore::new(16));
    loop {
        let (socket, peer) = listener.accept().await?;
        let Ok(connection) = connections.clone().try_acquire_owned() else {
            continue;
        };
        let gateway = gateway.clone();
        tokio::spawn(async move {
            let _connection = connection;
            let handler = service_fn(move |request| {
                let gateway = gateway.clone();
                async move { Ok::<_, Infallible>(proxy(request, gateway, peer).await) }
            });
            let request = http1::Builder::new()
                .keep_alive(false)
                .max_buf_size(32 * 1024)
                .header_read_timeout(Duration::from_secs(5))
                .timer(TokioTimer::new())
                .serve_connection(TokioIo::new(socket), handler);
            let limit = crate::models::local_ai::generation_timeout(GENERATION_TIMEOUT);
            let _ = timeout(limit + Duration::from_secs(30), request).await;
        });
    }
}

fn engine_client() -> Result<reqwest::Client> {
    Ok(reqwest::Client::builder()
        .no_proxy()
        .redirect(reqwest::redirect::Policy::none())
        .connect_timeout(Duration::from_secs(3))
        .timeout(GENERATION_TIMEOUT)
        .build()?)
}

fn serve() -> Result<()> {
    ensure!(enabled(), "本地 AI 對外 API 已關閉");
    ensure!(
        unsafe { libc::geteuid() } != 0,
        "本地 AI 對外 API 需以服務帳號執行"
    );
    let key = read_key(EXTERNAL_KEY)?;
    let name = std::ffi::CString::new(PROCESS_NAME)?;
    ensure!(
        unsafe { libc::prctl(libc::PR_SET_NAME, name.as_ptr()) } == 0,
        "無法設定本地 AI 對外 API 的程序名稱"
    );
    tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .build()?
        .block_on(async {
            let client = engine_client()?;
            let listener = TcpListener::bind(BIND)
                .await
                .context("無法啟動本地 AI 對外 API 的監聽連接埠")?;
            listen(
                listener,
                Arc::new(Gateway {
                    key,
                    upstream: LOCAL_BASE,
                    engine_key: ENGINE_KEY,
                    client,
                    generation: load::Meter::new(),
                    tokenizer: Semaphore::new(1),
                }),
            )
            .await
        })
}
