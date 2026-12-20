# 在非特權帳號下執行，參數為主程式和 WebView 啟動器。透過原生協定驗證插旗、拔旗與左右鍵隔離。
import json,os,socket,struct,subprocess,sys
assert os.geteuid()!=0
exe=sys.argv[1]
apps=json.loads(subprocess.check_output([exe,"--bundled-apps-json"]))
for id in ["games.minesweeper"]:
    pkg=json.loads(next(a["package"] for a in apps if a["id"]==id))
    view=pkg["view"]
    env={"PATH":"/usr/local/bin:/usr/bin:/bin","LC_ALL":"C.UTF-8","AGENTICOS_WEBVIEW_RENDER_NODE":os.environ.get("AGENTICOS_WEBVIEW_RENDER_NODE","")}
    channel,child=socket.socketpair()
    channel.settimeout(12)
    proc=subprocess.Popen([sys.argv[2]],stdin=child,stdout=child,env=env,start_new_session=True)
    child.close()
    def send(k,x=0,y=0,body=b''):
        channel.sendall(struct.pack('=4I',k,x,y,len(body))+body)
    def read(n):
        b=bytearray()
        while len(b)<n:
            part=channel.recv(n-len(b))
            assert part,"WebView closed"
            b.extend(part)
        return b
    def receive():
        k,x,y,n=struct.unpack("=4I",read(16))
        assert n<=900*710*4
        return k,x,y,read(n)
    probe="""
;(async()=>{
const report=t=>window.webkit.messageHandlers.documentEditor.postMessage(t);
const errors=[];
window.addEventListener("error",e=>errors.push(e.message));
try{
await new Promise(done=>requestAnimationFrame(()=>requestAnimationFrame(done)));
const cell=document.querySelector(".point"), rect=cell.getBoundingClientRect();
let right=0;
document.addEventListener("mousedown",e=>{if(e.button===2)right++},true);
const state=()=>[cell.dataset.flag,cell.dataset.open,document.getElementById("flag").getAttribute("aria-pressed"),right,errors];
const sleep=ms=>new Promise(done=>setTimeout(done,ms));
await sleep(100);
for(let i=0;i<6;i++){
  await report(JSON.stringify([Math.round(rect.x+rect.width/2),Math.round(rect.y+rect.height/2),state()]));
  await sleep(150);
}
}catch(e){await report("FAIL "+String(e))}
})();
"""
    try:
        k,features,_,_=receive()
        assert k==22 and features&34==34,features
        assert features & (1<<27)
        send(23,34 | (1<<27))
        step=0
        send(21,body=b'zh-TW')
        send(2,body=(view["script"]+probe).encode())
        send(1,900,710,view['html'].encode())
        frames=0
        pixels=None
        for _ in range(140):
            k,x,y,b=receive()
            if k in (16,17):
                assert (x,y,len(b))==(900,710,900*710*4)
                frames+=1
                pixels=b
                send(20)
                continue
            assert k==26 and b.startswith(b"["),(k,b[:90])
            cx,cy,result=json.loads(b)
            print(id,frames,step,cx,cy,result,flush=True)
            assert result==[
                ['false','false','false',0,[]],
                ['true','false','false',1,[]],
                ['true','false','false',1,[]],
                ['false','false','false',2,[]],
                ['false','true','false',2,[]],
                ['false','true','false',3,[]],
            ][step],(step,result)
            if step in (1,3):
                # 等到棋格底色實際更新，避免只檢查 DOM 而漏掉卡幀。
                for _ in range(32):
                    if pixels:
                        tile=b"".join(pixels[(i*900+cx-10)*4:(i*900+cx+10)*4] for i in range(cy-10,cy+10))
                        if (tile.count(bytes.fromhex("2a3e70")) > 40)==(step==1):
                            break
                    kind,w,h,pixels=receive()
                    assert kind==16 and (w,h)==(900,710)
                    frames+=1
                    send(20)
                else: raise AssertionError("標記格未更新")
                print("旗格像素驗證通過",frames,flush=True)
            send(27,x,body=b'OK')
            if step==5:
                assert frames>=3
                break
            send([43,4,43,4,43][step],cx,cy)
            step+=1
        else: raise Exception("missing result")
    finally:
        try:send(19)
        except OSError:pass
        channel.close()
        try:proc.wait(timeout=3)
        except subprocess.TimeoutExpired:proc.kill();proc.wait()
