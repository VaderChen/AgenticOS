"use strict";
(()=>{
const $=id=>document.getElementById(id),host=window.webkit?.messageHandlers?.documentEditor;
const strings={
 title:["習慣追蹤","Habit Tracker","習慣トラッカー","습관 추적"],
 add:["新增習慣","Add habit","習慣を追加","습관 추가"],
 edit:["編輯習慣","Edit habit","習慣を編集","습관 편집"],
 refresh:["重新整理","Refresh","再読み込み","새로 고침"],
 copy:["複製週表","Copy week","週間表をコピー","주간표 복사"],
 copied:["已複製本頁週表","Page copied","このページをコピーしました","현재 페이지 복사됨"],
 active:["進行中","Active","継続中","진행 중"],
 today:["今日排定","Due today","今日の予定","오늘 예정"],
 paused:["已暫停","Paused","休止中","일시 정지"],
 all:["全部","All","すべて","전체"],
 now:["本週","This week","今週","이번 주"],
 earlier:["上一週","Previous week","前の週","이전 주"],
 later:["下一週","Next week","次の週","다음 주"],
 find:["搜尋習慣","Find a habit","習慣を検索","습관 검색"],
 habit:["習慣","Habit","習慣","습관"],
 done:["已完成","Done","達成","완료"],
 due:["今天待完成","Due today","本日未達成","오늘 미완료"],
 missed:["可補登","Log past day","後から記録","지난 기록 추가"],
 future:["尚未到期","Upcoming","今後の予定","예정"],
 off:["未排定","Rest day","予定なし","일정 없음"],
 currentRun:["連續次數","Streak","連続回数","연속 횟수"],
 record:["最佳次數","Best streak","最長記録","최고 횟수"],
 streak:["連續 {0} 次","Streak {0}","連続 {0} 回","연속 {0}회"],
 best:["最佳 {0} 次","Best {0}","最長 {0} 回","최고 {0}회"],
 total:["累計完成 {0} 次","Completed {0} times","計 {0} 回達成","총 {0}회 완료"],
 guide:["點日期欄的方格即可打卡，再點一次可取消。","Select a square to check in or undo.","日付のマスを押すと達成を記録または取り消せます。","칸을 눌러 기록하거나 취소하세요."],
 empty:["新增第一個習慣","Add your first habit","最初の習慣を追加","첫 습관을 추가하세요"],
 emptyGuide:["選擇想做的事和每週要做的日子。可以從今天開始，也能補登以前的紀錄。","Choose the days you want to practise. Start today or enter earlier check-ins.","曜日を選び、今日または過去の日付から記録できます。","요일을 선택하고 오늘부터 또는 이전 날짜부터 기록하세요."],
 noResults:["沒有符合的習慣","No matching habits","該当する習慣はありません","일치하는 습관 없음"],
 adjust:["請換個檢視或清除搜尋。","Try another view or clear the search.","表示の変更や検索の解除をお試しください。","보기를 바꾸거나 검색을 지우세요."],
 prev:["上一頁","Previous page","前のページ","이전 페이지"],
 next:["下一頁","Next page","次のページ","다음 페이지"],
 name:["習慣名稱（必填）","Habit name (required)","習慣名（必須）","습관 이름 (필수)"],
 since:["開始日期（必填）","Start date (required)","開始日（必須）","시작일 (필수)"],
 repeat:["每週重複（至少選一天）","Repeat on one or more days","曜日を選択（1 日以上）","반복할 요일 (하나 이상)"],
 daybook:["顯示在今日總覽","Show in Day Overview","今日の予定に表示","오늘의 일정에 표시"],
 pause:["暫停這個習慣","Pause this habit","休止する","습관 일시 정지"],
 history:["已完成的日期會保留。今天已打卡時，排程變更從明天生效。","Past check-ins are kept. If today is done, schedule changes start tomorrow.","過去の記録は残ります。今日の達成後は明日から変更されます。","기존 기록은 유지됩니다. 오늘 완료했다면 내일부터 변경됩니다."],
 remove:["刪除","Delete","削除","삭제"],
 cancel:["取消","Cancel","キャンセル","취소"],
 save:["儲存","Save","保存","저장"],
 question:["刪除「{0}」嗎？","Delete “{0}”?","「{0}」を削除しますか？","‘{0}’을 삭제할까요?"],
 irreversible:["這會一併刪除所有打卡紀錄，無法復原。","This permanently deletes all its check-ins.","この習慣の達成記録もすべて削除されます。元に戻せません。","모든 기록이 함께 삭제되며 복구할 수 없습니다."],
 invalid:["請輸入名稱，最多 160 位元組。","Enter a name up to 160 bytes.","名前を160バイト以内で入力してください。","이름을 160바이트 이내로 입력하세요."],
 selectDay:["請至少選一天。","Choose at least one day.","曜日を選んでください。","요일을 하나 이상 선택하세요."],
 changed:["資料已在別處更新或日期已變更。請重新整理，再確認內容。","Records or the date changed. Refresh and check again.","記録または日付が変わりました。再読み込みしてください。","기록 또는 날짜가 변경되었습니다. 새로 고침하세요."],
 failure:["未能確認操作結果，請重新整理後核對。","Could not confirm the result. Refresh to verify.","処理結果を確認できません。再読み込みしてください。","결과를 확인할 수 없습니다. 새로 고침하세요."],
 saved:["已儲存","Saved","保存しました","저장됨"],
 cleared:["已取消打卡","Check-in removed","記録を取り消しました","기록 취소됨"],
 long:["搜尋文字最多 160 位元組。","Search up to 160 bytes.","検索は160バイト以内です。","160바이트 이내로 검색하세요."]
};
const language=["zh","en","ja","ko"].indexOf(navigator.language.split("-")[0]),locale=language<0?"en":navigator.language;
const t=(key,value)=>strings[key][language<0?1:language].replace("{0}",()=>value);
document.documentElement.lang=locale;
document.title=t("title");
document.querySelectorAll("[data-t]").forEach(n=>n.textContent=t(n.dataset.t));
function node(tag,text,cls){
 const e=document.createElement(tag);
 if(text!=null)e.textContent=text;
 if(cls)e.className=cls;
 return e;
}
const paths={
 title:"M21 12a9 9 0 1 1-18 0 9 9 0 1 1 18 0M8 12l3 3 5-6",done:"M5 12l4 4L19 6",
 active:"M3 12h5l3-8 4 16 2-8h4",paused:"M5 4h5v16H5zM14 4h5v16h-5z",
 all:"M4 4h6v6H4zM14 4h6v6h-6zM4 14h6v6H4zM14 14h6v6h-6z",
 today:"M3 6h18v15H3zM7 3v5m10-5v5M3 11h18M8 15h3v2H8z",
 refresh:"M20 4v6h-6m5.7-.7A8 8 0 1 0 19 16",
 copy:"M8 8h12v13H8zM4 16V3h12",add:"M5 12h14M12 5v14",
 edit:"M4 16 16 4l4 4L8 20H4zM13 7l4 4",find:"M17 10a7 7 0 1 1-14 0 7 7 0 1 1 14 0M15 15l6 6",
 earlier:"M15 5l-7 7 7 7",later:"M9 5l7 7-7 7"
};
function icon(key){
 const ns="http://www.w3.org/2000/svg",svg=document.createElementNS(ns,"svg"),path=document.createElementNS(ns,"path");
 svg.setAttribute("viewBox","0 0 24 24");svg.setAttribute("aria-hidden","true");
 path.setAttribute("d",paths[key]);svg.append(path);return svg;
}
function label(n,text){n.setAttribute("aria-label",text);n.title=text}
function button(text,fn,cls){
 const b=node("button",text,cls);b.type="button";b.onclick=fn;return b;
}
for(const k of ["earlier","later","refresh","copy","find","add","prev","next"]){
 const b=$(k);
 b.prepend(icon(k==="prev"?"earlier":k==="next"?"later":k));label(b,t(k));
}
$("query").placeholder=t("find");label($("query"),t("find"));
document.querySelector("h1").prepend(icon("title"));
$("empty").prepend(icon("title"));
const main=document.querySelector("main"),dialog=$("editor"),input=$("name"),encoder=new TextEncoder();
const fmt=opts=>new Intl.DateTimeFormat(locale,{timeZone:"UTC",...opts});
const weekday=fmt({weekday:"short"}),dateLabel=fmt({month:"short",day:"numeric"}),full=fmt({year:"numeric",month:"short",day:"numeric"});
const day=s=>new Date(s+"T00:00:00Z");
function shift(s,n){const d=day(s);d.setUTCDate(d.getUTCDate()+n);return d.toISOString().slice(0,10)}
const days=[];
for(let i=0;i<7;i++){
 const wrap=node("label",null,"check"),cb=node("input");
 cb.type="checkbox";cb.name="weekday";cb.value=i+1;
 wrap.append(cb,node("span",weekday.format(day(shift("2024-01-01",i)))));
 $("days").append(wrap);days.push(cb);
}
for(const k of ["done","due","missed","future","off"]){
 const key=node("span",null,"key"),mark=node("i",null,k);
 if(k==="done")mark.append(icon("done"));
 key.append(mark,node("span",t(k)));$("legend").append(key);
}
const views=["active","today","paused","all"];
let page=null,busy=false,blocked=false,view="active",text="",editing=null;
for(const key of views){
 const b=button(null,()=>run(async()=>{view=key;await read()}));
 b.dataset.view=key;b.append(icon(key),node("span",t(key)),node("b"));$("views").append(b);
}
function setBusy(value){
 busy=value;
 if(busy)main.setAttribute("aria-busy","true");else main.removeAttribute("aria-busy");
 for(const el of document.querySelectorAll("button"))el.disabled=busy;
 $("query").disabled=busy;
 if(busy)return;
 $("copy").disabled=blocked||!page?.items.length;
 $("prev").disabled=blocked||!page?.offset;
 $("next").disabled=blocked||page?.next_offset==null;
 for(const id of ["start","add","earlier","later","now","save","remove"])$(id).disabled=blocked||!page;
 $("earlier").disabled||=page?.week==="0001-01-01";
 $("later").disabled||=page?.week>="9999-12-20";
 if(blocked)document.querySelectorAll(".tick,.edit").forEach(b=>b.disabled=true);
}
async function run(work,focus){
 if(busy)return;
 setBusy(true);
 $("invalid").textContent=$("message").textContent="";
 try{await work()}
 catch(e){
  const key=["changed","long"].includes(e.message)?e.message:"failure";
  if(key!=="long")blocked=true;
  $(dialog.open?"invalid":"message").textContent=t(key);
 }finally{
  setBusy(false);
  if(focus&&!blocked)focus()?.focus({preventScroll:true});
 }
}
async function request(op,params){
 const response=JSON.parse(await host.postMessage(JSON.stringify({op:"habit_"+op,...params})));
 if(response.error==="habits_changed")throw Error("changed");
 if(!response.revision||!response.today||response.error)throw Error("failure");
 return response;
}
function render(note){
 const c=page.counts;
 $("today").dateTime=page.today;$("today").textContent=full.format(day(page.today));
 $("score").textContent=c.done+" / "+c.due;
 $("ring").setAttribute("stroke-dasharray",(c.due?100*c.done/c.due:0)+" 100");
 $("ring").style.visibility=c.done?"visible":"hidden";
 for(const n of $("views").children){
  const k=n.dataset.view;
  n.setAttribute("aria-pressed",String(view===k));
  n.querySelector("b").textContent=k==="all"?c.active+c.paused:k==="today"?c.due:c[k];
 }
 const first=page.week,last=shift(first,6);
 $("week").textContent=full.format(day(first))+" – "+(first.slice(0,4)===last.slice(0,4)?dateLabel:full).format(day(last));
 const header=$("heading");
 header.replaceChildren(node("div",t("habit"),"label"));
 for(let i=0;i<7;i++){
  const date=shift(first,i),d=day(date),col=node("div",null,"day cell"+(page.today===date?" current":""));
  col.append(node("small",weekday.format(d)),node("strong",d.getUTCDate()));
  header.append(col);
 }
 header.append(node("div",null,"end"));
 const items=$("items");
 items.replaceChildren();
 for(const h of page.items){
  const row=node("div",null,"row"),title=node("div",null,"label"),meta=node("span",null,"meta");
  meta.append(icon(h.paused?"paused":"active"),node("span",(h.paused?t("paused"):t("streak",h.streak))+" · "+t("best",h.best)));
  title.append(node("strong",h.name),meta);title.title=t("total",h.completed);
  row.append(title);
  h.days.forEach((status,i)=>{
   const date=shift(first,i),wrap=node("div",null,date===page.today?"cell current":"cell"),mark=node("span");
   const off=status==="off"||status==="future",done=status==="done";
   const tick=off?node("div",null,"stub "+status):button(null,()=>markDay(h,date,!done),"tick "+status);
   if(done)mark.append(icon("done"));
   if(!off)tick.setAttribute("aria-pressed",String(done));else tick.setAttribute("role","img");
   label(tick,h.name+" · "+full.format(day(date))+" · "+t(status));
   tick.dataset.id=h.id;tick.dataset.date=date;
   tick.append(mark);wrap.append(tick);row.append(wrap);
  });
  const end=node("div",null,"end"),b=button(null,()=>edit(h),"icon edit");
  b.append(icon("edit"));label(b,t("edit")+" · "+h.name);b.dataset.id=h.id;end.append(b);row.append(end);
  items.append(row);
 }
 const empty=page.total===0,initial=!text&&!c.active&&!c.paused;
 $("empty").hidden=!empty;
 $("panel").hidden=$("legend").hidden=empty;
 $("prompt").textContent=t(initial?"empty":"noResults");
 $("guide").textContent=t(initial?"emptyGuide":"adjust");
 $("pages").textContent=empty?"":(page.offset+1)+"–"+(page.offset+page.items.length)+" / "+page.total;
 $("status").textContent=note||(!empty?t("guide"):"");
}
async function read(week=page?.week,opts={},note){
 const data=await request("query",{view,text,week,...opts});
 blocked=false;page=data;render(note);
}
function markDay(h,date,done){
 run(async()=>{
  const out=await request("mark",{date,done,id:h.id,revision:page.revision});
  await read(page.week,{anchor_id:h.id,revision:out.revision,today:out.today},t(done?"saved":"cleared"));
 },()=>Array.from($("items").querySelectorAll(".tick")).find(b=>b.dataset.id===h.id&&b.dataset.date===date));
}
function edit(h){
 if(blocked||!page||busy)return;
 editing=h;
 $("editorTitle").textContent=t(h?"edit":"add");
 input.value=h?.name||"";
 $("since").max=page.today;$("since").value=h?.start||page.today;
 $("since").disabled=$("since").hidden=$("startLabel").hidden=!!h;
 for(const cb of days)cb.checked=h?h.weekdays.includes(+cb.value):true;
 $("paused").checked=!!h?.paused;$("daybook").checked=!!h?.daybook;
 $("remove").hidden=$("pauseRow").hidden=!h;
 $("when").textContent=h?t("total",h.completed)+" · "+t("history"):"";
 $("invalid").textContent="";
 for(const f of [input,days[0]])f.removeAttribute("aria-invalid");
 dialog.showModal();input.focus();
}
function closeEdit(){
 if(busy)return;
 dialog.close();
 if(blocked)run(()=>read());
}
function change(op,data){
 run(async()=>{
  const result=await request(op,{...data,revision:page.revision});
  dialog.close();
  if(op==="create"){$("query").value=text="";view="active"}
  if(op==="update" && result.item.paused!==editing.paused)view=result.item.paused?"paused":"active";
  const query={revision:result.revision,today:result.today};
  if(result.item)query.anchor_id=result.item.id;
  await read(op==="create"?page.today:page.week,query,t("saved"));
 },()=>document.querySelector(".edit")||$("add"));
}
$("form").onsubmit=e=>{
 e.preventDefault();
 if(blocked||busy)return;
 const name=input.value.trim(),weekdays=days.filter(cb=>cb.checked).map(cb=>+cb.value);
 const bad=(!name||encoder.encode(name).length>160)?input:!weekdays.length?days[0]:null;
 if(bad){
  $("invalid").textContent=t(bad===input?"invalid":"selectDay");
  bad.setAttribute("aria-invalid","true");bad.focus();return;
 }
 const item={name,weekdays,daybook:$("daybook").checked};
 if(editing){item.paused=$("paused").checked;change("update",{id:editing.id,item})}
 else{item.start=$("since").value;change("create",{item})}
};
$("form").oninput=e=>{
 if(!blocked)$("invalid").textContent="";
 (days.includes(e.target)?days[0]:e.target).removeAttribute("aria-invalid");
};
$("start").onclick=$("add").onclick=()=>edit(null);
$("cancel").onclick=closeEdit;
dialog.oncancel=e=>{e.preventDefault();closeEdit()};
$("remove").onclick=()=>{
 $("question").textContent=t("question",editing.name);$("confirm").showModal();
};
$("back").onclick=()=>$("confirm").close();
$("erase").onclick=()=>{$("confirm").close();change("delete",{id:editing.id})};
$("earlier").onclick=()=>run(()=>read(shift(page.week,-7)));
$("later").onclick=()=>run(()=>read(shift(page.week,7)));
$("now").onclick=()=>run(()=>read(null));
$("refresh").onclick=()=>run(()=>read());
function move(offset){run(()=>read(page.week,{revision:page.revision,today:page.today,offset}))}
$("prev").onclick=()=>move(Math.max(0,page.offset-page.page_size));
$("next").onclick=()=>move(page.next_offset);
function search(){
 const next=$("query").value.trim();
 if(encoder.encode(next).length>160){$("message").textContent=t("long");return}
 run(async()=>{text=next;await read()},()=>$("query"));
}
$("find").onclick=search;
$("query").onkeydown=e=>{if(e.key==="Enter"&&!e.isComposing)search()};
$("query").oninput=()=>{if(!$("query").value&&text)search()};
$("copy").onclick=()=>run(async()=>{
 const headers=[t("habit"),...Array.from({length:7},(_,i)=>shift(page.week,i)),t("currentRun"),t("record")];
 const lines=page.items.map(h=>["'"+h.name,...h.days.map(k=>t(k)),h.streak,h.best]);
 const body=[headers,...lines].map(line=>line.join("\t")).join("\n");
 if(encoder.encode(body).length>4090||await host.postMessage("clip\n"+body)!=="OK")throw Error("failure");
 $("status").textContent=t("copied");
});
window.addEventListener("agenticos-editor-close",()=>host?.postMessage(busy||dialog.open?"stay":"close"));
window.addEventListener("keydown",e=>{
 if(busy||dialog.open||e.isComposing||e.altKey||!(e.ctrlKey||e.metaKey))return;
 if(e.key.toLowerCase()==="n"){e.preventDefault();edit(null)}
 if(e.key.toLowerCase()==="f"){e.preventDefault();$("query").focus();$("query").select()}
});
run(()=>read());
})();
