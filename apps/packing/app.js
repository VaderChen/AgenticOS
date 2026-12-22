"use strict";
(()=>{
const $=id=>document.getElementById(id),host=window.webkit?.messageHandlers?.documentEditor;
const lang=["zh","en","ja","ko"].indexOf(navigator.language.split("-")[0]);
const strings={
 title:["行李清單","Packing List","持ち物リスト","여행 짐 목록"],
 welcome:["準備下一趟旅行","Plan your next trip","次の旅行を準備","다음 여행 준비"],
 intro:["從空白清單或週末範本開始。記下件數與重量，裝好就打勾。","Start with a blank list or a weekend template. Add weights and check off packed items.","空のリストや週末用のひな形で数と重さを記録し、荷造りを確認できます。","빈 목록이나 주말 여행 예시로 시작하세요. 수량과 무게를 기록하고 챙긴 짐을 표시하세요."],
 first:["建立第一趟旅程","Create first trip","最初の旅行を作成","첫 여행 만들기"],
 newTrip:["新增旅程","New trip","旅行を追加","새 여행"],
 editTrip:["編輯旅程","Edit trip","旅行を編集","여행 편집"],
 duplicate:["複製旅程清單","Reuse list","リストを複製","목록 복사"],
 reuse:["會沿用物品和備註，已裝件數從零開始。","Items and notes are copied. Packed quantities start at zero.","持ち物とメモを複製し、準備済みの数をゼロに戻します。","품목과 메모를 복사하고 챙긴 수량은 0으로 시작합니다."],
 trips:["切換旅程","Switch trip","旅行を切り替え","여행 전환"],
 tripName:["旅程名稱","Trip name","旅行名","여행 이름"],
 date:["出發日","Departure","出発日","출발일"],
 noDate:["出發日未定","No date set","出発日未定","날짜 미정"],
 template:["開始方式","Start with","ひな形","시작 목록"],
 blank:["空白清單","Blank list","空のリスト","빈 목록"],
 weekend:["週末旅行 · 6 種物品","Weekend trip · 6 items","週末旅行 · 6 品目","주말 여행 · 6개 품목"],
 kit:[["證件","手機充電器","耳機","換洗衣物","盥洗用品","襪子"],["ID","Phone charger","Headphones","Change of clothes","Toiletries","Socks"],["身分証","充電器","イヤホン","着替え","洗面用具","靴下"],["신분증","충전기","이어폰","갈아입을 옷","세면도구","양말"]],
 carryLimit:["隨身限重（g）","Carry-on limit (g)","機内持込上限 (g)","휴대 한도 (g)"],
 checkedLimit:["託運限重（g）","Checked limit (g)","預け荷物上限 (g)","위탁 한도 (g)"],
 limitHint:["留空表示不設限重。","Leave blank for no limit.","空欄は制限なし。","비워 두면 제한이 없습니다."],
 bag:["收納位置","Bag","荷物","가방"],
 carry:["隨身","Carry-on","機内持込","휴대"],checked:["託運","Checked","預け荷物","위탁"],
 any:["全部行李","All bags","全ての荷物","모든 가방"],
 progress:["裝箱進度","Packed","準備状況","준비 상태"],
 remaining:["還有 {0} 件未裝","Left to pack · {0}","残り {0} 点","남은 수량 {0}개"],
 complete:["全部裝好了","All packed","準備完了","모두 챙김"],
 unknown:["{0} 件未秤重","Unweighed · {0}","未計量 {0} 点","무게 미입력 {0}개"],
 over:["超重 {0}","Over by {0}","{0} 超過","{0} 초과"],
 all:["全部","All","全て","전체"],pending:["未裝完","To pack","未完了","남은 짐"],done:["已裝好","Packed","準備済み","완료"],
 find:["搜尋物品或備註","Find items or notes","持ち物・メモを検索","품목 또는 메모 검색"],
 add:["新增物品","Add item","品目を追加","품목 추가"],edit:["編輯物品","Edit item","品目を編集","품목 편집"],
 itemName:["物品名稱","Item name","品名","품목 이름"],
 quantity:["總件數","Quantity","数量","전체 수량"],packed:["已裝件數","Packed quantity","準備済みの数","챙긴 수량"],
 grams:["每件重量（g）","Weight each (g)","単位重量 (g)","개당 무게 (g)"],
 unweighed:["未秤重","Unweighed","未計量","미입력"],note:["備註","Note","メモ","메모"],
 none:["沒有符合條件的物品","No matching items","該当する持ち物はありません","일치하는 품목이 없습니다"],
 start:["按「新增物品」開始打包","Select Add item to get started","「品目を追加」で始めましょう","품목을 추가해 시작하세요"],
 copy:["複製本頁清單","Copy this page","このページをコピー","이 페이지 복사"],
 copied:["已複製","Copied","コピーしました","복사됨"],prev:["上一頁","Previous page","前のページ","이전 페이지"],next:["下一頁","Next page","次のページ","다음 페이지"],
 refresh:["重新整理","Refresh","再読み込み","새로 고침"],cancel:["取消","Cancel","キャンセル","취소"],save:["儲存","Save","保存","저장"],
 remove:["刪除","Delete","削除","삭제"],removeTrip:["刪除旅程及所有物品？","Delete trip and all its items?","旅行と全ての持ち物を削除しますか？","여행과 모든 품목을 삭제할까요?"],
 removeItem:["刪除這項物品？","Delete item?","品目を削除しますか？","품목을 삭제할까요?"],
 warning:["「{0}」刪除後無法復原。","Deleting “{0}” cannot be undone.","「{0}」は削除後に復元できません。","‘{0}’ 삭제는 되돌릴 수 없습니다."],
 saved:["已儲存","Saved","保存しました","저장됨"],removed:["已刪除","Deleted","削除しました","삭제됨"],
 invalid:["請填寫名稱。名稱最多 120 位元組，備註及搜尋最多 240 位元組。","Enter a name up to 120 bytes. Notes and searches allow 240 bytes.","名前は必須で120バイト以内、メモと検索は240バイト以内です。","이름은 필수이며 120바이트까지, 메모와 검색은 240바이트까지 가능합니다."],
 more:["已裝件數不能超過總件數。","Packed quantity exceeds total.","準備済みの数が数量を超えています。","챙긴 수량이 전체 수량보다 많습니다."],
 changed:["清單已變更。請重新整理後再核對。","List changed. Refresh and review.","変更があります。再読み込みして確認してください。","변경이 있습니다. 새로 고침 후 확인하세요."],
 failure:["無法讀寫清單。請重新整理後再試。","Could not access list. Refresh and retry.","リストを再読み込みしてください。","목록을 새로 고침하세요."],
 limit:["每個帳號最多 24 趟旅程，每趟最多 128 種物品。","Up to 24 trips and 128 items per trip.","旅行は24件、各旅行は128品目までです。","여행은 최대 24개, 각 여행당 128개 품목까지 가능합니다."]
};
const t=(key,...args)=>args.reduce((s,x,i)=>s.replaceAll("{"+i+"}",()=>x),strings[key][lang<0?1:lang]);
const shapes={
 title:"M6 6h12a3 3 0 0 1 3 3v9a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V9a3 3 0 0 1 3-3ZM9 6V3h6v3M7 20v2m10-2v2M7 10v6m3-3 2 2 5-5",
 add:"M12 5v14M5 12h14",refresh:"M20 11a8 8 0 1 0-2 7M20 4v7h-7",
 copy:"M9 8h11v13H9zM15 5V3H4v13h2",editTrip:"M4 20l5-1L21 7l-4-4L5 15zM14 6l4 4",
 carry:"M4 20V9a8 6 0 0 1 16 0v11zM8 19v-6h8v6M10 8h4",checked:"M3 8h18v12H3zM9 8V4h6v4M7 8v12M17 8v12",
 find:"M17 10a7 7 0 1 1-14 0 7 7 0 1 1 14 0M15 15l6 6",prev:"m15 5-7 7 7 7",next:"m9 5 7 7-7 7"
};
function icon(key){
 const make=name=>document.createElementNS("http://www.w3.org/2000/svg",name);
 const svg=make("svg"),path=make("path");
 svg.setAttribute("viewBox","0 0 24 24");svg.setAttribute("aria-hidden","true");
 path.setAttribute("d",shapes[key]);svg.append(path);return svg;
}
function el(tag,cls,text){
 const n=document.createElement(tag);n.className=cls;
 if(text!=null)n.textContent=text;
 return n;
}
function label(n,key){n.title=t(key);n.setAttribute("aria-label",t(key))}
const main=document.querySelector("main"),editor=$("editor"),confirm=$("confirm");
document.documentElement.lang=lang<0?"en":navigator.language;
document.title=t("title");
document.querySelectorAll("[data-t]").forEach(n=>n.textContent=t(n.dataset.t));
document.querySelector("h1").prepend(icon("title"));$("empty").prepend(icon("title"));
for(const id of ["refresh","editTrip","duplicate","find","copy","prev","next","add","newTrip"]){
 label($(id),id);$(id).prepend(icon(id==="duplicate"?"copy":id==="newTrip"?"add":id));
}
label($("trips"),"trips");label($("views"),"progress");label($("filter"),"bag");label($("query"),"find");
$("query").placeholder=t("find");$("grams").placeholder=t("unweighed");
for(const id of ["filter","bag","template"]){
 for(const key of id==="template"?["blank","weekend"]:id==="bag"?["carry","checked"]:["any","carry","checked"])$(id).add(new Option(t(key),key));
}
const encoder=new TextEncoder();
const valid=(s,max)=>encoder.encode(s).length<=max&&!/[\p{Cc}\u2028-\u202e\u2066-\u2069]/u.test(s);
const mass=g=>g<1000?g+" g":(g/1000).toLocaleString(document.documentElement.lang,{maximumFractionDigits:3})+" kg";
let busy=false,blocked=false,failure="",page=null,editing=null,view="all",text="";
function message(key,error=false){
 const n=editor.open?$("invalid"):page?.trip?$("message"):$("emptyError");
 if(!page)$("empty").hidden=false;
 n.classList.toggle("error",error);
 n.textContent=key?t(key):"";
}
function controls(){
 if(busy)main.setAttribute("aria-busy","true");else main.removeAttribute("aria-busy");
 for(const n of document.querySelectorAll("main button,main select,main input,#entry button,#entry input,#entry select")){
  n.disabled=busy||(blocked&&!["refresh","cancel"].includes(n.id)&&!editor.contains(n));
 }
 for(const id of ["save","remove"])$(id).disabled=busy||blocked;
 $("prev").disabled=busy||blocked||page?.prev_offset==null;
 $("next").disabled=busy||blocked||page?.next_offset==null;
 $("copy").disabled=busy||blocked||!page?.items.length;
}
async function run(action){
 if(busy)return;
 let focus=document.activeElement;
 busy=true;controls();message("");
 try{const next=await action();if(next instanceof HTMLElement)focus=next}
 catch(e){
  const key=["invalid","changed","limit"].includes(e.message)?e.message:"failure";
  blocked=key==="changed"||key==="failure";
  failure=key;message(key,true);
 }finally{
  busy=false;controls();
  if(document.activeElement===document.body&&focus?.isConnected)focus.focus({preventScroll:true});
 }
}
async function request(op,params){
 const result=JSON.parse(await host.postMessage(JSON.stringify({op:"packing_"+op,...params})));
 if(result.error==="packing_changed")throw Error("changed");
 if(result.error||!result.revision)throw Error("failure");
 return result;
}
function drawBag(key){
 const n=$(key),s=page.totals[key],limit=page.trip[key+"_limit_g"];
 const title=el("div","flex");title.append(icon(key),el("span","grow",t(key)),el("span","count",s.packed+" / "+s.quantity));
 n.replaceChildren(title,el("span","weight",mass(s.grams)+(limit?" / "+mass(limit):"")));
 n.classList.toggle("over",s.over_g>0);
 if(s.over_g)n.append(el("small","alert",t("over",mass(s.over_g))));
 if(s.unknown)n.append(el("small","",t("unknown",s.unknown)));
}
function row(x,i){
 const done=x.packed===x.quantity,n=el("div",done?"row done":"row");
 const tick=el("label","tick"),check=el("input","");
 check.id="check-"+x.id;tick.htmlFor=check.id;check.type="checkbox";check.checked=done;check.indeterminate=!done&&x.packed>0;
 check.setAttribute("aria-label",x.name+" · "+t("packed")+" "+x.packed+" / "+x.quantity);
 check.onchange=()=>{
  const packed=check.checked?x.quantity:0;
  check.checked=done;check.indeterminate=!done&&x.packed>0;
  run(async()=>{
   await write("mark",{updates:[{id:x.id,packed}]});
   const rows=$("items").querySelectorAll("input");
   const focus=$(check.id)||rows[Math.min(i,rows.length-1)]||$("add");
   return focus;
  });
 };
 tick.append(check);
 const button=el("button",""),info=el("span","grow");
 info.append(el("b","",x.name));
 const detail=[x.grams?mass(x.grams)+(x.quantity>1?" × "+x.quantity:""):t("unweighed"),x.note].filter(Boolean);
 info.append(el("small","detail",detail.join(" · ")));
 const tag=el("span","tag "+x.bag,t(x.bag));tag.prepend(icon(x.bag));
 button.append(info,tag,el("span","count",x.packed+" / "+x.quantity),icon("next"));button.onclick=()=>edit("item",x);
 n.append(tick,button);return n;
}
function render(note){
 const p=page,trip=p.trip;
 $("empty").hidden=$("first").hidden=!!trip;
 document.querySelector("aside").hidden=document.querySelector("section").hidden=!trip;
 $("items").replaceChildren();
 $("trips").replaceChildren(...p.trips.map(x=>new Option(x.name,x.id,false,x.id===trip?.id)));
 message(note);
 if(!trip)return;
 $("departure").textContent=trip.date||t("noDate");
 const s=p.totals.all;
 $("fraction").textContent=s.packed+" / "+s.quantity;
 $("progress").max=s.quantity||1;$("progress").value=s.packed;
 $("remaining").textContent=!s.quantity?t("start"):s.quantity===s.packed?t("complete"):t("remaining",s.quantity-s.packed);
 drawBag("carry");drawBag("checked");
 for(const b of $("views").children)b.setAttribute("aria-pressed",String(b.dataset.view===view));
 $("items").append(...p.items.map(row));$("items").hidden=!p.total;
 $("none").hidden=!!p.total;$("none").textContent=t(s.quantity?"none":"start");
 $("range").textContent=p.total?(p.offset+1)+"–"+(p.offset+p.items.length)+" / "+p.total:"0";
}
async function read(extra={},note=""){
 const params={view,text,trip_id:page?.trip?.id,...extra};
 if($("filter").value!=="any")params.bag=$("filter").value;
 const old=$("items").scrollTop;
 page=await request("query",params);blocked=false;render(note);
 $("items").scrollTop=extra.anchor_id?0:extra.offset===page.offset?old:0;
 if(extra.anchor_id)$("check-"+extra.anchor_id)?.closest(".row").scrollIntoView({block:"nearest"});
}
function reset(id,extra={},note=""){
 view="all";text=$("query").value="";$("filter").value="any";
 return read({trip_id:id,...extra},note);
}
async function write(op,params){
 const trip_id=page.trip?.id;
 const data={revision:page.revision,...params};
 if(op!=="trip_create")data.trip_id=trip_id;
 const result=await request(op,data);
 if(editor.open)editor.close();
 const revision=result.revision;
 if(op==="trip_delete")return reset(undefined,{revision},"removed");
 if(op==="trip_create")return reset(result.trip.id,{revision},"saved");
 if(op==="add"||op==="update")return reset(trip_id,{revision,anchor_id:result.ids?.[0]||result.item.id},"saved");
 return read({revision,offset:page.offset},op==="delete"?"removed":"saved");
}
function edit(type,x){
 if(busy||blocked||!page)return;
 const isTrip=type!=="item",reuse=type==="reuse";
 if((!x||reuse)&&(isTrip?page.trips.length>=24:page.item_count>=128))return message("limit",true);
 editing={type,x};
 $("caption").textContent=t(reuse?"duplicate":isTrip?(x?"editTrip":"newTrip"):(x?"edit":"add"));
 $("nameLabel").textContent=t(isTrip?"tripName":"itemName");
 // WebKit 仍會檢查已隱藏的日期欄位。停用整組未使用的欄位，讓驗證只涵蓋這次的編輯。
 $("entry").reset();
 $("tripFields").disabled=$("tripFields").hidden=!isTrip;
 $("itemFields").disabled=$("itemFields").hidden=isTrip;
 $("remove").hidden=!x||reuse;$("source").hidden=!!x||reuse;$("reuse").hidden=!reuse;
 $("name").value=reuse?"":x?.name||"";
 $("date").value=!reuse&&x?.date||"";$("template").value="blank";
 $("carryLimit").value=x?.carry_limit_g||"";$("checkedLimit").value=x?.checked_limit_g||"";
 $("bag").value=x?.bag||($("filter").value==="checked"?"checked":"carry");
 $("grams").value=x?.grams||"";$("quantity").value=x?.quantity||1;$("packed").value=x?.packed||0;
 $("note").value=x?.note||"";$("invalid").textContent="";
 editor.showModal();
}
$("entry").onsubmit=e=>{
 e.preventDefault();
 if(busy||blocked)return;
 const {type,x}=editing;
 const name=$("name").value.trim(),note=$("note").value.trim();
 if(!name||!valid(name,120)||!valid(note,240))return message("invalid",true);
 if(type==="item"){
  const item={name,note,bag:$("bag").value,quantity:+$("quantity").value,packed:+$("packed").value,grams:+$("grams").value};
  if(item.packed>item.quantity)return message("more",true);
  return run(()=>x?write("update",{id:x.id,item}):write("add",{items:[item]}));
 }
 const trip={name,date:$("date").value,carry_limit_g:+$("carryLimit").value,checked_limit_g:+$("checkedLimit").value};
 if(type==="reuse")return run(()=>write("trip_create",{trip,copy_from:x.id}));
 if(x)return run(()=>write("trip_update",{trip}));
 const items=$("template").value==="weekend"?t("kit").map((name,i)=>({name,bag:i<3?"carry":"checked",quantity:i===3||i===5?2:1})):undefined;
 run(()=>write("trip_create",{trip,items}));
};
$("remove").onclick=()=>{
 $("question").textContent=t(editing.type==="item"?"removeItem":"removeTrip");
 $("warning").textContent=t("warning",editing.x.name);confirm.showModal();
};
$("keep").onclick=()=>confirm.close();
$("delete").onclick=()=>{
 confirm.close();
 run(()=>editing.type==="item"?write("delete",{id:editing.x.id}):write("trip_delete",{}));
};
$("cancel").onclick=()=>editor.close();
editor.oncancel=e=>{if(busy)e.preventDefault()};
editor.onclose=()=>{if(blocked&&$("invalid").textContent)message(failure,true)};
$("newTrip").onclick=$("first").onclick=()=>edit("trip");
$("duplicate").onclick=()=>edit("reuse",page.trip);
$("editTrip").onclick=()=>edit("trip",page.trip);
$("add").onclick=()=>edit("item");
$("trips").onchange=()=>run(()=>reset($("trips").value));
$("refresh").onclick=()=>run(()=>reset(blocked?undefined:page?.trip?.id));
$("filter").onchange=()=>run(()=>read());
for(const key of ["all","pending","packed"]){
 const b=el("button","",t(key==="packed"?"done":key));
 b.dataset.view=key;b.onclick=()=>run(()=>{view=key;return read()});$("views").append(b);
}
for(const id of ["prev","next"])$(id).onclick=()=>run(()=>read({revision:page.revision,offset:page[id+"_offset"]}));
$("search").onsubmit=e=>{
 e.preventDefault();
 const q=$("query").value.trim();
 if(!valid(q,240))return message("invalid",true);
 run(()=>{text=q;return read()});
};
$("query").oninput=()=>{if(text&&!$("query").value)$("search").requestSubmit()};
$("copy").onclick=()=>run(async()=>{
 const safe=s=>/^[=+@-]/.test(s)?"'"+s:s;
 const lines=[safe(page.trip.name)+" "+page.trip.date,...page.items.map(x=>[safe(x.name),t(x.bag),x.packed+"/"+x.quantity,x.grams?mass(x.grams):t("unweighed"),safe(x.note)].join("\t"))];
 if(await host.postMessage("clip\n"+lines.join("\n"))!=="OK")throw Error("failure");
 message("copied");
});
window.addEventListener("agenticos-editor-close",()=>host?.postMessage(busy||editor.open?"stay":"close"));
window.addEventListener("keydown",e=>{
 if(busy||blocked||editor.open||!page||!(e.metaKey||e.ctrlKey)||e.altKey||e.isComposing)return;
 const key=e.key.toLowerCase();
 if(key==="n"){e.preventDefault();edit(page.trip?"item":"trip")}
 if(key==="f"&&page.trip){e.preventDefault();$("query").focus();$("query").select()}
});
run(()=>read());
})();
