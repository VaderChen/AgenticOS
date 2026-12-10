use anyhow::{Context, Result, ensure};
use bytes::{Buf, Bytes};
use reqwest::{Client, RequestBuilder, StatusCode, redirect::Policy};
use serde::de::DeserializeOwned;
use serde_json::Value;
use std::{
    future::Future,
    io::{self, BufRead, BufReader, Read},
    pin::pin,
    sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
    },
    time::{Duration, Instant},
};
use tokio::runtime::{Builder, Runtime};

#[derive(Clone)]
pub struct Http {
    pub(crate) deadline: Option<Instant>,
    pub(crate) operation_stop: Option<Arc<AtomicBool>>,
    transport: Option<Transport>,
    stop: Arc<AtomicBool>,
}
#[derive(Clone)]
struct Transport {
    client: Client,
    runtime: Arc<Runtime>,
}
impl Http {
    pub(crate) fn new(stop: Arc<AtomicBool>) -> Result<Self> {
        let transport = Transport {
            client: Client::builder()
                .timeout(Duration::from_secs(120))
                .redirect(Policy::none())
                .build()?,
            runtime: Arc::new(Builder::new_current_thread().enable_all().build()?),
        };
        Ok(Self {
            deadline: None,
            operation_stop: None,
            transport: Some(transport),
            stop,
        })
    }
    #[cfg(target_os = "linux")]
    pub(crate) fn local_only(stop: Arc<AtomicBool>) -> Self {
        Self { deadline: None, operation_stop: None, transport: None, stop }
    }
    fn transport(&self) -> io::Result<&Transport> {
        self.transport.as_ref().ok_or_else(|| io::Error::new(io::ErrorKind::Unsupported, "無法使用 HTTP 服務"))
    }
    pub(crate) fn loopback(&self) -> Result<Self> {
        let mut local = self.clone();
        local.transport = Some(Transport {
            client: Client::builder()
                .timeout(Duration::from_secs(120))
                .no_proxy()
                .redirect(Policy::none())
                .build()?,
            runtime: self.transport()?.runtime.clone(),
        });
        Ok(local)
    }
    fn operation_stopped(&self) -> bool {
        self.operation_stop
            .as_ref()
            .is_some_and(|stop| stop.load(Ordering::Acquire))
    }
    fn flush_cancellation(&self) {
        // current-thread runtime 要再推進一次，才會處理取消後排入的連線收尾。
        if let Some(transport) = &self.transport {
            transport.runtime.block_on(tokio::task::yield_now());
        }
    }
    fn check_active(&self) -> io::Result<()> {
        if self.deadline.is_some_and(|t| Instant::now() >= t) {
            return Err(io::Error::new(io::ErrorKind::TimedOut, "臨時對話已到期"));
        }
        if self.stop.load(Ordering::Acquire) {
            return Err(io::Error::new(
                io::ErrorKind::ConnectionAborted,
                "工作階段已結束",
            ));
        }
        if self.operation_stopped() {
            return Err(io::Error::new(
                io::ErrorKind::ConnectionAborted,
                "作業已停止",
            ));
        }
        Ok(())
    }
    pub(crate) fn wait_for_retry(&self, delay: Duration) -> io::Result<bool> {
        self.check_active()?;
        let retry_at = Instant::now() + delay;
        if self.deadline.is_some_and(|deadline| retry_at >= deadline) {
            return Ok(false);
        }
        self.transport()?.runtime.block_on(async {
            loop {
                self.check_active()?;
                let remaining = retry_at.saturating_duration_since(Instant::now());
                if remaining.is_zero() {
                    return Ok(true);
                }
                tokio::time::sleep(remaining.min(Duration::from_millis(50))).await;
            }
        })
    }
    // 每次等待回應標頭或內文時都可取消，丟棄 future 與回應即會中止該要求。
    fn wait<T>(&self, operation: impl Future<Output = reqwest::Result<T>>) -> io::Result<T> {
        self.transport()?.runtime.block_on(async {
            let mut pending = pin!(operation);
            loop {
                self.check_active()?;
                if let Ok(result) =
                    tokio::time::timeout(Duration::from_millis(50), pending.as_mut()).await
                {
                    return result.map_err(io::Error::other);
                }
            }
        })
    }
    pub(crate) fn send(&self, request: impl FnOnce(&Client) -> RequestBuilder) -> Result<Response> {
        let client = &self.transport()?.client;
        let result = self.wait(async { request(client).send().await });
        if result.is_err() && self.operation_stopped() {
            self.flush_cancellation();
        }
        let raw = result?;
        Ok(Response {
            status: raw.status(),
            raw: Some(raw),
            http: self.clone(),
            buffer: Bytes::new(),
        })
    }
}
pub(crate) struct Response {
    status: StatusCode,
    raw: Option<reqwest::Response>,
    http: Http,
    buffer: Bytes,
}
impl Response {
    pub(crate) fn status(&self) -> StatusCode {
        self.status
    }
    pub(crate) fn retry_after(&self) -> Option<&reqwest::header::HeaderValue> {
        self.raw
            .as_ref()?
            .headers()
            .get(reqwest::header::RETRY_AFTER)
    }

