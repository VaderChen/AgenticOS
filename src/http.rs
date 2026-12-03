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
    client: Client,
    runtime: Arc<Runtime>,
    stop: Arc<AtomicBool>,
}
impl Http {
    pub(crate) fn new(stop: Arc<AtomicBool>) -> Result<Self> {
        Ok(Self {
            deadline: None,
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
    // 每次等待回應標頭或內文時都可取消，丟棄 future 與回應即會中止該要求。
    fn wait<T>(&self, operation: impl Future<Output = reqwest::Result<T>>) -> io::Result<T> {
        self.runtime.block_on(async {
            let mut pending = pin!(operation);
            loop {
                if self.deadline.is_some_and(|t| Instant::now() >= t) {
                    return Err(io::Error::new(io::ErrorKind::TimedOut, "臨時對話已到期"));
                }
                if self.stop.load(Ordering::Acquire) {
                    return Err(io::Error::new(
                        io::ErrorKind::ConnectionAborted,
                        "工作階段已結束",
                    ));
                }
                if let Ok(result) =
                    tokio::time::timeout(Duration::from_millis(50), pending.as_mut()).await
                {
                    return result.map_err(io::Error::other);
                }
            }
        })
    }
    pub(crate) fn send(&self, request: impl FnOnce(&Client) -> RequestBuilder) -> Result<Response> {
        let raw = self.wait(async { request(&self.client).send().await })?;
        Ok(Response {
            raw,
            http: self.clone(),
            buffer: Bytes::new(),
        })
    }
}
pub(crate) struct Response {
    raw: reqwest::Response,
    http: Http,
    buffer: Bytes,
}
impl Response {
    pub(crate) fn status(&self) -> StatusCode {
        self.raw.status()
    }
}
impl Read for Response {
    fn read(&mut self, out: &mut [u8]) -> io::Result<usize> {
        if out.is_empty() {
            return Ok(0);
        }
        while self.buffer.is_empty() {
            let Some(chunk) = self.http.wait(self.raw.chunk())? else {
                return Ok(0);
            };
            self.buffer = chunk;
        }
        let size = self.buffer.len().min(out.len());
        self.buffer.copy_to_slice(&mut out[..size]);
        Ok(size)
    }
}
