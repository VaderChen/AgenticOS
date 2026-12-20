#!/bin/sh
# 參數為含 Linux x64 agenticos 和 modelpool 的目錄。所有測試設定只寫入離線容器。
set -eu
dir=$(cd "${1:?請指定測試執行檔目錄}" && pwd)
test -x "$dir/agenticos" && test -x "$dir/modelpool"
tmp=$(mktemp -d)
trap 'rm -f "$tmp/chat-probe"; rmdir "$tmp"' EXIT
GOOS=linux GOARCH=amd64 CGO_ENABLED=0 go build -trimpath -o "$tmp/chat-probe" "$(dirname "$0")/modelpool_chat_probe.go"
docker run --rm -i --pull never --platform linux/amd64 --network none \
  -v "$tmp/chat-probe:/chat-probe:ro" -v "$dir:/check:ro" alpine:3.24.4 sh -es <<'CASE'
adduser -D agenticos
adduser -D engine
mkdir -p /run/agenticos-local-ai /var/lib/agenticos-local-ai /opt/agenticos/local-ai/image/current
chown engine /run/agenticos-local-ai
printf '%064d' 0 | tr 0 a >/var/lib/agenticos-local-ai/api-key
chmod 600 /var/lib/agenticos-local-ai/api-key
echo qwen4-35b-a3b >/var/lib/agenticos-local-ai/model-id
/chat-probe --standalone /fixture/strata_http.py --engine strata --idle-unload 125 &
front=$!
ticks=$(awk '{print $22}' "/proc/$front/stat")
printf 'v1\t%s\t%s\tcuda\tCUDA0\tqwen4-35b-a3b\n' "$front" "$ticks" >/run/agenticos-local-ai/runtime
for i in $(seq 1 100); do
  /check/agenticos --local-ai-pool status | grep -qF '"available":true' && break
  sleep .05
done
/check/agenticos --local-tool local_ai_pool_status '{}' | grep -F '"idle_unload_seconds":125' | grep -F '"release_targets":["all"]'
su -s /bin/sh agenticos -c '/check/agenticos --local-ai-pool status' | grep -F '"available":false'
test "$(/check/agenticos --local-ai-status --budget-ui --image | wc -l)" -eq 2
AGENTICOS_BUDGET_RESOURCES=1 /check/agenticos --local-ai-status --budget-ui --image | grep -Fx "R strata CUDA0 125 idle 0"
su -s /bin/sh agenticos -c 'AGENTICOS_BUDGET_RESOURCES=1 /check/agenticos --local-ai-status --budget-ui' | grep -Fx "R - CUDA0 125 - 0"
if /check/agenticos --local-ai-pool text 2>/dev/null; then exit 1; fi
printf busy >/tmp/standalone-mode
AGENTICOS_BUDGET_RESOURCES=1 /check/agenticos --local-ai-status --budget-ui | grep -Fx "R strata CUDA0 125 busy 0"
/check/agenticos --local-ai-pool all | grep -F '"busy":true' | grep -F '"released":[]'
test ! -e /tmp/standalone-attempt
printf race >/tmp/standalone-mode
/check/agenticos --local-ai-pool all | grep -F '"busy":true' | grep -F '"released":[]'
test "$(cat /tmp/standalone-attempt)" = race
printf idle >/tmp/standalone-mode
/check/agenticos --local-tool local_ai_pool_release '{"target":"all"}' | grep -F '"released":["text"]'
test "$(cat /tmp/standalone-attempt)" = idle
kill "$front"
wait "$front" || :
/check/agenticos --local-ai-pool status | grep -F '"available":false' | grep -F '"release_targets":[]'
rm /run/agenticos-local-ai/runtime /var/lib/agenticos-local-ai/model-id
echo '獨立推論服務的權限、忙碌判定、佇列競爭與閒置卸載通過'
echo fixture >/var/lib/agenticos-local-ai/api-key
chmod 644 /var/lib/agenticos-local-ai/api-key
cd /opt/agenticos
truncate -s 1048576 sample
cat >local-ai/image/current/images.json <<'JSON'
{"backend":"cuda","args":["--backend","cuda0"],"exe":"/opt/agenticos/probe","diffusion_model":"/opt/agenticos/sample","llm":"/opt/agenticos/sample","vae":"/opt/agenticos/sample"}
JSON
cat >agenticos <<'BUDGET'
#!/bin/sh
test "$1" = --local-ai-budget || exit 1
cat /tmp/budget
BUDGET
cat >/usr/local/bin/nvidia-smi <<'GPU'
#!/bin/sh
echo '0, GPU-ab12, 16384, 24576'
echo '1, GPU-ab34, 512, 2048'
GPU
# 只記錄送給引擎的參數，不真的配置 GPU。
cat >probe <<'PROBE'
#!/bin/sh
echo "$@" >/tmp/attempt
exit 1
PROBE
chmod +x agenticos probe /usr/local/bin/nvidia-smi
su -s /bin/sh engine -c 'CUDA_VISIBLE_DEVICES=GPU-ab34 AGENTICOS_POOL_REUSE_UBATCH=1280 exec /check/modelpool test CUDA0 /chat-probe --host unused --ubatch-size 2048 --cache-ram 1536' &
for i in $(seq 1 100);do
  test -S /run/agenticos-local-ai/render.sock && break
  sleep .05
