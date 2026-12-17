"use strict";
const $=id=>document.getElementById(id);
let token="",thread="",mode="chat",busy=false,epoch=0,timer,previous="",urls=[];
const rememberDuration=location.protocol==="https:"?"7 天":"8 小時";
$("station").textContent=location.host;
$("duration").textContent=t(rememberDuration);
$("warning").hidden=location.protocol==="https:";
function node(tag,text,cls){
 const el=document.createElement(tag);el.textContent=text;if(cls)el.className=cls;return el;
}
function status(text,error=false){$("status").textContent=text;$("status").classList.toggle("error",error)}
function clearImages(){urls.forEach(u=>URL.revokeObjectURL(u));urls=[]}
let accountKey="",attachmentURL="",attachment=null;
function setting(key,fallback){
 if(!accountKey)return fallback;
 try{return localStorage.getItem(accountKey+key)??fallback}catch{return fallback}
}
function rememberSetting(key,value){
 if(accountKey)try{localStorage.setItem(accountKey+key,value)}catch{}
}
function restoreSelect(select,key,fallback){
 const value=setting(key,fallback);
 select.value=[...select.options].some(o=>!o.disabled&&o.value===value)?value:fallback;
}
const canEdit=f=>["image/png","image/jpeg","image/webp"].includes(f.type);
let faceBox=null, draftBox=null, origin=null;
const legacyEditModel="qwen-image-edit-2511-uncensored";
function editControls(){
 const photo=attachment&&canEdit(attachment);
 const face=$("keepFace").checked;
 $("preserve").hidden=mode!=="generate";
 $("markFace").hidden=!face||!photo;
 $("markFace").textContent=t(faceBox?"已框選臉部":"框選臉部");
}
for(const key of ["keepFace","keepPose"])$(key).onchange=()=>{
 rememberSetting(key,$(key).checked?"1":"0");
 editControls();
};
const canvas=$("faceCanvas");
function drawRegion(){
 const ctx=canvas.getContext("2d"),img=$("preview"),w=canvas.width,h=canvas.height;
 const scale=Math.max(w/img.naturalWidth,h/img.naturalHeight);
 const sw=Math.min(img.naturalWidth,Math.max(1,Math.round(w/scale)));
 const sh=Math.min(img.naturalHeight,Math.max(1,Math.round(h/scale)));
 ctx.clearRect(0,0,w,h);
 ctx.drawImage(img,Math.floor((img.naturalWidth-sw)/2),Math.floor((img.naturalHeight-sh)/2),sw,sh,0,0,w,h);
 if(draftBox){
  const [x,y,r,b]=draftBox.map((v,i)=>v*(i%2?h:w)/10000);
  ctx.fillStyle="#102d5077";ctx.beginPath();ctx.rect(0,0,w,h);ctx.rect(x,y,r-x,b-y);ctx.fill("evenodd");
  ctx.strokeStyle="white";ctx.lineWidth=Math.max(w,h)/180;ctx.strokeRect(x,y,r-x,b-y);
  ctx.strokeStyle="#1866cf";ctx.lineWidth/=2;ctx.strokeRect(x,y,r-x,b-y);
 }
 $("saveBox").disabled=!draftBox||draftBox[2]-draftBox[0]<100||draftBox[3]-draftBox[1]<100;
}
$("markFace").onclick=()=>{
 const img=$("preview");
 if(!img.naturalWidth)return report(Error(t("讀取原圖失敗")));
 [canvas.width,canvas.height]=$("resolution").value.split("x").map(Number);
 draftBox=faceBox;origin=null;drawRegion();$("region").showModal();canvas.focus();
};
function point(e){
 const rect=canvas.getBoundingClientRect();
 return [(e.clientX-rect.left)/rect.width,(e.clientY-rect.top)/rect.height].map(v=>Math.round(Math.min(1,Math.max(0,v))*10000));
}
canvas.onpointerdown=e=>{
 if(!e.isPrimary||e.button!==0)return;
 canvas.setPointerCapture(e.pointerId);origin=point(e);
};
canvas.onpointermove=e=>{
 if(!origin||!e.isPrimary)return;
 const [x,y]=point(e),[a,b]=origin;
 draftBox=[Math.min(a,x),Math.min(b,y),Math.max(a,x),Math.max(b,y)];
 drawRegion();
};
canvas.onpointerup=e=>{if(e.isPrimary){canvas.onpointermove(e);origin=null}};
canvas.onpointercancel=()=>{origin=null;draftBox=faceBox;drawRegion()};
canvas.onkeydown=e=>{
 const step=e.shiftKey?500:100;
 const moves={ArrowLeft:[-step,0],ArrowRight:[step,0],ArrowUp:[0,-step],ArrowDown:[0,step]};
 if(!Object.hasOwn(moves,e.key))return;
 e.preventDefault();
 const [dx,dy]=moves[e.key], [x,y,r,b]=draftBox||[3000,2000,7000,6000];
 const next=[x+(e.altKey?0:dx),y+(e.altKey?0:dy),r+dx,b+dy];
 if(next.every(v=>v>=0&&v<=10000)&&next[2]-next[0]>=100&&next[3]-next[1]>=100){draftBox=next;drawRegion()}
};
$("saveBox").onclick=()=>{faceBox=draftBox;$("region").close();editControls()};
$("resetBox").onclick=()=>{faceBox=null;$("region").close();editControls()};
$("cancelBox").onclick=()=>$("region").close();
$("region").onclose=()=>{origin=draftBox=null;canvas.width=canvas.height=0};
function clearAttachment(){
 faceBox=null;if($("region").open)$("region").close();
 if(attachmentURL)URL.revokeObjectURL(attachmentURL);
 attachmentURL="";$("preview").removeAttribute("src");$("attachment").hidden=true;
 attachment=null;$("file").value="";$("filename").textContent="";editControls();
}
function reset(){
 accountKey="";clearAttachment();
 applyProfile(null);$("viewer").close();closeOptions();listVersion++;token="";epoch++;clearTimeout(timer);clearImages();thread="";previous="";busy=false;stationRunning=false;
 $("workspace").hidden=true;$("signin").hidden=false;$("threads").replaceChildren();
 $("messages").replaceChildren();$("composer").reset();$("planCommands").hidden=true;$("send").disabled=false;
 $("remember").checked=false;$("problem").textContent="";$("pwd").focus();
}
async function api(op,data={}){
 const session=token;
 const r=await fetch("/api",{method:"POST",headers:{"Content-Type":"application/json",...(session&&session!=="cookie"?{Authorization:"Bearer "+session}:{})},body:JSON.stringify({op,...data})});
 if(session!==token)throw Error(t("登入狀態已變更"));
 if(!r.ok){
  const msg=(await r.json().catch(()=>({}))).error||t("連線失敗，請稍後再試。");
  if(r.status===401&&op!=="login"&&op!=="resume"){reset();$("problem").textContent=t(msg)}
  throw Error(t(msg));
 }
 if(op==="login"||op==="resume"){
  const info=await r.json();
  token=r.headers.get("X-Chat-Session")||"cookie";
  accountKey=info.preferences?"aos.chat."+info.preferences+".":"";
  const lang=setting("language",preference);
  if(["zh","en","ja","ko","auto"].includes(lang))preference=lang;
  translateUI();$("duration").textContent=t(rememberDuration);
  return info;
 }
 return (op==="image"||op==="thumbnail")?r.blob():r.json();
}
function report(e){status(e.message,true)}
$("login").onsubmit=async e=>{
 e.preventDefault();const b=e.submitter||$("login").querySelector("button");b.disabled=true;
 try{
  await api("login",{user:$("user").value,password:$("pwd").value,remember:$("remember").checked});
  $("signin").hidden=true;$("workspace").hidden=false;choose("");await list();
 }catch(e){if(token)report(e);else $("problem").textContent=e.message}
 finally{$("pwd").value="";b.disabled=false}
};
$("logout").onclick=async()=>{try{await api("logout")}finally{reset()}};
let listVersion=0;
async function list(cursor=0){
 const version=++listVersion;
 const result=await api("list",{cursor});
 if(version!==listVersion)return;
 if(!cursor)$("threads").replaceChildren();
 $("more")?.remove();
 for(const hit of result.hits){
  const b=node("button",hit.title||t("未命名對話"));b.dataset.id=hit.id;
  b.setAttribute("aria-current",String(hit.id===thread));b.onclick=()=>choose(hit.id,b.textContent);const row=node("div","","entry"),options=node("button","⋯","options");
  options.setAttribute("aria-label",t("管理對話")+" "+b.textContent);
  options.setAttribute("aria-haspopup","menu");options.setAttribute("aria-expanded","false");
  options.onclick=()=>manage(hit,options);
  options.onkeydown=e=>{if(["ArrowUp","ArrowDown"].includes(e.key)){e.preventDefault();manage(hit,options);if(e.key==="ArrowUp")$("delete").focus()}};
  row.append(b,options);$("threads").append(row);
  if(hit.id===thread)$("title").textContent=b.textContent;
 }
 if(result.next_cursor){const b=node("button",t("更多對話"));b.id="more";b.onclick=()=>list(result.next_cursor).catch(report);$("threads").append(b)}
}
let profileKey="",profile=null,stationRunning=false;
function planCommand(text){
 return !attachment&&!/[\r\n]/.test(text)&&/^\/(plans|handoff|compare)(?:\s|$)/.test(text);
}
function featureWarning(){
 if(mode==="generate"&&profile?.local_images_installed===false)return t("尚未設定生圖模型");
 if(mode==="chat"&&profile?.group==="local"&&profile.local_chat_installed===false&&!planCommand($("prompt").value.trim()))
  return t("尚未安裝本地對話模型。");
 if(mode==="generate"&&profile?.local_images_enabled===false)
  return t("本地圖片生成已關閉，請在設備的 AI 供應商設定中開啟。");
 if(mode==="chat"&&profile?.group==="local"&&profile.local_chat_enabled===false&&!planCommand($("prompt").value.trim()))
  return t("本地對話已關閉，請在設備的 AI 供應商設定中開啟。");
 return "";
}
function syncAvailability(){
 if(!token||busy)return;
 const warning=featureWarning();
 $("send").disabled=stationRunning||!!warning;
 const notice=warning||(thread&&unanswered?t("這則提問尚未收到回覆，請確認執行結果後再試。"):"");
 status(stationRunning?t("Agent 正在處理…"):notice||t("已與桌面同步"),!stationRunning&&!!notice);
}
function updateModel(){
 const image=mode==="generate", picker=$("model");
 const active=(image?profile?.image_model:profile?.model)||"";
 const names=image?[...(profile?.image_models||[])]:(profile?.models||[]).map(m=>m.name);
 if(active&&!names.includes(active))names.unshift(active);
 const agent=image?"":profile?.agent;
 picker.replaceChildren(...names.map(n=>new Option(agent&&agent!==n?agent+" · "+n:n,n)));
 if(!names.length)picker.add(new Option(image?t("尚未設定生圖模型"):"—",""));
 picker.disabled=names.length<2;
 restoreSelect(picker,"model."+mode,active||names[0]||"");
 picker.title=picker.selectedOptions[0]?.text||picker.value;editControls();
 const name=image?profile?.model:picker.value;
 const efforts=profile?.models?.find(m=>m.name===name)?.efforts||profile?.efforts;
 const select=$("effort");
 for(const option of select.options){
  option.hidden=option.disabled=option.value!=="auto"&&!efforts?.includes(option.value);
 }
 select.title=name||"";
 restoreSelect(select,"effort."+select.title,"auto");
}
$("model").onchange=()=>{rememberSetting("model."+mode,$("model").value);updateModel()};
function applyProfile(data){
 const key=JSON.stringify(data);
 if(profileKey===key)return;
 profileKey=key;profile=data;updateModel();
}
applyProfile(null);
function planSuggestions(){
 if(featureWarning()||profile?.local_chat_enabled===false||profile?.local_chat_installed===false)syncAvailability();
 const list=$("planCommands"),input=$("prompt"),prefix=input.value.trimStart();
 list.replaceChildren();list.hidden=true;
 if(mode!=="chat"||attachment||!prefix.startsWith("/"))return;
 for(const [cmd,label] of [["/plans",t("查看計畫")],["/handoff",t("交接摘要")],["/compare",t("比較驗收")]]){
  if(!cmd.startsWith(prefix))continue;
  const button=node("button",cmd+" · "+label);
  button.type="button";
  button.onclick=()=>{input.value=cmd+" ";syncAvailability();list.hidden=true;input.focus()};
  list.append(button);list.hidden=false;
 }
}
$("prompt").oninput=planSuggestions;
$("planCommands").onkeydown=e=>{
 if(e.key==="Escape"){$("planCommands").hidden=true;$("prompt").focus()}
};
function selectMode(m){
 $("file").accept=m==="chat"?"":"image/png,image/jpeg,image/webp";
 mode=m;$("upload").hidden=m==="chat";$("strength").hidden=m!=="chat";
 $("modes").value=m;updateModel();planSuggestions();syncAvailability();
 $("prompt").placeholder={chat:t("輸入訊息…"),generate:t("描述要生成的畫面或希望修改的地方…")}[m];
}
$("modes").onchange=()=>{selectMode($("modes").value);rememberSetting("mode",mode)};
$("resolution").onchange=()=>{faceBox=null;editControls();rememberSetting("size",$("resolution").value)};
$("effort").onchange=()=>rememberSetting("effort."+$("effort").title,$("effort").value);
$("attach").onclick=()=>$("file").click();
$("clear").onclick=()=>{clearAttachment();planSuggestions();$("attach").focus()};