    pub(crate) fn is_event_stream(&self) -> bool {
        self.raw.as_ref().is_some_and(|raw| {
            raw.headers()
                .get(reqwest::header::CONTENT_TYPE)
                .and_then(|header| header.to_str().ok())
                .and_then(|value| value.split(';').next())
                .is_some_and(|kind| kind.trim().eq_ignore_ascii_case("text/event-stream"))
        })
    }
}
impl Drop for Response {
    fn drop(&mut self) {
        if self.http.operation_stopped() {
            drop(self.raw.take());
            self.http.flush_cancellation();
        }
    }
}
impl Read for Response {
    fn read(&mut self, out: &mut [u8]) -> io::Result<usize> {
        if out.is_empty() {
            return Ok(0);
        }
        while self.buffer.is_empty() {
            let Some(raw) = &mut self.raw else {
                return Ok(0);
            };
            let Some(chunk) = self.http.wait(raw.chunk())? else {
                return Ok(0);
            };
            self.buffer = chunk;
        }
        let size = self.buffer.len().min(out.len());
        self.buffer.copy_to_slice(&mut out[..size]);
        Ok(size)
    }
}

pub(crate) struct JsonEvents<R> {
    reader: BufReader<R>,
    line: String,
    data: String,
}

impl<R: Read> JsonEvents<R> {
    pub(crate) fn new(body: R) -> Self {
        Self {
            reader: BufReader::new(body),
            line: String::new(),
            data: String::new(),
        }
    }

    pub(crate) fn next_event(&mut self) -> Result<Option<Value>> {
        self.next_event_as()
    }

    pub(crate) fn next_event_as<T: DeserializeOwned>(&mut self) -> Result<Option<T>> {
        const MAX_EVENT_BYTES: usize = 8 << 20;
        loop {
            self.line.clear();
            let n = (&mut self.reader)
                .take((MAX_EVENT_BYTES + 1) as u64)
                .read_line(&mut self.line)?;
            // EOF 無法補上空行，尚未分隔的事件不完整。
            if n == 0 {
                return Ok(None);
            }
            ensure!(
                n <= MAX_EVENT_BYTES && self.data.len() + n <= MAX_EVENT_BYTES,
                "伺服器串流事件超出大小限制"
            );
            let line = self.line.trim_end_matches(['\r', '\n']);
            if let Some(data) = line.strip_prefix("data:") {
                self.data.push_str(data.strip_prefix(' ').unwrap_or(data));
                self.data.push('\n');
            } else if line.is_empty() && !self.data.is_empty() {
                if self.data.trim() == "[DONE]" {
                    return Ok(None);
                }
                let event = serde_json::from_str(&self.data).context("無法解析伺服器串流事件")?;
                self.data.clear();
                return Ok(Some(event));
            }
        }
    }
}
