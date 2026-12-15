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
sed -e "s|11663310784|4|g" -e "s|/opt/agenticos|$fixture/opt/agenticos|g" \
    -e "s|/var/lib/agenticos-local-ai|$fixture/data|g" \
    -e "s|/usr/local/libexec/local-ai-inkling-direct.jinja|$fixture/inkling.jinja|g" \
    -e "s|/usr/local/sbin/agenticos-inkling-draft|$fixture/draft|g" \
    -e "s|/usr/local/sbin/agenticos-inkling-rocm|$fixture/rocm|g" \
    -e "s|/usr/bin/llama-server|$fixture/usr/bin/llama-server|g" \
    -e "s|/usr/share/vulkan/icd.d|$fixture/usr/share/vulkan/icd.d|g" \
    -e "s|/sys/class/drm|$fixture/sys/class/drm|g" \
    -e "s|/dev/nvidia|$fixture/dev/nvidia|g" \
    -e "s|/dev/dri|$fixture/dev/dri|g" \
    -e "s|/etc/agenticos-local-ai/engines|$fixture/settings|g" \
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
export TEST_PROC="$fixture/proc"
printf '%s\n' 'MemTotal: 2097152 kB' > "$fixture/proc/meminfo"
touch "$fixture/usr/share/vulkan/icd.d/nouveau_icd.x86_64.json"

# macOS 的 stat 使用 BSD 選項，模擬站台的 BusyBox 介面。
if ! stat -c %s "$fixture/server" >/dev/null 2>&1; then
    cat > "$fixture/bin/stat" <<'EOF'
#!/bin/sh
[ "$1" = -c ] && [ "$2" = %s ] || exit 2
exec /usr/bin/stat -f %z "$3"
EOF
fi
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
if [ "$1" = --local-ai-budget ]; then
    [ "$2" = --launcher ] || exit 2
    if [ -n "${TEST_BUDGET:-}" ]; then
        printf '%s\n' "$TEST_BUDGET"
    else
        awk '/^MemAvailable:/ {large=($2 >= 25165824)} END {print large ? "1536 0" : "128 0"}' "$TEST_PROC/meminfo"
    fi
    exit 0
fi
printf '模型 %s models %s 192 96 1 1\n' "${TEST_RUNTIME:-modern}" "${TEST_CONTEXT:-4096}"
printf '1 checksum %s https://example.invalid/test.gguf\n' "${TEST_MODEL_FILE:-test.gguf}"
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
    printf '  CUDA0: NVIDIA GeForce RTX 4060 Ti (%s MiB, %s MiB free)\n' "${TEST_CUDA_CAPACITY:-7848}" "${TEST_CUDA_FREE:-946}"
    [ "${TEST_CUDA_LIST:-device}" != error ]
    exit $?
fi
printf 'CUDA %s\n' "$*" >> "$TEST_LOG"
case "$*" in *IQ3_XXS.gguf*) [ "${TEST_IQ3_FAIL:-0}" = 0 ] || exit 1;; esac
case "$*" in *--override-tensor*|*--n-cpu-moe*) [ "${TEST_LAYOUT_FAIL:-0}" = 0 ] || exit 1;; esac
case "$*" in *draft-dspark*) [ "${TEST_DRAFT_FAIL:-0}" = 0 ] || exit 1;; esac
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
        halo) printf '%s\n' 'Available devices:' '  Vulkan0: llvmpipe (2048 MiB)' '  Vulkan1: AMD Radeon 8060S Graphics (RADV STRIX_HALO) (48633 MiB, 25141 MiB free)' ;;
        software) printf '%s\n' 'Available devices:' '  Vulkan0: llvmpipe (2048 MiB)' ;;
    esac
    exit 0
