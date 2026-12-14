//! 前景對話和背景計畫的唯讀工作依可用槽位逐筆派送，回報保留檢查點原始索引。
use anyhow::{Result, ensure};
use std::{
    collections::VecDeque,
    panic::{RefUnwindSafe, catch_unwind},
    sync::{
        Condvar, LazyLock, Mutex,
        atomic::{AtomicBool, Ordering},
        mpsc,
    },
    time::Duration,
};

const RECHECK: Duration = Duration::from_millis(250);

#[derive(Default)]
struct State {
    active: usize,
    waiting: VecDeque<u64>,
    next_ticket: u64,
}

#[derive(Default)]
pub(super) struct Pool {
    state: Mutex<State>,
    changed: Condvar,
}

pub(super) static SHARED: LazyLock<Pool> = LazyLock::new(Pool::default);

pub(super) fn current_budget() -> (usize, usize) {
    crate::monitor::dispatch::current().sample_slots()
}

// 一個批次持有一份配額。保留後才寫派送紀錄，取樣、回報和讀負載都不持鎖。
// 提早返回時，先由 thread::scope 等待工作結束，再歸還尚未回報的名額。
struct Lease<'a> {
    pool: &'a Pool,
    held: usize,
    ticket: Option<u64>,
}

impl Lease<'_> {
    fn reserve(&mut self, limit: usize, wanted: usize) -> usize {
        let mut state = self.pool.state.lock().unwrap();
        let available = limit.saturating_sub(state.active);
        // 只為沒有名額的批次排隊。釋出名額時，喚醒順序不代表排隊順序。
        let count = if let Some(ticket) = self.ticket {
            if state.waiting.front() != Some(&ticket) || available == 0 {
                return 0;
            }
            state.waiting.pop_front();
            self.ticket = None;
            // 給後續批次各預留一席，多出的名額可一併派送。
            available
                .saturating_sub(state.waiting.len())
                .max(1)
                .min(wanted)
        } else {
            available.saturating_sub(state.waiting.len()).min(wanted)
        };
        if count > 0 {
            self.held += count;
            state.active += count;
            if state.active < limit && !state.waiting.is_empty() {
                self.pool.changed.notify_all();
            }
        } else if self.held == 0 {
            let ticket = state.next_ticket;
            state.next_ticket = ticket.wrapping_add(1);
            state.waiting.push_back(ticket);
            self.ticket = Some(ticket);
        }
        count
    }

    fn wait(&self, limit: usize) {
        let state = self.pool.state.lock().unwrap();
        // 回呼期間有名額釋出時不必再睡。逾時後重查取消狀態與硬體壓力。
        if state.active >= limit || state.waiting.front() != self.ticket.as_ref() {
            drop(self.pool.changed.wait_timeout(state, RECHECK).unwrap());
        }
    }

    fn release(&mut self, count: usize) {
        self.held -= count;
        self.pool.state.lock().unwrap().active -= count;
        self.pool.changed.notify_all();
    }
}

impl Drop for Lease<'_> {
    fn drop(&mut self) {
        if self.held > 0 || self.ticket.is_some() {
            let mut state = self.pool.state.lock().unwrap();
            state.active -= self.held;
            if let Some(ticket) = self.ticket {
                state.waiting.retain(|&id| id != ticket);
            }
            self.pool.changed.notify_all();
        }
    }
}

pub(super) fn schedule<T: Send>(
    pool: &Pool,
    pending: &[usize],
    stop: &AtomicBool,
    budget: impl FnMut() -> (usize, usize),
    sample: impl Fn(usize) -> T + Sync + RefUnwindSafe,
    report: &mut dyn FnMut(usize, T) -> Result<()>,
) -> Result<()> {
    let check = || {
        ensure!(!stop.load(Ordering::Acquire), "inspection_cancelled");
        Ok(())
    };
    dispatch(pool, pending, budget, sample, |event| {
        check()?;
        if let Event::Finished(index, result) = event {
            report(index, result)?;
        }
        Ok(true)
    })?;
    check()
}

pub(super) enum Event<'a, T> {
    Waiting,
    Starting(&'a [usize]),
    Finished(usize, T),
}

