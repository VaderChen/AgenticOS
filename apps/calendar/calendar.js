"use strict";
const lang=navigator.language || "en", $=id=>document.getElementById(id);
const words={
 zh:["日曆","日","週","月","年","行程","新增行程","今天","我的日曆","個人行程","團隊專案","會議與討論","生日與節日","當日行程","沒有行程","全天","行程名稱","日期","時間","日曆分類","取消","儲存","刪除","編輯行程","本機日曆","無法讀寫日曆","上一期","下一期","確認刪除","尚有未儲存的行程"],
 en:["Calendar","Day","Week","Month","Year","Agenda","Add event","Today","Calendars","Personal","Projects","Meetings","Celebrations","Daily agenda","No events","All day","Event title","Date","Time","Calendar","Cancel","Save","Delete","Edit event","Local calendar","Could not access calendar","Previous","Next","Confirm delete","An event is still open"],
 ja:["カレンダー","日","週","月","年","予定","予定を追加","今日","カレンダー","個人","プロジェクト","会議","記念日","当日の予定","予定なし","終日","予定名","日付","時刻","分類","取消","保存","削除","予定を編集","ローカルカレンダー","カレンダーを開けません","前へ","次へ","削除を確認","編集中の予定があります"],
 ko:["달력","일","주","월","년","일정","일정 추가","오늘","내 달력","개인","프로젝트","회의","기념일","하루 일정","일정 없음","종일","일정 이름","날짜","시간","분류","취소","저장","삭제","일정 편집","로컬 달력","달력 접근 실패","이전","다음","삭제 확인","편집 중인 일정이 있습니다"]
};
const messages={
 zh:["重新整理","行程已變更，請取消編輯後重新整理"],
 en:["Refresh","Event changed. Cancel editing and refresh."],
 ja:["更新","予定が変更されました。編集をキャンセルして更新してください。"],
 ko:["새로 고침","일정이 변경되었습니다. 편집을 취소하고 새로 고치세요."]
};
const [refreshLabel,conflict]=messages[lang.split("-")[0]] || messages.en;
const t=words[lang.split("-")[0]] || words.en;
document.documentElement.lang=lang;
const counts={zh:n=>n+" 筆行程",en:n=>n===1?"1 event":n+" events",ja:n=>n+" 件の予定",ko:n=>"일정 "+n+"개"};
const countLabel=counts[lang.split("-")[0]] || counts.en;
const colors=["#3373ae","#237c76","#ad544a","#8154a6"];
const host=window.webkit?.messageHandlers?.documentEditor;
const fmt=options=>new Intl.DateTimeFormat(lang,options);
const monthName=fmt({month:"long"}), weekday=fmt({weekday:"narrow"});
const monthFmt=fmt({year:"numeric",month:"long"}), dayFmt=fmt({weekday:"short",month:"short",day:"numeric"}), weekFmt=fmt({weekday:"short"});
const today=()=>new Date(new Date().setHours(12,0,0,0));
let selected=today(), mode=3, events=[], activeId="", busy=false, pendingDelete=false;
let calendarRevision,visibleDays=new Map();
let sameStartIds=new Set(), overlapIds=new Set();
const rangeLabels={
 zh:["結束時間（選填）","請選擇晚於開始時間的同日時間","只看時段重疊"],
 en:["End time (optional)","Choose a later time on the same day.","Overlaps only"],
 ja:["終了時刻（任意）","同日の開始時刻より後に設定してください。","重複のみ"],
 ko:["종료 시간 (선택)","같은 날의 시작 시간 이후로 설정하세요.","겹치는 일정만"]
};
const [endLabel,endError,overlapLabel]=rangeLabels[lang.split("-")[0]] || rangeLabels.en;
$("end-label").textContent=endLabel;
function validateEnd(){
  const start=$("when").value.split("T")[1], end=$("end");
  end.setCustomValidity(start && end.value && end.value<=start ? endError : "");
}
$("when").oninput=$("end").oninput=validateEnd;
const filters=new Set([0,1,2,3]);
const key=d=>[d.getFullYear(),String(d.getMonth()+1).padStart(2,"0"),String(d.getDate()).padStart(2,"0")].join("-");
const at=(y,m,d)=>new Date(y,m,d,12);
const shift=(date,days)=>at(date.getFullYear(),date.getMonth(),date.getDate()+days);
const first=()=>at(selected.getFullYear(),selected.getMonth(),1);
function element(tag,text,css) {
  const node=document.createElement(tag); if(text!==undefined)node.textContent=text;
  if(css)node.className=css; return node;
}
function button(text,action,css) {
  const node=element("button",text,css);node.type="button";node.onclick=action;return node;
}
function setTag(node,category){node.style.setProperty("--tag",colors[category]);}
async function request(input) {
  if(!host)throw Error(t[25]);
  const data=JSON.parse(await host.postMessage(JSON.stringify(input)));
  if(data.error==="calendar_changed")throw Error(conflict);
  if(!Array.isArray(data.events))throw Error(t[25]);
  calendarRevision=data.revision;
  repeatLimit=data.repeat_limit || 0;
  $("agenda-open").hidden=$("import-open").hidden=!calendarRevision;
  overlapIds=new Set(data.overlap_ids || []);
  overlap.hidden=!Array.isArray(data.overlap_ids);
  sameStartIds=new Set(data.same_start_ids || []);
  sameStart.hidden=!Array.isArray(data.same_start_ids);
  events=data.events.sort((a,b)=>a.date.localeCompare(b.date)||a.time.localeCompare(b.time)||a.title.localeCompare(b.title,lang));
  $("status").textContent=t[24];
}
let lastTime="";
function setEventWhen(allDay,date,time) {
  const field=$("when");
  $("all-day").checked=allDay;
  $("date-label").textContent=allDay?t[17]:[t[17],t[18]].join(" / ");
  field.type=allDay?"date":"datetime-local";
  field.value=allDay?date:date+"T"+time;
  $("end-field").hidden=$("end").disabled=allDay || overlap.hidden;
  $("reschedule").hidden=!activeId || !calendarRevision || allDay || overlap.hidden;
  validateEnd();
}
$("all-day").onchange=()=>{
  const [date,time]=$("when").value.split("T");
  if(time)lastTime=time;
  setEventWhen($("all-day").checked,date || key(selected),lastTime || "09:00");
};
let slotRevision,repeatLimit=0;
const repeatWords=({
  zh:["重複","不重複","每天","每週","每兩週","每月","總次數（含首次）","儲存後各筆行程可獨立編輯。","當月沒有該日期時，改用月底。"],
  ja:["繰り返し","なし","毎日","毎週","隔週","毎月","合計回数（初回を含む）","各予定は個別に編集できます。","該当日がない月は月末になります。"],
  ko:["반복","없음","매일","매주","격주","매월","총 횟수 (첫 일정 포함)","각 일정을 따로 편집할 수 있습니다.","해당 날짜가 없으면 그 달의 마지막 날로 지정됩니다."]
})[lang.split("-")[0]] || ["Repeat","Never","Daily","Weekly","Every two weeks","Monthly","Total including first event","Each event can be edited separately.","Shorter months use the last day."];
$("repeat-label").textContent=repeatWords[0];
$("repeat-count-label").textContent=repeatWords[6];
["","daily","weekly","biweekly","monthly"].forEach((value,i)=>$("repeat").add(new Option(repeatWords[i+1],value)));
function updateRepeat(){
  const frequency=$("repeat").value;
  $("repeat-total").hidden=$("repeat-note").hidden=$("repeat-count").disabled=!frequency;
  $("repeat-note").textContent=repeatWords[7]+(frequency==="monthly"?" "+repeatWords[8]:"");
}
$("repeat").onchange=updateRepeat;
function resetRepeat(){
  $("repeat-fields").hidden=!!activeId || !calendarRevision || repeatLimit<2;
  $("repeat").value="";
  $("repeat-count").max=String(repeatLimit);
  $("repeat-count").value=String(Math.min(4,repeatLimit));
  updateRepeat();
}
function editor(event,revision) {
  if(busy)return;
  slotRevision=revision;
  activeId=event?.id || "";pendingDelete=false;
  $("edit-title").textContent=activeId?t[23]:t[6];
  $("name").value=event?.title || "";lastTime=event?.time || "";
  $("end").value=event?.end || "";
  setEventWhen(!lastTime,event?.date || key(selected),lastTime);
  $("category").value=String(event?.category || 0);
  $("duplicate").hidden=$("remove").hidden=!activeId;$("remove").textContent=t[22];
  resetRepeat();
  $("editor").showModal();$("name").focus();
}
async function change(op) {
  if(busy)return;
  busy=true;const fields=Array.from($("form").elements);
  const [date,time=""]=$("when").value.split("T");
  const event={id:activeId,date,time,title:$("name").value.trim(),category:Number($("category").value)};
  if(!overlap.hidden)event.end=time ? $("end").value : "";
  fields.forEach(n=>n.disabled=true);
  const payload=op==="delete"?{op,id:activeId}:{op,event};
  if(slotRevision)payload.revision=slotRevision;
  if(op==="save" && !activeId && $("repeat").value){
    payload.revision=slotRevision || calendarRevision;
    payload.repeat={frequency:$("repeat").value,count:$("repeat-count").valueAsNumber};
  }
  if(activeId)payload.previous=events.find(e=>e.id===activeId);
  try {await request(payload);selected=new Date(event.date+"T12:00:00");$("editor").close();draw();}
  catch(err) { $("status").textContent=$("edit-title").textContent=err.message===conflict?conflict:t[25]; }
  finally {fields.forEach(n=>n.disabled=false);$("end").disabled=$("end-field").hidden;updateRepeat();busy=false;}
}
function entries(list,container) {
  container.replaceChildren();
  if(!list.length){container.append(element("li",t[14],"dim"));return;}
  for(const e of list) {
    const row=element("li"), item=button("",()=>editor(e));
    const time=element("small",e.time || t[15]);
    if(e.end)time.append(element("span","–"+e.end));
    item.append(time,element("span",e.title,"event-name"));item.title=e.title;setTag(item,e.category);row.append(item);container.append(row);
  }
}
function pick(d){selected=d;draw();}
// 月、年與側欄共用週起點、日期及篩選後的標記。
function monthRange(start){
  const days=at(start.getFullYear(),start.getMonth()+1,0).getDate();
  return {firstVisible:shift(start,-start.getDay()),cells:Math.ceil((start.getDay()+days)/7)*7};
}
function calendarDays(container,start,byDate,todayKey,selectedKey,overview){
  const {firstVisible,cells}=monthRange(start);

  for(let d=0;d<7;d++)container.append(element("span",weekday.format(shift(firstVisible,d)),"dim"));
  for(let i=0;i<cells;i++){
    const date=shift(firstVisible,i), id=key(date), outside=date.getMonth()!==start.getMonth();
    if(overview && outside){container.append(element("span"));continue;}
    const text=String(date.getDate()), list=byDate.get(id)||[];
    const item=overview?element("span",text):button(text,()=>pick(date),outside?"outside":"");
    if(!overview){
      item.setAttribute("aria-label",dayFmt.format(date)+(list.length?" · "+countLabel(list.length):""));
      item.setAttribute("aria-pressed",String(id===selectedKey));
    }
    if(id===todayKey)item.setAttribute("aria-current","date");
    if(list.length){item.classList.add("marked");setTag(item,list[0].category);}
    container.append(item);
  }
}
function draw() {
  const start=first(), todayKey=key(today()), selectedKey=key(selected);
  const byDate=new Map();
  const query=$("search").value.trim().toLocaleLowerCase(lang);
  for(const event of events)if((!overlapInput.checked || overlap.hidden || overlapIds.has(event.id)) &&
      (!sameStartInput.checked || sameStart.hidden || sameStartIds.has(event.id)) && filters.has(event.category) && (!query || event.title.toLocaleLowerCase(lang).includes(query))){
    if(!byDate.has(event.date))byDate.set(event.date,[]);byDate.get(event.date).push(event);
  }
  visibleDays=byDate;
  $("mini-title").textContent=monthFmt.format(start);
  $("period").textContent=mode===4?String(selected.getFullYear()):mode===1?dayFmt.format(selected):monthFmt.format(start);
  Array.from($("views").children).forEach((b,i)=>b.setAttribute("aria-pressed",String(mode===i+1)));
  $("mini").replaceChildren();$("grid").replaceChildren();$("detail").replaceChildren();
  const {firstVisible,cells}=monthRange(start);
  calendarDays($("mini"),start,byDate,todayKey,selectedKey,false);
  $("grid").classList.toggle("week",mode===2);
  $("grid").classList.toggle("month",mode===3);
  $("summary-title").textContent=dayFmt.format(selected);
  entries(byDate.get(selectedKey)||[],$("summary"));
  const gridMode=mode===2 || mode===3;
  $("grid").hidden=$("weekdays").hidden=!gridMode;$("detail").hidden=gridMode;
  if(gridMode){
    const gridStart=mode===2?shift(selected,-selected.getDay()):firstVisible;
    for(let i=0;i<(mode===2?7:cells);i++){
      const date=shift(gridStart,i), id=key(date), dayEvents=byDate.get(id)||[];
      const cell=element("div",undefined,"cell"+(id===selectedKey?" selected":""));
      const dateButton=button(String(date.getDate()),()=>{if(id===selectedKey){mode=1;draw();}else pick(date);},
                              id===todayKey?"today":date.getMonth()!==start.getMonth()?"outside":"");
      dateButton.setAttribute("aria-label",dayFmt.format(date));if(id===todayKey)dateButton.setAttribute("aria-current","date");
      dateButton.setAttribute("aria-pressed",String(id===selectedKey));
      if(mode===2)dateButton.append(element("span"," "+weekFmt.format(date),"week-label"));
      cell.append(dateButton);
      if(mode===3 && dayEvents.length){
        const summary=button("",()=>{mode=1;pick(date);},"day-count");
        summary.setAttribute("aria-label",dayFmt.format(date)+" · "+countLabel(dayEvents.length));
        const tags=new Set(dayEvents.map(e=>e.category));
        for(const tag of tags){const dot=element("span");setTag(dot,tag);summary.append(dot);}
        summary.append(element("strong",String(dayEvents.length)));
        cell.append(summary);
      }
      for(const e of dayEvents.slice(0,mode===2?dayEvents.length:2)){
        const chip=button([e.end?e.time+"–"+e.end:e.time,e.title].filter(Boolean).join(" "),()=>editor(e),"event-chip");chip.title=chip.textContent;setTag(chip,e.category);cell.append(chip);
      }
      if(mode===3 && dayEvents.length>2){
        const more=button("+"+(dayEvents.length-2),()=>{mode=1;pick(date);},"more");
        more.setAttribute("aria-label",dayFmt.format(date)+" · "+countLabel(dayEvents.length));
        cell.append(more);
      }
      $("grid").append(cell);
    }
  } else if(mode===4){
    const years=element("div",undefined,"years");
    const totals=Array(12).fill(0);
    for(const [date,list] of byDate)if(date.startsWith(selected.getFullYear()+"-"))totals[Number(date.slice(5,7))-1]+=list.length;
    for(let i=0;i<12;i++){
      const d=at(selected.getFullYear(),i,1), card=button("",()=>{mode=3;pick(d);},"month-card");
      const total=totals[i];
      card.setAttribute("aria-label",monthFmt.format(d)+" · "+countLabel(total));
      const heading=element("strong",monthName.format(d));
      if(total)heading.append(element("small",String(total)));
      const days=element("span",undefined,"mini");
      days.setAttribute("aria-hidden","true");
      calendarDays(days,d,byDate,todayKey,selectedKey,true);
      card.append(heading,days);years.append(card);
    }
    $("detail").append(years);
  } else {
    const dates=mode===1?[selectedKey]:[...byDate.keys()].filter(k=>k.startsWith(selectedKey.slice(0,7)));
    if(!dates.length)$("detail").append(element("p",t[14],"dim"));
    for(const day of dates){
      const list=element("ul",undefined,"agenda");entries(byDate.get(day)||[],list);
      $("detail").append(element("h2",dayFmt.format(new Date(day+"T12:00:00"))),list);
    }
  }
}
function navigate(delta){
  if(mode===1 || mode===2){pick(shift(selected,delta*(mode===2?7:1)));return;}
  const date=at(selected.getFullYear()+(mode===4?delta:0),selected.getMonth()+(mode===4?0:delta),1);
  date.setDate(Math.min(selected.getDate(),at(date.getFullYear(),date.getMonth()+1,0).getDate()));pick(date);
}
for(const [id,index] of Object.entries({title:0,add:6,today:7,"filter-title":8,"name-label":16,"date-label":17,"all-day-label":15,"category-label":19,cancel:20,save:21}))$(id).textContent=t[index];
for(let i=1;i<=5;i++)$("views").append(button(t[i],()=>{mode=i;draw();}));
for(let i=0;i<4;i++){const label=element("label"), input=element("input");input.type="checkbox";input.checked=true;
 input.onchange=()=>{if(input.checked)filters.add(i);else filters.delete(i);draw();};setTag(label,i);label.append(input,t[9+i]);$("filters").append(label);
 const option=element("option",t[9+i]);option.value=String(i);$("category").append(option);}
