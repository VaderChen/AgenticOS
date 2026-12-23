//! MessageFormat 的編號引數、引號跳脫與英文數字。與 String.format 的百分號格式分開。
use super::*;
const ARG: &str = "Ljava/lang/IllegalArgumentException;";
fn number(obj: &Object, integer: bool) -> Option<String> {
    let raw = match obj.ty.as_str() {
        "Ljava/lang/Integer;" | "Ljava/lang/Long;" | "Ljava/lang/Short;" | "Ljava/lang/Byte;" => {
            obj.text.clone()
        }
        "Ljava/lang/Float;" | "Ljava/lang/Double;" => {
            let f = if obj.ty == "Ljava/lang/Float;" {
                f32::from_bits(obj.scalar as u32) as f64
            } else {
                f64::from_bits(obj.scalar)
            };
            if f.is_nan() {
                return Some("NaN".into());
            }
            if f.is_infinite() {
                return Some(if f.is_sign_positive() { "∞" } else { "-∞" }.into());
            }
            if integer {
                format!("{f:.0}")
            } else {
                format!("{f:.3}")
                    .trim_end_matches('0')
                    .trim_end_matches('.')
                    .to_owned()
            }
        }
        _ => return None,
    };
    let mut out = String::new();
    let digits = if let Some(d) = raw.strip_prefix('-') {
        out.push('-');
        d
    } else {
        &raw
    };
    let (whole, fraction) = digits.split_once('.').unwrap_or((digits, ""));
    for (i, ch) in whole.chars().enumerate() {
        if i != 0 && (whole.len() - i) % 3 == 0 {
            out.push(',')
        }
        out.push(ch);
    }
    if !fraction.is_empty() {
        out.push('.');
        out.push_str(fraction)
    }
    Some(out)
}
impl App {
    pub(super) fn message_format(&mut self, pattern: u32, values: u32) -> Result<u32> {
        if pattern == 0 {
            return self.exception("Ljava/lang/NullPointerException;", "缺少訊息格式");
        }
        let format = self.text(pattern)?;
        let mut it = format.chars().peekable();
        let mut quoted = false;
        let mut out = String::new();
        while let Some(ch) = it.next() {
            match ch {
                '\'' if it.next_if_eq(&'\'').is_some() => out.push('\''),
                '\'' => quoted = !quoted,
                '{' if !quoted => {
                    let mut token = String::new();
                    loop {
                        match it.next() {
                            Some('}') => break,
                            None | Some('{') => return self.exception(ARG, "格式括號不成對"),
                            Some(c) => token.push(c),
                        }
                    }
                    let mut fields = token.splitn(3, ',');
                    let Some(i) = fields
                        .next()
                        .and_then(|s| s.parse::<i32>().ok())
                        .filter(|v| *v >= 0)
                    else {
                        return self.exception(ARG, "格式參數索引無效");
                    };
                    let kind = fields.next().unwrap_or("").trim().to_ascii_lowercase();
                    let style = fields.next().unwrap_or("").trim().to_ascii_lowercase();
                    if !matches!(kind.as_str(), "" | "number")
                        || !matches!(style.as_str(), "" | "integer")
                    {
                        return self.exception(ARG, "尚未支援此訊息子格式");
                    }
                    let arg = if values == 0 {
                        None
                    } else {
                        self.obj(values)?.items.get(i as usize).copied()
                    };
                    let value = match arg {
                        None => format!("{{{i}}}"),
                        Some(0) => "null".to_owned(),
                        Some(id) => {
                            if let Some(n) = number(self.obj(id)?, style == "integer") {
                                n
                            } else if !kind.is_empty() {
                                return self.exception(ARG, "數字格式引數型別不符");
                            } else if self.obj(id)?.ty == "Ljava/lang/String;" {
                                self.text(id)?
                            } else {
                                let text = self.invoke(
                                    &Member::new(
                                        "Ljava/lang/Object;",
                                        "toString",
                                        "()Ljava/lang/String;",
                                    ),
                                    &[id],
                                    0x6e,
                                )? as u32;
                                self.text(text)?
                            }
                        }
                    };
                    ensure!(
                        value.len() <= STREAM_TEXT_LIMIT - out.len(),
                        "格式化訊息過長"
                    );
                    out.push_str(&value);
                }
                c => out.push(c),
            }
            ensure!(out.len() <= STREAM_TEXT_LIMIT, "格式化訊息過長");
        }
        self.string(&out)
    }
}
