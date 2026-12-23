//! 工作階段內的檢視狀態。由 Java 自訂檢視決定是否呼叫父類別及走訪子樹。
use super::*;
pub(super) const ABS: &str = "Landroid/view/AbsSavedState;";
pub(super) const BASE: &str = "Landroid/view/View$BaseSavedState;";
const VIEW: &str = "Landroid/view/View;";
const STORE: &str = "Landroid/util/SparseArray;";
pub(super) const SIG: &str = "(Landroid/util/SparseArray;)V";
pub(super) const PARCELABLE: &str = "Landroid/os/Parcelable;";

impl App {
    pub(super) fn empty_view_state(&mut self) -> Result<u32> {
        let key = Member::new(ABS, "EMPTY_STATE", ABS);
        if let Some(&value) = self.statics.get(&key) {
            return Ok(value as u32);
        }
        let state = self.named(ABS, "")?;
        self.statics.insert(key, state.into());
        Ok(state)
    }
    fn state_enabled(&self, id: u32, key: &str) -> Result<bool> {
        Ok(self
            .obj(id)?
            .fields
            .get(&Member::new(VIEW, key, "Z"))
            .copied()
            .unwrap_or(1)
            != 0)
    }
    pub(super) fn view_hierarchy(&mut self, view: u32, name: &str, store: u32) -> Result<u32> {
        if store == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少檢視狀態清單");
        }
        ensure!(self.sparse.contains_key(&store), "無效的檢視狀態清單");
        ensure!(self.hierarchy_depth < 96, "檢視狀態階層過深");
        self.hierarchy_depth += 1;
        let result = self.view_hierarchy_inner(view, name, store);
        self.hierarchy_depth -= 1;
        result
    }
    fn view_hierarchy_inner(&mut self, view: u32, name: &str, store: u32) -> Result<u32> {
        let save = matches!(
            name,
            "saveHierarchyState" | "dispatchSaveInstanceState" | "dispatchFreezeSelfOnly"
        );
        let method = Member::new(
            VIEW,
            if save {
                "dispatchSaveInstanceState"
            } else {
                "dispatchRestoreInstanceState"
            },
            SIG,
        );
        if matches!(name, "saveHierarchyState" | "restoreHierarchyState") {
            self.invoke(&method, &[view, store], 0x6e)?;
            return Ok(0);
        }
        let id = self.obj(view)?.id;
        if id != 0 && id != u32::MAX {
            if save {
                if self.state_enabled(view, "SaveEnabled")? {
                    let state = self.invoke(
                        &Member::new(VIEW, "onSaveInstanceState", "()Landroid/os/Parcelable;"),
                        &[view],
                        0x6e,
                    )? as u32;
                    if state != 0 {
                        ensure!(
                            self.is_type(state, PARCELABLE)?,
                            "檢視狀態必須為 Parcelable"
                        );
                        self.sparse_api(
                            &Member::new(STORE, "put", "(ILjava/lang/Object;)V"),
                            &[store, id, state],
                        )?;
                    }
                }
            } else {
                let state = self.sparse_api(
                    &Member::new(STORE, "get", "(I)Ljava/lang/Object;"),
                    &[store, id],
                )? as u32;
                if state != 0 {
                    ensure!(self.is_type(state, PARCELABLE)?, "檢視狀態型別錯誤");
                    self.invoke(
                        &Member::new(VIEW, "onRestoreInstanceState", "(Landroid/os/Parcelable;)V"),
                        &[view, state],
                        0x6e,
                    )?;
                }
            }
        }
        if !matches!(name, "dispatchFreezeSelfOnly" | "dispatchThawSelfOnly") {
            for child in self.obj(view)?.children.clone() {
                if self.state_enabled(child, "SaveFromParentEnabled")? {
                    self.invoke(&method, &[child, store], 0x6e)?;
                }
            }
        }
        Ok(0)
    }
    pub(super) fn save_view_state(&mut self, view: u32) -> Result<u32> {
        let edit = self.is_type(view, "Landroid/widget/EditText;")?
            || self
                .obj(view)?
                .fields
                .get(&Member::new(VIEW, "FreezesText", "Z"))
                .copied()
                .unwrap_or(0)
                != 0;
        let button = self.is_type(view, "Landroid/widget/CompoundButton;")?;
        let v = self.obj(view)?;
        let (checked, scroll) = (v.checked, v.scroll);
        if !edit && !button && scroll == [0, 0] {
            return self.empty_view_state();
        }
        let text = if edit { v.text.clone() } else { String::new() };
        let id = self.named(BASE, &text)?;
        self.charge(8)?;
        let state = self.obj_mut(id)?;
        state.items = scroll.to_vec();
        state.scalar = u64::from(edit) | (u64::from(button) << 1) | (u64::from(checked) << 2);
        Ok(id)
    }
    pub(super) fn restore_view_state(&mut self, view: u32, id: u32) -> Result<u32> {
        if id == 0 || id == self.empty_view_state()? {
            return Ok(0);
        }
        if self.obj(id)?.ty != BASE {
            return self.exception(
                "Ljava/lang/IllegalArgumentException;",
                "還原的檢視狀態型別錯誤",
            );
        }
        let saved = self.obj(id)?;
        let flags = saved.scalar;
        let checked = flags & 4 != 0;
        let scroll = saved.items.as_slice().try_into().unwrap_or([0, 0]);
        if flags & 1 != 0 {
            let text = saved.text.clone();
            let old = self.obj(view)?.text.encode_utf16().count() as u32;
            let n = text.encode_utf16().count() as u32;
            self.edit_text(view, text, 0, old, n)?;
        }
        if flags & 2 != 0 {
            self.check_button(view, checked)?;
        }
        self.view_mut(view)?.scroll = scroll;
        self.invalidate_frame();
        Ok(0)
    }
}
