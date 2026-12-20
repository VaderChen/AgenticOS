"""在 Linux 站台的獨立 WebView 執行實際打包棋盤，驗證連續落子後回傳的像素。"""
import json
import os
import select
import shlex
import socket
import statistics
import struct
import subprocess
import sys
import time

binary = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "./agenticos")
apps = json.loads(subprocess.check_output([binary, "--bundled-apps-json"]))
game = json.loads(next(a["package"] for a in apps if a["id"] == "games.go"))
view = game["view"]
# 由實際版面取得兩排交叉點位置，避免字型及工具列高度影響取樣。
probe = """
;document.getElementById("level").value="local";
document.getElementById("level").dispatchEvent(new Event("change"));
document.getElementById("board-size").value="19";
document.getElementById("board-size").dispatchEvent(new Event("change"));
const coords=document.createElement('div');
coords.style.cssText='position:fixed;top:0;left:0;width:84px;height:4px;z-index:100';
document.body.append(coords);
function markCoords(){
 const a=document.querySelectorAll('#board .point');
 const pos=i=>{const r=a[i].getBoundingClientRect();return (Math.floor(r.x+r.width/2)<<12)+Math.floor(r.y+r.height/2)};
 const color=i=>'#'+pos(i).toString(16).padStart(6,'0');
 const stops=['#a02b49 4px'];
 for(let i=0;i<20;i++){
   const index=19*(7+3*Math.floor(i/10))+4+i%10;
   stops.push(color(index)+' '+(4*i+4)+'px '+(4*i+8)+'px');
 }
 coords.style.background='linear-gradient(to right,'+stops.join(',')+')';
}
markCoords();window.addEventListener('resize',markCoords);
"""
width, height = map(int, os.getenv("AOS_BOARD_VIEW", "900x780").split("x"))
opponent = os.getenv("AOS_BOARD_OPPONENT")
computer = opponent in ("normal", "waiting")
if computer:
    probe += """
;document.getElementById("level").value="normal";
document.getElementById("level").dispatchEvent(new Event("change"));
const statusFlag=document.createElement("div");
statusFlag.style.cssText="position:fixed;top:0;left:86px;width:6px;height:4px;z-index:100";
document.body.append(statusFlag);
const grid=document.getElementById("board");
new MutationObserver(()=>{
 const white=grid.querySelector('.point[data-side="2"]');
 if(grid.getAttribute("aria-busy")==="true") statusFlag.style.background="#217645";
 else if(white) {
   const r=white.getBoundingClientRect();
   const xy=(Math.floor(r.x+r.width/2)<<12)+Math.floor(r.y+r.height/2);
   statusFlag.style.background="#"+xy.toString(16).padStart(6,"0");
 }
}).observe(grid,{attributes:true,attributeFilter:["aria-busy"]});
"""
if opponent == "waiting":
    # 模擬等候系統 AI 回覆，不改變正式落子與思考提示的繪製路徑。
    probe += ";computer=async function(){await new Promise(()=>{});};"
channel, end = socket.socketpair()
channel.settimeout(8)
launcher = "/usr/local/libexec/agenticos-webview-launch"
env = {"PATH": "/usr/local/bin:/usr/bin:/bin", "LC_ALL": "C.UTF-8"}
if os.environ.get("AGENTICOS_WEBVIEW_RENDER_NODE"):
    env["AGENTICOS_WEBVIEW_RENDER_NODE"] = os.environ["AGENTICOS_WEBVIEW_RENDER_NODE"]
assert os.geteuid() != 0, "請以一般帳號啟動測試"
reader = None
if os.environ.get("AOS_DMA_READER"):
    # 可指定帶有站台專屬 Vulkan 載入器的 webview_dma_readback 命令。
    gpu_channel, peer = socket.socketpair(type=socket.SOCK_SEQPACKET)
    reader = subprocess.Popen(shlex.split(os.environ["AOS_DMA_READER"]), stdin=peer, stdout=subprocess.PIPE)
    peer.close()
# 只讓 WebView 與一個計算程序共用單一核心，保留讀回畫格和桌面的排程自由。
load = None
contended = os.getenv("AOS_BOARD_CPU_CONTENTION") == "1"
if contended:
    affinity = os.sched_getaffinity(0)
    cpu = max(affinity)
    os.sched_setaffinity(0, {cpu})
try:
    proc = subprocess.Popen([launcher], stdin=end, stdout=end, start_new_session=True, env=env)
    if contended:
        load = subprocess.Popen([sys.executable, "-c",
                                 "import time; stop=time.monotonic()+20\nwhile time.monotonic()<stop: pass"])
        print("WebView 與計算程序共用核心", cpu)
finally:
    if contended:
        os.sched_setaffinity(0, affinity)
end.close()


def read(n):
    data = bytearray()
    while len(data) < n:
        chunk = channel.recv(n-len(data))
        if not chunk:
            raise EOFError("WebView 連線已關閉")
        data.extend(chunk)
    return data


def send(kind, x=0, y=0, body=""):
    data = body.encode()
    channel.sendall(struct.pack("=4I", kind, x, y, len(data))+data)


