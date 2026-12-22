"use strict";
(()=>{
const $=id=>document.getElementById(id),main=document.querySelector("main");
const host=window.webkit?.messageHandlers?.documentEditor;
const locale=({zh:"zh-Hant",ja:"ja",ko:"ko"})[navigator.language.split("-")[0]]||"en";
const column=["zh-Hant","en","ja","ko"].indexOf(locale);
const strings={
 title:["智慧家庭","Matter Home","スマートホーム","스마트 홈"],
 refresh:["重新整理","Refresh","更新","새로고침"],
 add:["加入裝置","Add device","デバイスを追加","기기 추가"],
 all:["全部","All","すべて","전체"],
 online:["在線","Online","オンライン","온라인"],
 offline:["離線","Offline","オフライン","오프라인"],
 filters:["依連線狀態篩選","Filter by connection","接続状態で絞り込む","연결 상태별 필터"],
 devices:["已配對裝置","Paired devices","ペアリング済み","페어링된 기기"],
 totals:["{0} 台在線，共 {1} 台","{0} of {1} online","{1} 台中 {0} 台オンライン","{1}개 중 {0}개 온라인"],
 connected:["Matter 控制器已連線","Matter controller connected","Matter に接続済み","Matter 컨트롤러 연결됨"],
 stopped:["Matter 服務未啟動","Matter service is stopped","Matter が停止中です","Matter 서비스 중지됨"],
 macHint:["請先在 Mac 啟動本機 Matter 控制器，再重新整理。","Start the Matter controller on your Mac, then refresh.","Mac で Matter を起動し、更新してください。","Mac에서 Matter를 시작한 다음 새로고침하세요."],
 stopHint:["啟動本機 Matter 控制器，再重新整理。\nLinux 管理員可執行 /opt/agenticos/matter/enable 啟用服務。","Start the local Matter controller, then refresh.\nOn Linux, an administrator can run /opt/agenticos/matter/enable.","ローカルの Matter を起動し、更新してください。\nLinux の管理者は /opt/agenticos/matter/enable を実行してください。","로컬 Matter를 시작하고 새로고침하세요.\nLinux 관리자는 /opt/agenticos/matter/enable 을 실행하세요."],
 empty:["加入第一台裝置","Add your first device","最初のデバイスを追加","첫 기기 추가"],
 emptyHint:["讓燈具、插座或感測器進入配對模式，再輸入 Matter 配對碼。","Put your light, plug or sensor in pairing mode, then enter its Matter code.","照明、プラグ、センサーをペアリングモードにして、Matter コードを入力してください。","조명, 플러그 또는 센서를 페어링 모드로 바꾸고 Matter 코드를 입력하세요."],
 none:["沒有符合的裝置","No matching devices","該当するデバイスはありません","일치하는 기기 없음"],
 showAll:["顯示全部","Show all","すべて表示","모두 표시"],
 endpoint:["端點 {0}","Endpoint {0}","エンドポイント {0}","엔드포인트 {0}"],
 noSwitch:["沒有支援的端點","No supported endpoints","対応するエンドポイントなし","지원되는 엔드포인트 없음"],
 brightness:["亮度","Brightness","明るさ","밝기"],
 brightnessSet:["亮度已調至 {0}%","Brightness set to {0}%","明るさを {0}% に変更しました","밝기를 {0}%로 조절했습니다"],
 temperature:["溫度","Temperature","温度","온도"],
 humidity:["相對濕度","Relative humidity","相対湿度","상대 습도"],
 light_off:["請先開燈再調整亮度。","Turn on the light before dimming.","点灯してから明るさを調整してください。","밝기를 조절하려면 먼저 조명을 켜세요."],
 unsupported_brightness:["燈具不支援調光。","This light cannot be dimmed.","調光非対応です。","이 조명은 밝기 조절을 지원하지 않습니다."],
 on:["已開啟","On","オン","켜짐"],off:["已關閉","Off","オフ","꺼짐"],unknown:["狀態未知","Unknown","不明","알 수 없음"],
 remove:["解除配對","Unpair","解除","페어링 해제"],
 removeTitle:["要解除配對嗎？","Unpair this device?","ペアリングを解除しますか？","페어링을 해제할까요?"],
 removeHint:["這台控制器會移除裝置。之後要重新配對才能控制。","This controller will remove the device. Pair it again to resume control.","このコントローラから削除します。再度使うにはペアリングが必要です。","컨트롤러에서 기기를 삭제합니다. 다시 제어하려면 페어링하세요."],
 keep:["保留裝置","Keep device","残す","기기 유지"],
 pairHint:["裝置須在同一區域網路並開放配對。可以直接輸入配對碼。","Use a device in pairing mode on this network. You can enter its code directly.","同じネットワーク上でペアリングを有効にします。直接コードを入力できます。","같은 네트워크에서 기기를 페어링 모드로 바꾸세요. 코드를 직접 입력해도 됩니다."],
 discover:["搜尋附近裝置","Find nearby devices","近くのデバイスを探す","주변 기기 검색"],
 scanning:["搜尋中…","Searching…","検索中…","검색 중…"],
 found:["找到 {0} 台可配對裝置","Ready to pair: {0}","ペアリング可能なデバイス {0} 台","페어링 가능 기기 {0}개"],
 noNearby:["找不到裝置，請確認配對模式和網路。","No devices found. Check pairing mode and the network.","見つかりません。ペアリングモードと接続を確認してください。","기기가 없습니다. 페어링 모드와 네트워크를 확인하세요."],
 vendor:["廠商","Vendor","ベンダー","공급업체"],product:["產品","Product","製品","제품"],
 code:["Matter 配對碼","Matter pairing code","Matter ペアリングコード","Matter 페어링 코드"],
 format:["11 或 21 位數字，也可貼上 MT: 開頭的 QR 內容。","Enter 11 or 21 digits, or paste a QR payload starting with MT:.","11 桁か 21 桁の数字、または MT: から始まる QR データ。","11자리 또는 21자리 숫자, 혹은 MT: 로 시작하는 QR 내용."],
 invalid:["請檢查配對碼格式。","Check the pairing code format.","コードの形式を確認してください。","코드 형식을 확인하세요."],
 cancel:["取消","Cancel","キャンセル","취소"],pair:["配對","Pair","ペアリング","페어링"],
 pairing:["配對中，請保持裝置開啟。","Pairing. Keep your device on.","ペアリング中です。電源を切らないでください。","페어링 중입니다. 기기를 켜 두세요."],
 paired:["已配對。","Device paired.","ペアリングしました。","페어링되었습니다."],
 removed:["已解除配對。","Device unpaired.","ペアリングを解除しました。","페어링을 해제했습니다."],
 removing:["正在解除配對…","Unpairing…","解除中…","페어링 해제 중…"],
 checking:["正在等待裝置回報…","Waiting for the device…","応答を待っています…","기기 응답 대기 중…"],
 busy:["控制器忙碌中，請稍後再試。","Controller is busy. Try again later.","処理中です。しばらくしてから再試行してください。","컨트롤러가 사용 중입니다. 잠시 후 다시 시도하세요."],
 unavailable:["無法連到控制器","Controller unavailable","接続できません","컨트롤러 연결 실패"],
 retry:["請檢查本機服務與權限，再重新整理。","Check the local service and permissions, then refresh.","サービスと権限を確認して更新してください。","서비스와 권한을 확인하고 새로고침하세요."],
 unconfirmed:["尚未確認結果，請重新整理並核對裝置。","Result unconfirmed. Refresh and check the device.","結果は未確認です。更新して状態を確認してください。","결과가 확인되지 않았습니다. 새로고침하고 기기를 확인하세요."],
 unsupported_endpoint:["這個端點不支援開關。","This endpoint has no switch.","スイッチ非対応です。","이 엔드포인트는 스위치를 지원하지 않습니다."],
 unknown_device:["裝置已移除，請重新整理。","Device removed. Refresh the list.","デバイスは削除されました。更新してください。","기기가 삭제되었습니다. 새로고침하세요."]
};
const t=(key,...args)=>strings[key][column].replace(/\{(\d+)\}/g,(_,i)=>args[i]);
document.documentElement.lang=locale;document.title=t("title");
document.querySelectorAll("[data-t]").forEach(el=>el.textContent=t(el.dataset.t));
for(const id of ["refresh","devices","filters"])$(id).setAttribute("aria-label",t(id));
$("refresh").title=t("refresh");
let devices=[],filter="all",running=false,serviceBusy=false,working=false,reading=false,focusKey="",forgetId="";
let refreshTimer,closing=false,queue=Promise.resolve();
// WebView 一次只接受一筆請求。更新進行中仍可接收下一個互動，但不排入第二個變更。
function post(message){
 const next=queue.then(()=>host.postMessage(message));
 queue=next.catch(()=>{});
 return next;
}
const pair=$("pair"),forget=$("forget");
const node=(tag,cls,text)=>{
 const el=document.createElement(tag);
 if(cls)el.className=cls;
 if(text!=null)el.textContent=text;
 return el;
};
function icon(name){
 const svg=document.createElementNS("http://www.w3.org/2000/svg","svg");
 const use=document.createElementNS(svg.namespaceURI,"use");
 use.setAttribute("href","#"+name);svg.setAttribute("aria-hidden","true");svg.append(use);
 return svg;
}
function announce(msg="",failed=false){
 $("message").classList.toggle("error",failed);
 $("message").textContent=msg;
}
const errorText=err=>t(["busy","unsupported_endpoint","unsupported_brightness","light_off","unknown_device","offline"].includes(err.message)?err.message:
 ["invalid_code","invalid_request"].includes(err.message)?"invalid":"unconfirmed");
async function send(data){
 if(closing)throw Error("closed");
 const answer=JSON.parse(await post("matter\n"+JSON.stringify(data)));
 if(answer.error)throw Error(answer.error);
 return answer;
}
const nameOf=d=>d.label||d.product||d.id;
function controls(){
 main.setAttribute("aria-busy",String(working||reading));
 for(const el of [$("refresh"),$("emptyAction")])el.disabled=working||reading;
 for(const el of [$("discover"),$("pairButton")])el.disabled=working||!running||serviceBusy;
 $("add").disabled=working||!running||serviceBusy;
 for(const el of $("devices").querySelectorAll("button,input"))el.disabled=working||serviceBusy||el.dataset.available!=="1";
}
function dimmer(d,ep){
 const wrap=node("div","dimmer"),input=node("input"),label=node("label","",t("brightness"));
 const output=node("strong"),key="level/"+d.id+"/"+ep.endpoint;
 const percent=ep.brightness_percent;
 const known=d.online&&ep.on===true&&Number.isInteger(percent)&&percent>=1&&percent<=100;
 input.type="range";input.min="1";input.max="100";input.step="1";
 input.id="level-"+d.id+"-"+ep.endpoint;label.htmlFor=input.id;
 input.dataset.available=known?"1":"0";input.dataset.key=key;
 input.setAttribute("aria-label",t("brightness")+" · "+nameOf(d)+" · "+d.id+" · "+t("endpoint",ep.endpoint));
 function display(value){
  const text=value==null?t(d.online&&ep.on===false?"off":"unknown"):value+"%";
  input.value=String(value??1);input.setAttribute("aria-valuetext",text);output.textContent=text;
 }
 display(known?percent:null);
 // 拖曳時只改本地預覽。確認後顯示裝置最後回報的亮度，避免把要求當成結果。
 input.oninput=()=>{if(known&&!input.disabled)display(input.valueAsNumber)};
 input.onchange=()=>{
  const value=input.valueAsNumber;
  display(known?percent:null);
  if(!known||working||serviceBusy||!input.isConnected||value===percent)return;
  focusKey=key;
  perform({action:"brightness",id:d.id,endpoint:ep.endpoint,percent:value});
 };
 wrap.append(label,output,input);
 return wrap;
}
const readings=[["temperature_c","temperature"," °C"],["humidity_percent","humidity","%"]];
function card(d){
 const art=node("article"),heading=node("div","device-head");
 const picture=node("div","device-icon"),label=node("div","description");
 const name=nameOf(d),ends=d.endpoints||[];
 const active=!!d.online&&ends.some(e=>e.on===true);
 art.dataset.active=String(active);
 picture.append(icon(ends.some(e=>e.light)?"bulb":ends.some(e=>"on" in e)?"plug":"sensor"));
 const caption=node("h3","",name);caption.dir="auto";label.append(caption);
 const detail=[d.vendor,d.product].filter(s=>s&&s!==name).join(" · ");
 if(detail)label.append(node("small","",detail));
 const remove=node("button","remove"),title=t("remove")+" · "+name+" · "+d.id;
 remove.type="button";remove.title=title;remove.setAttribute("aria-label",title);
 remove.dataset.available=d.online?"1":"0";remove.dataset.key="remove/"+d.id;
 remove.append(icon("unlink"));
 remove.onclick=()=>{
  if(working||!d.online)return;
  forgetId=d.id;$("details").textContent=name+" · "+d.id;
  forget.returnValue="";forget.showModal();
 };
 heading.append(picture,label,remove);
 const info=node("div","info");
 info.append(node("span","state"+(d.online?" live":""),t(d.online?"online":"offline")),node("bdi","",d.id));
 art.append(heading,info);
 for(const ep of ends){
  if("on" in ep)art.append(powerSwitch(d,ep));
  if("brightness_percent" in ep)art.append(dimmer(d,ep));
  for(const [field,title,suffix] of readings){
   if(!(field in ep))continue;
   const row=node("div","end reading");
   const value=d.online&&Number.isFinite(ep[field])?ep[field]+suffix:t("unknown");
   row.append(node("span","",t(title)),node("small","",t("endpoint",ep.endpoint)),node("strong","",value));
   art.append(row);
  }
 }
 if(!ends.length)art.append(node("p","end minor",t("noSwitch")));
 return art;
}
function powerSwitch(d,ep){
  const name=nameOf(d),known=d.online&&typeof ep.on==="boolean";
  const row=node("label","end"),key=d.id+"/"+ep.endpoint;
  const input=node("input");input.type="checkbox";input.setAttribute("switch","");
  if(!("switch" in HTMLInputElement.prototype)){input.className="fallback";input.setAttribute("role","switch")}
  input.dataset.available=known?"1":"0";input.dataset.key=key;input.checked=known&&ep.on;
  input.setAttribute("aria-label",name+" · "+d.id+" · "+t("endpoint",ep.endpoint));
  input.onchange=()=>{
   const on=input.checked;input.checked=ep.on;
   if(working||!known||serviceBusy)return;
   focusKey=key;
   perform({action:"power",id:d.id,endpoint:ep.endpoint,on});
  };
  row.append(node("span","",t("endpoint",ep.endpoint)),node(known&&ep.on?"strong":"span","minor",t(!known?"unknown":ep.on?"on":"off")),input);
  return row;
}
// 訂閱讀值常變，只替換該裝置的卡片，保留其他控制項的焦點與拖曳。
const cards=new Map();
function updateCards(selected){
 const list=$("devices"),key=document.activeElement?.dataset.key;
 const keep=new Set(selected.map(d=>d.id));
 for(const [id,entry] of cards)if(!keep.has(id)){entry.el.remove();cards.delete(id)}
 selected.forEach((d,i)=>{
  let entry=cards.get(d.id);
  const stamp=JSON.stringify(d);
  if(!entry||entry.stamp!==stamp){
   const el=card(d);
   if(entry)entry.el.replaceWith(el);
   entry={el,stamp};cards.set(d.id,entry);
  }
  if(list.children[i]!==entry.el)list.insertBefore(entry.el,list.children[i]||null);
 });
 if(key&&document.activeElement===document.body)focusKey=key;
}
function render(unavailable=false){
 const connection=$("connection");
 connection.textContent=t(unavailable?"unavailable":running?"connected":"stopped");
 connection.classList.toggle("live",running);
 $("filters").hidden=!running||!devices.length;
 const online=devices.filter(d=>d.online).length;
 $("totals").textContent=running?t("totals",online,devices.length):"";
 const selected=devices.filter(d=>filter==="all"||!!d.online===(filter==="online"));
 for(const b of $("filters").children)b.setAttribute("aria-pressed",String(filter===b.dataset.filter));
 updateCards(selected);
 $("empty").hidden=selected.length>0;
 if(!selected.length){
  const action=$("emptyAction");
  $("emptyTitle").textContent=t(unavailable?"unavailable":!running?"stopped":devices.length?"none":"empty");
  $("emptyHint").textContent=devices.length?"":t(unavailable?"retry":running?"emptyHint":navigator.platform.startsWith("Mac")?"macHint":"stopHint");
  action.textContent=t(!running?"refresh":devices.length?"showAll":"add");
  action.hidden=running&&serviceBusy&&!devices.length;
  action.onclick=()=>!running?refresh():devices.length?show("all"):openPair();
 }
 controls();
 if(!working)restoreFocus();
}
function restoreFocus(){
 if(!focusKey)return;
 const next=[...$("devices").querySelectorAll("[data-key]")].find(e=>e.dataset.key===focusKey);
 focusKey="";
 if(document.activeElement===document.body&&!pair.open&&!forget.open)(next&&!next.disabled?next:$("refresh")).focus({preventScroll:true});
}
function show(value){filter=value;render()}
function schedule(){
 clearTimeout(refreshTimer);
 if(!closing&&!document.hidden&&!pair.open&&!forget.open&&running)
  refreshTimer=setTimeout(()=>refresh(true),serviceBusy?3000:15000);
}
async function snapshot(){
 const report=await send({action:"list"});
 if(report.running!==false&&!Array.isArray(report.devices))throw Error("bad_snapshot");
 running=report.running!==false;serviceBusy=!!report.busy;
 devices=running?report.devices:[];
 if(!devices.length)filter="all";
 render();
}
async function refresh(automatic=false){
 if(working||closing||reading||pair.open||forget.open)return;
 if(automatic&&(document.hidden||main.contains(document.activeElement)&&document.activeElement.matches(":active"))){schedule();return}
 reading=true;
 try{
  await snapshot();
  if(!working&&(!automatic||serviceBusy||$("message").textContent===t("busy")))announce(serviceBusy?t("busy"):"");
 }catch{
  // 輪詢失敗時也撤下舊開關，避免把上一次的狀態當作目前讀值。
  if(!working){
   running=false;devices=[];render(true);announce();
  }
 }finally{reading=false;controls();schedule()}
}
function pairError(message){
 $("invalid").textContent=message;
 $("code").setAttribute("aria-invalid","true");
 $("code").focus();
}
function clearCode(){
 $("code").value="";$("code").removeAttribute("aria-invalid");$("invalid").textContent="";
}
function openPair(){
 if(!running||working||serviceBusy)return;
 clearCode();$("scanNote").textContent="";$("nearby").replaceChildren();
 clearTimeout(refreshTimer);pair.showModal();
}
async function scan(){
 if(working||closing||!running||serviceBusy)return;
 working=true;controls();
 $("scanNote").textContent=t("scanning");$("nearby").replaceChildren();
 try{
  const {candidates}=await send({action:"discover"});
  $("scanNote").textContent=candidates.length?t("found",candidates.length):t("noNearby");
  for(const c of candidates){
   const parts=[[t("vendor"),c.vendorId],[t("product"),c.productId],["ID",c.discriminator]];
   const text=parts.filter(([,v])=>v!=null).map(([k,v])=>k+" "+v).join(" · ");
   $("nearby").append(node("li","",text||"Matter"));
  }
 }catch(e){$("scanNote").textContent=errorText(e)}
 finally{working=false;controls();schedule()}
}
function confirmed(req,reply){
 if(req.action==="unpair")return !devices.some(d=>d.id===req.id);
 const d=devices.find(d=>d.id===(req.id||reply.id));
 if(req.action==="pair")return !!d?.online;
 const ep=d?.endpoints.find(e=>e.endpoint===req.endpoint);
 if(!d?.online||!ep)return false;
 if(req.action==="brightness")return ep.on===true&&ep.brightness_percent===req.percent;
 return ep.on===req.on;
}
async function perform(req){
 if(working||closing)return;
 if(!running||serviceBusy){announce(t(serviceBusy?"busy":"retry"),true);return}
 working=true;controls();
 const pairing=req.action==="pair",removing=req.action==="unpair";
 announce(t(pairing?"pairing":removing?"removing":"checking"));
 try{
  const reply=await send(req);
  if(pairing)filter="all";
  let complete=false;
  // 只重新查詢訂閱快照，絕不重送變更命令。
  for(const delay of [0,250,650,1300,2300]){
   if(delay)await new Promise(resolve=>setTimeout(resolve,delay));
   await snapshot();
   if(!running)break;
   if(confirmed(req,reply)){complete=true;break}
  }
  if(complete&&req.action==="brightness")announce(t("brightnessSet",req.percent));
  else if(complete)announce(t(pairing?"paired":removing?"removed":req.on?"on":"off"));
  else announce(t("unconfirmed"),true);
 }catch(e){
  announce(errorText(e),true);
  try{await snapshot()}catch{running=false;devices=[];render(true)}
 }finally{working=false;controls();restoreFocus();schedule()}
}
$("refresh").onclick=()=>refresh();
$("add").onclick=openPair;
$("discover").onclick=scan;
$("cancel").onclick=()=>pair.close();
pair.addEventListener("close",()=>{clearCode();schedule()});
$("code").oninput=()=>{$("code").removeAttribute("aria-invalid");$("invalid").textContent=""};
$("pairForm").onsubmit=e=>{
 e.preventDefault();
 if(working||closing||!running||serviceBusy)return;
 const code=$("code").value.trim();
 if(!/^(?:\d{11}|\d{21})$/.test(code.replace(/[ -]/g,""))&&!/^MT:[0-9A-Z. -]{8,256}$/.test(code)){
  pairError(t("invalid"));return;
 }
 clearCode();pair.close();perform({action:"pair",code});
};
forget.addEventListener("close",()=>{
 const id=forgetId,remove=forget.returnValue==="remove";
 forgetId="";forget.returnValue="";
 if(remove&&id)perform({action:"unpair",id});else schedule();
});
for(const b of $("filters").children)b.onclick=()=>show(b.dataset.filter);
document.addEventListener("visibilitychange",()=>document.hidden?clearTimeout(refreshTimer):refresh(true));
window.addEventListener("agenticos-editor-close",()=>{
 if(pair.open){clearCode();pair.close()}
 if(forget.open)forget.close("cancel");
 if(closing)return;
 closing=true;clearTimeout(refreshTimer);
 post("close").catch(()=>{closing=false;schedule()});
});
refresh();
})();
