//! 桌面與終端共用的 Linux CPU 累積計數。整機用 cpu 列，各核心用 cpuN 列。
use serde::Serialize;

pub struct CpuTicks {
    values: [u64; 8],
    fields: usize,
}

impl CpuTicks {
    pub fn aggregate(text: &str) -> Option<Self> {
        let mut cells = text.lines().next()?.split_ascii_whitespace();
        if cells.next()? != "cpu" {
            return None;
        }
        Self::parse(cells)
    }

    pub fn parse<'a>(cells: impl Iterator<Item = &'a str>) -> Option<Self> {
        let mut values = [0; 8];
        let mut fields = 0;
        // guest 與 guest_nice 已計入 user 和 nice。
        for (target, value) in values.iter_mut().zip(cells) {
            *target = value.parse().ok()?;
            fields += 1;
        }
        (fields >= 4).then_some(Self { values, fields })
    }
}

#[derive(Serialize)]
pub struct Usage {
    pub busy_percent: f64,
    pub idle_percent: f64,
    pub iowait_percent: Option<f64>,
    pub steal_percent: Option<f64>,
}

pub fn compare(before: &CpuTicks, after: &CpuTicks) -> Option<Usage> {
    if before.fields != after.fields {
        return None;
    }
    let mut delta = [0; 8];
    for (i, value) in delta.iter_mut().enumerate() {
        // iowait 也可能回落。任一計數不連續時，這個 CPU 的總量不可比較。
        *value = after.values[i].checked_sub(before.values[i])?;
    }
    let total: u128 = delta.iter().copied().map(u128::from).sum();
    if total == 0 {
        return None;
    }
    let ratio = |ticks: u128| ticks as f64 * 100.0 / total as f64;
    Some(Usage {
        busy_percent: ratio(
            total - u128::from(delta[3]) - u128::from(delta[4]) - u128::from(delta[7]),
        ),
        idle_percent: ratio(delta[3].into()),
        iowait_percent: (after.fields > 4).then(|| ratio(delta[4].into())),
        steal_percent: (after.fields > 7).then(|| ratio(delta[7].into())),
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn cpu_usage_aggregate_ignores_steal_guest_and_subsequent_lines() {
        let cpu = |s| CpuTicks::aggregate(s).unwrap();
        let before = cpu("cpu 0 0 0 0 0 0 0 0");
        let after = cpu("cpu  17 2 10 55 5 3 2 6 7 1\ncpu0 1 2 3 4");
        let result = compare(&before, &after).unwrap();
        assert_eq!(
            (
                result.busy_percent,
                result.idle_percent,
                result.iowait_percent,
                result.steal_percent
            ),
            (34., 55., Some(5.), Some(6.))
        );
        assert!(compare(&after, &after).is_none());
        assert!(compare(&after, &cpu("cpu 100 2 10 55 4 3 2 6")).is_none());
        assert!(compare(&before, &cpu("cpu 1 2 3 4")).is_none());
        assert!(CpuTicks::aggregate("cpu 1 2 3").is_none());
        assert!(CpuTicks::aggregate("cpu0 1 2 3 4").is_none());
        assert!(CpuTicks::aggregate("cpu 1 2 3 invalid").is_none());
        let large = cpu("cpu 18446744073709551615 0 0 18446744073709551615");
        assert_eq!(
            compare(&cpu("cpu 0 0 0 0"), &large).unwrap().busy_percent,
            50.
        );
    }
}
