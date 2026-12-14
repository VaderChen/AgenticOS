#!/usr/bin/env python3
"""從 MIT KEMAR 原始量測產生 AgenticOS 的 48 kHz 虛擬 7.1 雙耳濾波器。"""

import argparse
import hashlib
import io
from pathlib import Path
import re
import struct
import wave
import zipfile

import numpy as np


SOURCE_SHA256 = "3fb533f7af95a6c07944f31a2a1d9dca0c77ab525a44865fc508009efb692ef6"
SOURCE_RATE, RATE, TAPS = 44100, 48000, 576
FFT_SIZE = 4096
# 方位角以右方為正，順序為 FL、FR、FC、BL、BR、SL、SR。
AZIMUTHS = (-30, 30, 0, -150, 150, -90, 90)


def read_response(archive, member):
    with wave.open(io.BytesIO(archive.read(member)), "rb") as audio:
        if (audio.getnchannels(), audio.getsampwidth(), audio.getframerate(), audio.getnframes()) != (
            1, 2, SOURCE_RATE, 512
        ):
            raise ValueError(f"量測檔格式錯誤 {member}")
        return np.frombuffer(audio.readframes(512), dtype="<i2").astype(np.float64) / 32768


def diffuse_equalizer(rings):
    frequencies = np.fft.rfftfreq(FFT_SIZE, 1 / SOURCE_RATE)
    elevations = sorted(rings)
    edges = [-45, *((a + b) / 2 for a, b in zip(elevations, elevations[1:])), 90]
    # 每環先取方位能量平均，再依實測仰角帶的球面面積加權。
    areas = np.diff(np.sin(np.deg2rad(edges)))
    power = sum(
        weight * np.mean(np.abs(np.fft.rfft(list(rings[elevation].values()), FFT_SIZE)) ** 2, axis=0)
        for elevation, weight in zip(elevations, areas)
    ) / areas.sum()
    smooth = power.copy()
    step = frequencies[1]
    for i, frequency in enumerate(frequencies[1:], 1):
        low = int(frequency / 2 ** (1 / 12) / step)
        high = min(len(power), int(frequency * 2 ** (1 / 12) / step) + 1)
        smooth[i] = np.mean(power[low:high])
    reference = np.sqrt(np.mean(smooth[(frequencies >= 450) & (frequencies <= 1200)]))
    normalized = smooth / reference**2
    # 正則化無響室喇叭的超低頻與極高頻，限制反轉增益並保留原量測的雙耳相位差。
    floor = 0.18 + 0.32 * np.clip((180 - frequencies) / 180, 0, 1) ** 2
    floor += 0.9 * np.clip((frequencies - 12000) / 6500, 0, 1) ** 2
    magnitude = np.clip(1 / np.sqrt(normalized + floor**2), 0.15, 2)
    cepstrum = np.fft.irfft(np.log(magnitude))
    cepstrum[1:FFT_SIZE//2] *= 2
    cepstrum[FFT_SIZE//2+1:] = 0
    return np.exp(np.fft.rfft(cepstrum))


def resample(response):
    # 所有耳朵與方向共用同一時間原點，從原始取樣位置 16 開始保留到達延遲。
    positions = 16 + np.arange(TAPS) * SOURCE_RATE / RATE
    indices = np.floor(positions).astype(int)[:, None] + np.arange(-23, 25)
    distances = positions[:, None] - indices
    phase = np.pi * distances / 24
    weights = np.sinc(distances) * (0.42 + 0.5 * np.cos(phase) + 0.08 * np.cos(2 * phase))
    weights[np.abs(distances) >= 24] = 0
    weights /= weights.sum(axis=1, keepdims=True)
    values = np.sum(response[indices] * weights, axis=1)
    values[:8] *= np.sin(np.linspace(0, np.pi / 2, 8)) ** 2
    values[-32:] *= np.cos(np.linspace(0, np.pi / 2, 32)) ** 2
    return values


def profile(archive, ear):
    rings = {}
    for member in sorted(archive.namelist()):
        match = re.fullmatch(rf"elev(-?\d+)/{ear}\1e(\d{{3}})a\.wav", member)
        if match:
            elevation, azimuth = map(int, match.groups())
            rings.setdefault(elevation, {})[azimuth] = read_response(archive, member)
    if sum(map(len, rings.values())) != 710:
        raise ValueError(f"{ear} 耳廓的量測方向數不符")
    equalizer = diffuse_equalizer(rings)
    polarity = 1 if ear == "L" else -1

    def response(azimuth, elevation):
        hrir = rings[elevation][(azimuth * polarity) % 360]
        return resample(np.fft.irfft(np.fft.rfft(hrir, FFT_SIZE) * equalizer))

    filters = np.array([[(response(a,e), response(-a,e)) for a in AZIMUTHS]
                        for e in (0, -10, -20, 10, 20)])
    front = np.abs(np.fft.rfft(filters[0, 2, 0], FFT_SIZE))
    band = (np.fft.rfftfreq(FFT_SIZE, 1 / RATE) >= 500) & (np.fft.rfftfreq(FFT_SIZE, 1 / RATE) <= 1000)
    return filters / np.sqrt(np.mean(front[band] ** 2))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path, help="MIT Media Lab 提供的 full.zip")
    parser.add_argument("output", type=Path, help="輸出 .bin 濾波器")
    args = parser.parse_args()
    if hashlib.sha256(args.archive.read_bytes()).hexdigest() != SOURCE_SHA256:
        parser.error("MIT KEMAR 原始資料的 SHA-256 不符")
    with zipfile.ZipFile(args.archive) as archive:
        filters = np.stack([profile(archive, ear) for ear in ("L", "R")], axis=1).reshape(-1, 7, 2, TAPS)
    args.output.write_bytes(b"AOSHRIR2" + struct.pack("<III", RATE, TAPS, len(filters))
                            + filters.astype("<f4").tobytes())


if __name__ == "__main__":
    main()
