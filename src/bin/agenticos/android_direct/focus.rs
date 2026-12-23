//! 依 ViewGroup 設定決定焦點先後。只在提出請求時走訪可見的子樹。
use super::*;

const BEFORE: u32 = 0x20000;
const AFTER: u32 = 0x40000;
const BLOCK: u32 = 0x60000;

impl App {
    pub(super) fn view_parent(&self, id: u32) -> u32 {
        self.view_ids
            .iter()
            .copied()
            .find(|&key| {
                let v = &self.objects[key as usize];
                v.children.contains(&id) || v.transitioning.contains(&id)
            })
            .unwrap_or(0)
    }
    fn focus_child(&self, root: u32) -> Result<u32> {
        if self.focus == 0 || self.focus == root {
            return Ok(0);
        }
        let mut stack = vec![(root, 0)];
        let mut seen = std::collections::HashSet::new();
        while let Some((id, first)) = stack.pop() {
            if id == self.focus {
                return Ok(first);
            }
            if !seen.insert(id) {
                continue;
            }
            ensure!(seen.len() <= 4096, "焦點子樹過大");
            for &child in &self.obj(id)?.children {
                stack.push((child, if id == root { child } else { first }))
            }
        }
        Ok(0)
    }
    fn focus_target(&self, id: u32, forward: bool) -> Result<u32> {
        let mut blocked = false;
        let mut ancestor = self.view_parent(id);
        for _ in 0..128 {
            if ancestor == 0 {
                break;
            }
            let parent = self.obj(ancestor)?;
            // 直接要求焦點時檢查目標本身的可見性，父層僅決定是否封鎖後代。
            if parent.descendant_focus == BLOCK {
                return Ok(0);
            }
            blocked |= parent.touch_blocks_focus;
            ancestor = self.view_parent(ancestor);
        }
        ensure!(ancestor == 0, "焦點層級過深");
        let mut stack = vec![(id, false, blocked)];
        let mut seen = std::collections::HashSet::new();
        while let Some((child, last, blocked)) = stack.pop() {
            let v = self.obj(child)?;
            if last {
                return Ok(child);
            }
            if v.hidden || !seen.insert(child) {
                continue;
            }
            ensure!(seen.len() <= 4096, "焦點子樹過大");
            let accepts = !v.disabled
                && (!blocked || v.focusable_in_touch || v.is_editor())
                && (v.focusable == 1 || v.focusable == 16 && (v.click.is_some() || v.is_editor()));
            if accepts {
                if v.descendant_focus != AFTER {
                    return Ok(child);
                }
                stack.push((child, true, blocked));
            }
            if v.descendant_focus == BLOCK {
                continue;
            }
            let blocked = blocked || v.touch_blocks_focus;
            if forward {
                stack.extend(v.children.iter().rev().map(|&id| (id, false, blocked)))
            } else {
                stack.extend(v.children.iter().map(|&id| (id, false, blocked)))
            }
        }
        Ok(0)
    }
    pub(super) fn focus_operation(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, tail) = args.split_first().context("缺少焦點控制項")?;
        match (m.name.as_str(), m.sig.as_str(), tail) {
            ("setDescendantFocusability", "(I)V", [value]) => {
                if !matches!(*value, BEFORE | AFTER | BLOCK) {
                    return self.exception(
                        "Ljava/lang/IllegalArgumentException;",
                        "無效的子控制項焦點順序",
                    );
                }
                self.view_mut(id)?.descendant_focus = *value;
            }
            ("getDescendantFocusability", "()I", []) => {
                return Ok(self.obj(id)?.descendant_focus.max(BEFORE));
            }
            ("getFocusedChild", "()Landroid/view/View;", []) => return self.focus_child(id),
            ("isFocused", "()Z", []) => return Ok((self.focus == id).into()),
            ("findFocus" | "hasFocus" | "clearFocus", _, []) => {
                let focused = self.focus == id || self.focus_child(id)? != 0;
                match m.name.as_str() {
                    "findFocus" => return Ok(if focused { self.focus } else { 0 }),
                    "hasFocus" => return Ok(focused.into()),
                    _ if focused => self.change_focus(0)?,
                    _ => (),
                }
            }
            ("requestFocus", "()Z" | "(I)Z" | "(ILandroid/graphics/Rect;)Z", _)
            | ("hasFocusable", "()Z", []) => {
                let target = self.focus_target(id, tail.first().is_none_or(|v| v & 2 != 0))?;
                if target != 0 && m.name == "requestFocus" {
                    self.change_focus(target)?;
                }
                return Ok((target != 0).into());
            }
            _ => bail!("尚未支援此焦點操作"),
        }
        Ok(0)
    }
}
