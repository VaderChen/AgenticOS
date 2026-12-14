"use strict";
const $=id=>document.getElementById(id);
let token="",thread="",mode="chat",busy=false,epoch=0,timer,previous="",urls=[];
$("station").textContent=location.host;
$("duration").textContent=location.protocol==="https:"?"7 天":"30 分鐘";
$("warning").hidden=location.protocol==="https:";
function node(tag,text,cls){
 const el=document.createElement(tag);el.textContent=text;if(cls)el.className=cls;return el;
}
function status(text,error=false){$("status").textContent=text;$("status").classList.toggle("error",error)}
function clearImages(){urls.forEach(u=>URL.revokeObjectURL(u));urls=[]}
function reset(){
 $("viewer").close();$("manage").close();listVersion++;token="";epoch++;clearTimeout(timer);clearImages();thread="";previous="";busy=false;
 $("workspace").hidden=true;$("signin").hidden=false;$("threads").replaceChildren();
 $("messages").replaceChildren();$("composer").reset();$("send").disabled=false;
 $("remember").checked=false;$("problem").textContent="";$("pwd").focus();
}
async function api(op,data={}){
 const session=token;
 const r=await fetch("/api",{method:"POST",headers:{"Content-Type":"application/json",...(session&&session!=="cookie"?{Authorization:"Bearer "+session}:{})},body:JSON.stringify({op,...data})});
 if(session!==token)throw Error("登入狀態已變更");
 if(!r.ok){
  const msg=(await r.json().catch(()=>({}))).error||"連線失敗，請稍後再試。";
  if(r.status===401&&op!=="login"&&op!=="resume"){reset();$("problem").textContent=msg}
  throw Error(msg);
 }
 if(op==="login"||op==="resume")token=r.headers.get("X-Chat-Session")||"cookie";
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
  const b=node("button",hit.title||"未命名對話");b.dataset.id=hit.id;
  b.setAttribute("aria-current",String(hit.id===thread));b.onclick=()=>choose(hit.id,b.textContent);const row=node("div","","entry"),options=node("button","⋯","options");
  options.setAttribute("aria-label","管理對話 "+b.textContent);
  options.onclick=()=>manage(hit);
  row.append(b,options);$("threads").append(row);
  if(hit.id===thread)$("title").textContent=b.textContent;
 }
 if(result.next_cursor){const b=node("button","更多對話");b.id="more";b.onclick=()=>list(result.next_cursor).catch(report);$("threads").append(b)}
}
function selectMode(m){
 mode=m;$("upload").hidden=m==="chat";$("strength").hidden=m!=="chat";
 $("reuse").hidden=!thread;
 for(const b of $("modes").children)b.setAttribute("aria-pressed",String(b.dataset.mode===m));
 $("prompt").placeholder={chat:"輸入訊息…",generate:"描述要生成的畫面或希望修改的地方…"}[m];
}
for(const b of $("modes").children)b.onclick=()=>selectMode(b.dataset.mode);
$("clear").onclick=()=>{$("file").value="";$("last").checked=false};
$("last").onchange=()=>{if($("last").checked)$("file").value=""};
$("file").onchange=()=>{if($("file").files.length)$("last").checked=false};
$("menu").onclick=()=>$("sidebar").classList.toggle("open");
$("chat").addEventListener("click",e=>{if(e.target!==$("menu"))$("sidebar").classList.remove("open")});
$("new").onclick=()=>choose("");
$("sync").onclick=()=>{list().catch(report);refresh()};
function choose(id,title="新對話"){
 epoch++;thread=id;previous="";clearTimeout(timer);clearImages();
 $("sidebar").classList.remove("open");$("title").textContent=title;
 $("composer").reset();selectMode("chat");$("messages").replaceChildren();status("");
 for(const b of $("threads").querySelectorAll("[data-id]"))b.setAttribute("aria-current",String(b.dataset.id===id));
 if(!id){
  const intro=node("div","","empty");intro.append(node("span","","orb"),node("h1","想一起完成什麼？"),node("p","和設備上的 Agent 對談、生成圖片或修改原圖。"));
  $("messages").append(intro);
 }
 refresh();
}
function message(m,seq,prior){
 const el=node("article","",m.role);
 el.append(node("b",m.role==="user"?"你":"Agent"));
 const match=m.role==="assistant"&&m.content.match(/\x60[^\n\x60]*\/(agenticos-[a-f0-9-]{36}\.png)\x60\s*$/);
 let text=m.content;
 if(m.role==="user")text=text.replace(/^\/(?:image\s+|edit-image\s+(?:@\d+|"[^"]+")\s+)/,"");
 if(match)text=prior?.content.startsWith("/edit-image ")?"圖片已經修改好了，點選縮圖就能查看原圖。":"圖片已經生成好了，點選縮圖就能查看原圖。";
 if(m.role==="assistant")el.append(markdown(text));else el.append(document.createTextNode(text));
 if(match){
  const a=node("button","載入圖片…","thumbnail");a.disabled=true;el.append(a);
  api("thumbnail",{file:match[1]}).then(blob=>{
   if(seq!==epoch||!a.isConnected)return;
   const img=document.createElement("img");img.alt="查看原圖";
   img.src=URL.createObjectURL(blob);urls.push(img.src);a.replaceChildren(img);
   a.disabled=false;a.onclick=()=>viewImage(match[1]);
  }).catch(()=>a.textContent="無法載入圖片");
 }
 return el;
}
async function history(seq,before=0){
 const result=await api("history",{thread,before});
 if(seq!==epoch)return;
 const log=$("messages"),fingerprint=JSON.stringify(result);
 if(!before&&previous===fingerprint)return;
 const height=log.scrollHeight;
 if(!before){previous=fingerprint;clearImages();log.replaceChildren()}
 $("earlier")?.remove();
 const nodes=result.messages.map((m,i,items)=>message(m,seq,items[i-1]));
 if(result.next_before){
  const b=node("button","較早的訊息");b.id="earlier";b.onclick=()=>history(seq,result.next_before).catch(report);nodes.unshift(b)
 }
 log.prepend(...nodes);log.scrollTop=before?log.scrollHeight-height:log.scrollHeight;
}
let refreshing=false;
async function refresh(){
 clearTimeout(timer);if(!token)return;
 if(refreshing){timer=setTimeout(refresh,700);return}
 const seq=epoch;refreshing=true;
 let delay=10000;
 try{
  const live=await api("live",{thread});if(seq!==epoch||busy)return;
  const running=live.state!=="idle";delay=running?1000:10000;
  if(running&&thread&&live.thread_id===thread){
   if(!previous&&!$("waiting"))await history(seq);
   if(seq===epoch&&!busy)progress(live);
  }else{
   if(thread)await history(seq);
   if(seq===epoch&&!busy)clearProgress();
  }
  if(seq===epoch&&!busy){status(running?"Agent 正在處理…":"已與桌面同步");$("send").disabled=running}
 }catch(e){if(seq===epoch)report(e)}
 finally{refreshing=false;if(seq===epoch&&token)timer=setTimeout(refresh,delay)}
}
function readImage(file){
 if(file.size>8*1024*1024)throw Error("圖片上限為 8 MiB。");
 return new Promise((resolve,reject)=>{const reader=new FileReader();reader.onload=()=>resolve(reader.result.split(",")[1]);reader.onerror=()=>reject(Error("讀取原圖失敗"));reader.readAsDataURL(file)})
}
$("composer").onsubmit=async e=>{
 e.preventDefault();if(busy||!$("prompt").value.trim())return;
 const seq=epoch,body={thread,mode,text:$("prompt").value};
 busy=true;clearTimeout(timer);$("send").disabled=true;status("正在送出…");
 try{
  const file=$("file").files[0];
  if(mode==="chat")body.effort=$("effort").value;
  else if(file||$("last").checked){
   body.mode="edit";
   if(file)body.data=await readImage(file);
  }
  if(seq!==epoch)return;
  progress({},body.text);
  const result=await api("send",body);
  if(seq!==epoch)return;
  epoch++;thread=result.thread_id;$("file").value="";$("last").checked=false;$("reuse").hidden=false;
  if($("prompt").value===body.text)$("prompt").value="";
  if(!body.thread)$("title").textContent=body.text.slice(0,40);
  list().catch(report);status("Agent 已接收");timer=setTimeout(refresh,300);
 }catch(e){if(seq===epoch){clearProgress();report(e);$("send").disabled=false;timer=setTimeout(refresh,5000)}}
 finally{busy=false}
};
$("prompt").onkeydown=e=>{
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
 $("loading").textContent="正在載入原圖…";$("full").hidden=$("download").hidden=true;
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
function manage(hit){
 target=hit;$("subject").textContent=hit.title||"未命名對話";
 $("name").value=hit.title||"";editStep("");$("manage").showModal();
}
function editStep(op){
 action=op;$("editError").textContent="";
 $("manageTitle").textContent=op==="rename"?"重新命名":op==="delete"?"刪除對話？":"管理對話";
 $("actions").hidden=!!op;$("apply").hidden=!op;
 $("nameField").hidden=$("name").disabled=op!=="rename";$("notice").hidden=op!=="delete";
 $("apply").textContent=op==="delete"?"確認刪除":"儲存";
 $("apply").className=op==="delete"?"danger":"primary";
 if(op==="rename")$("name").select();else $("cancel").focus();
}
$("rename").onclick=()=>editStep("rename");
$("delete").onclick=()=>editStep("delete");
$("cancel").onclick=()=>$("manage").close();
$("manage").oncancel=e=>{if(editing)e.preventDefault()};
$("editForm").onsubmit=async e=>{
 e.preventDefault();if(editing||!action)return;
 const id=target.id,text=$("name").value.trim();
 if(action==="rename"&&(!text||new TextEncoder().encode(text).length>128)){
  $("editError").textContent="請輸入名稱，最多 128 位元組。";return;
 }
 editing=$("cancel").disabled=$("apply").disabled=true;
 try{
  await api(action,action==="rename"?{thread:id,text}:{thread:id,confirm:true});
  $("manage").close();
  if(thread===id){
   if(action==="delete")choose("");else $("title").textContent=text;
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
  const question=node("article","","user");question.id="pending";question.append(node("b","你"),document.createTextNode(prompt));log.append(question);
 }
 if(!$("waiting")){
  const box=node("article","","assistant");box.id="waiting";
  const line=node("div","","activity");line.id="activity";
  const summary=node("div","","summary");summary.id="summary";summary.hidden=true;
  box.append(node("b","Agent"),line,summary);log.append(box);
 }
 const tools=(live.tools||[]).map(t=>t.name).join("、");
 const label=live.waiting_for?"等待你在設備上回應":live.state==="stopping"?"正在停止":tools?"正在使用 "+tools:prompt?"正在送出":"正在處理";
 if($("activity").textContent!==label)$("activity").textContent=label;
 if(live.summary){
  const summary=$("summary");summary.hidden=false;
  if(summary.textContent!==live.summary){summary.textContent=live.summary;summary.scrollTop=summary.scrollHeight}
 }
 if(follow)log.scrollTop=log.scrollHeight;
}

// 使用 Marked 17.0.5 解析語法，只建立允許的 DOM 節點。原始 HTML 與遠端圖片不載入。
function markdown(text){
 const root=node("div","","markdown");
 function render(parent,tokens,depth=0){
  if(depth>48)throw Error("巢狀層數過多");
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
