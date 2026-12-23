//! 只有 Java 例外會進入 APK 的 catch。主機錯誤、資源限額和不支援的操作仍會終止執行。
use super::*;
use native::{Emitter, Frame, RESULT, TARGET, TEMP};
use rd_dex::code::CodeItem;

#[derive(Debug)]
struct Thrown(u32, String);
impl std::fmt::Display for Thrown {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "未處理的 Java 例外 {}", self.1)
    }
}
impl std::error::Error for Thrown {}
pub(super) fn thrown_id(error: &anyhow::Error) -> Option<u32> {
    error.downcast_ref::<Thrown>().map(|e| e.0)
}
impl App {
    pub(super) fn throwable_text(&self, object: u32) -> Result<String> {
        let cause = self.obj(object)?;
        let class = cause
            .ty
            .strip_prefix('L')
            .unwrap_or(&cause.ty)
            .trim_end_matches(';')
            .replace('/', ".");
        Ok(if cause.text.is_empty() {
            class
        } else {
            format!("{class}: {}", cause.text)
        })
    }

    // 只保留 APK 的方法，不把主機呼叫堆疊或檔案路徑傳給程式。
    pub(super) fn capture_stack(&mut self, id: u32) -> Result<()> {
        let bytes = self
            .call_stack
            .iter()
            .map(|m| std::mem::size_of::<Member>() + m.owner.len() + m.name.len() + m.sig.len())
            .sum();
        self.charge(bytes)?;
        self.traces
            .insert(id, Rc::new(self.call_stack.iter().rev().cloned().collect()));
        Ok(())
    }
    pub(super) fn stack_trace(&mut self, id: u32) -> Result<u32> {
        let Some(frames) = self.traces.get(&id).cloned() else {
            let out = self.array("[Ljava/lang/StackTraceElement;", self.obj(id)?.items.len())?;
            self.obj_mut(out)?.items = self.obj(id)?.items.clone();
            return Ok(out);
        };
        self.trace_elements(&frames)
    }
    pub(super) fn trace_elements(&mut self, frames: &[Member]) -> Result<u32> {
        let out = self.array("[Ljava/lang/StackTraceElement;", frames.len())?;
        for (i, m) in frames.iter().enumerate() {
            let owner = dex::unqualified(&m.owner);
            let class = owner
                .strip_prefix('L')
                .unwrap_or(&owner)
                .trim_end_matches(';')
                .replace('/', ".");
            let element = self.named("Ljava/lang/StackTraceElement;", &class)?;
            let method = self.string(&m.name)?;
            self.obj_mut(element)?.listener = method;
            self.obj_mut(element)?.scalar = u64::from(u32::MAX);
            self.obj_mut(out)?.items[i] = element;
        }
        Ok(out)
    }
    pub(super) fn set_trace(&mut self, id: u32, array: u32) -> Result<u32> {
        if array == 0 || self.obj(array)?.items.contains(&0) {
            return self.exception("Ljava/lang/NullPointerException;", "堆疊元素不可為空");
        }
        let trace = self.obj(array)?;
        ensure!(
            trace.ty == "[Ljava/lang/StackTraceElement;"
                && trace.items.iter().all(|&v| self
                    .obj(v)
                    .is_ok_and(|e| e.ty == "Ljava/lang/StackTraceElement;")),
            "堆疊元素型別不符"
        );
        self.charge(trace.items.len() * 4)?;
        self.traces.remove(&id);
        self.obj_mut(id)?.items = self.obj(array)?.items.clone();
        Ok(0)
    }
    pub fn invocation_error<T>(&mut self, err: anyhow::Error) -> Result<T> {
        let Some(&Thrown(cause, _)) = err.downcast_ref::<Thrown>() else {
            return Err(err);
        };
        let id = self.named("Ljava/lang/reflect/InvocationTargetException;", "")?;
        self.capture_stack(id)?;
        self.obj_mut(id)?.listener = cause;
        self.throw(id)
    }
    pub fn throw<T>(&self, id: u32) -> Result<T> {
        Err(Thrown(id, self.exception_detail(id)?).into())
    }
    pub(super) fn exception_detail(&self, id: u32) -> Result<String> {
        let obj = self.obj(id)?;
        let msg = obj
            .text
            .chars()
            .filter(|ch| !ch.is_control())
            .take(256)
            .collect::<String>();
        let mut detail = format!("{} {msg}", obj.ty);
        // 協程或反射可能在截獲後把原物件從另一組呼叫堆疊再次拋出。
        if let Some(frames) = self.traces.get(&id)
            && frames.first() != self.call_stack.last()
        {
            for m in frames.iter().take(5) {
                detail.push_str(&format!("（{:.96}.{:.64}）", m.owner, m.name));
            }
        }
        let mut cause = obj.listener;
        // 展開包裝過的例外，僅使用工作階段的訊息並限制循環與長度。
        let mut seen = vec![id];
        while cause != 0 && seen.len() < 5 && !seen.contains(&cause) {
            let Ok(inner) = self.obj(cause) else { break };
            seen.push(cause);
            let reason = inner
                .text
                .chars()
                .filter(|c| !c.is_control())
                .take(160)
                .collect::<String>();
            detail.push_str(&format!("，原因 {} {reason}", inner.ty));
            if let Some(frames) = self.traces.get(&cause) {
                for m in frames.iter().take(3) {
                    detail.push_str(&format!("（{:.96}.{:.64}）", m.owner, m.name));
                }
            }
            cause = inner.listener;
        }
        Ok(detail)
    }
    pub fn exception<T>(&mut self, ty: &str, reason: &str) -> Result<T> {
        let id = self.named(ty, reason)?;
        self.capture_stack(id)?;
        self.throw(id)
    }
}

