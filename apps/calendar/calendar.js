"use strict";
const lang=navigator.language || "en", $=id=>document.getElementById(id);
const words={
 zh:["日曆","日","週","月","年","行程","新增行程","今天","我的日曆","個人行程","團隊專案","會議與討論","生日與節日","當日行程","沒有行程","全天","行程名稱","日期","時間","日曆分類","取消","儲存","刪除","編輯行程","本機日曆","無法讀寫日曆","上一期","下一期","確認刪除","尚有未儲存的行程"],
 en:["Calendar","Day","Week","Month","Year","Agenda","Add event","Today","Calendars","Personal","Projects","Meetings","Celebrations","Daily agenda","No events","All day","Event title","Date","Time","Calendar","Cancel","Save","Delete","Edit event","Local calendar","Could not access calendar","Previous","Next","Confirm delete","An event is still open"],
 ja:["カレンダー","日","週","月","年","予定","予定を追加","今日","カレンダー","個人","プロジェクト","会議","記念日","当日の予定","予定なし","終日","予定名","日付","時刻","分類","取消","保存","削除","予定を編集","ローカルカレンダー","カレンダーを開けません","前へ","次へ","削除を確認","編集中の予定があります"],
 ko:["달력","일","주","월","년","일정","일정 추가","오늘","내 달력","개인","프로젝트","회의","기념일","하루 일정","일정 없음","종일","일정 이름","날짜","시간","분류","취소","저장","삭제","일정 편집","로컬 달력","달력 접근 실패","이전","다음","삭제 확인","편집 중인 일정이 있습니다"]
};
const t=words[lang.split("-")[0]] || words.en;
document.documentElement.lang=lang;
const colors=["#3373ae","#237c76","#ad544a","#8154a6"];
const host=window.webkit?.messageHandlers?.documentEditor;
const fmt=options=>new Intl.DateTimeFormat(lang,options);
const monthFmt=fmt({year:"numeric",month:"long"}), dayFmt=fmt({weekday:"short",month:"short",day:"numeric"}), weekFmt=fmt({weekday:"short"});
const today=()=>new Date(new Date().setHours(12,0,0,0));
let selected=today(), mode=3, events=[], activeId="", busy=false, pendingDelete=false;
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
  if(!Array.isArray(data.events))throw Error(t[25]);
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
}
$("all-day").onchange=()=>{
  const [date,time]=$("when").value.split("T");
  if(time)lastTime=time;
  setEventWhen($("all-day").checked,date || key(selected),lastTime || "09:00");
};
function editor(event) {
  activeId=event?.id || "";pendingDelete=false;
  $("edit-title").textContent=activeId?t[23]:t[6];
  $("name").value=event?.title || "";lastTime=event?.time || "";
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
  fields.forEach(n=>n.disabled=true);
  try {await request(op==="delete"?{op,id:activeId}:{op,event});selected=new Date(event.date+"T12:00:00");$("editor").close();draw();}
  catch { $("status").textContent=t[25];$("edit-title").textContent=t[25]; }
  finally {fields.forEach(n=>n.disabled=false);busy=false;}
}
function entries(list,container) {
  container.replaceChildren();
  if(!list.length){container.append(element("li",t[14],"dim"));return;}
  for(const e of list) {
    const row=element("li"), item=button("",()=>editor(e));
    item.append(element("small",e.time || t[15]),document.createTextNode(e.title));setTag(item,e.category);row.append(item);container.append(row);
  }
}
function pick(d){selected=d;draw();}
function draw() {
  const start=first(), todayKey=key(today()), selectedKey=key(selected);
  const byDate=new Map();
  const query=$("search").value.trim().toLocaleLowerCase(lang);
  for(const event of events)if(filters.has(event.category) && (!query || event.title.toLocaleLowerCase(lang).includes(query))){
    if(!byDate.has(event.date))byDate.set(event.date,[]);byDate.get(event.date).push(event);
  }
  $("mini-title").textContent=monthFmt.format(start);
  $("period").textContent=mode===4?String(selected.getFullYear()):mode===1?dayFmt.format(selected):monthFmt.format(start);
  Array.from($("views").children).forEach((b,i)=>b.setAttribute("aria-pressed",String(mode===i+1)));
  $("mini").replaceChildren();$("grid").replaceChildren();$("detail").replaceChildren();
  const firstVisible=shift(start,-start.getDay());
  const daysInMonth=at(start.getFullYear(),start.getMonth()+1,0).getDate();
  const cells=Math.ceil((start.getDay()+daysInMonth)/7)*7;
  for(let d=0;d<7;d++)$("mini").append(element("span",weekFmt.format(shift(firstVisible,d)),"dim"));
  for(let i=0;i<cells;i++){
    const d=shift(firstVisible,i), item=button(String(d.getDate()),()=>pick(d),d.getMonth()===start.getMonth()?"":"outside");
    item.setAttribute("aria-label",dayFmt.format(d));item.setAttribute("aria-pressed",String(key(d)===selectedKey));$("mini").append(item);
  }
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
      cell.append(dateButton);
      for(const e of dayEvents.slice(0,mode===2?dayEvents.length:2)){
        const chip=button([e.time,e.title].filter(Boolean).join(" "),()=>editor(e),"event-chip");chip.title=chip.textContent;setTag(chip,e.category);cell.append(chip);
      }
      if(mode===3 && dayEvents.length>2)cell.append(button("+"+(dayEvents.length-2),()=>{mode=1;pick(date);}));
      $("grid").append(cell);
    }
  } else if(mode===4){
    const years=element("div",undefined,"years");
    for(let i=0;i<12;i++){const d=at(selected.getFullYear(),i,1);years.append(button(fmt({month:"long"}).format(d),()=>{mode=3;pick(d);}));}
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
for(let i=0;i<7;i++)$("weekdays").append(element("span",weekFmt.format(at(2023,0,1+i))));
$("prev").ariaLabel=t[26];$("next").ariaLabel=t[27];$("prev").onclick=()=>navigate(-1);$("next").onclick=()=>navigate(1);
$("today").onclick=()=>pick(today());$("add").onclick=()=>editor();$("cancel").onclick=()=>$("editor").close();
$("form").onsubmit=e=>{e.preventDefault();change("save");};
$("editor").oncancel=e=>{if(busy)e.preventDefault();};
$("remove").onclick=()=>{if(pendingDelete)change("delete");else{pendingDelete=true;$("remove").textContent=t[28];}};
window.addEventListener("agenticos-editor-close",()=>{if($("editor").open)$("status").textContent=t[29];host?.postMessage($("editor").open || busy?"stay":"close");});
const searchLabel={zh:"搜尋行程",en:"Search events",ja:"予定を検索",ko:"일정 검색"}[lang.split("-")[0]] || "Search events";
$("search").placeholder=$("search").ariaLabel=searchLabel;$("search").oninput=draw;
draw();request({op:"list"}).then(draw).catch(()=>{$("status").textContent=t[25];});
