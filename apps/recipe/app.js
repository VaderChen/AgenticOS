"use strict";
(()=>{
const $=id=>document.getElementById(id);
const locales={
 zh:"食譜份量換算|清空|原份數|目標份數|倍率|食材|名稱|原用量|單位|換算用量|移除食材|＋ 新增食材|用量可填 0.5、1/2 或 1 1/2。留空表示適量。|從試算表貼上|每行依序貼上名稱、用量、單位，以 Tab 分隔。|加入清單|複製換算表|份數請填 1 至 999 的整數。|請檢查食材名稱、用量和單位。|請確認欄位與列數，最多 100 項。|適量|已複製|請手動複製下方表格。|交換份數|麵粉|杯|牛奶|雞蛋|顆|鹽",
 en:"Recipe Scaler|Clear|Original servings|Desired servings|Factor|Ingredients|Name|Amount|Unit|Scaled|Remove ingredient|+ Add ingredient|Enter 0.5, 1/2 or 1 1/2. Leave blank for ingredients added to taste.|Paste from spreadsheet|One per line, tab-separated name, amount and unit.|Append|Copy table|Use whole servings from 1 to 999.|Check the names, amounts and units.|Check columns and limit to 100 ingredients.|To taste|Copied|Copy the table below manually.|Swap servings|Flour|cups|Milk|Eggs|pcs|Salt",
 ja:"レシピの分量調整|クリア|元の人数|変更後の人数|倍率|材料|名前|元の量|単位|変更後|材料を削除|＋ 材料を追加|0.5、1/2、1 1/2 の形式で入力。空欄は適量です。|表から貼り付け|名前、量、単位をタブで区切り、1 行に 1 件入力。|追加|表をコピー|人数は 1～999 の整数です。|材料名、量、単位を確認してください。|列と行数を確認してください。上限は 100 件です。|適量|コピーしました|下の表を手動でコピーしてください。|人数を入れ替え|小麦粉|カップ|牛乳|卵|個|塩",
 ko:"레시피 분량 조절|지우기|기존 인분|목표 인분|배율|재료|이름|기존 양|단위|변경된 양|재료 삭제|＋ 재료 추가|0.5, 1/2 또는 1 1/2로 입력하세요. 빈칸은 적당량입니다.|스프레드시트에서 붙여넣기|각 줄에 이름, 양, 단위를 탭으로 구분하세요.|추가|표 복사|1~999 사이의 정수를 입력하세요.|재료명, 양, 단위를 확인하세요.|열과 행을 확인하세요. 최대 100개입니다.|적당량|복사됨|아래 표를 직접 복사하세요.|인분 바꾸기|밀가루|컵|우유|달걀|개|소금"
};
const lang=navigator.language.split("-")[0],t=(locales[lang]||locales.en).split("|");
document.documentElement.lang=lang==="zh"?"zh-TW":locales[lang]?lang:"en";
document.title=document.querySelector("h1").textContent=t[0];
document.querySelector("h2").textContent=t[5];
document.querySelector("summary").textContent=t[13];
for(const [key,i] of Object.entries({clear:1,original:2,desired:3,ratio:4,add:11,guide:12,append:15,copy:16}))$(key).textContent=t[i];
$("swap").title=t[23];$("swap").setAttribute("aria-label",t[23]);
$("paste").placeholder=t[14];$("paste").setAttribute("aria-label",t[13]);
$("fallback").setAttribute("aria-label",t[16]);
const rows=$("rows"), from=$("from"), to=$("to");
const [title,stockLabel,buyLabel,guide,maximum,shoppingTitle,stockError]=({
 zh:"庫存與採買|現有量|需採買|現有量使用原單位，留空視為 0。適量食材不計入。貼上時第四欄可填現有量。|最多可做 {n} 份|複製採買清單|請檢查現有量，適量食材請留空。",
 en:"Pantry & shopping|In stock|To buy|Use the same unit. Blank stock means zero. Ingredients added to taste are excluded. Paste stock in column 4.|Up to {n} servings|Copy shopping list|Check stock. Leave it blank for ingredients added to taste.",
 ja:"在庫と買い物|在庫量|購入量|在庫は同じ単位で入力。空欄は 0、適量は対象外です。貼り付け時は 4 列目が在庫量です。|最大 {n} 人分|買い物リストをコピー|在庫量を確認してください。適量の場合は空欄にします。",
 ko:"재고 및 구매|보유량|구매량|같은 단위로 입력하세요. 빈칸은 0이며 적당량은 제외합니다. 네 번째 열에 재고를 붙여넣을 수 있습니다.|최대 {n}인분|구매 목록 복사|보유량을 확인하세요. 적당량이면 비워 두세요."
})[locales[lang]?lang:"en"].split("|");
$("stockTitle").textContent=title;
const [packLabel,countLabel,packGuide,packError]=({
 zh:"每包用量|採買包數|每包用量可留白，或貼在第五欄。包數按缺額進位。|每包用量須為正數，適量食材請留空。",
 en:"Pack size|Packs to buy|Optional pack size goes in column 5. Packs round up to cover the shortfall.|Use a positive pack size. Leave blank for items added to taste.",
 ja:"1袋の量|購入袋数|1袋の量は任意です。5列目に入力すると不足分を袋単位で切り上げます。|1袋の量は正の数です。適量の場合は空欄にします。",
 ko:"한 봉지 용량|구매 봉지 수|다섯 번째 열에 한 봉지 용량을 입력하면 부족량을 봉지 단위로 올림합니다.|한 봉지 용량은 양수로 입력하세요. 적당량은 비워 두세요."
})[locales[lang]?lang:"en"].split("|");
const [priceLabel,costLabel,priceGuide,priceError,totalLabel,partialLabel]=({
 zh:"每包價格|採買金額|第六欄可填每包價格，請使用同一幣別。|請填每包用量與非負單價，整數最多 9 位、小數最多 2 位。|採買總額 {sum}|已計價小計 {sum}，尚有 {n} 項未計價",
 en:"Price per pack|Cost|Optional pack price goes in column 6. Use one currency.|Enter a pack size and a nonnegative price with up to 9 digits and 2 decimal places.|Shopping total {sum}|Subtotal {sum} · Missing prices: {n}",
 ja:"1袋の価格|購入金額|6列目に1袋の価格を同じ通貨で入力できます。|1袋の量と0以上の価格を入力してください。整数9桁、小数2桁までです。|購入合計 {sum}|小計 {sum}・価格未入力 {n} 件",
 ko:"봉지당 가격|구매 금액|여섯 번째 열에 봉지당 가격을 같은 통화로 입력하세요.|봉지 용량과 0 이상의 가격을 입력하세요. 정수 9자리, 소수 2자리까지 가능합니다.|구매 합계 {sum}|소계 {sum} · 가격 미입력 {n}개"
})[locales[lang]?lang:"en"].split("|");
$("stockGuide").textContent=guide+" "+packGuide+" "+priceGuide;
const money=cents=>cents/100n+"."+String(cents%100n).padStart(2,"0");
$("shopping").textContent=shoppingTitle;
let version=0;
function parse(text,zero=false){
  if(!text)return [];
  let m=text.match(/^([0-9]{1,6})(?:\.([0-9]{1,3}))?$/);
  if(m){
    const d=10**(m[2]?.length||0),n=Number(m[1])*d+Number(m[2]||0);
    return n||zero?[n,d]:null;
  }
  m=text.match(/^([0-9]{1,6})\/([0-9]{1,3})$/);
  if(m && (zero||+m[1]) && +m[2])return [+m[1],+m[2]];
  m=text.match(/^([0-9]{1,6}) ([0-9]{1,3})\/([0-9]{1,3})$/);
  if(!m || +m[2]>=+m[3])return null;
  const n=+m[1]*+m[3]+ +m[2];
  return n||zero?[n,+m[3]]:null;
}
function fraction(n,d){
  let a=n,b=d;
  while(b)[a,b]=[b,a%b];
  n/=a;d/=a;
  return d===1?String(n):(n>=d?Math.floor(n/d)+" ":"")+n%d+"/"+d;
}
function valid([name,amount,unit,stock,pack,price],inventory){
  const label=(s,max)=>[...s].length<=max&&!/[\x00-\x1f\x7f-\x9f]/.test(s);
  return [!!name&&label(name,80),!!parse(amount),label(unit,24),!inventory||!stock||!!(amount&&parse(stock,true)),!inventory||!pack||!!(amount&&parse(pack)),
    !inventory||!price||!!(pack&&/^\d{1,9}(?:\.\d{1,2})?$/.test(price))];
}
const inputs=row=>[...row.querySelectorAll("input")];
const values=row=>inputs(row).map(el=>el.value.trim());
function refresh(){
  version++;$("notice").textContent="";$("fallback").hidden=true;$("fallback").value="";
  const ok=from.checkValidity()&&to.checkValidity();
  $("factor").textContent=ok?"× "+fraction(+to.value,+from.value):"—";
  const inventory=$("stock").checked;
  rows.classList.toggle("stock",inventory);
  $("shopping").hidden=$("stockGuide").hidden=!inventory;
  let subtotal=0n,unpriced=0,priced=false;
  let error=ok?"":t[17],capacity=Infinity,short=false;
  for(const row of rows.children){
    const data=values(row),flags=valid(data,inventory);
    inputs(row).forEach((el,i)=>el.setAttribute("aria-invalid",String(!flags[i])));
    if(flags.includes(false))error ||= !flags[4]?packError:!flags[5]?priceError:flags[3]?t[18]:stockError;
    const pair=parse(data[1]);
    row.querySelector("output").textContent=!ok||!pair?"—":pair.length?fraction(pair[0]*to.value,pair[1]*from.value):t[20];
    const buy=row.querySelector(".buy");
    const packs=row.querySelector(".packs");
    row.classList.toggle("priced",!!(data[4]||data[5]));
    const cost=row.querySelector(".cost");
    cost.textContent=packs.textContent=buy.textContent="—";
    if(inventory&&ok&&pair?.length&&flags[3]){
      const [a,b]=parse(data[3]||"0",true);
      const available=a*pair[1]*from.value,perServing=pair[0]*b;
      capacity=Math.min(capacity,Math.floor(available/perServing));
      const deficit=Math.max(0,perServing*to.value-available);
      buy.textContent=fraction(deficit,pair[1]*from.value*b);
      buy.dataset.enough=String(!deficit);
      if(flags[4]&&data[4]){
        const [p,q]=parse(data[4]);
        const top=BigInt(deficit)*BigInt(q),bottom=BigInt(pair[1]*from.value*b)*BigInt(p);
        const count=(top+bottom-1n)/bottom;
        packs.textContent=String(count);
        if(flags[5]&&data[5]){
          const [whole,part=""]=data[5].split(".");
          const cents=count*(BigInt(whole)*100n+BigInt(part.padEnd(2,"0")));
          cost.textContent=money(cents);
          subtotal+=cents;
          priced=true;
        }
      }
      if(deficit>0&&!data[5])unpriced++;
      short ||= deficit>0;
    }
  }
  $("budget").dataset.partial=String(unpriced>0);
  $("budget").textContent=!error&&priced?(unpriced?partialLabel:totalLabel).replace("{sum}",money(subtotal)).replace("{n}",unpriced):"";
  $("capacity").textContent=!error&&Number.isFinite(capacity)?maximum.replace("{n}",capacity):"";
  $("shopping").disabled=!!error||!short;
  $("error").textContent=error;
  $("copy").disabled=!!error||!rows.children.length;
  $("add").disabled=rows.children.length>=100;
  $("count").textContent=rows.children.length+" / 100";
}
function add(data){
  const row=document.createElement("div");row.className="row";
  for(const [i,caption] of [...t.slice(6,10),stockLabel,buyLabel,packLabel,countLabel,priceLabel,costLabel].entries()){
    const output=i===3||i===5||i===7||i===9;
    const label=document.createElement(output?"div":"label"),span=document.createElement("span");
    const field=document.createElement(output?"output":"input");
    span.textContent=caption;
    if(i>=4)label.className=i>=8?"pricing":"pantry";
    if(i===8)field.inputMode="decimal";
    if(i===9)field.className="cost";
    if(i===5)field.className="buy";
    if(i===7)field.className="packs";
    if(!output)field.value=data[i>=4?i/2+1:i]||"";
    label.append(span,field);row.append(label);
  }
  const remove=document.createElement("button");
  remove.textContent="×";remove.title=t[10];remove.setAttribute("aria-label",t[10]);
  remove.onclick=()=>{row.remove();refresh()};
  row.append(remove);rows.append(row);
}
$("clear").onclick=()=>{rows.replaceChildren();$("paste").value="";refresh()};
$("add").onclick=()=>{add(["","",""]);refresh();inputs(rows.lastElementChild)[0].focus()};
$("swap").onclick=()=>{[from.value,to.value]=[to.value,from.value];refresh()};
for(const el of [from,to,rows,$("stock")])el.oninput=refresh;
$("append").onclick=()=>{
  const lines=$("paste").value.replace(/\n+$/,"").split("\n").map(s=>s.split("\t").map(c=>c.trim()));
  const items=lines.map(([a,b="",c="",d="",e="",f=""])=>[a,b,c,d,e,f]);
  const inventory=$("stock").checked;
  if(lines.length+rows.children.length>100 || lines.some(r=>r.length>(inventory?6:3)) || items.some(i=>valid(i,inventory).includes(false))){
    $("error").textContent=t[19];return;
  }
  items.forEach(add);$("paste").value="";document.querySelector("details").open=false;refresh();
};
$("copy").onclick=()=>copy(false);
$("shopping").onclick=()=>copy(true);
async function copy(shopping){
  const safe=s=>/^[=+@-]/.test(s)?"'"+s:s;
  const inventory=$("stock").checked;
  const lines=[shopping?[t[6],buyLabel,t[8]]:t.slice(6,10)];
  if(inventory&&!shopping)lines[0].push(stockLabel,buyLabel);
  const packaged=inventory&&[...rows.children].some(row=>values(row)[4]);
  if(packaged)lines[0].push(packLabel,countLabel);
  const priced=inventory&&[...rows.children].some(row=>values(row)[5]);
  if(priced)lines[0].push(priceLabel,costLabel);
  for(const row of rows.children){
    const [name,amount,unit,stock,pack,price]=values(row).map(safe),buy=row.querySelector(".buy").textContent;
    const extra=packaged?[pack,pack?row.querySelector(".packs").textContent:""]:[];
    if(priced)extra.push(price,price?row.querySelector(".cost").textContent:"");
    if(shopping){
      if(buy!=="0"&&buy!=="—")lines.push([name,buy,unit,...extra]);
    }else{
      const line=[name,amount,unit,row.querySelector("output").textContent];
      if(inventory)line.push(stock,buy,...extra);
      lines.push(line);
    }
  }
  const text=lines.map(line=>line.join("\t")).join("\n"),v=version;
  try{await navigator.clipboard.writeText(text);if(v===version)$("notice").textContent=t[21]}
  catch{if(v===version){$("notice").textContent=t[22];$("fallback").hidden=false;$("fallback").value=text;$("fallback").select()}}
};
[[t[24],"1 1/2",t[25]],[t[26],"3/4",t[25]],[t[27],"2",t[28]],[t[29],"",""]].forEach(add);
refresh();
})();
