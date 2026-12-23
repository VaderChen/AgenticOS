//! 延遲載入的 ViewStub 保留原本的父容器、位置和版面參數。
use super::*;
pub(super) const TY: &str = "Landroid/view/ViewStub;";
#[derive(Default, Clone, Copy)]
pub(super) struct Stub {
    pub(super) layout: u32,
    pub(super) inflated_id: Option<u32>,
    pub(super) inflater: u32,
    pub(super) callback: u32,
    pub(super) child: u32,
}
impl App {
    pub(super) fn inflate_stub(&mut self, id: u32) -> Result<u32> {
        ensure!(self.platform_depth < 32, "延遲載入版面層級過深");
        let stub = self.obj(id)?.stub;
        let parent = self.view_parent(id);
        if parent == 0 {
            return self.exception("Ljava/lang/IllegalStateException;", "延遲載入需要父容器");
        }
        if stub.layout == 0 {
            return self.exception("Ljava/lang/IllegalArgumentException;", "缺少延遲載入的版面");
        }
        let inflater = if stub.inflater == 0 {
            self.layout_inflater(self.activity)?
        } else {
            stub.inflater
        };
        let child = self.inflate_with(inflater, stub.layout, 0, parent)?;
        if let Some(value) = stub.inflated_id.filter(|&v| v != u32::MAX) {
            self.obj_mut(child)?.id = value;
        }
        let params = self.obj(id)?.layout_params;
        let index = self
            .obj(parent)?
            .children
            .iter()
            .position(|&v| v == id)
            .context("原檢視不在父容器內")?;
        let group = "Landroid/view/ViewGroup;";
        self.invoke(
            &Member::new(group, "removeViewInLayout", "(Landroid/view/View;)V"),
            &[parent, id],
            0x6e,
        )?;
        self.invoke(
            &Member::new(
                group,
                "addView",
                "(Landroid/view/View;ILandroid/view/ViewGroup$LayoutParams;)V",
            ),
            &[parent, child, index as u32, params],
            0x6e,
        )?;
        self.view_mut(id)?.stub.child = child;
        self.invalidate_frame();
        if stub.callback != 0 {
            self.invoke(
                &Member::new(
                    "Landroid/view/ViewStub$OnInflateListener;",
                    "onInflate",
                    "(Landroid/view/ViewStub;Landroid/view/View;)V",
                ),
                &[stub.callback, id, child],
                0x72,
            )?;
        }
        Ok(child)
    }
    pub(super) fn stub_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let (&id, rest) = args.split_first().context("缺少延遲檢視")?;
        match (m.name.as_str(), m.sig.as_str(), rest) {
            ("<init>", "(Landroid/content/Context;)V", [_])
            | ("<init>", "(Landroid/content/Context;I)V", [_, _]) => {
                let v = self.view_mut(id)?;
                v.hidden = true;
                v.stub.layout = rest.get(1).copied().unwrap_or(0);
            }
            ("setVisibility", "(I)V", [vis]) => {
                let child = self.obj(id)?.stub.child;
                if child != 0 {
                    return self
                        .invoke(
                            &Member::new("Landroid/view/View;", "setVisibility", "(I)V"),
                            &[child, *vis],
                            0x6e,
                        )
                        .map(|n| n as u32);
                }
                self.view_mut(id)?.hidden = *vis != 0;
                self.view_mut(id)?.invisible = *vis == 4;
                if *vis == 0 || *vis == 4 {
                    self.inflate_stub(id)?;
                }
            }
            ("setLayoutResource", "(I)V", [value]) => self.view_mut(id)?.stub.layout = *value,
            ("getLayoutResource", "()I", []) => return Ok(self.obj(id)?.stub.layout),
            ("setInflatedId", "(I)V", [value]) => {
                self.view_mut(id)?.stub.inflated_id = Some(*value)
            }
            ("getInflatedId", "()I", []) => {
                return Ok(self.obj(id)?.stub.inflated_id.unwrap_or(u32::MAX));
            }
            ("setLayoutInflater", _, [value]) => self.view_mut(id)?.stub.inflater = *value,
            ("getLayoutInflater", _, []) => return Ok(self.obj(id)?.stub.inflater),
            ("setOnInflateListener", _, [value]) => self.view_mut(id)?.stub.callback = *value,
            ("inflate", "()Landroid/view/View;", []) => return self.inflate_stub(id),
            _ => bail!("未支援此延遲版面操作"),
        }
        Ok(0)
    }
}
