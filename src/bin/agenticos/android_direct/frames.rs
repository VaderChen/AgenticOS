//! 桌面只有一條主佇列。沒有硬體垂直同步訊號時，以單調時鐘限制回呼頻率。
use super::*;
use std::time::{Duration, Instant};

const FRAME_INTERVAL: Duration = Duration::from_nanos(16_666_667);
const CALLBACK: &str = "Landroid/view/Choreographer$FrameCallback;";

#[derive(Default)]
pub(super) struct Frames {
    choreographer: u32,
    after: Option<Instant>,
    pub(super) redraw: Option<Instant>,
    pending: Vec<(Instant, Callback)>,
}
#[derive(Clone, Copy, PartialEq, Eq)]
enum Callback {
    Frame(u32),
    Animator(u32, u64),
    View(u32, u32, u32),
}

impl App {
    pub(super) fn queue_animator(&mut self, id: u32, token: u64) -> Result<()> {
        self.frames
            .pending
            .retain(|(_, task)| !matches!(task,Callback::Animator(key,_) if *key==id));
        ensure!(self.frames.pending.len() < 4096, "畫格佇列過長");
        self.frames
            .pending
            .push((Instant::now(), Callback::Animator(id, token)));
        Ok(())
    }
    pub(super) fn post_animation(&mut self, view: u32, task: u32, delay: i64) -> Result<()> {
        self.schedule_view_task(view, task, delay, 0)
    }
    pub(super) fn schedule_view_task(
        &mut self,
        view: u32,
        task: u32,
        delay: i64,
        drawable: u32,
    ) -> Result<()> {
        self.obj(view)?;
        self.obj(task)?;
        ensure!(self.frames.pending.len() < 4096, "畫格佇列過長");
        let due = Instant::now()
            .checked_add(Duration::from_millis(delay.max(0) as u64))
            .context("畫格延遲時間過長")?;
        self.frames
            .pending
            .push((due, Callback::View(view, task, drawable)));
        Ok(())
    }
    pub(super) fn change_drawable(&mut self, view: u32, old: u32, new: u32) -> Result<()> {
        if old == new {
            return Ok(());
        }
        if old != 0 {
            self.cancel_drawable(view, old, None);
            if self.obj(old)?.drawable_callback == view {
                self.view_mut(old)?.drawable_callback = 0;
            }
        }
        if new != 0 {
            self.view_mut(new)?.drawable_callback = view;
        }
        Ok(())
    }
    pub(super) fn cancel_animation(&mut self, view: u32, task: u32) {
        self.frames
            .pending
            .retain(|&(_, pending)| pending != Callback::View(view, task, 0));
    }
    pub(super) fn cancel_drawable(&mut self, view: u32, drawable: u32, runnable: Option<u32>) {
        self.frames.pending.retain(|&(_,pending)| !matches!(pending,Callback::View(v,t,d) if v==view&&d==drawable&&d!=0&&runnable.is_none_or(|r|t==r)));
    }
    pub(super) fn frame_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        match (m.name.as_str(), m.sig.as_str(), args) {
            ("getInstance", "()Landroid/view/Choreographer;", []) => {
                if self.frames.choreographer == 0 {
                    self.frames.choreographer = self.named(&m.owner, "")?;
                }
                return Ok(self.frames.choreographer);
            }
            (
                "removeFrameCallback",
                "(Landroid/view/Choreographer$FrameCallback;)V",
                [_, callback],
            ) => {
                self.frames
                    .pending
                    .retain(|&(_, task)| task != Callback::Frame(*callback));
            }
            ("postFrameCallback", "(Landroid/view/Choreographer$FrameCallback;)V", [_, _])
            | (
                "postFrameCallbackDelayed",
                "(Landroid/view/Choreographer$FrameCallback;J)V",
                [_, _, _, _],
            ) => {
                let callback = args[1];
                self.obj(callback)?;
                let delay = if args.len() == 4 {
                    let ms = (u64::from(args[2]) | (u64::from(args[3]) << 32)) as i64;
                    Duration::from_millis(ms.max(0) as u64)
                } else {
                    Duration::ZERO
                };
                let due = Instant::now()
                    .checked_add(delay)
                    .context("畫格延遲時間過長")?;
                ensure!(self.frames.pending.len() < 4096, "畫格佇列過長");
                self.frames.pending.push((due, Callback::Frame(callback)));
            }
            _ => bail!("尚未支援此畫格操作"),
        }
        Ok(0)
    }
    // 連續命令列輸入也要遵守畫格間隔。若上一個畫格曾派送回呼，
    // 等到下一次可派送時間，避免在新畫面提交前就擷取舊像素。
    pub(super) fn await_frame_boundary(&self) {
        if let Some(at) = self.frames.after {
            let wait = at.saturating_duration_since(Instant::now());
            if !wait.is_zero() {
                std::thread::sleep(wait.min(FRAME_INTERVAL));
            }
        }
    }
    pub(super) fn frame_callbacks(&mut self) -> Result<()> {
        let now = Instant::now();
        let frames = &mut self.frames;
        if frames.pending.is_empty() || frames.after.is_some_and(|t| now < t) {
            return Ok(());
        }
        frames.pending.sort_by_key(|&(t, _)| t);
        let n = frames.pending.partition_point(|&(t, _)| t <= now);
        if n == 0 {
            return Ok(());
        }
        frames.after = Some(now + FRAME_INTERVAL);
        let tasks = frames.pending.drain(..n).collect::<Vec<_>>();
        let time = self.api_wide(&Member::new("Ljava/lang/System;", "nanoTime", "()J"), &[])?;
        let key = Member::new(CALLBACK, "doFrame", "(J)V");
        for (due, callback) in tasks {
            match callback {
                Callback::Animator(id, token) => self.animator_frame(id, token)?,
                Callback::Frame(task) => {
                    self.invoke(&key, &[task, time as u32, (time >> 32) as u32], 0x72)?;
                }
                Callback::View(view, task, _) if self.obj(view)?.attached => {
                    self.invoke(
                        &Member::new("Ljava/lang/Runnable;", "run", "()V"),
                        &[task],
                        0x72,
                    )?;
                }
                Callback::View(..) => {
                    ensure!(self.frames.pending.len() < 4096, "畫格佇列過長");
                    self.frames.pending.push((due, callback));
                }
            }
        }
        Ok(())
    }
    pub(super) fn invalidate_frame(&mut self) {
        self.frames
            .redraw
            .get_or_insert_with(|| Instant::now() + FRAME_INTERVAL);
    }
    pub(super) fn next_redraw(&self) -> Option<Instant> {
        let frame = self
            .frames
            .pending
            .iter()
            .filter(|(_, callback)| match callback {
                Callback::Frame(_) | Callback::Animator(..) => true,
                Callback::View(view, _, _) => self.obj(*view).is_ok_and(|v| v.attached),
            })
            .map(|&(t, _)| t)
            .min()
            .map(|t| self.frames.after.map_or(t, |bound| bound.max(t)));
        self.delayed
            .iter()
            .map(|&(t, _)| t)
            .chain(frame)
            .chain(self.frames.redraw)
            .chain(self.next_worker_wake())
            .chain(self.next_service_wake())
            .chain((!self.pending.is_empty()).then(Instant::now))
            .chain(self.down.and_then(|press| press.deadline))
            .chain(self.gesture_wake())
            .min()
    }
}