fi
case " $* " in
    *' --device Vulkan1 '*)
        printf '%s\n' "${GGML_VK_ALLOW_GRAPHICS_QUEUE-unset}" > "$TEST_LOG.queue"
        printf 'VULKAN %s\n' "$*" >> "$TEST_LOG"; exit "${TEST_VULKAN_EXIT:-0}" ;;
    *' --device none '*) printf 'CPU %s\n' "$*" >> "$TEST_LOG"; exit 0 ;;
esac
exit 2
EOF
cp "$runtime/runtime/llama-server" "$fixture/usr/bin/llama-server"
chmod +x "$fixture/server" "$fixture/bin/"* "$fixture/opt/agenticos/agenticos" \
    "$runtime/cuda/loader" "$runtime/cuda/run" "$runtime/cuda/llama-server" \
    "$runtime/runtime/llama-server" "$fixture/usr/bin/llama-server"
unset GGML_VK_ALLOW_GRAPHICS_QUEUE AGENTICOS_VULKAN_QUEUE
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
mkdir -p "$fixture/data"
echo inkling-2-mini > "$fixture/data/model-id"
cp linux/installer/local-ai-inkling-direct.jinja "$fixture/inkling.jinja"
"$fixture/server"
grep -Fq -- "--chat-template-file $fixture/inkling.jinja" "$TEST_LOG"
grep -q -- '--batch-size 512 --ubatch-size 256' "$TEST_LOG"
grep -q -- '--cache-type-k q8_0 --cache-type-v q8_0' "$TEST_LOG"
grep -q -- '--cache-ram 128' "$TEST_LOG"
expect_sequence 'CUDA'
# 共享模型池的啟動參數不受服務啟動當下的低配額限制。
pool="$fixture/opt/agenticos/chat-web/modelpool"
mkdir -p "${pool%/*}" "$runtime/image/current/engine"
echo cuda > "$runtime/image/current/backend"
cat > "$pool" <<'EOF'
#!/bin/sh
echo "POOL ${AGENTICOS_POOL_REUSE_UBATCH:-none} $*" >> "$TEST_LOG"
EOF
chmod +x "$pool"
ln -s "$pool" "$runtime/image/current/engine/sd-server"
TEST_BUDGET='128 1' "$fixture/server"
grep -q '^POOL 128 .*--ubatch-size 256 --cache-ram 1536' "$TEST_LOG"
if grep -q -- '--threads' "$TEST_LOG"; then exit 1; fi
expect_sequence 'POOL'
LLAMA_ARG_UBATCH=192 LLAMA_ARG_CACHE_RAM=640 "$fixture/server"
grep -q '^POOL none .*--ubatch-size 192 --cache-ram 640' "$TEST_LOG"
expect_sequence 'POOL'
LLAMA_ARG_CTX_SIZE=8192 "$fixture/server"
grep -q '^POOL none .*--ubatch-size 256 --cache-ram 128' "$TEST_LOG"
expect_sequence 'POOL'
echo vulkan > "$runtime/image/current/backend"
TEST_BUDGET='128 1' "$fixture/server"
grep -q -- '--threads 1 --threads-batch 1 .*--cache-ram 128' "$TEST_LOG"
expect_sequence 'CUDA'
echo '模型池預算延後、手動參數、長視窗及獨立後端通過'
if [ "${TEST_POOL_ONLY:-}" = 1 ]; then exit 0; fi
printf '%s\n' 'MemAvailable: 29934224 kB' >> "$fixture/proc/meminfo"
"$fixture/server"
grep -q -- '--cache-ram 1536' "$TEST_LOG"
grep -q -- '--batch-size 512 --ubatch-size 128' "$TEST_LOG"
expect_sequence 'CUDA'
LLAMA_ARG_CACHE_RAM=0 "$fixture/server"
grep -q -- '--cache-ram 0' "$TEST_LOG"
grep -q -- '--batch-size 512 --ubatch-size 256' "$TEST_LOG"
expect_sequence 'CUDA'
LLAMA_ARG_CHAT_TEMPLATE_FILE=/custom.jinja "$fixture/server"
if grep -q -- '--chat-template-file' "$TEST_LOG"; then exit 1; fi
expect_sequence 'CUDA'
mkdir -p "$runtime/strata-models/inkling-2-mini" "$fixture/settings"
printf 'inkling-2-mini cuda\n' > "$runtime/strata-models/inkling-2-mini/profile"
printf 'strata\n' > "$fixture/settings/inkling-2-mini"
cat > "$runtime/strata-models/inkling-2-mini/run" <<'EOF'
#!/bin/sh
[ "$1" = --http ] && [ "$4" = CUDA0 ] || exit 2
[ "$AGENTICOS_STRATA_VRAM_MIB" = 7848 ] || exit 2
printf 'STRATA %s\n' "$*" >> "$TEST_LOG"
exit "${TEST_STRATA_EXIT:-0}"
EOF
chmod +x "$runtime/strata-models/inkling-2-mini/run"
"$fixture/server"
expect_sequence 'STRATA'
TEST_STRATA_EXIT=1 "$fixture/server"
expect_sequence 'STRATA CUDA'
rm "$fixture/settings/inkling-2-mini"
cat > "$fixture/draft" <<'EOF'
#!/bin/sh
[ "$1" = active ] || exit 1
echo /models/dspark.gguf
EOF
chmod +x "$fixture/draft"
"$fixture/server"
grep -q -- '--fit-target 1536 .*--spec-type draft-dspark --spec-draft-n-max 3 -md /models/dspark.gguf -ngld 99 .*--ubatch-size 256' "$TEST_LOG"
expect_sequence 'CUDA'
test_draft_layout() {
    env TEST_CONTEXT=8192 TEST_MODEL_FILE=Inkling-2-Mini-IQ4_NL.gguf TEST_CUDA_FREE=7453 LLAMA_ARG_CTX_SIZE=8192 "$@" "$fixture/server"
}
test_draft_layout
grep -Fq -- '8|9|10|18|19' "$TEST_LOG"
grep -q -- '-ctkd q4_0 -ctvd q4_0' "$TEST_LOG"
expect_sequence 'CUDA'
test_draft_layout TEST_LAYOUT_FAIL=1
grep -q -- '--fit-target 1536 .*draft-dspark' "$TEST_LOG"
expect_sequence 'CUDA CUDA'
for opt in LLAMA_ARG_SPEC_DRAFT_CACHE_TYPE_K=f16 LLAMA_ARG_SPEC_DRAFT_CACHE_TYPE_V=f16 TEST_CUDA_FREE=7300 LLAMA_ARG_FLASH_ATTN=off; do
    test_draft_layout "$opt"
    grep -q -- '--fit-target 1536 .*draft-dspark' "$TEST_LOG"
    expect_sequence 'CUDA'
