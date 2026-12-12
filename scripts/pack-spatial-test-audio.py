#!/usr/bin/env python3
"""驗證原始 SpeakerEject 樣品，轉成測試台使用的無損 8 聲道 PCM 壓縮資料。"""

import argparse
import hashlib
from pathlib import Path
import subprocess
import zlib

import numpy as np


SAMPLES = {
    "tone": ("surround-test-7.1.wav", "d1e4ca4dd6ed203775f7f69aabea5452c060a3a53106a7eb4139faf2c493aed3", 8, 16),
    "voice": ("surround-test-7.1-voice.flac", "529a01fd30e4780c4075e8f95b1828172beab84a17786962a8e55271861a7f9d", 8, 24),
    "bass": ("surround-test-5.1-lfe.wav", "d5466bdb0ff623ff2bb3e4a8dbe4994bbfc0568fb33c5e63f19963c563ccbe60", 6, 8),
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    for kind, (name, sha, channels, seconds) in SAMPLES.items():
        source = args.source / name
        if hashlib.sha256(source.read_bytes()).hexdigest() != sha:
            parser.error(f"{name} 的 SHA-256 不符")
        pcm = subprocess.check_output([
            "ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error", "-i", source,
            "-map", "0:a:0", "-c:a", "pcm_s16le", "-f", "s16le", "-",
        ])
        samples = np.frombuffer(pcm, dtype="<i2").reshape(-1, channels)
        if len(samples) != 48_000 * seconds:
            raise ValueError(f"{name} 的取樣數不符")
        # 5.1 低頻樣品的後方聲道為靜音。原有前方、中央、LFE 位置照原檔保留。
        if channels != 8:
            for start, end, expected in [(0, 3, [3]), (4, 7, [0, 1])]:
                active = np.flatnonzero(np.any(samples[start * 48_000:end * 48_000], axis=0))
                if active.tolist() != expected:
                    raise ValueError(f"{name} 的低頻與前置測試段不符")
            samples = np.pad(samples, [(0, 0), (0, 8 - channels)])
        else:
            for channel, segment in enumerate(np.split(samples, 8)):
                # 口述版的 LFE 名稱由中置播報，該段最後一秒才驗證低頻測試音。
                if kind == "voice" and channel == 3:
                    segment = segment[-48_000:]
                energy = np.sum(segment.astype(np.int64) ** 2, axis=0)
                if energy.argmax() != channel or np.count_nonzero(energy) != 1:
                    raise ValueError(f"{name} 的第 {channel + 1} 段聲道配置不符")
        packed = zlib.compress(samples.astype("<i2", copy=False).tobytes(), 9)
        (args.output / f"speaker-eject-{kind}.pcm.z").write_bytes(packed)


if __name__ == "__main__":
    main()
