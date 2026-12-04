use chrono::{Local, SecondsFormat, Utc};
use serde::Serialize;
use std::{fs, io};

#[derive(Debug, Serialize)]
pub struct ClockStatus {
    pub utc_time: String,
    pub local_time: String,
    pub clocksource: Option<String>,
    pub kernel: Option<ClockDiscipline>,
    pub kernel_error: Option<String>,
}

#[derive(Debug, Serialize)]
pub struct ClockDiscipline {
    pub state_code: i32,
    pub state: Option<&'static str>,
    pub synchronized: Option<bool>,
    pub status_bits: i32,
    pub flags: Vec<&'static str>,
    pub offset_ns: i64,
    pub frequency_ppm: f64,
    pub max_error_us: i64,
    pub estimated_error_us: i64,
}

impl ClockDiscipline {
    fn from_timex(code: i32, time: &libc::timex) -> Self {
        let state = match code {
            libc::TIME_OK => Some("TIME_OK"),
            libc::TIME_INS => Some("TIME_INS"),
            libc::TIME_DEL => Some("TIME_DEL"),
            libc::TIME_OOP => Some("TIME_OOP"),
            libc::TIME_WAIT => Some("TIME_WAIT"),
            libc::TIME_ERROR => Some("TIME_ERROR"),
            _ => None,
        };
        let flags = [
            (libc::STA_PLL, "STA_PLL"),
            (libc::STA_PPSFREQ, "STA_PPSFREQ"),
            (libc::STA_PPSTIME, "STA_PPSTIME"),
            (libc::STA_FLL, "STA_FLL"),
            (libc::STA_INS, "STA_INS"),
            (libc::STA_DEL, "STA_DEL"),
            (libc::STA_UNSYNC, "STA_UNSYNC"),
            (libc::STA_FREQHOLD, "STA_FREQHOLD"),
            (libc::STA_PPSSIGNAL, "STA_PPSSIGNAL"),
            (libc::STA_PPSJITTER, "STA_PPSJITTER"),
            (libc::STA_PPSWANDER, "STA_PPSWANDER"),
            (libc::STA_PPSERROR, "STA_PPSERROR"),
            (libc::STA_CLOCKERR, "STA_CLOCKERR"),
            (libc::STA_NANO, "STA_NANO"),
            (libc::STA_MODE, "STA_MODE"),
        ];
        let nanos_per_unit = if time.status & libc::STA_NANO != 0 {
            1
        } else {
            1_000
        };
        Self {
            state_code: code,
            state,
            synchronized: state.map(|_| code != libc::TIME_ERROR),
            status_bits: time.status,
            flags: flags
                .into_iter()
                .filter_map(|(bit, label)| (time.status & bit != 0).then_some(label))
                .collect(),
            offset_ns: (time.offset as i64).saturating_mul(nanos_per_unit),
            frequency_ppm: time.freq as f64 / 65_536.0,
            max_error_us: time.maxerror as i64,
            estimated_error_us: time.esterror as i64,
        }
    }
}

fn discipline() -> io::Result<ClockDiscipline> {
    // SAFETY: timex 的欄位是 C 整數或整數結構，可用零初始化。
    let mut time: libc::timex = unsafe { std::mem::zeroed() };
    // SAFETY: 提供有效的可寫緩衝區。modes 保持為 0，因此只讀取狀態。
    let code = unsafe { libc::adjtimex(&mut time) };
    if code < 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(ClockDiscipline::from_timex(code, &time))
}

pub fn read() -> ClockStatus {
    let now = Utc::now();
    let (kernel, kernel_error) = match discipline() {
        Ok(discipline) => (Some(discipline), None),
        Err(error) => (None, Some(error.to_string())),
    };
    ClockStatus {
        utc_time: now.to_rfc3339_opts(SecondsFormat::Millis, true),
        local_time: now
            .with_timezone(&Local)
            .to_rfc3339_opts(SecondsFormat::Millis, true),
        clocksource: fs::read_to_string(
            "/sys/devices/system/clocksource/clocksource0/current_clocksource",
        )
        .ok()
        .map(|source| source.trim().to_owned())
        .filter(|source| !source.is_empty()),
        kernel,
        kernel_error,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn preserves_signed_offset_and_independent_error_units() {
        let mut time: libc::timex = unsafe { std::mem::zeroed() };
        time.offset = -17;
        time.freq = 98_304;
        time.maxerror = 80;
        time.esterror = 12;
        time.status = libc::STA_NANO | libc::STA_INS;
        let report = ClockDiscipline::from_timex(libc::TIME_INS, &time);
        assert_eq!(report.synchronized, Some(true));
        assert_eq!(report.state, Some("TIME_INS"));
        assert_eq!(report.flags, ["STA_INS", "STA_NANO"]);
        assert_eq!(report.offset_ns, -17);
        assert_eq!(report.frequency_ppm, 1.5);
        assert_eq!(report.max_error_us, 80);
        assert_eq!(report.estimated_error_us, 12);

        // PPS 訊號遺失時，即使 STA_UNSYNC 未設，核心仍可回報 TIME_ERROR。
        time.status = libc::STA_PPSFREQ;
        let report = ClockDiscipline::from_timex(libc::TIME_ERROR, &time);
        assert_eq!(report.synchronized, Some(false));
        assert_eq!(report.offset_ns, -17_000);

        let unknown = ClockDiscipline::from_timex(100, &time);
        assert_eq!(unknown.state_code, 100);
        assert_eq!(unknown.state, None);
        assert_eq!(unknown.synchronized, None);
    }
}
