"use strict";
(()=>{
const labels={
zh:"時段投票|範例|清除|出席意願|最低人數|＋ 成員|＋ 時段|時段排名|離線統計，不發送邀請|複製 JSON|複製排名|成員|必到|時段|移除|可出席|待定|不可|未回覆|可行|待確認|不可行|推薦|尚無合適時段|請填寫不重複的名稱、時段和有效的最低人數|點選格子切換|已複製|複製失敗|週一|週二|週三|小安|小敏|志明|怡君",
en:"Meeting Poll|Example|Clear|Availability|Minimum|＋ Person|＋ Slot|Ranked slots|Offline only. No invitations sent.|Copy JSON|Copy results|Person|Required|Slot|Remove|Yes|Maybe|No|No reply|Ready|Waiting|Unavailable|Best|No eligible slots|Enter unique names and slots and a valid minimum|Click a cell to change|Copied|Copy failed|Mon|Tue|Wed|Alex|Sam|Jamie|Taylor",
ja:"日程投票|サンプル|クリア|出欠|最少人数|＋ 参加者|＋ 日程|候補一覧|オフライン集計。招待は送信しません。|JSON をコピー|結果をコピー|参加者|必須|日程|削除|参加可|未定|不可|未回答|開催可|確認待ち|開催不可|おすすめ|該当なし|重複しない名前と日程、有効な最少人数を入力してください|クリックで変更|コピー済み|コピー失敗|月曜|火曜|水曜|田中|鈴木|佐藤|高橋",
ko:"일정 투표|예시|초기화|참석 여부|최소 인원|＋ 참가자|＋ 일정|일정 순위|오프라인 집계 전용이며 초대를 보내지 않습니다.|JSON 복사|결과 복사|참가자|필수|일정|삭제|가능|미정|불가|미응답|가능|확인 필요|불가|추천|가능한 일정 없음|중복 없는 이름과 일정, 유효한 최소 인원을 입력하세요|클릭하여 변경|복사됨|복사 실패|월요일|화요일|수요일|민지|지훈|수진|도윤"
};
const lang=navigator.language.split("-")[0],t=(labels[lang]||labels.en).split("|"),$=id=>document.getElementById(id);
document.documentElement.lang=lang==="zh"?"zh-TW":labels[lang]?lang:"en";
document.title=t[0];
["title","sample","reset","heading","minLabel","person","slot","ranking","note","json","copy"].forEach((k,i)=>$(k).textContent=t[i]);
const imports={
 zh:["貼上投票 JSON","可貼上跨時區排程的投票範本或先前複製的投票。","匯入並取代目前投票","請確認姓名、時段、最低人數與每位成員的回覆。"],
 en:["Paste poll JSON","Paste a Time Zone Planner template or a saved poll.","Import and replace current poll","Check names, slots, minimum attendance and votes."],
 ja:["投票 JSON を貼り付け","時差スケジュールのテンプレートか保存した投票を貼り付けます。","現在の投票を置き換える","名前、日程、最少人数、各回答を確認してください。"],
 ko:["투표 JSON 붙여넣기","시간대별 일정 서식이나 저장한 투표를 붙여넣으세요.","가져와서 현재 투표 바꾸기","이름, 시간, 최소 인원, 응답을 확인하세요."]
};
const messages=imports[lang]||imports.en;
["importTitle","importLabel","importApply"].forEach((id,i)=>$(id).textContent=messages[i]);
const votes="Y?N-",states=["unavailable","waiting","ready"];
let slots,people,request,table,revision=0;
function node(tag,text){const el=document.createElement(tag);if(text!=null)el.textContent=text;return el}
$("legend").append(node("span",t[25]),...[...votes].map((v,i)=>node("span",v+" "+t[i+15])));
function field(value,label,change){
 const e=node("input");e.type="text";e.value=value;e.placeholder=label;e.setAttribute("aria-label",label);e.maxLength=80;
 e.oninput=()=>{change(e.value);update()};return e;
}
function remove(label,disabled,fn){
 const e=node("button","×");e.className="remove";e.title=t[14]+" "+label;e.disabled=disabled;e.onclick=()=>{fn();draw()};return e;
}
function draw(){
 const head=node("thead"),tr=node("tr"),body=node("tbody");
 tr.append(node("th",t[11]),node("th",t[12]));
 slots.forEach((s,i)=>{
  const th=node("th"),box=node("div"),label=t[13]+" "+(i+1);
  const input=field(s,label,v=>{slots[i]=v;input.title=v});input.title=s;
  box.append(input,remove(label,slots.length===1,()=>{
   slots.splice(i,1);people.forEach(p=>p.votes=p.votes.slice(0,i)+p.votes.slice(i+1));
  }));th.append(box);tr.append(th);
 });
 tr.append(node("th"));head.append(tr);
 people.forEach((p,i)=>{
  const row=node("tr"),name=node("td"),must=node("td"),flag=node("input"),label=t[11]+" "+(i+1);
  name.append(field(p.name,label,v=>p.name=v));flag.type="checkbox";flag.checked=p.required;flag.setAttribute("aria-label",label+" "+t[12]);
  flag.onchange=()=>{p.required=flag.checked;update()};must.append(flag);row.append(name,must);
  slots.forEach((_,j)=>{
   const cell=node("td"),button=node("button");button.className="vote";
   const paint=()=>{button.dataset.v=p.votes[j];button.textContent=t[15+votes.indexOf(p.votes[j])];
    button.setAttribute("aria-label",label+" "+t[13]+" "+(j+1)+" "+button.textContent)};
   button.onclick=()=>{const v=votes[(votes.indexOf(p.votes[j])+1)%4];p.votes=p.votes.slice(0,j)+v+p.votes.slice(j+1);paint();update()};
   paint();cell.append(button);row.append(cell);
  });
  const end=node("td");end.append(remove(label,people.length===1,()=>people.splice(i,1)));row.append(end);body.append(row);
 });
 $("grid").replaceChildren(head,body);$("person").disabled=people.length>=64;$("slot").disabled=slots.length>=12;
 $("minimum").max=people.length;update();
}
function valid(arr){return new Set(arr.map(x=>x.trim())).size===arr.length&&arr.every(x=>x.trim()&&!/\p{Cc}/u.test(x)&&new TextEncoder().encode(x).length<=80)}
function update(){
 ++revision;$("message").textContent="";const minimum=$("minimum").valueAsNumber;
 const ok=valid(slots)&&valid(people.map(p=>p.name))&&Number.isInteger(minimum)&&minimum>=1&&minimum<=people.length;
 $("copy").disabled=$("json").disabled=!ok;$("result").replaceChildren();
 if(!ok){$("summary").textContent=t[24];return}
 request=JSON.stringify({slots,people,minimum});
 const rows=slots.map((s,i)=>{
  const count={Y:0,"?":0,N:0,"-":0};let blocked=false,waiting=false;
  for(const p of people){const v=p.votes[i];count[v]++;if(p.required){blocked||=v==="N";waiting||=v!=="Y"}}
  const level=blocked||people.length-count.N<minimum?0:waiting||count.Y<minimum?1:2;
  return {slot:s.trim(),level,counts:[count.Y,count["?"],count.N,count["-"]]};
 }).sort((a,b)=>b.level-a.level||b.counts[0]-a.counts[0]||b.counts[1]-a.counts[1]||b.counts[3]-a.counts[3]);
 const names=[],head=node("thead"),titles=node("tr"),body=node("tbody"),header=[t[13],...t.slice(15,19),t[7]];
 const lines=[header.join("\t")];header.forEach(h=>titles.append(node("th",h)));head.append(titles);
 for(const r of rows){
  const tr=node("tr"),best=r.level===2&&r.counts.every((c,i)=>c===rows[0].counts[i]);
  if(best){names.push(r.slot);tr.className="best"}
  const values=[r.slot,...r.counts,best?t[22]:t[21-r.level]];
  values.forEach(v=>tr.append(node("td",v)));tr.lastChild.className=states[r.level];body.append(tr);
  if(/^[=+@-]/.test(r.slot))values[0]="'"+r.slot;
  lines.push(values.map(v=>String(v).includes('"')?'"'+v.replaceAll('"','""')+'"':v).join("\t"));
 }
 $("summary").textContent=names.length?t[22]+" · "+names.join(" / "):t[23];$("result").append(head,body);table=lines.join("\n");
}
function clearImport(){
 $("importData").value="";
 $("importError").textContent="";
 $("importBox").open=false;
}
$("importApply").onclick=()=>{
 try{
  const raw=$("importData").value;
  if(new TextEncoder().encode(raw).length>65536)throw Error();
  const q=JSON.parse(raw);
  const keys=(obj,allowed)=>obj&&Object.keys(obj).every(k=>allowed.includes(k));
  if(!keys(q,["slots","people","minimum"])||!Array.isArray(q.slots)||q.slots.length<1||q.slots.length>12||
    !q.slots.every(s=>typeof s==="string")||!valid(q.slots)||!Array.isArray(q.people)||q.people.length<1||q.people.length>64)throw Error();
  const next=q.people.map(p=>{
   if(!keys(p,["name","votes","required"])||typeof p.name!=="string"||typeof p.votes!=="string"||
     p.votes.length!==q.slots.length||!/^[YyNn?-]+$/.test(p.votes)||("required" in p&&typeof p.required!=="boolean"))throw Error();
   return {name:p.name,required:p.required===true,votes:p.votes.toUpperCase()};
  });
  const minimum=q.minimum??1;
  if(!Number.isInteger(minimum)||minimum<1||minimum>next.length||!valid(next.map(p=>p.name)))throw Error();
  slots=q.slots;people=next;$("minimum").value=minimum;
  clearImport();draw();$("minimum").focus();
 }catch{$("importError").textContent=messages[3]}
};
function reset(sample){
 clearImport();
 slots=sample?[t[28]+" 10:00",t[29]+" 14:00",t[30]+" 16:00"]:["",""];
 people=(sample?["YY?","Y?Y","NY-","?YY"]:["--","--"]).map((votes,i)=>({name:sample?t[31+i]:"",required:sample&&i===0,votes}));
 $("minimum").value=sample?3:1;draw();
}
$("sample").onclick=()=>reset(true);$("reset").onclick=()=>reset(false);
$("person").onclick=()=>{people.push({name:"",required:false,votes:"-".repeat(slots.length)});draw();$("grid").querySelector("tbody tr:last-child input").focus()};
$("slot").onclick=()=>{slots.push("");people.forEach(p=>p.votes+="-");draw();$("grid").querySelectorAll("th input")[slots.length-1].focus()};
$("minimum").oninput=update;
async function copy(text){const current=++revision;let message=t[26];try{await navigator.clipboard.writeText(text)}catch{message=t[27]}if(current===revision)$("message").textContent=message}
$("copy").onclick=()=>copy(table);$("json").onclick=()=>copy(request);
reset(false);
})();