done
TEST_DRAFT_FAIL=1 "$fixture/server"
[ "$(grep -c draft-dspark "$TEST_LOG")" = 1 ]
expect_sequence 'CUDA CUDA'
TEST_CUDA_LIST=empty TEST_VULKAN_LIST=halo "$fixture/server"
grep -q -- '--fit-target 1024 .*--spec-type draft-dspark .*--ubatch-size 512' "$TEST_LOG"
expect_sequence 'VULKAN'
mkdir -p "$runtime/drafts"
touch "$runtime/drafts/inkling-rocm"
cat > "$fixture/rocm" <<'EOF'
#!/bin/sh
if [ "$1" = compact-path ]; then
    [ "${TEST_COMPACT:-1}" = 1 ] || exit 1
    echo /models/compact.gguf
    exit 0
fi
[ "$1" = run ] || exit 2
if [ "$2" = --list-devices ]; then
    echo 'Available devices:'
    echo "  ROCm0: AMD Radeon 8060S Graphics (32768 MiB, ${TEST_HIP_FREE:-32000} MiB free)"
    exit 0
fi
echo "HIP $*" >> "$TEST_LOG"
exit "${TEST_HIP_EXIT:-0}"
EOF
chmod +x "$fixture/rocm"
test_hip_draft() {
    env TEST_CONTEXT=8192 TEST_MODEL_FILE=Inkling-2-Mini-IQ4_NL.gguf TEST_CUDA_LIST=empty TEST_VULKAN_LIST=halo "$@" "$fixture/server"
}
test_hip_draft
grep -q -- '--device ROCm0 .*--spec-type draft-dspark .*--batch-size 2048 --ubatch-size 512' "$TEST_LOG"
grep -q -- '--spec-draft-n-max 3 ' "$TEST_LOG"
expect_sequence HIP
test_hip_draft AGENTICOS_ROCM_DRAFT_PROFILE=compact-q5
grep -q -- '--cache-type-k q5_0 --cache-type-v f16 .*--spec-draft-n-max 2 -md /models/compact.gguf .*--ubatch-size 256' "$TEST_LOG"
expect_sequence HIP
test_hip_draft AGENTICOS_ROCM_DRAFT_PROFILE=compact-q5 TEST_COMPACT=0
grep -q -- '-md /models/dspark.gguf .*--ubatch-size 512' "$TEST_LOG"
expect_sequence HIP
test_hip_draft AGENTICOS_ROCM_DRAFT_PROFILE=compact-q5 TEST_HIP_EXIT=1
if grep -q '^VULKAN .*compact.gguf' "$TEST_LOG"; then exit 1; fi
expect_sequence 'HIP VULKAN'
test_hip_draft AGENTICOS_ROCM_DRAFT_PROFILE=latency
grep -q -- '--threads 1 --flash-attn on --cache-type-k q8_0 --cache-type-v f16 .*--spec-draft-n-max 2 ' "$TEST_LOG"
expect_sequence HIP
test_hip_draft AGENTICOS_ROCM_DRAFT_PROFILE=latency-q5
grep -q -- '--threads 1 --flash-attn on --cache-type-k q5_0 --cache-type-v f16 .*--spec-draft-n-max 2 ' "$TEST_LOG"
expect_sequence HIP
test_hip_draft AGENTICOS_ROCM_DRAFT_PROFILE=latency-q5 TEST_HIP_EXIT=1
if grep -q '^VULKAN .*--cache-type-k q5_0' "$TEST_LOG"; then exit 1; fi
expect_sequence 'HIP VULKAN'
test_hip_draft AGENTICOS_ROCM_DRAFT_PROFILE=throughput
grep -q -- '--threads 1 --flash-attn on --cache-type-k f16 --cache-type-v q8_0 .*--spec-draft-n-max 2 ' "$TEST_LOG"
expect_sequence HIP
test_hip_draft AGENTICOS_ROCM_DRAFT_PROFILE=chat
grep -q -- '--threads 1 --flash-attn on --cache-type-k q8_0 --cache-type-v q8_0 .*--spec-draft-n-max 2 ' "$TEST_LOG"
expect_sequence HIP
test_hip_draft AGENTICOS_ROCM_DRAFT_PROFILE=chat LLAMA_ARG_THREADS=4
grep -q -- '--threads 4 --flash-attn on' "$TEST_LOG"
expect_sequence HIP
for opt in LLAMA_ARG_FLASH_ATTN=off LLAMA_ARG_CACHE_TYPE_K=f16 LLAMA_ARG_CACHE_TYPE_V=f16; do
    test_hip_draft AGENTICOS_ROCM_DRAFT_PROFILE=chat "$opt" LLAMA_ARG_SPEC_DRAFT_N_MAX=1
    grep -q -- '--spec-draft-n-max 1 ' "$TEST_LOG"
    if grep -Eq -- '--cache-type-|--flash-attn' "$TEST_LOG"; then exit 1; fi
    expect_sequence HIP
