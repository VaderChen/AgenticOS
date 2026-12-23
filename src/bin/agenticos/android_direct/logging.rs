//! 工作階段內的具名日誌。依點號分隔的名稱尋找父層，將記錄交給 DEX 處理器。
use super::*;
pub(super) const LOGGER: &str = "Ljava/util/logging/Logger;";
pub(super) const LEVEL: &str = "Ljava/util/logging/Level;";
pub(super) const RECORD: &str = "Ljava/util/logging/LogRecord;";
pub(super) const HANDLER: &str = "Ljava/util/logging/Handler;";
const LEVEL_SLOT: usize = 0;
const MESSAGE: usize = 1;
const NAME: usize = 2;
const SOURCE: usize = 3;
const METHOD: usize = 4;
const THROWABLE: usize = 5;
const PARAMS: usize = 6;

impl App {
    fn parent_logger(&self, id: u32) -> Result<Option<u32>> {
        let mut s = self.obj(id)?.text.as_str();
        while !s.is_empty() {
            s = s.rsplit_once('.').map_or("", |v| v.0);
            if let Some(&id) = self.loggers.get(s) {
                return Ok(Some(id));
            }
        }
        Ok(None)
    }
    fn log_enabled(&self, mut logger: u32, level: u32) -> Result<bool> {
        let value = self.obj(level)?.scalar as i32;
        let threshold = loop {
            let v = self.obj(logger)?.id;
            if v != 0 {
                break self.obj(v)?.scalar as i32;
            }
            let Some(parent) = self.parent_logger(logger)? else {
                break 800;
            };
            logger = parent;
        };
        Ok(threshold != i32::MAX && value >= threshold)
    }
    fn publish_record(&mut self, mut id: u32, record: u32) -> Result<u32> {
        let row = &self.obj(record)?.items;
        ensure!(row.len() == 7, "日誌記錄缺少欄位");
        if !self.log_enabled(id, row[LEVEL_SLOT])? {
            return Ok(0);
        }
        loop {
            let logger = self.obj(id)?;
            let handlers = logger.items.clone();
            let use_parent = logger.scalar == 0;
            for h in handlers {
                self.invoke(
                    &Member::new(HANDLER, "publish", "(Ljava/util/logging/LogRecord;)V"),
                    &[h, record],
                    0x6e,
                )?;
            }
            if !use_parent {
                return Ok(0);
            }
            let Some(parent) = self.parent_logger(id)? else {
                break;
            };
            id = parent;
        }
        if self.diagnostics.len() < 128 {
            let row = &self.obj(record)?.items;
            let value = |id| self.obj(id).map_or("", |v| v.text.as_str());
            let line = format!(
                "{:.128} {:.32} {:.512}",
                value(row[NAME]),
                value(row[LEVEL_SLOT]),
                value(row[MESSAGE])
            );
            self.diagnostics.push(line);
        }
        Ok(0)
    }
    pub(super) fn log_api(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        let id = *args.first().context("日誌缺少參數")?;
        let arg = |i: usize| args.get(i).copied().context("日誌參數不足");
        let (op, sig) = (m.name.as_str(), m.sig.as_str());
        match (m.owner.as_str(), op, sig) {
            (
                LEVEL,
                "<init>",
                "(Ljava/lang/String;I)V" | "(Ljava/lang/String;ILjava/lang/String;)V",
            ) => {
                let label = arg(1)?;
                if label == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "日誌層級名稱為空");
                }
                let text = self.obj(label)?.text.clone();
                self.charge(text.len())?;
                let level = self.obj_mut(id)?;
                level.text = text;
                level.scalar = u64::from(arg(2)?);
                level.listener = args.get(3).copied().unwrap_or(0);
                Ok(0)
            }
            (LEVEL, "getResourceBundleName", "()Ljava/lang/String;") => Ok(self.obj(id)?.listener),
            (LEVEL, "getName" | "toString", "()Ljava/lang/String;") => {
                self.string(&self.obj(id)?.text.clone())
            }
            (LEVEL, "intValue" | "hashCode", "()I") => Ok(self.obj(id)?.scalar as u32),
            (LEVEL, "equals", "(Ljava/lang/Object;)Z") => {
                let level = self.obj(id)?.scalar;
                let other = arg(1)?;
                Ok(
                    (other != 0 && self.is_type(other, LEVEL)? && self.obj(other)?.scalar == level)
                        .into(),
                )
            }
            (HANDLER, "<init>", "()V") => {
                let all = self.static_field(&Member::new(LEVEL, "ALL", LEVEL))?;
                self.obj_mut(id)?.id = all as u32;
                Ok(0)
            }
            (HANDLER, "isLoggable", "(Ljava/util/logging/LogRecord;)Z") => {
                let min = self.obj(self.obj(id)?.id)?.scalar as i32;
                let level = *self.obj(arg(1)?)?.items.first().context("缺少日誌層級")?;
                Ok((min != i32::MAX && self.obj(level)?.scalar as i32 >= min).into())
            }
            (LOGGER, "getLogger", "(Ljava/lang/String;)Ljava/util/logging/Logger;") => {
                if id == 0 {
                    return self
                        .exception("Ljava/lang/NullPointerException;", "記錄器名稱不可為空");
                }
                let name = self.obj(id)?.text.clone();
                if let Some(&logger) = self.loggers.get(&name) {
                    return Ok(logger);
                }
                self.charge(name.len() + 32)?;
                let logger = self.named(LOGGER, &name)?;
                if name.is_empty() {
                    let info = self.static_field(&Member::new(LEVEL, "INFO", LEVEL))?;
                    self.obj_mut(logger)?.id = info as u32;
                }
                self.loggers.insert(name, logger);
                Ok(logger)
            }
            (LOGGER, "getName", "()Ljava/lang/String;") => self.string(&self.obj(id)?.text.clone()),
            (LOGGER | HANDLER, "getLevel", "()Ljava/util/logging/Level;") => Ok(self.obj(id)?.id),
            (LOGGER | HANDLER, "setLevel", "(Ljava/util/logging/Level;)V") => {
                let level = arg(1)?;
                if level == 0 && m.owner == HANDLER {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少日誌層級");
                }
                self.obj_mut(id)?.id = level;
                Ok(0)
            }
            (LOGGER, "addHandler" | "removeHandler", "(Ljava/util/logging/Handler;)V") => {
                let handler = arg(1)?;
                if op == "addHandler" {
                    if handler == 0 {
                        return self
                            .exception("Ljava/lang/NullPointerException;", "缺少日誌處理器");
                    }
                    self.charge(4)?;
                    self.obj_mut(id)?.items.push(handler);
                } else if let Some(i) = self.obj(id)?.items.iter().position(|&h| h == handler) {
                    self.obj_mut(id)?.items.remove(i);
                }
                Ok(0)
            }
            (LOGGER, "setUseParentHandlers", "(Z)V") => {
                self.obj_mut(id)?.scalar = u64::from(arg(1)? == 0);
                Ok(0)
            }
            (LOGGER, "getUseParentHandlers", "()Z") => Ok((self.obj(id)?.scalar == 0).into()),
            (LOGGER, "isLoggable", "(Ljava/util/logging/Level;)Z") => {
                Ok(self.log_enabled(id, arg(1)?)?.into())
            }
            (RECORD, "<init>", "(Ljava/util/logging/Level;Ljava/lang/String;)V") => {
                if arg(1)? == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "缺少日誌層級");
                }
                self.charge(28)?;
                self.obj_mut(id)?.items = vec![arg(1)?, arg(2)?, 0, 0, 0, 0, 0];
                Ok(0)
            }
            (RECORD, _, _) if op.starts_with("get") || op.starts_with("set") => {
                let (slot, ty) = match &op[3..] {
                    "Level" => (LEVEL_SLOT, LEVEL),
                    "Message" => (MESSAGE, "Ljava/lang/String;"),
                    "LoggerName" => (NAME, "Ljava/lang/String;"),
                    "SourceClassName" => (SOURCE, "Ljava/lang/String;"),
                    "SourceMethodName" => (METHOD, "Ljava/lang/String;"),
                    "Thrown" => (THROWABLE, "Ljava/lang/Throwable;"),
                    "Parameters" => (PARAMS, "[Ljava/lang/Object;"),
                    _ => bail!("日誌欄位尚未支援"),
                };
                let value = self
                    .obj_mut(id)?
                    .items
                    .get_mut(slot)
                    .context("未初始化的日誌記錄")?;
                if op.starts_with("get") {
                    ensure!(sig == format!("(){ty}"), "日誌欄位型別錯誤");
                    Ok(*value)
                } else {
                    ensure!(sig == format!("({ty})V"), "日誌欄位型別錯誤");
                    *value = arg(1)?;
                    Ok(0)
                }
            }
            (LOGGER, "log", "(Ljava/util/logging/LogRecord;)V") => self.publish_record(id, arg(1)?),
            (LOGGER, "logp" | "log", _)
            | (
                LOGGER,
                "info" | "warning" | "severe" | "config" | "fine" | "finer" | "finest",
                "(Ljava/lang/String;)V",
            ) => {
                let (level, at) = match op {
                    "logp" => (arg(1)?, 4),
                    "log" => (arg(1)?, 2),
                    _ => (
                        self.static_field(&Member::new(LEVEL, &op.to_ascii_uppercase(), LEVEL))?
                            as u32,
                        1,
                    ),
                };
                if !self.log_enabled(id, level)? {
                    return Ok(0);
                }
                ensure!(
                    sig.ends_with(")V") && !sig.contains("Supplier;"),
                    "日誌訊息型別尚未支援"
                );
                let mut row = vec![
                    level,
                    arg(at)?,
                    self.string(&self.obj(id)?.text.clone())?,
                    0,
                    0,
                    0,
                    0,
                ];
                if at == 4 {
                    row[SOURCE] = arg(2)?;
                    row[METHOD] = arg(3)?;
                }
                if let Some(&extra) = args.get(at + 1) {
                    if sig.ends_with("Ljava/lang/Throwable;)V") {
                        row[THROWABLE] = extra;
                    } else if sig.ends_with("[Ljava/lang/Object;)V") {
                        row[PARAMS] = extra;
                    } else if sig.ends_with("Ljava/lang/Object;)V") {
                        let a = self.array("[Ljava/lang/Object;", 1)?;
                        self.obj_mut(a)?.items[0] = extra;
                        row[PARAMS] = a;
                    } else {
                        bail!("日誌參數型別尚未支援");
                    }
                }
                self.charge(28)?;
                let record = self.named(RECORD, "")?;
                self.obj_mut(record)?.items = row;
                self.publish_record(id, record)
            }
            _ => bail!("尚未支援此日誌 API"),
        }
    }
}
