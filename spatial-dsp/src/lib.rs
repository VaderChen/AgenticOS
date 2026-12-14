//! 實測 HRIR 的虛擬 7.1，將七個方向與低頻效果繪製成雙耳。
use realfft::{ComplexToReal, RealFftPlanner, RealToComplex, num_complex::Complex32};
use std::sync::Arc;

pub const RATE: u32 = 48_000;
pub const BLOCK: usize = 64;
pub const CHANNELS: usize = 8;
const TAPS: usize = 576;
const PARTITIONS: usize = TAPS / BLOCK;
const TRANSFORM: usize = 2 * BLOCK;
const BINS: usize = BLOCK + 1;
const DIRECTIONAL: [usize; 7] = [0, 1, 2, 4, 5, 6, 7];
pub const LFE: usize = 3;
const LFE_GAIN: f32 = 0.5;
const HEADER: usize = 20;
const PROFILE_BYTES: usize = DIRECTIONAL.len() * 2 * TAPS * 4;
const HRIR: &[u8; HEADER + 10 * PROFILE_BYTES] =
    include_bytes!("../../assets/audio/kemar-7.1-v2.bin");

/// 採 WAVEFORMATEXTENSIBLE 的位元順序，後置和側置各有獨立輸入。
pub const SPEAKERS: [(&str, Option<i16>); CHANNELS] = [
    ("fl", Some(-30)),
    ("fr", Some(30)),
    ("fc", Some(0)),
    ("lfe", None),
    ("bl", Some(-150)),
    ("br", Some(150)),
    ("sl", Some(-90)),
    ("sr", Some(90)),
];

#[derive(Clone, Copy)]
pub struct Profile(usize);

// 水平放在最前面，後面每組高度都依標準、大耳廓排列。
pub const ELEVATIONS: [i16; 5] = [0, -10, -20, 10, 20];
impl Profile {
    pub const STANDARD: Self = Self(0);
    pub const LARGE: Self = Self(1);
    pub fn at(self, degrees: i16) -> Option<Self> {
        ELEVATIONS
            .iter()
            .position(|v| *v == degrees)
            .map(|i| Self(i * 2 + self.0 % 2))
    }
    pub fn degrees(self) -> i16 {
        ELEVATIONS[self.0 / 2]
    }
    pub fn configured(self) -> Self {
        self.at(elevation()).unwrap_or(self)
    }
}
pub fn elevation_path() -> Option<std::path::PathBuf> {
    std::env::home_dir()
        .filter(|p| p.is_absolute())
        .map(|home| home.join(".local/share/agenticos/spatial-elevation"))
}
// 只在建立音訊串流或讀取設定時存取，音訊回呼不做檔案操作。
pub fn elevation() -> i16 {
    fn read() -> Option<i16> {
        use std::io::Read;
        let path = elevation_path()?;
        let metadata = path.symlink_metadata().ok()?;
        if !metadata.is_file() || metadata.len() > 8 {
            return None;
        }
        let mut raw = String::new();
        std::fs::File::open(path)
            .ok()?
            .take(9)
            .read_to_string(&mut raw)
            .ok()?;
        raw.trim().parse().ok().filter(|v| ELEVATIONS.contains(v))
    }
    read().unwrap_or(0)
}

type Spectrum = [Complex32; BINS];
type Partitions = [Spectrum; PARTITIONS];
pub type SurroundBlock = [[f32; CHANNELS]; BLOCK];
pub type StereoBlock = [[f32; 2]; BLOCK];

fn impulse(profile: Profile, direction: usize, ear: usize) -> [f32; TAPS] {
    let start = HEADER + profile.0 * PROFILE_BYTES + (direction * 2 + ear) * TAPS * 4;
    std::array::from_fn(|i| {
        let offset = start + i * 4;
        f32::from_le_bytes(HRIR[offset..offset + 4].try_into().unwrap())
    })
}

