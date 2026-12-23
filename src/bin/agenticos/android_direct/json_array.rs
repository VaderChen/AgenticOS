//! JSON 物件及陣列與 Android 的字串互通，以 UTF-8 儲存一份有大小上限的快照。
use super::*;
use serde_json::Value;

const OBJECT: &str = "Lorg/json/JSONObject;";
const ARRAY: &str = "Lorg/json/JSONArray;";
fn numeric(value: &Value) -> Option<f64> {
    value
        .as_f64()
        .or_else(|| value.as_str()?.trim().parse::<f64>().ok())
}
fn read_op(name: &str) -> bool {
    matches!(
        name.strip_prefix("get")
            .or_else(|| name.strip_prefix("opt")),
        Some("" | "String" | "Boolean" | "Int" | "JSONObject" | "JSONArray")
    )
}
const ERROR: &str = "Lorg/json/JSONException;";

impl App {
    pub(super) fn json_wide(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let [id, key, tail @ ..] = args else {
            bail!("缺少 JSON 查詢參數")
        };
        let data: Value = serde_json::from_str(&self.obj(*id)?.text)?;
        let value = if m.owner == ARRAY {
            data.get(*key as usize)
        } else if *key == 0 {
            None
        } else {
            data.get(self.obj(*key)?.text.as_str())
        };
        let long = m.name.ends_with("Long");
        if let Some(v) = value {
            if long && let Some(n) = v.as_i64() {
                return Ok(n as u64);
            }
            if let Some(n) = numeric(v) {
                return Ok(if long { n as i64 as u64 } else { n.to_bits() });
            }
        }
        if m.name.starts_with("get") {
            return self.exception(ERROR, "JSON 值並非數字");
        }
        if !tail.is_empty() {
            return api::pair(tail, 0);
        }
        Ok(if long { 0 } else { f64::NAN.to_bits() })
    }
    fn json_box(&mut self, v: &Value) -> Result<u32> {
        match v {
            Value::Null => {
                Ok(self.static_field(&Member::new(OBJECT, "NULL", "Ljava/lang/Object;"))? as u32)
            }
            Value::Bool(b) => self.box_result("Z", u64::from(*b)),
            Value::String(s) => self.string(s),
            Value::Number(n) => {
                if let Some(i) = n.as_i64() {
                    if let Ok(x) = i32::try_from(i) {
                        self.box_result("I", x as u32 as u64)
                    } else {
                        self.box_result("J", i as u64)
                    }
                } else {
                    self.box_result("D", n.as_f64().context("無效的 JSON 數字")?.to_bits())
                }
            }
            Value::Object(_) | Value::Array(_) => {
                let (kind, len) = if let Value::Array(a) = v {
                    (ARRAY, a.len())
                } else {
                    (OBJECT, v.as_object().unwrap().len())
                };
                let result = self.named(kind, &v.to_string())?;
                self.obj_mut(result)?.scalar = len as u64;
                Ok(result)
            }
        }
    }
    fn json_read(
        &mut self,
        name: &str,
        value: Option<&Value>,
        fallback: Option<u32>,
    ) -> Result<u32> {
        let opt = name.starts_with("opt");
        let kind = name
            .strip_prefix(if opt { "opt" } else { "get" })
            .context("無效的 JSON 讀取操作")?;
        if let Some(v) = value {
            match kind {
                "" => return self.json_box(v),
                "String" => {
                    return match v {
                        Value::String(s) => self.string(s),
                        _ => self.string(&v.to_string()),
                    };
                }
                "Int" => {
                    if let Some(n) = v.as_i64() {
                        return Ok(n as u32);
                    }
                    if let Some(n) = numeric(v) {
                        return Ok(n as i32 as u32);
                    }
                }
                "Boolean" => match v {
                    Value::Bool(b) => return Ok((*b).into()),
                    Value::String(s) if s.eq_ignore_ascii_case("true") => return Ok(1),
                    Value::String(s) if s.eq_ignore_ascii_case("false") => return Ok(0),
                    _ => (),
                },
                "JSONObject" if v.is_object() => return self.json_box(v),
                "JSONArray" if v.is_array() => return self.json_box(v),
                _ => (),
            }
        }
        if !opt {
            return self.exception(ERROR, "JSON 欄位不存在或型別不符");
        }
        if kind == "String" && fallback.is_none() {
            return self.string("");
        }
        Ok(fallback.unwrap_or(0))
    }
    fn json_value(&mut self, id: u32) -> Result<Value> {
        if id == 0 {
            return Ok(Value::Null);
        }
        let obj = self.obj(id)?;
        Ok(match obj.ty.as_str() {
            "Lorg/json/JSONObject$Null;" => Value::Null,
            "Ljava/lang/String;" => Value::String(obj.text.clone()),
            "Ljava/lang/Boolean;" => Value::Bool(obj.text == "true"),
            "Ljava/lang/Integer;" | "Ljava/lang/Short;" | "Ljava/lang/Byte;" => {
                Value::from(obj.scalar as i32)
            }
            "Ljava/lang/Long;" => Value::from(obj.scalar as i64),
            "Ljava/lang/Double;" | "Ljava/lang/Float;" => {
                let n = if obj.ty == "Ljava/lang/Double;" {
                    f64::from_bits(obj.scalar)
                } else {
                    f32::from_bits(obj.scalar as u32) as f64
                };
                if !n.is_finite() {
                    return self.exception(ERROR, "JSON 數字必須有限");
                }
                Value::from(n)
            }
            "Lorg/json/JSONArray;" | "Lorg/json/JSONObject;" => serde_json::from_str(&obj.text)?,
            _ => bail!("未支援的 JSON 元素型別 {}", obj.ty),
        })
    }
    fn json_indent(&mut self, id: u32, spaces: u32) -> Result<u32> {
        use serde::Serialize;
        use serde_json::ser::{PrettyFormatter, Serializer};
        let value: Value = serde_json::from_str(&self.obj(id)?.text)?;
        let count = (spaces as i32).max(0) as usize;
        ensure!(count <= 65536, "JSON 縮排過大");
        let indent = vec![b' '; count];
        let mut out = vec![0; 65536];
        let mut cursor = std::io::Cursor::new(&mut out[..]);
        value
            .serialize(&mut Serializer::with_formatter(
                &mut cursor,
                PrettyFormatter::with_indent(&indent),
            ))
            .context("格式化 JSON 超限")?;
        let size = cursor.position() as usize;
        self.string(std::str::from_utf8(&out[..size])?)
    }
    pub(super) fn json_object(&mut self, name: &str, sig: &str, args: &[u32]) -> Result<u32> {
        let arg = |i: usize| args.get(i).copied().context("JSON 物件缺少參數");
        let id = arg(0)?;
        let mut returned = if name == "<init>" { 0 } else { id };
        let mut map: serde_json::Map<String, Value> = match (name, sig) {
            ("toString", "(I)Ljava/lang/String;") => return self.json_indent(id, arg(1)?),
            ("<init>", "(Ljava/util/Map;)V") => {
                let mut result = serde_json::Map::new();
                let mut bytes = 0usize;
                self.visit_map(arg(1)?, |app, k, v| {
                    if k == 0 {
                        return app
                            .exception("Ljava/lang/NullPointerException;", "JSON 鍵不可為空");
                    }
                    if app.obj(k)?.ty != "Ljava/lang/String;" {
                        return app
                            .exception("Ljava/lang/ClassCastException;", "JSON 鍵必須是字串");
                    }
                    let key = app.obj(k)?.text.clone();
                    let item = app.json_value(v)?;
                    bytes += key.len() + item.to_string().len();
                    ensure!(bytes <= 65536, "JSON 對照表過大");
                    result.insert(key, item);
                    Ok(())
                })?;
                result
            }
            ("<init>", "(Lorg/json/JSONObject;[Ljava/lang/String;)V") => {
                let mut all: serde_json::Map<String, Value> =
                    serde_json::from_str(&self.obj(arg(1)?)?.text)?;
                let mut result = serde_json::Map::new();
                for &key in &self.obj(arg(2)?)?.items {
                    if key != 0
                        && let Some((name, value)) = all.remove_entry(&self.obj(key)?.text)
                    {
                        result.insert(name, value);
                    }
                }
                result
            }
            ("<init>", "()V") => serde_json::Map::new(),
            ("<init>", "(Ljava/lang/String;)V") => {
                let raw = &self.obj(arg(1)?)?.text;
                ensure!(raw.len() <= 65536, "JSON 物件過大");
                let Ok(data) = serde_json::from_str(raw) else {
                    return self.exception(ERROR, "無效的 JSON 物件");
                };
                data
            }
            ("<init>", _) => bail!("尚未支援此 JSON 物件建構子"),
            ("length", "()I") => return Ok(self.obj(id)?.scalar as u32),
            ("toString", "()Ljava/lang/String;") => {
                return self.string(&self.obj(id)?.text.clone());
            }
            _ => serde_json::from_str(&self.obj(id)?.text)?,
        };
        if name != "<init>" {
            if name == "keys" && sig == "()Ljava/util/Iterator;" {
                let list = self.named("Ljava/util/ArrayList;", "")?;
                self.charge(map.len() * 4)?;
                for key in map.keys() {
                    let item = self.string(key)?;
                    self.obj_mut(list)?.items.push(item);
                }
                return self.new_list_iterator(list, 0);
            }
            let key = arg(1)?;
            if key == 0 && name.starts_with("opt") && read_op(name) {
                return self.json_read(name, None, args.get(2).copied());
            }
            if key == 0 {
                return self.exception(ERROR, "JSON 鍵不可為空");
            }
            let key = self.obj(key)?.text.clone();
            let value = map.get(&key);
            match (name, sig) {
                ("remove", "(Ljava/lang/String;)Ljava/lang/Object;") => {
                    let Some(v) = map.remove(&key) else {
                        return Ok(0);
                    };
                    returned = self.json_box(&v)?;
                }
                ("has", "(Ljava/lang/String;)Z") => return Ok(value.is_some().into()),
                ("isNull", "(Ljava/lang/String;)Z") => {
                    return Ok(value.is_none_or(Value::is_null).into());
                }
                _ if read_op(name) => return self.json_read(name, value, args.get(2).copied()),
                ("put", _) => {
                    let v = match sig {
                        "(Ljava/lang/String;Ljava/lang/Object;)Lorg/json/JSONObject;"
                            if arg(2)? == 0 =>
                        {
                            None
                        }
                        "(Ljava/lang/String;Ljava/lang/Object;)Lorg/json/JSONObject;" => {
                            Some(self.json_value(arg(2)?)?)
                        }
                        "(Ljava/lang/String;Z)Lorg/json/JSONObject;" => {
                            Some(Value::Bool(arg(2)? != 0))
                        }
                        "(Ljava/lang/String;I)Lorg/json/JSONObject;" => {
                            Some(Value::from(arg(2)? as i32))
                        }
                        "(Ljava/lang/String;D)Lorg/json/JSONObject;" => {
                            let n = f64::from_bits(api::pair(args, 2)?);
                            if !n.is_finite() {
                                return self.exception(ERROR, "JSON 數字必須有限");
                            }
                            Some(Value::from(n))
                        }
                        "(Ljava/lang/String;J)Lorg/json/JSONObject;" => {
                            Some(Value::from(api::pair(args, 2)? as i64))
                        }
                        _ => bail!("尚未支援此 JSON 寫入型別"),
                    };
                    if let Some(v) = v {
                        map.insert(key, v);
                    } else {
                        map.remove(&key);
                    }
                }
                _ => bail!("尚未支援此 JSON 物件操作"),
            }
        }
        let text = serde_json::to_string(&map)?;
        ensure!(text.len() <= 65536, "JSON 物件過大");
        self.charge(text.len().saturating_sub(self.obj(id)?.text.len()))?;
        let obj = self.obj_mut(id)?;
        obj.text = text;
        obj.scalar = map.len() as u64;
        Ok(returned)
    }
    pub(super) fn json_array(&mut self, name: &str, sig: &str, args: &[u32]) -> Result<u32> {
        let arg = |i: usize| args.get(i).copied().context("JSON 陣列缺少參數");
        let id = arg(0)?;
        if name == "<init>" {
            let values: Vec<Value> = match sig {
                "()V" => Vec::new(),
                "(Ljava/lang/String;)V" => {
                    let source = &self.obj(arg(1)?)?.text;
                    ensure!(source.len() <= 65536, "JSON 陣列過大");
                    if let Ok(a) = serde_json::from_str(source) {
                        a
                    } else {
                        return self.exception(ERROR, "無效的 JSON 陣列");
                    }
                }
                "(Ljava/util/Collection;)V" => {
                    let mut out = Vec::new();
                    let mut bytes = 0;
                    for item in self.obj(arg(1)?)?.items.clone() {
                        let v = if item == 0 {
                            Value::Null
                        } else {
                            let obj = self.obj(item)?;
                            bytes += obj.text.len();
                            ensure!(bytes <= 65536, "JSON 陣列過大");
                            self.json_value(item)?
                        };
                        out.push(v);
                    }
                    out
                }
                _ => bail!("尚未支援此 JSON 建構子"),
            };
            let text = serde_json::to_string(&values)?;
            ensure!(text.len() <= 65536, "JSON 陣列過大");
            self.charge(text.len())?;
            let obj = self.obj_mut(id)?;
            obj.text = text;
            obj.scalar = values.len() as u64;
            return Ok(0);
        }
        let obj = self.obj(id)?;
        match (name, sig) {
            ("length", "()I") => Ok(obj.scalar as u32),
            ("toString", "()Ljava/lang/String;") => self.string(&obj.text.clone()),
            ("toString", "(I)Ljava/lang/String;") => self.json_indent(id, arg(1)?),
            _ if read_op(name) => {
                let values: Vec<Value> = serde_json::from_str(&obj.text)?;
                self.json_read(name, values.get(arg(1)? as usize), args.get(2).copied())
            }
            ("isNull", "(I)Z") => {
                let values: Vec<Value> = serde_json::from_str(&obj.text)?;
                Ok(values
                    .get(arg(1)? as usize)
                    .is_none_or(Value::is_null)
                    .into())
            }
            ("put", _) => {
                let mut values: Vec<Value> = serde_json::from_str(&obj.text)?;
                let value = match sig {
                    "(I)Lorg/json/JSONArray;" => Value::from(arg(1)? as i32),
                    "(Z)Lorg/json/JSONArray;" => Value::Bool(arg(1)? != 0),
                    "(J)Lorg/json/JSONArray;" => Value::from(api::pair(args, 1)? as i64),
                    "(D)Lorg/json/JSONArray;" => {
                        let n = f64::from_bits(api::pair(args, 1)?);
                        if !n.is_finite() {
                            return self.exception(ERROR, "JSON 數字必須有限");
                        }
                        Value::from(n)
                    }
                    "(Ljava/lang/Object;)Lorg/json/JSONArray;" => self.json_value(arg(1)?)?,
                    _ => bail!("尚未支援此 JSON 陣列寫入操作"),
                };
                values.push(value);
                let text = serde_json::to_string(&values)?;
                ensure!(text.len() <= 65536, "JSON 陣列過大");
                self.charge(text.len().saturating_sub(self.obj(id)?.text.len()))?;
                let array = self.obj_mut(id)?;
                array.scalar = values.len() as u64;
                array.text = text;
                Ok(id)
            }
            _ => bail!("尚未支援此 JSON 陣列操作"),
        }
    }
}
