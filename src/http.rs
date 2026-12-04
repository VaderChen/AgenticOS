use anyhow::Result;
use bytes::{Buf, Bytes};
use reqwest::{Client, RequestBuilder, StatusCode, redirect::Policy};
use std::{
    future::Future,
    io::{self, Read},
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
    client: Client,
    runtime: Arc<Runtime>,
    stop: Arc<AtomicBool>,
}
impl Http {
    pub(crate) fn new(stop: Arc<AtomicBool>) -> Result<Self> {
        Ok(Self {
            deadline: None,
            operation_stop: None,
            client: Client::builder()
                .timeout(Duration::from_secs(120))
                .redirect(Policy::none())
                .build()?,
            runtime: Arc::new(Builder::new_current_thread().enable_all().build()?),
            stop,
        })
    }
    pub(crate) fn loopback(&self) -> Result<Self> {
        let mut local = self.clone();
        local.client = Client::builder()
            .timeout(Duration::from_secs(120))
            .no_proxy()
            .redirect(Policy::none())
            .build()?;
        Ok(local)
    }
    fn operation_stopped(&self) -> bool {
        self.operation_stop
            .as_ref()
            .is_some_and(|stop| stop.load(Ordering::Acquire))
    }
    fn flush_cancellation(&self) {
        // current-thread runtime 要再推進一次，才會處理取消後排入的連線收尾。
        self.runtime.block_on(tokio::task::yield_now());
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
        self.runtime.block_on(async {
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
        self.runtime.block_on(async {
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
        let result = self.wait(async { request(&self.client).send().await });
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
