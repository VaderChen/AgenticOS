//! 以毫秒時間戳和主機時區處理 java.time，格式字串只允許已知的日期時間欄位。
use super::*;
pub(super) const POSITION: &str = "Ljava/text/ParsePosition;";
pub(super) const DATE: &str = "Ljava/util/Date;";
pub(super) const SIMPLE: &str = "Ljava/text/SimpleDateFormat;";
pub(super) const INSTANT: &str = "Ljava/time/Instant;";
pub(super) const ZONE: &str = "Ljava/time/ZoneId;";
pub(super) const ZONED: &str = "Ljava/time/ZonedDateTime;";
pub(super) const FORMATTER: &str = "Ljava/time/format/DateTimeFormatter;";
fn pattern(input: &str) -> Option<String> {
    if input.len() > 512 {
        return None;
    }
    let mut chars = input.chars().peekable();
    let mut literal = false;
    let mut out = String::new();
    while let Some(c) = chars.next() {
        if c == '\'' {
            if chars.next_if_eq(&c).is_some() {
                out.push(c);
            } else {
                literal = !literal;
            }
        } else if literal || !c.is_ascii_alphabetic() {
            if !literal && "[]{}#".contains(c) {
                return None;
            }
            if c == '%' {
                out.push('%');
            }
            out.push(c);
        } else {
            let mut n = 1;
            while chars.next_if_eq(&c).is_some() {
                n += 1;
            }
            out.push_str(match (c, n) {
                ('u' | 'y', 4) => "%Y",
                ('u' | 'y', 2) => "%y",
                ('M' | 'L', 1) => "%-m",
                ('M' | 'L', 2) => "%m",
                ('M' | 'L', 3) => "%b",
                ('M' | 'L', 4) => "%B",
                ('d', 1) => "%-d",
                ('d', 2) => "%d",
                ('E', 1..=3) => "%a",
                ('E', 4) => "%A",
                ('H', 1) => "%-H",
                ('H', 2) => "%H",
                ('h', 1) => "%-I",
                ('h', 2) => "%I",
                ('a', 1) => "%p",
                ('m', 1) => "%-M",
                ('m', 2) => "%M",
                ('s', 1) => "%-S",
                ('s', 2) => "%S",
                ('S', 3) => "%3f",
                ('S', 6) => "%6f",
                ('S', 9) => "%9f",
                ('z', 1..=4) => "%Z",
                ('Z', 1..=3) | ('X', 2) => "%z",
                ('X', 3) => "%:z",
                _ => return None,
            });
        }
    }
    (!literal).then_some(out)
}
fn parse_timestamp(input: &str, fmt: &str, default: &str) -> Option<i64> {
    let input = input.trim();
    if input.len() > 4096 {
        return None;
    }
    if fmt.contains("%z") || fmt.contains("%:z") {
        return chrono::DateTime::parse_from_str(input, fmt)
            .ok()
            .map(|v| v.timestamp_millis());
    }
    let (input, fmt, zone) = if let Some(prefix) = fmt.strip_suffix("%Z") {
        let (left, zone) = input.rsplit_once(char::is_whitespace)?;
        let t = match zone {
            "UT" | "UTC" | "GMT" | "Z" => "UTC",
            _ => zone,
        };
        (left.trim_end(), prefix.trim_end(), t)
    } else {
        (input, fmt, default)
    };
    let dt = chrono::NaiveDateTime::parse_from_str(input, fmt)
        .ok()
        .or_else(|| {
            chrono::NaiveDate::parse_from_str(input, fmt)
                .ok()?
                .and_hms_opt(0, 0, 0)
        })?;
    let tz = if zone.starts_with(['+', '-']) {
        time_zone::resolve(&format!("GMT{zone}")).ok()?
    } else {
        time_zone::resolve(zone).ok()?
    };
    let civil = dt
        .format("%Y-%m-%dT%H:%M:%S%.9f")
        .to_string()
        .parse::<jiff::civil::DateTime>()
        .ok()?;
    Some(tz.to_timestamp(civil).ok()?.as_millisecond())
}
impl App {
    pub(super) fn java_time(&mut self, m: &Member, args: &[u32]) -> Result<u32> {
        match (m.owner.as_str(), m.name.as_str(), m.sig.as_str(), args) {
            (POSITION, "<init>", "(I)V", [id, index]) => {
                self.obj_mut(*id)?.items = vec![*index, u32::MAX];
                Ok(0)
            }
            (POSITION, op @ ("setIndex" | "setErrorIndex"), "(I)V", [id, value]) => {
                *self
                    .obj_mut(*id)?
                    .items
                    .get_mut(usize::from(op == "setErrorIndex"))
                    .context("解析位置尚未初始化")? = *value;
                Ok(0)
            }
            (POSITION, op @ ("getIndex" | "getErrorIndex"), "()I", [id]) => self
                .obj(*id)?
                .items
                .get(usize::from(op == "getErrorIndex"))
                .copied()
                .context("解析位置尚未初始化"),
            (DATE, "before" | "after", "(Ljava/util/Date;)Z", [id, other]) => {
                let left = self.obj(*id)?.scalar as i64;
                let right = self.obj(*other)?.scalar as i64;
                Ok(if m.name == "before" {
                    left < right
                } else {
                    left > right
                }
                .into())
            }
            (SIMPLE, "setTimeZone", "(Ljava/util/TimeZone;)V", [id, tz]) => {
                if *tz == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "時區不可為空");
                }
                let zone = self.named(time_zone::TYPE, &self.obj(*tz)?.text.clone())?;
                self.obj_mut(*id)?.listener = zone;
                Ok(0)
            }
            (SIMPLE, "getTimeZone", "()Ljava/util/TimeZone;", [id]) => {
                let tz = self.obj(*id)?.listener;
                let name = if tz == 0 {
                    time_zone::default_id()
                } else {
                    self.obj(tz)?.text.clone()
                };
                self.named(time_zone::TYPE, &name)
            }
            (SIMPLE, "parse", "(Ljava/lang/String;)Ljava/util/Date;", [id, s]) => {
                if *s == 0 {
                    return self.exception("Ljava/lang/NullPointerException;", "日期不可為空");
                }
                let f = self.obj(*id)?;
                let zone = if f.listener == 0 {
                    time_zone::default_id()
                } else {
                    self.obj(f.listener)?.text.clone()
                };
                let Some(t) = parse_timestamp(&self.obj(*s)?.text, &f.text, &zone) else {
                    return self.exception("Ljava/text/ParseException;", "無法解析日期");
                };
                let date = self.named(DATE, "")?;
                self.obj_mut(date)?.scalar = t as u64;
                Ok(date)
            }
            (DATE, "<init>", "()V", [id]) => {
                self.obj_mut(*id)?.scalar = chrono::Local::now().timestamp_millis() as u64;
                Ok(0)
            }
            (DATE, "<init>" | "setTime", "(J)V", [id, _, _]) => {
                self.obj_mut(*id)?.scalar = api::pair(args, 1)?;
                Ok(0)
            }
            (
                SIMPLE,
                "<init>",
                "(Ljava/lang/String;)V" | "(Ljava/lang/String;Ljava/util/Locale;)V",
                [id, fmt, ..],
            ) => {
                let value = pattern(&self.obj(*fmt)?.text).context("未支援或無效的日期格式")?;
                self.charge(value.len())?;
                self.obj_mut(*id)?.text = value;
                Ok(0)
            }
            (
                FORMATTER,
                "ofPattern",
                "(Ljava/lang/String;)Ljava/time/format/DateTimeFormatter;",
                [s],
            ) => {
                let fmt = pattern(&self.obj(*s)?.text).context("未支援或無效的日期格式")?;
                self.named(FORMATTER, &fmt)
            }
            (INSTANT, "ofEpochMilli", "(J)Ljava/time/Instant;", [_, _]) => {
                let id = self.named(INSTANT, "")?;
                self.obj_mut(id)?.scalar = api::pair(args, 0)?;
                Ok(id)
            }
            (ZONE, "systemDefault", "()Ljava/time/ZoneId;", []) => self.named(ZONE, "local"),
            (
                INSTANT,
                "atZone",
                "(Ljava/time/ZoneId;)Ljava/time/ZonedDateTime;",
                [instant, zone],
            ) => {
                ensure!(
                    self.obj(*zone)?.ty == ZONE && self.obj(*zone)?.text == "local",
                    "尚未支援指定的時區"
                );
                let t = self.obj(*instant)?.scalar;
                let id = self.named(ZONED, "")?;
                self.obj_mut(id)?.scalar = t;
                self.obj_mut(id)?.listener = *zone;
                Ok(id)
            }
            (
                ZONED,
                "format",
                "(Ljava/time/format/DateTimeFormatter;)Ljava/lang/String;",
                [time, formatter],
            )
            | (SIMPLE, "format", "(Ljava/util/Date;)Ljava/lang/String;", [formatter, time])
            | (
                FORMATTER,
                "format",
                "(Ljava/time/temporal/TemporalAccessor;)Ljava/lang/String;",
                [formatter, time],
            ) => {
                let time = self.obj(*time)?;
                let fmt = self.obj(*formatter)?;
                ensure!(
                    (time.ty == ZONED && fmt.ty == FORMATTER)
                        || (time.ty == DATE && fmt.ty == SIMPLE),
                    "日期時間型別不符"
                );
                let utc = chrono::DateTime::from_timestamp_millis(time.scalar as i64)
                    .context("時間戳超出範圍")?;
                use std::fmt::Write;
                let mut value = String::new();
                if fmt.ty == SIMPLE && fmt.listener != 0 {
                    let tz = self.obj(fmt.listener)?.text.as_str();
                    let z = time_zone::resolve(tz)?;
                    let info =
                        z.to_offset_info(jiff::Timestamp::from_millisecond(time.scalar as i64)?);
                    let offset = chrono::FixedOffset::east_opt(info.offset().seconds())
                        .context("時區超出範圍")?;
                    let spec = fmt
                        .text
                        .replace("%Z", &info.abbreviation().to_string().replace('%', "%%"));
                    write!(&mut value, "{}", utc.with_timezone(&offset).format(&spec))?;
                } else {
                    write!(
                        &mut value,
                        "{}",
                        utc.with_timezone(&chrono::Local).format(&fmt.text)
                    )?;
                }
                self.string(&value)
            }
            _ => bail!("尚未支援此時間操作"),
        }
    }
}
#[cfg(test)]
#[test]
fn java_patterns() {
    let t = chrono::DateTime::from_timestamp_millis(-1).unwrap();
    let fmt = pattern("yyyy-MM-dd'T'HH:mm:ss.SSS '%' 'o''clock'").unwrap();
    assert_eq!(
        t.format(&fmt).to_string(),
        "1969-12-31T23:59:59.999 % o'clock"
    );
    assert!(pattern("HH:mm '").is_none());
    assert!(pattern("HHH").is_none());
    let spec = pattern("EEE, dd MMM yyyy HH:mm:ss zzz").unwrap();
    assert_eq!(
        parse_timestamp("Thu, 01 Jan 1970 00:00:00 GMT", &spec, "Asia/Taipei"),
        Some(0)
    );
    assert_eq!(
        parse_timestamp("Thu, 01 Jan 1970 08:00:00 +0800", &spec, "UTC"),
        Some(0)
    );
    assert_eq!(parse_timestamp("bad", &spec, "UTC"), None);
}
