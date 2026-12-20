"use strict";
(()=>{
const $=id=>document.getElementById(id), words={
 zh:"表格比對|範例|交換|清空|比對|貼上含標題列的兩份表格，再勾選能唯一識別每一筆資料的欄位。|原表|新表|識別欄|全部異動|新增|刪除|修改|未變更|複製 JSON|上一頁|下一頁|異動|欄位|原值|新值|引號、欄數或欄名錯誤|欄名不一致|請選擇識別欄|識別值空白或重複|超過資料上限|已複製篩選結果|請複製下方已選取的內容|沒有符合的異動|列|編號|品項|數量|白板筆|筆記本|標籤紙|資料夾|長尾夾|空字串",
 en:"Table Compare|Example|Swap|Clear|Compare|Paste two tables with headers. Choose the columns that uniquely identify each row.|Before|After|Key columns|All changes|Added|Removed|Changed|Unchanged|Copy JSON|Previous|Next|Change|Field|Old value|New value|Check quotes, column count and headers|Headers differ|Choose key columns|Blank or duplicate key|Data limit exceeded|Filtered results copied|Copy the selection below|No matching changes|Row|ID|Item|Quantity|Marker|Notebook|Labels|Folder|Clips|Empty string",
 ja:"表の比較|例|入れ替え|クリア|比較|見出し付きの表を貼り付け、各行を一意に識別する列を選びます。|変更前|変更後|キー列|すべての差分|追加|削除|変更|変更なし|JSON をコピー|前へ|次へ|差分|列|元の値|新しい値|引用符、列数、見出しを確認してください|見出しが一致しません|キー列を選んでください|キーが空か重複しています|上限を超えました|コピーしました|下の選択部分をコピーしてください|該当する差分なし|行|番号|品名|数量|マーカー|ノート|ラベル|ファイル|クリップ|空文字",
 ko:"표 비교|예시|바꾸기|지우기|비교|머리글이 있는 두 표를 붙여 넣고 각 행을 식별하는 열을 선택하세요.|이전|이후|키 열|전체 변경|추가|삭제|수정|동일|JSON 복사|이전 페이지|다음 페이지|변경|열|이전 값|새 값|따옴표와 열 수 및 머리글을 확인하세요|머리글 불일치|키 열을 선택하세요|키가 비었거나 중복됨|데이터 한도 초과|복사됨|아래 선택 영역을 복사하세요|일치하는 변경 없음|행|번호|품목|수량|마커|노트|라벨|폴더|클립|빈 문자열"
};
const lang=navigator.language.split("-")[0],t=(words[lang]||words.en).split("|");
document.documentElement.lang=words[lang]?navigator.language:"en";
document.title=t[0];
for(const [i,id] of ["title","sample","swap","clear","run","help","old","new","keys"].entries()) $(id).textContent=t[i];
for(const [i,id] of ["copy","prev","next"].entries()) $(id).textContent=t[i+14];
const el=(tag,value)=>{const n=document.createElement(tag);n.textContent=value;return n;};
const sep=()=>$("format").value==="csv"?",":"\t";
const fail=msg=>{throw Error(msg);};
function parse(raw,label,headerOnly=false){
 const s=raw.replace(/^\uFEFF/,""),d=sep(),rows=[];
 let i=0,cells=0;
 while(i<s.length){
  const row=[],bad=()=>fail(label+" · "+t[29]+" "+(rows.length+1)+" · "+t[21]);
  do{
   let v="";
   if(s[i]==='"'){
    i++;
    for(;;){
     const j=s.indexOf('"',i);
     if(j<0)bad();
     v+=s.slice(i,j);i=j+1;
     if(s[i]!=='"')break;
     v+='"';i++;
    }
   }else{
    const start=i;
    while(i<s.length&&s[i]!==d&&s[i]!=="\n"&&s[i]!=="\r"){
     if(s[i]==='"')bad();
     i++;
    }
    v=s.slice(start,i);
   }
   row.push(v);
   if(++cells>32768||row.length>64)fail(t[25]);
   if(s[i]!==d)break;
   i++;
  }while(true);
  if(i<s.length&&s[i]!=="\r"&&s[i]!=="\n")bad();
  if(s[i]==="\r")i++;
  if(s[i]==="\n")i++;
  if(!rows.length){
   if(row.some(x=>!x.trim())||new Set(row).size!==row.length)bad();
   if(headerOnly)return row;
  }else if(rows[0].length!==row.length)bad();
  rows.push(row);
  if(rows.length>4097)fail(t[25]);
 }
 if(!rows.length)fail(label+" · "+t[21]);
 return rows;
}
const checked=(id="choices")=>Array.from($(id).querySelectorAll("input:checked"),n=>n.value);
const scopeWords={
 zh:["只比對指定欄位","選擇至少一個兩表共有的非識別欄","僅輸出識別欄與勾選欄位"],
 en:["Compare selected columns only","Select a shared non-key column","Only keys and checked columns are exported"],
 ja:["指定列のみ比較","両方にあるキー以外の列を選択してください","キーと選択した列のみ出力"],
 ko:["선택한 열만 비교","키를 제외한 공통 열을 선택하세요","키와 선택한 열만 내보냅니다"]
};
const scope=scopeWords[lang]||scopeWords.en;
$("customLabel").textContent=scope[0];
const precision=({
 zh:["數值容差","絕對差小於或等於容差時視為相同。留空比對原文，填 0 忽略數字格式。非數值仍比對原文。","原文","容差須為非負數，整數最多 20 位、小數最多 12 位"],
 ja:["数値の許容差","差の絶対値が許容差以内なら同じ値とします。空欄は文字列比較、0 は数値比較。数値以外は文字列で比較します。","文字列","許容差は非負、整数部20桁、小数部12桁まで"],
 ko:["숫자 허용 오차","절대 차이가 허용 오차 이내이면 같은 값입니다. 빈칸은 원문 비교, 0은 숫자 비교입니다. 숫자가 아니면 원문으로 비교합니다.","원문","음수는 허용되지 않습니다. 정수 20자리, 소수 12자리까지 입력하세요."]
})[lang]||["Numeric tolerance","Absolute differences within the limit count as equal. Leave blank for text, enter 0 for numeric equality. Non-numbers use exact text.","Exact text","Use a non-negative decimal with up to 20 integer and 12 fractional digits"];
$("numericLabel").textContent=precision[0];
const limits=()=>Array.from($("limits").querySelectorAll("input"),n=>[n.dataset.column,n.value]);
function rules(){
 const box=$("limits");
 box.hidden=!$("numeric").checked;
 if(box.hidden){box.replaceChildren($("limitHelp"));return}
 const previous=new Map(limits()),keys=checked();
 const names=$("custom").checked?checked("fields"):headers.filter(h=>!keys.includes(h));
 $("limitHelp").textContent=names.length?precision[1]:scope[1];
 box.replaceChildren($("limitHelp"),...names.map(name=>{
  const label=el("label",name),input=document.createElement("input");
  input.dataset.column=name;input.value=previous.get(name)??"";
  input.inputMode="decimal";input.placeholder=precision[2];
  label.append(input);return label;
 }));
}
// 固定放大 10 的 12 次方，避免浮點運算在容差邊界捨入。
function amount(text,signed=true){
 if(!/^[+-]?[0-9]{1,20}(?:[.][0-9]{1,12})?$/.test(text)||(!signed&&/^[+-]/.test(text)))return null;
 const [whole,frac=""]=text.split(".");
 return BigInt(whole+frac.padEnd(12,"0"));
}
function fields(){
 refreshFields();
 rules();
}
function refreshFields(){
 const box=$("fields"),active=$("custom").checked;
 box.hidden=$("scopeHint").hidden=!active;
 if(!active){box.replaceChildren();return}
 let names=[];
 try{names=parse($("after").value,t[7],true)}catch{}
 const keys=checked(), selected=checked("fields");
 box.replaceChildren(...headers.filter(h=>!keys.includes(h)&&names.includes(h)).map(name=>{
  const label=el("label",""),input=document.createElement("input");
  input.type="checkbox";input.value=name;input.checked=selected.includes(name);
  label.append(input,name);return label;
 }));
 $("scopeHint").textContent=box.childElementCount?scope[2]:scope[1];
}
const byField=({zh:"各欄修改筆數",en:"Changes by column",ja:"列ごとの変更件数",ko:"열별 수정 건수"})[lang]||"Changes by column";
$("fieldTitle").textContent=byField;
let report,filter,page,visible,focus,headers=[];
function reset(){
 $("results").hidden=$("out").hidden=true;
 $("body").replaceChildren();$("out").value=$("notice").textContent="";
 $("breakdown").replaceChildren();
 report=visible=focus=null;
}
function choices(){
 let cols=[];
 try{cols=parse($("before").value,t[6],true);}catch{}
 if(JSON.stringify(cols)===JSON.stringify(headers)){fields();return}
 const chosen=checked().filter(x=>cols.includes(x));
 headers=cols;
 $("choices").replaceChildren(...cols.map((name,i)=>{
  const label=el("label",""),input=document.createElement("input");
  input.type="checkbox";input.value=name;
  input.checked=chosen.length?chosen.includes(name):i===0;
  label.append(input,name);return label;
 }));
 fields();
}
function compare(){
 const before=$("before").value,after=$("after").value,keys=checked();
 if(!keys.length)fail(t[23]);
 const request={before,after,keys,format:$("format").value};
 if($("custom").checked){
  request.compare_columns=checked("fields");
  if(!request.compare_columns.length)fail(scope[1]);
 }
 const thresholds=new Map();
 const entries=limits().filter(([,v])=>v!=="");
 for(const [name,raw] of entries){
  const value=amount(raw,false);
  if(value===null)fail(name+" · "+precision[3]);
  thresholds.set(name,value);
 }
 if(entries.length)request.tolerances=Object.fromEntries(entries);
 if(new TextEncoder().encode(JSON.stringify(request)).length>65536)fail(t[25]);
 const a=parse(before,t[6]),b=parse(after,t[7]),all=a.shift(),names=b.shift();
 const selected=request.compare_columns;
 const columns=selected?all.filter(h=>keys.includes(h)||selected.includes(h)):all;
 const original=selected?columns.map(h=>all.indexOf(h)):null;
 const order=columns.map(h=>names.indexOf(h));
 if((!selected&&names.length!==columns.length)||order.includes(-1))fail(t[22]);
 const ids=keys.map(h=>columns.indexOf(h));
 function index(rows,label,indices){
  const map=new Map();
  rows.forEach((raw,i)=>{
   const row=indices?indices.map(j=>raw[j]):raw;
   const key=ids.map(j=>row[j]),k=JSON.stringify(key);
   if(key.some(v=>!v.trim())||map.has(k))fail(label+" · "+t[29]+" "+(i+2)+" · "+t[24]);
   map.set(k,{key,row});
  });
  return map;
 }
 const left=index(a,t[6],original),right=index(b,t[7],order);
 const changed_counts=columns.map(()=>0);
 const changes=[],summary={added:0,removed:0,changed:0,unchanged:0};
 function add(kind,key,fields,before,after){
  summary[kind]++;
  changes.push({kind,key,fields,before,after});
 }
 for(const [id,{key,row}] of left){
  const other=right.get(id);
  if(!other)add("removed",key,[],row,null);
  else{
   const fields=columns.filter((_,j)=>{
    if(row[j]===other.row[j])return false;
    const limit=thresholds.get(columns[j]);
    if(limit!==undefined){
     const x=amount(row[j]),y=amount(other.row[j]);
     if(x!==null&&y!==null&&(x>=y?x-y:y-x)<=limit)return false;
    }
    changed_counts[j]++;
    return true;
   });
   if(fields.length)add("changed",key,fields,row,other.row);
   else summary.unchanged++;
  }
 }
 for(const [id,{key,row}] of right)if(!left.has(id))add("added",key,[],null,row);
 return {columns,keys,summary,changed_counts,changes,tolerances:request.tolerances};
}
const labels={all:t[9],added:t[10],removed:t[11],changed:t[12]},perPage=20;
function draw(){
 const first=page*perPage,rows=visible.slice(first,first+perPage),frag=document.createDocumentFragment();
 for(const item of rows){
  const tr=el("tr",""),kind=el("td",""),tag=el("span",labels[item.kind]);
  tag.className="tag "+item.kind;kind.append(tag);
  tr.className="entry";
  const key=el("td",item.key.join(" · "));
  key.dataset.label=report.keys.join(" · ");
  tr.append(kind,key);
  const fields=item.kind==="changed"?item.fields:report.columns.filter(c=>!report.keys.includes(c));
  if(!fields.length)fields.push(null);
  for(const cell of tr.cells)cell.rowSpan=fields.length;
  fields.forEach((field,i)=>{
   const line=i?el("tr",""):tr,j=report.columns.indexOf(field);
   const name=el("td",field??"—");
   if(focus!==null&&field===focus)name.className="highlight";
   line.append(name);
   for(const row of [item.before,item.after]){
    const value=row&&j>=0?row[j]:null;
    const v=el("td",value===null?"—":value||"("+t[38]+")");
    if(!value)v.className="muted";
    line.append(v);
   }
   frag.append(line);
  });
 }
 $("body").replaceChildren(frag);
 document.querySelector(".scroll").scrollTop=0;
 $("count").textContent=rows.length?(first+1)+"–"+(first+rows.length)+" / "+visible.length:t[28];
 $("prev").disabled=!first;
 $("next").disabled=first+rows.length>=visible.length;
 $("copy").disabled=!rows.length;
}
function breakdown(){
 const box=$("breakdown");
 $("byField").hidden=!report.summary.changed;
 const ranked=report.columns.map((name,i)=>({name,count:report.changed_counts[i]}))
  .filter(f=>f.count).sort((a,b)=>b.count-a.count);
 for(const {name,count} of ranked){
  const button=el("button","");
  button.append(el("span",name),el("b",count));
  button.title=name;
  button.style.setProperty("--share",100*count/report.summary.changed+"%");
  button.onclick=()=>select("changed",focus===name?null:name);
  box.append(button);
 }
}
function select(kind,name=null){
 focus=name;
 for(const button of $("breakdown").children)
  button.setAttribute("aria-pressed",String(button.title===focus));
 filter=kind;page=0;
 visible=kind==="all"?report.changes:report.changes.filter(r=>r.kind===kind&&(name===null||r.fields.includes(name)));
 $("out").hidden=true;$("notice").textContent="";
 for(const btn of document.querySelectorAll("[data-filter]")){
  const k=btn.dataset.filter;
  btn.textContent=labels[k]+" "+(k==="all"?report.changes.length:report.summary[k]);
  btn.setAttribute("aria-pressed",String(k===kind));
 }
 $("same").textContent=t[13]+" "+report.summary.unchanged;
 draw();
}
function run(){
 reset();choices();
 try{
  if(!headers.length)fail(t[6]+" · "+t[21]);
  report=compare();
  $("head").replaceChildren(...[t[17],report.keys.join(" · "),t[18],t[19],t[20]].map(h=>el("th",h)));
  breakdown();select("all");$("results").hidden=false;
 }catch(error){$("notice").className="bad";$("notice").textContent=error.message;}
}
for(const btn of document.querySelectorAll("[data-filter]"))btn.onclick=()=>select(btn.dataset.filter);
$("prev").onclick=()=>{page--;draw();};
$("next").onclick=()=>{page++;draw();};
$("copy").onclick=async()=>{
 const active=visible;
 $("notice").className="";
 // 欄名會在每筆變更中重複，先限制匯出大小，避免大量配置。
 let bytes=0;
 const encoder=new TextEncoder();
 for(const item of visible){
  bytes+=encoder.encode(JSON.stringify(item)).length+1;
  if(bytes>1024*1024){$("notice").textContent=t[25];return;}
 }
 const data=JSON.stringify({...report,filter,changed_column:focus,changes:visible});
 try{
  const host=window.webkit?.messageHandlers?.documentEditor;
  if(host){
   if(await host.postMessage("clip\n"+data)!=="OK")throw Error();
  }else await navigator.clipboard.writeText(data);
  if(visible===active)$("notice").textContent=t[26];
 }catch{
  if(visible!==active)return;
  $("out").value=data;$("out").hidden=false;$("out").select();$("notice").textContent=t[27];
 }
};
$("run").onclick=run;
$("before").oninput=()=>{reset();choices();};
$("after").oninput=$("choices").onchange=$("custom").onchange=()=>{reset();fields();};
$("fields").onchange=$("numeric").onchange=()=>{reset();rules();};
$("limits").oninput=reset;
$("format").onchange=()=>{reset();choices();};
$("swap").onclick=()=>{
 [$("before").value,$("after").value]=[$("after").value,$("before").value];run();
};
$("clear").onclick=()=>{reset();$("numeric").checked=$("custom").checked=false;$("before").value=$("after").value="";choices();$("before").focus();};
$("sample").onclick=()=>{
 reset();$("numeric").checked=$("custom").checked=false;headers=[];$("choices").replaceChildren();
 const header=t.slice(30,33),a=["01",t[33],12],b=["02",t[34],20],c=["03",t[35],10],d=["04",t[36],9];
 const encode=rows=>rows.map(r=>r.join(sep())).join("\n");
 $("before").value=encode([header,a,b,c,d]);
 $("after").value=encode([header,["01",t[33],18],b,["04",t[36],7],["05",t[37],15]]);
 run();
};
$("sample").click();
})();
