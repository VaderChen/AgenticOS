//! 取樣時以區段終點的插值器處理該段進度。
use super::*;

pub(super) const KEY: &str = "Landroid/animation/Keyframe;";
impl App {
    pub(super) fn key_api(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let (&id, tail) = args.split_first().context("缺少關鍵畫格")?;
        match (m.name.as_str(), m.sig.as_str(), tail) {
            ("ofFloat", "(FF)Landroid/animation/Keyframe;", [value])
            | ("ofInt", "(FI)Landroid/animation/Keyframe;", [value]) => {
                let frame = self.named(KEY, "")?;
                let v = self.obj_mut(frame)?;
                v.id = if m.name == "ofFloat" { 1 } else { 2 };
                v.scalar = u64::from(id) << 32 | u64::from(*value);
                return Ok(frame.into());
            }
            ("getFraction", "()F", []) => return Ok(self.obj(id)?.scalar >> 32),
            ("setFraction", "(F)V", [fraction]) => {
                let v = self.obj_mut(id)?;
                v.scalar = (u64::from(*fraction) << 32) | (v.scalar & 0xffff_ffff);
            }
            ("getValue", "()Ljava/lang/Object;", []) => {
                let v = self.obj(id)?;
                return self
                    .box_result(if v.id == 1 { "F" } else { "I" }, v.scalar & 0xffffffff)
                    .map(u64::from);
            }
            ("hasValue", "()Z", []) => return Ok(1),
            ("getInterpolator", "()Landroid/animation/TimeInterpolator;", []) => {
                return Ok(self.obj(id)?.listener.into());
            }
            ("setInterpolator", "(Landroid/animation/TimeInterpolator;)V", [it]) => {
                self.obj_mut(id)?.listener = *it
            }
            ("clone", "()Landroid/animation/Keyframe;", []) => {
                let frame = self.named(KEY, "")?;
                let v = self.obj(id)?;
                let data = (v.id, v.scalar, v.listener);
                let out = self.obj_mut(frame)?;
                (out.id, out.scalar, out.listener) = data;
                return Ok(frame.into());
            }
            _ => bail!("尚未支援此關鍵畫格操作"),
        }
        Ok(0)
    }
    pub(super) fn key_holder(&mut self, key: u32, array: u32) -> Result<u64> {
        let a = self.obj(array)?;
        if a.items.len() < 2 {
            return self.exception(
                "Ljava/lang/IllegalArgumentException;",
                "至少需要兩個關鍵畫格",
            );
        }
        ensure!(a.items.len() <= 4096, "關鍵畫格過多");
        let kind = self.obj(a.items[0])?.id;
        let mut keys = Vec::new();
        let mut values = Vec::new();
        let mut last = f32::NEG_INFINITY;
        for frame in &a.items {
            let f = self.obj(*frame)?;
            let time = f32::from_bits((f.scalar >> 32) as u32);
            if f.ty != KEY || f.id != kind || !time.is_finite() || time < last {
                return self.exception(
                    "Ljava/lang/IllegalArgumentException;",
                    "關鍵畫格型別或順序不符",
                );
            }
            last = time;
            keys.push((time, f.listener));
            values.push(f.scalar as u32);
        }
        let name = self.text(key)?;
        let id = self.named(HOLDER, &name)?;
        self.new_animator(id)?;
        self.charge(keys.len() * 12)?;
        let state = self.animators.get_mut(&id).unwrap();
        state.kind = if kind == 1 { Kind::Float } else { Kind::Int };
        state.values = values;
        state.keys = keys;
        Ok(id.into())
    }
    pub(super) fn clone_holder(&mut self, id: u32) -> Result<u64> {
        let v = self.obj(id)?;
        let (name, listener) = (v.text.clone(), v.listener);
        let s = self.animators.get(&id).context("缺少動畫屬性")?;
        let copy = (
            s.keys.clone(),
            s.values.clone(),
            s.kind,
            s.implicit_start,
            s.evaluator,
        );
        self.charge(copy.0.len() * 8 + copy.1.len() * 4)?;
        let dest = self.named(HOLDER, &name)?;
        self.obj_mut(dest)?.listener = listener;
        self.new_animator(dest)?;
        let s = self.animators.get_mut(&dest).unwrap();
        (s.keys, s.values, s.kind, s.implicit_start, s.evaluator) = copy;
        Ok(dest.into())
    }
}
