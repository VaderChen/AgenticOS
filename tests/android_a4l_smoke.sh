#!/bin/sh
# 只在離線容器的空白 tmpfs 建立測試目錄。檔案僅供上游路徑解析，並非 ART。
set -eu
test "$(id -u)" != 0
export HOME=$(mktemp -d)
root=/usr/local/lib/a4l-runtime
cli=/opt/agenticos/agenticos
test -x /usr/local/bin/a4l && test -d "$root" && test -z "$(ls -A "$root")"
"$cli" --android --set-engine auto
for item in art/lib64/libart.so fw/bcp/framework-minus-apex.jar fw/aclshims.jar \
    fw/hostboot.jar fw/framework-res.apk art/lib64/libacl_graphics_jni.so \
    art/lib64/libandroid_runtime.so art/apex/com.android.art/javalib/core-oj.jar; do
    mkdir -p "$root/${item%/*}"
    touch "$root/$item"
done
arch=$(uname -m)
case "$arch" in aarch64) other=x86_64;; x86_64) other=aarch64;; *) exit 1;; esac
reject() {
    if "$cli" --android --set-engine a4l; then exit 1; fi
    test "$(cat "$HOME/.config/agenticos/android-engine")" = auto
}
reject
printf 'layout=2\narch=%s\n' "$arch" > "$root/MANIFEST"
reject
printf 'layout=3\narch=%s\n' "$other" > "$root/MANIFEST"
reject
printf 'layout=3\narch=%s\n' "$arch" > "$root/MANIFEST"
mv "$root/fw/hostboot.jar" "$root/hold"
reject
mv "$root/hold" "$root/fw/hostboot.jar"
"$cli" --android --set-engine a4l
"$cli" --android --status --json > "$HOME/status"
grep -q '"runtime":"/usr/local/bin/a4l"' "$HOME/status"
grep -q '"mode":"staged"' "$HOME/status"
grep -q '"gles_jni":false' "$HOME/status"
export XDG_RUNTIME_DIR="$HOME" WAYLAND_DISPLAY=wayland-test ACL_ART_HOME=/wrong ACL_RUNTIME_REEXEC=1
weston --backend=headless-backend.so --socket=wayland-test >"$HOME/weston.log" 2>&1 &
pid=$!
for i in $(seq 1 60); do test ! -S "$HOME/wayland-test" || break; sleep .05; done
"$cli" --android --status --json > "$HOME/weston"
grep -q '"wl_compositor":true' "$HOME/weston"
grep -q '"xdg_wm_base":true' "$HOME/weston"
grep -q '"gpu_protocols":false' "$HOME/weston"
if "$cli" --android "/sample file.apk" 2>"$HOME/error"; then exit 1; fi
grep -q DMA-BUF "$HOME/error"
kill "$pid"
wait "$pid" || true
# 模擬合成器公告，僅核對協定與引擎選擇，不作為硬體繪圖證據。
export WAYLAND_DISPLAY=wayland-fixture
python3 - "$cli" <<'PYTEST'
import json, os, socket, struct, subprocess, sys
server = socket.socket(socket.AF_UNIX)
server.bind(os.path.join(os.environ["HOME"], os.environ["WAYLAND_DISPLAY"]))
server.listen()
server.settimeout(3)
# 靜態檢查不得連到 Wayland。
subprocess.run([sys.argv[1],"--android","--check","/sample file.apk","--json"],
               check=True,timeout=3,stdout=subprocess.DEVNULL)
import select
assert not select.select([server], [], [], 0)[0]
def words(*args):
    return struct.pack("="+"I"*len(args), *args)
def check(args, version):
    proc = subprocess.Popen([sys.argv[1],"--android",*args],stdout=subprocess.PIPE)
    with server.accept()[0] as conn:
        conn.settimeout(2)
        assert conn.recv(24,socket.MSG_WAITALL) == words(1,786433,2,1,786432,3)
        for i, (name,v) in enumerate([(b"wl_compositor",4),(b"xdg_wm_base",1),(b"zwp_linux_dmabuf_v1",version)]):
            data = words(i+1,len(name)+1)+name+bytes(4-len(name)%4)+words(v)
            conn.sendall(words(2,(len(data)+8)<<16)+data)
        conn.sendall(words(3,12<<16,1))
    result = proc.communicate(timeout=3)[0]
    assert proc.returncode == 0
    return result
for v in (1,2,4):
    report = json.loads(check(["--status","--json"],v))["a4l_external_display"]
    assert report["gpu_protocols"] == (v>=2) and report["linux_dmabuf_version"] == v
print(check(["/sample file.apk"],4).decode())
PYTEST
