//! 應用程式診斷政策屬於工作階段，不改變主機或助手權限。
use super::*;
pub(super) const MODE: &str = "Landroid/os/StrictMode;";
pub(super) const THREAD_BUILDER: &str = "Landroid/os/StrictMode$ThreadPolicy$Builder;";
pub(super) const VM_BUILDER: &str = "Landroid/os/StrictMode$VmPolicy$Builder;";
const THREAD: &str = "Landroid/os/StrictMode$ThreadPolicy;";
const VM: &str = "Landroid/os/StrictMode$VmPolicy;";
const READ: u64 = 1;
const WRITE: u64 = 2;
const NETWORK: u64 = 4;
const SLOW: u64 = 8;
const RESOURCE: u64 = 16;
const UNBUFFERED: u64 = 32;
const ALL: u64 = READ | WRITE | NETWORK | SLOW | RESOURCE | UNBUFFERED;
const VM_ALL: u64 = 0x3ff_0000;
const LOG: u64 = 256;
const DEATH: u64 = 512;
const LISTENER: u64 = 1024;
impl App {
    fn policy_copy(&mut self, from: u32, to: u32) -> Result<()> {
        let src = self.obj(from)?;
        let state = (src.scalar, src.id, src.listener);
        let limits = src.items.clone();
        self.charge(limits.len() * 4)?;
        let dst = self.obj_mut(to)?;
        dst.items = limits;
        (dst.scalar, dst.id, dst.listener) = state;
        Ok(())
    }
    fn thread_policy(&mut self) -> Result<u32> {
        if let Some(p) = self.thread_policies.get(&self.running_thread) {
            return Ok(*p);
        }
        Ok(self.static_field(&Member::new(THREAD, "LAX", THREAD))? as u32)
    }
    pub(super) fn deliver_violation(&mut self, task: u32) -> Result<u32> {
        let item = self.obj(task)?;
        let (listener, violation) = (item.listener, item.id);
        let thread = self.running_thread;
        let previous = self.thread_policy()?;
        let lax = self.static_field(&Member::new(THREAD, "LAX", THREAD))? as u32;
        self.thread_policies.insert(thread, lax);
        let result = self.invoke(
            &Member::new(
                "Landroid/os/StrictMode$OnThreadViolationListener;",
                "onThreadViolation",
                "(Landroid/os/strictmode/Violation;)V",
            ),
            &[listener, violation],
            0x72,
        );
        self.thread_policies.insert(thread, previous);
        result.map(|_| 0)
    }
    fn report_slow_call(&mut self, policy: u32, description: u32) -> Result<()> {
        let item = self.obj(policy)?;
        let (executor, listener) = (item.id, item.listener);
        let message = if description == 0 {
            String::new()
        } else {
            self.text(description)?
        };
        let violation = self.named("Landroid/os/strictmode/CustomViolation;", &message)?;
        self.capture_stack(violation)?;
        let task = self.named("Ljava/lang/Runnable;", "strict-mode")?;
        let obj = self.obj_mut(task)?;
        obj.id = violation;
        obj.listener = listener;
        if let Err(error) = self.invoke(
            &Member::new(
                "Ljava/util/concurrent/Executor;",
                "execute",
                "(Ljava/lang/Runnable;)V",
            ),
            &[executor, task],
            0x72,
        ) {
            if let Some(id) = exceptions::thrown_id(&error)
                && self.is_type(id, "Ljava/util/concurrent/RejectedExecutionException;")?
            {
                eprintln!("執行器拒絕 StrictMode 診斷回呼");
                return Ok(());
            }
            return Err(error);
        }
        Ok(())
    }
    pub(super) fn strict_mode(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (ty, name, sig) = (m.owner.as_str(), m.name.as_str(), m.sig.as_str());
        match (ty, name, sig, args) {
            (
                MODE,
                "getThreadPolicy" | "allowThreadDiskReads" | "allowThreadDiskWrites",
                "()Landroid/os/StrictMode$ThreadPolicy;",
                [],
            ) => {
                let old = self.thread_policy()?;
                let mask = match name {
                    "allowThreadDiskReads" => READ,
                    "allowThreadDiskWrites" => READ | WRITE,
                    _ => 0,
                };
                if self.obj(old)?.scalar & mask != 0 {
                    let p = self.named(THREAD, "")?;
                    self.policy_copy(old, p)?;
                    self.obj_mut(p)?.scalar &= !mask;
                    self.thread_policies.insert(self.running_thread, p);
                }
                Ok(old)
            }
            (MODE, "getVmPolicy", "()Landroid/os/StrictMode$VmPolicy;", []) => {
                if self.vm_policy == 0 {
                    self.vm_policy = self.static_field(&Member::new(VM, "LAX", VM))? as u32;
                }
                Ok(self.vm_policy)
            }
            (MODE, "setThreadPolicy", "(Landroid/os/StrictMode$ThreadPolicy;)V", [id])
            | (MODE, "setVmPolicy", "(Landroid/os/StrictMode$VmPolicy;)V", [id]) => {
                if *id == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少診斷政策");
                }
                if name == "setThreadPolicy" {
                    ensure!(self.obj(*id)?.ty == THREAD, "執行緒診斷政策型別不符");
                    self.thread_policies.insert(self.running_thread, *id);
                } else {
                    ensure!(self.obj(*id)?.ty == VM, "程序診斷政策型別不符");
                    self.vm_policy = *id;
                }
                Ok(0)
            }
            (THREAD_BUILDER | VM_BUILDER, "<init>", "()V", [_]) => Ok(0),
            (THREAD_BUILDER, "<init>", "(Landroid/os/StrictMode$ThreadPolicy;)V", [id, src])
            | (VM_BUILDER, "<init>", "(Landroid/os/StrictMode$VmPolicy;)V", [id, src]) => {
                if *src == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少診斷政策");
                }
                self.policy_copy(*src, *id)?;
                Ok(0)
            }
            (THREAD_BUILDER, "build", "()Landroid/os/StrictMode$ThreadPolicy;", [src])
            | (VM_BUILDER, "build", "()Landroid/os/StrictMode$VmPolicy;", [src]) => {
                let p = self.named(if ty == THREAD_BUILDER { THREAD } else { VM }, "")?;
                self.policy_copy(*src, p)?;
                let mask = &mut self.obj_mut(p)?.scalar;
                if *mask & (ALL | VM_ALL) != 0 && *mask & (LOG | DEATH | LISTENER) == 0 {
                    *mask |= LOG;
                }
                Ok(p)
            }
            (
                VM_BUILDER,
                "setClassInstanceLimit",
                "(Ljava/lang/Class;I)Landroid/os/StrictMode$VmPolicy$Builder;",
                [id, class, max],
            ) => {
                if *class == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少要檢查的類別");
                }
                if let Some(v) = self
                    .obj_mut(*id)?
                    .items
                    .chunks_exact_mut(2)
                    .find(|v| v[0] == *class)
                {
                    v[1] = *max
                } else {
                    self.charge(8)?;
                    self.obj_mut(*id)?.items.extend([*class, *max]);
                }
                self.obj_mut(*id)?.scalar |= 1 << 23;
                Ok(*id)
            }
            (VM_BUILDER, _, "()Landroid/os/StrictMode$VmPolicy$Builder;", [id]) => {
                let bit = match name {
                    "detectLeakedSqlLiteObjects" => 1 << 16,
                    "detectLeakedClosableObjects" => 1 << 17,
                    "detectActivityLeaks" => 1 << 18,
                    "detectLeakedRegistrationObjects" => 1 << 19,
                    "detectFileUriExposure" => 1 << 20,
                    "detectCleartextNetwork" => 1 << 21,
                    "detectContentUriWithoutPermission" => 1 << 22,
                    "detectUntaggedSockets" => 1 << 24,
                    "detectNonSdkApiUsage" => 1 << 25,
                    "detectAll" => VM_ALL & !(1 << 23),
                    "penaltyLog" => LOG,
                    "penaltyDeath" => DEATH,
                    _ => bail!("尚未支援程序診斷項目 {name}"),
                };
                self.obj_mut(*id)?.scalar |= bit;
                Ok(*id)
            }
            (
                VM_BUILDER,
                "penaltyListener",
                "(Ljava/util/concurrent/Executor;Landroid/os/StrictMode$OnVmViolationListener;)Landroid/os/StrictMode$VmPolicy$Builder;",
                [id, executor, listener],
            )
            | (
                THREAD_BUILDER,
                "penaltyListener",
                "(Ljava/util/concurrent/Executor;Landroid/os/StrictMode$OnThreadViolationListener;)Landroid/os/StrictMode$ThreadPolicy$Builder;",
                [id, executor, listener],
            ) => {
                if *executor == 0 || *listener == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "診斷回呼缺少參數");
                }
                let obj = self.obj_mut(*id)?;
                obj.id = *executor;
                obj.listener = *listener;
                obj.scalar |= LISTENER;
                Ok(*id)
            }
            (THREAD_BUILDER, _, "()Landroid/os/StrictMode$ThreadPolicy$Builder;", [id]) => {
                let mask = &mut self.obj_mut(*id)?.scalar;
                match name {
                    "penaltyLog" => *mask |= LOG,
                    "penaltyDeath" => *mask |= DEATH,
                    _ => {
                        let feature = name
                            .strip_prefix("detect")
                            .or_else(|| name.strip_prefix("permit"))
                            .context("未知的診斷動作")?;
                        let flag = match feature {
                            "DiskReads" => READ,
                            "DiskWrites" => WRITE,
                            "Network" => NETWORK,
                            "CustomSlowCalls" => SLOW,
                            "ResourceMismatches" => RESOURCE,
                            "UnbufferedIo" => UNBUFFERED,
                            "All" => ALL,
                            _ => bail!("尚未支援此診斷項目"),
                        };
                        if name.starts_with("detect") {
                            *mask |= flag;
                        } else {
                            *mask &= !flag;
                        }
                    }
                }
                Ok(*id)
            }
            (MODE, "noteSlowCall", "(Ljava/lang/String;)V", [description]) => {
                let p = self.thread_policy()?;
                let flags = self.obj(p)?.scalar;
                if flags & SLOW != 0 {
                    if flags & LOG != 0 {
                        eprintln!("StrictMode 偵測到耗時操作");
                    }
                    ensure!(flags & DEATH == 0, "診斷政策要求終止耗時操作");
                    if flags & LISTENER != 0 {
                        self.report_slow_call(p, *description)?;
                    }
                }
                Ok(0)
            }
            _ => bail!("尚未支援此診斷政策 API"),
        }
    }
}