done
test_hip_draft AGENTICOS_ROCM_DRAFT_PROFILE=chat TEST_HIP_EXIT=1
if grep -q '^VULKAN .*--cache-type-k q8_0' "$TEST_LOG"; then exit 1; fi
expect_sequence 'HIP VULKAN'
for opt in TEST_HIP_FREE=23999 TEST_HIP_FREE=bad TEST_HIP_FREE=33000 LLAMA_ARG_CTX_SIZE=16384 LLAMA_ARG_SPEC_TYPE=none; do
    test_hip_draft "$opt"
    expect_sequence VULKAN
done
rm "$runtime/drafts/inkling-rocm"
test_hip_draft
expect_sequence VULKAN
LLAMA_ARG_SPEC_TYPE=none "$fixture/server"
if grep -q draft-dspark "$TEST_LOG"; then exit 1; fi
expect_sequence 'CUDA'
LLAMA_ARG_CTX_SIZE=524288 LLAMA_ARG_CACHE_TYPE_K=f16 LLAMA_ARG_CACHE_TYPE_V=f16 "$fixture/server"
if grep -q draft-dspark "$TEST_LOG"; then exit 1; fi
rm "$fixture/draft"
grep -q -- '--ctx-size 524288' "$TEST_LOG"
grep -q -- '--cache-ram 128' "$TEST_LOG"
grep -q -- '--cache-type-k f16 --cache-type-v f16' "$TEST_LOG"
expect_sequence 'CUDA'
# 短視窗採用循環層配置。顯存不足、手動配置與長視窗都不應觸發。
export TEST_CONTEXT=8192 TEST_MODEL_FILE=Inkling-2-Mini-IQ4_NL.gguf TEST_CUDA_FREE=7453 LLAMA_ARG_CTX_SIZE=8192
"$fixture/server"
grep -Fq -- '--fit off --n-gpu-layers 99 --override-tensor ^blk\.(0|1|2|3|4|5|6|7|8|9|18|19|20|21|22|23)\.ffn_.*_exps\.weight$=CPU' "$TEST_LOG"
grep -q -- '--ubatch-size 256' "$TEST_LOG"
expect_sequence 'CUDA'
# 選配的低精度模型只在有旗標、大小正確、顯存足夠且未覆寫時使用。
mkdir "$runtime/precision"
iq3="$runtime/precision/Inkling-2-Mini-UD-IQ3_XXS.gguf"
printf test >"$iq3"
"$fixture/server"
grep -q -- 'IQ4_NL.gguf' "$TEST_LOG"
expect_sequence 'CUDA'
touch "$runtime/precision/inkling-iq3"
"$fixture/server"
grep -Fq -- "--model $iq3 " "$TEST_LOG"
grep -Fq -- '6|7|18|19' "$TEST_LOG"
if grep -q 'IQ4_NL' "$TEST_LOG"; then exit 1; fi
expect_sequence 'CUDA'
TEST_IQ3_FAIL=1 "$fixture/server"
grep -q 'IQ3_XXS' "$TEST_LOG"
tail -1 "$TEST_LOG" | grep -q 'IQ4_NL'
expect_sequence 'CUDA CUDA'
for opt in TEST_CUDA_FREE=7350 LLAMA_ARG_CTX_SIZE=16384 LLAMA_ARG_BATCH=256; do
    env "$opt" "$fixture/server"
    grep -q 'IQ4_NL' "$TEST_LOG"
    expect_sequence 'CUDA'
