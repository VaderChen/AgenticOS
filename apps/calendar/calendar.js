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
  validateEnd();
}
$("all-day").onchange=()=>{
  const [date,time]=$("when").value.split("T");
  if(time)lastTime=time;
  setEventWhen($("all-day").checked,date || key(selected),lastTime || "09:00");
};
let slotRevision;
function editor(event,revision) {
  if(busy)return;
  slotRevision=revision;
  activeId=event?.id || "";pendingDelete=false;
  $("edit-title").textContent=activeId?t[23]:t[6];
  $("name").value=event?.title || "";lastTime=event?.time || "";
  $("end").value=event?.end || "";
  setEventWhen(!lastTime,event?.date || key(selected),lastTime);
  $("category").value=String(event?.category || 0);
  $("remove").hidden=!activeId;$("remove").textContent=t[22];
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
  if(activeId)payload.previous=events.find(e=>e.id===activeId);
  try {await request(payload);selected=new Date(event.date+"T12:00:00");$("editor").close();draw();}
  catch(err) { $("status").textContent=$("edit-title").textContent=err.message===conflict?conflict:t[25]; }
  finally {fields.forEach(n=>n.disabled=false);$("end").disabled=$("end-field").hidden;busy=false;}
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
  zh:["行程前後緩衝（分鐘）","開始時間對齊","只查週一至週五","不對齊"],
  ja:["前後の余裕（分）","開始時刻の間隔","月曜から金曜のみ","指定なし"],
  ko:["일정 전후 여유(분)","시작 시간 간격","월요일부터 금요일만","제한 없음"]
})[lang.split("-")[0]]||["Buffer each side (min)","Align start times","Monday to Friday only","No rounding"];
["buffer","align","weekdays"].forEach((id,i)=>$(id+"-label").textContent=scheduling[i]);
for(const n of [1,5,10,15,20,30,60])$("align").add(new Option(n===1?scheduling[3]:n+" "+freeText[11],String(n)));
$("free-submit").textContent=freeText[8];
$("free-close").textContent=t[20];
more.textContent=freeText[10];
function clearSlots(){
  slots.replaceChildren();more.hidden=true;more.onclick=null;note.textContent="";
}
$("find-free").onclick=()=>{
  if(busy)return;
  clearSlots();
  $("free-from").value=$("free-to").value=key(selected);
  finder.showModal();
};
$("free-close").onclick=()=>finder.close();
finder.oncancel=e=>{if(busy)e.preventDefault();};
$("free-form").oninput=clearSlots;
$("free-from").onchange=()=>{
  if($("free-to").value<$("free-from").value)$("free-to").value=$("free-from").value;
};
$("free-form").onsubmit=e=>{
  e.preventDefault();
  if(busy)return;
  clearSlots();
  findSlots({op:"calendar_availability",from:$("free-from").value,to:$("free-to").value,
    start:$("free-start").value,end:$("free-end").value,minutes:Number($("duration").value),
    buffer_minutes:Number($("buffer").value),align_minutes:Number($("align").value),
    weekdays_only:$("free-weekdays").checked,point_minutes:Number($("point").value),ignore_all_day:$("ignore-day").checked});
};
async function findSlots(query){
  if(busy)return;
  busy=$("free-fields").disabled=more.disabled=true;
  try {
    const data=JSON.parse(await host.postMessage(JSON.stringify(query)));
    if(data.error==="calendar_changed"){clearSlots();note.textContent=conflict;return;}
    if(!Array.isArray(data.slots)||!data.revision)throw Error();
    for(const slot of data.slots){
      const item=button(slot.date+" · "+slot.time+"–"+slot.end,()=>{
        if(busy)return;
        finder.close();
        editor({...slot,end:slot.suggested_end},data.revision);
      },"outline");
      item.append(element("small",slot.minutes+" "+freeText[11]));
      slots.append(item);
    }
    note.textContent=data.total?slots.childElementCount+" / "+data.total:freeText[9];
    more.hidden=data.next_offset==null;
    more.onclick=()=>findSlots({...query,offset:data.next_offset,revision:data.revision});
  }catch{note.textContent=freeText[12];}
  finally{busy=$("free-fields").disabled=more.disabled=false;}
}
draw();reload();
