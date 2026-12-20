
const pane=document.getElementById("messages");
const latest=document.getElementById("latest");
latest.onclick=()=>{pane.scrollTop=pane.scrollHeight;report()};
const labels={
 en:["You","Copy message","Copied","Copy failed","Jump to bottom"],
 ja:["あなた","メッセージをコピー","コピーしました","コピーできません","一番下へ"],
 ko:["나","메시지 복사","복사됨","복사 실패","맨 아래로"]
};
let language="zh",serial=0,chain=Promise.resolve(),scheduled=false;
function t(key){
 return labels[language]?.[["你","複製訊息","已複製","複製失敗，請手動選取文字","回到底部"].indexOf(key)]||key;
}
// 原生橋接一次只允許一個未完成的請求。
function send(text,target){
 const result=chain.then(()=>target&&!target.isConnected?"":window.webkit.messageHandlers.documentEditor.postMessage(text));
 chain=result.catch(()=>{});
 return result;
}
// 只有選取結束才通知桌面，複製仍由系統快捷鍵觸發。
document.addEventListener("mouseup",()=>{
 const sel=window.getSelection();
 if(!sel||sel.isCollapsed||!pane.contains(sel.anchorNode)||!pane.contains(sel.focusNode))return;
 let text=sel.toString().slice(0,16384);
 while(new TextEncoder().encode(text).length>16384)text=text.slice(0,Math.floor(text.length*.95));
 send("selection "+text);
});
const thumbnails=new IntersectionObserver(entries=>{
 for(const entry of entries){
  const canvas=entry.target;
  if(!entry.isIntersecting||!canvas.isConnected)continue;
  thumbnails.unobserve(canvas);
  send("thumb "+canvas.dataset.key,canvas).then(encoded=>{
   if(!canvas.isConnected||encoded.length!==canvas.width*canvas.height*4)return;
   const rgb=atob(encoded),ctx=canvas.getContext("2d");
   const frame=ctx.createImageData(canvas.width,canvas.height);
   for(let i=0,j=0;i<rgb.length;){
    frame.data[j++]=rgb.charCodeAt(i++);
    frame.data[j++]=rgb.charCodeAt(i++);
    frame.data[j++]=rgb.charCodeAt(i++);
    frame.data[j++]=255;
   }
   ctx.putImageData(frame,0,0);
  }).catch(()=>{});
 }
},{root:pane});
function removeAsset(el){
 const canvas=el.querySelector("canvas");
 if(canvas)thumbnails.unobserve(canvas);
 el.remove();
}
function assetButton(group,key,name,title){
 const button=node("button","",name);
 button.title=title;
 button.onclick=()=>send(name+" "+key);
 group.append(button);
 return button;
}
function updateAssets(assets){
 const stale=new Set(pane.querySelectorAll(".attachments"));
 for(const item of assets.items){
  const article=pane.children[item.row];
  if(!article?.classList.contains("assistant"))continue;
  const key=assets.revision+" "+item.row;
  let group=article.querySelector(".attachments");
  if(!group||group.dataset.key!==key){
   group=node("div","","attachments");
   group.dataset.key=key;
   article.append(group);
  }
  stale.delete(group);
  // 產出清單與圖片可分批到達，保留未改變的畫布和鍵盤焦點。
  const imageId=item.image?String(item.generation??0):"";
  if((group.dataset.image||"")!==imageId){
   group.querySelectorAll(".notice,.open,.edit").forEach(removeAsset);
   group.dataset.image=imageId;
   if(item.image){
    const notice=node("div",item.image,"notice");
    const button=assetButton(group,key,"open",assets.open);
    button.setAttribute("aria-label",assets.open);
    const canvas=document.createElement("canvas");
    canvas.width=canvas.height=128;
    canvas.dataset.key=key;
    button.append(canvas);
    const edit=assetButton(group,key,"edit",assets.edit);
    edit.textContent=assets.edit;
    group.prepend(notice,button,edit);
    thumbnails.observe(canvas);
   }
  }
  let file=group.querySelector(".outputs");
  if(item.file){
   if(!file)file=assetButton(group,key,"outputs",assets.outputs);
   const label=item.file+(item.more?"  +"+item.more:"");
   if(file.textContent!==label)file.textContent=label;
  }else file?.remove();
 }
 stale.forEach(removeAsset);
 let preview=pane.querySelector(".preview");
 if(!assets.preview){preview?.remove();return}
 if(preview&&preview.source===assets.preview&&preview.limit===assets.limit&&preview.titleText===assets.title)return;
 preview?.remove();
 preview=node("aside","","preview");
 preview.source=assets.preview;
 preview.limit=assets.limit;
 preview.titleText=assets.title;
 preview.append(node("b",assets.title));
 if(assets.limit)preview.append(node("small",assets.limit));
 preview.append(markdown(assets.preview));
 pane.append(preview);
}
// 滾動速度高於桌面回應速度時，只保留最新一次可見範圍。
let reporting=false,pendingBounds=null;
async function reportBounds(bounds){
 pendingBounds=bounds;
 if(reporting)return;
 reporting=true;
 try{
  while(pendingBounds){
   const next=pendingBounds;
   pendingBounds=null;
   await send("rects "+next.join(" "));
  }
 }finally{reporting=false}
}
function report(){
 if(scheduled)return;
 scheduled=true;
 requestAnimationFrame(()=>{
  latest.hidden=pane.scrollHeight-pane.clientHeight-pane.scrollTop<64;
  const bounds=[serial,innerWidth,innerHeight,+(pane.scrollHeight>pane.clientHeight+1),
   atBottom()?-1:Math.max(0,Math.round(pane.scrollTop))];
  Array.from(pane.children).forEach((el,i)=>{
   if(el.tagName!=="ARTICLE")return;
   const r=el.getBoundingClientRect();
   if(r.bottom>0&&r.top<innerHeight)bounds.push(i,Math.round(r.x),Math.max(0,Math.round(r.y)),
    Math.round(r.width),Math.min(innerHeight,Math.round(r.bottom)));
  });
  scheduled=false;
  reportBounds(bounds);
 });
}
let tail=null;
const atBottom=()=>pane.scrollHeight-pane.clientHeight-pane.scrollTop<2;
function updateMarkdown(entry){
 clearTimeout(entry.timer);
 entry.timer=0;
 if(entry.rendered===entry.text)return;
 const next=markdown(entry.text);
 const current=entry.el.querySelector(".markdown");
 // 完整解析可處理後續才抵達的表格、連結定義與程式碼圍欄，保留未變動的段落。
 let old=current.firstChild,fresh=next.firstChild;
 while(old&&fresh&&old.isEqualNode(fresh)){
  old=old.nextSibling;
  fresh=fresh.nextSibling;
 }
 while(old){const rest=old.nextSibling;old.remove();old=rest}
 while(fresh){const rest=fresh.nextSibling;current.append(fresh);fresh=rest}
 current.className=next.className;
 entry.rendered=entry.text;
}
function continueMessage(entry,item){
 entry.text+=item.content;
 if(!item.stream){updateMarkdown(entry);return}
 if(entry.timer||!item.content)return;
 entry.timer=setTimeout(()=>{
  const follow=atBottom();
  updateMarkdown(entry);
  if(follow)pane.scrollTop=pane.scrollHeight;
  report();
 },Math.min(160,48+Math.floor(entry.text.length/1024)));
}
function messages(data){
 let index=data.first;
 if(!data.messages.length)return;
 if(!data.messages[0].append){
  if(tail)clearTimeout(tail.timer);
  while(pane.childElementCount>index)removeAsset(pane.lastElementChild);
 }
 for(const item of data.messages){
  let article;
  if(item.append){
   if(!tail||tail.el!==pane.children[index])throw Error("對話內容不同步");
   article=tail.el;
   continueMessage(tail,item);
  }else{
   article=messageBubble(item.role,item.content);
   pane.append(article);
   tail=item.role==="assistant"?{el:article,text:item.content,rendered:item.content,timer:0}:null;
  }
  article.setAttribute("aria-busy",String(!!item.stream));
  const copy=article.querySelector(".copyMessage"),row=index++;
  if(item.copy&&!copy)article.append(copyButton("",async()=>await send("copy "+row)==="ok",item.timestamp_ms));
  else if(!item.copy&&copy)copy.remove();
 }
}
async function sync(initial=false){
 const data=JSON.parse(await send(initial?"init":"sync"));
 if(data.messages.length||initial||data.assets){
  const follow=initial||atBottom(),offset=pane.scrollTop;
  language=data.lang.split("-")[0];
  if(latest.lastElementChild.textContent!==t("回到底部"))latest.lastElementChild.textContent=t("回到底部");
  if(document.documentElement.lang!==data.lang)document.documentElement.lang=data.lang;
  document.documentElement.style.fontSize=data.font+"px";
  messages(data);
  if(data.assets)updateAssets(data.assets);
  if(initial&&Number.isInteger(data.position))
   pane.scrollTop=data.position<0?pane.scrollHeight:data.position;
  else pane.scrollTop=initial&&data.top?0:follow?pane.scrollHeight:offset;
 }
 serial=data.serial;
 if(data.dy){
  if(data.dy<0&&pane.scrollTop<=0)await send("older");
  else if(data.dy>0&&atBottom())await send("newer");
  else pane.scrollTop+=data.dy;
 }
 report();
}
pane.addEventListener("scroll",report,{passive:true});
window.addEventListener("resize",report);
window.addEventListener("agenticos-editor-open",()=>sync());
// 直接解碼內嵌字型，不向外部服務請求資源。
async function start(){
 try{
  const bytes=Uint8Array.from(atob(emojiData),c=>c.charCodeAt(0));
  const face=new FontFace("ChatEmoji",bytes,{unicodeRange:"U+203C-3299,U+1F000-1FAFF"});
  document.fonts.add(await face.load());
 }catch{}
 await sync(true);
}
start();
