//! 桌面在既有事件迴圈中合併通知。網路設定開啟時縮短取樣間隔。
#[repr(C)]
#[derive(Default)]
pub struct NetworkSchedule {
    links_at: u64,
    status_at: u64,
    signal_at: u64,
    details: bool,
}

#[repr(C)]
pub struct NetworkReads {
    links: bool,
    status: bool,
    signal: bool,
}

impl NetworkSchedule {
    fn poll(
        &mut self,
        now: u64,
        route: bool,
        status: bool,
        signal: bool,
        watched: bool,
        details: bool,
        joining: bool,
    ) -> NetworkReads {
        let opened = details && !self.details;
        self.details = details;
        let links = route || opened || now >= self.links_at;
        if links {
            self.links_at = now.saturating_add(if details { 2000 } else { 15000 });
        }
        let status = route || opened || status || joining || now >= self.status_at;
        if status {
            self.status_at = now.saturating_add(if details || !watched { 2000 } else { 15000 });
        }
        let signal = route || opened || signal || now >= self.signal_at;
        if signal {
            self.signal_at = now.saturating_add(if details { 2000 } else { 15000 });
        }
        NetworkReads {
            links,
            status,
            signal,
        }
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn desktop_network_reads(
    state: &mut NetworkSchedule,
    now: u64,
    route: bool,
    status: bool,
    signal: bool,
    watched: bool,
    details: bool,
    joining: bool,
) -> NetworkReads {
    state.poll(now, route, status, signal, watched, details, joining)
}

#[unsafe(no_mangle)]
pub extern "C" fn desktop_signal_bars(db: i32) -> i32 {
    match db {
        -60..=-1 => 3,
        -75..=-61 => 2,
        -127..=-76 => 1,
        _ => 0,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn events_and_deadlines_share_one_sample() {
        let mut schedule = NetworkSchedule::default();
        let mut count = 0;
        for second in 0..60 {
            let reads = schedule.poll(second * 1000, false, false, false, true, false, false);
            count += u32::from(reads.signal);
        }
        assert_eq!(count, 4);
        assert!(
            schedule
                .poll(59001, false, false, true, true, false, false)
                .signal
        );
        assert!(
            schedule
                .poll(59002, false, false, false, true, true, false)
                .signal
        );
        assert!(
            !schedule
                .poll(60000, false, false, false, true, true, false)
                .signal
        );
        assert!(
            schedule
                .poll(61002, false, false, false, true, true, false)
                .signal
        );
        let r = schedule.poll(62000, true, false, false, true, false, false);
        assert!(r.links && r.status && r.signal);
        assert_eq!(desktop_signal_bars(-65), 2);
        assert_eq!(desktop_signal_bars(0), 0);
    }
}
