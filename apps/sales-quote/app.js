"use strict";
(()=>{
const $=id=>document.getElementById(id);
const host=window.webkit?.messageHandlers?.documentEditor;
const languages={
 zh:[
 "報價單|另存草稿|更新報價|客戶|報價編號|幣別|稅率 %|單價已含稅|貼入試算表或草稿 JSON|每行填品項、數量、單價及選填的減價百分比，用 Tab 分隔，無標題，最多 128 筆。|檢查並取代|報價明細|＋ 新增品項|減價 10% 表示打九折。各項折後再依整單計稅。|原價合計|折扣金額|未稅額|稅額|含稅總價|複製報價|另存報價 TSV",
 "品項|數量|單價|減價 %|折後金額|移除",
 "範例報價，可直接修改。關閉前請另存草稿。|資料已變更，請更新報價。|請核對品項、數量、單價與百分比。|請從 AgenticOS 開啟並重試。|已複製|已儲存|操作失敗|超過剪貼簿的 16 KiB 上限，請另存檔案。|請確認檔案是否已寫入。|第 # 行|單價未稅|報價已更新|杉林工作室|排版設計|手冊印刷|裝訂"],
 en:[
 "Sales Quote|Save draft|Calculate|Customer|Reference|Currency|Tax %|Tax included|Paste a spreadsheet or draft JSON|Tab-separated item, quantity, unit price and optional discount %. No header. Up to 128 lines.|Check and replace|Line items|＋ Add item|A 10% discount leaves 90% of the price. Tax is calculated on the discounted sum.|List subtotal|Discount|Before tax|Tax|Total incl. tax|Copy quote|Save quote TSV",
 "Item|Quantity|Unit price|Discount %|Amount|Remove",
 "Editable example. Save your draft before closing.|Recalculate after editing.|Check the items, quantities, prices and rates.|Open in AgenticOS and try again.|Copied|Saved|Operation failed|Clipboard limit is 16 KiB. Save a file instead.|Check whether the file was saved.|Row #|Tax excluded|Quote updated|Cedar Studio|Layout design|Booklet printing|Binding"],
 ja:[
 "見積書|下書きを保存|再計算|お客様|見積番号|通貨|税率 %|税込単価|表または下書き JSON を貼り付け|品目、数量、単価、任意の値引率をタブで区切ります。見出しなしで最大 128 行。|確認して置換|見積明細|＋ 品目追加|10% 引きは元の価格の 90% です。値引後の合計から税額を計算します。|値引前合計|値引額|税抜金額|税額|税込合計|見積をコピー|見積 TSV を保存",
 "品目|数量|単価|値引率 %|値引後|削除",
 "編集可能な例です。閉じる前に下書きを保存してください。|再計算してください。|品目、数量、単価と割合を確認してください。|AgenticOS から開いてください。|コピー済み|保存済み|操作失敗|16 KiB を超えました。ファイルを保存してください。|保存先を確認してください。|# 行目|税抜単価|見積を更新しました|杉の木工房|版面設計|冊子印刷|製本"],
 ko:[
 "견적서|초안 저장|다시 계산|고객|견적 번호|통화|세율 %|세금 포함 단가|스프레드시트 또는 초안 JSON 붙여넣기|품목, 수량, 단가 및 선택 할인율을 탭으로 구분합니다. 머리글 없이 최대 128행입니다.|확인 후 교체|견적 내역|＋ 품목 추가|10% 할인하면 원가의 90%입니다. 할인 후 합계로 세금을 계산합니다.|할인 전 합계|할인액|세전 금액|세금|세금 포함 총액|견적 복사|견적 TSV 저장",
 "품목|수량|단가|할인율 %|할인 후|삭제",
 "편집 가능한 예시입니다. 닫기 전에 초안을 저장하세요.|변경 후 다시 계산하세요.|품목, 수량, 단가 및 비율을 확인하세요.|AgenticOS에서 다시 시도하세요.|복사됨|저장됨|실패|16 KiB를 넘었습니다. 파일로 저장하세요.|저장 위치를 확인하세요.|#행|세금 별도|견적 업데이트 완료|삼나무 공방|편집 디자인|책자 인쇄|제본"]
};
const lang=navigator.language.split("-")[0];
const [titles,fields,m]=(languages[lang]||languages.en).map(line=>line.split("|"));
document.documentElement.lang=languages[lang]?navigator.language:"en";
document.title=titles[0];
"title save run customerLabel refLabel currencyLabel rateLabel included importTitle format load heading add terms baseLabel discountLabel netLabel taxLabel totalLabel copy export".split(" ").forEach((id,i)=>$(id).textContent=titles[i]);
$("caption").textContent=titles[11];
function cell(row,tag,text=""){
 const el=document.createElement(tag);el.textContent=text;row.append(el);return el;
}
for(const field of fields)cell($("columns"),"th",field).scope="col";
const rows=$("rows"), summary=["subtotal","discount","net","tax","total"];
let version=0,quote=null;
const size=text=>new TextEncoder().encode(text).length;
function notice(text,bad=false){
 $("status").textContent=text;
 $("status").classList.toggle("bad",bad);
}
function busy(value){$("run").disabled=$("load").disabled=value}
function changed(){
 version++;busy(false);
 if(quote){
  quote=null;
  for(const id of summary)$(id).textContent="—";
  for(const el of rows.querySelectorAll(".amount"))el.textContent="—";
  $("code").textContent="";
  $("copy").disabled=$("export").disabled=$("save").disabled=true;
 }
 notice(m[1]);
}
function numberRows(){
 Array.from(rows.rows).forEach((tr,i)=>{
  const row=m[9].replace("#",i+1);
  tr.querySelectorAll("input").forEach((el,j)=>el.setAttribute("aria-label",row+" "+fields[j]));
  tr.querySelector("button").setAttribute("aria-label",fields[5]+" "+row);
 });
 $("add").disabled=rows.rows.length>=128;
}
function makeRow(record){
 const tr=document.createElement("tr");
 record.forEach((text,i)=>{
  const td=cell(tr,i?"td":"th");
  td.dataset.label=fields[i];
  if(!i)td.scope="row";
  const input=cell(td,"input");
  input.value=text;input.autocomplete="off";input.required=i<3;
  if(i)input.inputMode="decimal";
 });
 const amount=cell(tr,"td","—");
 amount.className="amount";amount.dataset.label=fields[4];
 const action=cell(tr,"td");
 action.dataset.label=fields[5];
 const remove=cell(action,"button","×");
 remove.onclick=()=>{
  const next=tr.nextElementSibling||tr.previousElementSibling;
  tr.remove();numberRows();changed();
  (next?.querySelector("input")||$("add")).focus();
 };
 return tr;
}
function options(){
 return {customer:$("customer").value.trim(),reference:$("reference").value.trim(),currency:$("currency").value.trim(),
  tax_rate:$("rate").value.trim(),inclusive:$("inclusive").checked};
}
function draft(){
 return {...options(),rows:Array.from(rows.rows,tr=>Array.from(tr.querySelectorAll("input"),el=>{
  if(/[\t\r\n]/.test(el.value))throw new RangeError(m[2]);
  return el.value.trim();
 }).join("\t")).join("\n")};
}
function display(result,replace){
 if(replace){
  for(const id of ["customer","reference","currency"])$(id).value=result[id];
  $("rate").value=result.tax_rate;
  $("inclusive").checked=result.inclusive;
  rows.replaceChildren(...result.items.map(item=>makeRow([item.name,item.quantity.replace(/\.?0+$/,""),item.unit_price,item.discount_rate])));
  numberRows();
  rows.closest(".scroll").scrollTo(0,0);
 }
 result.items.forEach((item,i)=>rows.rows[i].querySelector(".amount").textContent=item.amount);
 for(const id of summary)$(id).textContent=result[id];
 $("code").textContent=result.currency;
 $("copy").disabled=$("export").disabled=$("save").disabled=false;
 quote=result;
}
async function calculate(mode){
 const id=++version;
 busy(true);
 try{
  let data;
  if(mode==="import"){
   const input=$("paste").value;
   if(size(input)>65536)throw new RangeError(m[2]+" 64 KiB");
   if(input.trimStart().startsWith("{")&&!input.includes("\t")){
    try{data=JSON.parse(input)}catch{throw new RangeError(m[2])}
    if(typeof data.rows!=="string"||"limit" in data||"offset" in data)throw new RangeError(m[2]);
   }else data={...options(),rows:input};
  }else if(mode==="example"){
   data={customer:m[12],reference:"Q-001",currency:"TWD",tax_rate:"5",inclusive:false,
    rows:m[13]+"\t2.5\t800\t10\n"+m[14]+"\t100\t3\t0\n"+m[15]+"\t1\t420\t0"};
  }else data=draft();
  let result,offset=0;
  do{
   const request=JSON.stringify({...data,offset,limit:32});
   if(size(request)>65536)throw new RangeError(m[2]+" 64 KiB");
   const params={name:"sales_quote",arguments:{request}};
   const reply=JSON.parse(await host.postMessage("analysis\n"+JSON.stringify({jsonrpc:"2.0",method:"tools/call",id,params})));
   if(id!==version)return;
   if(reply.id!==id||reply.result?.isError||!reply.result?.structuredContent){
    const reason=reply.result?.content?.[0]?.text||"", line=reason.match(/第 (\d+) 行/);
    throw new RangeError(lang==="zh"&&reason||(line?m[9].replace("#",line[1])+" · ":"")+m[2]);
   }
   const page=reply.result.structuredContent;
   if(result)result.items.push(...page.items);else result=page;
   offset=page.next_offset;
   if(offset!==null&&(!page.items.length||offset!==result.items.length||offset>=128))throw Error();
  }while(offset!==null);
  if(result.items.length!==result.groups||(!mode&&result.groups!==rows.rows.length))throw new RangeError(m[2]);
  display(result,!!mode);
  if(mode==="import"){$("paste").value="";$("importer").open=false;$("run").focus()}
  notice(mode==="example"?m[0]:m[11]);
 }catch(e){if(id===version)notice(e instanceof RangeError?e.message:m[3],true)}
 finally{if(id===version)busy(false)}
}
// 文字欄位保留前導零並避免試算表將品名解讀為公式。數值一律沿用定點字串。
function safe(text){return /^[=+\-@'＝＋－＠"]|^0\d/u.test(text.trimStart())?"'"+text:text}
function tsv(q){
 return [
  [titles[3],safe(q.customer),titles[4],safe(q.reference),titles[5],q.currency],
  [q.inclusive?titles[7]:m[10],titles[6],q.tax_rate],
  [...fields.slice(0,4),titles[15],fields[4]],
  ...q.items.map(i=>[safe(i.name),i.quantity,i.unit_price,i.discount_rate,i.discount,i.amount]),
  ...summary.map((key,j)=>["","","","",titles[14+j],q[key]])
 ].map(row=>row.join("\t")).join("\n");
}
async function output(format){
 const id=version;
 try{
  const text=format==="json"?JSON.stringify(draft()):tsv(quote);
  if(!format&&size(text)>16384)return notice(m[7],true);
  const reply=await host.postMessage(format?"table-copy\n"+format+"\n"+text:"clip\n"+text);
  if(version!==id||reply==="C")return;
  if(reply==="OK")notice(m[4]);
  else if(reply.startsWith("S\t"))notice(m[5]+" · "+reply.slice(2));
  else notice(reply.startsWith("U\t")?m[8]:m[6],true);
 }catch{if(id===version)notice(m[6],true)}
}
$("editor").oninput=rows.oninput=changed;
$("paste").oninput=()=>{version++;busy(false)};
$("load").onclick=()=>calculate("import");
$("run").onclick=()=>calculate();
$("add").onclick=()=>{
 const row=makeRow(["","1","","0"]);
 rows.append(row);numberRows();changed();row.querySelector("input").focus();
};
$("export").onclick=()=>output("tsv");
$("save").onclick=()=>output("json");
$("copy").onclick=()=>output("");
calculate("example");
})();