/// 依 WAVEFORMATEXTENSIBLE 取得各聲道實際用於播放的雙耳脈衝響應。
pub fn channel_response(profile: Profile, channel: usize) -> Option<[Vec<f32>; 2]> {
    if channel == LFE {
        let mut filter = LowPass::new();
        let response: Vec<_> = (0..4096)
            .map(|i| filter.sample(if i == 0 { 1. } else { 0. }) * LFE_GAIN)
            .collect();
        return Some([response.clone(), response]);
    }
    let direction = DIRECTIONAL
        .iter()
        .position(|&candidate| candidate == channel)?;
    Some(std::array::from_fn(|ear| {
        impulse(profile, direction, ear).to_vec()
    }))
}

/// 等長分段 FFT。每個方向只做一次前向 FFT，每耳混合完頻譜再做一次反向 FFT。
pub struct Binaural {
    forward: Arc<dyn RealToComplex<f32>>,
    inverse: Arc<dyn ComplexToReal<f32>>,
    scratch: Vec<Complex32>,
    filters: Vec<[Partitions; 2]>,
    history: Vec<Partitions>,
    audible: [[bool; PARTITIONS]; DIRECTIONAL.len()],
    overlap: [[f32; BLOCK]; 2],
    slot: usize,
    lfe: LowPass,
}

impl Binaural {
    pub fn new(profile: Profile) -> Self {
        debug_assert_eq!(
            HRIR[..HEADER],
            *b"AOSHRIR2\x80\xbb\x00\x00\x40\x02\x00\x00\x0a\x00\x00\x00"
        );
        let mut planner = RealFftPlanner::<f32>::new();
        let forward = planner.plan_fft_forward(TRANSFORM);
        let inverse = planner.plan_fft_inverse(TRANSFORM);
        let mut scratch =
            vec![Complex32::default(); forward.get_scratch_len().max(inverse.get_scratch_len())];
        let mut filters = Vec::with_capacity(DIRECTIONAL.len());
        for direction in 0..DIRECTIONAL.len() {
            let mut ears = [[[Complex32::default(); BINS]; PARTITIONS]; 2];
            for (ear, filter) in ears.iter_mut().enumerate() {
                let samples = impulse(profile, direction, ear);
                for (part, spectrum) in samples.chunks_exact(BLOCK).zip(filter) {
                    let mut time = [0.; TRANSFORM];
                    time[..BLOCK].copy_from_slice(part);
                    forward
                        .process_with_scratch(&mut time, spectrum, &mut scratch)
                        .expect("HRIR 頻譜長度固定");
                }
            }
            filters.push(ears);
        }

        Self {
            forward,
            inverse,
            scratch,
            filters,
            history: vec![[[Complex32::default(); BINS]; PARTITIONS]; DIRECTIONAL.len()],
            audible: [[false; PARTITIONS]; DIRECTIONAL.len()],
            overlap: [[0.; BLOCK]; 2],
            slot: 0,
            lfe: LowPass::new(),
        }
    }

    /// 清除前一個聲音時間軸的歷史，沿用已建立的 FFT 計畫與耳廓濾波器。
    pub fn reset(&mut self) {
        self.audible.fill([false; PARTITIONS]);
        self.overlap.fill([0.; BLOCK]);
        self.slot = 0;
        self.lfe.states.fill([0.; 2]);
    }