done
printf bad >"$iq3"
"$fixture/server"
grep -q 'IQ4_NL' "$TEST_LOG"
expect_sequence 'CUDA'
rm "$runtime/precision/inkling-iq3"
TEST_CUDA_FREE=7000 "$fixture/server"
grep -Fq -- '8|9|10|18|19' "$TEST_LOG"
expect_sequence 'CUDA'
for opt in TEST_CUDA_FREE=6510 TEST_CUDA_FREE=invalid LLAMA_ARG_CTX_SIZE=524288 LLAMA_ARG_OVERRIDE_TENSOR=custom LLAMA_ARG_CACHE_TYPE_K=f16 AGENTICOS_INKLING_LOOP=off TEST_MODEL_FILE=other.gguf; do
    env "$opt" "$fixture/server"
    grep -q -- '--fit on' "$TEST_LOG"
    expect_sequence 'CUDA'
done
TEST_LAYOUT_FAIL=1 "$fixture/server"
[ "$(grep -c -- '--fit off' "$TEST_LOG")" = 1 ]
grep -q -- '--fit on .*--ubatch-size 128' "$TEST_LOG"
expect_sequence 'CUDA CUDA'
unset TEST_CONTEXT TEST_MODEL_FILE TEST_CUDA_FREE LLAMA_ARG_CTX_SIZE
TEST_CUDA_CAPACITY=16384 "$fixture/server"
grep -q -- '--batch-size 192 --ubatch-size 96' "$TEST_LOG"
grep -q -- '--cache-ram 128' "$TEST_LOG"
if grep -q -- '--cache-type-' "$TEST_LOG"; then exit 1; fi
expect_sequence 'CUDA'
TEST_CUDA_LIST=empty TEST_VULKAN_LIST=halo "$fixture/server"
grep -q -- '--batch-size 2048 --ubatch-size 512' "$TEST_LOG"
expect_sequence 'VULKAN'
echo qwen4-35b-a3b > "$fixture/data/model-id"
qwen_layout_test() {
    env TEST_MODEL_FILE=Qwen4-35B-A3B-UD-Q4_K_M-00001-of-00002.gguf TEST_CONTEXT=16384 \
        TEST_CUDA_FREE=7453 AGENTICOS_QWEN4_PLACEMENT=split "$@" "$fixture/server"
}
qwen_layout_test
grep -q -- '--fit off --n-gpu-layers 99 --n-cpu-moe 36 --no-op-offload .*--spec-draft-n-max 2 .*--ubatch-size 512' "$TEST_LOG"
expect_sequence 'CUDA'
qwen_layout_test "TEST_BUDGET=128 1"
grep -q -- '--threads 1 --threads-batch 1 .*--cache-ram 128' "$TEST_LOG"
expect_sequence 'CUDA'
qwen_layout_test "TEST_BUDGET=128 3"
grep -q -- '--threads 3 --threads-batch 3 .*--cache-ram 128' "$TEST_LOG"
grep -q -- '--n-cpu-moe 36' "$TEST_LOG"
expect_sequence 'CUDA'
for override in LLAMA_ARG_THREADS=7 LLAMA_ARG_THREADS_BATCH=6; do
    qwen_layout_test "TEST_BUDGET=128 3" "$override" LLAMA_ARG_CACHE_RAM=640
    if grep -q -- '--threads' "$TEST_LOG"; then exit 1; fi
    grep -q -- '--cache-ram 640' "$TEST_LOG"
    expect_sequence 'CUDA'
