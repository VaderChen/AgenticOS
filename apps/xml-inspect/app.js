"use strict";
(()=>{
const $=id=>document.getElementById(id), source=$("source"), query=$("query"), mode=$("mode");
const labels={
zh:"XML 檢視器|範例|清除|貼上 XML，或開啟範例|搜尋名稱、屬性或文字|展開全部|收合全部|複製路徑|選取內容|屬性|文字|複製|離線處理，最多 32 KiB。不接受 DTD。|元素|屬性|深度|符合|請檢查 XML 格式|結構或大小超出限制|不支援 DTD|已複製|請手動複製|找不到符合的元素|元素路徑|名稱空間|更多",
en:"XML Inspector|Example|Clear|Paste XML or load an example|Search names, attributes or text|Expand all|Collapse all|Copy path|Selection|Attributes|Text|Copy|Offline · 32 KiB limit · No DTD|Elements|Attributes|Depth|Matches|Check the XML syntax|Size or structure limit exceeded|DTD is unsupported|Copied|Copy manually|No matching elements|Element path|Namespace|More",
ja:"XML インスペクター|サンプル|消去|XML を貼り付けるかサンプルを開く|名前、属性、テキストを検索|すべて展開|すべて折りたたむ|パスをコピー|選択内容|属性|テキスト|コピー|オフライン処理・最大 32 KiB・DTD 非対応|要素|属性|深さ|一致|XML の形式を確認してください|サイズまたは構造が上限を超えました|DTD 非対応|コピーしました|手動でコピー|該当する要素がありません|要素パス|名前空間|もっと見る",
ko:"XML 검사기|예제|지우기|XML을 붙여넣거나 예제 열기|이름, 속성 또는 텍스트 검색|모두 펼치기|모두 접기|경로 복사|선택 항목|속성|텍스트|복사|오프라인 처리 · 최대 32 KiB · DTD 미지원|요소|속성|깊이|일치|XML 형식을 확인하세요|크기 또는 구조 제한 초과|DTD 미지원|복사됨|직접 복사하세요|일치하는 요소가 없습니다|요소 경로|네임스페이스|더 보기"
};
const lang=navigator.language.split("-")[0], t=(labels[lang]||labels.en).split("|");
document.documentElement.lang=lang==="zh"?"zh-TW":labels[lang]?lang:"en";
document.title=t[0];
for(const [id,k] of Object.entries({title:0,sample:1,clear:2,expand:5,collapse:6,copyPath:7,detail:8,copy:11,note:12}))$(id).textContent=t[k];
source.placeholder=t[3];query.placeholder=t[4];mode.options[0].text=t[9];mode.options[1].text=t[10];
for(const [id,k] of Object.entries({query:4,path:23,mode:8,result:8}))$(id).setAttribute("aria-label",t[k]);
const size=s=>new TextEncoder().encode(s).length;
let nodes=[],selected=null,collapsed=new Set(),maximum=128,version=0;
function status(s="",error=false){$("status").textContent=s;$("status").classList.toggle("error",error)}
function build(el,parent,index,depth,stats){
 const path=(parent?.path||"")+"/"+el.nodeName+"["+index+"]";
 const attrs=Array.from(el.attributes).filter(a=>a.namespaceURI!=="http://www.w3.org/2000/xmlns/")
   .map(a=>({name:a.name,namespace:a.namespaceURI,value:a.value}));
 stats.a+=attrs.length;stats.d=Math.max(depth,stats.d);
 if(depth>48||nodes.length>=2048||stats.a>4096||size(path)>2048||size(el.namespaceURI||"")>512||attrs.some(a=>size(a.namespace||"")>512))throw 18;
 const data={name:el.nodeName,namespace:el.namespaceURI,attributes:attrs,children:[]};
 const item={path,depth,data,el,parent,count:0};
 nodes.push(item);
 const counts=new Map();let text="",direct="";
 function flush(){if(text){data.children.push(text);direct+=text;text=""}}
 for(const child of el.childNodes){
  if(child.nodeType===3||child.nodeType===4)text+=child.nodeValue;
  if(child.nodeType!==1)continue;
  flush();item.count++;
  const n=(counts.get(child.nodeName)||0)+1;counts.set(child.nodeName,n);
  data.children.push(build(child,item,n,depth+1,stats).data);
 }
 flush();
 item.preview=Array.from(direct.trim()).slice(0,96).join("");
 item.fields=[data.name,direct,...attrs.flatMap(a=>[a.name,a.value])].map(x=>x.toLowerCase());
 return item;
}
// WebKit 的 XMLSerializer 可能重複輸出前綴宣告。直接沿用解析過的限定名稱。
function fragment(item){
 const inherited=new Map();
 for(let ancestor=item.parent;ancestor;ancestor=ancestor.parent){
  for(const a of ancestor.el.attributes){
   if(a.namespaceURI==="http://www.w3.org/2000/xmlns/"&&!item.el.hasAttribute(a.name)&&!inherited.has(a.name))
    inherited.set(a.name,a.value);
  }
 }
 const escape=s=>s.replaceAll("&","&amp;").replaceAll("<","&lt;").replaceAll(">","&gt;").replaceAll("\r","&#13;");
 const attr=(key,value)=>" "+key+'="'+escape(value).replaceAll('"',"&quot;").replaceAll("\n","&#10;").replaceAll("\t","&#9;")+'"';
 function write(n){
  if(n.nodeType===3)return escape(n.data);
  if(n.nodeType===4)return "<![CDATA["+n.data+"]]>";
  if(n.nodeType===8)return "<!--"+n.data+"-->";
  if(n.nodeType===7)return "<?"+n.target+(n.data?" "+n.data:"")+"?>";
  let out="<"+n.nodeName;
  if(n===item.el)for(const [k,v] of inherited)out+=attr(k,v);
  for(const a of n.attributes)out+=attr(a.name,a.value);
  if(!n.firstChild)return out+"/>";
  return out+">"+Array.from(n.childNodes,write).join("")+"</"+n.nodeName+">";
 }
 return write(item.el);
}
function show(item){
 version++;selected=item;status();
 $("path").value=item?.path||"";
 let text="";
 if(item){
  const data=item.data;
  if(mode.value==="text")text=item.el.textContent;
  else if(mode.value==="attrs")text=[data.name,...(data.namespace?[t[24]+"  "+data.namespace]:[]),...data.attributes.map(a=>a.name+" = "+JSON.stringify(a.value)+(a.namespace?"  ("+a.namespace+")":""))].join("\n");
  else if(mode.value==="xml")text=fragment(item);
  else text=JSON.stringify(data,null,2);
 }
 $("result").value=text;$("copy").disabled=!text;$("copyPath").disabled=mode.disabled=!item;
}
function render(reset=false){
 const tree=$("tree"), q=query.value.toLowerCase(), pos=reset?0:tree.scrollTop;
 if(reset)maximum=128;
 const list=[];let hidden=Infinity;
 for(const n of nodes){
  if(q){if(!n.fields.some(s=>s.includes(q)))continue}
  else{if(n.depth>hidden)continue;hidden=collapsed.has(n)?n.depth:Infinity}
  list.push(n);
 }
 if(reset||!list.includes(selected))show(list[0]||null);
 tree.replaceChildren();
 for(const n of list.slice(0,maximum)){
  const row=document.createElement("div");row.className="entry";row.classList.toggle("active",n===selected);
  row.style.setProperty("--indent",Math.min(n.depth-1,8)*13+"px");
  const arrow=document.createElement("button");arrow.className="arrow";
  if(n.count&&!q){
   arrow.textContent=collapsed.has(n)?"▸":"▾";arrow.setAttribute("aria-expanded",String(!collapsed.has(n)));
   arrow.setAttribute("aria-label",n.path);
   arrow.onclick=()=>{if(collapsed.has(n))collapsed.delete(n);else collapsed.add(n);render()};
  }else{arrow.disabled=true;arrow.textContent="·"}
  const button=document.createElement("button");button.className="item";button.title=n.path;
  button.textContent=n.data.name;button.setAttribute("aria-pressed",String(n===selected));
  const desc=document.createElement("span");desc.textContent=n.preview|| (n.count?"× "+n.count:"");button.append(desc);
  button.onclick=()=>{
   tree.querySelector(".active .item")?.setAttribute("aria-pressed","false");
   tree.querySelector(".active")?.classList.remove("active");
   button.setAttribute("aria-pressed","true");row.classList.add("active");show(n);
  };
  row.append(arrow,button);tree.append(row);
 }
 if(list.length>maximum){
  const more=document.createElement("button");more.id="more";more.textContent=t[25];more.onclick=()=>{maximum+=128;render()};tree.append(more);
 }
 $("matches").textContent=q?(list.length?t[16]+" "+list.length:t[22]):"";
 $("expand").disabled=$("collapse").disabled=!nodes.length||!!q;
 tree.scrollTop=pos;
}
function parse(){
 nodes=[];collapsed.clear();query.value="";$("stat").textContent="";
 const xml=source.value, bytes=size(xml);
 $("bytes").textContent=bytes+" / 32768 B";source.removeAttribute("aria-invalid");
 try{
  if(bytes>32768)throw 18;
  if(xml.trim()){
   // 在交給 XML 解析器前排除 DTD，忽略註解、處理指令與 CDATA 內的字面文字。
   if(/<!DOCTYPE/.test(xml.replace(/<!--[\s\S]*?-->|<!\[CDATA\[[\s\S]*?\]\]>|<\?[\s\S]*?\?>/g,"")))throw 19;
   const doc=new DOMParser().parseFromString(xml,"application/xml");
   const root=doc.documentElement;
   if(!root||doc.doctype||doc.getElementsByTagNameNS("http://www.mozilla.org/newlayout/xml/parsererror.xml","parsererror").length||
      doc.getElementsByTagNameNS("http://www.w3.org/1999/xhtml","parsererror").length)throw 17;
   const stats={a:0,d:0};build(root,null,1,1,stats);
   $("stat").textContent=t[13]+" "+nodes.length+"   ·   "+t[14]+" "+stats.a+"   ·   "+t[15]+" "+stats.d;
  }
  render(true);
 }catch(e){nodes=[];render(true);source.setAttribute("aria-invalid","true");status(t[typeof e==="number"?e:17],true)}
}
async function copy(field){
 const text=field.value,id=version;
 if(!text)return;
 try{
  await navigator.clipboard.writeText(text);
  if(id===version)status(t[20]);
 }catch{if(id===version){field.select();status(t[21])}}
}
$("copy").onclick=()=>copy($("result"));$("copyPath").onclick=()=>copy($("path"));
$("expand").onclick=()=>{collapsed.clear();render(true)};
$("collapse").onclick=()=>{collapsed=new Set(nodes.filter(n=>n.count));render(true)};
$("sample").onclick=()=>{source.value='<catalog xmlns:p="urn:products">\n  <p:item id="A01">\n    <name>Notebook</name>\n    <price currency="TWD">125</price>\n  </p:item>\n  <p:item id="B02">\n    <name>Pen &amp; Ink</name>\n    <price currency="TWD">80</price>\n  </p:item>\n</catalog>';parse()};
$("clear").onclick=()=>{source.value="";parse();source.focus()};
source.oninput=parse;query.oninput=()=>render(true);mode.onchange=()=>show(selected);
document.addEventListener("keydown",e=>{if((e.ctrlKey||e.metaKey)&&e.key.toLowerCase()==="f"){e.preventDefault();query.focus();query.select()}});
parse();
})();
