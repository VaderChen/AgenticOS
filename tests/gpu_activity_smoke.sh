#!/bin/sh
# 在專案根目錄執行，使用已建置的 Linux 版本與本機離線映像。
set -eu
mkdir -p build
d=$(mktemp -d "$PWD/build/gpu-activity-test.XXXXXX")
trap 'rm -rf "$d"' EXIT
for i in 1 2; do
  device="0000:0$i:00.0"
  mkdir -p "$d/class/drm/$device" "$d/class/drm/card$i"
  ln -s "../$device" "$d/class/drm/card$i/device"
  ln -s /drivers/nvidia "$d/class/drm/$device/driver"
done
cat > "$d/nvidia-smi" <<'STUB'
#!/bin/sh
i=$(($(cat /tmp/gpu-sample-count)+1))
echo "$i" >/tmp/gpu-sample-count
load=0
if test "$i" = 2;then load=90;fi
echo "00000000:01:00.0,$load,0,4096,50,4046,40,GPU A"
echo "00000000:02:00.0,N/A,0,4096,4050,46,40,GPU B"
STUB
chmod +x "$d/nvidia-smi"
docker run --rm --init --network none --pull never --platform linux/amd64 \
  -v "$PWD/target/x86_64-unknown-linux-musl/release/agenticos:/opt/agenticos/agenticos:ro" \
  -v "$d/class:/sys/class:ro" -v "$d/nvidia-smi:/usr/local/bin/nvidia-smi:ro" \
  -v "$PWD/tests/gpu_activity_smoke.py:/check.py:ro" \
  --entrypoint python3 agenticos-ooxml-preview:amd64 /check.py