done
qwen_layout_test "TEST_BUDGET=1536 broken"
grep -q -- '--cache-ram 128' "$TEST_LOG"
expect_sequence 'CUDA'
qwen_layout_test "TEST_BUDGET=128 2" TEST_CUDA_LIST=empty TEST_VULKAN_LIST=software
grep -q -- '--threads 2 --threads-batch 2 --device none' "$TEST_LOG"
expect_sequence 'CPU'
for opt in AGENTICOS_QWEN4_PLACEMENT=engine LLAMA_ARG_CTX_SIZE=65536 LLAMA_ARG_SPEC_DRAFT_N_MAX=4 \
           LLAMA_ARG_N_CPU_MOE=10 LLAMA_ARG_FIT=on TEST_CUDA_FREE=7399 TEST_CUDA_CAPACITY=16384 \
           LLAMA_ARG_UBATCH=128 TEST_MODEL_FILE=other.gguf LLAMA_ARG_BACKEND_SAMPLING=1; do
    qwen_layout_test "$opt"
    grep -q -- '--fit on' "$TEST_LOG"
    if grep -q -- '--n-cpu-moe 36' "$TEST_LOG"; then exit 1; fi
    expect_sequence 'CUDA'
done
qwen_layout_test TEST_LAYOUT_FAIL=1
grep -q -- '--fit off .*--ubatch-size 512' "$TEST_LOG"
grep -q -- '--fit on .*--ubatch-size 1280' "$TEST_LOG"
expect_sequence 'CUDA CUDA'

