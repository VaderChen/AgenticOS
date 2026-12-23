//! Cronet 公開建構及要求介面。傳輸由宿主執行，沿用此工作階段受限 HTTPS。
use super::*;
pub(in super::super) const PROVIDER: &str = "Lorg/chromium/net/impl/NativeCronetProvider;";
pub(in super::super) const DELEGATE: &str = "Landroid/net/AgenticEngineBuilder;";
pub(in super::super) const ENGINE: &str = "Landroid/net/AgenticEngine;";
pub(in super::super) const BUILDER: &str = "Landroid/net/AgenticRequestBuilder;";
pub(in super::super) const REQUEST: &str = "Landroid/net/AgenticRequest;";
pub(in super::super) const INFO: &str = "Landroid/net/AgenticResponse;";
pub(in super::super) const TASK: &str = "Landroid/net/AgenticDelivery;";
pub(in super::super) const ERROR: &str = "Landroid/net/AgenticRequestError;";
pub(in super::super) const SINK: &str = "Landroid/net/AgenticUploadSink;";
const UNAVAILABLE: &str = "Ljava/lang/UnsupportedOperationException;";
const INVALID: &str = "Ljava/lang/IllegalArgumentException;";
const ILLEGAL: &str = "Ljava/lang/IllegalStateException;";
const VERSION: &str = concat!("AgenticOS/", env!("CARGO_PKG_VERSION"));
const CB: &str = "Lorg/chromium/net/UrlRequest$Callback;";
const UPLOAD: &str = "Lorg/chromium/net/UploadDataProvider;";
const BUFFER: &str = "Ljava/nio/ByteBuffer;";
#[derive(Clone, Default)]
struct Plan {
    listener: u32,
    annotations: Vec<u32>,
    engine: u32,
    url: u32,
    callback: u32,
    executor: u32,
    method: u32,
    headers: Vec<(u32, u32)>,
    upload: u32,
    sender: u32,
}
#[derive(Default)]
struct Transfer {
    start: i64,
    first: i64,
    end: i64,
    reason: u32,
    error: u32,
    plan: Plan,
    connection: u32,
    info: u32,
    offset: usize,
    started: bool,
    done: bool,
    reading: bool,
    redirect: u32,
    hops: u8,
    outgoing: Vec<u8>,
    upload_buffer: u32,
    upload_length: i64,
    upload_calls: u32,
}
#[derive(Default)]
pub(super) struct Transport {
    builders: HashMap<u32, Plan>,
    requests: HashMap<u32, Transfer>,
}
const NOTIFY: u32 = 10;
pub(in super::super) const COMPLETE: &str = "Landroid/net/AgenticFinished;";
pub(in super::super) const METRICS: &str = "Landroid/net/AgenticMetrics;";
const LISTENER: &str = "Lorg/chromium/net/RequestFinishedInfo$Listener;";
fn now() -> i64 {
    chrono::Utc::now().timestamp_millis()
}
impl App {
    fn cronet_complete(&mut self, id: u32, what: u32, arg: u32) -> Result<()> {
        let t = self
            .web
            .transport
            .requests
            .get_mut(&id)
            .context("請求不存在")?;
        t.end = now();
        t.reason = match what {
            FINISH => 0,
            FAIL => 1,
            _ => 2,
        };
        t.error = if what == FAIL { arg } else { 0 };
        let (engine, per_request) = (t.plan.engine, t.plan.listener);
        let mut listeners = self.obj(engine)?.items.clone();
        if per_request != 0 && !listeners.contains(&per_request) {
            listeners.push(per_request);
        }
        for listener in listeners {
            self.cronet_schedule(id, NOTIFY, listener)?;
        }
        Ok(())
    }
    fn cronet_finished_value(&mut self, id: u32, name: &str) -> Result<u32> {
        let req = self.obj(id)?.listener;
        let t = self
            .web
            .transport
            .requests
            .get(&req)
            .context("無效的傳輸紀錄")?;
        match name {
            "getUrl" => return Ok(t.plan.url),
            "getAnnotations" => {
                let annotations = t.plan.annotations.clone();
                let list = self.named("Ljava/util/ArrayList;", "")?;
                self.obj_mut(list)?.items = annotations;
                return Ok(list);
            }
            "getMetrics" => {
                let metrics = self.named(METRICS, "")?;
                self.obj_mut(metrics)?.listener = req;
                return Ok(metrics);
            }
            "getResponseInfo" => return Ok(t.info),
            "getException" => return Ok(t.error),
            "getFinishedReason" => return Ok(t.reason),
            "getSocketReused" => return Ok(0),
            "getRequestStart" | "getRequestEnd" | "getResponseStart" => {
                let ms = match name {
                    "getRequestStart" => t.start,
                    "getRequestEnd" => t.end,
                    _ => t.first,
                };
                if ms == 0 {
                    return Ok(0);
                }
                let date = self.named(java_time::DATE, "")?;
                self.obj_mut(date)?.scalar = ms as u64;
                return Ok(date);
            }
            "getDnsStart" | "getDnsEnd" | "getConnectStart" | "getConnectEnd" | "getSslStart"
            | "getSslEnd" | "getSendingStart" | "getSendingEnd" | "getPushStart" | "getPushEnd" => {
                return Ok(0);
            }
            _ => {}
        }
        let n = match name {
            "getReceivedByteCount" => t.offset as i64,
            "getSentByteCount" => t.upload_length.max(0),
            "getTotalTimeMs" => (t.end - t.start).max(0),
            "getTtfbMs" if t.first != 0 => (t.first - t.start).max(0),
            "getTtfbMs" => return Ok(0),
            _ => bail!("未知的請求統計欄位 {name}"),
        };
        self.api(
            &Member::new("Ljava/lang/Long;", "valueOf", "(J)Ljava/lang/Long;"),
            &[n as u32, (n >> 32) as u32],
        )
    }
}
const SEND: u32 = 1;
const READY: u32 = 2;
const READ: u32 = 3;
const FINISH: u32 = 4;
const FAIL: u32 = 5;
const CANCEL: u32 = 6;
const REDIRECT: u32 = 7;
const FILL: u32 = 8;
const STATUS: u32 = 9;
impl App {
    fn cronet_schedule(&mut self, id: u32, what: u32, param: u32) -> Result<()> {
        let task = self.named(TASK, "")?;
        let t = self.obj_mut(task)?;
        t.items = vec![id, what, param];
        self.enqueue_main(concurrent::Task::Transport(task), 0, false)?;
        Ok(())
    }
    fn cronet_request(&mut self, id: u32, name: &str, a: &[u32]) -> Result<u32> {
        let t = self
            .web
            .transport
            .requests
            .get_mut(&id)
            .context("缺少傳輸工作")?;
        match (name, a) {
            ("start", []) if !t.started => {
                t.started = true;
                t.start = now();
                let what = if t.plan.upload == 0 { SEND } else { FILL };
                self.cronet_schedule(id, what, 0)?;
            }
            ("cancel", []) => {
                if t.started && !t.done {
                    t.done = true;
                    self.cronet_schedule(id, CANCEL, 0)?;
                }
            }
            ("isDone", []) => return Ok(t.done.into()),
            ("getStatus", [listener]) => self.cronet_schedule(id, STATUS, *listener)?,
            ("read", [buf]) if t.info != 0 && !t.reading && !t.done && t.redirect == 0 => {
                t.reading = true;
                let offset = t.offset;
                let stream = self.web.entries[&t.connection]
                    .reply
                    .as_ref()
                    .context("無回應")?
                    .stream;
                let n = self.cronet_read_buffer(*buf, stream, offset)?;
                let t = self.web.transport.requests.get_mut(&id).unwrap();
                t.offset += n;
                if n == 0 {
                    t.done = true;
                    self.cronet_schedule(id, FINISH, 0)?;
                } else {
                    self.cronet_schedule(id, READ, *buf)?;
                }
            }
            ("followRedirect", []) if t.redirect != 0 && !t.done => {
                t.plan.url = std::mem::take(&mut t.redirect);
                t.hops += 1;
                t.info = 0;
                self.cronet_schedule(id, SEND, 0)?;
            }
            _ => return self.exception(ILLEGAL, "要求狀態不適用此操作"),
        }
        Ok(0)
    }
    fn cronet_dispatch(&mut self, tid: u32) -> Result<()> {
        let [id, what, arg]: [u32; 3] = self
            .obj(tid)?
            .items
            .as_slice()
            .try_into()
            .context("無效的連線工作")?;
        let t = self
            .web
            .transport
            .requests
            .get(&id)
            .context("未登記的傳輸")?;
        if t.done && !matches!(what, FAIL | CANCEL | FINISH | STATUS | NOTIFY) {
            return Ok(());
        }
        if what == SEND {
            if let Err(err) = self.cronet_send(id) {
                let Some(cause) = exceptions::thrown_id(&err) else {
                    return Err(err);
                };
                return self.cronet_error(id, cause);
            }
            return Ok(());
        }
        let p = &t.plan;
        if self.obj(tid)?.scalar == 0 {
            let executor = match what {
                FILL => p.sender,
                NOTIFY => self.invoke(
                    &Member::new(LISTENER, "getExecutor", "()Ljava/util/concurrent/Executor;"),
                    &[arg],
                    0x6e,
                )? as u32,
                _ => p.executor,
            };
            self.obj_mut(tid)?.scalar = 1;
            self.invoke(
                &Member::new(
                    "Ljava/util/concurrent/Executor;",
                    "execute",
                    "(Ljava/lang/Runnable;)V",
                ),
                &[executor, tid],
                0x72,
            )?;
            return Ok(());
        }
        if self.obj(tid)?.scalar != 1 {
            return Ok(());
        }
        let (cb, info, started, done) = (p.callback, t.info, t.started, t.done);
        self.obj_mut(tid)?.scalar = 2;
        let mut args = vec![cb, id, info];
        let (method, extra) = match what {
            FILL => return self.cronet_upload(id),
            NOTIFY => {
                let out = self.named(COMPLETE, "")?;
                self.obj_mut(out)?.listener = id;
                self.invoke(
                    &Member::new(
                        LISTENER,
                        "onRequestFinished",
                        "(Lorg/chromium/net/RequestFinishedInfo;)V",
                    ),
                    &[arg, out],
                    0x6e,
                )?;
                return Ok(());
            }
            STATUS => {
                let state = if !started || done {
                    u32::MAX
                } else if info == 0 {
                    13
                } else {
                    14
                };
                self.invoke(
                    &Member::new(
                        "Lorg/chromium/net/UrlRequest$StatusListener;",
                        "onStatus",
                        "(I)V",
                    ),
                    &[arg, state],
                    0x6e,
                )?;
                return Ok(());
            }
            READY => ("onResponseStarted", ""),
            READ => {
                self.web.transport.requests.get_mut(&id).unwrap().reading = false;
                ("onReadCompleted", BUFFER)
            }
            FINISH => ("onSucceeded", ""),
            CANCEL => ("onCanceled", ""),
            FAIL => ("onFailed", "Lorg/chromium/net/CronetException;"),
            REDIRECT => ("onRedirectReceived", "Ljava/lang/String;"),
            _ => bail!("無效的要求狀態"),
        };
        if !extra.is_empty() {
            args.push(arg);
        }
        let sig =
            format!("(Lorg/chromium/net/UrlRequest;Lorg/chromium/net/UrlResponseInfo;{extra})V");
        self.invoke(&Member::new(CB, method, &sig), &args, 0x6e)?;
        if matches!(what, FINISH | CANCEL | FAIL) {
            self.cronet_complete(id, what, arg)?;
        }
        Ok(())
    }
    fn cronet_error(&mut self, id: u32, cause: u32) -> Result<()> {
        let code = match self.obj(cause)?.ty.as_str() {
            "Ljava/net/UnknownHostException;" => 1,
            "Ljava/net/SocketTimeoutException;" => 4,
            _ => 11,
        };
        let err = self.named(ERROR, "HTTPS 傳送失敗")?;
        self.obj_mut(err)?.scalar = code;
        self.obj_mut(err)?.listener = cause;
        self.web
            .transport
            .requests
            .get_mut(&id)
            .context("請求已失效")?
            .done = true;
        self.cronet_schedule(id, FAIL, err)
    }
    fn cronet_send(&mut self, id: u32) -> Result<()> {
        let t = self
            .web
            .transport
            .requests
            .get_mut(&id)
            .context("連線工作已失效")?;
        let plan = t.plan.clone();
        let hops = t.hops;
        let body = std::mem::take(&mut t.outgoing);
        let raw = self.obj(plan.url)?.text.clone();
        let Ok(url) = Url::parse(&raw) else {
            return self.exception(IO, "網址無效");
        };
        if target(&url).is_none() {
            return self.exception(IO, "需要 HTTPS 公開網址");
        }
        let address = self.named(uri::URL, &raw)?;
        let conn = self.web_open(address)?;
        let mut c = self.web.entries.remove(&conn).context("缺少 HTTPS 連線")?;
        c.follow = false;
        if plan.method != 0 {
            self.connection_op(
                &mut c,
                &Member::new(HTTP, "setRequestMethod", "(Ljava/lang/String;)V"),
                &[plan.method],
            )?;
        }
        if plan.upload != 0 {
            if plan.method == 0 {
                c.method = Method::POST;
            }
            if c.method != Method::POST {
                return self.exception(PROTOCOL, "上傳需要 POST");
            }
            c.send = true;
            c.payload = Some(body);
        }
        for (key, value) in plan.headers {
            self.connection_op(
                &mut c,
                &Member::new(
                    BASE,
                    "addRequestProperty",
                    "(Ljava/lang/String;Ljava/lang/String;)V",
                ),
                &[key, value],
            )?;
        }
        if !c.headers.contains_key("user-agent") {
            c.headers.insert(
                "user-agent",
                HeaderValue::from_str(&self.obj(plan.engine)?.text)?,
            );
        }
        self.web_request(&mut c)?;
        let r = c.reply.as_ref().context("未收到回覆")?;
        let first = r.received;
        let info = self.named(INFO, "")?;
        self.obj_mut(info)?.listener = conn;
        self.obj_mut(info)?.id = id;
        let redirect = if r.status.is_redirection()
            && let Some(loc) = r.headers.get("location").and_then(|v| v.to_str().ok())
        {
            let Ok(next) = url.join(loc) else {
                return self.exception(PROTOCOL, "無效的重導網址");
            };
            if hops >= 5 || next.origin() != url.origin() || plan.upload != 0 {
                return self.exception(PROTOCOL, "僅允許同來源無上傳內容的重導");
            }
            self.string(next.as_str())?
        } else {
            0
        };
        self.web.entries.insert(conn, c);
        let t = self.web.transport.requests.get_mut(&id).unwrap();
        t.connection = conn;
        t.info = info;
        t.first = first;
        t.redirect = redirect;
        self.cronet_schedule(id, if redirect == 0 { READY } else { REDIRECT }, redirect)
    }
    fn cronet_info(&mut self, id: u32, name: &str) -> Result<u64> {
        let info = self.obj(id)?;
        let conn = self.web.entries.get(&info.listener).context("無此回覆")?;
        let r = conn.reply.as_ref().context("回覆尚未就緒")?;
        let result = match name {
            "getReceivedByteCount" => {
                return Ok(self
                    .web
                    .transport
                    .requests
                    .get(&info.id)
                    .context("請求遺失")?
                    .offset as u64);
            }
            "getHttpStatusCode" => u32::from(r.status.as_u16()),
            "getHttpStatusText" => self.string(r.status.canonical_reason().unwrap_or(""))?,
            "getUrl" => self.string(&conn.url.as_str().to_owned())?,
            "getUrlChain" => {
                let k = self.string(&conn.url.as_str().to_owned())?;
                let list = self.named("Ljava/util/ArrayList;", "")?;
                self.obj_mut(list)?.items.push(k);
                list
            }
            "getNegotiatedProtocol" => self.string("http/1.1")?,
            "getProxyServer" => self.string("")?,
            "wasCached" => 0,
            "getAllHeaders" => self.web_header_map(&r.headers.clone(), None)?,
            "getAllHeadersAsList" => {
                let headers = r.headers.clone();
                let list = self.named("Ljava/util/ArrayList;", "")?;
                let ty = "Ljava/util/AbstractMap$SimpleImmutableEntry;";
                for (k, v) in headers.iter() {
                    let key = self.string(k.as_str())?;
                    let value = self.string(&String::from_utf8_lossy(v.as_bytes()))?;
                    let entry = self.named(ty, "")?;
                    self.api(
                        &Member::new(ty, "<init>", "(Ljava/lang/Object;Ljava/lang/Object;)V"),
                        &[entry, key, value],
                    )?;
                    self.obj_mut(list)?.items.push(entry);
                }
                list
            }
            _ => bail!("不支援此回覆欄位 {name}"),
        };
        Ok(u64::from(result))
    }
    fn cronet_upload(&mut self, id: u32) -> Result<()> {
        let t = &self.web.transport.requests[&id];
        let provider = t.plan.upload;
        let mut len = t.upload_length;
        if t.upload_calls == 0 {
            len = self.invoke(&Member::new(UPLOAD, "getLength", "()J"), &[provider], 0x6e)? as i64;
            if !(-1..=1048576).contains(&len) {
                return self.exception(IO, "上傳內容長度超限");
            }
            self.web
                .transport
                .requests
                .get_mut(&id)
                .unwrap()
                .upload_length = len;
        }
        let t = &self.web.transport.requests[&id];
        if len >= 0 && t.outgoing.len() == len as usize {
            self.invoke(&Member::new(UPLOAD, "close", "()V"), &[provider], 0x6e)?;
            return self.cronet_schedule(id, SEND, 0);
        }
        ensure!(t.upload_calls < 128, "上傳分段過多");
        let n = if len < 0 {
            65536
        } else {
            (len as usize - t.outgoing.len()).min(65536)
        };
        let buf = self.byte_buffer(
            &Member::new(BUFFER, "allocateDirect", "(I)Ljava/nio/ByteBuffer;"),
            &[n as u32],
        )? as u32;
        let sink = self.named(SINK, "")?;
        self.obj_mut(sink)?.listener = id;
        self.obj_mut(sink)?.id = buf;
        let t = self.web.transport.requests.get_mut(&id).unwrap();
        t.upload_buffer = buf;
        t.upload_calls += 1;
        self.invoke(
            &Member::new(
                UPLOAD,
                "read",
                "(Lorg/chromium/net/UploadDataSink;Ljava/nio/ByteBuffer;)V",
            ),
            &[provider, sink, buf],
            0x6e,
        )?;
        Ok(())
    }
    fn cronet_upload_result(&mut self, sink: u32, name: &str, a: &[u32]) -> Result<()> {
        let obj = self.obj(sink)?;
        let (id, buf) = (obj.listener, obj.id);
        let t = self
            .web
            .transport
            .requests
            .get_mut(&id)
            .context("無效的上傳請求")?;
        if t.done {
            return Ok(());
        }
        if buf == 0 || buf != t.upload_buffer {
            return self.exception(ILLEGAL, "上傳回呼已過期");
        }
        t.upload_buffer = 0;
        match (name, a) {
            ("onReadError", [cause]) => self.cronet_error(id, *cause),
            ("onReadSucceeded", [last]) => {
                let n = self.byte_buffer(&Member::new(BUFFER, "position", "()I"), &[buf])? as u32;
                let data = self.codec_bytes(buf, Some((0, n)))?;
                self.charge(data.len())?;
                let t = self.web.transport.requests.get_mut(&id).unwrap();
                if t.outgoing.len() + data.len() > 1048576
                    || (*last != 0 && t.upload_length >= 0)
                    || (data.is_empty() && *last == 0)
                {
                    return self.exception(IO, "上傳資料長度不符");
                }
                t.outgoing.extend(data);
                if *last != 0 {
                    t.upload_length = t.outgoing.len() as i64;
                }
                self.cronet_schedule(id, FILL, 0)
            }
            _ => self.exception(ILLEGAL, "不支援此上傳狀態"),
        }
    }

