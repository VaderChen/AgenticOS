use crate::fault;
use anyhow::{Context, Result};
use std::{
    io::{self, Read, Write},
    process::{Command, ExitStatus, Stdio},
    sync::atomic::{AtomicBool, Ordering},
    thread,
    time::{Duration, Instant},
};

pub(crate) fn output(
    command: &mut Command,
    input: &[u8],
    stop: &AtomicBool,
) -> Result<(ExitStatus, Vec<u8>)> {
    bounded_output(command, input, stop, u64::MAX, None)
}
pub(crate) fn bounded_output(
    command: &mut Command,
    input: &[u8],
    stop: &AtomicBool,
    limit: u64,
    deadline: Option<Instant>,
) -> Result<(ExitStatus, Vec<u8>)> {
    if stop.load(Ordering::Acquire) {
        return Err(fault("interrupted"));
    }
    let mut child = command
        .stdin(if input.is_empty() {
            Stdio::null()
        } else {
            Stdio::piped()
        })
        .stdout(Stdio::piped())
        .stderr(Stdio::null())
        .spawn()?;
    let stdout = child.stdout.take().context("無法取得子程序輸出")?;
    thread::scope(|scope| {
        // 同時讀寫，避免輸出管線填滿時阻斷子程序或取消訊號。
        let reader = scope.spawn(move || {
            let mut bytes = Vec::new();
            stdout
                .take(limit.saturating_add(1))
                .read_to_end(&mut bytes)?;
            if bytes.len() as u64 > limit {
                return Err(io::Error::other("指令輸出超過大小限制"));
            }
            io::Result::Ok(bytes)
        });
        let writer = child
            .stdin
            .take()
            .map(|mut pipe| scope.spawn(move || pipe.write_all(input)));
        let status = loop {
            if deadline.is_some_and(|end| Instant::now() >= end) {
                break Err(anyhow::anyhow!("工具執行逾時"));
            }
            if stop.load(Ordering::Acquire) {
                break Err(fault("interrupted"));
            }
            match child.try_wait() {
                Ok(Some(status)) => break Ok(status),
                Ok(None) => thread::sleep(Duration::from_millis(25)),
                Err(e) => break Err(e.into()),
            }
        };
        if status.is_err() {
            let _ = child.kill();
            let _ = child.wait();
        }
        let status = status?;
        if let Some(w) = writer {
            if let Err(e) = w.join().map_err(|_| anyhow::anyhow!("子程序輸入中斷"))?
                && !(e.kind() == io::ErrorKind::BrokenPipe && status.success())
            {
                return Err(e.into());
            }
        }
        let bytes = reader
            .join()
            .map_err(|_| anyhow::anyhow!("子程序輸出中斷"))??;
        Ok((status, bytes))
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::Instant;

    #[test]
    fn stop_reaps_waiting_child() {
        let stop = AtomicBool::default();
        thread::scope(|scope| {
            scope.spawn(|| {
                thread::sleep(Duration::from_millis(75));
                stop.store(true, Ordering::Release);
            });
            let since = Instant::now();
            let result = output(Command::new("sleep").arg("15"), b"", &stop);
            assert_eq!(result.unwrap_err().to_string(), "interrupted");
            assert!(since.elapsed() < Duration::from_secs(2));
        });
    }
}
