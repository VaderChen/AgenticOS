"use strict";
(()=>{
const lang=navigator.language.split("-")[0];
const labels={
zh:"單價比較|範例|重設|貼上試算表|每列一組，不含標題。依序貼上名稱、整組售價、單件容量、單位、組內件數、折扣 %、每組折抵。最後三欄可省略。|取代清單|售價為整組原價。買二送一請填 3 件，打八折請填 20%。|名稱|整組售價|單件容量|單位|組內件數|折扣 %|移除|＋ 新增商品|需求量|選填|比較結果|複製表格|單價最低|買足最省|折後價|總量|每 |組數|實付|多買|請使用同類單位。|請檢查數量與金額。件數須為正整數，折扣可填 0 至 100。|請貼上 2 至 20 列有效資料。|已複製|請手動複製下方表格。|件|小包裝|家庭號",
en:"Unit Price Comparison|Example|Reset|Paste spreadsheet|One offer per row, no header. Paste name, bundle price, size, unit, pack count, discount % and amount off per bundle. The last three are optional.|Replace list|Enter the full bundle price. Count free units in the pack. Enter 20 for 20% off.|Name|Bundle price|Size each|Unit|Count|% off|Remove|＋ Add offer|Target|Optional|Comparison|Copy table|Lowest unit price|Lowest total|Net price|Total size|Per |Bundles|Spend|Extra|Use units of the same type.|Check prices and sizes. Use whole counts and 0–100% off.|Paste 2–20 valid rows.|Copied|Copy the table below manually.|pcs|Small pack|Family pack",
ja:"単価比較|入力例|リセット|表を貼り付け|見出しなしで商品名、セット価格、内容量、単位、個数、割引率、セットごとの値引額の順に貼り付けます。最後の3列は省略できます。|一覧を置換|セットの割引前価格を入力します。おまけも個数に含め、2割引は20と入力します。|商品名|セット価格|内容量|単位|個数|割引 %|削除|＋ 商品追加|必要量|任意|比較結果|表をコピー|最低単価|最安の合計|割引後|総量|単価 / |セット数|支払額|余り|同じ種類の単位を選んでください。|価格と数量を確認してください。個数は整数、割引は0～100%です。|正しいデータを2～20行貼り付けてください。|コピーしました|下の表を手動でコピーしてください。|個|小袋|大袋",
ko:"단가 비교|예시|초기화|표 붙여넣기|제목 없이 이름, 묶음 가격, 개당 용량, 단위, 개수, 할인율, 묶음당 할인액 순서로 붙여넣으세요. 끝 세 열은 선택입니다.|목록 바꾸기|묶음 원가를 입력하세요. 증정품도 개수에 포함하고 20% 할인은 20으로 적으세요.|이름|묶음 가격|개당 용량|단위|개수|할인 %|제거|＋ 상품 추가|필요량|선택|비교 결과|표 복사|최저 단가|최저 총액|할인가|총량|단가 / |묶음 수|결제액|초과량|같은 종류의 단위를 사용하세요.|가격과 용량을 확인하세요. 개수는 정수, 할인은 0~100%입니다.|유효한 2~20행을 붙여넣으세요.|복사됨|아래 표를 직접 복사하세요.|개|소포장|대용량"
};
const t=(labels[lang]||labels.en).split("|"),$=s=>document.querySelector(s);
document.documentElement.lang=lang==="zh"?"zh-Hant":labels[lang]?lang:"en";
document.title=t[0];
for(const [sel,i] of Object.entries({h1:0,"#example":1,"#reset":2,summary:3,"#format":4,"#apply":5,"#hint":6,"#add":14,".goal span":15,h2:17,"#copy":18}))$(sel).textContent=t[i];
const [rebateLabel,rebateHint,rebateError]=({
  zh:["每組折抵","每組先打折，再減固定金額。","折抵不可超過折後價。"],
  ja:["値引額","割引率を適用後、セットごとに定額を引きます。","値引額が割引後の価格を超えています。"],
  ko:["할인액","할인율 적용 후 묶음마다 고정 금액을 뺍니다.","할인액이 할인 후 가격을 초과합니다."]
})[lang]||["Amount off","Subtract this amount from each bundle after the percentage discount.","Amount off exceeds the discounted price."];
const [lastLabel,pieceLabel,promoHint,promoError,importHint]=({
  zh:["末件折扣 %","單件原價","填末件折扣時請輸入單件原價。第二件半價填 2 件、50%，買二送一填 3 件、100%。","至少 2 件，末件折扣為 0 至 100%。","第 8 欄可填末件折扣 %，此時第 2 欄為單件原價。"],
  ja:["最後の1点割引 %","単品価格","最後の1点を割り引く場合は単品価格を入力。2点目半額は2点・50%、3点目無料は3点・100%。","2点以上、割引率は0～100%です。","8列目に最後の1点の割引率を指定する場合、2列目は単品価格です。"],
  ko:["마지막 상품 할인 %","개당 원가","마지막 상품 할인 시 개당 원가를 입력하세요. 두 번째 반값은 2개·50%, 2+1은 3개·100%입니다.","2개 이상, 할인율은 0~100%입니다.","8열에 마지막 상품 할인율을 입력하면 2열은 개당 원가입니다."]
})[lang]||["Last item % off","Price each","Enter the price per item for last-item deals. Use 2 items and 50% for half off the second, or 3 and 100% for a free third.","Use at least 2 items and a discount of 0–100%.","Optional column 8 is the last item discount %. When filled, column 2 is the price per item."];
const fieldLabel=i=>i===7?lastLabel:i===6?rebateLabel:t[i+7];
$("#format").append(" "+importHint);
$("#hint").append(" "+rebateHint+" "+promoHint);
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
  let bundle=p;
  if(values[7]){
    const last=decimal(values[7],2,7);
    check(packs>=2n&&last<=10000n,7,promoError);
    bundle=p*(packs-1n)+(p*(10000n-last)+5000n)/10000n;
  }
  const discounted=(bundle*(10000n-discount)+5000n)/10000n,rebate=decimal(values[6]||"0",2,6);
  check(rebate<=discounted,6,rebateError);
  return {name,cost:discounted-rebate,total:size*units[u][1]*packs};
}
function add(data){
  const row=el("div");row.className="row";
  [...data.slice(0,7),data[7]||""].forEach((value,i)=>{
    const field=el("label"),control=el(i===3?"select":"input");
    if(i===3)for(const u of Object.keys(units))control.add(new Option(label(u),u));
    else if(i)control.inputMode=i===4?"numeric":"decimal";
    control.value=value;control.required=i<6;
    field.append(el("span",fieldLabel(i)),control);row.append(field);
  });
  const last=fields(row)[7],caption=row.children[1].querySelector("span");
  const updatePrice=()=>{
    const active=!!last.value.trim();
    caption.textContent=active?pieceLabel:t[8];
    row.classList.toggle("promotion",active);
  };
  last.placeholder="—";
  last.addEventListener("input",updatePrice);
  updatePrice();
  const remove=el("button","×");remove.className="remove";
  remove.onclick=()=>{const next=row.nextElementSibling||row.previousElementSibling;row.remove();refresh();fields(next)[0].focus()};
  row.append(remove);list.append(row);
}
const mixLabels={
  zh:["最佳購買組合","比單買一種省","需求量與包裝差距過大，僅比較單一包裝。","單一包裝最省"],
  en:["Best combination","Saved vs. one size","Target too large for combinations. Single offers only.","Best single offer"],
  ja:["最安の組み合わせ","単品購入との差額","計算の上限を超えたため、単品のみ比較します。","単品の最安値"],
  ko:["최저가 조합","한 종류 구매 대비 절약","계산 한도를 초과하여 한 종류씩 비교합니다.","단일 상품 최저가"]
};
const m=mixLabels[lang]||mixLabels.en;
const exactLabels={
  zh:["剛好買足","比最低價多付","現有包裝無法剛好買足。","剛好買足的組合超過計算上限。"],
  en:["Exact quantity","Extra cost","No combination matches the target exactly.","Exact quantity calculation limit exceeded."],
  ja:["ぴったり購入","最安値との差額","指定量に合う組み合わせはありません。","指定量の計算上限を超えました。"],
  ko:["정확한 수량","최저가 대비 추가 비용","정확히 맞는 조합이 없습니다.","정확한 수량 계산 한도를 초과했습니다."]
};
const exactText=exactLabels[lang]||exactLabels.en;
function basket(items,goal,exact=false){
  let step=0n;
  for(const item of items){
    let size=item.total;
    if(size>goal||(!exact&&size===goal))continue;
    while(size)[step,size]=[size,step%size];
  }
  if(exact&&(!step||goal%step))return false;
  step=step||goal;
  const levels=Number((goal+step-1n)/step);
  if(levels>20000)return null;
  const sizes=items.map(x=>x.total>goal?(exact?levels+1:levels):Number((x.total+step-1n)/step));
  const costs=[0n],totals=[0n],counts=new Uint32Array(levels+1),choices=new Uint8Array(levels+1);
  for(let level=1;level<=levels;level++){
    for(let i=0;i<items.length;i++){
      if(exact&&sizes[i]>level)continue;
      const prior=Math.max(0,level-sizes[i]);
      if(costs[prior]===undefined)continue;
      const cost=costs[prior]+items[i].cost;
      if(costs[level]!==undefined && cost>costs[level])continue;
      const total=totals[prior]+items[i].total,count=counts[prior]+1;
      if(costs[level]!==undefined && cost===costs[level] && (total>totals[level] ||
        (total===totals[level] && count>=counts[level])))continue;
      costs[level]=cost;totals[level]=total;counts[level]=count;choices[level]=i;
    }
  }
  if(costs[levels]===undefined)return false;
  const picks=items.map(()=>0);
  for(let level=levels;level>0;level-=sizes[choices[level]])picks[choices[level]]++;
  return {cost:costs[levels],total:totals[levels],picks};
}
const budget=$("#budget");
const [capLabel,maximum,left,tooLow,free,tooLarge]=({
  zh:["預算","預算內最多可買","餘額","預算不足一組。","有免費商品，未限購時數量無上限。","預算試算超過計算上限。"],
  ja:["予算","予算内の最大量","残金","予算が不足しています。","無料商品の購入数に上限がありません。","予算の計算上限を超えました。"],
  ko:["예산","예산 내 최대 수량","잔액","한 묶음도 구매할 수 없습니다.","무료 상품은 구매 제한이 없으면 수량이 무제한입니다.","예산 계산 한도를 초과했습니다."]
})[lang]||["Budget","Most within budget","Remaining","No bundle fits this budget.","Free items have no upper bound without purchase limits.","Budget calculation limit exceeded."];
$("#capLabel").textContent=capLabel;
budget.placeholder=t[16];
function showBudget(items,cap,base,lines){
  const box=$("#affordable");
  box.replaceChildren();box.hidden=cap===null;
  if(box.hidden)return;
  lines.push("",[capLabel,fixed(cap)].join("\t"));
  function message(text){box.textContent=text;lines.push(text)}
  let step=0n;
  const offers=items.filter(x=>x.cost<=cap);
  if(!offers.length)return message(tooLow);
  for(const x of offers){
    if(!x.cost)return message(free);
    let price=x.cost;
    while(price)[step,price]=[price,step%price];
  }
  const levels=Number(cap/step);
  if(levels>20000)return message(tooLarge);
  const sizes=offers.map(x=>Number(x.cost/step));
  const costs=[],totals=[],counts=new Uint32Array(levels+1),choices=new Uint8Array(levels+1);
  for(let k=0;k<=levels;k++){
    costs[k]=totals[k]=0n;
    for(let i=0;i<offers.length;i++){
      const prev=k-sizes[i];
      if(prev<0)continue;
      const qty=totals[prev]+offers[i].total;
      if(qty<totals[k])continue;
      const paid=costs[prev]+offers[i].cost,n=counts[prev]+1;
      if(qty===totals[k]&&(paid>costs[k]||(paid===costs[k]&&n>=counts[k])))continue;
      costs[k]=paid;totals[k]=qty;counts[k]=n;choices[k]=i;
    }
  }
  const picks=offers.map(()=>0),cost=costs[levels];
  for(let k=levels;counts[k];k-=sizes[choices[k]])picks[choices[k]]++;
  showPlan(box,maximum+" "+amount(totals[levels])+" "+label(base),offers,{cost,picks},lines);
  box.append(el("small",left+" "+fixed(cap-cost)));
  lines.push([left,fixed(cap-cost)].join("\t"));
}
function showPlan(row,title,items,plan,lines){
  const total=fixed(plan.cost);
  const head=el("div");head.className="bar";
  head.append(el("strong",title),el("b",total));
  const picks=[];
  lines.push("",[title,t[24],t[25]].join("\t"));
  plan.picks.forEach((count,i)=>{
    if(!count)return;
    const x=items[i],name="#"+x.index+" "+x.name;
    picks.push(name+" × "+count);
    lines.push([name,count,fixed(x.cost*BigInt(count))].join("\t"));
  });
  row.append(head,el("div",picks.join("　＋　")));
  lines.push([t[25],total].join("\t"));
}
function showExact(items,goal,plan,lines,box){
  const [title,delta,impossible,limit]=exactText;
  const row=el("div");row.className="exact";box.append(row);
  if(plan&&plan.total===goal){
    row.textContent=title;lines.push(title);return;
  }
  const exact=basket(items,goal,true);
  if(!exact){
    row.textContent=exact===false?impossible:limit;
    lines.push(row.textContent);return;
  }
  showPlan(row,title,items,exact,lines);
  if(plan){
    const premium=fixed(exact.cost-plan.cost);
    row.append(el("small",delta+" "+premium));
    lines.push([delta,premium].join("\t"));
  }
}
function showBasket(items,goal,base,cheapest,lines,cap){
  const box=$("#basket");
  box.replaceChildren();box.hidden=!goal;
  if(!goal)return;
  const plan=basket(items,goal);
  if(!plan){box.textContent=m[2];lines.push("",m[2]);showExact(items,goal,plan,lines,box);return}
  const savings=fixed(cheapest.spend-plan.cost),extra=amount(plan.total-goal)+" "+label(base);
  if(cap!==null&&plan.cost>cap){
    const gap=({zh:"買足還差",ja:"不足金額",ko:"부족 금액"})[lang]||"Budget shortfall";
    const value=fixed(plan.cost-cap);
    $("#affordable").append(el("strong",gap+" "+value));
    lines.push([gap,value].join("\t"));
  }
  showPlan(box,m[0],items,plan,lines);
  box.append(el("small",m[1]+" "+savings+"　·　"+t[26]+" "+extra));
  lines.push([m[1],savings].join("\t"),[t[26],extra].join("\t"));
  showExact(items,goal,plan,lines,box);
}
function refresh(announce=false){
  const rows=[...list.children],base=units[fields(rows[0])[3].value][0],per=["g","ml"].includes(base)?100n:1n;
  $("#base").textContent=label(base);
  $("#results").hidden=$("#fallback").hidden=true;report="";$("#status").textContent="";
  $("#add").disabled=rows.length>=20;
  rows.forEach((r,i)=>{const b=r.lastChild;b.disabled=rows.length<=2;b.setAttribute("aria-label",t[13]+" "+(i+1))});
  document.querySelectorAll("[aria-invalid]").forEach(c=>{c.removeAttribute("aria-invalid");c.removeAttribute("aria-describedby")});
  let focus=[target],goal=0n,cap=null;
  const items=[];
  try{
    if(target.value.trim()){
      goal=decimal(target.value.trim(),3,0);check(goal>0n&&(base!=="pcs"||goal%1000n===0n),0);
    }
    focus=[budget];
    if(budget.value.trim())cap=decimal(budget.value.trim(),2,0);
    for(const row of rows){
      focus=fields(row);
      const item=parse(focus.map(f=>f.value.trim()),base);
      if(goal){item.bundles=(goal+item.total-1n)/item.total;item.spend=item.cost*item.bundles}
      item.index=items.length+1;items.push(item);
    }
  }catch(e){
    if(e.index===undefined)throw e;
    const field=focus[e.index];
    if(announce||field.value.trim()){
      $("#status").textContent=(field===target?t[15]:field===budget?capLabel:field.closest("label").querySelector("span").textContent)+" · "+e.reason;
      field.setAttribute("aria-invalid","true");field.setAttribute("aria-describedby","status");
    }
    return;
  }
  items.sort((a,b)=>Math.sign(Number(a.cost*b.total-b.cost*a.total)));
  const first=items[0],last=items.at(-1),best=x=>x.cost*first.total===first.cost*x.total;
  const cheapest=goal&&items.reduce((a,b)=>a.spend<b.spend?a:b);
  const summary=$("#summary");summary.replaceChildren(t[19]+" ",el("b",items.filter(best).map(x=>x.name).join(" / ")));
  if(goal)summary.append("　"+m[3]+" ",el("b",items.filter(x=>x.spend===cheapest.spend).map(x=>x.name).join(" / ")));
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
  showBudget(items,cap,base,lines);
  showBasket(items,goal,base,cheapest,lines,cap);
  report=lines.join("\n");$("#results").hidden=false;
}
function replace(items,goal=""){
  list.replaceChildren();items.forEach(add);target.value=goal;budget.value="";$("#import").open=false;
  $("#paste").value=$("#importError").textContent="";refresh();
}
const blank=u=>["","","",u,"1","0","0"];
$("#reset").onclick=()=>replace([blank("g"),blank("g")]);
$("#example").onclick=()=>replace([[t[33],"55","500","g","1","0","0"],[t[34],"140","1.5","kg","1","10","0"]],"900");
$("#add").onclick=()=>{add(blank(fields(list.lastChild)[3].value));refresh();fields(list.lastChild)[0].focus()};
$("#apply").onclick=()=>{
  const rows=$("#paste").value.replace(/\n$/,"").split("\n").map(line=>line.split("\t").map(s=>s.trim()));
  try{
    check(rows.length>=2&&rows.length<=20,0);
    for(const r of rows){
      check(r.length>=4&&r.length<=8,0);r[3]=r[3].toLowerCase();r[4]||="1";r[5]||="0";r[6]||="0";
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
for(const box of [list,target,budget]){
  box.addEventListener("input",()=>refresh());
  box.addEventListener("change",()=>refresh(true));
}
$("#reset").click();
})();
