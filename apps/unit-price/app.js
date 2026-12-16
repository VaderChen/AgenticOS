"use strict";
(()=>{
const lang=navigator.language.split("-")[0];
const labels={
zh:"單價比較|範例|重設|貼上試算表|每列一組，不含標題。依序貼上名稱、整組售價、單件容量、單位、組內件數、折扣 %。最後兩欄可省略。|取代清單|售價為整組原價。買二送一請填 3 件，打八折請填 20%。|名稱|整組售價|單件容量|單位|組內件數|折扣 %|移除|＋ 新增商品|需求量|選填|比較結果|複製表格|單價最低|買足最省|折後價|總量|每 |組數|實付|多買|請使用同類單位。|請檢查數量與金額。件數須為正整數，折扣可填 0 至 100。|請貼上 2 至 20 列有效資料。|已複製|請手動複製下方表格。|件|小包裝|家庭號",
en:"Unit Price Comparison|Example|Reset|Paste spreadsheet|One offer per row, no header. Paste name, bundle price, size, unit, pack count and discount %. The last two are optional.|Replace list|Enter the full bundle price. Count free units in the pack. Enter 20 for 20% off.|Name|Bundle price|Size each|Unit|Count|% off|Remove|＋ Add offer|Target|Optional|Comparison|Copy table|Lowest unit price|Lowest total|Net price|Total size|Per |Bundles|Spend|Extra|Use units of the same type.|Check prices and sizes. Use whole counts and 0–100% off.|Paste 2–20 valid rows.|Copied|Copy the table below manually.|pcs|Small pack|Family pack",
ja:"単価比較|入力例|リセット|表を貼り付け|見出しなしで商品名、セット価格、内容量、単位、個数、割引率の順に貼り付けます。最後の2列は省略できます。|一覧を置換|セットの割引前価格を入力します。おまけも個数に含め、2割引は20と入力します。|商品名|セット価格|内容量|単位|個数|割引 %|削除|＋ 商品追加|必要量|任意|比較結果|表をコピー|最低単価|最安の合計|割引後|総量|単価 / |セット数|支払額|余り|同じ種類の単位を選んでください。|価格と数量を確認してください。個数は整数、割引は0～100%です。|正しいデータを2～20行貼り付けてください。|コピーしました|下の表を手動でコピーしてください。|個|小袋|大袋",
ko:"단가 비교|예시|초기화|표 붙여넣기|제목 없이 이름, 묶음 가격, 개당 용량, 단위, 개수, 할인율 순서로 붙여넣으세요. 끝 두 열은 선택입니다.|목록 바꾸기|묶음 원가를 입력하세요. 증정품도 개수에 포함하고 20% 할인은 20으로 적으세요.|이름|묶음 가격|개당 용량|단위|개수|할인 %|제거|＋ 상품 추가|필요량|선택|비교 결과|표 복사|최저 단가|최저 총액|할인가|총량|단가 / |묶음 수|결제액|초과량|같은 종류의 단위를 사용하세요.|가격과 용량을 확인하세요. 개수는 정수, 할인은 0~100%입니다.|유효한 2~20행을 붙여넣으세요.|복사됨|아래 표를 직접 복사하세요.|개|소포장|대용량"
};
const t=(labels[lang]||labels.en).split("|"),$=s=>document.querySelector(s);
document.documentElement.lang=lang==="zh"?"zh-Hant":labels[lang]?lang:"en";
document.title=t[0];
for(const [sel,i] of Object.entries({h1:0,"#example":1,"#reset":2,summary:3,"#format":4,"#apply":5,"#hint":6,"#add":14,".goal span":15,h2:17,"#copy":18}))$(sel).textContent=t[i];
$("#target").placeholder=t[16];
$("#paste").setAttribute("aria-label",t[3]);
$("#fallback").setAttribute("aria-label",t[17]);
const units={g:["g",1n,3],kg:["g",1000n,3],ml:["ml",1n,3],l:["ml",1000n,3],cm:["m",1n,1],m:["m",1n,3],pcs:["pcs",1000n,0]};
const label=u=>u==="pcs"?t[32]:u==="l"?"L":u;
const list=$("#items"),target=$("#target");
const el=(tag,text)=>{const node=document.createElement(tag);if(text!==undefined)node.textContent=text;return node};
const fixed=(n,d=2)=>{const s=String(n).padStart(d+1,"0");return s.slice(0,-d)+"."+s.slice(-d)};
const amount=n=>fixed(n,3).replace(/\.?0+$/,"");
const fields=r=>[...r.querySelectorAll("input,select")];
let report="";
function check(ok,index,reason=t[28]){if(!ok)throw {index,reason}}
function decimal(s,d,index){
  check(/^\d{1,9}(\.\d+)?$/.test(s),index);
  const [a,b=""]=s.split(".");
  check(b.length<=d,index);
  return BigInt(a+b.padEnd(d,"0"));
}
function parse(values,base){
  const [name,price,q,u,count,off]=values;
  check(name && [...name].length<=48 && !/[\x00-\x1f\x7f-\x9f]/.test(name),0);
  check(Object.hasOwn(units,u)&&units[u][0]===base,3,t[27]);
  const p=decimal(price,2,1),size=decimal(q,units[u][2],2),packs=decimal(count,0,4),discount=decimal(off,2,5);
  check(size>0,2);check(packs>0 && packs<=9999,4);check(discount<=10000,5);
  return {name,cost:(p*(10000n-discount)+5000n)/10000n,total:size*units[u][1]*packs};
}
function add(data){
  const row=el("div");row.className="row";
  data.forEach((value,i)=>{
    const field=el("label"),control=el(i===3?"select":"input");
    if(i===3)for(const u of Object.keys(units))control.add(new Option(label(u),u));
    else if(i)control.inputMode=i===4?"numeric":"decimal";
    control.value=value;control.required=true;
    field.append(el("span",t[i+7]),control);row.append(field);
  });
  const remove=el("button","×");remove.className="remove";
  remove.onclick=()=>{const next=row.nextElementSibling||row.previousElementSibling;row.remove();refresh();fields(next)[0].focus()};
  row.append(remove);list.append(row);
}
function refresh(announce=false){
  const rows=[...list.children],base=units[fields(rows[0])[3].value][0],per=["g","ml"].includes(base)?100n:1n;
  $("#base").textContent=label(base);
  $("#results").hidden=$("#fallback").hidden=true;report="";$("#status").textContent="";
  $("#add").disabled=rows.length>=20;
  rows.forEach((r,i)=>{const b=r.lastChild;b.disabled=rows.length<=2;b.setAttribute("aria-label",t[13]+" "+(i+1))});
  document.querySelectorAll("[aria-invalid]").forEach(c=>{c.removeAttribute("aria-invalid");c.removeAttribute("aria-describedby")});
  let focus=[target],goal=0n;
  const items=[];
  try{
    if(target.value.trim()){
      goal=decimal(target.value.trim(),3,0);check(goal>0n&&(base!=="pcs"||goal%1000n===0n),0);
    }
    for(const row of rows){
      focus=fields(row);
      const item=parse(focus.map(f=>f.value.trim()),base);
      if(goal){item.bundles=(goal+item.total-1n)/item.total;item.spend=item.cost*item.bundles}
      items.push(item);
    }
  }catch(e){
    if(e.index===undefined)throw e;
    const field=focus[e.index];
    if(announce||field.value.trim()){
      $("#status").textContent=(field===target?t[15]:t[e.index+7])+" · "+e.reason;
      field.setAttribute("aria-invalid","true");field.setAttribute("aria-describedby","status");
    }
    return;
  }
  items.sort((a,b)=>Math.sign(Number(a.cost*b.total-b.cost*a.total)));
  const first=items[0],last=items.at(-1),best=x=>x.cost*first.total===first.cost*x.total;
  const cheapest=goal&&items.reduce((a,b)=>a.spend<b.spend?a:b);
  const summary=$("#summary");summary.replaceChildren(t[19]+" ",el("b",items.filter(best).map(x=>x.name).join(" / ")));
  if(goal)summary.append("　"+t[20]+" ",el("b",items.filter(x=>x.spend===cheapest.spend).map(x=>x.name).join(" / ")));
  const titles=[t[7],t[21],t[22]+" ("+label(base)+")",t[23]+per+" "+label(base)];
  if(goal)titles.push(t[24],t[25],t[26]+" ("+label(base)+")");
  const heading=el("tr");for(const text of titles){const th=el("th",text);th.scope="col";heading.append(th)}
  $("thead").replaceChildren(heading);$("tbody").replaceChildren();
  const lines=[titles.join("\t")];
  for(const x of items){
    const values=[x.name,fixed(x.cost),amount(x.total),fixed((x.cost*per*100000n+x.total/2n)/x.total,4)];
    if(goal)values.push(String(x.bundles),fixed(x.spend),amount(x.total*x.bundles-goal));
    const row=el("tr");
    values.forEach((text,i)=>{
      const cell=el(i?"td":"th",text);
      if(!i)cell.scope="row";else cell.dataset.title=titles[i];
      if((i===3&&best(x))||(i===5&&x.spend===cheapest.spend))cell.className="winner";
      if(i===3){
        const meter=el("span");meter.className="meter";meter.style.width=(last.cost?Number(1000n*x.cost*last.total/(last.cost*x.total))/10:0)+"%";cell.append(meter);
      }
      row.append(cell);
    });
    $("tbody").append(row);
    if(/^[=+@-]/.test(values[0]))values[0]="'"+values[0];
    lines.push(values.join("\t"));
  }
  report=lines.join("\n");$("#results").hidden=false;
}
function replace(items,goal=""){
  list.replaceChildren();items.forEach(add);target.value=goal;$("#import").open=false;
  $("#paste").value=$("#importError").textContent="";refresh();
}
const blank=u=>["","","",u,"1","0"];
$("#reset").onclick=()=>replace([blank("g"),blank("g")]);
$("#example").onclick=()=>replace([[t[33],"55","500","g","1","0"],[t[34],"140","1.5","kg","1","10"]],"900");
$("#add").onclick=()=>{add(blank(fields(list.lastChild)[3].value));refresh();fields(list.lastChild)[0].focus()};
$("#apply").onclick=()=>{
  const rows=$("#paste").value.replace(/\n$/,"").split("\n").map(line=>line.split("\t").map(s=>s.trim()));
  try{
    check(rows.length>=2&&rows.length<=20,0);
    for(const r of rows){
      check(r.length>=4&&r.length<=6,0);r[3]=r[3].toLowerCase();r[4]||="1";r[5]||="0";
      parse(r,units[rows[0][3]]?.[0]);
    }
  }catch(e){$("#importError").textContent=t[29];return}
  replace(rows);target.focus();
};
$("#copy").onclick=async()=>{
  const text=report,host=window.webkit?.messageHandlers?.documentEditor;
  try{
    if(host){if(await host.postMessage("clip\n"+text)!=="OK")throw Error()}
    else await navigator.clipboard.writeText(text);
    if(report===text)$("#status").textContent=t[30];
  }catch{
    if(report!==text)return;
    const box=$("#fallback");box.hidden=false;box.value=text;box.select();$("#status").textContent=t[31];
  }
};
for(const box of [list,target]){
  box.addEventListener("input",()=>refresh());
  box.addEventListener("change",()=>refresh(true));
}
$("#reset").click();
})();