    /// 按順序處理連續的 64 幀 PCM。初始化後只重用已有的緩衝區。
    pub fn process(&mut self, source: &SurroundBlock, output: &mut StereoBlock) {
        let mut time = [0.; TRANSFORM];
        let mut sums = [[Complex32::default(); BINS]; 2];
        for (direction, &channel) in DIRECTIONAL.iter().enumerate() {
            let mut nonzero = false;
            for (sample, frame) in time[..BLOCK].iter_mut().zip(source) {
                *sample = frame[channel];
                nonzero |= *sample != 0.;
            }
            let history = &mut self.history[direction];
            let audible = &mut self.audible[direction];
            audible[self.slot] = nonzero;
            if nonzero {
                time[BLOCK..].fill(0.);
                self.forward
                    .process_with_scratch(&mut time, &mut history[self.slot], &mut self.scratch)
                    .expect("輸入頻譜長度固定");
            }
            for (sum, filters) in sums.iter_mut().zip(&self.filters[direction]) {
                let mut slot = self.slot;
                for filter in filters {
                    if audible[slot] {
                        for ((bin, input), coefficient) in
                            sum.iter_mut().zip(&history[slot]).zip(filter)
                        {
                            *bin += input * coefficient;
                        }
                    }
                    slot = if slot == 0 { PARTITIONS - 1 } else { slot - 1 };
                }
            }
        }
        self.slot = (self.slot + 1) % PARTITIONS;
        let norm = 1. / TRANSFORM as f32;
        for (ear, sum) in sums.iter_mut().enumerate() {
            self.inverse
                .process_with_scratch(sum, &mut time, &mut self.scratch)
                .expect("輸出頻譜長度固定");
            for (i, frame) in output.iter_mut().enumerate() {
                frame[ear] = time[i] * norm + self.overlap[ear][i];
                self.overlap[ear][i] = time[BLOCK + i] * norm;
            }
        }
        for (frame, input) in output.iter_mut().zip(source) {
            let bass = self.lfe.sample(input[LFE]) * LFE_GAIN;
            frame[0] += bass;
            frame[1] += bass;
        }
    }
}

/// 兩級二階 Butterworth 串接成四階 Linkwitz–Riley 120 Hz 低通。
struct LowPass {
    b0: f32,
    a1: f32,
    a2: f32,
    states: [[f32; 2]; 2],
}

impl LowPass {
    fn new() -> Self {
        let k = (std::f32::consts::PI * 120. / RATE as f32).tan();
        let k2 = k * k;
        let damping = std::f32::consts::SQRT_2 * k;
        let norm = 1. / (1. + damping + k2);
        Self {
            b0: k2 * norm,
            a1: 2. * (k2 - 1.) * norm,
            a2: (1. - damping + k2) * norm,
            states: [[0.; 2]; 2],
        }
    }

    fn sample(&mut self, mut input: f32) -> f32 {
        for [z1, z2] in &mut self.states {
            let feed = self.b0 * input;
            let output = feed + *z1;
            *z1 = 2. * feed - self.a1 * output + *z2;
            *z2 = feed - self.a2 * output;
            input = output;
        }
        input
    }
}

/// 一個區塊的預看時間。左右耳共用增益，以保留聲源定位線索。
pub struct Headroom {
    delayed: StereoBlock,
    cap: f32,
    gain: f32,
}

impl Default for Headroom {
    fn default() -> Self {
        Self {
            delayed: [[0.; 2]; BLOCK],
            cap: 1.0,
            gain: 1.0,
        }
    }
}

