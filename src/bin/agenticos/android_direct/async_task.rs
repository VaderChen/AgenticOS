//! AsyncTask 重用工作階段的 Executor，結果與進度由主佇列派送。
//! DEX 因睡眠或等待暫停時，完成動作附在 doInBackground 的返回點。
use super::*;
pub(super) const TY: &str = "Landroid/os/AsyncTask;";
const STATUS: &str = "Landroid/os/AsyncTask$Status;";
const SERIAL: &str = "SERIAL_EXECUTOR";
const EXECUTOR: &str = "Ljava/util/concurrent/Executor;";
const RUNNABLE: &str = "Ljava/lang/Runnable;";
#[derive(Default)]
pub(super) struct Work {
    scheduled: bool,
    running: u32,
    cancelled: bool,
    posted: bool,
    finished: bool,
    params: u32,
}
impl App {
    pub(super) fn async_executor(&mut self, name: &str) -> Result<u32> {
        let field = Member::new(TY, name, EXECUTOR);
        if let Some(&id) = self.statics.get(&field) {
            return Ok(id as u32);
        }
        let id = if name == SERIAL {
            self.concurrent(
                &Member::new(
                    "Ljava/util/concurrent/Executors;",
                    "newSingleThreadExecutor",
                    "()Ljava/util/concurrent/ExecutorService;",
                ),
                &[],
            )?
        } else {
            self.concurrent(
                &Member::new(
                    "Ljava/util/concurrent/Executors;",
                    "newFixedThreadPool",
                    "(I)Ljava/util/concurrent/ExecutorService;",
                ),
                &[4],
            )?
        };
        self.statics.insert(field, id.into());
        Ok(id)
    }
    fn dispatch_async(&mut self, executor: u32, task: u32) -> Result<u32> {
        self.invoke(
            &Member::new(EXECUTOR, "execute", "(Ljava/lang/Runnable;)V"),
            &[executor, task],
            0x72,
        )?;
        Ok(0)
    }
    pub(super) fn async_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少非同步工作")?;
        match (m.name.as_str(), m.sig.as_str(), tail) {
            ("<init>", "()V", []) => {
                self.charge(80)?;
                ensure!(
                    self.async_tasks.insert(id, Work::default()).is_none(),
                    "重複初始化非同步工作"
                );
            }
            ("execute", "(Ljava/lang/Runnable;)V", []) => {
                let pool = self.async_executor(SERIAL)?;
                return self.dispatch_async(pool, id);
            }
            ("execute", "([Ljava/lang/Object;)Landroid/os/AsyncTask;", [_])
            | (
                "executeOnExecutor",
                "(Ljava/util/concurrent/Executor;[Ljava/lang/Object;)Landroid/os/AsyncTask;",
                [_, _],
            ) => {
                let pool = if tail.len() == 1 {
                    self.async_executor(SERIAL)?
                } else {
                    tail[0]
                };
                if pool == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少 Executor");
                }
                let work = self
                    .async_tasks
                    .get_mut(&id)
                    .context("非同步工作尚未初始化")?;
                if work.scheduled {
                    return self.exception(
                        "Ljava/lang/IllegalStateException;",
                        "非同步工作只能執行一次",
                    );
                }
                work.scheduled = true;
                work.params = *tail.last().unwrap();
                self.invoke(&Member::new(TY, "onPreExecute", "()V"), &[id], 0x6e)?;
                let runner = self.named(RUNNABLE, "")?;
                self.obj_mut(runner)?.listener = id;
                self.dispatch_async(pool, runner)?;
                return Ok(id);
            }
            ("run", "()V", []) if m.owner == RUNNABLE => {
                let job = self.obj(id)?.listener;
                let current = self.current_thread()?;
                let work = self.async_tasks.get_mut(&job).context("找不到非同步工作")?;
                if work.running != 0 || work.posted {
                    return Ok(0);
                }
                work.running = current;
                let params = work.params;
                let value = if work.cancelled {
                    Ok(0)
                } else {
                    self.invoke(
                        &Member::new(
                            TY,
                            "doInBackground",
                            "([Ljava/lang/Object;)Ljava/lang/Object;",
                        ),
                        &[job, params],
                        0x6e,
                    )
                };
                self.complete_async(job, value)?;
            }
            ("publishProgress", "([Ljava/lang/Object;)V", [progress]) => {
                if self
                    .async_tasks
                    .get(&id)
                    .is_some_and(|w| !w.cancelled && !w.posted)
                {
                    self.enqueue_main(concurrent::Task::Async(id, *progress, false), 0, false)?;
                }
            }
            ("cancel", "(Z)Z", [interrupt]) => {
                let work = self.async_tasks.get_mut(&id).context("找不到非同步工作")?;
                let accepted = !work.posted && !work.cancelled;
                work.cancelled = true;
                let running = work.running;
                if accepted && *interrupt != 0 && running != 0 {
                    self.concurrent(
                        &Member::new("Ljava/lang/Thread;", "interrupt", "()V"),
                        &[running],
                    )?;
                }
                return Ok(accepted.into());
            }
            ("getStatus", "()Landroid/os/AsyncTask$Status;", []) => {
                let work = self.async_tasks.get(&id).context("找不到非同步工作")?;
                let status = if work.finished {
                    "FINISHED"
                } else if work.scheduled {
                    "RUNNING"
                } else {
                    "PENDING"
                };
                return Ok(self.static_field(&Member::new(STATUS, status, STATUS))? as u32);
            }
            ("isCancelled", "()Z", []) => {
                return Ok(self
                    .async_tasks
                    .get(&id)
                    .is_some_and(|w| w.cancelled)
                    .into());
            }
            ("onCancelled", "(Ljava/lang/Object;)V", [_]) => {
                self.invoke(&Member::new(TY, "onCancelled", "()V"), &[id], 0x6e)?;
            }
            ("onPreExecute" | "onCancelled", "()V", [])
            | ("onPostExecute", "(Ljava/lang/Object;)V", [_])
            | ("onProgressUpdate", "([Ljava/lang/Object;)V", [_]) => {}
            _ => bail!("尚未支援此非同步工作操作"),
        }
        Ok(0)
    }
    pub(super) fn complete_async(&mut self, job: u32, mut result: Result<u64>) -> Result<u64> {
        if let Err(err) = &mut result
            && let Some(wait) = err.downcast_mut::<concurrent::Waiting>()
        {
            wait.completion(concurrent::Completion::Async(job))?;
            return result;
        }
        let value = u32::try_from(result?)?;
        let work = self.async_tasks.get_mut(&job).context("找不到背景工作")?;
        work.running = 0;
        work.params = 0;
        work.posted = true;
        self.enqueue_main(concurrent::Task::Async(job, value, true), 0, false)?;
        Ok(0)
    }
    pub(super) fn async_callback(&mut self, job: u32, value: u32, done: bool) -> Result<()> {
        let work = self.async_tasks.get(&job).context("找不到背景工作")?;
        if done {
            let callback = if work.cancelled {
                "onCancelled"
            } else {
                "onPostExecute"
            };
            self.invoke(
                &Member::new(TY, callback, "(Ljava/lang/Object;)V"),
                &[job, value],
                0x6e,
            )?;
            self.async_tasks.get_mut(&job).unwrap().finished = true;
        } else {
            self.invoke(
                &Member::new(TY, "onProgressUpdate", "([Ljava/lang/Object;)V"),
                &[job, value],
                0x6e,
            )?;
        }
        Ok(())
    }
}
