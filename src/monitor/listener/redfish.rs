use super::{
    Access, Profile, password_hash, secret,
    sensors::{temperatures, text},
};
use anyhow::{Context, Result};
use base64::{Engine, engine::general_purpose::STANDARD};
use bytes::Bytes;
use http_body_util::{BodyExt, Full, Limited};
use hyper::{
    Method, Request, Response, StatusCode, body::Incoming, server::conn::http1, service::service_fn,
};
use hyper_util::rt::{TokioIo, TokioTimer};
use rustls::{
    ServerConfig,
    pki_types::{CertificateDer, PrivateKeyDer, pem::PemObject},
};
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
    collections::HashMap,
    convert::Infallible,
    net::SocketAddr,
    path::Path,
    process::{Command, Stdio},
    sync::{
        Arc, Mutex,
        atomic::{AtomicBool, Ordering},
    },
    time::{Duration, Instant},
};
use subtle::ConstantTimeEq;
use tokio::{
    net::{TcpListener, TcpStream},
    task::JoinSet,
    time::{sleep, timeout},
};
use tokio_rustls::TlsAcceptor;
use zeroize::Zeroizing;

const ROOT: &str = "/redfish/v1/";
const SYSTEMS: &str = "/redfish/v1/Systems";
const SYSTEM: &str = "/redfish/v1/Systems/Local";
const CHASSIS: &str = "/redfish/v1/Chassis";
const ENCLOSURE: &str = "/redfish/v1/Chassis/Local";
const SENSORS: &str = "/redfish/v1/Chassis/Local/Sensors";
const MANAGERS: &str = "/redfish/v1/Managers";
const MANAGER: &str = "/redfish/v1/Managers/AgenticOS";
const SERVICE: &str = "/redfish/v1/SessionService";
const SESSIONS: &str = "/redfish/v1/SessionService/Sessions";
const RESET: &str = "/redfish/v1/Systems/Local/Actions/ComputerSystem.Reset";
type Reply = Response<Full<Bytes>>;

pub(super) fn tls(cert: &str, key: &str) -> Result<ServerConfig> {
    let chain = CertificateDer::pem_slice_iter(cert.as_bytes()).collect::<Result<Vec<_>, _>>()?;
    let key = PrivateKeyDer::from_pem_slice(key.as_bytes()).context("無法讀取 HTTPS 私鑰")?;
    Ok(
        ServerConfig::builder_with_provider(Arc::new(rustls::crypto::ring::default_provider()))
            .with_safe_default_protocol_versions()?
            .with_no_client_auth()
            .with_single_cert(chain, key)?,
    )
}

struct State {
    username: String,
    hash: [u8; 32],
    power: bool,
    resetting: AtomicBool,
    sessions: Mutex<HashMap<String, Session>>,
}

struct Session {
    id: String,
    deadline: Instant,
}

pub(super) async fn open(
    address: SocketAddr,
    profile: Profile,
) -> Result<impl Future<Output = Result<()>> + Send> {
    let Access::Redfish {
        hash,
        cert,
        key,
        power,
    } = &profile.access
    else {
        unreachable!()
    };
    let tls = TlsAcceptor::from(Arc::new(tls(cert, key)?));
    let state = Arc::new(State {
        username: profile.username.clone(),
        hash: *hash,
        power: *power,
        resetting: AtomicBool::new(false),
        sessions: Mutex::new(HashMap::new()),
    });
    let listener = TcpListener::bind(address).await?;
    Ok(serve(listener, profile, state, tls))
}

async fn serve(
    listener: TcpListener,
    profile: Profile,
    state: Arc<State>,
    tls: TlsAcceptor,
) -> Result<()> {
    let mut clients = JoinSet::new();
    loop {
        let (stream, peer) = listener.accept().await?;
        while clients.try_join_next().is_some() {}
        if profile.permits(peer) && clients.len() < 24 {
            clients.spawn(connection(stream, tls.clone(), state.clone()));
        }
    }
}

async fn connection(stream: TcpStream, tls: TlsAcceptor, state: Arc<State>) {
    let Ok(Ok(stream)) = timeout(Duration::from_secs(4), tls.accept(stream)).await else {
        return;
    };
    let server = http1::Builder::new()
        .keep_alive(false)
        .timer(TokioTimer::new())
        .header_read_timeout(Duration::from_secs(4))
        .max_buf_size(8192)
        .serve_connection(
            TokioIo::new(stream),
            service_fn(move |request| handle(request, state.clone())),
        );
    let _ = timeout(Duration::from_secs(12), server).await;
}

