"use strict";
(()=>{
const $=id=>document.getElementById(id),host=window.webkit?.messageHandlers?.documentEditor;
const lang=["zh","en","ja","ko"].indexOf(navigator.language.split("-")[0]);
const strings={
 title:["採買清單","Shopping List","買い物リスト","장보기 목록"],
 welcome:["這次要買什麼？","What do you need?","何を買いますか？","무엇을 살까요?"],
 intro:["逐項加入，或貼上食譜的採買清單。買到就打勾，輸入實付單價就能對照預算。","Add items or paste a shopping list from Recipe Scaler. Check off purchases and enter actual prices to track your budget.","品目を追加するか、レシピの買い物リストを貼り付けます。購入済みにチェックし、実際の単価を記録しましょう。","품목을 추가하거나 레시피 구매 목록을 붙여넣으세요. 구매한 항목을 체크하고 실제 단가를 기록하세요."],
 first:["建立第一份清單","Create first list","リストを作成","첫 목록 만들기"],
 newList:["新增清單","New list","リストを追加","새 목록"],
 editList:["編輯清單","Edit list","リストを編集","목록 편집"],
 duplicate:["複製清單","Reuse list","リストを複製","목록 복사"],
 reuse:["沿用預算、品項與估價，清除已買件數和實付。","Keep the budget, items and estimates. Reset purchases and actual prices.","予算・品目・見積単価を引き継ぎ、購入数と実際の単価をリセットします。","예산, 품목, 예상 단가는 유지하고 구매 수량과 실제 단가는 초기화합니다."],
 lists:["切換清單","Switch list","リスト切替","목록 전환"],
 listName:["清單名稱","List name","リスト名","목록 이름"],
 budget:["預算","Budget","予算","예산"],
 budgetHelp:["預算可留空。每份清單使用同一幣別。","Optional. Use one currency per list.","予算は任意です。通貨はリスト内で統一します。","예산은 선택 사항입니다. 목록별로 같은 통화를 쓰세요."],
 noBudget:["未設預算","No budget set","予算なし","예산 미설정"],
 progress:["採買進度","Purchased","購入状況","구매 진행"],
 remaining:["還有 {0} 件待買","{0} left to buy","残り {0} 点","남은 수량 {0}개"],
 complete:["全部買齊了","All bought","購入完了","모두 구매함"],
 planned:["原估金額","Original estimate","当初の見積額","초기 예상액"],
 spent:["已買實付","Spent","支払い済み","실제 지출"],
 remainingCost:["待買估價","Still to buy","未購入の見積額","남은 예상액"],
 projected:["預計合計","Projected total","合計見込み","예상 합계"],
 unknown:["另有 {0} 件未計價","{0} unpriced","価格未入力 {0} 点","단가 미입력 {0}개"],
 subtotal:["小計 {0}","Subtotal {0}","小計 {0}","소계 {0}"],
 over:["預計超支 {0}","Over budget by {0}","予算を {0} 超過","예산 초과 {0}"],
 minimum:["至少超支 {0}","Over by at least {0}","少なくとも {0} 超過","최소 {0} 초과"],
 balance:["預計剩餘 {0}","Budget left {0}","残り予算 {0}","남은 예산 {0}"],
 incomplete:["補齊單價後可核對預算","Enter missing prices to check budget","全ての単価を入力して予算を確認","단가 입력 후 예산 확인"],
 all:["全部","All","全て","전체"],pending:["待買","To buy","未購入","미구매"],done:["已買齊","Bought","購入済み","구매 완료"],
 unpriced:["缺單價","Unpriced","単価未入力","단가 없음"],
 find:["搜尋品項、規格或備註","Find item, size or note","品目・規格・メモを検索","품목, 규격, 메모 검색"],
 paste:["貼上","Paste","貼り付け","붙여넣기"],
 source:["從食譜或試算表貼上","Paste from a recipe or spreadsheet","レシピや表から貼り付け","레시피나 표에서 붙여넣기"],
 guide:["貼上「食譜份量換算」的採買清單，或每行一個品名。可用 Tab 依序加上件數、規格、預估單價及備註。每次最多 24 項。","Paste Recipe Scaler’s shopping list or one name per line. Optional tab columns are quantity, size, estimated unit price and note. Up to 24 rows.","レシピの買い物リストか、1 行に 1 品名を貼り付けます。数量、規格、見積単価、メモはタブ区切りで追加可能。最大 24 件です。","레시피의 구매 목록을 붙여넣거나 한 줄에 한 품목씩 입력하세요. 탭으로 수량, 규격, 예상 단가, 메모를 추가할 수 있습니다. 최대 24개입니다."],
 preview:["將新增 {0} 項","{0} items to add","{0} 件を追加","{0}개 추가 예정"],
 need:["需用 {0}","Need {0}","必要量 {0}","필요량 {0}"],
 badPaste:["請核對欄位和數量，或分批貼上。","Check columns and quantities, or paste fewer rows.","項目と数量を確認するか、分けて貼り付けてください。","열과 수량을 확인하거나 나누어 붙여넣으세요."],
 add:["新增品項","Add item","品目を追加","품목 추가"],edit:["編輯品項","Edit item","品目を編集","품목 편집"],
 itemName:["品項名稱","Item name","品名","품목 이름"],
 quantity:["總件數","Quantity","数量","전체 수량"],bought:["已買件數","Quantity bought","購入数","구매 수량"],
 unit:["每件規格","Unit or pack size","単位・包装量","단위 또는 포장 규격"],note:["備註","Note","メモ","메모"],
 price:["預估單價","Est. unit price","見積単価","예상 단가"],paid:["實付單價","Paid per unit","購入単価","실제 단가"],
 hint:["單價可留空，免費填 0。實付單價適用於全部已買件數。","Blank means unknown. Enter 0 if free. One actual price applies to all units bought.","不明は空欄、無料は 0。購入単価は購入済みの全個数に適用されます。","미정은 공란, 무료는 0입니다. 실제 단가는 구매 수량 전체에 적용됩니다."],
 badPrice:["金額請填非負數，整數最多 9 位、小數最多 2 位。","Use nonnegative prices with up to 9 digits and 2 decimal places.","金額は 0 以上、整数 9 桁、小数 2 桁までです。","금액은 0 이상이며 정수 9자리, 소수 2자리까지 가능합니다."],
 none:["沒有符合條件的品項","No matching items","該当する品目はありません","일치하는 품목이 없습니다"],
 start:["新增品項或貼上採買清單","Add items or paste a list","品目を追加するかリストを貼り付け","품목을 추가하거나 목록을 붙여넣으세요"],
 copy:["複製本頁清單","Copy this page","このページをコピー","이 페이지 복사"],
 copied:["已複製","Copied","コピーしました","복사됨"],prev:["上一頁","Previous page","前のページ","이전 페이지"],next:["下一頁","Next page","次のページ","다음 페이지"],
 refresh:["重新整理","Refresh","再読み込み","새로 고침"],cancel:["取消","Cancel","キャンセル","취소"],save:["儲存","Save","保存","저장"],
 remove:["刪除","Delete","削除","삭제"],removeList:["刪除清單及所有品項？","Delete list and all its items?","リストと全ての品目を削除しますか？","목록과 모든 품목을 삭제할까요?"],
 removeItem:["刪除這項品項？","Delete item?","品目を削除しますか？","품목을 삭제할까요?"],
 warning:["「{0}」刪除後無法復原。","Deleting “{0}” cannot be undone.","「{0}」は削除後に復元できません。","‘{0}’ 삭제는 되돌릴 수 없습니다."],
 saved:["已儲存","Saved","保存しました","저장됨"],removed:["已刪除","Deleted","削除しました","삭제됨"],
 invalid:["請填寫名稱。名稱最多 120 位元組，規格 96 位元組，備註及搜尋 240 位元組。","Enter a name up to 120 bytes. Unit size allows 96 bytes, notes and search 240.","名前は必須で120バイト以内、規格は96、メモと検索は240バイト以内です。","이름은 필수이며 120바이트까지, 규격은 96바이트, 메모와 검색은 240바이트까지 가능합니다."],
 more:["已買件數不能超過總件數。","Bought exceeds quantity.","購入数が数量を超えています。","구매 수량이 전체 수량보다 많습니다."],
 changed:["清單已變更。請重新整理後再核對。","List changed. Refresh and review.","変更があります。再読み込みして確認してください。","변경이 있습니다. 새로 고침 후 확인하세요."],
 failure:["無法讀寫清單。請重新整理後再試。","Could not access list. Refresh and retry.","リストを再読み込みしてください。","목록을 새로 고침하세요."],
 limit:["每個帳號最多 24 份清單，每份最多 128 種品項。","Up to 24 lists and 128 items per list.","リストは24件、各リストは128品目までです。","목록은 최대 24개, 각 목록당 128개 품목까지 가능합니다."]
};
const t=(key,...args)=>args.reduce((s,x,i)=>s.replaceAll("{"+i+"}",()=>x),strings[key][lang<0?1:lang]);
const shapes={
 title:"M2 4h3l3 12h12l2-9H6M10 11l2 2 5-5M11 20a1 1 0 1 1-2 0 1 1 0 1 1 2 0M20 20a1 1 0 1 1-2 0 1 1 0 1 1 2 0",
 add:"M12 5v14M5 12h14",refresh:"M20 11a8 8 0 1 0-2 7M20 4v7h-7",
 copy:"M9 8h11v13H9zM15 5V3H4v13h2",editList:"M4 20l5-1L21 7l-4-4L5 15zM14 6l4 4",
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
for(const id of ["refresh","editList","duplicate","find","copy","prev","next","add","newList"]){
 label($(id),id);$(id).prepend(icon(id==="duplicate"?"copy":id==="newList"?"add":id));
}
$("search").setAttribute("aria-label",t("find"));
label($("lists"),"lists");label($("views"),"progress");label($("query"),"find");
$("query").placeholder=t("find");$("unit").placeholder="500 g";
const encoder=new TextEncoder();
const valid=(s,max)=>encoder.encode(s).length<=max&&!/[\p{Cc}\u2028-\u202e\u2066-\u2069]/u.test(s);
const money=s=>s===""||/^\d{1,9}(?:\.\d{1,2})?$/.test(s);
const amount=id=>$(id).value.trim().replace(",",".");
let busy=false,blocked=false,failure="",page=null,editing=null,view="all",text="";
function message(key,error=false){
 const n=editor.open?$("invalid"):page?.list?$("message"):$("emptyError");
 if(!page)$("empty").hidden=false;
 n.classList.toggle("error",error);
 n.textContent=key?t(key):"";
}
function controls(){
 if(busy)main.setAttribute("aria-busy","true");else main.removeAttribute("aria-busy");
 for(const n of document.querySelectorAll("main button,main select,main input,#entry button,#entry input,#entry textarea")){
  n.disabled=busy||(blocked&&!["refresh","cancel"].includes(n.id)&&!editor.contains(n));
 }
 for(const id of ["save","remove"])$(id).disabled=busy||blocked;
 $("name").disabled=busy||editing?.type==="import";
 $("paid").disabled=busy||!+$("bought").value;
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
  const key=["invalid","changed","limit","badPaste"].includes(e.message)?e.message:"failure";
  blocked=key==="changed"||key==="failure";
  failure=key;message(key,true);
 }finally{
  busy=false;controls();
  if(document.activeElement===document.body&&focus?.isConnected)focus.focus({preventScroll:true});
 }
}
async function request(op,params){
 const result=JSON.parse(await host.postMessage(JSON.stringify({op:"shopping_"+op,...params})));
 if(result.error==="shopping_changed")throw Error("changed");
 if(result.error||!result.revision)throw Error("failure");
 return result;
}
function drawCost(key,value){
 const n=$(key);
 n.replaceChildren(el("span","",t(key)),el("strong","",value.unknown?t("subtotal",value.subtotal):value.total));
 if(value.unknown)n.append(el("small","",t("unknown",value.unknown)));
}
function row(x,i){
 const done=x.bought===x.quantity,n=el("div",done?"row done":"row");
 const tick=el("label","tick"),check=el("input","");
 check.id="check-"+x.id;tick.htmlFor=check.id;check.type="checkbox";check.checked=done;check.indeterminate=!done&&x.bought>0;
 check.setAttribute("aria-label",x.name+" · "+t("bought")+" "+x.bought+" / "+x.quantity);
 check.onchange=()=>{
  const bought=check.checked?x.quantity:0;
  check.checked=done;check.indeterminate=!done&&x.bought>0;
  run(async()=>{
   await write("mark",{updates:[{id:x.id,bought}]});
   const rows=$("items").querySelectorAll("input");
   const focus=$(check.id)||rows[Math.min(i,rows.length-1)]||$("add");
   return focus;
  });
 };
 tick.append(check);
 const button=el("button",""),info=el("span","grow");
 info.append(el("b","",x.name));
 const detail=[x.unit,x.note].filter(Boolean);
 if(detail.length)info.append(el("small","detail",detail.join(" · ")));
 const tag=el("span","tag");
 if(x.bought)tag.append(el("span","",t("paid")+" "+(x.paid_price||"—")));
 if(!done)tag.append(el("small","",t("price")+" "+(x.price||"—")));
 button.append(info,tag,el("span","count",x.bought+" / "+x.quantity),icon("next"));button.onclick=()=>edit("item",x);
 n.append(tick,button);return n;
}
function render(note){
 const p=page,list=p.list;
 $("empty").hidden=$("first").hidden=!!list;
 document.querySelector("aside").hidden=document.querySelector("section").hidden=!list;
 $("items").replaceChildren();
 $("lists").replaceChildren(...p.lists.map(x=>new Option(x.name,x.id,false,x.id===list?.id)));
 message(note);
 if(!list)return;
 $("budgetLine").textContent=list.budget?t("budget")+" "+list.budget:t("noBudget");
 const s=p.totals;
 $("fraction").textContent=s.bought+" / "+s.quantity;
 $("progress").max=s.quantity||1;$("progress").value=s.bought;
 $("remaining").textContent=!s.quantity?"":s.quantity===s.bought?t("complete"):t("remaining",s.quantity-s.bought);
 drawCost("planned",s.planned);drawCost("spent",s.spent);
 drawCost("remainingCost",s.remaining);drawCost("projected",s.projected);
 $("balance").classList.toggle("over",!!s.over_by);
 $("balance").textContent=!list.budget?"":s.over_by?t(s.projected.unknown?"minimum":"over",s.over_by):s.balance?t("balance",s.balance):t("incomplete");
 for(const b of $("views").children)b.setAttribute("aria-pressed",String(b.dataset.view===view));
 $("items").append(...p.items.map(row));$("items").hidden=!p.total;
 $("none").hidden=!!p.total;$("none").textContent=t(s.quantity?"none":"start");
 $("range").textContent=p.total?(p.offset+1)+"–"+(p.offset+p.items.length)+" / "+p.total:"0";
}
async function read(extra={},note=""){
 const params={view,text,list_id:page?.list?.id,...extra};
 const old=$("items").scrollTop;
 page=await request("query",params);blocked=false;render(note);
 $("items").scrollTop=extra.anchor_id?0:extra.offset===page.offset?old:0;
 if(extra.anchor_id)$("check-"+extra.anchor_id)?.closest(".row").scrollIntoView({block:"nearest"});
}
function reset(id,extra={},note=""){
 view="all";text=$("query").value="";
 return read({list_id:id,...extra},note);
}
async function write(op,params){
 const list_id=page.list?.id;
 const data={revision:page.revision,...params};
 if(op!=="list_create")data.list_id=list_id;
 const result=await request(op,data);
 if(editor.open)editor.close();
 const revision=result.revision;
 if(op==="list_delete")return reset(undefined,{revision},"removed");
 if(op==="list_create")return reset(result.list.id,{revision},"saved");
 if(op==="add"||op==="update")return reset(list_id,{revision,anchor_id:result.ids?.[0]||result.item.id},"saved");
 return read({revision,offset:page.offset},op==="delete"?"removed":"saved");
}
// 食譜依有無包裝與單價輸出 3、5 或 7 欄。依完整表頭辨識，允許跨語言貼上。
const recipeHeaders=[
 ["名稱", "需採買", "單位", "每包用量", "採買包數", "每包價格", "採買金額"],
 ["Name", "To buy", "Unit", "Pack size", "Packs to buy", "Price per pack", "Cost"],
 ["名前", "購入量", "単位", "1袋の量", "購入袋数", "1袋の価格", "購入金額"],
 ["이름", "구매량", "단위", "한 봉지 용량", "구매 봉지 수", "봉지당 가격", "구매 금액"]
];
function importItems(source){
 const lines=source.split(/\r\n?|\n/).filter(s=>s.trim()).map(s=>s.split("\t").map(c=>c.trim()));
 const bad=()=>{throw Error("badPaste")};
 if(!lines.length)bad();
 const header=lines[0],recipe=recipeHeaders.some(h=>[3,5,7].includes(header.length)&&header.every((v,i)=>v===h[i]));
 if(recipe)lines.shift();
 if(!lines.length||lines.length>24)bad();
 if(lines.length+page.item_count>128)throw Error("limit");
 const items=lines.map(cols=>{
  let [name,num,unit="",price="",note=""]=cols;
  if(recipe){
   const [,need,,pack="",packs="",cost=""]=cols;
   const validAmount=s=>/^(?:\d+(?:\.\d+)?|(?:\d+ )?\d+\/[1-9]\d*)$/.test(s)&&/[1-9]/.test(s.split("/")[0]);
   if(cols.length!==header.length||!validAmount(need)||!!pack!==!!packs||(pack&&!validAmount(pack))||(!packs&&cost))bad();
   const spec=[need,unit].filter(Boolean).join(" ");
   price=cost;
   if(pack){
    num=packs;unit=[pack,unit].filter(Boolean).join(" ");note=t("need",spec);
   }else if(!/^[1-9]\d{0,2}$/.test(need)){
    // 分數及超過件數上限的用量保留原文，作為一份的規格。
    num="1";unit=spec;
   }
  }else if(cols.length>5)bad();
  if(!name||!valid(name,120)||!valid(unit,96)||!valid(note,240)||!money(price)||!(/^[1-9]\d{0,2}$/.test(num||"1")))bad();
  return {name,quantity:Number(num||1),unit,price,note};
 });
 const data={op:"shopping_add",list_id:page.list.id,revision:page.revision,items};
 if(encoder.encode(JSON.stringify(data)).length>4096)bad();
 return items;
}
function preview(){
 const text=$("source").value;
 $("preview").replaceChildren();$("preview").hidden=true;$("count").textContent="";message("");
 if(!text.trim())return;
 try{
  const items=importItems(text);
  $("preview").hidden=false;$("count").textContent=t("preview",items.length);
  for(const x of items){
   const line=[x.name+" × "+x.quantity,x.unit,x.price?t("price")+" "+x.price:"",x.note].filter(Boolean).join(" · ");
   $("preview").append(el("div","",line));
  }
  return items;
 }catch(e){message(e.message==="limit"?"limit":"badPaste",true)}
}
$("source").oninput=preview;
$("bought").oninput=()=>{$("paid").disabled=!+$("bought").value};
function edit(type,x){
 if(busy||blocked||!page)return;
 const reuse=type==="reuse",isList=type==="list"||reuse,paste=type==="import";
 if((!x||reuse)&&(isList?page.lists.length>=24:page.item_count>=128))return message("limit",true);
 editing={type,x};
 $("caption").textContent=t(paste?"paste":reuse?"duplicate":isList?(x?"editList":"newList"):(x?"edit":"add"));
 $("nameLabel").textContent=t(isList?"listName":"itemName");
 $("entry").reset();
 // 切換編輯內容時，隱藏的必填欄位也要退出表單驗證。
 $("single").hidden=$("name").disabled=paste;
 for(const [key,active] of Object.entries({list:isList,item:type==="item",import:paste})){
  const group=$(key+"Fields");group.disabled=group.hidden=!active;
 }
 $("remove").hidden=!x||reuse;$("reuse").hidden=!reuse;
 $("name").value=reuse?"":x?.name||"";$("budget").value=x?.budget||"";
 $("quantity").value=x?.quantity||1;$("bought").value=x?.bought||0;
 $("unit").value=x?.unit||"";$("price").value=x?.price||"";$("paid").value=x?.paid_price||"";
 $("paid").disabled=!x?.bought;
 $("note").value=x?.note||"";$("invalid").textContent="";
 $("preview").replaceChildren();$("preview").hidden=true;$("count").textContent="";
 editor.showModal();
 $(paste?"source":"name").focus();
}
$("entry").onsubmit=e=>{
 e.preventDefault();
 if(busy||blocked)return;
 const {type,x}=editing;
 if(type==="import"){
  const items=preview();
  if(items)return run(()=>write("add",{items}));
  return;
 }
 const name=$("name").value.trim(),note=$("note").value.trim(),unit=$("unit").value.trim();
 if(!name||!valid(name,120)||!valid(note,240)||!valid(unit,96))return message("invalid",true);
 if(type==="item"){
  const bought=+$("bought").value;
  const item={name,note,unit,quantity:+$("quantity").value,bought,price:amount("price"),paid_price:bought?amount("paid"):""};
  if(item.bought>item.quantity)return message("more",true);
  if(!money(item.price)||!money(item.paid_price))return message("badPrice",true);
  return run(()=>x?write("update",{id:x.id,item}):write("add",{items:[item]}));
 }
 const list={name,budget:amount("budget")};
 if(!money(list.budget))return message("badPrice",true);
 if(type==="reuse")return run(()=>write("list_create",{list,copy_from:x.id}));
 if(x)return run(()=>write("list_update",{list}));
 run(()=>write("list_create",{list}));
};
$("remove").onclick=()=>{
 $("question").textContent=t(editing.type==="item"?"removeItem":"removeList");
 $("warning").textContent=t("warning",editing.x.name);confirm.showModal();
};
$("keep").onclick=()=>confirm.close();
$("delete").onclick=()=>{
 confirm.close();
 run(()=>editing.type==="item"?write("delete",{id:editing.x.id}):write("list_delete",{}));
};
$("cancel").onclick=()=>editor.close();
editor.oncancel=e=>{if(busy)e.preventDefault()};
editor.onclose=()=>{if(blocked&&$("invalid").textContent)message(failure,true)};
$("newList").onclick=$("first").onclick=()=>edit("list");
$("duplicate").onclick=()=>edit("reuse",page.list);
$("editList").onclick=()=>edit("list",page.list);
$("add").onclick=()=>edit("item");
$("lists").onchange=()=>run(()=>reset($("lists").value));
$("refresh").onclick=()=>run(()=>reset(blocked?undefined:page?.list?.id));
$("paste").onclick=()=>edit("import");
for(const key of ["all","pending","bought","unpriced"]){
 const b=el("button","",t(key==="bought"?"done":key));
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
 const fields=["itemName","quantity","unit","price","bought","paid","note"];
 const lines=[safe(page.list.name),fields.map(k=>t(k)).join("\t"),...page.items.map(x=>[safe(x.name),x.quantity,safe(x.unit),x.price,x.bought,x.paid_price,safe(x.note)].join("\t"))];
 if(await host.postMessage("clip\n"+lines.join("\n"))!=="OK")throw Error("failure");
 message("copied");
});
window.addEventListener("agenticos-editor-close",()=>host?.postMessage(busy||editor.open?"stay":"close"));
window.addEventListener("keydown",e=>{
 if(busy||blocked||editor.open||!page||!(e.metaKey||e.ctrlKey)||e.altKey||e.isComposing)return;
 const key=e.key.toLowerCase();
 if(key==="n"){e.preventDefault();edit(page.list?"item":"list")}
 if(key==="f"&&page.list){e.preventDefault();$("query").focus();$("query").select()}
});
run(()=>read());
})();
