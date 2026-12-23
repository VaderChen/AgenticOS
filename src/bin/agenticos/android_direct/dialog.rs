//! 對話框沿用一般 View 的顯示和事件處理，關閉時恢復原本畫面。
use super::*;

#[derive(Clone, Default)]
pub struct Builder {
    title: u32,
    message: u32,
    pub(super) view: u32,
    pub(super) window: u32,
    pub(super) screen: u32,
    buttons: [Option<(u32, u32)>; 3],
    cancel: u32,
    fixed: bool,
    outside: bool,
    shown: u32,
    dismissed: u32,
}

impl App {
    pub fn dialog(&mut self, name: &str, sig: &str, args: &[u32]) -> Result<u32> {
        let arg = |i: usize| args.get(i).copied().context("對話框參數不足");
        let id = arg(0)?;
        if name == "<init>"
            && matches!(
                sig,
                "(Landroid/content/Context;)V" | "(Landroid/content/Context;I)V"
            )
        {
            self.builders.insert(id, Builder::default());
            return Ok(0);
        }
        let text = if matches!(
            name,
            "setTitle"
                | "setMessage"
                | "setPositiveButton"
                | "setNegativeButton"
                | "setNeutralButton"
        ) {
            let param = arg(1)?;
            if sig.starts_with("(I") {
                let value = self.res_text(param)?;
                self.string(&value)?
            } else if sig.starts_with("(Ljava/lang/CharSequence;") {
                param
            } else {
                bail!("尚未支援此對話框文字型別")
            }
        } else {
            0
        };
        let config = self.builders.get_mut(&id).context("缺少對話框建構子")?;
        match name {
            "setTitle" => config.title = text,
            "setMessage" => config.message = text,
            "setView" if sig.starts_with("(Landroid/view/View;") => config.view = arg(1)?,
            "setPositiveButton" | "setNegativeButton" | "setNeutralButton" => {
                let index = match name {
                    "setPositiveButton" => 0,
                    "setNegativeButton" => 1,
                    _ => 2,
                };
                config.buttons[index] = Some((text, arg(2)?));
            }
            "setCancelable" => config.fixed = arg(1)? == 0,
            "setCanceledOnTouchOutside" if sig == "(Z)V" => {
                config.outside = arg(1)? != 0;
                if config.outside {
                    config.fixed = false;
                }
            }
            "setOnShowListener" => config.shown = arg(1)?,
            "setOnDismissListener" => config.dismissed = arg(1)?,
            "setOnCancelListener" => config.cancel = arg(1)?,
            "show" | "create" => {
                let spec = config.clone();
                let dialog = self.named("Landroid/app/AlertDialog;", "")?;
                self.builders.insert(dialog, spec);
                if name == "show" {
                    self.show_dialog(dialog)?;
                }
                return Ok(dialog);
            }
            _ => bail!("尚未支援此對話框操作"),
        }
        if let Some(state) = self.dialogs.iter_mut().find(|entry| entry.0 == id) {
            state.2 = (!config.fixed).then_some(config.cancel);
        }
        Ok(id)
    }
    pub(super) fn outside_dialog(&mut self, x: u32, y: u32) -> Result<bool> {
        let Some(&(dialog, _, Some(_))) = self.dialogs.last() else {
            return Ok(false);
        };
        let Some(spec) = self.builders.get(&dialog) else {
            return Ok(false);
        };
        if !spec.outside || spec.screen != self.root {
            return Ok(false);
        }
        let [l, t, w, h] = self.obj(self.root)?.bounds;
        if w != 0 && h != 0 && (x.wrapping_sub(l) >= w || y.wrapping_sub(t) >= h) {
            self.cancel_dialog(dialog)?;
            return Ok(true);
        }
        Ok(false)
    }
    fn notify_dialog(&mut self, id: u32, listener: u32, what: &str) -> Result<()> {
        if listener != 0 {
            ensure!(self.platform_depth < 32, "對話框回呼過深");
            let method = Member::new(
                &format!("Landroid/content/DialogInterface$On{what}Listener;"),
                &format!("on{what}"),
                "(Landroid/content/DialogInterface;)V",
            );
            self.invoke(&method, &[listener, id], 0x72)?;
        }
        Ok(())
    }
    pub(super) fn dialog_title(&self) -> Option<&str> {
        let dialog = self.dialogs.last()?.0;
        let title = self.builders.get(&dialog)?.title;
        Some(self.obj(title).ok().map_or("", |label| label.text.as_str()))
    }
    pub(super) fn show_dialog(&mut self, dialog: u32) -> Result<()> {
        if self.dialogs.iter().any(|d| d.0 == dialog) {
            return Ok(());
        }
        let spec = self.builders.get(&dialog).context("找不到對話框")?.clone();
        let screen = self.named("Landroid/widget/LinearLayout;", "")?;
        self.builders.get_mut(&dialog).unwrap().screen = screen;
        if spec.window != 0 {
            self.view_mut(screen)?.background = self.obj(spec.window)?.background;
        }
        for label in [spec.title, spec.message] {
            if label != 0 {
                let content = self.obj(label)?.text.clone();
                let child = self.named("Landroid/widget/TextView;", &content)?;
                self.view_mut(screen)?.children.push(child);
            }
        }
        if spec.view != 0 {
            self.obj(spec.view)?;
            self.view_mut(screen)?.children.push(spec.view);
        }
        for (i, button) in spec.buttons.into_iter().enumerate() {
            if let Some((label, listener)) = button {
                let value = self.obj(label)?.text.clone();
                let btn = self.named("Landroid/widget/Button;", &value)?;
                let b = self.view_mut(btn)?;
                b.click = Some((listener, "onClick".into()));
                b.dialog = Some((dialog, (-1 - i as i32) as u32));
                self.view_mut(screen)?.children.push(btn);
            }
        }
        ensure!(self.dialogs.len() < 16, "對話框過多");
        self.dialogs.push((
            dialog,
            self.root,
            if spec.fixed { None } else { Some(spec.cancel) },
        ));
        self.root = screen;
        self.notify_dialog(dialog, spec.shown, "Show")
    }
    pub(super) fn managed_dialog(&mut self, id: u32, code: u32, op: &str) -> Result<()> {
        let key = (id, code);
        if op != "showDialog" {
            if let Some(&dialog) = self.managed_dialogs.get(&key) {
                self.dismiss(dialog)?;
                if op == "removeDialog" {
                    self.managed_dialogs.remove(&key);
                }
            } else if op == "dismissDialog" {
                return self.exception("Ljava/lang/IllegalArgumentException;", "對話框未建立");
            }
            return Ok(());
        }
        let dialog = if let Some(&d) = self.managed_dialogs.get(&key) {
            d
        } else {
            let method = Member::new(
                "Landroid/app/Activity;",
                "onCreateDialog",
                "(I)Landroid/app/Dialog;",
            );
            let d = self.invoke(&method, &[id, code], 0x6e)? as u32;
            ensure!(self.builders.contains_key(&d), "應用程式沒有建立對話框");
            self.managed_dialogs.insert(key, d);
            d
        };
        self.lifecycle(
            id,
            "onPrepareDialog",
            "(ILandroid/app/Dialog;)V",
            &[id, code, dialog],
        )?;
        self.show_dialog(dialog)
    }
    pub(super) fn cancel_dialog(&mut self, dialog: u32) -> Result<()> {
        self.close_dialog(dialog, true)
    }
    pub fn dismiss(&mut self, id: u32) -> Result<()> {
        self.close_dialog(id, false)
    }
    fn close_dialog(&mut self, id: u32, cancel: bool) -> Result<()> {
        if let Some(index) = self.dialogs.iter().position(|d| d.0 == id) {
            let (_, underlying, _) = self.dialogs.remove(index);
            // 按鈕回呼可能先開啟下一個對話框。關閉原對話框時一併修正返回目標。
            if let Some(next) = self.dialogs.get_mut(index) {
                next.1 = underlying;
            } else {
                self.root = underlying;
                self.focus = 0;
            }
            if let Some(spec) = self.builders.get(&id) {
                let (on_cancel, on_dismiss) = (spec.cancel, spec.dismissed);
                if cancel {
                    self.notify_dialog(id, on_cancel, "Cancel")?
                }
                self.notify_dialog(id, on_dismiss, "Dismiss")?;
            }
        }
        Ok(())
    }
    pub(super) fn check_button(&mut self, id: u32, checked: bool) -> Result<()> {
        let obj = self.view_mut(id)?;
        if obj.checked == checked {
            return Ok(());
        }
        obj.checked = checked;
        self.refresh_state_animator(id)?;
        let obj = self.view_mut(id)?;
        let listener = obj.checked_listener;
        if listener == 0 || obj.notifying_checked {
            return Ok(());
        }
        obj.notifying_checked = true;
        let callback = Member::new(
            "Landroid/widget/CompoundButton$OnCheckedChangeListener;",
            "onCheckedChanged",
            "(Landroid/widget/CompoundButton;Z)V",
        );
        let result = self.invoke(&callback, &[listener, id, checked as u32], 0x72);
        self.view_mut(id)?.notifying_checked = false;
        result.map(|_| ())
    }
    pub fn perform_click(&mut self, id: u32) -> Result<bool> {
        if self.obj(id)?.disabled {
            return Ok(false);
        }
        if let Some(&action) = self.preference_ui.actions.get(&id) {
            return self.click_preference(action);
        }
        let toggle = self.obj(id)?.is_toggle();
        if toggle {
            self.check_button(id, !self.obj(id)?.checked)?;
        }
        let Some((listener, name)) = self.obj(id)?.click.clone() else {
            return Ok(toggle || self.item_event(id, false)?);
        };
        if let Some((dialog, button)) = self.obj(id)?.dialog {
            if listener != 0 {
                let key = Member::new(
                    &self.obj(listener)?.ty,
                    &name,
                    "(Landroid/content/DialogInterface;I)V",
                );
                self.invoke(&key, &[listener, dialog, button], 0x6e)?;
            }
            self.dismiss(dialog)?;
        } else {
            let key = Member::new(&self.obj(listener)?.ty, &name, "(Landroid/view/View;)V");
            self.invoke(&key, &[listener, id], 0x6e)?;
        }
        Ok(true)
    }
}
