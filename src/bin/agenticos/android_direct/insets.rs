//! 依 Android 9 的 WindowInsets 實作。桌面沒有切口、系統列或裝飾區。
//! AOSP android-9.0.0_r61/core/java/android/view/WindowInsets.java 公開了
//! Rect 建構子和 CONSUMED，兩者標為 @hide，SDK 索引不包含這些宣告。
use super::*;
pub(super) const TYPE: &str = "Landroid/view/WindowInsets;";
pub(super) const EDGES: &str = "Landroid/graphics/Insets;";
pub(super) const BUILDER: &str = "Landroid/view/WindowInsets$Builder;";
pub(super) const KINDS: &str = "Landroid/view/WindowInsets$Type;";
const SYSTEM_BARS: u32 = 1 | 2 | 4 | 512;
type Declaration = (&'static str, &'static str, u32);
pub(super) fn extra_method(owner: &str) -> Option<Declaration> {
    (owner == TYPE).then_some(("<init>", "(Landroid/graphics/Rect;)V", 1))
}
pub(super) fn extra_field(owner: &str) -> Option<Declaration> {
    (owner == TYPE).then_some(("CONSUMED", TYPE, 0x19))
}
impl App {
    pub(super) fn edge_value(&mut self, edges: [u32; 4]) -> Result<u32> {
        let id = self.named(EDGES, "")?;
        self.view_mut(id)?.padding = edges;
        for (key, value) in ["left", "top", "right", "bottom"].into_iter().zip(edges) {
            self.charge(160)?;
            self.obj_mut(id)?
                .fields
                .insert(Member::new(EDGES, key, "I"), value.into());
        }
        Ok(id)
    }
    pub(super) fn edge_object(&mut self, edges: [u32; 4]) -> Result<u32> {
        if edges == [0; 4] {
            Ok(self.static_field(&Member::new(EDGES, "NONE", EDGES))? as u32)
        } else {
            self.edge_value(edges)
        }
    }
    pub(super) fn new_insets(&mut self, edges: [u32; 4], consumed: bool) -> Result<u32> {
        let id = self.named(TYPE, "")?;
        self.view_mut(id)?.padding = edges;
        self.obj_mut(id)?.scalar = consumed as u64;
        Ok(id)
    }
    pub(super) fn insets_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let name = m.name.as_str();
        if m.owner == KINDS && m.sig == "()I" {
            return Ok(match name {
                "statusBars" => 1,
                "navigationBars" => 2,
                "captionBar" => 4,
                "ime" => 8,
                "systemGestures" => 16,
                "mandatorySystemGestures" => 32,
                "tappableElement" => 64,
                "displayCutout" => 128,
                "systemOverlays" => 512,
                "systemBars" => SYSTEM_BARS,
                _ => bail!("未知的視窗邊界類別"),
            });
        }
        if m.owner == EDGES && name == "of" {
            return match (m.sig.as_str(), args) {
                ("(IIII)Landroid/graphics/Insets;", [l, t, r, b]) => {
                    self.edge_object([*l, *t, *r, *b])
                }
                ("(Landroid/graphics/Rect;)Landroid/graphics/Insets;", [rect]) => {
                    self.edge_object(self.edges(*rect)?.map(|v| v as u32))
                }
                _ => bail!("未知的邊距格式"),
            };
        }
        let (&id, tail) = args.split_first().context("缺少視窗邊界")?;
        let v = self.obj(id)?;
        let [left, top, right, bottom] = v.padding;
        let consumed = v.scalar != 0;
        let edges = match (name, m.sig.as_str(), tail) {
            ("<init>", "()V", []) if m.owner == BUILDER => ([0; 4], 1),
            ("build", "()Landroid/view/WindowInsets;", []) if m.owner == BUILDER => {
                return self.new_insets(v.padding, consumed);
            }
            (
                "setSystemWindowInsets",
                "(Landroid/graphics/Insets;)Landroid/view/WindowInsets$Builder;",
                [edges],
            ) if m.owner == BUILDER => {
                let value = self.obj(*edges)?.padding;
                self.view_mut(id)?.padding = value;
                self.obj_mut(id)?.scalar = 0;
                return Ok(id);
            }
            (
                "getInsets" | "getInsetsIgnoringVisibility",
                "(I)Landroid/graphics/Insets;",
                [mask],
            ) => {
                if name == "getInsetsIgnoringVisibility" && mask & 8 != 0 {
                    return self
                        .exception("Ljava/lang/IllegalArgumentException;", "無法預測輸入法邊界");
                }
                // 舊式四邊資料可區分頂端狀態列與側邊或底部導覽列。
                let nav = mask & 2 != 0;
                return self.edge_object([
                    if nav { left } else { 0 },
                    if mask & 1 != 0 { top } else { 0 },
                    if nav { right } else { 0 },
                    if nav { bottom } else { 0 },
                ]);
            }
            ("isVisible", "(I)Z", [mask]) => {
                let visible = (if top != 0 { 1 } else { 0 })
                    | (if left | right | bottom != 0 { 2 } else { 0 });
                return Ok((mask & !visible == 0).into());
            }
            ("getSystemWindowInsets", "()Landroid/graphics/Insets;", []) => {
                return self.edge_object(v.padding);
            }
            (
                "getStableInsets"
                | "getSystemGestureInsets"
                | "getMandatorySystemGestureInsets"
                | "getTappableElementInsets",
                "()Landroid/graphics/Insets;",
                [],
            ) => return self.edge_object([0; 4]),
            ("<init>", "(Landroid/view/WindowInsets;)V", [other]) => {
                let src = self.obj(*other)?;
                (src.padding, src.scalar)
            }
            ("<init>", "(Landroid/graphics/Rect;)V", [rect]) => {
                if *rect == 0 {
                    ([0; 4], 1)
                } else {
                    (self.edges(*rect)?.map(|n| n as u32), 0)
                }
            }
            ("equals", "(Ljava/lang/Object;)Z", [other]) => {
                return Ok((*other != 0
                    && self.obj(*other).is_ok_and(|o| {
                        o.ty == m.owner && o.padding == v.padding && o.scalar == v.scalar
                    }))
                .into());
            }
            ("hashCode", "()I", []) => {
                return Ok(v.padding.iter().fold(consumed as u32, |hash, side| {
                    hash.wrapping_mul(31).wrapping_add(*side)
                }));
            }
            ("isConsumed", "()Z", []) => return Ok(consumed as u32),
            ("getRoundedCorner", "(I)Landroid/view/RoundedCorner;", [_]) => return Ok(0),
            ("getDisplayCutout", "()Landroid/view/DisplayCutout;", []) => return Ok(0),
            ("hasStableInsets" | "isRound", "()Z", []) => return Ok(0),
            ("hasSystemWindowInsets" | "hasInsets", "()Z", []) => {
                return Ok((v.padding != [0; 4]) as u32);
            }
            ("getSystemWindowInsetLeft", "()I", []) => return Ok(left),
            ("getSystemWindowInsetTop", "()I", []) => return Ok(top),
            ("getSystemWindowInsetRight", "()I", []) => return Ok(right),
            ("getSystemWindowInsetBottom", "()I", []) => return Ok(bottom),
            (
                "getStableInsetLeft"
                | "getStableInsetTop"
                | "getStableInsetRight"
                | "getStableInsetBottom",
                "()I",
                [],
            ) => return Ok(0),
            ("consumeSystemWindowInsets", "()Landroid/view/WindowInsets;", []) => {
                return self.new_insets([0; 4], true);
            }
            (
                "consumeStableInsets" | "consumeDisplayCutout",
                "()Landroid/view/WindowInsets;",
                [],
            ) => return self.new_insets(v.padding, consumed),
            ("replaceSystemWindowInsets", "(IIII)Landroid/view/WindowInsets;", [l, t, r, b]) => {
                return self.new_insets([*l, *t, *r, *b], consumed);
            }
            (
                "replaceSystemWindowInsets",
                "(Landroid/graphics/Rect;)Landroid/view/WindowInsets;",
                [r],
            ) => return self.new_insets(self.edges(*r)?.map(|x| x as u32), consumed),
            _ => bail!("尚未支援此視窗邊界操作"),
        };
        self.view_mut(id)?.padding = edges.0;
        self.obj_mut(id)?.scalar = edges.1;
        Ok(0)
    }
}