"$fixture/server"
grep '^CUDA ' "$TEST_LOG" | grep -q -- '--spec-type draft-mtp --spec-draft-n-max 2 --batch-size 4096 --ubatch-size 1280'
expect_sequence 'CUDA'
echo 0x1002 > "$card/device/vendor"
TEST_CUDA_LIST=empty TEST_VULKAN_LIST=halo TEST_VULKAN_EXIT=1 "$fixture/server"
grep '^VULKAN ' "$TEST_LOG" | grep -q -- '--spec-type draft-mtp --spec-draft-n-max 2 --batch-size 2048 --ubatch-size 512'
grep '^CPU ' "$TEST_LOG" | grep -q -- '--batch-size 192 --ubatch-size 96'
grep '^VULKAN ' "$TEST_LOG" | grep -q -- '--cache-ram 1536'
grep '^CPU ' "$TEST_LOG" | grep -q -- '--cache-ram 128'
if grep '^CPU .*--spec-type' "$TEST_LOG"; then exit 1; fi
expect_sequence 'VULKAN CPU'
test "$(cat "$TEST_LOG.queue")" = 1
TEST_CUDA_LIST=empty TEST_VULKAN_LIST=halo TEST_CONTEXT=16384 AGENTICOS_VULKAN_KV=value-q8 TEST_VULKAN_EXIT=1 "$fixture/server"
grep '^VULKAN ' "$TEST_LOG" | grep -q -- '--flash-attn on --cache-type-k f16 --cache-type-v q8_0'
if grep -q '^CPU .*--cache-type-v' "$TEST_LOG"; then exit 1; fi
expect_sequence 'VULKAN CPU'
TEST_CUDA_LIST=empty TEST_VULKAN_LIST=halo TEST_CONTEXT=16384 AGENTICOS_VULKAN_KV=value-q8-latency TEST_VULKAN_EXIT=1 "$fixture/server"
grep '^VULKAN ' "$TEST_LOG" | grep -q -- '--cache-type-k f16 --cache-type-v q8_0 --batch-size 2048 --ubatch-size 256'
grep '^CPU ' "$TEST_LOG" | grep -q -- '--batch-size 192 --ubatch-size 96'
expect_sequence 'VULKAN CPU'
TEST_CUDA_LIST=empty TEST_VULKAN_LIST=halo TEST_CONTEXT=16384 AGENTICOS_VULKAN_KV=value-q8-latency LLAMA_ARG_UBATCH=512 "$fixture/server"
grep '^VULKAN ' "$TEST_LOG" | grep -q -- '--ubatch-size 512'
expect_sequence VULKAN
for opt in LLAMA_ARG_FLASH_ATTN=off LLAMA_ARG_CACHE_TYPE_V=f16 LLAMA_ARG_CACHE_TYPE_K=q8_0 AGENTICOS_VULKAN_QUEUE=engine LLAMA_ARG_CTX_SIZE=526336; do
    env TEST_CUDA_LIST=empty TEST_VULKAN_LIST=halo TEST_CONTEXT=16384 AGENTICOS_VULKAN_KV=value-q8 "$opt" "$fixture/server"
    if grep -q -- '--cache-type-k f16 --cache-type-v q8_0' "$TEST_LOG"; then exit 1; fi
    expect_sequence VULKAN