impl Headroom {
    pub fn process(&mut self, block: &mut StereoBlock) {
        let peak = block.iter().flatten().fold(0f32, |max, x| max.max(x.abs()));
        let next_cap = (0.89 / peak).min(1.0);
        let start = self.gain.min(self.cap);
        let end = (start + (self.cap - start) * 0.025).min(next_cap);
        let step = (end - start) / BLOCK as f32;
        for (i, (frame, delayed)) in block.iter_mut().zip(&mut self.delayed).enumerate() {
            let gain = start + step * (i + 1) as f32;
            let input = *frame;
            *frame = [delayed[0] * gain, delayed[1] * gain];
            *delayed = input;
        }
        self.cap = next_cap;
        self.gain = end;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn elevation_and_output_level() {
        for base in [Profile::STANDARD, Profile::LARGE] {
            assert!(base.at(11).is_none());
            for channel in 0..CHANNELS {
                let responses =
                    ELEVATIONS.map(|e| channel_response(base.at(e).unwrap(), channel).unwrap());
                for i in 0..5 {
                    for j in 0..i {
                        assert_eq!(responses[i] == responses[j], channel == LFE);
                    }
                }
            }
        }
        let mut limiter = Headroom::default();
        let mut samples = [[0.25, -0.125]; BLOCK];
        limiter.process(&mut samples);
        limiter.process(&mut samples);
        assert_eq!(samples, [[0.25, -0.125]; BLOCK]);
    }

    #[test]
    fn all_directions_match_the_measured_firs_across_block_boundaries() {
        for profile in (0..10).map(Profile) {
            for (direction, &channel) in DIRECTIONAL.iter().enumerate() {
                let mut render = Binaural::new(profile);
                let mut input = [[0.; CHANNELS]; BLOCK];
                let expected = [
                    impulse(profile, direction, 0),
                    impulse(profile, direction, 1),
                ];
                input[BLOCK - 1][channel] = 1.;
                let mut out = [[0.; 2]; BLOCK];
                for block in 0..=PARTITIONS {
                    render.process(&input, &mut out);
                    for (i, frame) in out.iter().enumerate() {
                        let tap = (block * BLOCK + i).wrapping_sub(BLOCK - 1);
                        for (ear, samples) in expected.iter().enumerate() {
                            let target = samples.get(tap).copied().unwrap_or(0.);
                            assert!((frame[ear] - target).abs() < 2e-6, "{channel}/{ear}/{tap}");
                        }
                    }
                    input[BLOCK - 1][channel] = 0.;
                }
            }
        }
        for (front, side, rear, ear) in [(0, 5, 3, 0), (1, 6, 4, 1)] {
            let rear = impulse(Profile::STANDARD, rear, ear);
            assert_ne!(impulse(Profile::STANDARD, front, ear), rear);
            assert_ne!(impulse(Profile::STANDARD, side, ear), rear);
        }
    }

    #[test]
    fn mixed_channels_and_multiple_input_partitions_match_direct_convolution() {
        let mut render = Binaural::new(Profile::STANDARD);
        let input: Vec<[f32; CHANNELS]> = (0..BLOCK * 4)
            .map(|i| {
                std::array::from_fn(|c| {
                    if c == LFE {
                        0.
                    } else {
                        ((i * 9 + c * 7) % 23) as f32 * 0.002
                    }
                })
            })
            .collect();
        let mut output = [[0.; 2]; BLOCK];
        let hrir: Vec<_> = (0..DIRECTIONAL.len())
            .map(|direction| {
                [
                    impulse(Profile::STANDARD, direction, 0),
                    impulse(Profile::STANDARD, direction, 1),
                ]
            })
            .collect();
        for (block, samples) in input.chunks_exact(BLOCK).enumerate() {
            render.process(samples.try_into().unwrap(), &mut output);
            for (i, stereo) in output.iter().enumerate() {
                let n = block * BLOCK + i;
                for (ear, sample) in stereo.iter().enumerate() {
                    let direct: f32 = hrir
                        .iter()
                        .zip(DIRECTIONAL)
                        .map(|(ears, channel)| {
                            ears[ear]
                                .iter()
                                .take(n + 1)
                                .enumerate()
                                .map(|(tap, coeff)| coeff * input[n - tap][channel])
                                .sum::<f32>()
                        })
                        .sum();
                    assert!((*sample - direct).abs() < 2e-6);
                }
            }
        }
    }

    #[test]
    fn lfe_is_centered_and_the_limiter_preserves_ear_balance() {
        let energy = |frequency: f32| {
            let mut render = Binaural::new(Profile::LARGE);
            let mut out = [[0.; 2]; BLOCK];
            let mut energy = 0.;
            for block in 0..100 {
                let input = std::array::from_fn(|i| {
                    let mut frame = [0.; CHANNELS];
                    frame[LFE] = (std::f32::consts::TAU * frequency * (block * BLOCK + i) as f32
                        / RATE as f32)
                        .sin();
                    frame
                });
                render.process(&input, &mut out);
                if block >= 50 {
                    for [left, right] in out {
                        assert_eq!(left, right);
                        energy += left * left;
                    }
                }
            }
            energy
        };
        assert!(energy(60.) > 100.);
        assert!(energy(1000.) < energy(60.) / 10_000.);

        let mut limiter = Headroom::default();
        let mut samples = [[4., 2.]; BLOCK];
        limiter.process(&mut samples);
        assert_eq!(samples, [[0.; 2]; BLOCK]);
        samples.fill([0.; 2]);
        limiter.process(&mut samples);
        for [left, right] in samples {
            assert!(left > 0.85 && left <= 0.891);
            assert_eq!(left, right * 2.);
        }
    }
}
