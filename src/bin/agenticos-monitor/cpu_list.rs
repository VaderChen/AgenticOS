//! 解析 Linux sysfs 的 CPU 編號清單，查詢時才展開所需範圍。
use std::ops::RangeInclusive;

#[derive(PartialEq, Eq)]
pub(super) struct CpuList(Vec<RangeInclusive<u32>>);

impl CpuList {
    pub fn parse(text: &str) -> Option<Self> {
        let mut ranges: Vec<RangeInclusive<u32>> = Vec::new();
        for part in text.trim().split(',') {
            let first_range = ranges.len();
            for item in part.split_ascii_whitespace() {
                let (lo, hi) = item.split_once('-').unwrap_or((item, item));
                let lo = lo.parse().ok()?;
                let hi = hi.parse().ok()?;
                if hi < lo || ranges.last().is_some_and(|previous| *previous.end() >= lo) {
                    return None;
                }
                ranges.push(lo..=hi);
            }
            if first_range == ranges.len() {
                return None;
            }
        }
        Some(Self(ranges))
    }

    pub fn len(&self) -> u64 {
        self.0
            .iter()
            .map(|range| u64::from(range.end() - range.start()) + 1)
            .sum()
    }

    pub fn contains(&self, cpu: u32) -> bool {
        self.0.iter().any(|range| range.contains(&cpu))
    }

    pub fn ids_from(&self, first: u32) -> impl Iterator<Item = u32> + '_ {
        self.0
            .iter()
            .flat_map(move |range| first.max(*range.start())..=*range.end())
    }
}
