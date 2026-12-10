#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
fixture=$(mktemp -d)
fixture=$(cd "$fixture" && pwd -P)
launcher_pid=
cleanup() {
    if [ -n "$launcher_pid" ]; then
        kill "$launcher_pid" 2>/dev/null || :
        wait "$launcher_pid" 2>/dev/null || :
    fi
    rm -rf "$fixture"
}
trap cleanup EXIT
runtime=$fixture/opt/agenticos/local-ai
card=$fixture/sys/class/drm/renderD128
status=$fixture/run/agenticos-local-ai
mkdir -p "$runtime/cuda/lib" "$runtime/runtime" "$fixture/usr/bin" "$fixture/bin" \
    "$fixture/dev" "$fixture/proc" "$card/device" "$fixture/usr/share/vulkan/icd.d" "$status"
sed -e "s|/opt/agenticos|$fixture/opt/agenticos|g" \
    -e "s|/var/lib/agenticos-local-ai|$fixture/data|g" \
    -e "s|/usr/bin/llama-server|$fixture/usr/bin/llama-server|g" \
    -e "s|/usr/share/vulkan/icd.d|$fixture/usr/share/vulkan/icd.d|g" \
    -e "s|/sys/class/drm|$fixture/sys/class/drm|g" \
    -e "s|/dev/nvidia|$fixture/dev/nvidia|g" \
    -e "s|/dev/dri|$fixture/dev/dri|g" \
    -e "s|/proc/meminfo|$fixture/proc/meminfo|g" \
    -e "s|/run/agenticos-local-ai|$status|g" \
    linux/installer/local-ai-server > "$fixture/server"
cp linux/installer/local-ai-cuda-run "$runtime/cuda/run"
ln -s /dev/null "$fixture/dev/nvidiactl"
ln -s /dev/null "$fixture/dev/nvidia-uvm"
mkdir "$fixture/dev/dri"
ln -s /dev/null "$fixture/dev/dri/renderD128"
ln -s /drivers/nouveau "$card/device/driver"
printf '%s\n' 0x10de > "$card/device/vendor"
printf '%s\n' 'MemTotal: 2097152 kB' > "$fixture/proc/meminfo"
touch "$fixture/usr/share/vulkan/icd.d/nouveau_icd.x86_64.json"

cat > "$fixture/bin/uname" <<'EOF'
#!/bin/sh
printf '%s\n' "${TEST_ARCH:-x86_64}"
EOF
cat > "$fixture/bin/timeout" <<'EOF'
#!/bin/sh
[ "$1 $2 $3" = '-k 2 10' ] || exit 2
shift 3
exec "$@"
EOF
cat > "$fixture/opt/agenticos/agenticos" <<'EOF'
#!/bin/sh
printf '模型 %s models 4096 192 96 1 1\n' "${TEST_RUNTIME:-modern}"
printf '1 checksum test.gguf https://example.invalid/test.gguf\n'
EOF
cat > "$runtime/cuda/loader" <<'EOF'
#!/bin/sh
[ "$1" = --library-path ] && [ "${2%:*}" = "$TEST_RUNTIME_DIR/cuda/lib" ] || exit 2
shift 2
exec "$@"
EOF
cat > "$runtime/cuda/llama-server" <<'EOF'
#!/bin/sh
if [ "$1" = --list-devices ]; then
    printf '%s\n' 'ggml_cuda_init: CUDA0: diagnostic' 'Available devices:'
    [ "${TEST_CUDA_LIST:-device}" != empty ] || exit 0
    printf '%s\n' '  CUDA0: NVIDIA GeForce RTX 4060 Ti (16384 MiB, 15000 MiB free)'
    [ "${TEST_CUDA_LIST:-device}" != error ]
    exit $?
fi
printf 'CUDA %s\n' "$*" >> "$TEST_LOG"
if [ "${TEST_CUDA_HOLD:-0}" = 1 ]; then
    printf '%s\n' "$$" > "$TEST_LOG.pid"
    exec sleep 30
fi
exit "${TEST_CUDA_EXIT:-0}"
EOF
cat > "$runtime/runtime/llama-server" <<'EOF'
#!/bin/sh
if [ "$1" = --list-devices ]; then
    case "${TEST_VULKAN_LIST:-nvk}" in
        nvk) printf '%s\n' 'Available devices:' '  Vulkan0: Intel (2048 MiB)' '  Vulkan1: NVIDIA GeForce (16384 MiB)' ;;
        amd) printf '%s\n' 'Available devices:' '  Vulkan0: llvmpipe (2048 MiB)' '  Vulkan1: AMD Radeon (8192 MiB)' ;;
        software) printf '%s\n' 'Available devices:' '  Vulkan0: llvmpipe (2048 MiB)' ;;
    esac
    exit 0