const sameStart=element("label"), sameStartInput=element("input");
sameStartInput.type="checkbox";sameStartInput.id="same-start";sameStartInput.onchange=draw;
sameStart.style.setProperty("--tag","var(--accent)");
sameStart.append(sameStartInput,{zh:"只看同時開始",en:"Same start only",ja:"同時開始のみ",ko:"동시 시작만"}[lang.split("-")[0]] || "Same start only");
const overlap=element("label"), overlapInput=element("input");
overlapInput.type="checkbox";overlapInput.id="overlaps";overlapInput.onchange=draw;
overlap.style.setProperty("--tag","var(--accent)");
overlap.append(overlapInput,overlapLabel);
$("filters").append(sameStart,overlap);
for(let i=0;i<7;i++)$("weekdays").append(element("span",weekFmt.format(at(2023,0,1+i))));
$("prev").ariaLabel=t[26];$("next").ariaLabel=t[27];$("prev").onclick=()=>navigate(-1);$("next").onclick=()=>navigate(1);
$("today").onclick=()=>pick(today());$("add").onclick=()=>editor();$("cancel").onclick=()=>$("editor").close();
$("form").onsubmit=e=>{e.preventDefault();change("save");};
$("editor").oncancel=e=>{if(busy)e.preventDefault();};
$("duplicate").textContent={zh:"複製行程",en:"Duplicate",ja:"予定を複製",ko:"일정 복제"}[lang.split("-")[0]] || "Duplicate";
$("duplicate").onclick=()=>{
  if(busy || !activeId || !$("when").reportValidity())return;
  // 沿用表單上的修改，只將儲存目標切換為新行程。
  const [date,time]=$("when").value.split("T");
  const next=new Date(date+"T12:00:00");
  next.setDate(next.getDate()+7);
  activeId="";pendingDelete=false;slotRevision=calendarRevision;
  $("duplicate").hidden=$("remove").hidden=true;
  $("edit-title").textContent=t[6];
  resetRepeat();
  setEventWhen(!time,key(next),time);
  $("when").focus();
};
$("remove").onclick=()=>{if(pendingDelete)change("delete");else{pendingDelete=true;$("remove").textContent=t[28];}};
window.addEventListener("agenticos-editor-close",()=>{if($("editor").open)$("status").textContent=t[29];host?.postMessage($("editor").open || busy?"stay":"close");});
const searchLabel={zh:"搜尋行程",en:"Search events",ja:"予定を検索",ko:"일정 검색"}[lang.split("-")[0]] || "Search events";
$("search").placeholder=$("search").ariaLabel=searchLabel;$("search").oninput=draw;
async function reload(){
  if(busy || $("editor").open)return;
  busy=$("refresh").disabled=true;
  try {await request({op:"list"});draw();}
  catch { $("status").textContent=t[25]; }
  finally {busy=$("refresh").disabled=false;}
}
$("refresh").textContent=refreshLabel;
$("refresh").onclick=reload;
const freeText=({
  zh:["找空檔","起日","迄日","起始時間","結束時間","需要幾分鐘","未填結束時占用分鐘","略過全天行程","查詢","沒有符合的空檔","更多空檔","分鐘","請檢查日期、時段與分鐘數（最多 31 天）"],
  ja:["空き時間","開始日","終了日","開始時刻","終了時刻","必要な分数","終了未設定の予定（分）","終日の予定を除外","検索","空き時間なし","もっと見る","分","日付、時刻、分数を確認してください（最大31日）"],
  ko:["빈 시간","시작일","종료일","시작 시간","종료 시간","필요한 시간(분)","종료 미지정 일정(분)","종일 일정 제외","검색","빈 시간이 없습니다","더 보기","분","날짜, 시간, 분을 확인하세요(최대 31일)"]
})[lang.split("-")[0]]||["Find time","From","Through","Start","End","Duration (min)","No end time (min)","Ignore all-day events","Search","No time available","More times","min","Check dates, times and minutes (up to 31 days)"];
const finder=$("availability"), slots=$("slots"), note=$("free-note"), more=$("more-free");
$("find-free").textContent=$("free-title").textContent=freeText[0];
finder.querySelectorAll("label span:not([id])").forEach((s,i)=>s.textContent=freeText[i+1]);
const scheduling=({
  zh:["行程前緩衝（分鐘）","開始時間對齊","只查週一至週五","不對齊"],
  ja:["予定前の余裕（分）","開始時刻の間隔","月曜から金曜のみ","指定なし"],
  ko:["일정 전 여유(분)","시작 시간 간격","월요일부터 금요일만","제한 없음"]
})[lang.split("-")[0]]||["Before events (min)","Align start times","Monday to Friday only","No rounding"];
["buffer","align","weekdays"].forEach((id,i)=>$(id+"-label").textContent=scheduling[i]);
const afterBuffer=$("buffer-after");
const afterLabels=({
  zh:["行程後緩衝（分鐘）","同行程前"],
  ja:["予定後の余裕（分）","予定前と同じ"],
  ko:["일정 후 여유(분)","일정 전과 동일"]
})[lang.split("-")[0]]||["After events (min)","Same as before"];
$("buffer-after-label").textContent=afterLabels[0];
afterBuffer.placeholder=afterLabels[1];
for(const n of [1,5,10,15,20,30,60])$("align").add(new Option(n===1?scheduling[3]:n+" "+freeText[11],String(n)));
$("free-submit").textContent=freeText[8];
$("free-close").textContent=t[20];
more.textContent=freeText[10];
const commonText=({
  zh:["只顯示各日共同空檔","預填行程日期"],
  ja:["全日に共通の空き時間のみ","予定を入力する日付"],
  ko:["모든 날짜의 공통 빈 시간만 표시","일정을 입력할 날짜"]
})[lang.split("-")[0]]||["Only times free on all selected days","Date for the new event"];
const commonPicker=$("common-picker"),commonDate=$("common-date");
$("fixed-label").textContent=({
  zh:"依所需時間分段",ja:"所要時間ごとに分割",ko:"소요 시간 단위로 나누기"
})[lang.split("-")[0]]||"Split into equal time slots";
function updateStartOptions(){
  const enabled=$("fixed-slots").checked;
  $("start-options").hidden=!enabled;
  if(!enabled)$("all-starts").checked=false;
  const step=$("align").value;
  $("starts-label").textContent=({
    zh:"列出每個可用起點（每 "+step+" 分鐘，候選可重疊）",
    ja:step+" 分ごとの開始候補をすべて表示（重複可）",
    ko:step+"분 간격으로 가능한 모든 시작 시간 표시 (중복 허용)"
  })[lang.split("-")[0]]||"Show every available start ("+step+" min intervals, may overlap)";
}
$("fixed-slots").onchange=$("align").onchange=updateStartOptions;
updateStartOptions();
$("common-label").textContent=commonText[0];
$("common-date-label").textContent=commonText[1];
const [proposalLocale,proposalHint,copyLabel,copiedLabel,manualLabel]=({
  zh:["zh-TW","勾選最多 12 個時段，僅複製建議會議時間。","複製邀約文字","已複製，尚未寄送。","請手動複製下方文字。"],
  ja:["ja","候補は最大12件です。提案する会議時間のみコピーします。","案内文をコピー","コピーしました。未送信です。","下の文章を手動でコピーしてください。"],
  ko:["ko","최대 12개를 선택하세요. 제안한 회의 시간만 복사합니다.","초대 문구 복사","복사했습니다. 전송하지 않았습니다.","아래 문구를 직접 복사하세요."]
})[lang.split("-")[0]]||["en","Select up to 12 options. Only the proposed meeting times are copied.","Copy invitation","Copied. Nothing sent.","Copy the text below manually."];
const proposal=$("proposal"),copyProposal=$("proposal-copy"),preview=$("proposal-text"),feedback=$("proposal-status");
$("proposal-label").textContent=proposalHint;
preview.setAttribute("aria-label",copyLabel);
const selectedTimes=()=>Array.from(slots.querySelectorAll("input:checked"),box=>({
  date:commonPicker.hidden?box.dataset.date:commonDate.value,time:box.dataset.start,end:box.dataset.end
}));
function refreshProposal(){
  const count=selectedTimes().length;
  proposal.hidden=!slots.childElementCount;
  copyProposal.textContent=copyLabel+" ("+count+")";
  copyProposal.disabled=!count||busy;
  preview.hidden=true;preview.value=feedback.textContent="";
  for(const box of slots.querySelectorAll("input"))box.disabled=busy||(!box.checked&&count>=12);
}
commonDate.onchange=refreshProposal;
function setSearching(value){
  busy=$("free-fields").disabled=more.disabled=commonDate.disabled=value;
  refreshProposal();
}
async function copyTimes(query,revision){
  if(busy)return;
  const times=selectedTimes();
  if(!times.length)return;
  setSearching(true);
  let body="",status="";
  try{
    const result=JSON.parse(await host.postMessage(JSON.stringify({...query,offset:0,revision,proposal:{locale:proposalLocale,times}})));
    if(result.error==="calendar_changed"){clearSlots();note.textContent=conflict;return;}
    if(!result.draft?.body||result.revision!==revision)throw Error();
    body=result.draft.body;
    if(await host.postMessage("clip\n"+body)!=="OK")throw Error();
    status=copiedLabel;
  }catch{status=body?manualLabel:freeText[12];}
  finally{setSearching(false);}
  feedback.textContent=status;
  if(body){preview.value=body;preview.hidden=false;if(status===manualLabel)preview.select();}
}
function clearSlots(){
  copyProposal.onclick=null;
  commonPicker.hidden=true;
  commonDate.replaceChildren();
  slots.replaceChildren();refreshProposal();more.hidden=true;more.onclick=null;note.textContent="";
}
const dayGroup=$("free-days"), workdays=$("free-weekdays");
const dayLabels=({zh:["查詢星期","請至少選一天"],ja:["検索する曜日","曜日を選択してください"],ko:["검색할 요일","요일을 하나 이상 선택하세요"]})[lang.split("-")[0]]||["Days to search","Select at least one day"];
dayGroup.setAttribute("aria-label",dayLabels[0]);
const fullDay=fmt({weekday:"long"});
// 和月曆一樣由星期日開始，送出時使用 ISO 星期編號。
function weekdayKeys(group,onChange){
  return Array.from({length:7},(_,i)=>{
    const day=at(2023,0,1+i), name=fullDay.format(day);
    const key=button(weekFmt.format(day),()=>{
      key.setAttribute("aria-pressed",String(key.getAttribute("aria-pressed")!=="true"));
      onChange();
    },"outline");
    key.title=name;
    key.setAttribute("aria-label",name);
    key.setAttribute("aria-pressed","true");
    group.append(key);
    return key;
});
}
const dayKeys=weekdayKeys(dayGroup,updateDays);
function chosenDays(keys=dayKeys){
  return keys.flatMap((key,i)=>key.getAttribute("aria-pressed")==="true"?[i||7]:[]);
}
function updateDays(){
  clearSlots();
  const days=chosenDays();
  workdays.checked=days.length===5 && days.every(n=>n<=5);
  validateDays();
}
function validateDays(){
  const invalid=!chosenDays().length || Array.from(breaks.children).some(row=>!breakDays(row).length);
  $("free-submit").disabled=invalid;
  if(invalid)note.textContent=dayLabels[1];
}
workdays.onchange=()=>{
  dayKeys.forEach((key,i)=>key.setAttribute("aria-pressed",String(!workdays.checked || (i>=1 && i<=5))));
  updateDays();
};
const moveLabel={zh:"找時間改期",ja:"変更先の空き時間を探す",ko:"일정 변경 시간 찾기"}[lang.split("-")[0]] || "Find a new time";
$("reschedule").textContent=moveLabel;
let moving=null;
function openFinder(date){
  updateDays();
  $("free-title").textContent=moving?moveLabel:freeText[0];
  $("free-from").value=$("free-to").value=date;
  exceptions.replaceChildren();addException.disabled=false;
  finder.showModal();
  finder.scrollTop=0;
}
function closeFinder(){
  if(moving)$("duration").value=moving.previousDuration;
  moving=null;
  finder.close();
}
$("find-free").onclick=()=>{if(!busy)openFinder(key(selected));};
$("reschedule").onclick=()=>{
  if(busy || !activeId || !$("when").reportValidity() || !$("end").reportValidity())return;
  const [date,time]=$("when").value.split("T");
  if(!time)return;
  pendingDelete=false;$("remove").textContent=t[22];
  moving={id:activeId,revision:slotRevision||calendarRevision,previousDuration:$("duration").value};
  const minutes=value=>Number(value.slice(0,2))*60+Number(value.slice(3,5));
  $("duration").value=$("end").value?minutes($("end").value)-minutes(time):$("point").value;
  openFinder(date);
};
$("free-close").onclick=closeFinder;
finder.oncancel=e=>{e.preventDefault();if(!busy)closeFinder();};
const breakText=({
  zh:["排除時段","移除時段","結束時間須晚於開始時間"],
  ja:["除外時間","時間帯を削除","終了時刻は開始時刻より後にしてください"],
  ko:["제외할 시간","시간대 삭제","종료 시간은 시작 시간보다 늦어야 합니다"]
})[lang.split("-")[0]]||["Break","Remove break","End time must be after start time"];
const breaks=$("daily-breaks"),addBreak=$("add-break");
const breakDays=row=>chosenDays(Array.from(row.querySelectorAll("[aria-pressed]")));
const exclusionLabel=({zh:"排除星期",ja:"除外する曜日",ko:"제외할 요일"})[lang.split("-")[0]]||"Days to exclude";
addBreak.textContent="＋ "+breakText[0];
function breakTimes(row){
  const time=(label,value)=>{
    const field=element("label"),input=element("input");
    input.type="time";input.required=true;input.value=value;
    field.append(element("span",label),input);row.append(field);
    return input;
  };
  const start=time(freeText[3],"12:00"),end=time(freeText[4],"13:00");
  const validate=()=>end.setCustomValidity(start.value && end.value && start.value>=end.value?breakText[2]:"");
  start.oninput=end.oninput=validate;
  return [start,end];
}
addBreak.onclick=()=>{
  clearSlots();
  const row=element("div"),[start]=breakTimes(row);
  const remove=button("×",()=>{
    row.remove();addBreak.disabled=false;clearSlots();validateDays();addBreak.focus();
  },"outline");
  remove.title=breakText[1];remove.setAttribute("aria-label",breakText[1]);
  const days=element("div");
  days.className="break-days";
  days.setAttribute("role","group");
  days.setAttribute("aria-label",exclusionLabel);
  weekdayKeys(days,()=>{clearSlots();validateDays();});
  row.append(remove,element("span",exclusionLabel,"break-label"),days);breaks.append(row);
  validateDays();
  addBreak.disabled=breaks.childElementCount>=8;
  start.focus();
};
const exceptionText=({
  zh:["排除指定日期或時段","排除日期","全天","移除日期例外"],
  ja:["特定の日付や時間帯を除外","除外日","終日","除外設定を削除"],
  ko:["특정 날짜 또는 시간대 제외","제외 날짜","하루 종일","제외 설정 삭제"]
})[lang.split("-")[0]]||["Exclude a date or time","Excluded date","All day","Remove exception"];
const exceptions=$("date-exceptions"),addException=$("add-exception");
addException.textContent="＋ "+exceptionText[0];
function syncExceptionDates(){
  for(const input of exceptions.querySelectorAll('input[type="date"]')){
    input.min=$("free-from").value;input.max=$("free-to").value;
  }
}
addException.onclick=()=>{
  clearSlots();
  const row=element("div"),head=element("div",undefined,"exception-head");
  const dateLabel=element("label"),date=element("input");
  date.type="date";date.required=true;date.value=$("free-from").value;
  dateLabel.append(element("span",exceptionText[1]),date);
  const remove=button("×",()=>{
    row.remove();addException.disabled=false;clearSlots();addException.focus();
  },"outline");
  remove.title=exceptionText[3];remove.setAttribute("aria-label",remove.title);
  head.append(dateLabel,remove);
  const label=element("label",undefined,"all-day"),all=element("input");
  all.type="checkbox";all.checked=true;
  label.append(all,element("span",exceptionText[2]));
  const times=element("div",undefined,"free-pair"),[start,end]=breakTimes(times);
  all.onchange=()=>{times.hidden=start.disabled=end.disabled=all.checked;};
  all.onchange();
  row.append(head,label,times);exceptions.append(row);
  syncExceptionDates();
  addException.disabled=exceptions.childElementCount>=31;
  date.focus();
};
function readExceptions(){
  return Array.from(exceptions.children,row=>{
    const [date,all,start,end]=row.querySelectorAll("input");
    return {date:date.value,...(all.checked?{}:{start:start.value,end:end.value})};
  });
}
// 只取各地指定時段的交集，不讀取其他人的行事曆。
const zoneText=({
  zh:["新增跨時區工作時段","日曆時區","對方時區","含當地週末","移除工作時段"],
  ja:["他の地域の勤務時間を追加","カレンダーの時間帯","相手の時間帯","現地の週末を含む","勤務時間を削除"],
  ko:["다른 시간대의 근무 시간 추가","캘린더 시간대","상대 시간대","현지 주말 포함","근무 시간 삭제"]
})[lang.split("-")[0]]||["Add working hours in another zone","Calendar time zone","Participant time zone","Include local weekends","Remove working hours"];
const zoneRows=element("div"),zoneList=element("datalist");
zoneList.id="zone-list";
const calendarZone=fmt({}).resolvedOptions().timeZone||"UTC";
const zoneLabel=element("small",zoneText[1]+" · "+calendarZone);
zoneLabel.hidden=true;
const participants=[];
function loadZoneList(){
  if(!zoneList.children.length){
    const names=Intl.supportedValuesOf?.("timeZone")||["Asia/Taipei","Asia/Tokyo","Europe/London","America/New_York"];
    for(const name of ["UTC",...names])zoneList.append(new Option(name,name));
  }
}
const addZone=button("＋ "+zoneText[0],()=>{
  loadZoneList();
  clearSlots();
  const row=element("div"), pair=element("div",undefined,"free-pair");
  const field=(parent,title,type,value)=>{
    const label=element("label"), input=element("input");
    input.type=type;input.required=true;input.value=value;
    label.append(element("span",title),input);parent.append(label);
    return input;
  };
  const zone=field(row,zoneText[2],"text","");
  zone.setAttribute("list",zoneList.id);zone.placeholder="Asia/Tokyo";zone.maxLength=128;
  const start=field(pair,freeText[3],"time","09:00"),end=field(pair,freeText[4],"time","18:00");
  start.oninput=end.oninput=()=>end.setCustomValidity(start.value>=end.value?breakText[2]:"");
  const label=element("label",undefined,"all-day"),weekends=element("input");
  weekends.type="checkbox";label.append(weekends,element("span",zoneText[3]));
  const read=()=>({zone:zone.value.trim(),start:start.value,end:end.value,weekends:weekends.checked});
  participants.push(read);
  const remove=button(zoneText[4],()=>{
    participants.splice(participants.indexOf(read),1);
    row.remove();clearSlots();addZone.disabled=false;
    zoneLabel.hidden=!participants.length;addZone.focus();
  },"outline");
  row.append(pair,label,remove);zoneRows.append(row);
  zoneLabel.hidden=false;addZone.disabled=participants.length>=12;
  zone.focus();
},"outline");
addZone.id="add-zone";zoneRows.id="zone-rows";
addBreak.after(zoneList,zoneLabel,zoneRows,addZone);
$("free-form").oninput=()=>{clearSlots();validateDays();};
$("free-from").onchange=()=>{
  if($("free-to").value<$("free-from").value)$("free-to").value=$("free-from").value;
  syncExceptionDates();
};
$("free-to").onchange=syncExceptionDates;
$("free-form").onsubmit=e=>{
  e.preventDefault();
  if(busy || $("free-submit").disabled)return;
  clearSlots();
  findSlots({op:"calendar_availability",...(moving?{reschedule_id:moving.id,revision:moving.revision}:{}),from:$("free-from").value,to:$("free-to").value,
    start:$("free-start").value,end:$("free-end").value,minutes:Number($("duration").value),
    ...(exceptions.childElementCount?{exceptions:readExceptions()}:{}),
    breaks:Array.from(breaks.children,row=>{
      const [start,end]=row.querySelectorAll("input");
      const weekdays=breakDays(row);
      return {start:start.value,end:end.value,...(weekdays.length===7?{}:{weekdays})};
    }),
    ...(participants.length?{meeting:{calendar_zone:calendarZone,participants:participants.map(read=>read())}}:{}),
    ...($("fixed-slots").checked?{fixed_slots:true}:{}),
    ...($("fixed-slots").checked && $("all-starts").checked?{all_starts:true}:{}),
    ...($("common-only").checked?{common_only:true}:{}),
    ...(afterBuffer.value==="" ? {buffer_minutes:Number($("buffer").value)} : {
      buffer_before_minutes:Number($("buffer").value),buffer_after_minutes:afterBuffer.valueAsNumber
    }),
    align_minutes:Number($("align").value),
    ...(workdays.checked?{weekdays_only:true}:{weekdays:chosenDays()}),
    point_minutes:Number($("point").value),ignore_all_day:$("ignore-day").checked});
};
async function findSlots(query){
  if(busy)return;
  setSearching(true);
  try {
    const data=JSON.parse(await host.postMessage(JSON.stringify(query)));
    if(data.error==="calendar_changed"){clearSlots();note.textContent=conflict;return;}
    if(!Array.isArray(data.slots)||!data.revision)throw Error();
    if(query.common_only && !query.offset && data.slots.length){
      if(!Array.isArray(data.common_dates)||!data.common_dates.length)throw Error();
      for(const date of data.common_dates)commonDate.add(new Option(date,date));
      commonPicker.hidden=false;
    }
    const firstNew=slots.childElementCount;
    for(const slot of data.slots){
      const item=button((query.common_only?"":slot.date+" · ")+slot.time+"–"+slot.end,()=>{
        if(busy)return;
        const date=query.common_only?commonDate.value:slot.date;
        const move=moving;
        closeFinder();
        if(move){
          slotRevision=data.revision;
          $("end").value=slot.suggested_end;
          lastTime=slot.time;
          setEventWhen(false,date,slot.time);
          $("when").focus();
        }else editor({...slot,date,end:slot.suggested_end},data.revision);
      },"outline");
      item.append(element("small",slot.minutes+" "+freeText[11]));
      const row=element("div"),box=element("input");
      box.type="checkbox";
      Object.assign(box.dataset,{date:slot.date,start:slot.time,end:slot.suggested_end});
      const range=slot.time+"–"+slot.suggested_end;
      box.setAttribute("aria-label",(query.common_only?"":slot.date+" ")+range);
      box.onchange=refreshProposal;
      if(slot.end!==slot.suggested_end)item.lastChild.textContent=range+" · "+query.minutes+" "+freeText[11];
      row.append(box,item);slots.append(row);
    }
    copyProposal.onclick=()=>copyTimes(query,data.revision);
    note.textContent=data.total?slots.childElementCount+" / "+data.total:freeText[9];
    more.hidden=data.next_offset==null;
    more.onclick=()=>findSlots({...query,offset:data.next_offset,revision:data.revision});
    slots.children[firstNew]?.scrollIntoView({block:"center"});
  }catch{note.textContent=freeText[12];}
  finally{
    setSearching(false);
    if(finder.open && !slots.childElementCount)note.scrollIntoView({block:"nearest"});
  }
}
const agendaStyle=element("style",`#agenda-share{width:min(460px,94%);max-height:92vh;overflow:auto}
#agenda-share .controls{flex-wrap:wrap;gap:8px}
#agenda-fields{border:none;padding:0;margin:0;min-width:0}
#agenda-items{max-height:32vh;overflow:auto;margin:10px 0}
#agenda-items label{display:flex;align-items:start;gap:9px;overflow-wrap:anywhere;padding:5px;margin:0}
#agenda-items label:hover{background:var(--tint)}
#agenda-items input{flex:none;width:18px;height:18px;min-height:0;accent-color:var(--accent);margin:1px}
#agenda-info,#agenda-hint{font-size:.88em;color:var(--dim)}
#agenda-subject{display:block;margin:6px 0}
#ics-mode{background:var(--tint);padding:10px 12px;border-radius:9px;font-size:.91em}
#ics-mode label{margin:0;min-width:0}
#ics-mode label+label{margin-top:9px}
#ics-mode input,#ics-mode select{min-width:0;color:inherit}
#ics-mode small{display:block;margin-top:5px;color:var(--dim)}
`);
document.head.append(agendaStyle);
document.body.insertAdjacentHTML("beforeend",`<dialog id="agenda-share" aria-labelledby="agenda-title">
<fieldset id="agenda-fields"><h2 id="agenda-title"></h2>
<select id="agenda-scope"></select><p id="agenda-hint"></p>
<div id="agenda-items"></div><strong id="agenda-subject"></strong>
<textarea id="agenda-body" readonly hidden rows="6"></textarea>
<div id="ics-mode" hidden>
<label class="all-day"><input id="ics-fixed" type="checkbox"><span id="ics-label"></span></label>
<label id="ics-source" hidden><span></span><input id="ics-zone" list="zone-list" maxlength="128" autocomplete="off" spellcheck="false"></label>
<label id="ics-repeat" hidden><span></span><select id="ics-fold"></select></label>
<small id="ics-help"></small>
</div>
<p id="agenda-info" role="status"></p>
<div class="controls"><button id="agenda-close" class="outline"></button><button id="agenda-export" class="outline"></button><button id="agenda-preview" class="outline"></button><button id="agenda-copy" class="primary" hidden></button></div>
</fieldset></dialog>
`);
const agendaLabels=({
  zh:["行程摘要","勾選最多 12 筆行程，僅顯示符合目前篩選的項目。","預覽","複製內文","當日","當月"],
  ja:["予定一覧","現在の絞り込み結果から最大12件を選択します。","プレビュー","本文をコピー","選択日","選択月"],
  ko:["일정 요약","현재 필터에 맞는 일정 중 최대 12개를 선택하세요.","미리 보기","본문 복사","선택한 날","선택한 달"]
})[lang.split("-")[0]]||["Agenda email","Select up to 12 events from the filtered list.","Preview","Copy body","Selected day","Selected month"];
const share=$("agenda-share"), choices=$("agenda-items"), scope=$("agenda-scope"),
  inspect=$("agenda-preview"), copyBody=$("agenda-copy"), bodyField=$("agenda-body"), info=$("agenda-info");