function attach(files){
 if(!files.length)return;
 if(files.length!==1)return report(Error(t("一次只能加入一個附件。")));
 const file=files[0];
 if(!file.size||file.size>8*1024*1024)return report(Error(t("附件不可為空，大小上限為 8 MiB。")));
 if(mode==="generate"&&!canEdit(file))return report(Error(t("請選擇 8 MiB 以內的 PNG、JPEG 或 WebP。")));
 clearAttachment();attachment=file;editControls();planSuggestions();
 $("attachment").hidden=false;
 $("filename").hidden=canEdit(file);$("preview").hidden=!canEdit(file);
 $("filename").textContent=file.name;
 if(canEdit(file)){
  const url=attachmentURL=URL.createObjectURL(file);
  $("preview").onerror=()=>{if(attachmentURL===url){clearAttachment();report(Error(t("讀取原圖失敗")))}};
  $("preview").src=url;
 }
 $("prompt").focus();
}
$("file").onchange=()=>{attach($("file").files);$("file").value=""};
$("composer").addEventListener("paste",e=>{
 const data=e.clipboardData;
 if(!data)return;
 const files=data.files.length?data.files:Array.from(data.items||[]).filter(i=>i.kind==="file").map(i=>i.getAsFile()).filter(Boolean);
 if(files.length){e.preventDefault();attach(files)}
});
$("menu").onclick=()=>$("sidebar").classList.toggle("open");
$("chat").addEventListener("click",e=>{if(e.target!==$("menu"))$("sidebar").classList.remove("open")});
$("new").onclick=()=>choose("");
$("sync").onclick=()=>{list().catch(report);refresh()};
function choose(id,title=t("新對話")){
 epoch++;thread=id;previous="";unanswered=false;clearTimeout(timer);clearImages();
 $("sidebar").classList.remove("open");$("title").textContent=title;
 clearAttachment();$("composer").reset();$("planCommands").hidden=true;
 for(const key of ["keepFace","keepPose"])$(key).checked=setting(key,"0")==="1";
 const migrated=new Map([["640x384","768x432"],["384x640","432x768"],["1280x768","1280x720"],["768x1280","720x1280"]]).get(setting("size",""));
 if(migrated)rememberSetting("size",migrated);
 restoreSelect($("resolution"),"size","512x512");
 restoreSelect($("effort"),"effort."+$("effort").title,"auto");
 selectMode(setting("mode","chat")==="generate"?"generate":"chat");$("messages").replaceChildren();status("");
 for(const b of $("threads").querySelectorAll("[data-id]"))b.setAttribute("aria-current",String(b.dataset.id===id));
 if(!id){
  const intro=node("div","","empty");intro.append(node("span","","logo"),node("h1",t("想一起完成什麼？")),node("p",t("和設備上的 Agent 對談、生成圖片或修改原圖。")));
  $("messages").append(intro);
 }
 refresh();
}
// 區網 HTTP 可能沒有 Clipboard API。選取獨立文字欄，避免連同名稱和其他訊息複製。
function copySelection(text){
 const field=node("textarea","","copySource");
 field.value=text;field.readOnly=true;
 const focus=document.activeElement;
 const selection=window.getSelection();
 const saved=selection?.rangeCount?selection.getRangeAt(0).cloneRange():null;
 document.body.append(field);
 try{
  field.focus({preventScroll:true});field.select();
  return document.execCommand("copy");
 }catch{return false}
 finally{
  field.remove();focus?.focus({preventScroll:true});
  if(saved){selection.removeAllRanges();selection.addRange(saved)}
 }
}
function copyButton(text){
 const button=node("button","","copyMessage");
 button.type="button";
 const icon=document.createElementNS("http://www.w3.org/2000/svg","svg");
 icon.setAttribute("viewBox","0 0 24 24");icon.setAttribute("aria-hidden","true");
 const path=document.createElementNS(icon.namespaceURI,"path");
 icon.append(path);button.append(icon);
 let timer;
 function show(state){
  button.dataset.state=state;
  const label=state==="done"?t("已複製"):state==="failed"?t("複製失敗，請手動選取文字"):t("複製訊息");
  button.title=label;button.setAttribute("aria-label",label);
  path.setAttribute("d",state==="done"?"M4 12l5 5L20 6":state==="failed"?"M6 6l12 12M18 6L6 18":
   "M15 5V4a2 2 0 0 0-2-2H4a2 2 0 0 0-2 2v9a2 2 0 0 0 2 2h1M10 8h10a2 2 0 0 1 2 2v10a2 2 0 0 1-2 2H10a2 2 0 0 1-2-2V10a2 2 0 0 1 2-2Z");
 }
 show("ready");
 button.onclick=async()=>{
  let copied=false;
  try{
   if(navigator.clipboard?.writeText){await navigator.clipboard.writeText(text);copied=true}
  }catch{}
  if(!button.isConnected)return;
  if(!copied)copied=copySelection(text);
  clearTimeout(timer);show(copied?"done":"failed");
  if(!copied)status(button.title,true);
  timer=setTimeout(()=>show("ready"),1800);
 };
 return button;
}
function message(m,seq,prior){
 const el=node("article","",m.role);
 el.append(node("b",m.role==="user"?t("你"):"Agent"));
 const match=m.role==="assistant"&&m.content.match(/\x60[^\n\x60]*\/(agenticos-[a-f0-9-]{36}\.png)\x60\s*$/);
 let text=m.content;
 if(m.role==="user")text=text.replace(/^\/(?:(?:image|generate)\s+|edit-image\s+(?:@\d+|"[^"]+")\s+)(?:--model\s+[\w.-]+\s+)?(?:--size\s+\d+x\d+\s+)?(?:--preserve\s+(?:face|pose|both)\s+)?(?:--face-box\s+[\d,]+\s+)?/,"");
 if(match)text=prior?.content.startsWith("/edit-image ")?t("圖片已經修改好了，點選縮圖就能查看原圖。"):t("圖片已經生成好了，點選縮圖就能查看原圖。");
 if(m.role==="assistant")el.append(markdown(text));else el.append(document.createTextNode(text));
 if(match){
  const a=node("button",t("載入圖片…"),"thumbnail");a.disabled=true;el.append(a);
  api("thumbnail",{file:match[1]}).then(blob=>{
   if(seq!==epoch||!a.isConnected)return;
   const img=document.createElement("img");img.alt=t("查看原圖");
   img.src=URL.createObjectURL(blob);urls.push(img.src);a.replaceChildren(img);
   a.disabled=false;a.onclick=()=>viewImage(match[1]);
  }).catch(()=>a.textContent=t("無法載入圖片"));
 }
 if(text)el.append(copyButton(text));
 return el;
}
async function history(seq,before=0){
 const result=await api("history",{thread,before});
 if(seq!==epoch)return;
 const log=$("messages"),fingerprint=JSON.stringify(result);
 if(!before&&previous===fingerprint)return;
 const height=log.scrollHeight;
 if(!before){unanswered=result.messages.at(-1)?.role==="user";previous=fingerprint;clearImages();log.replaceChildren()}
 $("earlier")?.remove();
 const nodes=result.messages.map((m,i,items)=>message(m,seq,items[i-1]));
 if(result.next_before){
  const b=node("button",t("較早的訊息"));b.id="earlier";b.onclick=()=>history(seq,result.next_before).catch(report);nodes.unshift(b)
 }
 log.prepend(...nodes);log.scrollTop=before?log.scrollHeight-height:log.scrollHeight;
}
let refreshing=false,unanswered=false;
async function refresh(){
 clearTimeout(timer);if(!token)return;
 if(refreshing){timer=setTimeout(refresh,700);return}
 const seq=epoch;refreshing=true;
 let delay=10000;
 try{
  const live=await api("live",{thread,needProfile:profileKey==="null"});if(seq!==epoch||busy)return;
  if(live.profile)applyProfile(live.profile);
  const running=live.state!=="idle";delay=running?1000:10000;
  if(running&&thread&&live.thread_id===thread){
   if(!previous&&!$("waiting"))await history(seq);
   if(seq===epoch&&!busy)progress(live);
  }else{
   if(thread)await history(seq);
   if(seq===epoch&&!busy)clearProgress();
  }
  if(seq===epoch&&!busy){stationRunning=running;syncAvailability()}
 }catch(e){if(seq===epoch)report(e)}
 finally{refreshing=false;if(seq===epoch&&token)timer=setTimeout(refresh,delay)}
}
function readImage(file){
 if(file.size>8*1024*1024)throw Error(t("圖片上限為 8 MiB。"));
 return new Promise((resolve,reject)=>{const reader=new FileReader();reader.onload=()=>resolve(reader.result.split(",")[1]);reader.onerror=()=>reject(Error(t("讀取原圖失敗")));reader.readAsDataURL(file)})
}
$("composer").onsubmit=async e=>{
 e.preventDefault();if(busy||stationRunning||featureWarning()||!$("prompt").value.trim())return;
 const seq=epoch,body={thread,mode,text:$("prompt").value,model:$("model").value};
 busy=true;clearTimeout(timer);$("send").disabled=true;status(t("正在送出…"));
 try{
  const file=attachment;
  if(mode==="chat"){
   $("planCommands").hidden=true;
   const text=body.text.trim();
   if(planCommand(text))delete body.model;
   else body.effort=$("effort").value;
   if(file){body.file=file.name;body.data=await readImage(file)}
  }
  else{
   body.size=$("resolution").value;
   if(body.model===(profile?.image_edit_model||legacyEditModel)||file){
    body.mode="edit";
    if($("keepFace").checked){
     body.keepFace=true;
     if(file&&faceBox)body.faceBox=faceBox;
    }
    if($("keepPose").checked)body.keepPose=true;
   }
   if(file){if(!canEdit(file))throw Error(t("請選擇 8 MiB 以內的 PNG、JPEG 或 WebP。"));body.data=await readImage(file)}
  }
  if(seq!==epoch)return;
  progress({},body.text);
  const result=await api("send",body);
  if(seq!==epoch)return;
  stationRunning=true;epoch++;thread=result.thread_id;if(file&&attachment===file)clearAttachment();
  if($("prompt").value===body.text)$("prompt").value="";
  if(!body.thread)$("title").textContent=body.text.slice(0,40);
  list().catch(report);status(t("Agent 已接收"));timer=setTimeout(refresh,300);
 }catch(e){if(seq===epoch){clearProgress();report(e);$("send").disabled=false;timer=setTimeout(refresh,500)}}
 finally{busy=false}
};
$("prompt").onkeydown=e=>{
 if(e.key==="Escape"&&!e.isComposing)$("planCommands").hidden=true;
 if(e.key==="Enter"&&!e.shiftKey&&!e.isComposing&&e.keyCode!==229){e.preventDefault();if(!$("send").disabled)$("composer").requestSubmit()}
};
let pictureVersion=0,originalURL="";
$("closeImage").onclick=()=>$("viewer").close();
$("viewer").onclose=()=>{
 pictureVersion++;URL.revokeObjectURL(originalURL);originalURL="";
 $("full").removeAttribute("src");$("download").removeAttribute("href");
};
async function viewImage(file){
 const version=++pictureVersion;
 $("loading").textContent=t("正在載入原圖…");$("full").hidden=$("download").hidden=true;
 $("viewer").showModal();
 try{
  const blob=await api("image",{file});
  if(version!==pictureVersion||!$("viewer").open)return;
  originalURL=URL.createObjectURL(blob);$("full").src=$("download").href=originalURL;
  $("download").download=file;$("full").hidden=$("download").hidden=false;
  $("loading").textContent="";
 }catch(e){if(version===pictureVersion)$("loading").textContent=e.message}
}
let target,action,editing=false;
let trigger;
function closeOptions(){
 if($("manage").matches(":popover-open"))$("manage").hidePopover();
}
function placeOptions(){
 const menu=$("manage");if(!menu.matches(":popover-open"))return;
 if(!trigger?.isConnected){closeOptions();return}
 const r=trigger.getBoundingClientRect();
 menu.style.left=Math.max(8,Math.min(innerWidth-menu.offsetWidth-8,r.right-menu.offsetWidth))+"px";
 menu.style.top=Math.max(8,r.bottom+menu.offsetHeight+14<=innerHeight?r.bottom+5:r.top-menu.offsetHeight-5)+"px";
}
$("threads").onscroll=closeOptions;
window.addEventListener("resize",placeOptions);
$("manage").onbeforetoggle=e=>{
 if(e.newState==="closed")trigger?.setAttribute("aria-expanded","false");
};
$("actions").onkeydown=e=>{
 if(e.key==="Tab"){closeOptions();trigger.focus();return}
 if(!["ArrowDown","ArrowUp","Home","End"].includes(e.key))return;
 e.preventDefault();
 const first=e.key==="Home"||(e.key!=="End"&&document.activeElement===$("delete"));
 $(first?"rename":"delete").focus();
};
function manage(hit,button){
 if(editing)return;
 trigger=button;trigger.setAttribute("aria-expanded","true");
 target=hit;$("subject").textContent=hit.title||t("未命名對話");
 $("name").value=hit.title||"";editStep("");$("manage").showPopover();placeOptions();$("rename").focus();
}
function editStep(op){
 action=op;$("editError").textContent="";
 $("manageTitle").textContent=op==="rename"?t("重新命名"):op==="delete"?t("刪除對話？"):t("管理對話");
 $("actions").hidden=!!op;$("apply").hidden=!op;
 $("nameField").hidden=$("name").disabled=op!=="rename";$("notice").hidden=op!=="delete";
 $("apply").textContent=op==="delete"?t("確認刪除"):t("儲存");
 $("apply").className=op==="delete"?"danger":"primary";
 $("manageTitle").hidden=$("subject").hidden=$("cancel").parentElement.hidden=!op;
 placeOptions();
 if(op==="rename")$("name").select();else if(op)$("cancel").focus();
}
$("rename").onclick=()=>editStep("rename");
$("delete").onclick=()=>editStep("delete");
$("cancel").onclick=()=>{closeOptions();trigger.focus()};

$("editForm").onsubmit=async e=>{
 e.preventDefault();if(editing||!action)return;
 const op=action,id=target.id,text=$("name").value.trim();
 if(action==="rename"&&(!text||new TextEncoder().encode(text).length>128)){
  $("editError").textContent=t("請輸入名稱，最多 128 位元組。");return;
 }
 editing=$("cancel").disabled=$("apply").disabled=true;
 try{
  await api(op,op==="rename"?{thread:id,text}:{thread:id,confirm:true});
  closeOptions();
  if(thread===id){
   if(op==="delete")choose("");else $("title").textContent=text;
  }
  list().catch(report);
 }catch(e){$("editError").textContent=e.message}
 finally{editing=$("cancel").disabled=$("apply").disabled=false}
};
async function resume(){
 const button=$("login").querySelector("button");button.disabled=true;
 try{
  await api("resume");
  $("signin").hidden=true;$("workspace").hidden=false;choose("");await list();
 }catch(e){if(token)report(e)}
 finally{button.disabled=false}
}
resume();

function clearProgress(){
 $("waiting")?.remove();$("pending")?.remove();
 const intro=$("messages").querySelector(".empty");if(intro)intro.hidden=false;
}
function progress(live,prompt){
 const log=$("messages");
 const follow=!!prompt||log.scrollHeight-log.scrollTop-log.clientHeight<80;
 if(prompt){
  const intro=log.querySelector(".empty");if(intro)intro.hidden=true;
  const question=node("article","","user");question.id="pending";question.append(node("b",t("你")),document.createTextNode(prompt),copyButton(prompt));log.append(question);
 }
 if(!$("waiting")){
  const box=node("article","","assistant");box.id="waiting";
  const line=node("div","","activity");line.id="activity";
  const summary=node("div","","summary");summary.id="summary";summary.hidden=true;
  box.append(node("b","Agent"),line,summary);log.append(box);
 }
 const tools=(live.tools||[]).map(t=>t.name).join("、");
 const phase=live.phase==="thinking"?t("正在推理"):live.phase==="answering"?t("正在撰寫回覆"):t("正在處理");
 const elapsed=Number.isFinite(live.elapsed_ms)?" · "+Math.floor(live.elapsed_ms/1000)+" s":"";
 const done=live.reasoned&&live.phase==="answering"?t("已完成推理")+" · ":"";
 const label=live.waiting_for?t("等待你在設備上回應"):live.state==="stopping"?t("正在停止"):tools?t("正在使用")+" "+tools:prompt?t("正在送出"):done+phase+elapsed;
 if($("activity").textContent!==label)$("activity").textContent=label;
 if(live.summary){
  const summary=$("summary");summary.hidden=false;
  if(summary.textContent!==live.summary){summary.textContent=live.summary;summary.scrollTop=summary.scrollHeight}
 }
 showQuestion(live);
 if(follow)log.scrollTop=log.scrollHeight;
}

// 使用 Marked 17.0.5 解析語法，只建立允許的 DOM 節點。原始 HTML 與遠端圖片不載入。
function markdown(text){
 const root=node("div","","markdown");
 function render(parent,tokens,depth=0){
  if(depth>48)throw Error(t("巢狀層數過多"));
  for(const t of tokens){
   const append=(tag,children=t.tokens)=>{
    const el=node(tag,"");parent.append(el);
    if(children)render(el,children,depth+1);else el.textContent=t.text||"";
    return el;
   };
   switch(t.type){
    case "space":break;
    case "paragraph":append("p");break;
    case "heading":append("h"+Math.min(t.depth+1,6));break;
    case "blockquote":case "strong":case "em":case "del":case "hr":case "br":append(t.type);break;
    case "codespan":append("code");break;
    case "code":parent.append(node("pre",""));parent.lastChild.append(node("code",t.text));break;
    case "list":{
     const list=append(t.ordered?"ol":"ul",[]);
     if(t.ordered)list.start=t.start;
     for(const item of t.items){
      const li=node("li",item.task?(item.checked?"☑ ":"☐ "):"");list.append(li);render(li,item.tokens,depth+1);
     }
     break;
    }
    case "checkbox":break;
    case "table":{
     const table=node("table","");parent.append(table);
     for(const [i,row] of [t.header,...t.rows].entries()){
      const tr=table.insertRow();
      for(const cell of row){
       const td=node(i?"td":"th","");tr.append(td);render(td,cell.tokens,depth+1);
      }
     }
     break;
    }
    case "link":{
     let url;
     try{url=new URL(t.href)}catch{}
     if(url&&["https:","http:","mailto:"].includes(url.protocol)){
      const link=append("a");link.href=url.href;link.target="_blank";link.rel="noopener noreferrer";
     }else append("span");
     break;
    }
    case "text":if(t.tokens){render(parent,t.tokens,depth+1);break}
    default:parent.append(document.createTextNode(t.text??t.raw??""));
   }
  }
 }
 try{render(root,marked.lexer(text,{gfm:true,breaks:true}))}
 catch{root.textContent=text;root.classList.add("plain")}
 return root;
}
function changeLanguage(){
 translateUI();selectMode(mode);
 $("duration").textContent=t(rememberDuration);
 $("problem").textContent="";
 if(!token)return;
 if(!thread){
  $("title").textContent=t("新對話");
  const intro=$("messages").querySelector(".empty");
  if(intro){
   intro.querySelector("h1").textContent=t("想一起完成什麼？");
   intro.querySelector("p").textContent=t("和設備上的 Agent 對談、生成圖片或修改原圖。");
  }
 }
 for(const b of $("messages").querySelectorAll(".user>b"))b.textContent=t("你");
 previous="";list().catch(report);refresh();
}
for(const select of document.querySelectorAll(".language"))select.onchange=()=>{
 preference=select.value;
 if(token)rememberSetting("language",preference);
 else try{localStorage.setItem("agent-language",preference)}catch{}
 changeLanguage();
};
window.addEventListener("languagechange",()=>{if(preference==="auto")changeLanguage()});

function showQuestion(live){
 const q=live.question;
 const previous=$("question");
 if(!q){previous?.remove();return}
 if(previous?.dataset.id===q.id&&previous.dataset.run===live.run_id)return;
 previous?.remove();
 const form=node("form","");form.id="question";form.dataset.id=q.id;form.dataset.run=live.run_id;
 form.append(node("p",q.prompt));
 const input=node("input","");input.placeholder=t("輸入回答");input.required=true;input.autocomplete="off";
 input.setAttribute("aria-label",input.placeholder);
 for(const option of q.options||[]){
  const b=node("button",option);b.type="button";b.onclick=()=>{input.value=option;input.focus()};form.append(b);
 }
 const submit=node("button",t("回答"),"primary");
 form.append(input,submit);$("waiting").append(form);
 const seq=epoch,dest=thread;
 form.onsubmit=async e=>{
  e.preventDefault();if(seq!==epoch||submit.disabled||!input.value.trim())return;
  submit.disabled=true;
  try{
   await api("answer",{thread:dest,run:live.run_id,question:q.id,text:input.value});
   form.remove();refresh();
  }catch(e){if(seq===epoch){submit.disabled=false;report(e)}}
 };
}
