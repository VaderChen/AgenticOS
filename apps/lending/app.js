"use strict";
(()=>{
const $=id=>document.getElementById(id), host=window.webkit?.messageHandlers?.documentEditor;
const labels={
 title:["物品借還","Item Lending","物品貸借","물품 대여"],
 refresh:["重新整理","Refresh","更新","새로 고침"],
 add:["新增借還","New loan","新規登録","새로 등록"],
 open:["尚未歸還","Outstanding","貸借中","미반납"],
 overdue:["已逾期","Overdue","期限超過","연체"],
 soon:["即將到期","Due soon","期限間近","기한 임박"],
 closed:["已還清","Returned","返却済み","반납 완료"],
 all:["全部紀錄","All records","すべて","전체 기록"],
 period:["到期範圍","Due within","期限の範囲","기한 범위"],
 within:["{0} 天內","{0} days","{0} 日以内","{0}일 이내"],
 search:["搜尋品名、對方或備註","Search item, person or note","品名・相手・メモで検索","물품, 상대방, 메모 검색"],
 direction:["類別","Direction","区分","유형"],
 both:["借出及借入","Both","貸出と借入","전체"],
 lent:["借出","Lent","貸出","빌려줌"],
 borrowed:["借入","Borrowed","借入","빌림"],
 copy:["複製本頁","Copy page","ページをコピー","페이지 복사"],
 copied:["已複製表格","Table copied","表をコピーしました","표 복사 완료"],
 total:["{0} 筆","{0} records","{0} 件","{0}건"],
 name:["品名","Item","品名","물품"],
 person:["對方","Person","相手","상대방"],
 balance:["未還／總量","Left / total","未返却／総数","미반납 / 전체"],
 due:["約定歸還日","Due date","返却期限","반납 기한"],
 action:["操作","Action","操作","작업"],
 begin:["借用日","Start date","貸借日","대여일"],
 optionalDue:["約定歸還日（選填）","Due date (optional)","返却期限（任意）","반납 기한 (선택)"],
 note:["備註（選填）","Note (optional)","メモ（任意）","메모 (선택)"],
 unit:["單位","Unit","単位","단위"],
 piece:["件","pcs","個","개"],
 quantity:["總量","Total quantity","総数","전체 수량"],
 none:["無期限","No due date","期限なし","기한 없음"],
 today:["今天到期","Due today","本日期限","오늘 마감"],
 late:["逾期 {0} 天","{0} days late","{0} 日超過","{0}일 연체"],
 left:["剩 {0} 天","{0} days left","あと {0} 日","{0}일 남음"],
 first:["還沒有借還紀錄","No loans yet","貸借記録はありません","아직 대여 기록이 없습니다"],
 intro:["登記物品和對方，分次歸還時會自動計算餘量。","Record a loan to track partial returns.","品名と相手を登録すると、分割返却の残数を確認できます。","물품과 상대방을 등록하면 분할 반납 후 잔량을 확인할 수 있습니다."],
 empty:["沒有符合條件的紀錄","No matching records","該当する記録はありません","일치하는 기록이 없습니다"],
 hint:["可切換分類或調整搜尋條件。","Try a different view or filter.","区分や検索条件を変更してください。","분류 또는 검색 조건을 변경하세요."],
 previous:["上一頁","Previous page","前のページ","이전 페이지"],
 next:["下一頁","Next page","次のページ","다음 페이지"],
 cancel:["取消","Cancel","キャンセル","취소"],
 close:["關閉","Close","閉じる","닫기"],
 save:["儲存","Save","保存","저장"],
 edit:["編輯／續借","Edit / renew","編集・延長","수정 / 연장"],
 return:["歸還","Return","返却","반납"],
 record:["登記歸還","Record return","返却を記録","반납 등록"],
 amount:["本次歸還量","Return quantity","返却数","반납 수량"],
 returnDate:["歸還日","Return date","返却日","반납일"],
 history:["歸還明細","Return history","返却履歴","반납 기록"],
 noHistory:["尚未歸還任何物品","No returns recorded","返却記録なし","반납 기록 없음"],
 undo:["撤回上次歸還","Undo last return","前回の返却を取消","마지막 반납 취소"],
 undoHint:["將撤回 {0} 登記的 {1}，未還數量會增加。","Undo the return of {1} on {0} and increase the balance.","{0} の返却 {1} を取り消し、残数を戻します。","{0}에 반납한 {1}을 취소하고 잔량을 복원합니다."],
 delete:["刪除紀錄","Delete record","記録を削除","기록 삭제"],
 deleteHint:["這筆借還與所有歸還明細都會刪除，無法復原。","This permanently deletes the loan and all its returns.","この記録とすべての返却履歴を削除します。元には戻せません。","대여와 모든 반납 기록이 영구 삭제됩니다."],
 remaining:["未還 {0}","{0} outstanding","残り {0}","미반납 {0}"],
 returned:["已還 {0}","{0} returned","返却済み {0}","반납 {0}"],
 saved:["已儲存","Saved","保存しました","저장 완료"],
 deleted:["已刪除","Deleted","削除しました","삭제 완료"],
 changed:["資料或日期已變更。請關閉視窗，核對更新後的紀錄。","Data or date changed. Close and review the latest records.","データまたは日付が変わりました。閉じて最新の記録を確認してください。","데이터 또는 날짜가 변경되었습니다. 닫고 최신 기록을 확인하세요."],
 failure:["操作未確認，請重新整理並核對紀錄。","Unconfirmed. Refresh and check the records.","未確認です。更新して記録をご確認ください。","작업이 확인되지 않았습니다. 새로 고침 후 확인하세요."],
 unavailable:["請在 AgenticOS 開啟物品借還。","Open Item Lending in AgenticOS.","AgenticOS で物品貸借を開いてください。","AgenticOS에서 물품 대여를 여세요."],
 invalid:["請檢查必填內容、日期及數量。","Check the required values, dates and quantities.","必須欄、日付と数量をご確認ください。","필수 항목, 날짜, 수량을 확인하세요."],
 long:["內容過長，請縮短後再試。","Shorten this value and try again.","文字数を減らしてください。","내용을 줄여 다시 시도하세요."]
};
const lang=["zh","en","ja","ko"].indexOf(navigator.language.split("-")[0]);
const t=(key,...args)=>labels[key][lang<0?1:lang].replace(/\{(\d+)\}/g,(_,i)=>args[i]);
document.documentElement.lang=lang<0?"en":navigator.language;
document.title=t("title");
for(const el of document.querySelectorAll("[data-t]"))el.textContent=t(el.dataset.t);
for(const key of ["prev","back","next","more"])$(key).setAttribute("aria-label",t(["prev","back"].includes(key)?"previous":"next"));
for(const n of [0,3,7,14,30,60,90])$("days").add(new Option(n?t("within",n):t("today"),n,false,n===7));
const make=(tag,text)=>{
 const el=document.createElement(tag);
 if(text!==undefined)el.textContent=text;
 return el;
};
const main=document.querySelector("main"), modal=()=>document.querySelector("dialog[open]");
const bytes=s=>new TextEncoder().encode(s).length;
let page,selected,history,confirmation,timer;
let view="open",busy=false,reload=false,blocked=false;
const icons={
 open:"M4 7h16m-4-4 4 4-4 4M20 17H4m4 4-4-4 4-4",
 overdue:"M12 3 2 21h20ZM12 10v4m0 3v.2",
 soon:"M3 5h18v16H3zM3 10h18M8 3v4m8-4v4M8 15h4",
 closed:"M4 12l5 5L20 6",
 all:"M4 6h2m4 0h10M4 12h2m4 0h10M4 18h2m4 0h10"
};
for(const [key,d] of Object.entries(icons)){
 const b=make("button"),ns="http://www.w3.org/2000/svg",svg=document.createElementNS(ns,"svg"),path=document.createElementNS(ns,"path");
 svg.setAttribute("viewBox","0 0 24 24");svg.setAttribute("aria-hidden","true");path.setAttribute("d",d);svg.append(path);
 b.dataset.view=key;b.append(svg,t(key),make("b"));$("views").append(b);
 b.onclick=()=>{view=key;refresh()};
}
function controls(){
 if(busy)main.setAttribute("aria-busy","true");else main.removeAttribute("aria-busy");
 for(const field of document.querySelectorAll("button,select,dialog input"))field.disabled=busy;
 for(const field of document.querySelectorAll("#items button,dialog button:not([data-cancel])"))field.disabled=busy||blocked;
 $("add").disabled=$("start").disabled=busy||blocked||!page;
 $("copy").disabled=busy||blocked||!page?.items.length;
 $("prev").disabled=busy||blocked||!page?.offset;
 $("next").disabled=busy||blocked||page?.next_offset==null;
 $("back").disabled=busy||blocked||!history?.offset;
 $("more").disabled=busy||blocked||history?.next_offset==null;
}
async function request(op,fields={}){
 const body=JSON.stringify({op:"lending_"+op,...fields});
 if(bytes(body)>4096)throw Error("long");
 const response=JSON.parse(await host.postMessage(body));
 if(response.error==="lending_changed")throw Error("changed");
 if(response.error||!response.revision||!response.today)throw Error("failure");
 return response;
}
async function run(work){
 if(busy)return;
 busy=true;controls();$("message").textContent="";
 for(const el of document.querySelectorAll("[role=alert]"))el.textContent="";
 try{
  if(!host)throw Error("unavailable");
  await work();
 }catch(e){
  const key=["long","changed","unavailable","invalid"].includes(e.message)?e.message:"failure";
  if(key==="changed"||key==="failure")blocked=true;
  (modal()?.querySelector("[role=alert]")||$("message")).textContent=t(key);
 }finally{
  busy=false;controls();
  if(!modal()&&reload){reload=false;refresh()}
 }
}
const amount=(i,n)=>n+" "+i.unit;
const dueText=i=>i.status==="closed"?t("closed"):i.days_left==null?t("none"):
 i.days_left<0?t("late",-i.days_left):i.days_left===0?t("today"):t("left",i.days_left);
function range(p){
 return !p.total?"":(p.offset+1)+"–"+(p.next_offset??p.total)+" / "+p.total;
}
function draw(){
 $("today").textContent=page.today;
 $("today").dateTime=page.today;
 $("heading").textContent=t(view);
 $("total").textContent=t("total",page.total);
 $("page").textContent=range(page);
 for(const b of $("views").children){
  b.setAttribute("aria-pressed",String(view===b.dataset.view));
  b.querySelector("b").textContent=page.counts[b.dataset.view];
 }
 const initial=page.counts.all===0&&!$("search").value&&!$("direction").value;
 $("empty").hidden=page.total!==0;
 $("table").hidden=!page.total;
 $("emptyTitle").textContent=t(initial?"first":"empty");
 $("emptyHint").textContent=t(initial?"intro":"hint");
 $("start").hidden=!initial;
 const rows=document.createDocumentFragment();
 for(const i of page.items){
  const row=make("tr"),name=make("th"),info=make("button",i.name),person=make("td",i.person);
  name.scope="row";info.className="link";
  info.setAttribute("aria-label",i.name+" · "+i.person+" · "+t("history"));
  info.onclick=()=>showHistory(i);
  name.append(info,make("small",t(i.direction)+" · "+i.start));
  const qty=make("td",amount(i,i.remaining+" / "+i.quantity));
  const meter=make("progress");meter.max=i.quantity;meter.value=i.returned;
  meter.setAttribute("aria-label",t("returned",amount(i,i.returned)));qty.append(meter);
  const due=make("td",i.due||"—"),tag=make("small",dueText(i));
  if(i.status==="overdue")tag.className="late";
  due.append(tag);
  for(const [el,key] of [[person,"person"],[qty,"balance"],[due,"due"]])el.dataset.caption=t(key);
  const action=make("td"),button=make("button",t(i.remaining?"return":"history"));
  button.setAttribute("aria-label",button.textContent+" · "+i.name+" · "+i.person);
  button.onclick=()=>i.remaining?returnItem(i):showHistory(i);
  action.append(button);
  row.append(name,person,qty,due,action);rows.append(row);
 }
 $("items").replaceChildren(rows);$("tableBox").scrollTop=0;
}
async function load(extra={}){
 const fields={view,days:Number($("days").value),text:$("search").value.trim(),...extra};
 if(bytes(fields.text)>160){blocked=true;throw Error("long")}
 if($("direction").value)fields.direction=$("direction").value;
 page=await request("query",fields);
 blocked=false;draw();
}
function refresh(extra={}){
 clearTimeout(timer);
 if(busy||modal()){reload=true;return}
 reload=false;run(()=>load(extra));
}
function go(offset){
 refresh({revision:page.revision,today:page.today,offset});
}
$("prev").onclick=()=>go(Math.max(0,page.offset-8));
$("next").onclick=()=>go(page.next_offset);
$("refresh").onclick=()=>refresh();
$("direction").onchange=()=>refresh();
$("days").onchange=()=>{view="soon";refresh()};
$("search").oninput=e=>{
 clearTimeout(timer);
 if(!e.isComposing)timer=setTimeout(()=>refresh(),180);
};
$("search").oncompositionend=()=>{clearTimeout(timer);timer=setTimeout(()=>refresh(),180)};
$("copy").onclick=()=>run(async()=>{
 const lines=[["name","direction","person","begin","due","quantity","remaining","unit","note"].map(k=>k==="remaining"?t(k,"").trim():t(k))];
 const safe=s=>s?"'"+s:"";
 for(const i of page.items)lines.push([safe(i.name),t(i.direction),safe(i.person),i.start,i.due||"",i.quantity,i.remaining,safe(i.unit),safe(i.note)]);
 const text=lines.map(row=>row.join("\t")).join("\n");
 if(bytes(text)>16384)throw Error("long");
 if(await host.postMessage("clip\n"+text)!=="OK")throw Error("failure");
 $("message").textContent=t("copied");
});
function closeDialog(){
 if(busy)return;
 modal()?.close();
 if(blocked||reload)refresh();
}
function openDialog(id){
 modal()?.close();
 const box=$(id);
 box.querySelector("[role=alert]").textContent="";
 for(const el of box.querySelectorAll("input"))resetValidity(el);
 // 在明細回覆抵達後再開啟，讓原生對話框把焦點放在安全操作。
 for(const el of box.querySelectorAll("[autofocus]"))el.disabled=false;
 box.showModal();
}
for(const b of document.querySelectorAll("[data-cancel]"))b.onclick=closeDialog;
for(const box of document.querySelectorAll("dialog"))box.oncancel=e=>{e.preventDefault();closeDialog()};
function resetValidity(el){
 el.setCustomValidity("");
 el.removeAttribute("aria-invalid");
 el.removeAttribute("aria-describedby");
}
for(const form of [$("editForm"),$("returnForm")]){
 const message=form.querySelector("[role=alert]");
 message.id=form.id+"Error";
 form.addEventListener("invalid",e=>{
  const el=e.target;
  el.setAttribute("aria-invalid","true");
  el.setAttribute("aria-describedby",message.id);
  if(!message.textContent)message.textContent=el.validationMessage||t("invalid");
 },true);
 form.oninput=e=>{
  message.textContent="";
  resetValidity(e.target);
  if(e.target===$("begin"))$("due").min=e.target.value;
 };
 form.onkeydown=e=>{if(e.isComposing&&e.key==="Enter")e.preventDefault()};
}
function editItem(i){
 selected=i;
 $("editTitle").textContent=t(i?"edit":"add");
 $("side").value=i?.direction||$("direction").value||"lent";
 $("name").value=i?.name||"";$("person").value=i?.person||"";
 $("quantity").value=i?.quantity||1;$("quantity").min=Math.max(1,i?.returned||0);
 $("unit").value=i?.unit||t("piece");
 $("begin").max=i?.first_return_date||page.today;
 $("begin").value=i?.start||page.today;
 $("due").min=$("begin").value;$("due").value=i?.due||"";
 $("note").value=i?.note||"";
 openDialog("editor");
}
$("add").onclick=$("start").onclick=()=>editItem(null);
$("edit").onclick=()=>editItem(selected);
function returnItem(i){
 selected=i;
 $("outstanding").textContent=[i.name,t(i.direction),i.person,t("remaining",amount(i,i.remaining))].join(" · ");
 $("amount").value=$("amount").max=i.remaining;
 $("date").min=i.last_return?.date||i.start;
 $("date").max=$("date").value=page.today;
 openDialog("returnBox");
}
$("giveBack").onclick=()=>returnItem(selected);
async function save(op,fields){
 const result=await request(op,{revision:page.revision,...fields});
 modal()?.close();
 if(result.item){
  view=result.item.remaining?"open":"closed";
  $("direction").value="";
  $("search").value="";
 }
 await load(result.item?{anchor_id:result.item.id}:{});
 $("message").textContent=op==="delete"?t("deleted"):t("saved")+" · "+result.item.name+" · "+t("remaining",amount(result.item,result.item.remaining));
}
$("editForm").onsubmit=e=>{
 e.preventDefault();
 if(blocked||busy)return;
 const item=Object.fromEntries(new FormData(e.currentTarget));
 item.quantity=$("quantity").valueAsNumber;
 for(const [key,max] of Object.entries({name:120,person:100,unit:24,note:320})){
  const el=$(key),value=el.value.trim();
  if((el.required&&!value)||bytes(value)>max){
   el.setCustomValidity(t(value?"long":"invalid"));el.reportValidity();return;
  }
 }
 run(()=>selected?save("update",{id:selected.id,item}):save("create",{item}));
};
$("returnForm").onsubmit=e=>{
 e.preventDefault();
 if(blocked||busy)return;
 run(()=>save("return",{id:selected.id,amount:$("amount").valueAsNumber,date:$("date").value}));
};
function showHistory(i,offset=0){
 run(async()=>{
  history=await request("history",{revision:page.revision,id:i.id,offset});
  selected=history.item;
  $("detailName").textContent=i.name+" · "+i.person;
  $("about").textContent=[t(i.direction),i.start+" → "+(i.due||t("none")),t("returned",amount(i,i.returned)),t("remaining",amount(i,i.remaining))].join(" · ");
  $("detailNote").hidden=!i.note;$("detailNote").textContent=i.note;
  $("range").textContent=range(history);
  const log=$("log");log.replaceChildren();
  if(!history.total)log.append(make("li",t("noHistory")));
  for(const row of history.returns){
   const line=make("li"),when=make("time",row.date);when.dateTime=row.date;
   line.append(when,make("strong",amount(i,row.amount)));log.append(line);
  }
  $("giveBack").hidden=!i.remaining;
  $("undo").hidden=offset!==0||!history.total;
  $("back").hidden=$("more").hidden=history.total<=8;
  if(!$("details").open)openDialog("details");
 });
}
$("back").onclick=()=>showHistory(selected,Math.max(0,history.offset-8));
$("more").onclick=()=>showHistory(selected,history.next_offset);
function confirmAction(op){
 confirmation=op;
 const title=t(op==="delete"?"delete":"undo");
 $("confirmTitle").textContent=$("proceed").textContent=title;
 const r=selected.last_return;
 $("confirmText").textContent=[selected.name,selected.person,op==="delete"?t("deleteHint"):t("undoHint",r.date,amount(selected,r.amount))].join(" · ");
 openDialog("confirm");
}
$("undo").onclick=()=>confirmAction("undo_return");
$("remove").onclick=()=>confirmAction("delete");
$("proceed").onclick=()=>run(()=>save(confirmation,{id:selected.id}));
window.addEventListener("agenticos-editor-close",()=>host?.postMessage(busy||modal()?"stay":"close"));
window.addEventListener("keydown",e=>{
 if(e.isComposing||e.repeat||modal()||busy||e.altKey||e.shiftKey||!(e.ctrlKey||e.metaKey))return;
 const k=e.key.toLowerCase();
 if(k==="f"){e.preventDefault();$("search").focus();$("search").select()}
 if(k==="n"&&page&&!blocked){e.preventDefault();editItem(null)}
});
document.addEventListener("visibilitychange",()=>{if(!document.hidden)refresh()});
refresh();
})();
