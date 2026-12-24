"use strict";
(()=>{
const $=id=>document.getElementById(id);
const languages=["zh","en","ja","ko"];
const lang=languages.indexOf(navigator.language.split("-")[0]);
const i=lang<0?1:lang;
document.documentElement.lang=["zh-TW","en","ja","ko"][i];
const labels={
title:["多餐備料","Meal Prep","まとめて食材準備","여러 끼 재료 준비"],
example:["範例","Example","例","예시"],
clear:["清空","Clear","クリア","비우기"],
copy:["複製採買清單","Copy shopping list","買い物リストをコピー","장보기 목록 복사"],
batch:["採買批次","Shopping batch","買い物リストの分割","장보기 묶음"],
buyLabel:["需採買品項","To buy","要購入","구매 품목"],
countLabel:["食材種類","Ingredients","食材の種類","재료 종류"],
totalLabel:["採買總額","Total","合計","구매 합계"],
partial:["已計價小計","Priced subtotal","価格あり小計","가격 확인 소계"],
unpricedLabel:["尚未計價","Unpriced","価格未定","가격 미정"],
meals:["切換餐點","Choose meal","料理を切り替え","요리 선택"],
newMeal:["＋ 新增餐點","+ Add meal","＋ 料理を追加","＋ 요리 추가"],
removeMeal:["刪除此餐","Remove meal","料理を削除","요리 삭제"],
meal:["餐點","Meal","料理","요리"],
from:["原份數","Serves","元の人数","기존 인분"],
to:["目標份數","Needed","目標人数","목표 인분"],
name:["食材","Ingredient","食材","재료"],
amount:["原用量","Amount","元の量","기존 양"],
unit:["單位","Unit","単位","단위"],
stock:["共用庫存","On hand","在庫","공용 재고"],
pack_size:["每包用量","Pack size","1袋の量","포장 단위"],
pack_price:["每包價格","Pack price","1袋の価格","봉지당 가격"],
remove:["移除食材","Remove ingredient","食材を削除","재료 삭제"],
add:["＋ 新增食材","+ Ingredient","＋ 食材を追加","＋ 재료 추가"],
undo:["復原","Undo","元に戻す","실행 취소"],
guide:["用量可填 0.5 或 1/2，留空為適量。相同食材的庫存與包裝只填一列，公斤與公克、公升與毫升會合併。",
"Use 0.5 or 1/2. Leave blank for seasoning. Enter stock and packs on just one row per ingredient. kg/g and L/mL are combined.",
"量は 0.5 または 1/2、空欄は適量。在庫と包装は同じ食材で一度だけ入力します。kg と g、L と mL を合算します。",
"수량은 0.5 또는 1/2로 입력하세요. 빈칸은 적당량입니다. 재고와 포장은 재료별로 한 줄에만 입력하세요. kg/g, L/mL는 합산됩니다."],
pasteTitle:["從試算表貼上","Paste from spreadsheet","表から貼り付け","표에서 붙여넣기"],
pasteLabel:["每行一項，用 Tab 分隔食材、原用量、單位、共用庫存、每包用量、每包價格。省略末尾空欄，或貼入食譜換算表並沿用原用量。",
"One per line, tab-separated. Ingredient, amount, unit, stock, pack size, pack price. Omit trailing blanks or paste a Recipe Scaler table to use original amounts.",
"タブ区切りで食材、元の量、単位、在庫、1袋の量、価格の順に入力。レシピ換算表の元の量も使用できます。",
"재료, 기존 양, 단위, 재고, 포장 단위, 가격을 탭으로 구분하세요. 레시피 환산표의 기존 양도 가져올 수 있습니다."],
append:["加入這一餐","Add to this meal","この料理に追加","현재 요리에 추가"],
reportTitle:["各餐食材合計","Combined ingredients","食材の合計","전체 재료 합계"],
onlyLabel:["只看需採買","To buy only","要購入のみ","구매만 보기"],
tableCopy:["複製備料表","Copy prep table","集計をコピー","준비 표 복사"],
required:["總用量","Needed","必要量","필요량"],
buy:["需採買","To buy","購入量","구매량"],
packs:["包數","Packs","袋数","봉지 수"],
left:["備料後剩餘","Left over","残量","남은 양"],
cost:["金額","Cost","金額","금액"],
taste:["適量","To taste","適量","적당량"],
lunch:["午餐","Lunch","昼食","점심"],
dinner:["晚餐","Dinner","夕食","저녁"],
rice:["白米","Rice","米","쌀"],
egg:["雞蛋","Eggs","卵","달걀"],
piece:["顆","pcs","個","개"],
onion:["蔥","Scallion","ねぎ","파"],
empty:["加入第一項食材開始試算。","Add an ingredient to start.","食材を追加してください。","재료를 추가하세요."],
enough:["已填用量的食材都有足夠庫存。","All measured ingredients are in stock.","数量指定の食材は在庫で足ります。","수량이 있는 재료의 재고가 충분합니다."],
badMeal:["請使用不同的餐名並填入 1 至 999 的整數份數。","Use distinct meal names and 1–999 whole servings.","料理名は別々に、人数は 1〜999 の整数で入力。","서로 다른 요리명과 1~999 사이의 정수 인분을 입력하세요."],
badName:["請檢查食材名稱和單位。","Check the ingredient and unit.","食材名と単位を確認してください。","재료명과 단위를 확인하세요."],
badAmount:["請填有效用量。適量不填庫存或包裝。","Check amounts. Omit stock and packs for seasoning.","数量を確認してください。適量の在庫と包装は空欄に。","수량을 확인하세요. 적당량이면 재고와 포장을 비워 두세요."],
badPrice:["價格需要每包用量，且最多兩位小數。","Enter a pack size and a price with up to two decimals.","1袋の量と小数点以下2桁までの価格を入力。","포장 단위와 소수 둘째 자리까지의 가격을 입력하세요."],
duplicate:["這項食材已在其他列填過庫存或包裝，請集中填在一列。","Keep stock and packaging on a single row per ingredient.","同じ食材の在庫と包装は 1 行にまとめてください。","같은 재료의 재고와 포장은 한 줄에만 입력하세요."],
badPaste:["請檢查貼上的欄位。","Check pasted columns.","列を確認してください。","열을 확인하세요."],
limit:["最多 100 列、32 KiB。","Limit of 100 rows and 32 KiB.","上限は100行、32 KiB。","최대 100행, 32 KiB입니다."],
blocked:["包數或文字超出採買清單限制，請改用備料表。","Pack count or text exceeds shopping list limits. Use the prep table.","買い物リストの上限を超えました。集計表をご利用ください。","장보기 목록 한도를 초과했습니다. 준비 표를 사용하세요."],
copied:["已複製","Copied","コピーしました","복사됨"],
manual:["請手動複製下方文字。","Copy the selected text below.","下の選択範囲をコピーしてください。","아래 텍스트를 복사하세요."]
};
const t=k=>labels[k][i];
for(const key of ["title","example","clear","copy","buyLabel","countLabel","unpricedLabel","newMeal","add","undo","guide","pasteTitle","pasteLabel","append","reportTitle","onlyLabel","tableCopy","blocked"])$(key).textContent=t(key);
for(const key of ["meals","batch"])$(key).setAttribute("aria-label",t(key));
$("caption").textContent=t("reportTitle");
$("fallback").setAttribute("aria-label",t("manual"));
const node=(tag,text)=>{const n=document.createElement(tag);if(text!=null)n.textContent=text;return n};
const columns=["name","unit","required","stock","buy","packs","left","cost"];
for(const key of columns){const h=node("th",t(key));h.scope="col";$("columns").append(h)}


// 以整數分子與分母累加。跨單位先轉為 g 或 mL，整包只在合計後進位。
const encoder=new TextEncoder();
const bytes=s=>encoder.encode(s).length;
const valid=(s,n)=>bytes(s)<=n&&!/[\u0000-\u001f\u007f-\u009f\u2028-\u202e\u2066-\u2069]/.test(s);
const zero=[0n,1n];
function frac(n,d){
 let a=n,b=d;
 while(b)[a,b]=[b,a%b];
 return [n/a,d/a];
}
function show([n,d]){
 const a=n/d,b=n%d;
 return b?(a?a+" ":"")+b+"/"+d:String(a);
}
const add=([a,b],[c,d])=>frac(a*d+c*b,b*d);
const less=([a,b],[c,d])=>a*d>c*b?frac(a*d-c*b,b*d):zero;
const price=n=>n/100n+"."+String(n%100n).padStart(2,"0");
function parseAmount(s){
 let m=s.match(/^(\d{1,6})(?:\.(\d{1,3}))?$/);
 if(m)return [BigInt(m[1]+(m[2]||"")),10n**BigInt(m[2]?.length||0)];
 m=s.match(/^(?:(\d{1,6}) )?(\d{1,6})\/(\d{1,3})$/);
 if(!m||!Number(m[3])||(m[1]&&(m[2].length>3||Number(m[2])>=Number(m[3]))))return null;
 return [BigInt(m[1]||0)*BigInt(m[3])+BigInt(m[2]),BigInt(m[3])];
}
function normal(unit){
 if(["kg","公斤","千克"].includes(unit))return ["g",1000n];
 if(["g","公克","克"].includes(unit))return ["g",1n];
 if(["L","l","公升","升"].includes(unit))return ["mL",1000n];
 if(["ml","mL","毫升","毫公升"].includes(unit))return ["mL",1n];
 return [unit,1n];
}
const fields=["name","amount","unit","stock","pack_size","pack_price"];
function calculate(plan){
 const groups=new Map(),names=new Set(),items=[];
 for(const [index,part] of plan.entries()){
  const meal=part.meal.trim();
  let row=-1;
  const fail=(key,code)=>{throw {index,row,key,code}};
  if(!valid(meal,120)||!meal||names.has(meal))fail("meal","badMeal");
  names.add(meal);
  for(const k of ["from","to"])if(!/^[1-9]\d{0,2}$/.test(part[k]))fail(k,"badMeal");
  const from=Number(part.from),to=Number(part.to);
  for(const entry of part.rows){
   row++;
   const values=fields.map(k=>(entry[k]||"").trim());
   if(!values.some(Boolean))continue;
   const [name,amount,raw,stock,size,cost]=values;
   if(!name||!valid(name,120))fail("name","badName");
   if(!valid(raw,24))fail("unit","badName");
   const [unit,scale]=normal(raw),id=JSON.stringify([name,unit]);
   if(!groups.has(id))groups.set(id,{name,unit,meals:new Set(),need:zero,stock:zero,pack:null,cents:null});
   const g=groups.get(id);
   g.meals.add(meal);
   items.push({meal,from,to,...Object.fromEntries(fields.flatMap((k,j)=>values[j]?[[k,values[j]]]:[]))});
   if(items.length>100)fail("name","limit");
   function quantity(x,k){
    const v=parseAmount(x);
    if(!v||(!v[0]&&k!=="stock"))fail(k,"badAmount");
    return frac(v[0]*scale,v[1]);
   }
   if(amount){
    const [n,d]=quantity(amount,"amount");
    g.need=add(g.need,[n*BigInt(to),d*BigInt(from)]);
   }else g.taste=true;
   if(stock||size||cost){
    const key=stock?"stock":size?"pack_size":"pack_price";
    if(!amount)fail(key,"badAmount");
    if(g.entered)fail(key,"duplicate");
    g.entered=true;
    if(stock)g.stock=quantity(stock,"stock");
    if(size)g.pack=quantity(size,"pack_size");
    if(cost){
     if(!size||!/^\d{1,9}(?:\.\d{1,2})?$/.test(cost))fail("pack_price","badPrice");
     const [whole,part=""]=cost.split(".");
     g.cents=BigInt(whole+part.padEnd(2,"0"));
    }
   }
  }
 }
 if(bytes(JSON.stringify({items}))>32768)throw {code:"limit"};
 const rows=[],purchases=[];
 let total=0n,unknown=0,blocked=false;
 for(const g of groups.values()){
  const {name,unit,need,stock,pack,cents}=g;
  const buy=less(need,stock);
  const count=pack?(buy[0]*pack[1]+buy[1]*pack[0]-1n)/(buy[1]*pack[0]):null;
  const bought=pack?[count*pack[0],pack[1]]:buy;
  const cost=!buy[0]?0n:cents==null?null:count*cents;
  if(cost==null)unknown++;else total+=cost;
  const missing=!!buy[0],measured=!!need[0];
  const required=measured?show(need)+(g.taste?" ＋ "+t("taste"):""):t("taste");
  const values=[name,unit,required,measured?show(stock):"",measured?show(buy):"",count==null?"":String(count),
    measured?show(less(add(stock,bought),need)):"",cost==null?"":price(cost)];
  rows.push({values,missing,meals:[...g.meals].join(" · ")});
  if(!missing)continue;
  const desc=x=>(show(x)+" "+unit).trimEnd();
  const simple=!pack&&buy[1]===1n&&buy[0]<=999n;
  const quantity=pack?count:simple?buy[0]:1n;
  const spec=pack?desc(pack):simple?unit:desc(buy);
  const note=pack?t("buy")+" "+desc(buy):"";
  if(quantity>999n||bytes(spec)>96||bytes(note)>240)blocked=true;
  purchases.push([name,String(quantity),spec,cents==null?"":price(cents),note]);
 }
 return {rows,purchases,total:price(total),unknown,blocked};
}


const blank=n=>({meal:t("meal")+" "+n,from:"1",to:"1",rows:[{}]});
const demo=()=>[
 {meal:t("lunch"),from:"2",to:"3",rows:[
  {name:t("rice"),amount:"200",unit:"g",stock:"100",pack_size:"500",pack_price:"48"},
  {name:t("egg"),amount:"2",unit:t("piece"),stock:"1",pack_size:"6",pack_price:"60"}]},
 {meal:t("dinner"),from:"1",to:"1",rows:[
  {name:t("rice"),amount:"1/4",unit:"kg"},{name:t("onion")}]}];
let plan=demo(),active=0,previous=null,version=0,batches=[],visible=[];
const fieldId=(row,key)=>"mp-"+row+"-"+key;
function button(text,action){
 const b=node("button",text);
 b.type="button";b.onclick=action;
 return b;
}
function checkpoint(){
 previous={plan:JSON.stringify(plan),active};
 $("undo").hidden=false;
}
function field(target,key,row=-1){
 const label=node("label"),input=node("input");
 const caption=t(key)+(key==="name"||row<0?" *":"");
 input.id=fieldId(row,key);
 input.name=input.id;input.type="text";input.value=target[key]||"";
 label.htmlFor=input.id;
 label.append(node("span",caption),input);
 if(row<0)input.required=true;
 if(key==="from"||key==="to"){input.inputMode="numeric";input.pattern="[1-9][0-9]{0,2}"}
 if(key==="pack_price")input.inputMode="decimal";
 if(row>=0)input.setAttribute("aria-label",(row+1)+" · "+t(key));
 if(key==="amount")input.placeholder=t("taste");
 input.oninput=()=>{
  target[key]=input.value;
  if(key==="meal")$("meals").children[active].textContent=input.value||t("meal");
  refresh(input.getAttribute("aria-invalid")==="true");
 };
 input.onblur=()=>{if(input.isConnected)refresh(true)};
 return label;
}
function selectMeal(index,focus){
 active=index;
 const m=plan[active];
 $("meals").replaceChildren(...plan.map((meal,n)=>{
  const b=button(meal.meal||t("meal"),()=>selectMeal(n,"tab"));
  b.title=meal.meal;
  b.setAttribute("aria-pressed",String(n===active));
  return b;
 }));
 const remove=button(t("removeMeal"),()=>{
  checkpoint();plan.splice(active,1);
  selectMeal(Math.min(active,plan.length-1),"tab");
 });
 remove.disabled=plan.length===1;
 $("servings").replaceChildren(field(m,"meal"),field(m,"from"),field(m,"to"),remove);
 const fragment=document.createDocumentFragment();
 m.rows.forEach((row,j)=>{
  const div=node("div");div.className="item";
  const del=button("×",()=>{
   checkpoint();m.rows.splice(j,1);
   if(!m.rows.length)m.rows.push({});
   selectMeal(active,fieldId(Math.min(j,m.rows.length-1),"name"));
  });
  del.title=t("remove");
  del.className="remove";del.setAttribute("aria-label",t("remove")+" "+(j+1));
  div.append(...fields.map(k=>field(row,k,j)),del);fragment.append(div);
 });
 $("ingredients").replaceChildren(fragment);
 const n=plan.reduce((sum,d)=>sum+d.rows.length,0);
 $("newMeal").disabled=$("add").disabled=n>=100;
 $("source").open=false;$("importError").textContent="";
 $("paste").removeAttribute("aria-invalid");
 refresh(true);
 if(focus==="tab")$("meals").children[active].focus();
 else if(focus)$(focus)?.focus();
}
$("entry").onsubmit=e=>{e.preventDefault();refresh(true)};
$("undo").onclick=()=>{
 if(!previous)return;
 plan=JSON.parse(previous.plan);const index=previous.active;
 previous=null;$("undo").hidden=true;selectMeal(index,"tab");
};
$("newMeal").onclick=()=>{
 checkpoint();let n=plan.length+1;
 while(plan.some(d=>d.meal.trim()===blank(n).meal))n++;
 plan.push(blank(n));selectMeal(plan.length-1,fieldId(-1,"meal"));
 $(fieldId(-1,"meal")).select();
};
$("add").onclick=()=>{
 checkpoint();const j=plan[active].rows.push({})-1;
 selectMeal(active,fieldId(j,"name"));
};
function replaceAll(data){checkpoint();plan=data;$("paste").value="";selectMeal(0)}
$("example").onclick=()=>replaceAll(demo());
$("clear").onclick=()=>replaceAll([blank(1)]);
$("only").onchange=()=>refresh(true);
function warning(err){
 if(!err.code)throw err;
 const meal=plan[err.index]?.meal;
 return [meal,err.row>=0?String(err.row+1):"",t(err.code)].filter(Boolean).join(" · ");
}
const sheetHeaders=["名稱\t原用量\t單位\t換算用量","Name\tAmount\tUnit\tScaled","名前\t元の量\t単位\t変更後","이름\t기존 양\t단위\t변경된 양"];
$("pasteForm").onsubmit=e=>{
 e.preventDefault();
 try{
  const text=$("paste").value;
  if(bytes(text)>32768)throw {code:"limit"};
  const lines=text.split(/\r\n?|\n/).filter(line=>line.trim()).map(line=>line.split("\t").map(s=>s.trim()));
  const recipe=lines.length&&sheetHeaders.includes(lines[0].slice(0,4).join("\t"));
  const width=recipe?lines.shift().length:0;
  if(!lines.length||recipe&&![4,6,8,10].includes(width))throw {code:"badPaste"};
  const incoming=lines.map(line=>{
   if(!line[0]||(recipe?line.length!==width:line.length>6))throw {code:"badPaste"};
   const values=recipe?[line[0],line[1],line[2],line[4],line[6],line[8]]:line;
   return Object.fromEntries(fields.map((k,j)=>[k,values[j]||""]));
  });
  const rows=plan[active].rows.filter(r=>fields.some(k=>r[k]?.trim())).concat(incoming);
  const next=plan.map((m,j)=>j===active?{...m,rows}:m);
  if(next.reduce((sum,d)=>sum+d.rows.length,0)>100)throw {code:"limit"};
  calculate(next);
  checkpoint();plan=next;$("paste").value="";
  selectMeal(active,fieldId(rows.length-incoming.length,"name"));
 }catch(err){
  $("paste").setAttribute("aria-invalid","true");$("paste").setAttribute("aria-describedby","importError");
  $("importError").textContent=warning(err);
 }
};
$("paste").oninput=()=>{
 $("paste").removeAttribute("aria-invalid");$("paste").removeAttribute("aria-describedby");$("importError").textContent="";
};


const safe=s=>/^[=+@-]/.test(s)?"'"+s:s;
function splitBatches(rows){
 let part=[],size=0;const result=[];
 for(const row of rows){
  const [name,quantity,unit,price,note]=row.map(safe);
  const n=bytes(JSON.stringify({name,quantity:Number(quantity),unit,price,note}))+1;
  if(part.length&&(part.length===24||size+n>3500)){
   result.push(part.join("\n"));part=[];size=0;
  }
  part.push([name,quantity,unit,price,note].join("\t"));size+=n;
 }
 if(part.length)result.push(part.join("\n"));
 return result;
}
function refresh(reportErrors=false){
 version++;
 $("notice").textContent=$("problem").textContent=$("fallback").value="";
 $("fallback").hidden=true;
 for(const el of $("entry").querySelectorAll("[aria-invalid]")){
  el.removeAttribute("aria-invalid");el.removeAttribute("aria-describedby");
 }
 let result;
 try{result=calculate(plan)}
 catch(err){
  if(!err.code)throw err;
  if(reportErrors||err.index!==active||!err.key){
   $("problem").textContent=warning(err);
   if(err.index===active){
    const el=$(fieldId(err.row,err.key));
    el.setAttribute("aria-invalid","true");el.setAttribute("aria-describedby","problem");
   }
  }
 }
 const m=plan[active];
 $("multiplier").textContent=result?"× "+show(frac(BigInt(m.to),BigInt(m.from))):"";
 const populated=result?.rows.length;
 $("totalLabel").textContent=t(result?.unknown?"partial":"totalLabel");
 $("total").textContent=populated?result.total:"—";
 $("buyCount").textContent=result?.purchases.length??"—";
 $("count").textContent=populated??"—";
 $("unpriced").textContent=result?.unknown??"—";
 $("blocked").hidden=!result?.blocked;
 visible=(result?.rows||[]).filter(r=>!$("only").checked||r.missing);
 const fragment=document.createDocumentFragment();
 for(const {values,meals,missing} of visible){
  const tr=node("tr");
  const th=node("th",values[0]);th.scope="row";th.append(node("small",meals));
  tr.append(th);
  for(let j=1;j<columns.length;j++){
   const td=node("td",values[j]||"—");
   td.dataset.title=t(columns[j]);
   if(missing&&columns[j]==="buy")td.className="buy";
   tr.append(td);
  }
  fragment.append(tr);
 }
 $("rows").replaceChildren(fragment);
 $("rows").closest(".scroll").hidden=!visible.length;
 $("empty").textContent=visible.length||!result?"":t(populated?"enough":"empty");
 batches=result&&!result.blocked?splitBatches(result.purchases):[];
 $("batch").hidden=batches.length<2;
 $("batch").replaceChildren(...batches.map((_,idx)=>new Option((idx+1)+" / "+batches.length,String(idx))));
 $("copy").disabled=!batches.length;
 $("tableCopy").disabled=!visible.length;
}
async function copy(text){
 const current=version;
 try{
  await navigator.clipboard.writeText(text);
  if(current===version){$("notice").textContent=t("copied");$("fallback").hidden=true}
 }catch{
  if(current!==version)return;
  $("notice").textContent=t("manual");
  $("fallback").hidden=false;$("fallback").value=text;$("fallback").select();
 }
}
$("batch").onchange=()=>{$("notice").textContent="";$("fallback").hidden=true;version++};
$("copy").onclick=()=>copy(batches[$("batch").selectedIndex]);
$("tableCopy").onclick=()=>copy([[...columns.map(t),t("meal")],...visible.map(r=>[...r.values,r.meals])].map(line=>line.map(safe).join("\t")).join("\n"));
selectMeal(0);
})();
