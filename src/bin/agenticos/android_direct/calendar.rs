//! 現代公曆沿用工作階段內嵌的 IANA 時區。月份從零起算，星期日為一。
use super::*;
use jiff::{Span, Timestamp, civil::DateTime, tz::TimeZone};
pub(super) const CAL: &str = "Ljava/util/Calendar;";
pub(super) const GREG: &str = "Ljava/util/GregorianCalendar;";
fn local_fields(t: DateTime) -> [i32; 7] {
    [
        t.year().into(),
        i32::from(t.month()) - 1,
        t.day().into(),
        t.hour().into(),
        t.minute().into(),
        t.second().into(),
        t.millisecond().into(),
    ]
}
fn normalize([year, month, day, h, m, s, ms]: [i32; 7]) -> Result<DateTime> {
    let y = i64::from(year) + i64::from(month).div_euclid(12);
    let t = DateTime::new(
        i16::try_from(y)?,
        (month.rem_euclid(12) + 1) as i8,
        1,
        0,
        0,
        0,
        0,
    )?;
    let total = ((i64::from(h) * 60 + i64::from(m)) * 60 + i64::from(s)) * 1000 + i64::from(ms);
    Ok(t.checked_add(Span::new().try_days(i64::from(day) - 1)?)?
        .checked_add(Span::new().try_milliseconds(total)?)?)
}
fn local_millis(tz: &TimeZone, t: DateTime) -> Result<u64> {
    let stamp = tz.to_ambiguous_timestamp(t);
    let value = stamp.later()?;
    Ok(value.as_millisecond() as u64)
}
fn week_index(day: i32, dow: i32) -> i32 {
    (day + 6 + (dow - day).rem_euclid(7)) / 7
}
impl App {
    pub(super) fn calendar_api(&mut self, m: &Member, args: &[u32]) -> Result<u64> {
        let name = m.name.as_str();
        let sig = m.sig.as_str();
        if name == "getInstance" || name == "<init>" {
            let (id, tail) = if name == "getInstance" {
                (self.named(GREG, "")?, args)
            } else {
                (*args.first().context("缺少日曆")?, &args[1..])
            };
            let zone = if sig.starts_with("(Ljava/util/TimeZone;") {
                self.obj(*tail.first().context("缺少時區")?)?.text.clone()
            } else {
                time_zone::default_id()
            };
            let mut millis = Timestamp::now().as_millisecond() as u64;
            if sig.starts_with("(I") {
                ensure!((3..=6).contains(&tail.len()), "日曆建構子參數無效");
                let mut fields = [0; 7];
                for (to, &n) in fields.iter_mut().zip(tail) {
                    *to = n as i32;
                }
                if m.owner == java_time::DATE {
                    fields[0] = fields[0].checked_add(1900).context("年份溢位")?;
                }
                millis = local_millis(&time_zone::resolve(&zone)?, normalize(fields)?)?;
            }
            let o = self.obj_mut(id)?;
            o.text = zone;
            o.scalar = millis;
            return Ok(if name == "getInstance" { id.into() } else { 0 });
        }
        let (&id, params) = args.split_first().context("缺少日曆")?;
        let millis = self.obj(id)?.scalar;
        let zone = self.obj(id)?.text.clone();
        match (name, sig, params) {
            ("getTimeInMillis", "()J", []) => return Ok(millis),
            ("setTimeInMillis", "(J)V", [_, _]) => {
                self.obj_mut(id)?.scalar = api::pair(params, 0)?;
                return Ok(0);
            }
            ("setTime", "(Ljava/util/Date;)V", [date]) => {
                self.obj_mut(id)?.scalar = self.obj(*date)?.scalar;
                return Ok(0);
            }
            ("getTime", "()Ljava/util/Date;", []) => {
                let date = self.named(java_time::DATE, "")?;
                self.obj_mut(date)?.scalar = millis;
                return Ok(date.into());
            }
            ("getTimeZone", "()Ljava/util/TimeZone;", []) => {
                return Ok(self.named(time_zone::TYPE, &zone)?.into());
            }
            ("setTimeZone", "(Ljava/util/TimeZone;)V", [tz]) => {
                self.obj_mut(id)?.text = self.obj(*tz)?.text.clone();
                return Ok(0);
            }
            ("clone", "()Ljava/lang/Object;", []) => {
                let other = self.named(GREG, &zone)?;
                self.obj_mut(other)?.scalar = millis;
                return Ok(other.into());
            }
            ("getFirstDayOfWeek" | "getMinimalDaysInFirstWeek", "()I", []) => return Ok(1),
            _ => (),
        }
        let tz = time_zone::resolve(&zone)?;
        let time = Timestamp::from_millisecond(millis as i64)?;
        let dt = tz.to_datetime(time);
        let mut fields = local_fields(dt);
        let [year, month, day, h, min, s, ms] = fields;
        let doy = i32::from(dt.day_of_year());
        let dow = i32::from(dt.weekday().to_sunday_one_offset());
        let new = match (name, sig, params) {
            ("get", "(I)I", [field]) => {
                let value = match *field {
                    0 => i32::from(year > 0),
                    1 => {
                        if year > 0 {
                            year
                        } else {
                            1 - year
                        }
                    }
                    2 => month,
                    3 => {
                        let week = week_index(doy, dow);
                        if month == 11 && day + 7 - dow > 31 {
                            1
                        } else {
                            week
                        }
                    }
                    4 => week_index(day, dow),
                    5 => day,
                    6 => doy,
                    7 => dow,
                    8 => (day - 1) / 7 + 1,
                    9 => h / 12,
                    10 => h % 12,
                    11 => h,
                    12 => min,
                    13 => s,
                    14 => ms,
                    15 | 16 => {
                        let (base, dst) = time_zone::seasonal(&tz);
                        let total = tz.to_offset(time).seconds();
                        if *field == 16 {
                            if tz.to_offset_info(time).dst().is_dst() {
                                dst * 1000
                            } else {
                                0
                            }
                        } else if tz.to_offset_info(time).dst().is_dst() {
                            base * 1000
                        } else {
                            total * 1000
                        }
                    }
                    _ => {
                        return self.exception(
                            "Ljava/lang/ArrayIndexOutOfBoundsException;",
                            "日曆欄位無效",
                        );
                    }
                };
                return Ok(u64::from(value as u32));
            }
            ("clear", "()V", []) => normalize([1970, 0, 1, 0, 0, 0, 0])?,
            ("set", "(III)V" | "(IIIII)V" | "(IIIIII)V", p) if p.len() <= 6 => {
                for (to, &n) in fields.iter_mut().zip(p) {
                    *to = n as i32;
                }
                normalize(fields)?
            }
            ("set", "(II)V", [field, value]) => {
                let v = *value as i32;
                match field {
                    1 => fields[0] = v,
                    2 => fields[1] = v,
                    5 => fields[2] = v,
                    6 => {
                        fields[1] = 0;
                        fields[2] = v;
                    }
                    7 => fields[2] = day + ((i64::from(v) - 1).rem_euclid(7) as i32 + 1) - dow,
                    9 => fields[3] = h % 12 + v.checked_mul(12).context("日曆時間過大")?,
                    10 => fields[3] = v.checked_add(h / 12 * 12).context("日曆時間過大")?,
                    11..=14 => fields[*field as usize - 8] = v,
                    _ => bail!("尚未支援寫入日曆欄位 {field}"),
                }
                normalize(fields)?
            }
            ("add", "(II)V", [field, amount]) => {
                let n = i64::from(*amount as i32);
                let span = match field {
                    1 => Span::new().try_years(n)?,
                    2 => Span::new().try_months(n)?,
                    3 | 4 | 8 => Span::new().try_days(n * 7)?,
                    5..=7 => Span::new().try_days(n)?,
                    9..=14 => {
                        let scale =
                            [43200000, 3600000, 3600000, 60000, 1000, 1][*field as usize - 9];
                        let next = (millis as i64)
                            .checked_add(n * scale)
                            .context("日曆時間過大")?;
                        self.obj_mut(id)?.scalar = next as u64;
                        return Ok(0);
                    }
                    _ => bail!("尚未支援日曆增量 {field}"),
                };
                dt.checked_add(span)?
            }
            _ => bail!("尚未支援此日曆操作 {name}{sig}"),
        };
        self.obj_mut(id)?.scalar = local_millis(&tz, new)?;
        Ok(0)
    }
}
