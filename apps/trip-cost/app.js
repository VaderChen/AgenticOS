"use strict";
(()=>{
const $=s=>document.querySelector(s),lang=navigator.language.split("-")[0];
const t=({
 zh:"行車費用|範例|重設|行程|來回|單程公里|人數（含駕駛）|全程過路費|全程停車費|車輛|比較另一台車|耗用單位|油耗|電耗|每公升單價|每度電價|全程費用|能源用量|能源費用|過路費與停車費|每公里費用|每人分攤|人|省下|費用相同|複製明細|已複製|請手動複製明細|請填入里程、耗用率與單價。|請檢查標示欄位。人數 1–99，費用最多兩位小數，其他最多三位。",
 en:"Trip cost|Example|Reset|Trip|Round trip|One way (km)|People incl. driver|Total tolls|Total parking|Vehicle|Compare vehicles|Efficiency unit|Fuel efficiency|Consumption|Price per litre|Price per kWh|Trip total|Energy used|Energy cost|Tolls and parking|Cost per km|Per person|people|saves|Same cost|Copy breakdown|Copied|Copy manually below|Enter distance, efficiency and unit price.|Check highlighted fields. Use 1–99 people, two decimals for fees and three for other values.",
 ja:"ドライブ費用|入力例|リセット|行程|往復|片道距離 (km)|人数（運転者含む）|通行料合計|駐車料合計|車両|別の車と比較|単位|燃費|電費|1 L あたり|1 kWh あたり|総費用|使用量|エネルギー費|通行料と駐車料|1 km あたり|1 人あたり|人|節約額|同額|明細をコピー|コピーしました|下の明細をコピーしてください|距離、燃費または電費、単価を入力してください。|人数は 1～99、料金は小数 2 桁、その他は小数 3 桁までです。",
 ko:"주행 비용|예시|초기화|경로|왕복|편도 거리 (km)|인원 (운전자 포함)|총 통행료|총 주차비|차량|차량 비교|단위|연비|전비|리터당 가격|kWh당 가격|총 비용|에너지 사용량|에너지 비용|통행료 및 주차비|km당 비용|인당 분담액|명|절약액|동일 비용|내역 복사|복사됨|아래 내역을 직접 복사하세요|거리, 연비 또는 전비와 단가를 입력하세요.|인원 1–99명, 요금은 소수점 2자리, 나머지는 3자리까지 입력하세요."
});
const [title,example,reset,route,round,km,people,tolls,parking,cars,compare,unit,fuel,power,litre,kwh,total,used,energy,fees,per,split,persons,saves,tie,copy,copied,manual,incomplete,invalid]=(t[lang]||t.en).split("|");
document.title=title;document.documentElement.lang=lang==="zh"?"zh-TW":t[lang]?lang:"en";
const second=$("#a").cloneNode(true);second.id="b";second.querySelector("b").textContent="B";$("#a").after(second);
for(const [sel,text] of Object.entries({h1:title,"#example":example,"#reset":reset,"#route":route,"#round + span":round,"#cars":cars,"#compare + span":compare,"#copy":copy}))$(sel).textContent=text;
document.querySelectorAll(".fields span").forEach((s,i)=>s.textContent=[km,people,tolls,parking][i]);
const div=(n,d)=>(n+d/2n)/d;
function fixed(n,p=2){const s=String(n).padStart(p+1,"0");return s.slice(0,-p)+"."+s.slice(-p)}
let report="";
function refresh(){
 let bad=false,missing=false;
 function value(el,p,optional=false){
  const s=el.value.trim();
  const ok=/^[0-9]{1,9}(\.[0-9]+)?$/.test(s)&&(s.split(".")[1]||"").length<=p;
  const n=ok?BigInt(s.split(".")[0]+(s.split(".")[1]||"").padEnd(p,"0")):0n;
  const err=!!s&&(!ok||(!optional&&!n)||(!p&&n>99n));
  el.setAttribute("aria-invalid",String(err));
  bad ||= err;missing ||= !optional&&!s;
  return n;
 }
 const distance=value($("#km"),3)*($("#round").checked?2n:1n),count=value($("#people"),0);
 const extra=value($("#tolls"),2,true)+value($("#parking"),2,true);
 second.hidden=!$("#compare").checked;
 const quotes=Array.from(document.querySelectorAll(".car:not([hidden])"),box=>{
  const mode=box.querySelector("select").value,ev=mode==="kwh_per_100km";
  box.querySelectorAll("span").forEach((s,i)=>s.textContent=[unit,ev?power:fuel,ev?kwh:litre][i]);
  const rate=value(box.querySelector(".rate"),3),price=value(box.querySelector(".price"),3,true);
  missing ||= !box.querySelector(".price").value.trim();
  const [n,d]=mode==="km_per_l"?[distance,rate]:[distance*rate,100000000n];
  return {n,d,price,ev};
 });
 $("#results").replaceChildren();$("#status").textContent="";$("#fallback").hidden=true;report="";
 $("#copy").disabled=bad||missing;
 if(bad||missing){$("#summary").textContent=bad?invalid:incomplete;return}
 const totals=quotes.map(({n,d,price,ev},i)=>{
  const cost=div(n*price,d*10n),sum=cost+extra,r=sum%count;
  const shares=[ [r,sum/count+1n],[count-r,sum/count] ].filter(([num])=>num).map(([num,x])=>num+" "+persons+" × "+fixed(x)).join(" · ");
  const card=document.createElement("article");
  const rows=[[["A","B"][i]+" · "+total,fixed(sum)],[used,fixed(div(n*1000n,d),3)+(ev?" kWh":" L")],[energy,fixed(cost)],[fees,fixed(extra)],[per,fixed(div(sum*1000n,distance))],[split,shares]];
  for(const [j,[label,text]] of rows.entries()){
   const row=document.createElement("div"),key=document.createElement("span"),val=document.createElement(j?"b":"strong");
   row.className="row";key.textContent=label;val.textContent=text;row.append(key,val);card.append(row);
   report+=label+"\t"+text+"\n";
  }
  $("#results").append(card);return sum;
 });
 const [a,b]=totals;
 const summary=fixed(distance,3).replace(/\.?0+$/,"")+" km"+(b===undefined?"":" · "+(a===b?tie:(a<b?"A ":"B ")+saves+" "+fixed(a<b?b-a:a-b)));
 $("#summary").textContent=summary; report=summary+"\n"+report.trim();
}
function fill(sample){
 $("#round").checked=$("#compare").checked=sample;
 const values=sample?["150","3","50","20","12","31.5","16","5"]:["","1","","","","","",""];
 document.querySelectorAll("input[inputmode]").forEach((input,i)=>input.value=values[i]);
 $("#a select").selectedIndex=0;$("#b select").selectedIndex=2;refresh();
}
$("#example").onclick=()=>fill(true);$("#reset").onclick=()=>fill(false);
$("#copy").onclick=async()=>{
 const text=report,host=window.webkit?.messageHandlers?.documentEditor;
 if(!text)return;
 try{
  if(host){if(await host.postMessage("clip\n"+text)!=="OK")throw Error()}
  else await navigator.clipboard.writeText(text);
  if(text===report)$("#status").textContent=copied;
 }catch{
  if(text!==report)return;
  const box=$("#fallback");box.hidden=false;box.value=text;box.select();$("#status").textContent=manual;
 }
};
document.addEventListener("input",refresh);document.addEventListener("change",refresh);fill(false);
})();
