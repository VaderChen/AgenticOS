"use strict";
(()=>{
const $=id=>document.getElementById(id),host=window.webkit?.messageHandlers?.documentEditor;
const strings={
 title:["物品庫存","Inventory","在庫管理","재고 관리"],
 stock:["有庫存","In stock","在庫あり","재고 있음"],
 soon:["即將到期","Expiring soon","期限間近","만료 예정"],
 expired:["已逾期","Expired","期限切れ","기간 만료"],
 empty:["已用完","Depleted","在庫切れ","소진"],
 all:["全部批次","All lots","全ロット","모든 로트"],
 refresh:["重新整理","Refresh","再読込","새로 고침"],
 add:["＋ 入庫","＋ Receive","＋ 入庫","＋ 입고"],
 period:["到期範圍","Expiry window","期限の範囲","만료 기간"],
 within:["{0} 天內","Within {0} days","{0} 日以内","{0}일 이내"],
 today:["今天到期","Due today","本日期限","오늘 만료"],
 left:["剩 {0} 天","{0} days left","残り {0} 日","{0}일 남음"],
 late:["逾期 {0} 天","{0} days past","{0} 日超過","{0}일 초과"],
 undated:["未設效期","No expiry","期限なし","기한 없음"],
 search:["搜尋品名、位置或批號","Search items, locations or lots","品名・場所・ロットを検索","품명, 위치, 로트 검색"],
 locations:["全部位置","All locations","すべての場所","모든 위치"],
 unplaced:["未指定位置","Unassigned","場所未指定","위치 미지정"],
 stocktake:["批次盤點","Stocktake","棚卸し","재고 실사"],
 countHelp:["填入實際數量，或從目前欄位貼上一欄數字。留空略過，填 0 表示用完。可跨頁盤點最多 24 批。","Type or paste one column of counts. Skip with blanks or use 0 for none. Count up to 24 lots across pages.","実数を入力するか数値を 1 列貼り付けます。空欄は対象外、0 は在庫なし。最大 24 ロット。","수량을 입력하거나 한 열을 붙여 넣으세요. 빈칸은 건너뛰고 0은 소진입니다. 최대 24개 로트까지 가능합니다."],
 countPaste:["未貼上。請核對本頁剩餘列數及 24 批上限，只貼一欄 0 至 1000000 的整數。","Nothing pasted. Check the rows left on this page and the 24-lot limit. Use one column of integers from 0 to 1000000.","貼り付けできません。ページの残り行と 24 ロットの上限を確認し、0〜1000000 の整数を 1 列で貼り付けてください。","붙여 넣지 못했습니다. 남은 행과 24개 한도를 확인하고 0~1000000 사이의 정수 한 열만 붙여 넣으세요."],
 book:["帳面","On hand","帳簿","장부"],
 actual:["實際","Actual","実数","실제"],
 delta:["差異","Diff.","差異","차이"],
 countTotal:["已填 {0} / 24 批","{0} / 24 counted","入力済み {0} / 24","입력 {0} / 24"],
 countReview:["核對差異","Review","差異を確認","차이 확인"],
 countApply:["確認盤點","Apply counts","棚卸確定","실사 반영"],
 countEdit:["返回修改","Edit counts","修正","수정"],
 countSummary:["盤盈 {0} 批　盤虧 {1} 批　相符 {2} 批","{0} over · {1} short · {2} matched","増加 {0} ・ 減少 {1} ・ 一致 {2}","증가 {0} · 감소 {1} · 일치 {2}"],
 countRange:["請填寫 1 至 24 批的實際數量。","Enter actual counts for 1 to 24 lots.","1〜24 ロットの実数を入力してください。","1~24개 로트의 수량을 입력하세요."],
 counted:["盤點完成，已更新 {0} 批","Stocktake complete. Updated {0} lots.","棚卸完了。{0} ロット更新。","실사 완료. {0}개 로트가 변경되었습니다."],
 copy:["複製本頁","Copy page","ページをコピー","페이지 복사"],
 copied:["已複製","Copied","コピーしました","복사됨"],
 prev:["上一頁","Previous","前へ","이전"],next:["下一頁","Next","次へ","다음"],
 start:["按「入庫」登記第一批物品","Choose Receive to add the first lot.","入庫から最初の品物を登録します。","입고로 첫 물품을 등록하세요."],
 none:["沒有符合條件的批次","No matching lots","該当するロットはありません","해당 로트가 없습니다"],
 create:["新增入庫","Receive a lot","新規入庫","신규 입고"],
 edit:["編輯批次","Edit lot","ロットを編集","로트 편집"],
 name:["品名","Item","品名","품명"],
 unit:["單位","Unit","単位","단위"],
 pcs:["件","pcs","個","개"],
 place:["存放位置","Location","保管場所","보관 위치"],
 lot:["批號","Lot","ロット番号","로트 번호"],
 expires:["到期日","Expiry date","有効期限","만료일"],
 quantity:["庫存數量","Quantity","在庫数","수량"],
 remove:["刪除","Delete","削除","삭제"],
 cancel:["取消","Cancel","キャンセル","취소"],
 save:["儲存","Save","保存","저장"],
 saved:["已儲存","Saved","保存しました","저장됨"],
 deleted:["已刪除批次","Lot deleted","削除しました","로트 삭제됨"],
 confirm:["確定永久刪除這批物品？","Permanently delete this lot?","このロットを完全に削除しますか？","이 로트를 영구 삭제할까요?"],
 pick:["領用","Withdraw","出庫","출고"],
 rule:["同品名、單位與位置合併領用。先用即將到期的批次，無效期的最後，略過逾期品。","Uses matching items, units and locations. Earliest expiry first, undated last. Excludes expired lots.","同じ品名・単位・場所から、期限が近い順に出庫します。期限なしは最後、期限切れは除きます。","품명, 단위, 위치가 같은 로트 중 만료일이 빠른 순서로 출고합니다. 기한이 없으면 마지막이며 만료된 로트는 제외합니다."],
 amount:["領用數量","Amount","出庫数","출고 수량"],
 preview:["預覽扣量","Preview","確認","미리 보기"],
 withdraw:["確認領用","Confirm","出庫確定","출고 확인"],
 available:["可用 {0} · 預計領用 {1} 批","Available {0} · {1} lots selected","利用可能 {0} · 対象 {1} ロット","사용 가능 {0} · 대상 {1}개 로트"],
 shortage:["尚缺 {0}，未扣庫存","Short by {0}. Stock unchanged.","{0} 不足しています。未出庫です。","{0} 부족합니다. 재고는 그대로입니다."],
 taken:["已領用 {0}","Withdrew {0}","{0} 出庫しました","{0} 출고됨"],
 invalid:["請填寫必要欄位並核對文字長度和數量。","Check required fields, length and quantity.","必須項目、文字数と数量をご確認ください。","필수 항목, 길이, 수량을 확인하세요."],
 stale:["庫存或日期已變更，請重新整理並核對。","Stock or date changed. Refresh and review.","在庫または日付が変わりました。再読込してください。","재고 또는 날짜가 변경되었습니다. 새로 고침하세요."],
 failure:["操作未確認，請重新整理並核對庫存。","Operation not confirmed. Refresh and check stock.","操作を確認できません。再読込してください。","작업이 확인되지 않았습니다. 새로 고침하세요."],
 unavailable:["請在 AgenticOS 中開啟物品庫存","Open Inventory in AgenticOS","AgenticOS で開いてください","AgenticOS에서 열어 주세요"]
};
const locale=["zh","en","ja","ko"].indexOf(navigator.language.split("-")[0]);
const t=(key,...args)=>strings[key][locale<0?1:locale].replace(/\{(\d+)\}/g,(_,i)=>args[i]);
document.title=t("title");
document.documentElement.lang=locale<0?"en":navigator.language;
for(const el of document.querySelectorAll("[data-t]"))el.textContent=t(el.dataset.t);
for(const id of ["days","location","search","views"])$(id).setAttribute("aria-label",t({days:"period",location:"place",views:"title"}[id]||id));
$("search").placeholder=t("search");
for(const days of [0,7,14,30,60,90,180,365])$("days").add(new Option(days?t("within",days):t("today"),days,false,days===30));
function el(tag,text){
 const node=document.createElement(tag);
 if(text!==undefined)node.textContent=text;
 return node;
}
const icons={
 stock:"M3 8h18v13H3zM2 3h20v5H2zM9 12h6",
 soon:"M3 5h18v16H3zM3 10h18M8 3v4m8-4v4M8 15h4",
 expired:"M12 3 2 21h20ZM12 10v4m0 3v.2",
 empty:"M3 13l4-9h10l4 9v7H3ZM3 13h5l2 3h4l2-3h5",
 all:"M4 6h2m4 0h10M4 12h2m4 0h10M4 18h2m4 0h10"
};
const pageSize=8,countLimit=24;
let page,pageQuery,countingPage,review,countStale=false,view="stock",busy=false,timer,queued=false,editing,plan;
const main=document.querySelector("main"),editor=$("editor"),picking=$("picking"),deleting=$("deleting");
const counting=$("counting"),drafts=new Map();
const modal=()=>document.querySelector("dialog[open]");
const bytes=v=>new TextEncoder().encode(v).length;
for(const [key,path] of Object.entries(icons)){
 const b=el("button"),ns="http://www.w3.org/2000/svg",svg=document.createElementNS(ns,"svg"),p=document.createElementNS(ns,"path");
 svg.setAttribute("viewBox","0 0 24 24");svg.setAttribute("aria-hidden","true");p.setAttribute("d",path);svg.append(p);
 b.dataset.view=key;b.append(svg,t(key),el("b"));$("views").append(b);
 b.onclick=()=>{view=key;refresh()};
}
function controls(){
 if(busy)main.setAttribute("aria-busy","true");else main.removeAttribute("aria-busy");
 for(const field of document.querySelectorAll("button,select,dialog input"))field.disabled=busy;
 $("add").disabled=busy||!page;
 $("prev").disabled=busy||!page?.offset;
 $("next").disabled=busy||page?.next_offset==null;
 $("copy").disabled=$("stocktake").disabled=busy||!page?.items.length;
 $("countPrev").disabled=busy||countStale||!countingPage?.offset;
 $("countNext").disabled=busy||countStale||countingPage?.next_offset==null;
 $("countReview").disabled=busy||countStale;
 $("countApply").disabled=busy||countStale||!review?.changed;
 $("withdraw").disabled=busy||!plan||!!plan.shortage;
 $("back").disabled=busy||!plan?.offset;
 $("more").disabled=busy||plan?.next_offset==null;
}
function say(message="",error=false){
 $("status").classList.toggle("alert",error);
 $("status").textContent=message;
}
async function request(op,fields={}){
 const data=JSON.stringify({op:"inventory_"+op,...fields});
 if(bytes(data)>4096)throw Error("invalid");
 const response=JSON.parse(await host.postMessage(data));
 if(response.error)throw Error(response.error==="inventory_changed"?"stale":"failure");
 return response;
}
async function run(action){
 if(busy)return;
 if(!host){say(t("unavailable"),true);return}
 busy=true;controls();say();
 for(const msg of document.querySelectorAll("[role=alert]"))msg.textContent="";
 try{await action()}
 catch(e){
  const message=t(["invalid","stale"].includes(e.message)?e.message:"failure");
  if(e.message==="stale"&&modal()){queued=true;if(picking.open)resetPlan();if(counting.open)countStale=true}
  if(modal())modal().querySelector("[role=alert]").textContent=message;
  else say(message,true);
 }finally{
  busy=false;controls();
  if(queued&&!modal()){queued=false;refresh()}
 }
}
const quantity=(i,q=i.quantity)=>q+" "+i.unit;
const label=i=>[i.name,i.location||t("unplaced"),i.lot,i.expires].filter(Boolean).join(" · ");
function render(){
 for(const b of $("views").children){
  b.setAttribute("aria-pressed",b.dataset.view===view);
  b.querySelector("b").textContent=page.counts[b.dataset.view];
 }
 $("date").dateTime=page.today;$("date").textContent=page.today;
 $("heading").textContent=t(view)+" · "+page.total;
 const location=$("location"),scope=location.value;
 location.replaceChildren(new Option(t("locations"),""),new Option(t("unplaced"),":"));
 $("places").replaceChildren();
 for(const name of page.locations){
  location.add(new Option(name,":"+name));$("places").append(new Option(name,name));
 }
 if(scope.length>1&&!page.locations.includes(scope.slice(1)))location.add(new Option(scope.slice(1),scope));
 location.value=scope;
 $("items").replaceChildren();
 $("empty").hidden=page.total>0;
 $("items").hidden=!page.total;
 $("empty").querySelector("p").textContent=t(!page.counts.all&&!scope&&!$("search").value&&view==="stock"?"start":"none");
 for(const i of page.items){
  const row=el("li"),info=el("button"),due=el("div"),q=el("span",quantity(i));
  row.dataset.id=i.id;info.className="info";q.className="quantity";due.className="due";
  info.append(el("strong",i.name),el("small",[i.location||t("unplaced"),i.lot].filter(Boolean).join(" · ")));
  info.setAttribute("aria-label",t("edit")+" · "+label(i));info.onclick=()=>edit(i);
  const n=i.days_left;
  const state=!i.quantity?t("empty"):n===null?t("undated"):n===0?t("today"):n<0?t("late",-n):t("left",n);
  const badge=el("b",state);
  if(i.quantity&&n!==null&&n<=page.days)badge.className=n<0?"alert":"soon";
  due.append(badge);
  if(i.expires)due.append(el("time",i.expires));
  row.append(info,due,q);
  if(i.quantity&&(n===null||n>=0)){
   const take=el("button",t("pick"));take.className="pick";take.setAttribute("aria-label",t("pick")+" · "+label(i));
   take.onclick=()=>openPick(i);row.append(take);
  }
  $("items").append(row);
 }
 $("items").scrollTop=0;
 $("page").textContent=position(page);
}
const position=data=>data.total?(data.offset+1)+"–"+(data.offset+data.items.length)+" / "+data.total:"0";
async function load(offset=0,anchor_id){
 const scope=$("location").value;
 const fields={view,days:Number($("days").value),location:scope?scope.slice(1):undefined,
  text:$("search").value.trim(),offset,anchor_id};
 if(offset)Object.assign(fields,{revision:page.revision,today:page.today});
 page=await request("query",fields);
 pageQuery={view:fields.view,days:fields.days,location:fields.location,text:fields.text,revision:page.revision,today:page.today};
 render();
 if(anchor_id)[...$("items").children].find(r=>r.dataset.id===anchor_id)?.scrollIntoView({block:"nearest"});
}
function refresh(offset=0){
 clearTimeout(timer);
 if(busy||modal()){queued=true;return}
 run(()=>load(offset));
}
$("search").oninput=()=>{clearTimeout(timer);timer=setTimeout(()=>refresh(),220)};
$("days").onchange=$("location").onchange=$("refresh").onclick=()=>refresh();
$("prev").onclick=()=>refresh(Math.max(0,page.offset-pageSize));
$("next").onclick=()=>refresh(page.next_offset);
$("copy").onclick=()=>run(async()=>{
 const lines=page.items.map(i=>[i.name,i.quantity,i.unit,i.location,i.lot,i.expires].map(v=>typeof v==="string"&&v?"'"+v:v).join("\t"));
 lines.unshift(["name","quantity","unit","place","lot","expires"].map(k=>t(k)).join("\t"));
 if(await host.postMessage("clip\n"+lines.join("\n"))!=="OK")throw Error();
 say(t("copied"));
});
function showDelta(cell,value){
 cell.textContent=value==null?"—":(value>0?"+":"")+value;
 cell.className=value>0?"gain":value<0?"loss":"";
}
function countMeter(){
 $("countTotal").textContent=t("countTotal",drafts.size);
 for(const input of $("countRows").querySelectorAll("input")){
  input.readOnly=drafts.size===countLimit&&!drafts.has(input.dataset.id)&&input.validity.valid;
 }
}
// 只從使用者實際貼上的純文字讀值。先檢查整欄，跨頁與無效內容都不套用。
$("countRows").onpaste=e=>{
 if(!e.target.matches("input"))return;
 const text=e.clipboardData?.getData("text/plain");
 if(!text||!/[\t\n\r]/.test(text))return;
 e.preventDefault();
 if(countStale||busy||review)return;
 const error=counting.querySelector("[role=alert]");
 error.textContent=t("countPaste");
 if(text.length>4096||text.includes("\t"))return;
 const parts=text.replace(/\r\n?/g,"\n").replace(/\n$/,"").split("\n");
 const start=e.target.closest("tr").sectionRowIndex;
 if(start+parts.length>countingPage.items.length)return;
 const edits=[];
 let total=drafts.size;
 for(const [index,raw] of parts.entries()){
  const value=raw.trim();
  if(!value)continue;
  if(!/^[0-9]+$/.test(value)||Number(value)>1000000)return;
  const item=countingPage.items[start+index];
  if(!drafts.has(item.id)&&++total>countLimit)return;
  edits.push({item,quantity:Number(value),row:$("countRows").rows[start+index]});
 }
 for(const {item,quantity,row} of edits){
  drafts.set(item.id,{item,quantity});
  row.querySelector("input").value=quantity;
  showDelta(row.lastElementChild,quantity-item.quantity);
 }
 error.textContent="";
 countMeter();
};
function countTable(){
 const checked=!!review;
 $("countHelp").hidden=$("countReview").hidden=checked;
 $("countSummary").hidden=$("countEdit").hidden=$("countApply").hidden=!checked;
 $("countPager").hidden=checked||(!countingPage.offset&&countingPage.next_offset==null);
 $("countPage").textContent=position(countingPage);
 $("countSummary").textContent=checked?t("countSummary",review.increased,review.decreased,review.unchanged):"";
 const rows=$("countRows");
 rows.replaceChildren();
 const items=checked?review.items.map(r=>drafts.get(r.id).item):countingPage.items;
 for(const [index,item] of items.entries()){
  const row=rows.insertRow(),name=el("th",item.name),value=drafts.get(item.id)?.quantity;
  name.scope="row";
  name.id="countLot"+index;
  name.append(el("small",[item.location||t("unplaced"),item.lot,item.expires].filter(Boolean).join(" · ")));
  row.append(name);
  const book=row.insertCell(),actual=row.insertCell(),diff=row.insertCell();
  book.append(String(item.quantity),el("small",item.unit));
  if(checked){
   const result=review.items[index];
   actual.textContent=result.quantity;
   showDelta(diff,result.delta);
   continue;
  }
  const input=el("input");
  input.type="number";input.min="0";input.max="1000000";input.step="1";
  input.inputMode="numeric";input.autocomplete="off";input.autofocus=index===0;
  input.value=value??"";input.dataset.id=item.id;
  input.setAttribute("aria-labelledby",name.id+" actual");
  input.setAttribute("aria-describedby","countHelp");
  actual.append(input);
  showDelta(diff,value==null?null:value-item.quantity);
  input.oninput=()=>{
   const previous=drafts.size;
   const filled=input.value!==""&&input.validity.valid;
   if(filled)drafts.set(item.id,{item,quantity:input.valueAsNumber});
   else drafts.delete(item.id);
   if(!countStale)counting.querySelector("[role=alert]").textContent="";
   showDelta(diff,filled?input.valueAsNumber-item.quantity:null);
   if(drafts.size!==previous)countMeter();
  };
 }
 countMeter();
 counting.querySelector(".countScroll").scrollTop=0;
 controls();
}
$("stocktake").onclick=()=>{
 drafts.clear();review=null;countStale=false;countingPage=page;
 counting.querySelector("[role=alert]").textContent="";
 countTable();
 counting.showModal();
};
function countFocus(){
 const target=review?$("countEdit"):$("countRows").querySelector("input:not([readonly])");
 target?.focus();
}
async function countNavigate(offset){
 if(!$("countForm").reportValidity())return;
 await run(async()=>{
  countingPage=await request("query",{...pageQuery,offset});
  countTable();
 });
 if(!countStale)countFocus();
}
$("countNext").onclick=()=>countNavigate(countingPage.next_offset);
$("countPrev").onclick=()=>countNavigate(Math.max(0,countingPage.offset-pageSize));
$("countForm").onsubmit=async e=>{
 e.preventDefault();
 if(review||countStale||busy)return;
 if(!drafts.size||drafts.size>countLimit){
  counting.querySelector("[role=alert]").textContent=t("countRange");
  countFocus();
  return;
 }
 const counts=Array.from(drafts,([id,{quantity}])=>({id,quantity}));
 await run(async()=>{
  const result=await request("count_preview",{revision:page.revision,today:page.today,counts});
  review={...result,counts};
  countTable();
 });
 if(review)countFocus();
};
$("countEdit").onclick=()=>{review=null;countTable();countFocus()};
$("countApply").onclick=()=>{
 if(!review?.changed||countStale)return;
 const {revision,today,counts}=review;
 run(async()=>{
  const saved=await request("count",{revision,today,counts});
  counting.close();
  await load(0,counts[0].id);
  say(t("counted",saved.applied));
 });
};
counting.addEventListener("close",()=>{
 drafts.clear();review=null;countingPage=null;
 $("countRows").replaceChildren();
});
function edit(item){
 editing=item;
 $("editTitle").textContent=t(item?"edit":"create");
 $("remove").hidden=!item;
 const initial=item||{quantity:1,unit:t("pcs"),location:$("location").value.slice(1)};
 for(const key of ["name","unit","quantity","lot","expires"])$(key).value=initial[key]??"";
 $("place").value=initial.location;
 editor.querySelector("[role=alert]").textContent="";
 editor.showModal();
}
$("add").onclick=()=>edit(null);
$("remove").onclick=()=>{
 $("removeName").textContent=label(editing)+" · "+quantity(editing);
 deleting.querySelector("[role=alert]").textContent="";
 deleting.showModal();
};
async function save(op,fields){
 const result=await request(op,{revision:page.revision,...fields});
 for(const dialog of [deleting,editor,picking])if(dialog.open)dialog.close();
 if(op==="create"||op==="update"){
  view="all";$("location").value="";$("search").value="";
 }
 await load(0,result.created?.[0]||result.item?.id||fields.id);
 say(op==="withdraw"?t("taken",quantity(editing,result.withdrawn)):t(op==="delete"?"deleted":"saved"));
}
$("editForm").onsubmit=e=>{
 e.preventDefault();
 run(async()=>{
  const item={name:$("name").value.trim(),unit:$("unit").value.trim(),lot:$("lot").value.trim(),location:$("place").value.trim(),
   quantity:$("quantity").valueAsNumber,expires:$("expires").value};
  if(!item.name||!item.unit||bytes(item.name)>160||bytes(item.unit)>32||bytes(item.location)>80||bytes(item.lot)>80)throw Error("invalid");
  if(editing)await save("update",{id:editing.id,item});
  else await save("create",{items:[item]});
 });
};
$("deleteForm").onsubmit=e=>{e.preventDefault();run(()=>save("delete",{id:editing.id}))};
function resetPlan(){
 plan=null;$("plan").replaceChildren();$("summary").textContent="";
 $("planFooter").hidden=true;$("withdraw").disabled=true;
 picking.querySelector("[role=alert]").textContent="";
}
function openPick(item){
 editing=item;resetPlan();$("amount").value=1;
 $("pickTitle").textContent=[t("pick"),item.name,item.location||t("unplaced"),item.unit].join(" · ");
 picking.showModal();
}
function preview(offset=0){
 run(async()=>{
  plan=await request("pick",{revision:page.revision,id:editing.id,amount:$("amount").valueAsNumber,today:page.today,offset});
  $("summary").textContent=t("available",quantity(editing,plan.available),plan.total);
  if(plan.shortage)picking.querySelector("[role=alert]").textContent=t("shortage",quantity(editing,plan.shortage));
  $("plan").replaceChildren();
  for(const i of plan.items){
   const row=el("li");
   row.append(el("span",[i.lot,i.expires||t("undated")].filter(Boolean).join(" · ")),el("strong",i.quantity+" − "+i.take+" → "+i.left));
   $("plan").append(row);
  }
  $("planFooter").hidden=!offset&&plan.next_offset==null;
  $("pickPage").textContent=position(plan);
 });
}
$("amount").oninput=resetPlan;
$("pickForm").onsubmit=e=>{e.preventDefault();preview()};
$("more").onclick=()=>preview(plan.next_offset);
$("back").onclick=()=>preview(Math.max(0,plan.offset-pageSize));
$("withdraw").onclick=()=>{
 if(plan&&!plan.shortage&&plan.amount===$("amount").valueAsNumber)
  run(()=>save("withdraw",{revision:plan.revision,today:plan.today,id:editing.id,amount:plan.amount}));
};
for(const b of document.querySelectorAll("[data-close]"))b.onclick=()=>b.closest("dialog").close();
for(const d of document.querySelectorAll("dialog")){
 d.addEventListener("close",()=>{if(queued&&!busy&&!modal()){queued=false;refresh()}});
 d.addEventListener("cancel",e=>{if(busy)e.preventDefault()});
}
window.addEventListener("agenticos-editor-close",()=>host?.postMessage(busy||modal()?"stay":"close"));
document.addEventListener("keydown",e=>{
 if(busy||modal()||!(e.ctrlKey||e.metaKey))return;
 if(e.key.toLowerCase()==="f"){e.preventDefault();$("search").focus();$("search").select()}
 if(e.key.toLowerCase()==="n"&&page){e.preventDefault();edit(null)}
});
controls();refresh();
})();
