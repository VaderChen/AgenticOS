"use strict";
(() => {
const $=id=>document.getElementById(id);
const host=window.webkit?.messageHandlers?.documentEditor;
const language=navigator.language.split("-")[0];
const labels={
 zh:[
 "採購清單|複製庫存 JSON|更新試算|從試算表或庫存 JSON 貼上|每列九欄，用 Tab 分隔，不含標題。最多 128 列。|檢查並取代清單|庫存與採購條件|＋ 新增品項|目標是扣除預留後要保有的件數。有缺口才套用最低箱數。單價請用同一幣別。|補貨明細|只看需採購|複製採購單|需採購品項|總箱數|採購件數|預估金額|目前沒有需要採購的品項。",
 "供應商|品號|現有|在途|預留|目標|每箱件數|最低箱數|單價|缺口|箱數|採購件數|到貨可用|金額",
 "所有供應商|移除|請檢查資料欄數及內容。|資料已修改，請更新試算。|計算中…|請從 AgenticOS 開啟並重試。|已複製|複製失敗|以下是可修改的範例。關閉前請複製庫存保存。|信和文具|大森包材|第 # 行|請先載入或清除貼上的資料。"],
 en:[
 "Purchase Planner|Copy stock JSON|Calculate|Paste spreadsheet rows or stock JSON|Nine tab-separated fields per row, no header. Up to 128 rows.|Validate and replace|Stock and order rules|+ Add item|Target stock excludes reserved units. Minimums apply only to shortages. Use one currency.|Order details|Orders only|Copy order|Items to order|Boxes|Units to buy|Estimated cost|No purchase needed.",
 "Supplier|SKU|On hand|Incoming|Reserved|Target|Box size|Min. boxes|Unit price|Shortfall|Boxes|Buy|Available after|Cost",
 "All suppliers|Remove|Check the columns and values.|Data changed. Recalculate to refresh.|Calculating…|Open in AgenticOS and try again.|Copied|Copy failed|Edit this example. Copy stock to save it before closing.|Pine Paper|Oak Supply|Row #|Load or clear the pasted data first."],
 ja:[
 "仕入計画|在庫 JSON をコピー|再計算|表計算または在庫 JSON から貼り付け|見出しなし、タブ区切りで各行9列、最大128行。|検証して置き換え|在庫と発注条件|＋ 商品を追加|目標は引当後の在庫です。不足時のみ最低箱数を適用します。通貨は統一してください。|発注明細|発注のみ|発注書をコピー|発注品目|箱数|発注数|見積額|発注が必要な商品はありません。",
 "仕入先|品番|在庫|入荷予定|引当|目標|入数|最低箱数|単価|不足|箱数|発注数|入荷後|金額",
 "全仕入先|削除|列数と内容を確認してください。|変更後は再計算してください。|計算中…|AgenticOS で開いてください。|コピーしました|コピー失敗|編集可能な例です。閉じる前に在庫をコピーしてください。|青山文具|森商店|# 行目|貼り付けた内容を読み込むか消去してください。"],
 ko:[
 "구매 계획|재고 JSON 복사|다시 계산|스프레드시트 또는 재고 JSON 붙여넣기|제목 없이 탭으로 구분한 9열, 최대 128행.|검사 후 바꾸기|재고 및 주문 조건|＋ 품목 추가|예약 수량을 뺀 목표 재고입니다. 부족할 때만 최소 상자 수를 적용합니다. 한 통화로 입력하세요.|주문 내역|주문만|주문서 복사|주문 품목|상자 수|구매 수량|예상 금액|구매할 품목이 없습니다.",
 "공급업체|품번|재고|입고 예정|예약|목표|상자당|최소 상자|단가|부족|상자|구매 수량|입고 후|금액",
 "모든 공급업체|삭제|열 수와 값을 확인하세요.|변경 후 다시 계산하세요.|계산 중…|AgenticOS에서 열어 주세요.|복사됨|복사 실패|편집 가능한 예시입니다. 닫기 전에 재고를 복사하세요.|한빛문구|푸른상사|#행|붙여넣은 내용을 불러오거나 삭제하세요."]
};
const fileText=({
 zh:"另存庫存|另存採購單|已儲存|儲存失敗|超過剪貼簿的 16 KiB 上限，請使用另存。|請檢查目的地，檔案可能已寫入。",
 en:"Save stock|Save order|Saved|Save failed|Over the 16 KiB clipboard limit. Use Save.|Check the destination. The file may have been written.",
 ja:"在庫を保存|発注書を保存|保存しました|保存失敗|16 KiB を超えています。保存を使用してください。|書き込み先を確認してください。",
 ko:"재고 저장|주문서 저장|저장됨|저장 실패|클립보드 한도 16 KiB를 초과했습니다. 저장을 사용하세요.|파일이 저장되었는지 확인하세요."
})[labels[language]?language:"en"].split("|");
$("backup").textContent=fileText[0];
$("export").textContent=fileText[1];
const [titles,fields,msg]=(labels[language]||labels.en).map(s=>s.split("|"));
document.documentElement.lang=labels[language]?navigator.language:"en";
document.title=titles[0];
"title save run importTitle format load stockTitle add hint planTitle onlyTitle copy orderTitle boxTitle unitsTitle amountTitle empty"
 .split(" ").forEach((id,i)=>$(id).textContent=titles[i]);
const outputFields=[0,1,9,10,11,12,8,13].map(i=>fields[i]);
$("format").textContent+=" "+fields.slice(0,9).join(" · ");
$("supplier").setAttribute("aria-label",fields[0]);
function cell(parent,tag,text){
 const el=document.createElement(tag);
 el.textContent=text;
 parent.append(el);
 return el;
}
fields.slice(0,9).concat(msg[1]).forEach(t=>cell($("fields"),"th",t).scope="col");
outputFields.forEach(t=>cell($("columns"),"th",t).scope="col");
const rows=$("rows"), locale=new Intl.NumberFormat(document.documentElement.lang);
let revision=0,plan=null;
const notice=(text,bad=false)=>{$("status").textContent=text;$("status").classList.toggle("bad",bad)};
function changed(){
 revision++;
 plan=null;
 $("report").hidden=true;
 $("save").disabled=$("backup").disabled=true;
 $("run").disabled=$("load").disabled=false;
 notice(msg[3]);
}
function renumber(){
 Array.from(rows.rows).forEach((row,i)=>{
  const name=msg[11].replace("#",i+1);
  row.querySelectorAll("input").forEach((input,k)=>input.setAttribute("aria-label",name+" "+fields[k]));
  row.querySelector("button").setAttribute("aria-label",msg[1]+" "+name);
 });
 $("add").disabled=rows.rows.length>=128;
}
function makeRow(values){
 const row=document.createElement("tr");
 values.forEach((v,i)=>{
  const input=document.createElement("input");
  input.value=v;input.autocomplete="off";input.spellcheck=false;
  if(i>=2)input.inputMode=i===8?"decimal":"numeric";
  const td=cell(row,i?"td":"th","");
  td.dataset.label=fields[i];
  if(!i)td.scope="row";
  td.append(input);
 });
 const remove=cell(cell(row,"td",""),"button","×");
 remove.title=msg[1];
 remove.onclick=()=>{
  const next=row.nextElementSibling||row.previousElementSibling;
  row.remove();renumber();changed();
  (next?.querySelector("input")||$("add")).focus();
 };
 return row;
}
function replace(records){
 rows.replaceChildren(...records.map(makeRow));renumber();$("stock").scrollTo(0,0);
}
function preview(item){
 return [item.supplier,item.sku,item.shortfall,item.boxes,item.order_units,item.projected_units,item.unit_price,item.amount];
}
function render(){
 const supplier=$("supplier").value;
 const summary=plan.suppliers.find(s=>s.supplier===supplier)||plan;
 $("orders").textContent=locale.format(summary.orders);
 $("boxes").textContent=locale.format(summary.boxes);
 $("units").textContent=locale.format(summary.order_units);
 $("amount").textContent=summary.amount??summary.subtotal;
 $("copy").disabled=$("export").disabled=!summary.orders;
 const fragment=document.createDocumentFragment();
 for(const item of plan.items){
  if((supplier && supplier!==item.supplier)||($("only").checked&&!item.boxes))continue;
  const row=document.createElement("tr");
  if(!item.boxes)row.dataset.covered="";
  preview(item).forEach((v,i)=>{
   const td=cell(row,i?"td":"th",typeof v==="number"?locale.format(v):v);
   td.dataset.label=outputFields[i];
   if(!i)td.scope="row";
  });
  fragment.append(row);
 }
 $("empty").hidden=!!fragment.childElementCount;
 $("output").hidden=!fragment.childElementCount;
 $("lines").replaceChildren(fragment);$("output").scrollTo(0,0);
 $("report").hidden=false;
}
function current(){
 return Array.from(rows.rows,r=>Array.from(r.querySelectorAll("input"),el=>el.value.trim()));
}
async function calculate(records,importing=false,example=false){
 const id=++revision;
 $("run").disabled=$("load").disabled=true;
 notice(msg[4]);
 try{
  if(!records.length||records.length>128)throw new RangeError(msg[2]);
  const invalid=records.findIndex(r=>r.length!==9 || r.some(v=>!v || /[\u0000-\u001f\u007f]/u.test(v)));
  if(invalid>=0)throw new RangeError(msg[11].replace("#",invalid+1)+" · "+msg[2]);
  const text=records.map(r=>r.join("\t")).join("\n");
  let result,offset=0;
  do{
   const request=JSON.stringify({rows:text,offset,limit:50});
   if(new TextEncoder().encode(request).length>65536)throw new RangeError(msg[2]+" 64 KiB");
   const params={name:"purchase_plan",arguments:{request}};
   const reply=JSON.parse(await host.postMessage("analysis\n"+JSON.stringify({jsonrpc:"2.0",id,method:"tools/call",params})));
   if(revision!==id)return;
   if(reply.id!==id||reply.result?.isError||!reply.result?.structuredContent){
    const reason=reply.result?.content?.[0]?.text||"";
    const line=reason.match(/第 (\d+) 行/);
    throw new RangeError(language==="zh"&&reason || (line?msg[11].replace("#",line[1])+" · ":"")+msg[2]);
   }
   const page=reply.result.structuredContent;
   if(result)result.items.push(...page.items);else result=page;
   offset=page.next_offset;
   if(offset!==null && (offset!==result.items.length||!offset||offset>=records.length))throw Error();
  }while(offset!==null);
  if(result.items.length!==records.length)throw Error();
  if(importing){replace(records);$("paste").value="";$("importer").open=false;$("run").focus()}
  plan=result;
  const previous=$("supplier").value;
  $("supplier").replaceChildren(new Option(msg[0],""),
   ...plan.suppliers.map(s=>new Option(s.supplier+" · "+s.amount,s.supplier)));
  if(!importing&&plan.suppliers.some(s=>s.supplier===previous))$("supplier").value=previous;
  $("save").disabled=$("backup").disabled=false;
  render();notice(example?msg[8]:"");
 }catch(e){if(revision===id)notice(e instanceof RangeError?e.message:msg[5],true)}
 finally{if(revision===id)$("run").disabled=$("load").disabled=false}
}
// 文字欄位匯出時保留前導零，避免試算表把品號或供應商當成公式。
function safe(value){
 const s=String(value);
 return /^[=+\-@'＝＋－＠]|^0\d/u.test(s)?"'"+s:s;
}
async function copy(text){
 if(new TextEncoder().encode(text).length>16384){notice(fileText[4],true);return}
 const id=revision;
 try{
  if(await host.postMessage("clip\n"+text)!=="OK")throw Error();
  if(revision===id)notice(msg[6]);
 }catch{if(revision===id)notice(msg[7],true)}
}
async function saveFile(format,text){
 const id=revision;
 try{
  const reply=await host.postMessage("table-copy\n"+format+"\n"+text);
  if(id!==revision||reply==="C")return;
  if(reply.startsWith("S\t"))notice(fileText[2]+" · "+reply.slice(2));
  else notice(reply.startsWith("U\t")?fileText[5]:fileText[3],true);
 }catch{if(revision===id)notice(fileText[3],true)}
}
function orderText(){
 const items=plan.items.filter(i=>i.boxes && (!$("supplier").value||$("supplier").value===i.supplier));
 const order=items.map(i=>[safe(i.supplier),safe(i.sku),i.boxes,i.order_units,i.unit_price,i.amount]);
 return [[0,1,10,11,8,13].map(i=>fields[i]),...order].map(r=>r.join("\t")).join("\n");
}
const stockText=()=>JSON.stringify({rows:current().map(r=>r.join("\t")).join("\n")});
$("copy").onclick=()=>copy(orderText());
$("export").onclick=()=>saveFile("tsv",orderText());
$("save").onclick=()=>copy(stockText());
$("backup").onclick=()=>saveFile("json",stockText());
$("supplier").onchange=$("only").onchange=()=>{render();notice("")};
rows.oninput=changed;
$("add").onclick=()=>{
 const row=makeRow(["","","0","0","0","0","1","1","0.00"]);
 rows.append(row);renumber();changed();row.querySelector("input").focus();
};
$("run").onclick=()=>calculate(current());
$("paste").oninput=()=>{
 revision++;$("run").disabled=$("load").disabled=false;notice($("paste").value?msg[12]:"");
};
$("load").onclick=()=>{
 let value=$("paste").value;
 if(value.length>65536){notice(msg[2]+" 64 KiB",true);return}
 // 同時接受 CLI 的原始庫存資料，確保品號的前導零與引號能無損往返。
 if(value.trimStart().startsWith("{")&&!value.includes("\t")){
  try{
   const data=JSON.parse(value);
   if(typeof data.rows!=="string"||Object.keys(data).length!==1)throw Error();
   value=data.rows;
  }catch{notice(msg[2],true);return}
 }
 const records=value.split(/\r?\n/).filter(l=>l.trim()).map(l=>l.split("\t").map(v=>v.trim()));
 calculate(records,true);
};
const example=[
 [msg[9],"A4-80","5","2","3","20","6","4","1.25"],
 [msg[9],"PEN-05","28","12","0","40","10","2","2.50"],
 [msg[10],"BOX-M","7","0","5","25","10","1","8.40"],
 [msg[10],"TAPE-48","3","5","2","16","6","1","3.20"]
];
replace(example);calculate(example,false,true);
})();
