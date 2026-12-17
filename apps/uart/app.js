"use strict";
(()=>{
const labels={
zh:"串列埠工具|重新掃描|連接埠|鮑率|資料位元|同位檢查|停止位元|流量控制|時間戳記|複製|清除|傳送|未連線|已連線|連線|中斷連線|暫停顯示|繼續顯示|無|偶數|奇數|文字|虛擬迴路測試|請選擇連接埠|沒有偵測到實體串列埠|等待收發資料…|輸入文字，按 Enter 傳送|輸入 HEX，例如 41 0D 0A|請輸入完整的十六進位位元組|每次傳送 1 至 4096 位元組|沒有串列埠存取權限|連接埠使用中|設定無效或裝置不支援|連線已中斷，請重新掃描|串列埠服務無法使用|已複製|僅複製最後 16 KiB 內的紀錄|接收緩衝區溢位，遺失位元組|僅傳送部分資料，已傳送位元組|顯示格式|傳送格式|行尾|僅在虛擬終端回送資料|複製失敗",
en:"Serial monitor|Refresh|Port|Baud rate|Data bits|Parity|Stop bits|Flow control|Timestamps|Copy|Clear|Send|Offline|Connected|Connect|Disconnect|Pause display|Resume display|None|Even|Odd|Text|Virtual loopback|Select port|No physical serial ports detected|Waiting for data…|Type and press Enter|HEX, e.g. 41 0D 0A|Enter complete hexadecimal bytes|Send 1–4096 bytes at a time|Permission denied|Port busy|Invalid or unsupported settings|Disconnected. Refresh ports.|Serial service unavailable|Copied|Copied the last 16 KiB of the log|Receive overflow, bytes lost|Partial write, bytes sent|Display format|Send format|Line ending|Data loops back in a virtual terminal only|Copy failed",
ja:"シリアルモニター|再スキャン|ポート|ボーレート|データビット|パリティ|停止ビット|フロー制御|時刻|コピー|クリア|送信|未接続|接続中|接続|切断|表示を停止|表示を再開|なし|偶数|奇数|テキスト|仮想ループバック|ポートを選択|物理ポートがありません|データ待機中…|入力後 Enter で送信|HEX 例 41 0D 0A|16進数をバイト単位で入力してください|1〜4096 バイトを送信できます|アクセス権がありません|使用中|設定が無効です|切断されました。再スキャンしてください|サービス利用不可|コピーしました|末尾の 16 KiB のみコピーしました|受信で失われたバイト数|一部のみ送信、送信バイト数|表示形式|送信形式|改行|仮想端末内でのみ折り返します|コピー失敗",
ko:"직렬 모니터|새로 고침|포트|통신 속도|데이터 비트|패리티|정지 비트|흐름 제어|시간 표시|복사|지우기|전송|연결 안 됨|연결됨|연결|연결 해제|표시 정지|표시 재개|없음|짝수|홀수|텍스트|가상 루프백|포트 선택|물리 포트 없음|데이터 대기 중…|입력 후 Enter로 전송|HEX 예 41 0D 0A|16진수 바이트를 입력하세요|1~4096바이트 전송 가능|접근 권한 없음|포트 사용 중|지원되지 않는 설정|연결 끊김. 새로 고치세요|서비스 사용 불가|복사됨|마지막 16 KiB만 복사됨|수신 손실 바이트 수|일부만 전송, 전송된 바이트 수|표시 형식|전송 형식|줄 끝|가상 터미널에서만 데이터를 반환합니다|복사 실패"
};
const lang=navigator.language.split("-")[0],t=(labels[lang]||labels.en).split("|");
const $=id=>document.getElementById(id),log=$("log"),bridge=window.webkit?.messageHandlers?.documentEditor;
document.documentElement.lang=lang==="zh"?"zh-TW":labels[lang]?lang:"en";
document.title="UART · "+t[0];
document.querySelectorAll("[data-i]").forEach(x=>x.textContent=t[x.dataset.i]);
function options(id,values){$(id).replaceChildren(...values.map(v=>Array.isArray(v)?new Option(v[1],v[0]):new Option(v,v)))}
options("baud",[300,600,1200,2400,4800,9600,19200,38400,57600,115200,230400,460800,921600,1000000]);
$("baud").value="115200";
options("bits",[8,7,6,5]);options("stop",[1,2]);
options("parity",[["none",t[18]],["even",t[19]],["odd",t[20]]]);
options("flow",[["none",t[18]],["rts","RTS/CTS"],["xon","XON/XOFF"]]);
for(const id of ["view","format"])options(id,[["text",t[21]],"HEX"]);
options("ending",[["",t[18]],"LF","CR","CRLF"]);
for(const [i,id] of ["view","format","ending"].entries())$(id).setAttribute("aria-label",t[39+i]);
log.dataset.empty=t[25];
const enc=new TextEncoder(),hex=bytes=>Array.from(bytes,b=>b.toString(16).padStart(2,"0")).join("").toUpperCase();
let connected=false,paused=false,busy=false,polling=false,rx=0,tx=0,retained=0,lost=0;
const rows=[],decoder={RX:new TextDecoder(),TX:new TextDecoder()};
function notice(msg){$("notice").textContent=msg}
function controls(){
 $("link").textContent=t[connected?13:12];$("link").dataset.on=String(connected);
 $("selftest").disabled=$("settings").disabled=$("refresh").disabled=connected||busy;
 $("connect").textContent=!connected&&devices.get($("port").value)?.access==="denied"?unlockLabel:t[connected?15:14];$("connect").disabled=busy||!$("port").value;
 $("send").disabled=!connected||busy;
 $("pause").textContent=t[paused?17:16];$("pause").setAttribute("aria-pressed",String(paused));
 $("copy").disabled=!log.childElementCount;
}
function show(row){
 const line=document.createElement("div"),dir=document.createElement("b");
 if($("stamp").checked){const time=document.createElement("time");time.textContent=row.time+"  ";line.append(time)}
 dir.className=row.dir.toLowerCase();dir.textContent=row.dir+"  ";
 line.append(dir,$("view").value==="HEX"?row.hex.match(/../g).join(" "):row.text.replace(/\r?\n$/,""));
 log.append(line);
}
function redraw(){
 log.replaceChildren();rows.forEach(show);log.scrollTop=log.scrollHeight;controls();
}
function record(dir,value){
 if(!value)return;
 const bytes=Uint8Array.from(value.match(/../g),s=>parseInt(s,16));
 const row={dir,hex:value,text:decoder[dir].decode(bytes,{stream:true}).replace(/\0/g,"␀"),time:new Date().toTimeString().slice(0,8)};
 rows.push(row);retained+=bytes.length;
 if(dir==="RX")rx+=bytes.length;else tx+=bytes.length;
 $("counter").textContent="RX "+rx+" B　 TX "+tx+" B";
 const follow=log.scrollTop+log.clientHeight>=log.scrollHeight-10;
 if(!paused)show(row);
 while(rows.length>1000||retained>131072){
   retained-=rows.shift().hex.length/2;
   if(!paused)log.firstChild.remove();
 }
 if(!paused&&follow)log.scrollTop=log.scrollHeight;
 $("copy").disabled=!log.childElementCount;
}
async function call(request){
 const raw=await bridge.postMessage(JSON.stringify(request));
 if(raw==="E\tunavailable")throw Error("unavailable");
 const result=JSON.parse(raw);
 if(result.error)throw Error(result.error);
 return result;
}
function failure(e){
 if(e.message==="disconnected")connected=false;
 notice(t[({permission:30,busy:31,invalid:32,disconnected:33})[e.message]||34]);controls();
}
let chain=Promise.resolve();
function queue(fn){chain=chain.then(fn).catch(failure);return chain}
function action(fn){
 if(busy)return;
 busy=true;controls();
 queue(async()=>{try{notice("");await fn()}finally{busy=false;controls()}});
}
const hints=({
 zh:["虛擬自測","虛擬迴路通過","虛擬迴路失敗","按「授權連線」後，請在本機輸入管理員密碼，遠端共享會中斷。"],
 ja:["仮想テスト","ループバック成功","ループバック失敗","許可して接続後、端末で管理者パスワードを入力してください。共有は切断されます。"],
 ko:["가상 테스트","루프백 성공","루프백 실패","승인 후 연결을 누르고 로컬에서 관리자 암호를 입력하세요. 원격 공유가 종료됩니다."]
})[lang]||["Self-test","Loopback passed","Loopback failed","Choose Authorize connection and enter the admin password locally. Remote sharing will disconnect."];
$("selftest").textContent=hints[0];
$("selftest").onclick=()=>action(async()=>{
 const r=await call({op:"selftest"});
 notice(hints[r.passed?1:2]+" · TX "+r.sent+" B · RX "+r.received+" B");
});
const unlockLabel=({zh:"授權連線",ja:"許可して接続",ko:"승인 후 연결"})[lang]||"Authorize connection";
const accessLabels=({
 zh:["可讀寫","沒有讀寫權限","權限未知"],en:["Read/write","Access denied","Access unknown"],
 ja:["読み書き可能","読み書き権限なし","権限不明"],ko:["읽기 및 쓰기 가능","읽기 및 쓰기 권한 없음","권한 알 수 없음"]
})[lang]||["Read/write","Access denied","Access unknown"];
let devices=new Map();
function portDetails(){
 const entry=devices.get($("port").value),usb=entry?.usb,summary=$("device");
 summary.hidden=!entry;
 summary.dataset.access=entry?.access||"unknown";
 summary.textContent=entry?[
   usb?.product,usb?"USB "+usb.vid+":"+usb.pid:"",
   accessLabels[entry.access==="read_write"?0:entry.access==="denied"?1:2],entry.access==="denied"?hints[3]:""
 ].filter(Boolean).join("  ·  "):"";
}
$("refresh").onclick=()=>action(async()=>{
 const old=$("port").value,{ports,devices:info=[]}=await call({op:"list"});
 devices=new Map(info.map(d=>[d.port,d]));
 options("port",[["",t[23]],...ports.map(name=>{
   const usb=devices.get(name)?.usb;
   return [name,usb?name+" · "+(usb.product||usb.vid+":"+usb.pid):name];
 }),["loopback",t[22]]]);
 const usb=info.filter(d=>d.usb&&ports.includes(d.port));
 if(ports.includes(old)||old==="loopback")$("port").value=old;
 else if(!old&&ports.length===info.length&&usb.length===1)$("port").value=usb[0].port;
 portDetails();
 if(!ports.length)notice(t[24]);
});
$("port").onchange=()=>{notice($("port").value==="loopback"?t[42]:"");portDetails();controls()};
$("connect").onclick=()=>action(async()=>{
 if(connected){await call({op:"close"});connected=false;return}
 const port=$("port").value;
 await call({op:"open",port,baud:+$("baud").value,bits:+$("bits").value,stop:+$("stop").value,parity:$("parity").value,flow:$("flow").value});
 decoder.RX.decode();decoder.TX.decode();connected=true;
 if(port==="loopback")notice(t[42]);
 $("data").focus();
});
async function poll(){
 let delay=70;
 if(connected&&!busy&&!polling&&!document.hidden){
   polling=true;
   await queue(async()=>{
     try{
       const r=await call({op:"read"});
       record("RX",r.hex);
       if(r.lost){lost+=r.lost;notice(t[37]+" "+lost)}
       if(r.pending)delay=0;
     }catch(e){if(e.message!=="unavailable")throw e;delay=450}
   });
   polling=false;
 }
 setTimeout(poll,connected?delay:300);
}
$("format").onchange=()=>{
 const binary=$("format").value==="HEX";
 $("ending").disabled=binary;$("data").placeholder=t[binary?27:26];$("data").setAttribute("aria-label",t[binary?27:26]);
};
document.querySelector("form").onsubmit=e=>{
 e.preventDefault();if(!connected||busy)return;
 const data=$("data").value,binary=$("format").value==="HEX";
 const value=binary?data.replace(/\s/g,"").toUpperCase():hex(enc.encode(data+({"":"","LF":"\n","CR":"\r","CRLF":"\r\n"})[$("ending").value]));
 if(binary&&!/^(?:[0-9A-F]{2})+$/.test(value))return notice(t[28]);
 if(!value||value.length>8192)return notice(t[29]);
 action(async()=>{
   const r=await call({op:"write",hex:value});
   record("TX",value.slice(0,r.sent*2));
   if(r.sent*2!==value.length){notice(t[38]+" "+r.sent);$("format").value="HEX";$("format").onchange();$("data").value=value.slice(r.sent*2)}
   else if($("data").value===data)$("data").value="";
   $("data").focus();
 });
};
$("view").onchange=$("stamp").onchange=redraw;
$("pause").onclick=()=>{paused=!paused;if(!paused)redraw();controls()};
$("clear").onclick=()=>{rows.length=rx=tx=lost=retained=0;decoder.RX.decode();decoder.TX.decode();$("counter").textContent="RX 0 B　 TX 0 B";notice("");redraw()};
$("copy").onclick=()=>action(async()=>{
 const text=log.innerText,bytes=enc.encode(text);
 let i=Math.max(0,bytes.length-16384);
 while((bytes[i]&192)===128)i++;
 if(await bridge.postMessage("clip\n"+new TextDecoder().decode(bytes.subarray(i)))==="OK")notice(t[i?36:35]);
 else notice(t[43]);
});
$("format").onchange();controls();$("refresh").click();poll();
})();
