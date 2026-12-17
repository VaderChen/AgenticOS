"use strict";
(()=>{
const labels={
 zh:"百分比試算|範例|清除|占比|增減幅|增減試算|反推原值|部分數量|總數|原值|新值|增減率 (%)|調整後數值|小數位數|複製結果|已複製|請選取結果複製|請輸入兩個數值|最多 12 位整數、4 位小數|數值不可為負|總數須大於零|原值須大於零|增減率不可低於 −100%|反推時增減率須大於 −100%|折扣請輸入負數。八折請填 −20，加價一成請填 10。|占總數的比例|相對於原值的變化",
 en:"Percentage Calculator|Example|Clear|Share|Change|Adjust|Reverse|Part|Total|Original|New value|Change (%)|Adjusted value|Decimal places|Copy result|Copied|Select the result to copy|Enter both values|Up to 12 integer and 4 decimal digits|Use a nonnegative value|Total must be positive|Original must be positive|Rate must be at least −100%|Rate must exceed −100% to reverse|For 20% off enter −20. For a 10% increase enter 10.|Percentage of total|Change relative to original",
 ja:"割合計算|例|クリア|割合|増減率|増減後|元の値を計算|部分|合計|元の値|新しい値|増減率 (%)|変更後の値|小数桁数|結果をコピー|コピーしました|結果を選択してコピー|両方の値を入力してください|整数12桁、小数4桁まで|負の値は使えません|合計は正の数にしてください|元の値は正の数にしてください|増減率は −100% 以上です|逆算には −100% より大きい値が必要です|2割引は −20、1割増しは 10 を入力します。|合計に対する割合|元の値に対する変化",
 ko:"백분율 계산|예시|지우기|비율|증감률|조정|원래 값 계산|부분|전체|원래 값|새 값|증감률 (%)|조정된 값|소수 자릿수|결과 복사|복사됨|결과를 선택하여 복사하세요|두 값을 입력하세요|정수 12자리, 소수 4자리까지|음수는 사용할 수 없습니다|전체는 양수여야 합니다|원래 값은 양수여야 합니다|증감률은 −100% 이상이어야 합니다|역산하려면 −100%보다 커야 합니다|20% 할인은 −20, 10% 인상은 10을 입력하세요.|전체 대비 비율|원래 값 대비 변화"
};
const lang=navigator.language.split("-")[0],t=(labels[lang]||labels.en).split("|");
const $=id=>document.getElementById(id);
document.documentElement.lang=lang==="zh"?"zh-Hant":labels[lang]?lang:"en";
document.title=document.querySelector("h1").textContent=t[0];
const modes=["share","change","adjust","reverse"], examples=[["42","120"],["80","100"],["1200","-20"],["960","-20"]];
const drafts=modes.map(()=>["",""]);
let mode=0,revision=0;
for(const [id,n] of Object.entries({example:1,clear:2,precision:13,copy:14}))$(id).textContent=t[n];
function decimal(s){
 if(!/^-?[0-9]{1,12}(?:\.[0-9]{1,4})?$/.test(s))throw 18;
 const [whole,frac=""]=s.split(".");
 return BigInt(whole)*10000n+BigInt(frac.padEnd(4,"0"))*(s.startsWith("-")?-1n:1n);
}
function render(){
 revision++;
 $("notice").textContent="";
 const a=$("a").value.trim(),b=$("b").value.trim(),d=Number($("digits").value);
 drafts[mode]=[a,b];
 const formula=$("formula");
 try{
  if(!a||!b)throw 17;
  const x=decimal(a),y=decimal(b),full=1000000n;
  if(x<0n||(mode===1&&y<0n))throw 19;
  if(mode===0&&y<=0n)throw 20;
  if(mode===1&&!x)throw 21;
  if(mode===2&&y < -full)throw 22;
  if(mode===3&&y <= -full)throw 23;
  const [n,den,expr]=[
   [x*100n,y,a+" ÷ "+b+" × 100%"],
   [(y-x)*100n,x,"("+b+" − "+a+") ÷ "+a+" × 100%"],
   [x*(full+y),10000n*full,a+" × (1 + "+b+"%)"],
   [x*100n,full+y,a+" ÷ (1 + "+b+"%)"]
  ][mode];
  const units=((n<0n?-n:n)*10n**BigInt(d)+den/2n)/den;
  const v=String(units).padStart(d+1,"0");
  $("answer").textContent=(n<0n&&units?"-":"")+(d?v.slice(0,-d)+"."+v.slice(-d):v)+(mode<2?"%":"");
  formula.className="";
  formula.textContent=expr.replace("+ -","− ");
  $("copy").disabled=false;
 }catch(err){
  if(!Number.isInteger(err))throw err;
  formula.className=err===17?"":"error";
  formula.textContent=t[err];
  $("answer").textContent="—";
  $("copy").disabled=true;
 }
}
function fill(values){
 [$("a").value,$("b").value]=values;
 render();
}
function select(i){
 mode=i;
 modes.forEach((id,k)=>$(id).setAttribute("aria-pressed",String(k===i)));
 const [l,r,res]=[[7,8,25],[9,10,26],[9,11,12],[12,11,9]][i];
 $("left").textContent=t[l];$("right").textContent=t[r];$("result").textContent=t[res];
 $("tip").textContent=i>=2?t[24]:"";
 $("a").placeholder=examples[i][0];$("b").placeholder=examples[i][1];
 fill(drafts[i]);
}
modes.forEach((id,i)=>{$(id).textContent=t[3+i];$(id).onclick=()=>select(i)});
$("a").oninput=$("b").oninput=$("digits").onchange=render;
$("clear").onclick=()=>{fill(["",""]);$("a").focus()};
$("example").onclick=()=>fill(examples[mode]);
$("copy").onclick=async()=>{
 const version=revision;
 try{await navigator.clipboard.writeText($("answer").textContent);if(version===revision)$("notice").textContent=t[15]}
 catch{if(version===revision)$("notice").textContent=t[16]}
};
select(0);
})();
