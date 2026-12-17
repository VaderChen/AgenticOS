"use strict";
(()=>{
const $=id=>document.getElementById(id);
const labels={
zh:"網址檢視器|範例|清除|貼上 HTTP 或 HTTPS 網址|來源|路徑|片段|保留參數|移除追蹤參數|全部保留|結果網址|複製|已複製|請手動複製|請檢查網址|最多 128 個欄位|只在本機解析。修改參數可能使簽名網址失效。|空白",
en:"URL Inspector|Example|Clear|Paste an HTTP or HTTPS URL|Origin|Path|Fragment|Keep parameters|Remove trackers|Keep all|Result URL|Copy|Copied|Copy manually|Check the URL|Up to 128 fields|Processed locally. Editing parameters can invalidate signed URLs.|Empty",
ja:"URL インスペクター|例|クリア|HTTP または HTTPS の URL を貼り付け|オリジン|パス|フラグメント|残す項目|追跡項目を削除|すべて残す|結果の URL|コピー|コピー済み|手動でコピー|URL を確認してください|最大 128 項目|端末内で解析します。変更すると署名付き URL が無効になる場合があります。|空",
ko:"URL 검사기|예시|지우기|HTTP 또는 HTTPS URL 붙여넣기|출처|경로|프래그먼트|유지할 항목|추적 항목 제거|모두 유지|결과 URL|복사|복사됨|직접 복사|URL 확인 필요|최대 128개 항목|기기에서만 처리합니다. 변경하면 서명된 URL이 무효화될 수 있습니다.|비어 있음"
};
const lang=navigator.language.split("-")[0], t=(labels[lang]||labels.en).split("|");
document.documentElement.lang=lang==="zh"?"zh-TW":labels[lang]?lang:"en";
document.title=document.querySelector("h1").textContent=t[0];
for(const [id,i] of Object.entries({sample:1,clear:2,clean:8,restore:9,result:10,copy:11,note:16}))$(id).textContent=t[i];
const [keepHash,editLabel,undo,tooLong]=({
 zh:["保留網址片段 (#)","參數值","還原全部","結果網址超過 4095 位元組"],
 en:["Keep fragment (#)","Value","Reset all","Result exceeds 4095 bytes"],
 ja:["フラグメントを残す (#)","値","すべて元に戻す","結果は4095バイトを超えています"],
 ko:["프래그먼트 유지 (#)","값","모두 복원","결과가 4095바이트를 초과합니다"]
})[labels[lang]?lang:"en"];
const hashBox=$("keepFragment");
hashBox.nextElementSibling.textContent=keepHash;
$("restore").textContent=undo;
const src=$("source"),out=$("output"),rows=$("rows");
src.placeholder=t[3];src.setAttribute("aria-label",t[3]);out.setAttribute("aria-label",t[10]);
const span=text=>{const el=document.createElement("span");el.textContent=text;return el};
const [addLabel,keyLabel,deleteLabel,missingKey]=({
 zh:["新增參數","參數名稱","刪除新增參數","請填寫參數名稱"],
 en:["Add parameter","Name","Delete new parameter","Enter a parameter name"],
 ja:["項目を追加","項目名","追加した項目を削除","項目名を入力してください"],
 ko:["매개변수 추가","이름","추가한 매개변수 삭제","매개변수 이름을 입력하세요"]
})[labels[lang]?lang:"en"];
const isTracking=key=>/^utm_|^(gclid|dclid|msclkid|fbclid)$/i.test(key);
const add=$("add");
add.textContent="＋ "+addLabel;
let parts=[],extras=[],base,fragment;
function clearExtras(){
 for(const item of extras)item.row.remove();
 extras=[];
}
add.onclick=()=>{
 const row=document.createElement("div"),remove=document.createElement("button");
 row.className="param extra";
 const [key,value]=[keyLabel,editLabel].map(label=>{
  const input=document.createElement("textarea");
  input.rows=1;input.spellcheck=false;input.autocomplete="off";input.placeholder=label;
  input.setAttribute("aria-label",label);row.append(input);return input;
 });
 remove.type="button";remove.textContent="×";remove.title=deleteLabel;remove.setAttribute("aria-label",deleteLabel);
 const item={row,key,value};
 remove.onclick=()=>{extras.splice(extras.indexOf(item),1);row.remove();refresh();add.focus()};
 row.append(remove);rows.append(row);extras.push(item);refresh();key.focus();
};
function refresh(){
 const kept=parts.filter(p=>p.check.checked);
 const encoded=p=>{
  if(p.input.value===p.initial)return p.raw;
  return p.raw.split("=",1)[0]+new URLSearchParams([["",p.input.value]]).toString();
 };
 const fields=kept.map(encoded);
 const emptyQuery=parts.length===1&&parts[0].raw===""&&fields[0]==="";
 if(emptyQuery&&extras.length)fields.pop();
 let missing=false;
 for(const {key,value} of extras){
  key.setAttribute("aria-invalid",String(!key.value));
  key.classList.toggle("track",isTracking(key.value));
  if(!key.value)missing=true;
  fields.push(new URLSearchParams([[key.value,value.value]]).toString());
 }
 const output=base+(fields.length?"?"+fields.join("&"):"")+(hashBox.checked?fragment:"");
 const error=missing?missingKey:fields.length>128?t[15]:new TextEncoder().encode(output).length>4095?tooLong:"";
 out.value=error?"":output;
 $("count").textContent=t[7]+" · "+fields.length+" / "+(parts.length+extras.length-(emptyQuery&&extras.length?1:0));
 add.disabled=fields.length>=128||extras.length>=128;
 $("clean").disabled=!kept.some(p=>p.tracking)&&!extras.some(p=>isTracking(p.key.value));
 $("restore").disabled=!extras.length&&kept.length===parts.length&&parts.every(p=>p.input.value===p.initial)&&hashBox.checked;
 $("copy").disabled=!!error;$("status").textContent=error||"";
}
const root=$("base"),toggle=$("toggleBase");
const [baseLabel,relativeLabel]=({
 zh:["基準網址","輸入相對或完整網址"],
 en:["Base URL","Enter a relative or absolute URL"],
 ja:["基準 URL","相対 URL または絶対 URL を入力"],
 ko:["기준 URL","상대 또는 절대 URL 입력"]
})[labels[lang]?lang:"en"];
toggle.textContent=baseLabel;
root.placeholder=baseLabel+" · https://example.org/docs/";
root.setAttribute("aria-label",baseLabel);
function baseMode(on){
 root.hidden=!on;toggle.setAttribute("aria-expanded",String(on));
 src.placeholder=on?relativeLabel:t[3];src.setAttribute("aria-label",src.placeholder);
}
function validText(text){
 return !!text&&!/[\s\\\x00-\x1f\x7f-\x9f]/u.test(text)&&new TextEncoder().encode(text).length<=4095;
}
function absolute(text){
 if(!validText(text)||!/^https?:\/\/[^/]/i.test(text))return null;
 try{
  const url=new URL(text);
  if(!url.username&&!url.password)return url;
 }catch{}
 return null;
}
function resolve(text){
 if(root.hidden||/^[a-z][a-z0-9+.-]*:/i.test(text))return text;
 if(!validText(text)||text.startsWith("///"))return "";
 try{
  const url=new URL(text,root.value);
  if(url.username||url.password)return "";
  const head=root.value.split("#",1)[0],query=head.indexOf("?");
  const inherited=text.startsWith("#")&&query>=0?head.slice(query):"";
  const start=text.search(/[?#]/);
  return url.origin+url.pathname+inherited+(start<0?"":text.slice(start));
 }catch{return ""}
}
function parse(){
 hashBox.checked=true;parts=[];extras=[];rows.replaceChildren();$("meta").replaceChildren();out.value="";
 $("params").hidden=$("details").hidden=$("copy").disabled=true;
 $("status").textContent="";src.removeAttribute("aria-invalid");root.removeAttribute("aria-invalid");
 if(!root.hidden&&!absolute(root.value)){
  if(root.value||src.value){root.setAttribute("aria-invalid","true");$("status").textContent=baseLabel+" · "+t[14]}
  return;
 }
 if(!src.value)return;
 const raw=resolve(src.value),url=absolute(raw);
 if(!url){
  src.setAttribute("aria-invalid","true");$("status").textContent=t[14];return;
 }
 const hash=raw.indexOf("#"),head=hash<0?raw:raw.slice(0,hash),q=head.indexOf("?");
 base=q<0?head:head.slice(0,q);fragment=raw.slice(head.length);
 const fields=q<0?[]:head.slice(q+1).split("&");
 if(fields.length>128){src.setAttribute("aria-invalid","true");$("status").textContent=t[15];return}
 for(const [i,v] of [url.origin,url.pathname,fragment.slice(1)].entries())$("meta").append(span(t[4+i]),span(v||"—"));
 $("fragmentRow").hidden=!fragment;
 $("details").hidden=false;$("params").hidden=false;
 for(const field of fields){
  const [key,value]=new URLSearchParams("?"+field).entries().next().value||["",""];
  const tracking=isTracking(key);
  const row=document.createElement("div"),check=document.createElement("input");
  row.className="param";check.type="checkbox";check.checked=true;check.id="param"+(parts.length+1);
  const name=document.createElement("label");name.htmlFor=check.id;
  name.textContent=key||"("+t[17]+")";if(tracking)name.className="track";
  const input=document.createElement("textarea");
  input.rows=1;input.spellcheck=false;input.autocomplete="off";input.value=value;
  input.placeholder="—";input.setAttribute("aria-label",editLabel+" "+(parts.length+1)+" · "+name.textContent);
  check.onchange=()=>{input.disabled=!check.checked;refresh()};
  row.append(check,name,input);rows.append(row);
  parts.push({raw:field,tracking,check,input,initial:input.value});
 }
 refresh();
}
toggle.onclick=()=>{baseMode(root.hidden);parse();(root.hidden?src:root).focus()};
root.oninput=src.oninput=parse;rows.oninput=refresh;hashBox.onchange=refresh;
$("clean").onclick=()=>{for(const p of parts)if(p.tracking){p.check.checked=false;p.input.disabled=true}
 extras=extras.filter(item=>{if(!isTracking(item.key.value))return true;item.row.remove();return false});
 refresh()};
$("restore").onclick=()=>{clearExtras();hashBox.checked=true;for(const p of parts){p.check.checked=true;p.input.disabled=false;p.input.value=p.initial}refresh()};
$("sample").onclick=()=>{baseMode(false);src.value="https://example.org/search?q=AgenticOS&lang=zh-TW&utm_source=mail&tag=UI&tag=CLI#results";parse()};
$("clear").onclick=()=>{root.value="";src.value="";parse();src.focus()};
$("copy").onclick=async()=>{
 const text=out.value,host=window.webkit?.messageHandlers?.documentEditor;
 if(!text)return;
 try{
  if(host){if(await host.postMessage("clip\n"+text)!=="OK")throw Error()}
  else await navigator.clipboard.writeText(text);
  if(text===out.value)$("status").textContent=t[12];
 }catch{if(text===out.value){out.select();$("status").textContent=t[13]}}
};
parse();
})();