fi
case " $* " in
    *' --device Vulkan1 '*) printf 'VULKAN %s\n' "$*" >> "$TEST_LOG"; exit "${TEST_VULKAN_EXIT:-0}" ;;
    *' --device none '*) printf 'CPU %s\n' "$*" >> "$TEST_LOG"; exit 0 ;;
esac
exit 2
EOF
cp "$runtime/runtime/llama-server" "$fixture/usr/bin/llama-server"
chmod +x "$fixture/server" "$fixture/bin/"* "$fixture/opt/agenticos/agenticos" \
    "$runtime/cuda/loader" "$runtime/cuda/run" "$runtime/cuda/llama-server" \
    "$runtime/runtime/llama-server" "$fixture/usr/bin/llama-server"
export PATH="$fixture/bin:$PATH" TEST_LOG="$fixture/backend.log" TEST_RUNTIME_DIR="$runtime"

expect_sequence() {
    actual=$(awk '{print $1}' "$TEST_LOG" | paste -sd ' ' -)
    [ "$actual" = "$1" ] || { printf '預期 %s，實際 %s\n' "$1" "$actual" >&2; exit 1; }
    : > "$TEST_LOG"
}
expect_runtime() {
    [ -r /proc/self/stat ] || return 0
    awk -F '\t' -v backend="$1" -v device="$2" -v pid="${3:-}" '
        NF == 6 && $1 == "v1" && $2 ~ /^[0-9]+$/ && $3 ~ /^[0-9]+$/ &&
        $4 == backend && $5 == device && $6 == "qwen3-0.6b" && (pid == "" || $2 == pid) { found=1 }
        END { exit !found }
    ' "$status/runtime"
}
"$fixture/server"
grep -q -- '--device CUDA0 --fit on --fit-target 1024 --n-gpu-layers auto' "$TEST_LOG"
grep -q -- '--load-mode mmap --lazy-mode on --no-op-offload' "$TEST_LOG"
expect_sequence 'CUDA'
TEST_CUDA_LIST=empty "$fixture/server"
expect_sequence 'VULKAN'
TEST_CUDA_LIST=error "$fixture/server"
expect_sequence 'VULKAN'
TEST_CUDA_EXIT=1 "$fixture/server"
expect_sequence 'CUDA VULKAN'
TEST_CUDA_EXIT=1 TEST_VULKAN_EXIT=1 "$fixture/server"
grep -q -- '--device none --n-gpu-layers 0' "$TEST_LOG"
expect_sequence 'CUDA VULKAN CPU'
expect_runtime cpu none
TEST_ARCH=aarch64 "$fixture/server"
expect_sequence 'VULKAN'
TEST_RUNTIME=alpine "$fixture/server"
grep -q -- '--device Vulkan1 --n-gpu-layers 99' "$TEST_LOG"
expect_sequence 'VULKAN'
printf '%s\n' 0x1002 > "$card/device/vendor"
TEST_CUDA_EXIT=1 TEST_VULKAN_LIST=amd "$fixture/server"
expect_sequence 'CUDA VULKAN'
TEST_CUDA_LIST=error TEST_VULKAN_LIST=software "$fixture/server"
expect_sequence 'CPU'
TEST_CUDA_HOLD=1 "$fixture/server" &
launcher_pid=$!
for retry in 1 2 3 4 5; do
    if [ -s "$TEST_LOG.pid" ] && expect_runtime cuda CUDA0 "$(cat "$TEST_LOG.pid")"; then break; fi
    sleep 1
done
cuda_pid=$(cat "$TEST_LOG.pid")
expect_runtime cuda CUDA0 "$cuda_pid"
kill -0 "$cuda_pid"
kill -TERM "$launcher_pid"
wait "$launcher_pid"
launcher_pid=
if kill -0 "$cuda_pid" 2>/dev/null; then
    printf '%s\n' '停止服務後仍有 CUDA 程序存活。' >&2
    exit 1
fi
expect_sequence 'CUDA'
printf '%s\n' 0x10de > "$card/device/vendor"
rm "$fixture/dev/nvidia-uvm"
"$fixture/server"
expect_sequence 'VULKAN'
rm "$runtime/cuda/run" "$fixture/dev/dri/renderD128"
"$fixture/server"
expect_sequence 'CPU'
printf '%s\n' '本地 AI 測試通過。CUDA 優先、探測及執行失敗、服務停止、其他架構與 CPU 路徑均符合預期。'