done
test -S /run/agenticos-local-ai/render.sock
# 測試引擎經由正式代理回報 PID 和參數。藉由結束探針模擬冷啟動，保留模型池本身。
chat(){
  wget -q -T 4 -O - --header='Authorization: Bearer fixture' --post-data='{}' \
    http://127.0.0.1:17865/v1/chat/completions
}
unload_probe(){
  pid=${1%% *}
  case "$pid" in ""|0|1|*[!0-9]*) exit 1;; esac
  test "$(su -s /bin/sh engine -c "readlink /proc/$pid/exe")" = /chat-probe
  kill "$pid"
  for i in $(seq 1 100); do
    test -d "/proc/$pid" || return 0
    sleep .05
  done
  exit 1
}
echo '{"cache_ram_mib":128,"threads":1,"host_offload_blocked":true}' >/tmp/budget
pool(){
  su -s /bin/sh agenticos -c "/check/agenticos --local-ai-pool $1"
}
pool status | grep -F '"available":true' | grep -F '"busy":false' | grep -F '"free_mib":512' | grep -F '"total_mib":2048' | grep -F '"text":null' | grep -F '"release_targets":["text","image","all"]'
tight=$(chat)
echo "$tight" | grep -qF -- '--ubatch-size 2048 --cache-ram 128 --threads 1 --threads-batch 1'
echo '{"cache_ram_mib":1536,"threads":null,"host_offload_blocked":false}' >/tmp/budget
test "$(chat)" = "$tight"
report=$(/check/agenticos --local-ai-status --budget-ui)
test "$(echo "$report" | wc -l)" -eq 2
echo "$report" | grep -Fx "P 512 test"
report=$(/check/agenticos --local-ai-status --budget-ui --image)
test "$(echo "$report" | wc -l)" -eq 3
echo "$report" | sed -n '2p' | grep -E '^I (available [1-9][0-9]*|(reserve|pressure|unknown) 0)$'
echo "$report" | sed -n '3p' | grep -Fx "P 512 test"
AGENTICOS_BUDGET_CAPACITY=1 /check/agenticos --local-ai-status --budget-ui --image | grep -Fx "P 512/2048 test"
AGENTICOS_BUDGET_RESOURCES=1 /check/agenticos --local-ai-status --budget-ui | grep -Fx "R modelpool CUDA0 - idle 0"
pool image | grep -F '"released":[]' | grep -F '"text":"test"'
test "$(chat)" = "$tight"
su -s /bin/sh agenticos -c '/check/agenticos --local-tool local_ai_pool_status "{}"' | grep -F '"text":"test"'
su -s /bin/sh agenticos -c '/check/agenticos --mcp --allow local_ai_pool_release' <<'JSON' | grep -F '"released":["text"]'
{"jsonrpc":"2.0","method":"initialize","id":1,"params":{"protocolVersion":"2025-11-25"}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","method":"tools/call","id":2,"params":{"name":"local_ai_pool_release","arguments":{"target":"text"}}}
JSON
pool all | grep -F '"released":[]' | grep -F '"text":null'
echo '指定 GPU、查詢閒置模型、選擇性卸載與重複卸載通過'
free=$(chat)
echo "$free" | grep -qF -- '--ubatch-size 1280 --cache-ram 1536'
case "$free" in *--threads*) exit 1;; esac
echo '{"cache_ram_mib":128,"threads":3,"host_offload_blocked":false}' >/tmp/budget
test "$(chat)" = "$free"
unload_probe "$free"
again=$(chat)
echo "$again" | grep -qF -- '--ubatch-size 2048 --cache-ram 128 --threads 3 --threads-batch 3'
echo '同一模型池內的常駐重用、降載、恢復與再次降載通過'
render(){
  echo '{"prompt":"mountains","size":"512x512"}' | su -s /bin/sh agenticos -c '/check/agenticos --session-image-worker'
}
echo '{"cache_ram_mib":128,"threads":1,"host_offload_blocked":true}' >/tmp/budget
render | grep -F '暫時無法使用主記憶體承接權重'
test ! -e /tmp/attempt
test "$(chat)" = "$again"
# 三份各 1 MiB 的權重，測試有空間但無法承接整份模型的情況。
echo '{"cache_ram_mib":128,"threads":2,"host_offload_blocked":false,"image_offload_limit_mib":2}' >/tmp/budget
render | grep -F '暫時無法使用主記憶體承接權重'
test ! -e /tmp/attempt
test "$(chat)" = "$again"
echo '{"cache_ram_mib":128,"threads":2,"host_offload_blocked":false,"image_offload_limit_mib":3}' >/tmp/budget
render | grep -F '503'
pool status | grep -F '"text":null'
echo '單卡容量不足且主記憶體無法承接時，保留原對話 PID。預算恢復後可正常切換。'
grep -qF -- '--offload-to-cpu' /tmp/attempt
grep -qF -- '--threads 2' /tmp/attempt
echo '記憶體壓力下略過啟動，解除後重新取樣與分批載入參數通過'
CASE