done
for opt in AGENTICOS_VULKAN_QUEUE=engine LLAMA_ARG_UBATCH=1024 LLAMA_ARG_BATCH=512 LLAMA_ARG_CTX_SIZE=526336 LLAMA_ARG_SPEC_TYPE=none LLAMA_ARG_SPEC_DRAFT_N_MAX=3; do
    env TEST_CUDA_LIST=empty TEST_VULKAN_LIST=halo "$opt" "$fixture/server"
    test "$(cat "$TEST_LOG.queue")" = unset
    expect_sequence 'VULKAN'
done
GGML_VK_ALLOW_GRAPHICS_QUEUE=0 TEST_CUDA_LIST=empty TEST_VULKAN_LIST=halo "$fixture/server"
test "$(cat "$TEST_LOG.queue")" = 0
expect_sequence 'VULKAN'
LLAMA_ARG_CACHE_RAM=128 TEST_CUDA_LIST=empty TEST_VULKAN_LIST=halo "$fixture/server"
grep -q -- '--batch-size 2048 --ubatch-size 1024' "$TEST_LOG"
expect_sequence 'VULKAN'
LLAMA_ARG_UBATCH=768 TEST_CUDA_LIST=empty TEST_VULKAN_LIST=halo "$fixture/server"
grep -q -- '--batch-size 2048 --ubatch-size 768' "$TEST_LOG"
expect_sequence 'VULKAN'
LLAMA_ARG_CTX_SIZE=526336 TEST_CUDA_LIST=empty TEST_VULKAN_LIST=halo "$fixture/server"
grep -q -- '--batch-size 2048 --ubatch-size 1024' "$TEST_LOG"
grep -q -- '--spec-type draft-mtp --spec-draft-n-max 2' "$TEST_LOG"
grep -q -- '--flash-attn on --cache-type-k q8_0 --cache-type-v q8_0' "$TEST_LOG"
expect_sequence 'VULKAN'
LLAMA_ARG_CTX_SIZE=526336 LLAMA_ARG_SPEC_DRAFT_N_MAX=3 LLAMA_ARG_FLASH_ATTN=off TEST_CUDA_LIST=empty TEST_VULKAN_LIST=halo "$fixture/server"
grep -q -- '--spec-type draft-mtp --spec-draft-n-max 3' "$TEST_LOG"
if grep -q -- '--cache-type-' "$TEST_LOG"; then exit 1; fi
expect_sequence 'VULKAN'
LLAMA_ARG_SPEC_TYPE=none LLAMA_ARG_BATCH=640 TEST_CUDA_LIST=empty TEST_VULKAN_LIST=halo "$fixture/server"
grep -q -- '--batch-size 640 --ubatch-size 1024' "$TEST_LOG"
if grep -q -- '--spec-type' "$TEST_LOG"; then exit 1; fi
expect_sequence 'VULKAN'
echo 0x10de > "$card/device/vendor"
rm "$fixture/data/model-id"
LLAMA_ARG_BATCH=1024 LLAMA_ARG_UBATCH=256 "$fixture/server"
grep -q -- '--batch-size 1024 --ubatch-size 256' "$TEST_LOG"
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
expect_sequence 'CUDA'
TEST_RUNTIME=alpine TEST_CUDA_LIST=empty "$fixture/server"
grep -q -- '--device Vulkan1 --n-gpu-layers 99' "$TEST_LOG"
expect_sequence 'VULKAN'
printf '%s\n' 0x1002 > "$card/device/vendor"
TEST_RUNTIME=alpine TEST_CUDA_LIST=empty TEST_VULKAN_LIST=amd "$fixture/server"
grep -q -- '--device Vulkan1 --n-gpu-layers 99' "$TEST_LOG"
expect_sequence 'VULKAN'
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
