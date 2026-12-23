//! Android OpenGL 的欄優先矩陣運算。純陣列操作不需要 EGL 顯示器。
//! 先擷取所有輸入，讓原地操作與來源、目的範圍重疊時仍使用完整原值。
use super::*;
use glam::{Mat4, Vec3, Vec4};

pub(super) const MATRIX: &str = "Landroid/opengl/Matrix;";

impl App {
    fn gl_range(&mut self, id: u32, offset: u32, n: usize) -> Result<std::ops::Range<usize>> {
        if id == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少矩陣陣列");
        }
        let a = self.obj(id)?;
        ensure!(a.ty == "[F", "矩陣必須使用浮點數陣列");
        let start = offset as usize;
        if start.checked_add(n).is_none_or(|end| end > a.items.len()) {
            return self.exception("Ljava/lang/ArrayIndexOutOfBoundsException;", "矩陣範圍越界");
        }
        Ok(start..start + n)
    }
    fn gl_input<const N: usize>(&mut self, id: u32, offset: u32) -> Result<[f32; N]> {
        let range = self.gl_range(id, offset, N)?;
        let words = &self.obj(id)?.items[range];
        Ok(std::array::from_fn(|i| f32::from_bits(words[i])))
    }
    fn gl_matrix(&mut self, id: u32, offset: u32) -> Result<Mat4> {
        Ok(Mat4::from_cols_array(&self.gl_input(id, offset)?))
    }
    pub(super) fn gl_operation(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let op = m.name.as_str();
        let sig = m.sig.as_str();
        let vec3 = |x, y, z| Vec3::new(f32::from_bits(x), f32::from_bits(y), f32::from_bits(z));
        if let ("length", "(FFF)F", [x, y, z]) = (op, sig, args) {
            return Ok(vec3(*x, *y, *z).length().to_bits());
        }
        let [id, offset, rest @ ..] = args else {
            bail!("缺少矩陣目的陣列")
        };
        let range = self.gl_range(*id, *offset, if op == "multiplyMV" { 4 } else { 16 })?;
        let result = match (op, sig, rest) {
            ("setIdentityM", "([FI)V", []) => Mat4::IDENTITY,
            ("invertM", "([FI[FI)Z", [a, i]) => {
                let Some(inv) = self.gl_matrix(*a, *i)?.try_inverse() else {
                    return Ok(0);
                };
                inv
            }
            ("transposeM", "([FI[FI)V", [a, i]) => self.gl_matrix(*a, *i)?.transpose(),
            ("multiplyMM", "([FI[FI[FI)V", [a, i, b, j]) => {
                self.gl_matrix(*a, *i)? * self.gl_matrix(*b, *j)?
            }
            ("multiplyMV", "([FI[FI[FI)V", [a, i, v, j]) => {
                let r = self.gl_matrix(*a, *i)? * Vec4::from_array(self.gl_input(*v, *j)?);
                self.obj_mut(*id)?.items[range].copy_from_slice(&r.to_array().map(f32::to_bits));
                return Ok(0);
            }
            ("scaleM" | "translateM", "([FIFFF)V", [_, _, _])
            | ("scaleM" | "translateM", "([FI[FIFFF)V", [_, _, _, _, _]) => {
                let (base, params) = if let [src, at, values @ ..] = rest
                    && rest.len() == 5
                {
                    (self.gl_matrix(*src, *at)?, values)
                } else {
                    (self.gl_matrix(*id, *offset)?, rest)
                };
                let v = vec3(params[0], params[1], params[2]);
                base * if op == "translateM" {
                    Mat4::from_translation(v)
                } else {
                    Mat4::from_scale(v)
                }
            }
            ("setRotateM" | "rotateM", "([FIFFFF)V", [_, _, _, _])
            | ("rotateM", "([FI[FIFFFF)V", [_, _, _, _, _, _]) => {
                let (base, params) = if let [src, at, values @ ..] = rest
                    && rest.len() == 6
                {
                    (self.gl_matrix(*src, *at)?, values)
                } else if op == "rotateM" {
                    (self.gl_matrix(*id, *offset)?, rest)
                } else {
                    (Mat4::IDENTITY, rest)
                };
                let axis = vec3(params[1], params[2], params[3]).normalize();
                base * Mat4::from_axis_angle(axis, f32::from_bits(params[0]).to_radians())
            }
            _ => bail!("尚未支援 OpenGL 矩陣運算 {op}{sig}"),
        };
        self.obj_mut(*id)?.items[range].copy_from_slice(&result.to_cols_array().map(f32::to_bits));
        Ok((op == "invertM").into())
    }
}