fn reply(status: StatusCode, data: Value) -> Reply {
    Response::builder()
        .status(status)
        .header("Content-Type", "application/json")
        .header("OData-Version", "4.0")
        .header("Cache-Control", "no-store")
        .body(Full::new(Bytes::from(data.to_string())))
        .expect("static HTTP headers")
}

fn error(status: StatusCode, description: &str) -> Reply {
    reply(
        status,
        json!({"error":{"code":format!("Base.1.16.0.{}",match status {
        StatusCode::UNAUTHORIZED => "NoValidSession", StatusCode::NOT_FOUND => "ResourceMissingAtURI",
        StatusCode::METHOD_NOT_ALLOWED => "OperationNotAllowed", _ => "GeneralError",
    }),"message":description}}),
    )
}

fn unauthorized() -> Reply {
    let mut result = error(
        StatusCode::UNAUTHORIZED,
        "請使用管理帳號或建立 Redfish 工作階段",
    );
    result.headers_mut().insert(
        "WWW-Authenticate",
        hyper::header::HeaderValue::from_static("Basic realm=\"AgenticOS Redfish\""),
    );
    result
}

async fn body<T: serde::de::DeserializeOwned>(request: Request<Incoming>) -> Option<T> {
    let bytes = timeout(
        Duration::from_secs(4),
        Limited::new(request.into_body(), 2048).collect(),
    )
    .await
    .ok()?
    .ok()?
    .to_bytes();
    serde_json::from_slice(&bytes).ok()
}

impl State {
    fn correct(&self, username: &str, password: &str) -> bool {
        bool::from(self.hash.ct_eq(&password_hash(username, password)))
    }

    fn authorized(&self, request: &Request<Incoming>) -> bool {
        if let Some(token) = request
            .headers()
            .get("X-Auth-Token")
            .and_then(|v| v.to_str().ok())
        {
            let mut sessions = self.sessions.lock().expect("session state");
            if let Some(session) = sessions
                .get_mut(token)
                .filter(|session| session.deadline > Instant::now())
            {
                session.deadline = Instant::now() + Duration::from_secs(1200);
                return true;
            }
            return false;
        }
        let Some(encoded) = request
            .headers()
            .get("Authorization")
            .and_then(|v| v.to_str().ok())
            .and_then(|v| v.split_once(' '))
            .filter(|(scheme, _)| scheme.eq_ignore_ascii_case("basic"))
            .map(|(_, value)| value)
        else {
            return false;
        };
        let Ok(decoded) = STANDARD.decode(encoded) else {
            return false;
        };
        let decoded = Zeroizing::new(decoded);
        std::str::from_utf8(&decoded)
            .ok()
            .and_then(|input| input.split_once(':'))
            .is_some_and(|(user, pass)| self.correct(user, pass))
    }

    async fn login(&self, request: Request<Incoming>) -> Reply {
        #[derive(Deserialize)]
        #[serde(rename_all = "PascalCase")]
        struct Login {
            user_name: String,
            password: String,
        }
        let Some(login) = body::<Login>(request).await else {
            return error(StatusCode::BAD_REQUEST, "工作階段登入格式無效");
        };
        if !self.correct(&login.user_name, &Zeroizing::new(login.password)) {
            return unauthorized();
        }
        let mut sessions = self.sessions.lock().expect("session state");
        sessions.retain(|_, session| session.deadline > Instant::now());
        if sessions.len() >= 32 {
            return error(StatusCode::SERVICE_UNAVAILABLE, "管理工作階段已達上限");
        }
        let token = secret(48);
        let id = secret(24);
        let location = format!("{SESSIONS}/{id}");
        sessions.insert(
            token.clone(),
            Session {
                id: id.clone(),
                deadline: Instant::now() + Duration::from_secs(1200),
            },
        );
        let mut result = reply(
            StatusCode::CREATED,
            json!({"@odata.id":location,"@odata.type":"#Session.v1_6_0.Session","Id":id,"Name":"Management session","UserName":self.username}),
        );
        result
            .headers_mut()
            .insert("X-Auth-Token", token.parse().expect("alphanumeric token"));
        result
            .headers_mut()
            .insert("Location", location.parse().expect("session location"));
        result
    }