// Starting 回傳 false 會停止補位，但仍接收執行中的結果供前景對話存檔。
pub(super) fn dispatch<T: Send>(
    pool: &Pool,
    mut queue: &[usize],
    mut budget: impl FnMut() -> (usize, usize),
    sample: impl Fn(usize) -> T + Sync + RefUnwindSafe,
    mut notify: impl FnMut(Event<'_, T>) -> Result<bool>,
) -> Result<()> {
    let run =
        |index| catch_unwind(|| sample(index)).map_err(|_| anyhow::anyhow!("診斷執行緒異常結束"));
    let mut lease = Lease {
        pool,
        held: 0,
        ticket: None,
    };
    std::thread::scope(|scope| {
        let (tx, rx) = mpsc::channel();
        let mut running = 0;
        while queue.len() + running > 0 {
            // 沒有待派工作時不必再讀取主機負載。最後一筆可直接在計畫執行緒完成。
            let (limit, capacity) = match (queue.len(), running) {
                (0, _) => (0, 0),
                (1, 0) if pool.state.lock().unwrap().active == 0 => (1, 1),
                _ => budget(),
            };
            ensure!(
                limit <= capacity && (limit > 0 || queue.is_empty()),
                "invalid_sample_budget"
            );
            let wanted = limit.saturating_sub(running).min(queue.len());
            let count = if wanted > 0 {
                lease.reserve(limit, wanted)
            } else {
                0
            };
            if lease.ticket.is_some() {
                if !notify(Event::Waiting)? {
                    return Ok(());
                }
                lease.wait(limit);
                continue;
            }
            let (new, rest) = queue.split_at(count);
            if !new.is_empty() && !notify(Event::Starting(new))? {
                lease.release(count);
                queue = &[];
                continue;
            }
            queue = rest;
            for &index in new {
                let sender = tx.clone();
                let task = &run;
                if capacity == 1
                    || std::thread::Builder::new()
                        .spawn_scoped(scope, move || {
                            let _ = sender.send((index, task(index)));
                        })
                        .is_err()
                {
                    // 單槽或無法建立執行緒時，直接完成已登記的工作。
                    let result = run(index)?;
                    lease.release(1);
                    notify(Event::Finished(index, result))?;
                } else {
                    running += 1;
                }
            }
            if running == 0 {
                continue;
            }
            // 降載或其他批次占用名額且尚有待辦時定時重查，滿載和收尾都等待完成通知。
            let (index, result) = if !queue.is_empty() && (limit < capacity || running < limit) {
                match rx.recv_timeout(RECHECK) {
                    Ok(done) => done,
                    Err(mpsc::RecvTimeoutError::Timeout) => continue,
                    Err(error) => return Err(error.into()),
                }
            } else {
                rx.recv()?
            };
            running -= 1;
            lease.release(1);
            notify(Event::Finished(index, result?))?;
        }
        Ok(())
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::{Mutex, atomic::AtomicUsize};

    #[test]
    fn single_slot_dispatch_preserves_fifo_across_concurrent_cancellations() -> Result<()> {
        let pool = &Pool::default();
        let (ready, queued) = mpsc::channel();
        let (start, started) = mpsc::channel();
        std::thread::scope(|scope| -> Result<()> {
            let mut busy = Lease {
                pool,
                held: 0,
                ticket: None,
            };
            assert_eq!(busy.reserve(1, 1), 1);
            let mut jobs = Vec::new();
            for index in 0..8 {
                let (ready, start) = (ready.clone(), start.clone());
                jobs.push(scope.spawn(move || {
                    let mut waiting = false;
                    dispatch(
                        pool,
                        &[index],
                        || (1, 1),
                        |i| start.send(i).unwrap(),
                        |event| {
                            if matches!(event, Event::Waiting) && !waiting {
                                waiting = true;
                                ready.send(index)?;
                                return Ok(!matches!(index, 0 | 3 | 6));
                            }
                            Ok(true)
                        },
                    )
                }));
                assert_eq!(queued.recv_timeout(Duration::from_secs(5))?, index);
            }
            drop(busy);
            for job in jobs {
                job.join().unwrap()?;
            }
            Ok(())
        })?;
        assert_eq!(started.try_iter().collect::<Vec<_>>(), [1, 2, 4, 5, 7]);
        let state = pool.state.lock().unwrap();
        assert!(state.waiting.is_empty());
        assert_eq!(state.active, 0);
        Ok(())
    }

    #[test]
    fn recovered_capacity_reserves_one_slot_per_waiter() {
        let pool = Pool::default();
        let lease = || Lease {
            pool: &pool,
            held: 0,
            ticket: None,
        };
        let mut current = lease();
        let mut cancelled = lease();
        let mut first = lease();
        let mut second = lease();
        assert_eq!(current.reserve(1, 1), 1);
        for batch in [&mut cancelled, &mut first, &mut second] {
            assert_eq!(batch.reserve(1, 4), 0);
        }
        drop(cancelled);
        assert_eq!(second.reserve(4, 4), 0);
        assert_eq!(first.reserve(4, 4), 2);
        assert_eq!(current.reserve(4, 1), 0);
        assert_eq!(second.reserve(4, 4), 1);
        let state = pool.state.lock().unwrap();
        assert!(state.waiting.is_empty());
        assert_eq!(state.active, 4);
    }

    #[test]
    fn queued_batches_keep_order_when_a_later_waiter_wakes_first() {
        let pool = Pool::default();
        let lease = || Lease {
            pool: &pool,
            held: 0,
            ticket: None,
        };
        let mut busy = lease();
        let mut first = lease();
        let mut cancelled = lease();
        let mut last = lease();
        assert_eq!(busy.reserve(1, 1), 1);
        for batch in [&mut first, &mut cancelled, &mut last] {
            assert_eq!(batch.reserve(1, 1), 0);
        }
        drop(cancelled);
        busy.release(1);
        assert_eq!(last.reserve(1, 1), 0);
        assert_eq!(first.reserve(1, 1), 1);
        assert_eq!(busy.reserve(1, 1), 0);
        drop(first);
        assert_eq!(busy.reserve(1, 1), 0);
        assert_eq!(last.reserve(1, 1), 1);
        drop(last);
        assert_eq!(busy.reserve(1, 1), 1);
    }

    #[test]
    fn waiting_single_read_gets_slot_before_batch_refill() -> Result<()> {
        let pool = Pool::default();
        let stop = AtomicBool::new(false);
        let (ready, started) = mpsc::channel();
        let (release, gates): (Vec<_>, Vec<_>) = (0..2).map(|_| mpsc::channel()).unzip();
        let gates = gates.into_iter().map(Mutex::new).collect::<Vec<_>>();
        let seen = AtomicBool::new(false);
        let timeout = Duration::from_secs(5);
        std::thread::scope(|scope| -> Result<()> {
            let batch = scope.spawn(|| {
                schedule(
                    &pool,
                    &[0, 1, 2],
                    &stop,
                    || (2, 2),
                    |i| {
                        if i < 2 {
                            ready.send(()).unwrap();
                            gates[i].lock().unwrap().recv_timeout(timeout).unwrap();
                        } else {
                            assert!(seen.load(Ordering::Acquire));
                        }
                    },
                    &mut |_, ()| Ok(()),
                )
            });
            started.recv_timeout(timeout)?;
            started.recv_timeout(timeout)?;
            let mut waiting = false;
            dispatch(
                &pool,
                &[3],
                || (2, 2),
                |_| {
                    assert_eq!(pool.state.lock().unwrap().active, 2);
                    seen.store(true, Ordering::Release);
                    release[1].send(()).unwrap();
                },
                |event| {
                    if matches!(event, Event::Waiting) && !waiting {
                        waiting = true;
                        release[0].send(())?;
                    }
                    Ok(true)
                },
            )?;
            assert!(waiting);
            batch.join().unwrap()?;
            Ok(())
        })?;
        let state = pool.state.lock().unwrap();
        assert_eq!((state.active, state.waiting.len()), (0, 0));
        Ok(())
    }

    #[test]
    fn cancelled_wait_and_failed_checkpoint_release_reservations() -> Result<()> {
        let pool = Pool::default();
        let mut held = Lease {
            pool: &pool,
            held: 0,
            ticket: None,
        };
        assert_eq!(held.reserve(1, 1), 1);
        let stop = AtomicBool::new(false);
        let result = schedule(
            &pool,
            &[0],
            &stop,
            || {
                stop.store(true, Ordering::Release);
                (1, 1)
            },
            |_| panic!("已停止"),
            &mut |_, ()| Ok(()),
        );
        assert_eq!(result.unwrap_err().to_string(), "inspection_cancelled");
        assert_eq!(pool.state.lock().unwrap().waiting.len(), 0);
        drop(held);
        let result = dispatch(
            &pool,
            &[0, 1],
            || (2, 2),
            |_| panic!("未登記"),
            |event| {
                assert!(matches!(event, Event::Starting(_)));
                anyhow::bail!("checkpoint_failed")
            },
        );
        assert_eq!(result.unwrap_err().to_string(), "checkpoint_failed");
        assert_eq!(pool.state.lock().unwrap().active, 0);
        Ok(())
    }

    #[test]
    fn refill_while_first_read_is_still_waiting() -> Result<()> {
        // 索引 1 已存檔。索引 0 必須等索引 3 完成回報，固定分組會卡住。
        let (release, gate) = mpsc::channel();
        let gate = Mutex::new(gate);
        let mut order = Vec::new();
        schedule(
            &Pool::default(),
            &[0, 2, 3],
            &AtomicBool::new(false),
            || (2, 2),
            |i| {
                if i == 0 {
                    gate.lock()
                        .unwrap()
                        .recv_timeout(Duration::from_secs(5))
                        .unwrap();
                }
                i * 10
            },
            &mut |i, value| {
                assert_eq!(value, i * 10);
                order.push(i);
                if i == 3 {
                    release.send(())?;
                }
                Ok(())
            },
        )?;
        assert_eq!(order, [2, 3, 0]);
        Ok(())
    }

    #[test]
    fn pressure_recovery_starts_another_read_before_completion() -> Result<()> {
        let (release, gate) = mpsc::channel();
        let gate = Mutex::new(gate);
        let mut checks = 0;
        let mut order = Vec::new();
        schedule(
            &Pool::default(),
            &[1, 3],
            &AtomicBool::new(false),
            || {
                checks += 1;
                (checks.min(2), 2)
            },
            |i| {
                if i == 1 {
                    gate.lock()
                        .unwrap()
                        .recv_timeout(Duration::from_secs(5))
                        .unwrap();
                }
            },
            &mut |i, ()| {
                order.push(i);
                if i == 3 {
                    release.send(())?;
                }
                Ok(())
            },
        )?;
        assert_eq!(checks, 2);
        assert_eq!(order, [3, 1]);
        Ok(())
    }

    #[test]
    fn pressure_drop_in_slots_waits_for_active_reads() -> Result<()> {
        let (release, gate) = mpsc::channel();
        let gate = Mutex::new(gate);
        let mut order = Vec::new();
        let mut limit = 2;
        let completed = AtomicBool::new(false);
        schedule(
            &Pool::default(),
            &[0, 1, 2],
            &AtomicBool::new(false),
            || {
                let slots = limit;
                limit = 1;
                (slots, 2)
            },
            |i| {
                if i == 0 {
                    gate.lock()
                        .unwrap()
                        .recv_timeout(Duration::from_secs(5))
                        .unwrap();
                }
                if i == 2 {
                    assert!(completed.load(Ordering::Acquire));
                }
            },
            &mut |i, ()| {
                order.push(i);
                if i == 1 {
                    release.send(())?;
                }
                if i == 0 {
                    completed.store(true, Ordering::Release);
                }
                Ok(())
            },
        )?;
        assert_eq!(order, [1, 0, 2]);
        Ok(())
    }

    #[test]
    fn cancellation_and_report_failure_stop_refills() {
        for cancel in [true, false] {
            let stop = AtomicBool::new(false);
            let calls = AtomicUsize::new(0);
            let result = schedule(
                &Pool::default(),
                &[0, 1, 2, 3],
                &stop,
                || (2, 2),
                |_| {
                    calls.fetch_add(1, Ordering::Relaxed);
                },
                &mut |_, ()| {
                    ensure!(cancel, "report_failed");
                    stop.store(true, Ordering::Release);
                    Ok(())
                },
            );
            assert_eq!(calls.load(Ordering::Relaxed), 2);
            assert_eq!(
                result.unwrap_err().to_string(),
                if cancel {
                    "inspection_cancelled"
                } else {
                    "report_failed"
                }
            );
        }
    }

    #[test]
    fn single_remaining_read_skips_pressure_probe_and_worker_spawn() -> Result<()> {
        let owner = std::thread::current().id();
        let mut saved = None;
        schedule(
            &Pool::default(),
            &[3],
            &AtomicBool::new(false),
            || unreachable!(),
            |_| std::thread::current().id(),
            &mut |i, thread| {
                saved = Some((i, thread));
                Ok(())
            },
        )?;
        assert_eq!(saved, Some((3, owner)));
        Ok(())
    }

    #[cfg(target_os = "linux")]
    #[test]
    #[ignore = "限剩一至兩個程序名額、至少四個可用 CPU 的獨立 cgroup v2 測試容器"]
    fn live_task_limit_uses_caller_for_the_whole_batch() -> Result<()> {
        let budget = crate::monitor::dispatch::current();
        ensure!(budget.capacity == 4 && budget.reason == "cgroup_pids");
        let owner = std::thread::current().id();
        let mut saved = Vec::new();
        schedule(
            &Pool::default(),
            &[3, 1, 4, 2],
            &AtomicBool::new(false),
            current_budget,
            |_| std::thread::current().id(),
            &mut |i, thread| {
                ensure!(thread == owner);
                saved.push(i);
                Ok(())
            },
        )?;
        assert_eq!(saved, [3, 1, 4, 2]);
        Ok(())
    }

    #[cfg(target_os = "linux")]
    #[test]
    #[ignore = "限 256 MiB、至少四個可用 CPU 的獨立 cgroup v2 測試容器"]
    fn live_memory_recovery_refills_blocked_batch() -> Result<()> {
        use crate::monitor::dispatch::current;
        let group = std::path::Path::new("/sys/fs/cgroup");
        let read = |name: &str| -> Result<usize> {
            Ok(std::fs::read_to_string(group.join(name))?.trim().parse()?)
        };
        let max = read("memory.max")?;
        ensure!(max == 256 * 1024 * 1024 && current().workers == 4);
        let bytes = (max * 91 / 100)
            .checked_sub(read("memory.current")?)
            .unwrap();
        let mut memory = vec![0u8; bytes];
        for byte in memory.iter_mut().step_by(4096) {
            *byte = 1;
        }
        let hold = Mutex::new(Some(std::hint::black_box(memory)));
        let started = AtomicUsize::new(0);
        let (release, gate) = mpsc::channel();
        let gate = Mutex::new(gate);
        let mut budgets = Vec::new();
        let mut order = Vec::new();
        schedule(
            &Pool::default(),
            &[0, 1, 2],
            &AtomicBool::new(false),
            || {
                let now = current();
                budgets.push((now.workers, now.reason));
                (now.workers, now.capacity)
            },
            |index| {
                if index < 2 {
                    if started.fetch_add(1, Ordering::AcqRel) == 1 {
                        drop(hold.lock().unwrap().take());
                    }
                    gate.lock()
                        .unwrap()
                        .recv_timeout(Duration::from_secs(5))
                        .unwrap();
                }
            },
            &mut |index, ()| {
                order.push(index);
                if index == 2 {
                    release.send(())?;
                    release.send(())?;
                }
                Ok(())
            },
        )?;
        println!("實測並行預算 {budgets:?}，完成順序 {order:?}");
        assert_eq!(budgets.first(), Some(&(2, "cgroup_memory")));
        assert_eq!(budgets.last(), Some(&(4, "capacity")));
        assert_eq!(order[0], 2);
        Ok(())
    }
}
