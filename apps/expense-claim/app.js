"use strict";
(()=>{
const $=id=>document.getElementById(id);
const host=window.webkit?.messageHandlers?.documentEditor;
const words={
 zh:[
  "費用報銷|另存草稿|核對金額|申請人|專案|幣別|預支款 *|貼入試算表或草稿 JSON|每行依序填日期 YYYY-MM-DD、用途、金額、付款人 personal 或 company、選填憑證編號。用 Tab 分隔，不含標題，最多 128 筆。|檢查並取代|支出明細|＋ 新增費用|* 為必填。只有附憑證的個人代墊款可抵扣預支款。金額最多兩位小數。|複製明細|另存報銷單 TSV",
  "日期 *|用途 *|金額 *|付款人 *|憑證編號|狀態|移除",
  "費用總額|公司已付|個人代墊|待補代墊款|可核銷|預計補給個人|預計繳回公司|目前差額|待補憑證|已付清",
  "可修改的範例。關閉前請另存草稿。|內容已修改，請重新核對。|請核對日期、用途、金額、付款人與憑證。|請從 AgenticOS 開啟並重試。|已複製|已儲存|操作失敗|超過剪貼簿的 16 KiB 上限，請另存。|請確認檔案是否已寫入。|第 # 行|核對完成|小林|展場勘查|高鐵車票|住宿|計程車|憑證重複"],
 en:[
  "Expense Claim|Save draft|Review|Claimant|Project|Currency|Advance *|Paste a spreadsheet or draft JSON|Tab-separated date YYYY-MM-DD, description, amount, payer (personal or company) and optional receipt ID. No header. Up to 128 rows.|Check and replace|Expenses|＋ Add expense|* Required. Only personal payments with receipts offset the advance. Use up to two decimal places.|Copy details|Save claim TSV",
  "Date *|Description *|Amount *|Payer *|Receipt ID|Status|Remove",
  "Total|Company|Personal|Pending personal|Eligible|Due to claimant|Return to company|Current balance|Missing receipt|Paid",
  "Editable example. Save a draft before closing.|Review after editing.|Check the date, description, amount, payer and receipt.|Open in AgenticOS and try again.|Copied|Saved|Action failed|Clipboard limit is 16 KiB. Save a file instead.|Check whether the file was saved.|Row #|Review complete|Robin|Site visit|Train|Hotel|Taxi|Duplicate receipt"],
 ja:[
  "経費精算|下書きを保存|金額を確認|申請者|プロジェクト|通貨|仮払金 *|表または下書き JSON を貼り付け|日付 YYYY-MM-DD、用途、金額、支払者 personal または company、任意の領収書番号をタブで区切ります。見出しなし、最大 128 行。|確認して置換|経費明細|＋ 経費を追加|* は必須。領収書のある立替金のみ仮払金と相殺します。金額は小数点以下 2 桁まで。|明細をコピー|精算書を TSV で保存",
  "日付 *|用途 *|金額 *|支払者 *|領収書番号|状態|削除",
  "経費総額|会社払い|個人立替|保留の立替金|精算対象|支給予定額|返金予定額|現在の差額|領収書なし|支払済み",
  "編集可能な例です。閉じる前に下書きを保存してください。|編集後に再確認してください。|日付、用途、金額、支払者と領収書を確認してください。|AgenticOS から開いてください。|コピー済み|保存済み|失敗|16 KiB を超えました。ファイルに保存してください。|保存先を確認してください。|# 行目|確認完了|小林|会場下見|新幹線|宿泊|タクシー|領収書の重複"],
 ko:[
  "경비 정산|초안 저장|금액 확인|신청자|프로젝트|통화|선급금 *|표 또는 초안 JSON 붙여넣기|날짜 YYYY-MM-DD, 용도, 금액, 결제자 personal 또는 company, 선택 사항인 영수증 번호를 탭으로 구분합니다. 제목 없이 최대 128행입니다.|확인 후 교체|경비 내역|＋ 경비 추가|* 필수 항목입니다. 영수증이 있는 개인 지출만 선급금에서 차감합니다. 소수점 두 자리까지 입력하세요.|내역 복사|정산서 TSV 저장",
  "날짜 *|용도 *|금액 *|결제자 *|영수증 번호|상태|삭제",
  "경비 합계|회사 결제|개인 결제|보류된 개인 결제|정산 대상|지급 예정액|반납 예정액|현재 차액|영수증 누락|결제 완료",
  "편집 가능한 예입니다. 닫기 전에 초안을 저장하세요.|편집 후 다시 확인하세요.|날짜, 용도, 금액, 결제자와 영수증을 확인하세요.|AgenticOS에서 다시 시도하세요.|복사됨|저장됨|실패|16 KiB를 초과했습니다. 파일로 저장하세요.|저장 위치를 확인하세요.|#행|확인 완료|지수|현장 답사|기차|숙박|택시|영수증 중복"]
};
const lang=navigator.language.split("-")[0];
const [titles,fields,sums,m]=(words[lang]||words.en).map(x=>x.split("|"));
document.documentElement.lang=words[lang]?navigator.language:"en";
document.title=titles[0];
"title save run who what unit paid importTitle format load heading add rule copy export".split(" ").forEach((id,i)=>$(id).textContent=titles[i]);
const rows=$("rows"), settings=["claimant","project","currency","advance"], columns=["date","name","amount","payer","receipt"];
const totals=["total","company","personal","pending","eligible"],pay={personal:sums[2],company:sums[1]};
const size=text=>new TextEncoder().encode(text).length;
const money='[0-9]{1,9}([.][0-9]{1,2})?';
let serial=0,version=0,report;
function add(parent,tag,text=""){
 const node=document.createElement(tag);node.textContent=text;parent.append(node);return node;
}
$("caption").textContent=titles[10];
for(const title of fields)add($("columns"),"th",title).scope="col";
totals.forEach((key,i)=>{
 const cell=add($("totals"),"div");
 add(cell,"dt",sums[i]);add(cell,"dd","—").id=key;
});
function notice(text,bad=false){
 $("status").textContent=text;$("status").classList.toggle("bad",bad);
}
function busy(flag){$("run").disabled=$("load").disabled=flag}
// 在尚未重新試算時也可逐筆補件。只移動焦點，不重排或刪除明細。
let cursor = -1;
function missingInputs(){
 return Array.from(rows.querySelectorAll("input[name=receipt]")).filter(el=>!el.value.trim());
}
function refreshMissing(){
 const count=missingInputs().length;
 $("missing").disabled=!count;
 $("missing").textContent=sums[8]+" · "+count+(count?" ↓":"");
}
$("missing").onclick=()=>{
 const inputs=missingInputs();
 const next=inputs.find(el=>el.closest("tr").sectionRowIndex>cursor)||inputs[0];
 if(!next)return;
 cursor=next.closest("tr").sectionRowIndex;
 next.focus();next.scrollIntoView({block:"center",inline:"nearest"});
};
function changed(event){
 if(!event||event.target.name==="receipt")refreshMissing();
 version++;busy(false);
 if(!report){if($("status").classList.contains("bad"))notice(m[1]);return;}
 report=null;
 for(const k of [...totals,"direction","code","due","refund"])$(k).textContent=totals.includes(k)?"—":"";
 for(const tr of rows.rows){tr.classList.remove("missing");tr.cells[5].textContent="—"}
 for(const k of ["copy","export","save"])$(k).disabled=true;
 notice(m[1]);
}
function validate(input){
 input.setAttribute("aria-invalid","false");
 const error=add(input.parentNode,"span");
 error.className="err";error.id=input.id+"-error";
 const update=show=>{
  const bad=show&&!input.validity.valid;
  input.setAttribute("aria-invalid",String(bad));
  error.textContent=bad?input.validationMessage:"";
  if(bad)input.setAttribute("aria-describedby",error.id);
  else input.removeAttribute("aria-describedby");
 };
 let touched=false;
 input.oninput=()=>{touched=true;if(input.validity.valid)update(false)};
 input.onblur=()=>{
  if(touched){
   update(true);
   if(!input.validity.valid)notice((input.labels[0]?.textContent||"")+" · "+input.validationMessage,true);
  }
 };
 input.oninvalid=()=>update(true);
}
$("advance").pattern=money;
settings.forEach(k=>validate($(k)));
function number(){
 Array.from(rows.rows).forEach((tr,i)=>{
  const line=m[9].replace("#",i+1);
  tr.querySelectorAll("label").forEach((el,j)=>el.textContent=line+" "+fields[j]);
  tr.querySelector("button").setAttribute("aria-label",fields[6]+" "+line);
 });
 $("add").disabled=rows.rows.length>=128;
}
function makeRow(item){
 const tr=document.createElement("tr"),index=++serial;
 columns.forEach((key,i)=>{
  const cell=add(tr,i?"td":"th");
  if(!i)cell.scope="row";
  cell.dataset.label=fields[i];
  const label=add(cell,"label");
  label.className="vh";label.htmlFor=key+index;
  const input=add(cell,key==="payer"?"select":"input");
  input.id=label.htmlFor;input.name=key;input.required=i<4;
  if(key==="payer")for(const [id,text] of Object.entries(pay))input.add(new Option(text,id));
  if(key==="amount"){input.inputMode="decimal";input.pattern=money}
  if(key==="date"){input.pattern="[0-9]{4}-[0-9]{2}-[0-9]{2}";input.placeholder="YYYY-MM-DD"}
  if(key==="receipt"){input.spellcheck=false;input.autocapitalize="none";input.setAttribute("autocorrect","off")}
  input.value=item[key]??"";
  validate(input);
 });
 add(tr,"td","—").dataset.label=fields[5];
 const action=add(tr,"td");action.dataset.label=fields[6];
 const remove=add(action,"button","×");remove.type="button";
 remove.onclick=()=>{
  const next=tr.nextElementSibling||tr.previousElementSibling;
  tr.remove();number();changed();(next?.querySelector("input")||$("add")).focus();
 };
 return tr;
}
function options(){return Object.fromEntries(settings.map(k=>[k,$(k).value.trim()]))}
function draft(){
 const lines=Array.from(rows.rows,tr=>Array.from(tr.querySelectorAll("input,select"),el=>{
  if(/[\t\r\n]/.test(el.value))throw new RangeError(m[2]);
  return el.value.trim();
 }).join("\t"));
 return {...options(),rows:lines.join("\n")};
}
const status=item=>!item.receipt?sums[8]:item.status==="company"?sums[9]:sums[4];
function display(data,replace){
 if(replace){
  for(const k of settings)$(k).value=data[k];
  rows.replaceChildren(...data.items.map(makeRow));number();
  rows.closest(".scroll").scrollTo(0,0);
 }
 data.items.forEach((item,i)=>{
  rows.rows[i].cells[5].textContent=status(item);
  rows.rows[i].classList.toggle("missing",!item.receipt);
 });
 for(const k of totals)$(k).textContent=data[k];
 $("code").textContent=data.currency;
 cursor=-1;refreshMissing();
 $("direction").textContent=data.refund!=="0.00"?sums[6]:data.due!=="0.00"?sums[5]:sums[7];
 $("due").textContent=data.due;$("due").hidden=data.refund!=="0.00";
 $("refund").textContent=data.refund;$("refund").hidden=data.refund==="0.00";
 for(const k of ["save","copy","export"])$(k).disabled=false;
 report=data;
}
function readImport(){
 const input=$("paste").value;
 if(size(input)>65536)throw new RangeError(m[2]+" 64 KiB");
 if(!input.trimStart().startsWith("{"))return {...options(),rows:input};
 let data;
 try{data=JSON.parse(input)}catch{throw new RangeError(m[2])}
 if(typeof data.rows!=="string"||"limit" in data||"offset" in data)throw new RangeError(m[2]);
 return data;
}
async function calculate(mode){
 const id=++version;
 busy(true);
 try{
  const data=mode==="import"?readImport():mode==="example"?
   {claimant:m[11],project:m[12],currency:"TWD",advance:"500",rows:"2028-02-29\t"+m[13]+"\t650\tpersonal\tA-001\n2028-02-29\t"+m[14]+"\t1800\tcompany\tH-007\n2028-03-01\t"+m[15]+"\t180\tpersonal"}:draft();
  let result,offset=0;
  do{
   const request=JSON.stringify({...data,offset,limit:32});
   if(size(request)>65536)throw new RangeError(m[2]+" 64 KiB");
   const params={name:"expense_claim",arguments:{request}};
   const reply=JSON.parse(await host.postMessage("analysis\n"+JSON.stringify({jsonrpc:"2.0",method:"tools/call",id,params})));
   if(version!==id)return;
   if(reply.id!==id||reply.result?.isError||!reply.result?.structuredContent){
    const reason=reply.result?.content?.[0]?.text||"";
    const lines=Array.from(reason.matchAll(/第 (\d+) 行/g),a=>m[9].replace("#",a[1]));
    throw new RangeError(lang==="zh"&&reason||[...lines,reason.includes("重複")?m[16]:m[2]].join(" · "));
   }
   const page=reply.result.structuredContent;
   if(result)result.items.push(...page.items);else result=page;
   offset=page.next_offset;
   if(offset!==null&&(!page.items.length||offset!==result.items.length||offset>=128))throw Error();
  }while(offset!==null);
  if(result.items.length!==result.groups||(!mode&&result.groups!==rows.rows.length))throw new RangeError(m[2]);
  display(result,!!mode);
  if(mode==="import"){$("paste").value="";$("importer").open=false}
  notice(mode==="example"?m[0]:m[10]);
 }catch(e){
  if(id===version){notice(e instanceof RangeError?e.message:m[3],true);$("status").focus()}
 }finally{if(id===version){busy(false);if(mode==="import"&&!$("importer").open)$("run").focus()}}
}
function safe(value){return /^[=+\-@'＝＋－＠"]|^0\d/u.test(value.trimStart())?"'"+value:value}
function tsv(r){
 return [
  [titles[3],safe(r.claimant),titles[4],safe(r.project),titles[5],r.currency],
  fields.slice(0,6).map(x=>x.replace(/ \*$/,"")),
  ...r.items.map(item=>[item.date,safe(item.name),item.amount,pay[item.payer],safe(item.receipt),status(item)]),
  ...totals.map((key,i)=>[sums[i],r[key]]),
  [titles[6].replace(/ \*$/,""),r.advance],[sums[5],r.due],[sums[6],r.refund],[sums[8],r.missing]
 ].map(line=>line.join("\t")).join("\n");
}
async function output(format){
 const id=version;
 try{
  const text=format==="json"?JSON.stringify(draft()):tsv(report);
  if(!format&&size(text)>16384)return notice(m[7],true);
  if(size(text)>65536)return notice("64 KiB · "+m[6],true);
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
$("claim").onsubmit=e=>{e.preventDefault();calculate()};
$("add").onclick=()=>{
 const tr=makeRow({payer:"personal",date:rows.lastElementChild?.querySelector("input").value});
 rows.append(tr);number();changed();tr.querySelector("input").focus();
};
$("copy").onclick=()=>output("");
$("save").onclick=()=>output("json");
$("export").onclick=()=>output("tsv");
calculate("example");
})();