    fn session(&self, id: &str, request: &Request<Incoming>) -> Option<Reply> {
        let token = request.headers().get("X-Auth-Token")?.to_str().ok()?;
        let mut sessions = self.sessions.lock().expect("session state");
        let session = sessions.get(token).filter(|session| session.id == id)?;
        if request.method() == Method::DELETE {
            sessions.remove(token);
            return Some(
                Response::builder()
                    .status(StatusCode::NO_CONTENT)
                    .body(Full::default())
                    .expect("static status"),
            );
        }
        Some(reply(
            StatusCode::OK,
            json!({"@odata.id":format!("{SESSIONS}/{id}"),"@odata.type":"#Session.v1_6_0.Session","Id":session.id,"Name":"Management session","UserName":self.username}),
        ))
    }

    async fn reset(self: Arc<Self>, request: Request<Incoming>) -> Reply {
        let Some(input) = body::<Value>(request).await else {
            return error(StatusCode::BAD_REQUEST, "電源操作格式無效");
        };
        let command = match input.get("ResetType").and_then(Value::as_str) {
            Some("GracefulRestart") => "/sbin/reboot",
            Some("GracefulShutdown") => "/sbin/poweroff",
            _ => {
                return error(
                    StatusCode::BAD_REQUEST,
                    "支援 GracefulRestart 與 GracefulShutdown",
                );
            }
        };
        if !Path::new(command).is_file() {
            return error(StatusCode::SERVICE_UNAVAILABLE, "主機電源操作無法使用");
        }
        if self.resetting.swap(true, Ordering::AcqRel) {
            return error(StatusCode::CONFLICT, "已有電源操作等待執行");
        }
        tokio::spawn(async move {
            sleep(Duration::from_millis(350)).await;
            let result = tokio::task::spawn_blocking(move || {
                Command::new(command)
                    .env_clear()
                    .stdin(Stdio::null())
                    .stdout(Stdio::null())
                    .status()
            })
            .await;
            if !matches!(result,Ok(Ok(status)) if status.success()) {
                eprintln!("Redfish 主機電源指令未完成");
                self.resetting.store(false, Ordering::Release);
            }
        });
        reply(StatusCode::ACCEPTED, json!({"Message":"電源指令已排程"}))
    }
}

fn link(path: &str) -> Value {
    json!({"@odata.id":path})
}

fn collection(path: &str, kind: &str, name: &str, members: Vec<Value>) -> Value {
    json!({"@odata.id":path,"@odata.type":format!("#{kind}Collection.{kind}Collection"),
          "Name":name,"Members@odata.count":members.len(),"Members":members})
}

fn computer_system(power: bool) -> Value {
    let host = text("/proc/sys/kernel/hostname").unwrap_or_else(|| "AgenticOS".into());
    let mut system = json!({"@odata.id":SYSTEM,"@odata.type":"#ComputerSystem.v1_17_0.ComputerSystem",
        "Id":"Local","Name":host,"HostName":host,"PowerState":"On",
        "Status":{"State":"Enabled"}, "Links":{"Chassis":[link(ENCLOSURE)],"ManagedBy":[link(MANAGER)]}});
    for (key, path) in [
        ("Manufacturer", "/sys/class/dmi/id/sys_vendor"),
        ("Model", "/sys/class/dmi/id/product_name"),
        ("BIOSVersion", "/sys/class/dmi/id/bios_version"),
    ] {
        if let Some(value) = text(path) {
            system[key] = json!(value);
        }
    }
    if let Some(total) = text("/proc/meminfo").and_then(|value| {
        value.lines().find_map(|line| {
            line.strip_prefix("MemTotal:")
                .and_then(|v| v.split_whitespace().next())
                .and_then(|v| v.parse::<f64>().ok())
        })
    }) {
        system["MemorySummary"] = json!({"TotalSystemMemoryGiB":total/1048576.0});
    }
    if power {
        system["Actions"] = json!({"#ComputerSystem.Reset":{"target":RESET,
            "ResetType@Redfish.AllowableValues":["GracefulRestart","GracefulShutdown"]}});
    }
    system
}

