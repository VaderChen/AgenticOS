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
let version=0;
function parse(text){
  if(!text)return [];
  let m=text.match(/^([0-9]{1,6})(?:\.([0-9]{1,3}))?$/);
  if(m){
    const d=10**(m[2]?.length||0),n=Number(m[1])*d+Number(m[2]||0);
    return n?[n,d]:null;
  }
  m=text.match(/^([0-9]{1,6})\/([0-9]{1,3})$/);
  if(m && +m[1] && +m[2])return [+m[1],+m[2]];
  m=text.match(/^([0-9]{1,6}) ([0-9]{1,3})\/([0-9]{1,3})$/);
  if(!m || +m[2]>=+m[3])return null;
  const n=+m[1]*+m[3]+ +m[2];
  return n?[n,+m[3]]:null;
}
function fraction(n,d){
  let a=n,b=d;
  while(b)[a,b]=[b,a%b];
  n/=a;d/=a;
  return d===1?String(n):(n>=d?Math.floor(n/d)+" ":"")+n%d+"/"+d;
}
function valid([name,amount,unit]){
  const label=(s,max)=>[...s].length<=max&&!/[\x00-\x1f\x7f-\x9f]/.test(s);
  return [!!name&&label(name,80),!!parse(amount),label(unit,24)];
}
const inputs=row=>[...row.querySelectorAll("input")];
const values=row=>inputs(row).map(el=>el.value.trim());
function refresh(){
  version++;$("notice").textContent="";$("fallback").hidden=true;$("fallback").value="";
  const ok=from.checkValidity()&&to.checkValidity();
  $("factor").textContent=ok?"× "+fraction(+to.value,+from.value):"—";
  let error=ok?"":t[17];
  for(const row of rows.children){
    const data=values(row),flags=valid(data);
    inputs(row).forEach((el,i)=>el.setAttribute("aria-invalid",String(!flags[i])));
    if(flags.includes(false))error ||= t[18];
    const pair=parse(data[1]);
    row.querySelector("output").textContent=!ok||!pair?"—":pair.length?fraction(pair[0]*to.value,pair[1]*from.value):t[20];
  }
  $("error").textContent=error;
  $("copy").disabled=!!error||!rows.children.length;
  $("add").disabled=rows.children.length>=100;
  $("count").textContent=rows.children.length+" / 100";
}
function add(data){
  const row=document.createElement("div");row.className="row";
  for(let i=0;i<4;i++){
    const label=document.createElement(i===3?"div":"label"),span=document.createElement("span");
    const field=document.createElement(i===3?"output":"input");
    span.textContent=t[6+i];
    if(i<3)field.value=data[i];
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
for(const el of [from,to,rows])el.oninput=refresh;
$("append").onclick=()=>{
  const lines=$("paste").value.replace(/\n+$/,"").split("\n").map(s=>s.split("\t").map(c=>c.trim()));
  const items=lines.map(([a,b="",c=""])=>[a,b,c]);
  if(lines.length+rows.children.length>100 || lines.some(r=>r.length>3) || items.some(i=>valid(i).includes(false))){
    $("error").textContent=t[19];return;
  }
  items.forEach(add);$("paste").value="";document.querySelector("details").open=false;refresh();
};
$("copy").onclick=async()=>{
  const safe=s=>/^[=+@-]/.test(s)?"'"+s:s;
  const lines=[t.slice(6,10)];
  for(const row of rows.children)lines.push([...values(row).map(safe),row.querySelector("output").textContent]);
  const text=lines.map(line=>line.join("\t")).join("\n"),v=version;
  try{await navigator.clipboard.writeText(text);if(v===version)$("notice").textContent=t[21]}
  catch{if(v===version){$("notice").textContent=t[22];$("fallback").hidden=false;$("fallback").value=text;$("fallback").select()}}
};
[[t[24],"1 1/2",t[25]],[t[26],"3/4",t[25]],[t[27],"2",t[28]],[t[29],"",""]].forEach(add);
refresh();
})();
