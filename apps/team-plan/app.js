"use strict";
(() => {
const $=id=>document.getElementById(id);
const host=window.webkit?.messageHandlers?.documentEditor;
const lang=navigator.language.split("-")[0];
const words={
 zh:[
 "活動分組|另存名單|複製分組|匯出 TSV|參加名單|＋ 新增|貼上試算表或名單 JSON|每行輸入姓名、類別（選填）及 in 或 out（選填），用 Tab 分隔，不含標題。|檢查並取代|到|姓名|類別|分組方式|指定組數|人數上限|洗牌編號（0 依序）|分散同類成員|重新洗牌|開始分組|找不到相符的組別",
 "組數|每組上限|出席|缺席|第 # 組|人|複製|移除|搜尋姓名或類別|組|每組|原行號|組別|範例可修改，取消勾選即可標記缺席。|名單已修改，請重新分組。|分組中…|分組完成。|請檢查名單與分組設定。|組數不能多於出席人數。|請至少勾選一人。|最多 256 人，姓名及類別各限 64 字。|請從 AgenticOS 執行。|已複製|剪貼簿上限為 16 KiB，請改用匯出。|已儲存|請檢查目的地，可能已寫入。|操作失敗，請重試。|第 # 行|請輸入姓名|完成檢查前會保留原名單。|輸入上限為 64 KiB。",
 "宜庭|冠宇|子晴|柏翰|小安|明哲|婉真|嘉豪|佳琪|阿杰|宇欣|立文|設計|研發|行銷"],
 en:[
 "Team Builder|Save roster|Copy teams|Export TSV|Roster|＋ Add|Paste a spreadsheet or roster JSON|One name per line, optionally followed by a category and in or out. Use tabs and omit headers.|Check and replace|In|Name|Category|Method|Team count|Capacity|Seed (0 for order)|Spread categories evenly|Shuffle|Build teams|No matching teams",
 "Teams|Max per team|Present|Absent|Team #|members|Copy|Remove|Find a name or category|teams|per team|Source row|Team|Edit the example or uncheck a name to mark an absence.|Roster changed. Build teams again.|Assigning…|Teams ready.|Check the roster and settings.|Team count exceeds attendance.|Select at least one person.|Up to 256 people and 64 characters per name or category.|Open in AgenticOS.|Copied|Clipboard limit is 16 KiB. Export instead.|Saved|Check the destination. The file may have been written.|Operation failed. Try again.|Row #|Enter a name|The previous roster stays until validation succeeds.|Input limit is 64 KiB.",
 "Alex|Sam|Libby|Devin|Mia|Taylor|Drew|Casey|Jo|Pat|June|Kim|Design|Engineering|Marketing"],
 ja:[
 "グループ分け|名簿を保存|結果をコピー|TSV 書き出し|参加者|＋ 追加|表または名簿 JSON を貼り付け|各行に氏名、任意の分類、任意の in または out をタブ区切りで入力します。見出しは不要です。|確認して置換|出|氏名|分類|分け方|組数を指定|定員を指定|シード（0 は順番）|分類ごとに均等に配分|シャッフル|組分け|該当する組はありません",
 "組数|各組の上限|出席|欠席|# 組|人|コピー|削除|氏名や分類を検索|組|各組|元の行|組|例を編集できます。欠席者のチェックを外してください。|変更後に再度組分けしてください。|処理中…|組分けが完了しました。|名簿と設定を確認してください。|組数が出席人数を超えています。|参加者を選択してください。|最大 256 人、氏名と分類は各 64 文字までです。|AgenticOS で開いてください。|コピーしました|16 KiB を超えました。書き出してください。|保存しました|保存先を確認してください。書き込み済みの可能性があります。|操作できませんでした。|# 行目|氏名を入力してください|確認が完了するまで元の名簿を保持します。|入力は 64 KiB までです。",
 "佐藤|田中|林|小林|加藤|阿部|山本|高橋|青木|伊藤|中村|松本|企画|開発|営業"],
 ko:[
 "팀 나누기|명단 저장|팀 복사|TSV 내보내기|참가 명단|＋ 추가|표 또는 명단 JSON 붙여넣기|한 줄에 이름과 선택 항목인 분류 및 in 또는 out을 탭으로 구분하세요. 제목 행은 제외하세요.|확인 후 교체|출석|이름|분류|배정 방식|팀 수 지정|정원 지정|시드 (0은 순서대로)|같은 분류 고르게 배정|다시 섞기|팀 나누기|일치하는 팀이 없습니다",
 "팀 수|팀별 정원|참석|결석|#팀|명|복사|삭제|이름 또는 분류 찾기|팀|팀별|원래 행|팀|예시를 수정하거나 결석자의 체크를 해제하세요.|변경되었습니다. 팀을 다시 나누세요.|배정 중…|팀 배정 완료|명단과 설정을 확인하세요.|팀 수가 참석 인원보다 많습니다.|참석자를 한 명 이상 선택하세요.|최대 256명, 이름과 분류는 각각 64자 이내입니다.|AgenticOS에서 여세요.|복사됨|16 KiB를 초과했습니다. 내보내기를 이용하세요.|저장됨|파일이 저장되었을 수 있습니다. 경로를 확인하세요.|실패했습니다. 다시 시도하세요.|#행|이름을 입력하세요|확인이 끝날 때까지 기존 명단을 유지합니다.|입력은 64 KiB로 제한됩니다.",
 "지민|민수|하늘|서연|준호|다은|현우|소연|지수|민재|지우|예준|디자인|개발|영업"]
};
const [labels,t,sample]=(words[lang]||words.en).map(v=>v.split("|"));
document.documentElement.lang=lang==="zh"?"zh-Hant":words[lang]?lang:"en";
document.title=labels[0];
"title save copy export rosterTitle add importTitle hint replace attend name tag method byTeam bySize seedLabel spreadLabel shuffle run empty"
 .split(" ").forEach((id,i)=>$(id).textContent=labels[i]);
$("search").placeholder=t[8];$("search").setAttribute("aria-label",t[8]);
const bytes=s=>new TextEncoder().encode(s).length;
let revision=0, current=null;
function node(parent,tag,text){
 const el=document.createElement(tag);
 if(text!==undefined)el.textContent=text;
 parent.append(el);return el;
}
function status(text,error=false){
 $("status").textContent=text;$("status").classList.toggle("bad",error);
}
function lineLabel(number){return t[27].replace("#",number)}
function member(parent,[name,tag="",attendance]){
 const row=node(parent,"div");row.className="editor";node(row,"small");
 const box=node(row,"input");box.type="checkbox";box.checked=attendance!=="out";
 for(const value of [name,tag]){
  const input=node(row,"input");input.type="text";input.value=value;
  input.autocomplete="off";input.spellcheck=false;
 }
 const del=node(row,"button","×");del.type="button";del.className="remove";
 del.onclick=()=>{
  const next=row.nextElementSibling||row.previousElementSibling;
  row.remove();renumber();dirty();
  (next?.querySelector("input[type=text]")||$("add")).focus();
 };
 return row;
}
function renumber(){
 Array.from($("roster").children).forEach((row,i)=>{
  row.firstElementChild.textContent=i+1;
  [t[2],labels[10],labels[11],t[7]].forEach((text,k)=>row.children[k+1].setAttribute("aria-label",lineLabel(i+1)+" "+text));
 });
 $("add").disabled=$("roster").childElementCount>=256;
}
function count(){
 const n=$("roster").querySelectorAll(":checked").length;
 $("attendance").textContent=t[2]+" "+n+"　·　"+t[3]+" "+($("roster").childElementCount-n);
 $("sizeLabel").textContent=t[$("mode").value==="teams"?0:1];
}
function locked(busy){
 for(const id of ["run","shuffle","replace"])$(id).disabled=busy;
 for(const id of ["save","copy","export"])$(id).disabled=busy||!current;
 $("plan").setAttribute("aria-busy",String(busy));
}
function dirty(){
 ++revision;current=null;locked(false);count();$("result").hidden=true;
 $("teams").replaceChildren();status(t[14]);
}
$("plan").oninput=$("roster").oninput=dirty;
$("roster").onchange=e=>{if(e.target.type==="checkbox")calculate()};
$("add").onclick=()=>{
 const row=member($("roster"),[""]);renumber();dirty();
 row.querySelector("input[type=text]").focus();
};
$("paste").oninput=()=>{++revision;locked(false);status(t[29])};
function settings(){
 return {mode:$("mode").value,size:$("size").valueAsNumber,seed:$("seed").valueAsNumber,spread:$("spread").checked};
}
function parse(raw){
 if(bytes(raw)>65536)throw new RangeError(t[30]);
 let input=settings(),text=raw;
 if(raw.trimStart().startsWith("{")){
  try{input=JSON.parse(raw)}catch{throw new RangeError(t[17])}
  if(typeof input.rows!=="string"||Object.keys(input).some(k=>!["rows","size","mode","seed","spread"].includes(k)))throw new RangeError(t[17]);
  input={mode:"teams",seed:0,spread:true,...input};text=input.rows;
 }
 const rows=text.split(/\r?\n/).filter(s=>s.trim()).map(line=>line.split("\t").map(s=>s.trim()));
 return {input,rows};
}
function read(){
 const rows=Array.from($("roster").children,row=>{
  const [box,name,tag]=row.querySelectorAll("input");
  return [name.value.trim(),tag.value.trim(),box.checked?"in":"out"];
 });
 return {input:settings(),rows};
}
function prepare({input,rows}){
 if(rows.length>256)throw new RangeError(t[20]);
 let active=0;
 input.rows=rows.map(([name,tag="",state="",...rest],i)=>{
  const prefix=lineLabel(i+1)+" · ";
  if(!name)throw new RangeError(prefix+t[28]);
  if([...name].length>64||[...tag].length>64)throw new RangeError(prefix+t[20]);
  if(rest.length||/[\p{Cc}\u2028\u2029]/u.test(name+tag)||!["","in","out"].includes(state))throw new RangeError(prefix+t[17]);
  if(state!=="out")active++;
  return [name,tag,state||"in"].join("\t");
 }).join("\n");
 if(!active)throw new RangeError(t[19]);
 if(input.mode==="teams"&&input.size>active)throw new RangeError(t[18]);
 if(!Number.isInteger(input.size)||!Number.isInteger(input.seed)||typeof input.spread!=="boolean"||
    !["teams","capacity"].includes(input.mode))throw new RangeError(t[17]);
 return {input,rows};
}
function install({input,rows}){
 const frag=document.createDocumentFragment();
 rows.forEach(row=>member(frag,row));$("roster").replaceChildren(frag);
 $("mode").value=input.mode;$("size").value=input.size;$("seed").value=input.seed;$("spread").checked=input.spread;
 renumber();count();$("roster").scrollTop=0;
}
async function calculate(source="edit"){
 const id=++revision;
 locked(true);status(t[15]);
 try{
  const data=prepare(source==="import"?parse($("paste").value):read());
  const items=[];
  let page;
  do{
   const request=JSON.stringify({...data.input,offset:items.length,limit:50});
   if(bytes(request)>65536)throw new RangeError(t[30]);
   const params={name:"team_plan",arguments:{request}};
   const result=JSON.parse(await host.postMessage("analysis\n"+JSON.stringify({jsonrpc:"2.0",id,method:"tools/call",params})));
   if(id!==revision)return;
   if(result.id!==id||result.result?.isError)throw new RangeError(t[17]);
   page=result.result.structuredContent;
   if(page.groups!==data.rows.length||page.offset!==items.length||!page.items.length)throw Error();
   items.push(...page.items);
   if(items.length>page.groups||page.next_offset!==null&&page.next_offset!==items.length)throw Error();
  }while(page.next_offset!==null);
  if(items.length!==page.groups)throw Error();
  if(source==="import"){
   install(data);$("paste").value="";$("importer").open=false;
  }
  current={...page,items,request:data.input};
  $("search").value="";$("result").hidden=false;
  const range=page.smallest===page.largest?page.largest:page.smallest+"–"+page.largest;
  const perTeam=words[lang]&&lang!=="en"?t[10]+" "+range+" "+t[5]:range+" "+t[10];
  $("summary").textContent=page.included+" "+t[5]+"　·　"+page.teams+" "+t[9]+"　·　"+perTeam;
  render();
  status(source==="example"?t[13]:t[16]);
 }catch(error){
  if(id!==revision)return;
  status(error instanceof RangeError?error.message:host?t[26]:t[21],true);
  if(source==="import")$("paste").focus();
 }finally{
  if(id===revision){
   locked(false);
   if(source==="import"&&!$("importer").open)$("run").focus();
  }
 }
}
function render(){
 if(!current)return;
 const q=$("search").value.trim().toLocaleLowerCase();
 const groups=new Map();
 for(const p of current.items){
  if(!groups.has(p.team))groups.set(p.team,[]);
  groups.get(p.team).push(p);
 }
 const frag=document.createDocumentFragment();
 for(const [team,members] of groups){
  const matches=m=>[m.name,m.tag].some(s=>s.toLocaleLowerCase().includes(q));
  if(q&&!members.some(matches))continue;
  const card=node(frag,"article");
  card.style.setProperty("--tone",team?["#268372","#417bbe","#9364b4","#be7834"][(team-1)%4]:"var(--dim)");
  const bar=node(card,"div");bar.className="row";
  const title=team?t[4].replace("#",team):t[3];
  node(bar,"h3",title);
  node(bar,"small",members.length+" "+t[5]);
  const copy=node(bar,"button",t[6]);copy.type="button";copy.setAttribute("aria-label",t[6]+" "+title);
  copy.onclick=()=>send("clip",members);
  const list=node(card,"ul");
  for(const m of members){
   const li=node(list,"li");node(li,"small",m.row);
   const name=node(li,"b",m.name);
   if(q&&matches(m))name.style.textDecoration="underline";
   if(m.tag)node(li,"span",m.tag);
  }
 }
 $("empty").hidden=!!frag.childElementCount;
 $("teams").classList.toggle("long",frag.childElementCount>12);
 $("teams").replaceChildren(frag);
}
function safe(s){return /^[=+\-@＝＋－＠'\\]|^0\d/u.test(s)?"'"+s:s}
async function send(mode,items=current?.items){
 if(!current)return;
 const id=revision,copy=mode==="clip";
 const text=mode==="json"?JSON.stringify(current.request):[
  [t[12],t[11],labels[10],labels[11]],...items.map(p=>[p.team??t[3],p.row,safe(p.name),safe(p.tag)])
 ].map(cols=>cols.join("\t")).join("\n");
 if(copy&&bytes(text)>16384){status(t[23],true);return}
 try{
  const response=await host.postMessage((copy?"clip\n":"table-copy\n"+mode+"\n")+text);
  if(id!==revision||response==="C")return;
  if(copy)status(response==="OK"?t[22]:t[26],response!=="OK");
  else if(response.startsWith("S\t"))status(t[24]+" · "+response.slice(2));
  else status(response.startsWith("U\t")?t[25]:t[26],true);
 }catch{if(id===revision)status(t[26],true)}
}
$("copy").onclick=()=>send("clip");$("save").onclick=()=>send("json");$("export").onclick=()=>send("tsv");
$("search").oninput=render;
$("plan").onsubmit=e=>{e.preventDefault();calculate()};
$("importForm").onsubmit=e=>{e.preventDefault();calculate("import")};
$("shuffle").onclick=()=>{
 const old=$("seed").valueAsNumber;
 const next=1+Math.floor(Math.random()*4294967295);
 $("seed").value=next===old?next%4294967295+1:next;
 dirty();$("plan").requestSubmit();
};
install({input:settings(),rows:sample.slice(0,12).map((name,i)=>[name,sample[12+Math.floor(i/4)]])});
calculate("example");
})();