fn resource(path: &str, state: &State) -> Option<Value> {
    Some(match path {
        SYSTEMS => collection(
            SYSTEMS,
            "ComputerSystem",
            "Computer systems",
            vec![link(SYSTEM)],
        ),
        SYSTEM => computer_system(state.power),
        CHASSIS => collection(CHASSIS, "Chassis", "Chassis", vec![link(ENCLOSURE)]),
        ENCLOSURE => {
            json!({"@odata.id":ENCLOSURE,"@odata.type":"#Chassis.v1_20_0.Chassis","Id":"Local","Name":"Local chassis",
            "ChassisType":"Other","PowerState":"On","Sensors":link(SENSORS),"Links":{"ComputerSystems":[link(SYSTEM)]}})
        }
        SENSORS => collection(
            SENSORS,
            "Sensor",
            "Temperature sensors",
            temperatures()
                .iter()
                .map(|sensor| link(&format!("{SENSORS}/{}", sensor.id)))
                .collect(),
        ),
        MANAGERS => collection(MANAGERS, "Manager", "Managers", vec![link(MANAGER)]),
        MANAGER => {
            json!({"@odata.id":MANAGER,"@odata.type":"#Manager.v1_17_0.Manager","Id":"AgenticOS","Name":"AgenticOS Host Manager",
            "ManagerType":"Service","Status":{"State":"Enabled"},"Links":{"ManagerForServers":[link(SYSTEM)]},
            "FirmwareVersion":text("/etc/agenticos/version")})
        }
        SERVICE => {
            json!({"@odata.id":SERVICE,"@odata.type":"#SessionService.v1_1_9.SessionService","Id":"SessionService",
                          "Name":"Session service","ServiceEnabled":true,"SessionTimeout":1200,"Sessions":link(SESSIONS)})
        }
        SESSIONS => {
            let sessions = state.sessions.lock().expect("session state");
            collection(
                SESSIONS,
                "Session",
                "Sessions",
                sessions
                    .values()
                    .filter(|s| s.deadline > Instant::now())
                    .map(|s| link(&format!("{SESSIONS}/{}", s.id)))
                    .collect(),
            )
        }
        other => {
            let id = other.strip_prefix(SENSORS)?.strip_prefix('/')?;
            let sensor = temperatures().into_iter().find(|sensor| sensor.id == id)?;
            let value = sensor.read();
            json!({"@odata.id":other,"@odata.type":"#Sensor.v1_4_0.Sensor","Id":id,"Name":sensor.label,
                "ReadingType":"Temperature","ReadingUnits":"Cel","Reading":value,
                "Status":{"State":if value.is_some() {"Enabled"} else {"UnavailableOffline"}}})
        }
    })
}

async fn handle(request: Request<Incoming>, state: Arc<State>) -> Result<Reply, Infallible> {
    let path = request.uri().path().trim_end_matches('/');
    let method = request.method();
    if *method == Method::GET && path == "/redfish" {
        return Ok(reply(StatusCode::OK, json!({"v1":ROOT})));
    }
    if *method == Method::GET && path == "/redfish/v1" {
        return Ok(reply(
            StatusCode::OK,
            json!({"@odata.id":ROOT,"@odata.type":"#ServiceRoot.v1_15_0.ServiceRoot",
            "Id":"RootService","Name":"AgenticOS Redfish","RedfishVersion":"1.15.0","Systems":link(SYSTEMS),"Chassis":link(CHASSIS),
            "Managers":link(MANAGERS),"SessionService":link(SERVICE),"Links":{"Sessions":link(SESSIONS)}}),
        ));
    }
    if *method == Method::POST && path == SESSIONS {
        return Ok(state.login(request).await);
    }
    if !state.authorized(&request) {
        return Ok(unauthorized());
    }
    if *method == Method::POST && path == RESET && state.power {
        return Ok(state.reset(request).await);
    }
    if matches!(*method, Method::GET | Method::DELETE)
        && let Some(id) = path
            .strip_prefix(SESSIONS)
            .and_then(|rest| rest.strip_prefix('/'))
    {
        return Ok(state
            .session(id, &request)
            .unwrap_or_else(|| error(StatusCode::NOT_FOUND, "找不到工作階段")));
    }
    if *method != Method::GET {
        return Ok(error(StatusCode::METHOD_NOT_ALLOWED, "此資源不接受此操作"));
    }
    Ok(resource(path, &state)
        .map(|data| reply(StatusCode::OK, data))
        .unwrap_or_else(|| error(StatusCode::NOT_FOUND, "找不到管理資源")))
}
