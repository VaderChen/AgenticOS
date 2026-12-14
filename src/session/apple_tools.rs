//! 原生對話的唯讀工具與桌面共用通道。工作執行緒只提交結果，由桌面迴圈統一寫入。
use crate::{
    agent::{
        MAX_PARALLEL_SAMPLES,
        local_tools::{APPLE_TOOL_FRAME, apple_tool_reply},
    },
    wire::{Frame, Input, Wire},
};
use anyhow::Result;
use std::{
    collections::VecDeque,
    sync::Arc,
    time::{Duration, Instant},
};

#[derive(Default)]
pub(super) struct Queue {
    pending: VecDeque<String>,
    running: usize,
}

impl Queue {
    pub(super) fn enqueue(&mut self, wire: &mut Wire, request: String) -> Result<()> {
        let Some((id, _)) = request.split_once('\t') else {
            return Ok(());
        };
        if uuid::Uuid::parse_str(id).is_err() {
            return Ok(());
        }
        // 原生端一次最多四筆，另容納取消後緊接著送來的一批。
        if self.running + self.pending.len() >= 2 * MAX_PARALLEL_SAMPLES {
            return wire.send(
                APPLE_TOOL_FRAME,
                &format!("{id}\t{{\"error\":\"工具忙碌，請稍後再試。\"}}"),
            );
        }
        self.pending.push_back(request);
        Ok(())
    }

    pub(super) fn next(&mut self, wire: &mut Wire) -> Result<Frame> {
        loop {
            if !self.pending.is_empty() {
                let limit = crate::monitor::dispatch::current().workers;
                self.fill(wire, limit, apple_tool_reply)?;
            }
            // 只有還有排隊工作且額度可能回升時才定時重查，閒置桌面不輪詢。
            let deadline = (!self.pending.is_empty() && self.running < MAX_PARALLEL_SAMPLES)
                .then(|| Instant::now() + Duration::from_millis(250));
            let input = match wire.next_input(deadline) {
                Err(e) if deadline.is_some() && e.kind() == std::io::ErrorKind::TimedOut => {
                    continue;
                }
                other => other?,
            };
            match input {
                Input::Guest(frame) => return Ok(frame),
                Input::Report(APPLE_TOOL_FRAME, _, reply) => {
                    self.running -= 1;
                    wire.send(APPLE_TOOL_FRAME, &reply?)?;
                }
                _ => {}
            }
        }
    }

    fn fill<F>(&mut self, wire: &mut Wire, limit: usize, work: F) -> Result<()>
    where
        F: Fn(&str) -> Option<String> + Clone + Send + std::panic::RefUnwindSafe + 'static,
    {
        while self.running < limit {
            let Some(request) = self.pending.pop_front() else {
                break;
            };
            let reply = wire.report_callback(APPLE_TOOL_FRAME, 0);
            let request = Arc::new(request);
            let task = {
                let request = request.clone();
                let work = work.clone();
                move || reply(Ok(run(&request, &work)))
            };
            if std::thread::Builder::new()
                .name("apple-tool".into())
                .spawn(task)
                .is_ok()
            {
                self.running += 1;
            } else {
                // 執行緒額度耗盡時仍能完成已接收的工具。
                wire.send(APPLE_TOOL_FRAME, &run(&request, &work))?;
            }
        }
        Ok(())
    }
}

fn run(
    request: &str,
    work: &(impl Fn(&str) -> Option<String> + std::panic::RefUnwindSafe),
) -> String {
    std::panic::catch_unwind(|| work(request))
        .ok()
        .flatten()
        .unwrap_or_else(|| {
            let id = request.split_once('\t').unwrap().0;
            format!("{id}\t{{\"error\":\"工具未完成。\"}}")
        })
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::wire::{read_frame, write_frame};
    use std::{
        os::unix::net::UnixStream,
        sync::{Mutex, mpsc},
        time::Duration,
    };

    #[test]
    fn slow_tool_does_not_block_desktop_or_shorter_reply() -> Result<()> {
        let (host, mut peer) = UnixStream::pair()?;
        let timeout = Duration::from_secs(5);
        peer.set_read_timeout(Some(timeout))?;
        let mut wire = Wire::new(host)?;
        let mut queue = Queue::default();
        let slow = format!("{}\tslow", uuid::Uuid::new_v4());
        let fast = format!("{}\tfast", uuid::Uuid::new_v4());
        queue.enqueue(&mut wire, slow.clone())?;
        queue.enqueue(&mut wire, fast.clone())?;
        let (signal, wait) = mpsc::channel::<()>();
        let wait = Arc::new(Mutex::new(wait));
        let (started, ready) = mpsc::channel();
        let worker = move |request: &str| {
            if request.ends_with("\tslow") {
                started.send(()).unwrap();
                wait.lock().unwrap().recv_timeout(timeout).ok()?;
            }
            Some(request.to_owned())
        };
        queue.fill(&mut wire, 1, worker.clone())?;
        ready.recv_timeout(timeout)?;
        assert_eq!((queue.running, queue.pending.len()), (1, 1));
        queue.fill(&mut wire, 2, worker)?;
        assert_eq!((queue.running, queue.pending.len()), (2, 0));
        let client = std::thread::spawn(move || -> Result<()> {
            let first = read_frame(&mut peer)?;
            assert_eq!((first.0, first.1), (APPLE_TOOL_FRAME, fast));
            write_frame(&mut peer, b'G', "zh-TW")?;
            let last = read_frame(&mut peer)?;
            assert_eq!((last.0, last.1), (APPLE_TOOL_FRAME, slow));
            write_frame(&mut peer, b'G', "en")?;
            Ok(())
        });
        assert_eq!(queue.next(&mut wire)?.1, "zh-TW");
        assert_eq!(queue.running, 1);
        signal.send(())?;
        assert_eq!(queue.next(&mut wire)?.1, "en");
        assert_eq!(queue.running, 0);
        client.join().unwrap()
    }

    #[test]
    fn overflow_only_rejects_the_new_request() -> Result<()> {
        let (host, mut peer) = UnixStream::pair()?;
        peer.set_read_timeout(Some(Duration::from_secs(2)))?;
        let mut wire = Wire::new(host)?;
        let mut queue = Queue::default();
        queue.enqueue(&mut wire, "invalid\tlist".into())?;
        assert!(queue.pending.is_empty());
        for _ in 0..2 * MAX_PARALLEL_SAMPLES {
            queue.enqueue(&mut wire, format!("{}\tlist", uuid::Uuid::new_v4()))?;
        }
        let saved = queue.pending.clone();
        let id = uuid::Uuid::new_v4();
        queue.enqueue(&mut wire, format!("{id}\tlist"))?;
        let Frame(kind, text) = read_frame(&mut peer)?;
        assert_eq!(kind, APPLE_TOOL_FRAME);
        let (tag, body) = text.split_once('\t').unwrap();
        assert_eq!(tag, id.to_string());
        assert!(serde_json::from_str::<serde_json::Value>(body)?["error"].is_string());
        assert_eq!(queue.pending, saved);
        Ok(())
    }
}
