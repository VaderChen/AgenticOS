//! 控制項掛接前各有自己的觀察者，掛接後合併到視窗。
//! 每一輪只呼叫派送開始時已註冊的回呼，允許回呼內解除註冊。
use super::*;

const OBSERVER: &str = "Landroid/view/ViewTreeObserver;";
const EVENTS: [(&str, &str, &str); 7] = [
    (
        "OnGlobalFocusChangeListener",
        "onGlobalFocusChanged",
        "(Landroid/view/View;Landroid/view/View;)V",
    ),
    ("OnGlobalLayoutListener", "onGlobalLayout", "()V"),
    ("OnScrollChangedListener", "onScrollChanged", "()V"),
    ("OnPreDrawListener", "onPreDraw", "()Z"),
    ("OnDrawListener", "onDraw", "()V"),
    ("OnTouchModeChangeListener", "onTouchModeChanged", "(Z)V"),
    (
        "OnWindowFocusChangeListener",
        "onWindowFocusChanged",
        "(Z)V",
    ),
];

#[derive(Default)]
pub(super) struct Observers {
    // 鍵 0 代表視窗，其他鍵代表尚未掛接的控制項。
    views: HashMap<u32, u32>,
    live: HashMap<u32, [Vec<u32>; EVENTS.len()]>,
    layout: Vec<display::Layer>,
    pub(super) scrolled: bool,
}

impl App {
    pub(super) fn tree_observer(&mut self, view: u32) -> Result<u32> {
        let key = if view == 0 || self.obj(view)?.attached {
            0
        } else {
            view
        };
        if let Some(&id) = self.observers.views.get(&key) {
            return Ok(id);
        }
        let id = self.named(OBSERVER, "")?;
        self.observers.views.insert(key, id);
        self.observers.live.insert(id, Default::default());
        Ok(id)
    }
    pub(super) fn merge_observer(&mut self, view: u32) -> Result<()> {
        if let Some(old) = self.observers.views.remove(&view) {
            let window = self.tree_observer(0)?;
            let pending = self
                .observers
                .live
                .remove(&old)
                .context("找不到控制項觀察者")?;
            let current = self
                .observers
                .live
                .get_mut(&window)
                .context("找不到視窗觀察者")?;
            for (dst, src) in current.iter_mut().zip(pending) {
                dst.extend(src);
            }
        }
        Ok(())
    }
    pub(super) fn observer_call(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let id = *args.first().context("缺少觀察者")?;
        let alive = self.observers.live.contains_key(&id);
        if m.name == "isAlive" && m.sig == "()Z" {
            return Ok(alive.into());
        }
        if !alive {
            return self.exception("Ljava/lang/IllegalStateException;", "觀察者已合併");
        }
        let name = match m.name.as_str() {
            "removeGlobalOnLayoutListener" => "removeOnGlobalLayoutListener",
            other => other,
        };
        let add = name.starts_with("add");
        let event = name
            .strip_prefix("add")
            .or_else(|| name.strip_prefix("remove"))
            .context("不支援的畫面事件")?;
        let index = EVENTS
            .iter()
            .position(|e| e.0 == event)
            .context("不支援的畫面事件")?;
        ensure!(
            m.sig == format!("(Landroid/view/ViewTreeObserver${event};)V"),
            "畫面事件參數錯誤"
        );
        let listener = *args.get(1).context("缺少事件接收者")?;
        if add {
            if listener == 0 {
                return self.exception("Ljava/lang/NullPointerException;", "缺少事件接收者");
            }
            self.obj(listener)?;
            self.charge(4)?;
        }
        let listeners = &mut self.observers.live.get_mut(&id).context("觀察者無效")?[index];
        if add {
            listeners.push(listener)
        } else if let Some(i) = listeners.iter().position(|v| *v == listener) {
            listeners.remove(i);
        }
        Ok(0)
    }
    pub(super) fn window_focus(&mut self, focused: bool) -> Result<()> {
        if self.activity == 0 || self.window_focused == focused {
            return Ok(());
        }
        self.window_focused = focused;
        let flag = u32::from(focused);
        self.lifecycle(
            self.activity,
            "onWindowFocusChanged",
            "(Z)V",
            &[self.activity, flag],
        )?;
        self.dispatch_flag("onWindowFocusChanged", flag)
    }
    pub(super) fn set_touch_mode(&mut self, touch: bool) -> Result<()> {
        if touch == self.touch_mode {
            return Ok(());
        }
        self.touch_mode = touch;
        self.dispatch_flag("onTouchModeChanged", u32::from(touch))
    }
    fn dispatch_flag(&mut self, name: &str, flag: u32) -> Result<()> {
        self.dispatch_observer(name, &[flag])
    }
    pub(super) fn dispatch_observer(&mut self, name: &str, args: &[u32]) -> Result<()> {
        if let Some(window) = self.observers.views.get(&0) {
            let i = EVENTS
                .iter()
                .position(|e| e.1 == name)
                .context("未定義的視窗事件")?;
            let (event, method, sig) = EVENTS[i];
            let key = Member::new(
                &format!("Landroid/view/ViewTreeObserver${event};"),
                method,
                sig,
            );
            let mut params = vec![0];
            params.extend_from_slice(args);
            for id in self.observers.live[window][i].clone() {
                params[0] = id;
                self.invoke(&key, &params, 0x72)?;
            }
        }
        Ok(())
    }
    pub(super) fn dispatch_tree(&mut self, layout: &[display::Layer]) -> Result<bool> {
        let Some(&window) = self.observers.views.get(&0) else {
            return Ok(true);
        };
        let mut proceed = true;
        for (i, (event, method, sig)) in EVENTS.iter().enumerate() {
            if !sig.starts_with("()") {
                continue;
            }
            if *method == "onScrollChanged" && !std::mem::take(&mut self.observers.scrolled) {
                continue;
            }
            if *method == "onGlobalLayout" {
                if self.observers.layout == layout {
                    continue;
                }
                self.observers.layout.clear();
                self.observers.layout.extend_from_slice(layout);
            }
            let listeners = &self.observers.live[&window][i];
            if listeners.is_empty() {
                continue;
            }
            let key = Member::new(
                &format!("Landroid/view/ViewTreeObserver${event};"),
                method,
                sig,
            );
            for id in listeners.clone() {
                let value = self.invoke(&key, &[id], 0x72)?;
                if *method == "onPreDraw" && value == 0 {
                    proceed = false;
                }
            }
            if !proceed {
                break;
            }
        }
        Ok(proceed)
    }
}
