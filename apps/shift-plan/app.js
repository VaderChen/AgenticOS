"use strict";
(() => {
const $=id=>document.getElementById(id);
const host=window.webkit?.messageHandlers?.documentEditor;
const locale=navigator.language.split("-")[0];
const words={
 zh:[
 "團隊排班表|複製班表|另存班表|檢查開始|檢查結束|最少人數|檢查班表|排班人時|缺人時長|尚缺人時|重疊時長|足額|缺人|重複排班|值班人員|＋ 新增班次|每欄必填，使用同一地點的時間。跨夜請選次日。同名視為一人。|貼入試算表或班表 JSON|每行姓名、開始、結束，以 Tab 分隔，不含標題。日期時間格式 YYYY-MM-DD HH:MM，最多 128 班。|檢查並取代班表|時段明細|只看異常|另存明細|沒有缺人或重複排班的時段。",
 "行|姓名|開始|結束|移除|時段|當班人員|人數|缺額|重疊行號|調整",
 "阿辰|小林|美玲|文杰|補班|定位|第 # 行|請檢查欄位和起訖時間。|已修改，請重新檢查班表。|檢查中…|請在 AgenticOS 開啟。|已複製班表 JSON|請使用另存。|已儲存|請檢查目的地，可能已寫入。|儲存失敗|範例可直接修改。關閉前請另存班表。|檢查範圍內的班次|所需人數與實到人數的差額按時長加總。|請先載入或清除貼上的內容。|重疊|已達 128 班上限。|查看異常|當班行號"],
 en:[
 "Shift Planner|Copy roster|Save roster|From|Until|Minimum staff|Check shifts|Staff hours|Time short|Hours to fill|Overlap time|Covered|Short|Double-booked|Shifts|＋ Add shift|All fields required. Use one local clock and select the next date for overnight shifts. Use unique names.|Import spreadsheet or roster JSON|Name, start and end per line, separated by tabs. No header. YYYY-MM-DD HH:MM, up to 128 shifts.|Check and replace roster|Coverage|Issues only|Save report|All periods covered without double bookings.",
 "Row|Name|Start|End|Remove|Period|On duty|Staff|Short|Overlap rows|Action",
 "Alex|Kai|Mei|Jamie|Fill gap|Locate|Row #|Check the fields and times.|Edited. Check shifts again.|Checking…|Open in AgenticOS.|Roster JSON copied|Please use Save.|Saved|Check the destination. The file may have been saved.|Could not save|Edit this example. Save your roster before closing.|Shifts in range|Missing staff multiplied by time short, summed across periods.|Import or clear the pasted data first.|Overlap|Maximum 128 shifts.|View issues|On-duty rows"],
 ja:[
 "シフト管理|シフトをコピー|シフトを保存|確認開始|確認終了|最低人数|確認する|延べ勤務時間|不足時間|不足人時|重複時間|充足|人員不足|重複勤務|勤務者|＋ シフト追加|全欄必須。同じ場所の時刻で、夜勤は翌日を選択。同名は一人として集計。|表計算またはシフト JSON を貼り付け|名前、開始、終了をタブ区切りで各行に入力。見出しなし。YYYY-MM-DD HH:MM、最大128件。|確認して置き換え|時間帯別の人数|問題のみ|明細を保存|人員不足や重複はありません。",
 "行|名前|開始|終了|削除|時間帯|勤務者|人数|不足|重複行|調整",
 "佐藤|小林|高橋|林|補充|表示|# 行目|項目と開始・終了時刻を確認してください。|変更しました。再確認してください。|確認中…|AgenticOS で開いてください。|シフト JSON をコピーしました|保存してください。|保存しました|保存先を確認してください。|保存できません|編集可能な例です。閉じる前に保存してください。|期間内のシフト|各時間帯の不足人数と時間の積を合算。|貼り付けたデータを取り込むか消してください。|重複|最大128件です。|問題を確認|勤務行"],
 ko:[
 "근무표|근무표 복사|근무표 저장|시작 일시|종료 일시|최소 인원|근무표 확인|총 근무 시간|부족 시간|부족 인시|중복 시간|충족|인원 부족|중복 배정|근무자|＋ 근무 추가|모든 항목이 필수입니다. 같은 지역의 시각을 사용하고 야간 근무는 다음 날짜를 선택하세요. 같은 이름은 한 명으로 계산합니다.|표 또는 근무표 JSON 붙여넣기|각 줄에 이름, 시작, 종료를 탭으로 구분하세요. 머리글 없이 YYYY-MM-DD HH:MM 형식, 최대 128건.|확인 후 교체|시간대별 현황|문제만 표시|내역 저장|부족하거나 중복된 시간대가 없습니다.",
 "행|이름|시작|종료|삭제|시간대|근무자|인원|부족|중복 행|조정",
 "지민|민수|서연|현우|추가|찾기|#행|항목과 시작 및 종료 시간을 확인하세요.|변경했습니다. 다시 확인하세요.|확인 중…|AgenticOS에서 여세요.|근무표 JSON 복사됨|저장을 사용하세요.|저장됨|저장 위치를 확인하세요.|저장 실패|수정 가능한 예시입니다. 닫기 전에 저장하세요.|기간 내 근무|시간대별 부족 인원과 시간의 곱을 더합니다.|붙여넣은 내용을 먼저 가져오거나 지우세요.|중복|최대 128건입니다.|문제 확인|근무 행"]
};
const [labels,columns,msg]=(words[locale]||words.en).map(x=>x.split("|"));
document.documentElement.lang=locale==="zh"?"zh-Hant":words[locale]?locale:"en";
document.title=labels[0];
"title copy save fromLabel untilLabel minLabel run workLabel shortLabel gapLabel clashLabel okLabel lowLabel dupLabel shiftTitle add help importTitle format load reportTitle issues export empty"
 .split(" ").forEach((id,i)=>$(id).textContent=labels[i]);
$("gapLabel").title=msg[18];
const roster=$("roster");
let revision=0,report=null,records=[],request;
function node(parent,tag,text){
 const el=document.createElement(tag);
 if(text!==undefined)el.textContent=text;
 parent.append(el);
 return el;
}
function cell(row,n,text){
 const el=node(row,(n===0||n===5)?"th":"td",text);
 if(el.tagName==="TH")el.scope="row";
 else el.dataset.label=columns[n];
 return el;
}
columns.forEach((text,i)=>node(i<5?$("shiftHead"):$("resultHead"),"th",text).scope="col");
function notice(text,bad=false){
 $("status").textContent=text;
 $("status").classList.toggle("bad",bad);
}
function busy(flag){
 $("load").disabled=$("run").disabled=flag;
}
function dirty(){
 revision++;
 report=null;records=[];request=undefined;
 $("segments").replaceChildren();
 busy(false);
 $("report").hidden=$("jump").hidden=true;
 $("save").disabled=$("copy").disabled=true;
 $("timeline").replaceChildren();
 for(const id of ["work","short","gap","clashes","first","last"])$(id).textContent="—";
 notice(msg[8]);
}
function edit(index){
 const target=roster.rows[index]?.querySelector("input");
 if(target){target.focus();target.select()}
}
function renumber(){
 Array.from(roster.rows).forEach((r,i)=>{
  const name=msg[6].replace("#",i+1);
  r.cells[0].textContent=i+1;
  const controls=r.querySelectorAll("input,button");
  controls.forEach((field,j)=>field.setAttribute("aria-label",name+" "+columns[j+1]));
 });
 $("add").disabled=roster.rows.length>=128;
}
function append(parent,values){
 const row=node(parent,"tr");
 cell(row,0);
 values.forEach((value,i)=>{
  const input=node(cell(row,i+1),"input");
  input.name=["name","from","until"][i];
  input.type=i?"datetime-local":"text";
  if(i){input.min=$("start").min;input.max=$("start").max}
  input.required=true;
  input.value=value;
 });
 const remove=node(cell(row,4),"button",columns[4]);
 remove.type="button";
 remove.onclick=()=>{
  const index=row.sectionRowIndex;
  row.remove();renumber();dirty();
  if(roster.rows.length)edit(Math.min(index,roster.rows.length-1));else $("add").focus();
 };
}
function add(start,end){
 if(roster.rows.length>=128){notice(msg[21],true);return}
 append(roster,["",start,end]);renumber();dirty();edit(roster.rows.length-1);
}
function replace(req,rows){
 $("start").value=req.start;$("end").value=req.end;$("minimum").value=req.minimum;
 const frag=document.createDocumentFragment();
 rows.forEach(values=>append(frag,values));
 roster.replaceChildren(frag);renumber();
}
function duration(minutes){
 return Math.floor(minutes/60)+":"+String(minutes%60).padStart(2,"0");
}
function stamp(value){return value.replace("T"," ")}
function names(slot){return [...new Set(slot.rows.map(i=>records[i-1][0]))].join(" · ")}
function visible(){
 return report.items.filter(s=>!$("only").checked||s.missing||s.conflicts.length);
}
function showRows(){
 const frag=document.createDocumentFragment();
 for(const s of visible()){
  const r=node(frag,"tr");
  if(s.missing)r.dataset.issue="";
  if(s.conflicts.length)r.dataset.conflict="";
  const same=s.start.slice(0,10)===s.end.slice(0,10);
  cell(r,5,stamp(s.start).slice(5)+" – "+(same?s.end.slice(11):stamp(s.end).slice(5)));
  cell(r,6,names(s)||"—");
  cell(r,7,s.present);
  if(s.missing)cell(r,8,s.missing).className="bad";else cell(r,8,"—");
  cell(r,9,s.conflicts.join(", ")||"—");
  const actions=node(cell(r,10),"div");
  actions.className="adjust";
  if(s.missing){
   const b=node(actions,"button",msg[4]);
   b.type="button";b.onclick=()=>add(s.start,s.end);
  }
  if(s.conflicts.length){
   const b=node(actions,"button",msg[5]);
   b.type="button";b.onclick=()=>edit(s.conflicts[0]-1);
  }
 }
 const empty=!frag.childElementCount;
 $("segments").replaceChildren(frag);
 $("empty").hidden=!empty;$("details").hidden=$("export").disabled=empty;
 $("details").scrollTo(0,0);
}
function show(example){
 const frag=document.createDocumentFragment();
 for(const s of report.items){
  const bar=node(frag,"span");
  bar.className=s.conflicts.length?"clash":s.missing?"low":"ok";
  bar.style.flexGrow=s.minutes;
  bar.title=stamp(s.start)+" – "+stamp(s.end)+" · "+s.present+"/"+request.minimum;
 }
 $("timeline").replaceChildren(frag);
 const issues=report.items.filter(s=>s.missing||s.conflicts.length).length;
 $("jump").hidden=!issues;
 $("jump").textContent=msg[22]+" ("+issues+")";
 $("first").textContent=stamp(request.start);$("last").textContent=stamp(request.end);
 $("work").textContent=duration(report.staffed_person_minutes);
 $("gap").textContent=duration(report.missing_person_minutes);
 $("short").textContent=duration(report.short_minutes);
 $("clashes").textContent=duration(report.conflict_minutes);
 $("overview").hidden=$("report").hidden=$("save").disabled=$("copy").disabled=false;
 showRows();
 notice((example?msg[16]+" ":"")+msg[17]+" "+report.included+" / "+report.shifts);
}
function settings(){return {start:$("start").value,end:$("end").value,minimum:$("minimum").valueAsNumber}}
function readRows(){return Array.from(roster.rows,r=>Array.from(r.querySelectorAll("input"),input=>input.value.trim()))}
function validate(test,index){
 if(!test)throw new RangeError((index?msg[6].replace("#",index)+" · ":"")+msg[7]);
}
const bytes=s=>new TextEncoder().encode(s).length;
async function calculate(importing=false,example=false){
 const id=++revision;
 busy(true);notice(msg[9]);
 let badRow=0;
 try{
  let base=settings(), rows;
  if(importing){
   const raw=$("paste").value.trim();
   validate(raw.length>0&&bytes(raw)<=65536);
   let text=$("paste").value;
   if(raw.startsWith("{")){
    let parsed;
    try{parsed=JSON.parse(raw)}catch{throw new RangeError(msg[7])}
    validate(parsed && typeof parsed.rows==="string" && typeof parsed.start==="string" &&
     typeof parsed.end==="string" && Number.isInteger(parsed.minimum));
    base={start:parsed.start,end:parsed.end,minimum:parsed.minimum};
    text=parsed.rows;
   }
   rows=text.split(/\r?\n/).filter(s=>s.trim()).map(line=>line.split("\t").map(s=>s.trim()));
  }else rows=readRows();
  validate(rows.length<=128);
  for(const [i,row] of rows.entries()){
   badRow=i+1;
   validate(row.length===3&&row.every(s=>s&&!/[\p{Cc}]/u.test(s)),badRow);
  }
  badRow=0;
  const input={...base,rows:rows.map(r=>r.join("\t")).join("\n")};
  let data,offset=0;
  do{
   const raw=JSON.stringify({...input,offset,limit:50});
   validate(bytes(raw)<=65536);
   const params={name:"shift_plan",arguments:{request:raw}};
   const reply=JSON.parse(await host.postMessage("analysis\n"+JSON.stringify({jsonrpc:"2.0",id,method:"tools/call",params})));
   if(id!==revision)return;
   if(reply.id!==id||reply.result?.isError||!reply.result?.structuredContent){
    const reason=reply.result?.content?.[0]?.text||"";
    badRow=Number(reason.match(/第 (\d+) 行/)?.[1]||0);
    if(locale==="zh"&&reason)throw new RangeError(reason);
    validate(false,badRow);
   }
   const page=reply.result.structuredContent;
   if(data)data.items.push(...page.items);else data=page;
   offset=page.next_offset;
   if(offset!==null&&(offset!==data.items.length||!offset||offset>2*rows.length))throw Error();
  }while(offset!==null);
  if(data.items.length!==data.groups)throw Error();
  clearErrors();
  if(importing){
   replace(input,rows);
   $("paste").value="";$("importer").open=false;$("run").focus();
  }
  request=input;records=rows;report=data;
  show(example);
 }catch(e){
  if(id!==revision)return;
  notice(e instanceof RangeError?e.message:msg[10],true);
  const target=importing?$("paste"):badRow?roster.rows[badRow-1]?.querySelector('input[name="from"]'):null;
  if(target){target.setAttribute("aria-invalid","true");target.setAttribute("aria-describedby","status")}
  (target||$("status")).focus();
 }finally{if(id===revision)busy(false)}
}
function clearErrors(){
 document.querySelectorAll("[aria-invalid]").forEach(e=>{
  e.removeAttribute("aria-invalid");e.removeAttribute("aria-describedby");
 });
}
$("planner").oninput=()=>{clearErrors();dirty()};
$("import").oninput=()=>{revision++;clearErrors();busy(false);notice("")};
$("add").onclick=()=>add($("start").value,$("end").value);
$("jump").onclick=()=>{
 if(!report)return;
 $("only").checked=true;showRows();
 $("only").focus({preventScroll:true});
 $("report").scrollIntoView({block:"start"});
};
$("only").onchange=()=>{if(report)showRows()};
$("planner").onsubmit=e=>{
 e.preventDefault();
 if($("paste").value.trim()){$("importer").open=true;$("paste").focus();notice(msg[19],true);return}
 calculate();
};
$("import").onsubmit=e=>{e.preventDefault();calculate(true)};
function safeField(text){
 return /^[=+\-@'＝＋－＠]|^0\d/u.test(text)?"'"+text:text;
}
function tsv(){
 const slots=visible();
 const period=s=>stamp(s.start)+" – "+stamp(s.end);
 const lines=[columns.slice(5,10).join("\t")];
 let length=bytes(lines[0]);
 for(const s of slots){
  const line=[period(s),safeField(names(s)),s.present,s.missing,s.conflicts.join(", ")].join("\t");
  length+=bytes(line)+1;
  if(length>512*1024){
   // 同一批長姓名可能出現在數百個時段。改以行號對照，仍在同一份檔案保留姓名。
   const header=[columns[5],msg[23],...columns.slice(7,10),columns[0],columns[1]].join("\t");
   const rows=[header];
   const included=[...new Set(slots.flatMap(item=>item.rows))].sort((a,b)=>a-b);
   for(let i=0;i<Math.max(slots.length,included.length);i++){
    const slot=slots[i],ref=included[i];
    const values=slot?[period(slot),slot.rows.join(","),slot.present,slot.missing,slot.conflicts.join(",")]:Array(5).fill("");
    rows.push([...values,ref||"",ref?safeField(records[ref-1][0]):""].join("\t"));
   }
   return rows.join("\n");
  }
  lines.push(line);
 }
 return lines.join("\n");
}
async function send(mode){
 if(!report)return;
 const id=revision;
 const text=mode==="tsv"?tsv():JSON.stringify(request);
 const copy=mode==="clip";
 if(copy&&bytes(text)>16384){notice(msg[12],true);return}
 try{
  const response=await host.postMessage((copy?"clip\n":"table-copy\n"+mode+"\n")+text);
  if(revision!==id||response==="C")return;
  if(copy)notice(response==="OK"?msg[11]:msg[12],response!=="OK");
  else if(response.startsWith("S\t"))notice(msg[13]+" · "+response.slice(2));
  else notice(response.startsWith("U\t")?msg[14]:msg[15],true);
 }catch{if(id===revision)notice(msg[15],true)}
}
$("copy").onclick=()=>send("clip");$("save").onclick=()=>send("json");$("export").onclick=()=>send("tsv");
const day="2028-02-29T",next="2028-03-01T";
const base={start:day+"22:00",end:next+"06:00",minimum:2};
replace(base,[[msg[0],base.start,next+"02:00"],[msg[1],base.start,next+"00:00"],
 [msg[0],next+"01:00",next+"03:00"],[msg[2],next+"02:00",base.end],[msg[3],next+"03:00",base.end]]);
dirty();calculate(false,true);
})();