    pub(in super::super) fn cronet_builder(&mut self) -> Result<u64> {
        let ty = "Lorg/chromium/net/ExperimentalCronetEngine$Builder;";
        let delegate = self.named(DELEGATE, VERSION)?;
        let id = self.instance(ty)?;
        self.invoke(
            &Member::new(ty, "<init>", "(Lorg/chromium/net/ICronetEngineBuilder;)V"),
            &[id, delegate],
            0x70,
        )?;
        Ok(u64::from(id))
    }
    pub(in super::super) fn cronet_call(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, a) = args.split_first().context("缺少連線物件")?;
        let name = m.name.as_str();
        let ty = m.owner.as_str();
        let val = match (ty, name, a) {
            (DELEGATE, "build", []) => {
                let ua = self.obj(id)?.text.clone();
                self.named(ENGINE, &ua)?
            }
            (DELEGATE, "getDefaultUserAgent", []) | (ENGINE, "getVersionString", []) => {
                self.string(VERSION)?
            }
            (DELEGATE, "getSupportedConfigOptions", []) => self.named("Ljava/util/HashSet;", "")?,
            (DELEGATE, "getLogCronetInitializationRef", []) => 0,
            (DELEGATE, "setUserAgent", [v]) => {
                let ua = self.obj(*v)?.text.clone();
                if ua.len() > 4096 || HeaderValue::from_str(&ua).is_err() {
                    return self.exception(INVALID, "User-Agent 無效");
                }
                self.charge(ua.len())?;
                self.obj_mut(id)?.text = ua;
                id
            }
            (DELEGATE, "addPublicKeyPins" | "setLibraryLoader" | "setProxyOptionsV2", _) => {
                return self.exception(UNAVAILABLE, "無法套用指定的信任、代理或載入設定");
            }
            (DELEGATE, "enablePublicKeyPinningBypassForLocalTrustAnchors", [0]) => id,
            (DELEGATE, "enablePublicKeyPinningBypassForLocalTrustAnchors", _) => {
                return self.exception(UNAVAILABLE, "不允許略過憑證限制");
            }
            (
                DELEGATE,
                "enableBrotli"
                | "enableHttp2"
                | "enableQuic"
                | "enableSdch"
                | "enableNetworkQualityEstimator"
                | "setThreadPriority"
                | "setStoragePath"
                | "setExperimentalOptions"
                | "enableHttpCache"
                | "addQuicHint"
                | "setDnsOptions"
                | "setQuicOptions"
                | "setConnectionMigrationOptions",
                _,
            ) => id,
            (ENGINE, "shutdown", []) => {
                self.obj_mut(id)?.scalar = 1;
                0
            }
            (ENGINE, "openConnection", [url]) => self.web_open(*url)?,
            (
                ENGINE,
                "addRttListener"
                | "addThroughputListener"
                | "removeRttListener"
                | "removeThroughputListener",
                [_],
            ) => 0,
            (ENGINE, "getEffectiveConnectionType", []) => 0,
            (ENGINE, "getDownstreamThroughputKbps" | "getHttpRttMs" | "getTransportRttMs", []) => {
                u32::MAX
            }
            (ENGINE, "addRequestFinishedListener", [listener]) => {
                let values = &mut self.obj_mut(id)?.items;
                ensure!(values.len() < 128, "請求監聽器過多");
                if !values.contains(listener) {
                    values.push(*listener);
                }
                0
            }
            (ENGINE, "removeRequestFinishedListener", [listener]) => {
                self.obj_mut(id)?.items.retain(|v| v != listener);
                0
            }
            (ENGINE, "newUrlRequestBuilder", [url, cb, ex]) => {
                if self.obj(id)?.scalar != 0 {
                    return self.exception(ILLEGAL, "連線引擎已關閉");
                }
                if *cb == 0 || *ex == 0 || *url == 0 {
                    return self.exception(INVALID, "網址、回呼或執行器不可為空");
                }
                ensure!(self.web.transport.builders.len() < 1024, "請求建構器過多");
                self.charge(144)?;
                let key = self.named(BUILDER, "")?;
                self.web.transport.builders.insert(
                    key,
                    Plan {
                        engine: id,
                        url: *url,
                        callback: *cb,
                        executor: *ex,
                        ..Default::default()
                    },
                );
                key
            }
            (BUILDER, _, _) => {
                let p = self
                    .web
                    .transport
                    .builders
                    .get_mut(&id)
                    .context("找不到請求建構器")?;
                match (name, a) {
                    ("setHttpMethod", [v]) => p.method = *v,
                    ("addHeader", [k, v]) => {
                        ensure!(p.headers.len() < 128, "請求標頭過多");
                        p.headers.push((*k, *v));
                    }
                    ("setUploadDataProvider", [provider, ex]) => {
                        p.upload = *provider;
                        p.sender = *ex;
                    }
                    ("disableCache" | "allowDirectExecutor" | "disableConnectionMigration", [])
                    | ("setPriority" | "setTrafficStatsTag" | "setIdempotency", [_]) => {}
                    ("addRequestAnnotation", [v]) => {
                        ensure!(p.annotations.len() < 64, "請求註記過多");
                        p.annotations.push(*v);
                    }
                    ("setRequestFinishedListener", [v]) => p.listener = *v,
                    ("build", []) => {
                        let plan = p.clone();
                        ensure!(self.web.transport.requests.len() < 512, "請求數量超限");
                        self.charge(320 + plan.headers.len() * 8)?;
                        let req = self.named(REQUEST, "")?;
                        self.web.transport.requests.insert(
                            req,
                            Transfer {
                                plan,
                                ..Default::default()
                            },
                        );
                        return Ok(req.into());
                    }
                    _ => return self.exception(UNAVAILABLE, "無法套用指定的請求設定"),
                }
                id
            }
            (REQUEST, _, _) => return self.cronet_request(id, name, a).map(u64::from),
            (TASK, "run", []) => {
                self.cronet_dispatch(id)?;
                0
            }
            (SINK, _, _) => {
                self.cronet_upload_result(id, name, a)?;
                0
            }
            (COMPLETE | METRICS, _, []) => self.cronet_finished_value(id, name)?,
            (INFO, _, []) => return self.cronet_info(id, name),
            (ERROR, "getErrorCode", []) => self.obj(id)?.scalar as u32,
            (ERROR, "getCronetInternalErrorCode", []) => u32::MAX,
            (ERROR, "immediatelyRetryable", []) => 0,
            (ERROR, "getMessage", []) => self.string(&self.obj(id)?.text.clone())?,
            (ERROR, "getCause", []) => self.obj(id)?.listener,
            _ => bail!("尚未支援此網路介面 {ty}.{name}{}", m.sig),
        };
        Ok(u64::from(val))
    }
}
