"use strict";
function node(tag,text,cls){
 const el=document.createElement(tag);el.textContent=text;if(cls)el.className=cls;return el;
}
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
function copyButton(text,localCopy,timestamp){
 const button=node("button","","copyMessage");
 button.type="button";
 if(timestamp>0){
  const date=new Date(timestamp);
  if(Number.isFinite(date.getTime())){
   const time=node("time",[date.getHours(),date.getMinutes()].map(n=>String(n).padStart(2,"0")).join(":"));
   time.dateTime=date.toISOString();time.title=date.toLocaleString();
   button.append(time);
  }
 }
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
   if(localCopy)copied=await localCopy();
   else if(navigator.clipboard?.writeText){await navigator.clipboard.writeText(text);copied=true}
  }catch{}
  if(!button.isConnected)return;
  if(!copied&&!localCopy)copied=copySelection(text);
  clearTimeout(timer);show(copied?"done":"failed");
  if(!copied)status(button.title,true);
  timer=setTimeout(()=>show("ready"),1800);
 };
 return button;
}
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

function messageBubble(role,text){
 const el=node("article","",role);
 el.append(node("b",role==="user"?t("你"):"Agent"));
 if(role==="assistant")el.append(markdown(text));else el.append(document.createTextNode(text));
 return el;
}
