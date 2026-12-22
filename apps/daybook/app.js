"use strict";
(()=>{
const $=id=>document.getElementById(id),host=window.webkit?.messageHandlers?.documentEditor;
const strings={
 title:["今日總覽","Day Overview","今日の予定","오늘의 일정"],
 all:["全部","All","すべて","전체"],
 today:["今天","Today","今日","오늘"],
 upcoming:["接下來","Upcoming","今後","예정"],
 overdue:["已逾期","Overdue","期限超過","기한 지남"],
 refresh:["重新整理","Refresh","更新","새로고침"],
 copy:["複製本頁","Copy page","ページをコピー","페이지 복사"],
 copied:["已複製本頁","Page copied","コピーしました","복사했습니다"],
 source:["資料來源","Source","対象","출처"],
 any:["全部來源","All sources","すべて","모든 출처"],
 period:["期間","From today","期間","기간"],
 days:["含今天 {0} 天","{0} days","今日から{0}日間","오늘부터 {0}일"],
 calendar:["日曆","Calendar","カレンダー","캘린더"],
 tasks:["待辦事項","Tasks","タスク","할 일"],
 occasions:["紀念日與倒數","Occasions & Countdowns","記念日とカウントダウン","기념일과 디데이"],
 occasion:["重要日子","Special date","大切な日","특별한 날"],
 habits:["習慣追蹤","Habit Tracker","習慣トラッカー","습관 추적"],
 checkIn:["打卡","Check in","達成を記録","완료 기록"],
 lending:["物品借還","Item Lending","物品貸借","물품 대여"],
 inventory:["物品庫存","Inventory","在庫管理","재고 관리"],
 search:["搜尋","Search","検索","검색"],
 apply:["查詢","Find","絞り込み","조회"],
 placeholder:["標題、對方、位置或批號","Title, person, location or lot","件名、相手、場所、ロット","제목, 상대방, 위치, 로트"],
 next:["下一頁","Next page","次のページ","다음 페이지"],
 prev:["上一頁","Previous page","前のページ","이전 페이지"],
 later:["後七天","Next seven days","次の7日間","다음 7일"],
 earlier:["前七天","Previous seven days","前の7日間","이전 7일"],
 count:["{0} 筆","{0} items","{0} 件","{0}건"],
 conflict:["重疊","Overlap","重複","겹침"],
 star:["重要","Important","重要","중요"],
 allDay:["全天","All day","終日","하루 종일"],
 due:["到期","Due","期限","기한"],
 expire:["到期庫存","Expiring stock","在庫期限","재고 만료"],
 expired:["已過期","Expired","期限切れ","만료됨"],
 lent:["借給 {0}","Lent to {0}","貸出先 {0}","{0}에게 빌려줌"],
 borrowed:["向 {0} 借入","Borrowed from {0}","借入先 {0}","{0}에게 빌림"],
 left:["未還 {0}","Outstanding {0}","未返却 {0}","미반납 {0}"],
 batch:["批號 {0}","Lot {0}","ロット {0}","로트 {0}"],
 open:["開啟{0}","Open {0}","{0}を開く","{0} 열기"],
 empty:["沒有符合的項目","No matching items","該当する項目はありません","일치하는 항목이 없습니다"],
 hint:["可切換日期、資料來源或清除搜尋。","Try another day or source, or clear your search.","日付や対象を変更するか、検索を解除してください。","날짜나 출처를 바꾸거나 검색을 지우세요."],
 error:["讀取失敗，請重新整理。","Could not load. Refresh to retry.","読み込めません。更新してください。","불러오지 못했습니다. 새로고침하세요."],
 partial:["未能讀取 {0}，清單不完整。","Incomplete list. Unavailable sources include {0}.","{0}を読み込めず、一覧に含まれていません。","{0}을 불러오지 못해 목록에서 제외했습니다."],
 changed:["資料或日期已變更，已回到第一頁。","Data or date changed. Back on page one.","データまたは日付が変わったため先頭に戻りました。","자료 또는 날짜가 변경되어 첫 페이지로 돌아갔습니다."],
 long:["請縮短搜尋文字。","Shorten your search.","検索語を短くしてください。","검색어를 줄여 주세요."],
 failed:["操作未完成","Action failed","操作できませんでした","작업 실패"]
};
const lang=["zh","en","ja","ko"].indexOf(navigator.language.split("-")[0]);
const locale=lang<0?"en":navigator.language;
const t=(key,arg)=>key==="count"&&arg===1&&(lang<0||lang===1)?"1 item":
 strings[key][lang<0?1:lang].replace("{0}",()=>arg);
document.documentElement.lang=locale;
document.title=t("title");
for(const node of document.querySelectorAll("[data-t]"))node.textContent=t(node.dataset.t);
for(const key of ["prev","next","earlier","later"])$(key).setAttribute("aria-label",t(key));
$("query").placeholder=t("placeholder");
for(const k of ["any","calendar","tasks","lending","inventory","habits","occasions"])$("source").add(new Option(t(k),k));
for(const n of [7,14,31])$("days").add(new Option(t("days",n),n));
const make=(tag,text,cls)=>{
 const node=document.createElement(tag);
 if(text!==undefined)node.textContent=text;
 if(cls)node.className=cls;
 return node;
};
const paths={
 all:"M4 5h6v6H4zM14 5h6v6h-6zM4 15h6v5H4zM14 15h6v5h-6z",
 today:"M3 6h18v15H3zM7 3v5m10-5v5M3 11h18M8 15h3v2H8z",
 overdue:"M12 3 2 21h20ZM12 10v4m0 3v.2",
 upcoming:"M4 12h16m-7-7 7 7-7 7",
 occasions:"M12 21 3 12C-3 5 7-1 12 6 17-1 27 5 21 12Z",
 habits:"M21 12a9 9 0 1 1-18 0 9 9 0 1 1 18 0M8 12l3 3 5-6",
 tasks:"M4 5h16v15H4zM8 12l3 3 5-6",
 lending:"M4 7h16m-4-4 4 4-4 4M20 17H4m4 4-4-4 4-4",
 inventory:"M3 7l9-4 9 4v10l-9 4-9-4zM3 7l9 4 9-4m-9 4v10M8 5l9 4v4",
 open:"M6 18 18 6M7 6h11v11"
};
function icon(key){
 const ns="http://www.w3.org/2000/svg",svg=document.createElementNS(ns,"svg"),path=document.createElementNS(ns,"path");
 svg.setAttribute("viewBox","0 0 24 24");
 svg.setAttribute("aria-hidden","true");
 path.setAttribute("d",paths[key==="calendar"?"today":key]);
 svg.append(path);
 return svg;
}
function button(text,fn){
 const node=make("button",text);
 node.type="button";
 node.onclick=fn;
 return node;
}
const main=document.querySelector("main");
let view="all",date=null,page=null,week=0,busy=false,queued=false,action=false,timer;
for(const key of ["all","today","overdue","upcoming"]){
 const b=button(undefined,()=>{view=key;date=null;week=0;load()});
 b.append(icon(key),make("span",t(key)),make("b"));
 b.dataset.view=key;
 $("views").append(b);
}
const formatter=opts=>new Intl.DateTimeFormat(locale,{timeZone:"UTC",...opts});
const short=formatter({weekday:"short"}),full=formatter({month:"short",day:"numeric",weekday:"short"});
const instant=iso=>new Date(iso+"T00:00:00Z");
function dayAt(index){
 const d=instant(page.today);
 d.setUTCDate(d.getUTCDate()+index);
 return d.toISOString().slice(0,10);
}
function dates(){
 const count=page.daily.length,max=Math.max(1,...page.daily);
 const focused=document.activeElement?.dataset.day;
 const nodes=[];
 for(let i=week;i<Math.min(week+7,count);i++){
  const key=dayAt(i),day=instant(key);
  const b=button(undefined,()=>{date=date===key?null:key;view="all";load()});
  b.dataset.day=key;
  b.setAttribute("aria-pressed",String(date===key));
  if(!i){b.className="current";b.setAttribute("aria-current","date")}
  const title=full.format(day)+" · "+t("count",page.daily[i]);
  b.setAttribute("aria-label",title);b.title=title;
  const meter=make("i");
  meter.style.setProperty("--load",(100*page.daily[i]/max)+"%");
  const number=day.getUTCDate();
  const showMonth=(week>0&&i===week)||number===1;
  const value=make("span",showMonth?(day.getUTCMonth()+1)+"/"+number:number);
  if(showMonth)value.className="month";
  b.append(make("small",short.format(day)),value,meter);
  nodes.push(b);
 }
 $("week").replaceChildren(...nodes);
 if(focused)nodes.find(b=>b.dataset.day===focused)?.focus({preventScroll:true});
 $("earlier").hidden=$("later").hidden=count<=7;
 $("earlier").disabled=week===0;
 $("later").disabled=week+7>=count;
}
function summary(item){
 switch(item.source){
  case "calendar": return item.time?[item.time,item.end].filter(Boolean).join("–"):t("allDay");
  case "tasks": return [item.list,t("due")].filter(Boolean).join(" · ");
  case "occasions": return t("occasion");
  case "habits": return t("checkIn");
  case "lending": return t(item.direction,item.person)+" · "+t("left",item.remaining+" "+item.unit);
  case "inventory": return [item.date<page.today?t("expired"):t("expire"),item.quantity+" "+item.unit,item.location,item.lot?t("batch",item.lot):""].filter(Boolean).join(" · ");
 }
}
const badge=item=>item.important?t("star"):item.overlap?t("conflict"):"";
function render(){
 $("today").dateTime=page.today;
 $("today").textContent=page.today;
 for(const b of $("views").children){
  b.setAttribute("aria-pressed",String(!date&&view===b.dataset.view));
  b.querySelector("b").textContent=page.counts[b.dataset.view];
 }
 dates();
 const groups=[];
 let last,list;
 for(const item of page.items){
  if(item.date!==last){
   last=item.date;
   const past=last<page.today;
   const prefix=last===page.today?t("today"):past?t("overdue"):"";
   const h=make("h2",[prefix,full.format(instant(last))].filter(Boolean).join(" · "),past?"late":"");
   list=make("ul");groups.push(h,list);
  }
  const row=make("li"),entry=make("div");
  row.dataset.source=item.source;
  entry.append(make("h3",item.title),make("small",summary(item)));
  row.append(icon(item.source),entry);
  if(badge(item))row.append(make("span",badge(item),item.overlap?"badge conflict":"badge"));
  const open=button(t(item.source),()=>send("daily-"+item.source));
  open.className="open";open.title=t("open",t(item.source));open.setAttribute("aria-label",open.title);
  open.append(icon("open"));row.append(open);list.append(row);
 }
 $("items").replaceChildren(...groups);
 $("scroll").scrollTop=0;
 $("empty").hidden=!!page.total||!!page.unavailable.length;
 $("range").textContent=page.total?(page.offset+1)+"–"+(page.offset+page.items.length)+" / "+page.total:"0";
 $("status").textContent=(date||t(view))+" · "+t("count",page.total);
 const missing=page.unavailable.map(k=>t(k));
 $("alert").textContent=missing.length?t("partial",missing.join(lang===0||lang===2?"、":", ")):"";
}
function controls(){
 if(busy||action)main.setAttribute("aria-busy","true");else main.removeAttribute("aria-busy");
 $("copy").disabled=busy||action||!page?.items.length;
 $("prev").disabled=busy||action||page?.prev_offset==null;
 $("next").disabled=busy||action||page?.next_offset==null;
}
async function send(message){
 if(action||busy||queued||!page)return;
 action=true;controls();
 try{
  if(await host.postMessage(message)!=="OK")throw Error();
  if(message.startsWith("clip\n"))$("status").textContent=t("copied");
 }catch{$("status").textContent=t("failed")}
 finally{action=false;controls();if(queued)load()}
}
function copy(){
 if(!page)return;
 const safe=s=>s?"'"+s:"";
 const lines=page.items.map(i=>[i.date,t(i.source),safe(i.title),safe(summary(i)),badge(i)].join("\t"));
 send("clip\n"+lines.join("\n"));
}
function reset(){
 date=null;view="all";week=0;
}
async function load(offset=null){
 clearTimeout(timer);
 if(busy||action){queued=true;return}
 queued=false;
 busy=true;controls();
 const request={op:"daybook_query",view,days:Number($("days").value),text:$("query").value.trim()};
 if(date)request.date=date;
 if($("source").value!=="any")request.source=$("source").value;
 if(offset!==null)Object.assign(request,{offset,revision:page.revision});
 try{
  if(new TextEncoder().encode(request.text).length>160)throw Error("long");
  const query=async()=>JSON.parse(await host.postMessage(JSON.stringify(request)));
  let data=await query();
  const changed=data.error==="daybook_changed";
  if(changed&&!queued){
   delete request.offset;delete request.revision;
   if(date){delete request.date;reset()}
   data=await query();
  }
  if(queued)return;
  if(!data.revision||data.error)throw Error();
  page=data;
  render();
  if(changed)$("status").textContent=t("changed");
 }catch(err){
  if(queued)return;
  page=null;reset();
  for(const b of $("views").children){b.querySelector("b").textContent="";b.setAttribute("aria-pressed","false")}
  $("week").replaceChildren();$("items").replaceChildren();$("empty").hidden=true;
  $("today").textContent=$("range").textContent=$("status").textContent="";
  $("earlier").hidden=$("later").hidden=true;
  $("alert").textContent=t(err.message==="long"?"long":"error");
 }finally{
  busy=false;controls();if(queued)load();
 }
}
$("refresh").onclick=()=>{if(date)reset();load()};
$("copy").onclick=copy;
$("prev").onclick=()=>load(page.prev_offset);
$("next").onclick=()=>load(page.next_offset);
$("earlier").onclick=()=>{week-=7;dates()};
$("later").onclick=()=>{week+=7;dates()};
$("days").onchange=()=>{reset();load()};
$("source").onchange=()=>load();
$("filters").onsubmit=e=>{e.preventDefault();load()};
function search(){
 clearTimeout(timer);timer=setTimeout(()=>load(),220);
}
$("query").oninput=e=>{clearTimeout(timer);if(!e.isComposing)search()};
$("query").oncompositionend=search;
window.addEventListener("keydown",e=>{
 if((e.ctrlKey||e.metaKey)&&e.key.toLowerCase()==="f"&&!e.altKey){
  e.preventDefault();$("query").focus();$("query").select();
 }
});
window.addEventListener("agenticos-editor-close",()=>host?.postMessage(busy||action?"stay":"close"));
load();
})();