def packet():
    first, fds, flags, _ = socket.recv_fds(channel, 1, 1)
    assert first and not flags & socket.MSG_CTRUNC
    kind, w, h, size = struct.unpack("=4I", first + read(15))
    if kind == 38:
        try:
            assert reader and len(fds) == 1 and size == 32 and 0 < w*h <= 1920*1200
            sent = socket.send_fds(gpu_channel, [read(size)], fds)
            assert sent == size
        finally:
            for fd in fds:
                os.close(fd)
        data = reader.stdout.read(w*h*4)
        assert len(data) == w*h*4, reader.poll()
        return kind, w, h, data
    assert not fds
    assert size <= 1920*1200*4
    return kind, w, h, read(size)


def pixel(x, y):
    return struct.unpack_from("=I", frame, (y*w+x)*4)[0] & 0xffffff


def rgb(col):
    return [col >> 16, (col >> 8) & 255, col & 255]


try:
    kind, features, _, _ = packet()
    assert kind == 22
    send(23, features & 2)
    if reader:
        assert features & 2048
        send(39, 1)
    send(21, body="zh-TW")
    send(2, body=view["script"]+probe)
    send(1, width, height, view["html"])
    first_black = None
    times = []
    step = 0
    start = time.monotonic()
    while time.monotonic()-start < 12:
        kind, w, h, frame = packet()
        assert kind in ((38,) if reader else (16, 17)) and len(frame) == 4*w*h, (kind, w, h)
        send(20)
        if (w,h) != (width,height) or pixel(1,1) != 0xa02b49:
            continue
        pos = [(pixel(i, 1) >> 12, pixel(i, 1) & 4095) for i in range(5, 84, 4)]
        dx = pos[1][0] - pos[0][0]
        assert 12 < dx < 50 and pos[0][1] == pos[1][1], pos

        if step == 0:
            # 交叉點中心會因格子寬度取整偏移一個像素，兩軸皆應有連續的線。
            for x,y in pos:
                for sign in (-1,1):
                    offset = sign*(dx//3)
                    assert min(rgb(pixel(x+offset, y+k))[0] for k in (-1,0,1)) < 190, (x,y,"橫線")
                    assert min(rgb(pixel(x+k, y+offset))[0] for k in (-1,0,1)) < 190, (x,y,"直線")

        # 斜向取樣，避開棋盤線及最後一手紅點。這兩排交替落子，不會提子。
        def stone(i):
            x, y = pos[i]
            color = rgb(pixel(x - dx//4, y - dx//8))
            return min(color) > 160 if i % 2 else max(color) < 110

        # 等待新棋子出現時，已畫出的棋子也不能短暫消失。
        if load:
            assert load.poll() is None, "計算程序提前結束"
        pending = step > 0 and not stone(step - 1) and first_black is None
        for i in range(step - int(pending)):
            assert stone(i), (step, i, "先前棋子消失")
            x, y = pos[i]
            corner = rgb(pixel(x - dx*2//5, y - dx*2//5))
            assert corner[0] > 180 and corner[0] > corner[2]+40, corner
        if pending:
            continue
        if not computer and step:
            times.append(round(1000*(time.monotonic()-clicked), 1))
        if computer and step == 1:
            elapsed = round(1000*(time.monotonic()-clicked))
            status = pixel(88,1)
            if status == 0x217645:
                if first_black is None:
                    first_black = elapsed
                if opponent == "waiting":
                    deadline = time.monotonic() + 2
                    extra = 0
                    while time.monotonic() < deadline:
                        if not select.select([channel], [], [], max(0, deadline-time.monotonic()))[0]:
                            break
                        kind, w, h, frame = packet()
                        send(20)
                        assert kind in (16, 17, 38) and stone(0) and pixel(88, 1) == 0x217645
                        extra += 1
                    assert proc.poll() is None
                    print("黑棋落子後停留在思考狀態兩秒，額外畫格", extra)
                    # 容許輸入焦點與字型就緒等一次性更新。
                    assert extra <= 5, "靜止棋盤持續重繪"
                    break
                continue
            x,y = status >> 12, status & 4095
            if not (0 < x < w and 0 < y < h):
                continue
            assert min(rgb(pixel(x-dx//4,y-dx//8))) > 160, (x,y)
            assert first_black is not None, "未在思考期間收到黑棋畫面"
            print("原生 WebView",w,h,"黑棋與思考提示",first_black,"ms，白棋",elapsed,"ms")
            break
        if step == len(pos):
            print("點擊至讀回棋子（毫秒）", times, "中位數", statistics.median(times))
            print("原生 WebView 19 路連續落子、保留歷史與棋子外緣底色通過", step, corner)
            break
        clicked = time.monotonic()
        send(4, *pos[step])
        step += 1
    else:
        raise AssertionError(step)
finally:
    if load:
        load.terminate()
        load.wait(timeout=2)
    channel.close()
    if reader:
        gpu_channel.close()
        status = reader.wait(timeout=3)
        assert status == 0
    try:
        proc.wait(timeout=2)
    except subprocess.TimeoutExpired:
        proc.terminate()
        proc.wait(timeout=2)