// 等到有完整事件可讀或排程到期。開始讀封包後不因計時器丟棄半個封包。
pub(super) fn timer_due(channel: &UnixStream, deadline: Instant) -> Result<bool> {
    use std::os::fd::AsRawFd;
    let mut fd = libc::pollfd {
        fd: channel.as_raw_fd(),
        events: libc::POLLIN,
        revents: 0,
    };
    loop {
        let remaining = deadline.saturating_duration_since(Instant::now());
        let millis = remaining
            .as_nanos()
            .div_ceil(1_000_000)
            .min(i32::MAX as u128) as i32;
        let n = unsafe { libc::poll(&mut fd, 1, millis) };
        if n > 0 {
            return Ok(false);
        }
        if n == 0 && Instant::now() >= deadline {
            return Ok(true);
        }
        if n < 0 {
            let err = std::io::Error::last_os_error();
            if err.kind() != std::io::ErrorKind::Interrupted {
                return Err(err.into());
            }
        }
    }
}

#[cfg(test)]
#[test]
fn input_and_timer() -> Result<()> {
    let (mut sender, receiver) = UnixStream::pair()?;
    ensure!(timer_due(
        &receiver,
        Instant::now() + Duration::from_millis(1)
    )?);
    sender.write_all(&[1])?;
    ensure!(!timer_due(&receiver, Instant::now())?);
    Ok(())
}