$("agenda-open").textContent=$("agenda-title").textContent=agendaLabels[0];
$("agenda-hint").textContent=agendaLabels[1];
$("agenda-close").textContent=t[20];
$("agenda-close").onclick=()=>share.close();
scope.setAttribute("aria-label",agendaLabels[0]);
copyBody.textContent=bodyField.ariaLabel=agendaLabels[3];
const icsLabels=({
  zh:["匯出 .ics","日曆檔已儲存","檔名已存在，請使用其他名稱。","請使用 .ics 副檔名。"],
  ja:[".ics を書き出す","カレンダーを保存しました","別のファイル名を指定してください。","拡張子を .ics にしてください。"],
  ko:[".ics 내보내기","캘린더를 저장했습니다","다른 파일 이름을 사용하세요.",".ics 확장자를 사용하세요."]
})[lang.split("-")[0]]||["Export .ics","Calendar file saved","File exists. Choose another name.","Use the .ics extension."];
const exportIcs=$("agenda-export");
const zoneExport=({
  zh:["匯出 .ics 時固定同一時刻","各地匯入後會看到相同的鐘面時間。","依來源時區換算為 UTC，全天行程保留原日期。","行程的來源時區","重複時段","請選擇","第一次","第二次","請輸入有效的城市或時區。","這個時間不存在，請調整行程或時區。","這個時間出現兩次，請選擇要匯出的時刻。"],
  ja:[".ics の時刻を世界共通にする","各地で同じ時計の時刻を表示します。","元の時間帯から UTC に変換します。終日予定の日付は変わりません。","予定の元の時間帯","重複する時刻","選択してください","1 回目","2 回目","都市または時間帯を確認してください。","存在しない時刻です。予定または時間帯を確認してください。","同じ時刻が 2 回あります。どちらかを選択してください。"],
  ko:[".ics에서 같은 시점으로 고정","모든 지역에서 같은 시각으로 표시됩니다.","원래 시간대에서 UTC로 변환합니다. 종일 일정은 날짜를 유지합니다.","일정의 원래 시간대","반복 시간","선택하세요","첫 번째","두 번째","도시 또는 시간대를 확인하세요.","존재하지 않는 시간입니다. 일정 또는 시간대를 조정하세요.","두 번 나타나는 시간입니다. 하나를 선택하세요."]
})[lang.split("-")[0]]||["Keep the same instant in .ics","Imported events use the same clock time in each location.","Convert to UTC from the source zone. All-day dates stay unchanged.","Event source time zone","Repeated hour","Choose an occurrence","First","Second","Enter a valid city or time zone.","Time does not exist. Check the event or zone.","Time occurs twice. Choose an occurrence."];
const fixed=$("ics-fixed"),sourceZone=$("ics-zone"),fold=$("ics-fold");
$("ics-label").textContent=zoneExport[0];
$("ics-source").firstElementChild.textContent=zoneExport[3];
$("ics-repeat").firstElementChild.textContent=zoneExport[4];
["","earlier","later"].forEach((value,i)=>fold.add(new Option(zoneExport[5+i],value)));
function resetFold(){
  $("ics-repeat").hidden=true;
  fold.value=info.textContent="";
}
function refreshZone(){
  resetFold();
  $("ics-source").hidden=!fixed.checked;
  $("ics-help").textContent=zoneExport[fixed.checked?2:1];
  if(fixed.checked)loadZoneList();
}
fixed.onchange=refreshZone;
sourceZone.oninput=resetFold;
fold.onchange=()=>{info.textContent="";};
function exportProblem(result){
  const at=[result.date,result.time].filter(Boolean).join(" ");
  const problem={invalid_zone:8,nonexistent_time:9,ambiguous_time:10}[result.error];
  info.textContent=problem?[at,zoneExport[problem]].filter(Boolean).join(" · "):
    result.error==="calendar_changed"?conflict:result.error==="exists"?icsLabels[2]:
    result.error==="extension"?icsLabels[3]:t[25];
  if(result.error==="ambiguous_time")$("ics-repeat").hidden=false;
}
exportIcs.textContent=icsLabels[0];
exportIcs.onclick=async()=>{
  if(busy || !calendarRevision)return;
  const ids=Array.from(choices.querySelectorAll(":checked"),e=>e.value);
  if(!ids.length)return;
  busy=$("agenda-fields").disabled=true;
  info.textContent="";
  try{
    const request={revision:calendarRevision,icalendar:{ids}};
    if(fixed.checked&&!$("ics-mode").hidden){
      request.icalendar.calendar_zone=sourceZone.value.trim();
      if(fold.value)request.icalendar.fold=fold.value;
      // 先檢查時區與夏令時間，避免使用者選好檔名後才發現時刻有歧義。
      const check=JSON.parse(await host.postMessage(JSON.stringify({op:"calendar_query",...request})));
      if(check.error)return exportProblem(check);
      if(!check.icalendar||check.revision!==calendarRevision)throw Error();
    }
    const reply=await host.postMessage("ics\n"+JSON.stringify(request));
    if(reply==="C")return;
    const result=JSON.parse(reply);
    if(result.saved)info.textContent=icsLabels[1];
    else exportProblem(result);
  }catch{info.textContent=t[25];}
  finally{busy=$("agenda-fields").disabled=false;}
};
function updateSelection(){
  $("ics-mode").hidden=!choices.querySelector("input[data-timed]:checked");
  const count=choices.querySelectorAll(":checked").length;
  exportIcs.disabled=inspect.disabled=!count;
  inspect.textContent=agendaLabels[2]+" ("+count+"/12)";
  for(const box of choices.querySelectorAll("input"))box.disabled=!box.checked && count>=12;
  copyBody.hidden=bodyField.hidden=true;
  bodyField.value=info.textContent=$("agenda-subject").textContent="";
}
function listAgenda(){
  choices.replaceChildren();
  for(const [day,list] of visibleDays){
    if(!day.startsWith(scope.value))continue;
    choices.append(element("strong",day));
    for(const e of list){
      const label=element("label"),box=element("input");
      box.type="checkbox";box.value=e.id;
      if(e.time)box.dataset.timed="true";
      label.append(box,element("span",(e.end?e.time+"–"+e.end:e.time||t[15])+" · "+e.title));
      choices.append(label);
    }
  }
  if(!choices.childElementCount)choices.append(element("p",t[14],"dim"));
  choices.scrollTop=0;
  updateSelection();
}
choices.onchange=()=>{resetFold();updateSelection();};
scope.onchange=listAgenda;
$("agenda-open").onclick=()=>{
  if(busy)return;
  const day=key(selected),month=day.slice(0,7);
  scope.replaceChildren(new Option(agendaLabels[4]+" · "+day,day),new Option(agendaLabels[5]+" · "+month,month));
  scope.selectedIndex=mode===5?1:0;
  fixed.checked=false;
  sourceZone.value=calendarZone;
  refreshZone();
  listAgenda();
  share.showModal();
};
share.oncancel=e=>{if(busy)e.preventDefault();};
async function prepareAgenda(copy){
  if(busy)return;
  const ids=Array.from(choices.querySelectorAll(":checked"),e=>e.value);
  if(!ids.length || !calendarRevision)return;
  busy=$("agenda-fields").disabled=true;
  updateSelection();
  try{
    const result=JSON.parse(await host.postMessage(JSON.stringify({op:"calendar_query",revision:calendarRevision,summary:{locale:proposalLocale,ids}})));
    if(result.error==="calendar_changed"){info.textContent=conflict;return;}
    if(result.revision!==calendarRevision||!result.draft?.body)throw Error();
    $("agenda-subject").textContent=result.draft.subject;
    bodyField.value=result.draft.body;
    copyBody.hidden=bodyField.hidden=false;
    if(copy){
      if(await host.postMessage("clip\n"+bodyField.value)!=="OK")throw Error();
      info.textContent=copiedLabel;
    }
  }catch{info.textContent=bodyField.value?manualLabel:t[25];}
  finally{busy=$("agenda-fields").disabled=false;}
  if(!bodyField.hidden){
    bodyField.scrollIntoView({block:"nearest"});
    if(info.textContent===manualLabel)bodyField.select();
  }
}
inspect.onclick=()=>prepareAgenda(false);
copyBody.onclick=()=>prepareAgenda(true);
// 匯入只送出預覽過的內容與已選序號。依照日曆版本重新核對後，整批一次寫入。
{
  const labels=({
    zh:["匯入 .ics","選取檔案","貼上日曆文字","僅匯入行程名稱與時間，不寄出邀請。最多 128 筆、64 KiB。","全選可匯入的行程","已選","已存在或重複","與其他行程重疊","略過","跨日行程","重複規則","已取消","無法判定夏令時間","無法辨識時區","含秒數","無法辨識的行程","請確認日曆格式及大小。","日曆或來源已變更，請重新預覽。","已匯入","剩餘可新增","匯入所選","不支援以時長指定結束時間","已匯入，請重新整理日曆。"],
    ja:[".ics を読み込む","ファイルを選択","テキストを貼り付け","件名と日時だけを読み込みます。招待は送信しません。最大128件、64 KiB。","読み込める予定をすべて選択","選択済み","重複","時間の重複","除外","複数日の予定","繰り返し","取消済み","夏時間の曖昧な時刻","不明な時間帯","秒単位","無効な予定","形式とサイズを確認してください。","変更があります。再度プレビューしてください。","読み込み済み","残り","選択を読み込む","期間指定は未対応","読み込み済みです。更新してください。"],
    ko:[".ics 가져오기","파일 선택","텍스트 붙여넣기","제목과 시간만 가져오며 초대를 보내지 않습니다. 최대 128개, 64 KiB.","가져올 수 있는 일정 모두 선택","선택","중복","시간 겹침","제외","여러 날 일정","반복 규칙","취소됨","일광 절약 시간 오류","알 수 없는 시간대","초 단위","잘못된 일정","형식과 크기를 확인하세요.","변경되었습니다. 다시 미리 보세요.","가져옴","남은 공간","선택 항목 가져오기","기간 지정 미지원","가져왔습니다. 새로 고치세요."]
  })[lang.split("-")[0]]||["Import .ics","Choose file","Paste calendar text","Imports titles and times only. No invitations sent. Up to 128 events and 64 KiB.","Select all available events","Selected","Duplicate","Overlapping time","Skipped","Multiple days","Recurrence rule","Cancelled","Ambiguous or missing local time","Unknown time zone","Seconds","Invalid event","Check calendar format and size.","Calendar or source changed. Preview again.","Imported","Space left","Import selected","Duration not supported","Imported. Refresh the calendar."];
  const dialog=$("ics-import"), fields=$("import-fields"), source=$("import-text"), zone=$("import-zone"),
    category=$("import-category"), rows=$("import-rows"), all=$("import-all"), status=$("import-status"),
    apply=$("import-apply"), preview=$("import-preview"), picker=$("import-file");
  for(const [id,text] of Object.entries({"import-open":labels[0],"import-title":labels[0],"import-file":labels[1],
      "import-label":labels[2],"import-help":labels[3],"import-all-label":labels[4],"import-preview":agendaLabels[2],
      "import-cancel":t[20],"import-apply":labels[20],"import-category-label":t[19],"import-zone-label":zoneText[1]}))
    $(id).textContent=text;
  for(let i=0;i<4;i++)category.add(new Option(t[9+i],String(i)));
  const reasons={multi_day:9,recurrence:10,cancelled:11,dst:12,invalid_zone:13,zone_required:13,seconds:14,duration:21};
  let current=null;
  function clear(){
    current=null;
    rows.replaceChildren();
    $("import-review").hidden=apply.disabled=true;
    status.textContent="";
    status.className="";
    preview.disabled=!source.value.trim();
  }
  function warn(message){
    status.textContent=message;
    status.className="warning";
  }
  const options=()=>({icalendar:source.value,category:Number(category.value),calendar_zone:zone.value.trim()});
  const checked=()=>Array.from(rows.querySelectorAll("input:checked"),box=>Number(box.value));
  function selection(){
    const n=checked().length;
    all.disabled=!current.ready;
    all.checked=n>0&&n===current.ready;
    all.indeterminate=n>0&&n<current.ready;
    apply.disabled=!n||n>current.capacity;
    status.className=n>current.capacity?"warning":"";
    status.textContent=labels[5]+" "+n+" / "+current.rows.length+" · "+labels[8]+" "+(current.rows.length-current.ready)
      +(current.capacity<current.ready?" · "+labels[19]+" "+current.capacity:"");
  }
  function show(result){
    current=result;
    $("import-source").open=false;
    $("import-review").hidden=false;
    for(const entry of result.rows){
      const row=element("label",undefined,"all-day"), box=element("input");
      box.type="checkbox";box.id="import-row-"+entry.index;box.value=String(entry.index);
      box.disabled=entry.status!=="ready";
      box.checked=!box.disabled&&!entry.overlap;
      row.htmlFor=box.id;
      const name=element("span",entry.title || "#"+entry.index);
      if(entry.date)name.append(element("small",entry.date+" · "+(entry.time||t[15])+(entry.end?" – "+entry.end:"")));
      if(box.disabled||entry.overlap){
        const note=entry.overlap?labels[7]:entry.status==="duplicate"?labels[6]:labels[reasons[entry.reason]??15];
        name.append(element("small",note,entry.overlap?"warning":""));
      }
      row.append(box,name);rows.append(row);
    }
    selection();
  }
  async function inspectSource(choose){
    if(busy)return;
    if(!choose&&!zone.reportValidity())return;
    busy=fields.disabled=true;
    try{
      if(choose){
        const raw=await host.postMessage("ics-open");
        if(raw==="C")return;
        const file=JSON.parse(raw);
        if(typeof file.icalendar!=="string")throw Error();
        source.value=file.icalendar;
      }
      clear();
      if(!zone.value.trim())return warn(zoneExport[8]);
      const data=JSON.parse(await host.postMessage(JSON.stringify({op:"calendar_import_preview",...options()})));
      if(data.error==="invalid_zone")return warn(zoneExport[8]);
      if(!Array.isArray(data.rows))throw Error();
      show(data);
    }catch{clear();$("import-source").open=true;warn(labels[16]);}
    finally{busy=fields.disabled=false;}
  }
  source.oninput=zone.oninput=category.onchange=clear;
  rows.onchange=selection;
  all.onchange=()=>{
    for(const box of rows.querySelectorAll("input:not(:disabled)"))box.checked=all.checked;
    selection();
  };
  $("import-open").onclick=()=>{
    if(busy)return;
    zone.value=calendarZone;category.value="0";loadZoneList();
    $("import-source").open=true;clear();dialog.showModal();
  };
  picker.onclick=()=>inspectSource(true);
  preview.onclick=()=>inspectSource(false);
  $("import-cancel").onclick=()=>dialog.close();
  dialog.oncancel=e=>{if(busy)e.preventDefault();};
  dialog.onclose=()=>{source.value="";clear();};
  $("import-form").onsubmit=async e=>{
    e.preventDefault();
    if(busy||!current||apply.disabled)return;
    busy=fields.disabled=true;
    let saved=false;
    try{
      const result=JSON.parse(await host.postMessage(JSON.stringify({op:"calendar_import",...options(),
          preview:current.preview,revision:current.revision,indices:checked()})));
      if(result.error==="calendar_changed"||result.error==="source_changed"){clear();warn(labels[17]);return;}
      if(!result.created||!result.events?.length)throw Error();
      saved=true;
      dialog.close();
      await request({op:"list"});
      selected=new Date(result.events[0].date+"T12:00:00");
      draw();
      $("status").textContent=labels[18]+" · "+countLabel(result.created);
    }catch{
      if(saved)$("status").textContent=labels[22];
      else{clear();warn(t[25]);}
    }finally{busy=fields.disabled=false;}
  };
}

draw();reload();