// 直接產生指向處理區的原生分支，處理地址只來自經過驗證的 DEX 指令邊界。
pub fn guarded(
    out: &mut Emitter,
    dex: &Dex,
    code: &CodeItem,
    pc: usize,
    branches: &mut usize,
    body: impl Fn(&mut Frame) -> Result<()> + 'static,
) -> Result<()> {
    let region = code.tries.partition_point(|t| t.start_addr <= pc as u32);
    if region == 0
        || pc
            >= code.tries[region - 1].start_addr as usize
                + code.tries[region - 1].insn_count as usize
    {
        out.helper(body);
        return Ok(());
    }
    let handler = code
        .handlers
        .get(region - 1)
        .context("找不到 DEX 例外處理區")?;
    *branches += handler.total_entries();
    ensure!(*branches <= 4096, "DEX 分支過多");
    let mut types = vec![];
    let mut targets = vec![];
    for &(ty, target) in &handler.typed {
        types.push(dex.ty(ty as usize)?);
        targets.push(target);
    }
    let all = handler.catch_all.is_some();
    targets.extend(handler.catch_all);
    out.helper(move |f| {
        f.r[TARGET] = 0;
        if let Err(error) = body(f) {
            let Some(&Thrown(id, _)) = error.downcast_ref::<Thrown>() else {
                return Err(error);
            };
            for (i, ty) in types.iter().enumerate() {
                if f.app.is_type(id, ty)? {
                    f.r[RESULT] = id;
                    f.r[TARGET] = i as u32 + 1;
                    return Ok(());
                }
            }
            if !all {
                return Err(error);
            }
            f.r[RESULT] = id;
            f.r[TARGET] = types.len() as u32 + 1;
        }
        Ok(())
    });
    for (i, target) in targets.into_iter().enumerate() {
        ensure!((target as usize) < code.insns.len(), "DEX 例外處理位置越界");
        out.constant(TEMP, i as u32 + 1);
        out.jump(pc, target as i32 - pc as i32, Some((0, TARGET, TEMP)))?;
    }
    Ok(())
}
