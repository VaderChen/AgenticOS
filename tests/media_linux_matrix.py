"""以打包用的 Linux 執行檔與空間音訊外掛離線測試，不需要音效卡。

主機須有 FFmpeg（含 libx264）、Docker 及安裝 mpv-libs 的本機 Alpine 映像。
可先連線建立測試映像，以下指令的 amd64 可替換為 arm64。
printf 'FROM alpine:3.24.4\nRUN apk add --no-cache mpv-libs\n' | docker build --platform linux/amd64 -t agenticos-media-offline-qa:amd64 -
建置桌面時可用 AGENTICOS_MEDIA_SMOKE_SECONDS=60 scripts/build-linux-desktop.sh X64 啟用。
未設定時不執行。測試失敗會讓建置回報失敗。
每個架構各執行一次，例如
python3 tests/media_linux_matrix.py dist/linux-X64 --platform amd64 --seconds 60
python3 tests/media_linux_matrix.py dist/linux-ARM64 --platform arm64 --seconds 60
可用 --image 指定已安裝發行版相依套件的映像。
"""
import argparse
import array
from pathlib import Path
import subprocess
import sys
import tempfile

from media_linux_pcm_smoke import exercise_recording

ROOT = Path(__file__).resolve().parents[1]
# 僅在暫時容器內設定裝置。空間音訊使用發行版的完整 ALSA 濾波鏈。
BOOT = """
set -eu
if [ "$1" = standard ]; then
    mkdir -p /etc/alsa/conf.d
    (echo '# AgenticOS HRTF standard'; sed 's/@PROFILE@/standard/g' /template) > /etc/alsa/conf.d/99-agenticos-spatial.conf
    device=sysdefault
else
    device=default
fi
cat >/etc/asound.conf <<EOF
pcm.!$device {
    type plug
    slave {
        pcm { type file slave.pcm { type null } file "/out/audio.raw" format "raw" }
        rate 48000
        format S16_LE
        channels 2
    }
}
EOF
exec /engine
"""


def fixture(path, seconds):
    # 每半秒換頻，讓重複播放或跳過一段後再補足總長的錯誤可被偵測。
    tone = r"0.12*sin(2*PI*(330+60*mod(floor(t*2)\,13))*t)"
    video = path.suffix == ".mkv"
    channels = [tone, tone, "0", "0", "0", "0"] if video else [tone, tone]
    sound = "aevalsrc=" + "|".join(channels) + f":s=48000:d={seconds}"
    command = ["ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i", sound]
    if video:
        command += ["-f", "lavfi", "-i", f"testsrc2=size=640x360:rate=24:duration={seconds}",
                    "-c:v", "libx264", "-preset", "ultrafast", "-c:a", "aac"]
    subprocess.run([*command, str(path)], check=True)


def check_sequence(recording, seconds):
    samples = array.array("h", recording.read_bytes())
    if sys.byteorder != "little":
        samples.byteswap()
    for index in range(seconds * 2):
        # 每段取中央 250 毫秒，避開編碼延遲、音量變更及濾波器過渡。
        start = index * 48000 + 12000
        expected = 330 + 60 * (index % 13)
        for ear in (0, 1):
            window = samples[start + ear:start + 24000:2]
            hz = 4 * sum(a <= 0 < b for a, b in zip(window, window[1:]))
            if abs(hz - expected) > 16:
                raise ValueError(f"第 {index / 2:g} 秒聲道 {ear + 1} 預期 {expected} Hz，實測 {hz} Hz")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dist", type=Path)
    parser.add_argument("--platform", choices=["amd64", "arm64"], required=True)
    parser.add_argument("--image")
    parser.add_argument("--seconds", type=int, default=12)
    args = parser.parse_args()
    if args.seconds < 4:
        parser.error("音樂測試至少需要 4 秒")
    image = args.image or "agenticos-media-offline-qa:" + args.platform
    mounts = {
        "/engine": args.dist / "agenticos-media",
        "/opt/agenticos/audio/hrtf.so": args.dist / "agenticos-spatial-hrtf.so",
        "/opt/agenticos/audio/output.so": args.dist / "agenticos-spatial-output.so",
        "/template": ROOT / "linux/voice/spatial-alsa.conf",
    }
    docker = ["docker", "run", "--rm", "--network", "none", "--pull", "never",
              "--platform", "linux/" + args.platform, "-i", "--entrypoint", "sh"]
    for target, src in mounts.items():
        docker += ["-v", f"{src.resolve(strict=True)}:{target}:ro"]
    with tempfile.TemporaryDirectory() as tmp:
        for ext in ("flac", "mp3", "mkv"):
            seconds = 4 if ext == "mkv" else args.seconds
            path = Path(tmp) / ("test." + ext)
            fixture(path, seconds)
            for route, profile in [(1, "off"), (4, "standard")]:
                out = Path(tmp) / (ext + "-" + profile)
                out.mkdir()
                source = Path("/") / path.name
                cmd = [*docker, "-v", f"{path}:{source}:ro", "-v", f"{out}:/out",
                       image, "-c", BOOT, "run", profile]
                print(args.platform, ext, profile, flush=True)
                info = [6 if ext == "mkv" else 2, 48000, route]
                recording = out / "audio.raw"
                frames, changes = exercise_recording(cmd, source, seconds, recording, info)
                check_sequence(recording, seconds)
                print(f"通過，{frames} 幀，{changes} 組控制切換", flush=True)


if __name__ == "__main__":
    main()
