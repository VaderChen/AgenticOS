"""將定鏡縮時影片轉成可隨機讀取的等距 JPEG 畫格，省去長時間解碼和音軌。"""
from pathlib import Path
import struct
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1] / "assets"
with tempfile.TemporaryDirectory() as temp:
    subprocess.run(["ffmpeg", "-v", "error", "-i", root / "video_e981ef53.mp4",
                    "-an", "-vf", "scale=1280:720", "-q:v", "3", Path(temp) / "%04d.jpg"], check=True)
    frames = sorted(Path(temp).glob("*.jpg"))
    offsets = [4 * (len(frames) + 1)]
    for frame in frames:
        offsets.append(offsets[-1] + frame.stat().st_size)
    with (root / "day-cycle.mjpg").open("wb") as pack:
        for offset in offsets:
            pack.write(struct.pack("<I", offset))
        for frame in frames:
            pack.write(frame.read_bytes())
