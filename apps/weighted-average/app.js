"use strict";
(() => {
const words = {
zh:"加權平均|範例|重設|目前平均|總分範圍|目標分數|評分項目|權重可填比例或學分，無須加總為 100。分數留空表示待評，零分會計入。|＋ 新增項目|複製表格|貼上試算表|依序貼上名稱、權重、分數，以 Tab 分隔，也可貼上複製的完整表格。|取代清單|項目名稱|權重|分數|貢獻分數|移除|已評|權重總計|已完成權重|輸入目標可試算所需平均|已確保達標|無法達標|待評項目平均至少|請填寫名稱、有效權重（0.01–10000）及分數（0–100），最多兩位小數。|請檢查格式與數值，限 1 至 100 列。|已複製|請手動複製表格|項目|作業|期中考|期末考|預估總分|輸入待評項目的加權平均，以逗號分隔，最多 10 組。|待評平均|預估總分|達標|未達標|請輸入 0 至 100 的分數，最多兩位小數及 10 組。|全部項目已評分。",
en:"Weighted Average|Example|Reset|Current average|Final range|Target|Assessment|Use credits or ratios. Weights need not total 100. Leave pending scores blank. Zero counts.|＋ Add item|Copy table|Paste spreadsheet|Paste tab-separated names, weights and scores or paste a copied table including headers.|Replace list|Name|Weight|Score|Points|Remove|Graded|Total weight|Weight graded|Enter a target to plan ahead|Target secured|Target out of reach|Minimum pending average|Enter names, weights (0.01–10000) and scores (0–100) with at most two decimals.|Check values and format. Use 1–100 rows.|Copied|Copy the table manually|Item|Assignments|Midterm|Final|Grade scenarios|Enter up to 10 pending averages, separated by commas.|Pending average|Final grade|Met|Below target|Use up to 10 scores from 0 to 100 with at most two decimals.|All items graded.",
ja:"加重平均|例|リセット|現在の平均|最終得点の範囲|目標点|評価項目|比率や単位数を入力できます。未評価は空欄にします。0 点は集計に含みます。|＋ 項目を追加|表をコピー|表を貼り付け|コピーした表全体、または名前・重み・得点をタブ区切りで貼り付けます。|一覧を置換|名前|重み|得点|寄与点|削除|評価済み|重み合計|評価済みの割合|目標点を入力してください|目標達成確定|目標に届きません|残りの必要平均点|名前、重み（0.01–10000）、得点（0–100）を小数第2位までで入力してください。|形式と値を確認してください。1～100 行です。|コピーしました|手動でコピーしてください|項目|課題|中間試験|期末試験|成績予測|未評価の加重平均をカンマ区切りで最大10件入力します。|未評価平均|予測点|達成|未達|0〜100の点数を小数第2位まで、最大10件入力してください。|すべて評価済みです。",
ko:"가중 평균|예시|초기화|현재 평균|최종 점수 범위|목표 점수|평가 항목|비율이나 학점을 사용하세요. 미평가는 비워 두세요. 0점은 계산에 포함됩니다.|＋ 항목 추가|표 복사|스프레드시트 붙여넣기|복사한 표 전체 또는 이름, 가중치, 점수를 탭으로 구분하세요.|목록 바꾸기|이름|가중치|점수|기여 점수|삭제|평가 완료|총 가중치|평가 비율|목표 점수를 입력하세요|목표 달성 확정|목표 달성 불가|남은 최소 평균|이름, 가중치(0.01–10000), 점수(0–100)를 소수 둘째 자리까지 입력하세요.|형식과 값을 확인하세요. 1~100행까지 가능합니다.|복사됨|직접 복사하세요|항목|과제|중간고사|기말고사|예상 성적|미평가 가중 평균을 쉼표로 구분해 최대 10개 입력하세요.|미평가 평균|예상 점수|달성|미달|0~100점 사이의 점수를 소수점 둘째 자리까지 최대 10개 입력하세요.|모두 평가되었습니다."
};
const lang=navigator.language.split("-")[0], t=(words[lang]||words.en).split("|");
const $=id=>document.getElementById(id), rows=$("rows");
document.documentElement.lang=words[lang]?navigator.language:"en";
document.title=t[0];
$("overview").textContent=({zh:"評分總覽",ja:"成績概要",ko:"성적 개요"})[lang]||"Grade overview";
document.querySelectorAll("[data-t]").forEach(el=>el.textContent=t[el.dataset.t]);
$("fallback").setAttribute("aria-label",t[28]);
let serial=0, version=0;
function number(s,max=10000){
  if (!/^[0-9]+(?:\.[0-9]{1,2})?$/.test(s.trim())) return NaN;
  const n=Math.round(Number(s)*100);
  return n<=max?n:NaN;
}
const fixed=n=>(n/100).toFixed(2);
const ratio=(sum,weight)=>fixed(Math.floor((sum+Math.floor(weight/2))/weight));
function parse([name,w,s=""]){
  const weight=number(w,1000000), score=s.trim()?number(s):null;
  const valid=[!!name.trim()&&!/[\x00-\x1f\x7f-\x9f]/.test(name),weight>0,!Number.isNaN(score)];
  return {weight,score,valid};
}
function add(item){
  const row=document.createElement("div");
  row.className="row";
  const id=++serial;
  for(let i=0;i<3;i++){
    const field=document.createElement("div"), input=document.createElement("input"), label=document.createElement("label");
    input.id=label.htmlFor="field-"+id+"-"+i;
    label.textContent=t[13+i];
    input.value=item[i]??"";
    if(i) input.inputMode="decimal";
    if(i===2) input.placeholder="—";
    field.append(label,input); row.append(field);
  }
  const points=document.createElement("div"), caption=document.createElement("span"), remove=document.createElement("button");
  points.className="points"; caption.className="muted"; caption.textContent=t[16];
  points.append(caption,document.createElement("b"));
  remove.className="remove"; remove.textContent="×";
  remove.onclick=()=>{
    const next=row.nextElementSibling||row.previousElementSibling;
    row.remove(); update(); next?.querySelector("input").focus();
  };
  row.append(points,remove); rows.append(row);
}
function load(items,target="",estimates=""){
  $("estimates").value=estimates;
  rows.replaceChildren();
  items.forEach(add); $("target").value=target; update();
}
function update(){
  version++; $("notice").textContent=""; $("fallback").hidden=true;
  const goal=$("target").value.trim(), target=goal?number(goal):null;
  let invalid=Number.isNaN(target);
  $("target").setAttribute("aria-invalid",String(invalid));
  let total=0,done=0,sum=0,count=0;
  const entries=Array.from(rows.children,(row,i)=>{
    const inputs=Array.from(row.querySelectorAll("input")), data=parse(inputs.map(el=>el.value));
    inputs.forEach((el,k)=>el.setAttribute("aria-invalid",String(!data.valid[k])));
    invalid ||= data.valid.includes(false);
    row.querySelector("button").disabled=rows.children.length===1;
    row.querySelector("button").setAttribute("aria-label",t[17]+" "+(i+1));
    total+=data.weight;
    if(data.score!==null){done+=data.weight;sum+=data.weight*data.score;count++;}
    return {...data,row};
  });
  $("add").disabled=entries.length>=100;
  $("copy").disabled=invalid;
  $("error").textContent=invalid?t[25]:"";
  $("total").textContent=invalid?"":t[19]+" "+fixed(total);
  $("average").textContent=invalid||!done?"—":ratio(sum,done);
  $("count").textContent=invalid?"":t[18]+" "+count+" / "+entries.length;
  const pending=total-done, upper=sum+pending*10000;
  $("range").textContent=invalid?"—":ratio(sum,total)+" – "+ratio(upper,total);
  $("progress").style.width=(invalid?0:100*done/total)+"%";
  $("completed").textContent=invalid?"":t[20]+" "+ratio(done*10000,total)+"%";
  renderPlan(invalid,pending,target,total,sum);
  const gap=target*total-sum;
  $("required").textContent=invalid?"—":target===null?t[21]:gap<=0?t[22]:upper<target*total?t[23]:t[24]+" "+fixed(Math.ceil(gap/pending));
  for(const {row,weight,score} of entries) row.querySelector("b").textContent=invalid||score===null?"—":ratio(weight*score,total);
}
function renderPlan(invalid,pending,target,total,sum){
  const area=$("projections"), field=$("estimates"), raw=field.value.trim();
  area.replaceChildren();
  const scores=raw?raw.split(/[,，、]/).map(v=>number(v)):[];
  const bad=scores.length>10||scores.some(Number.isNaN);
  field.disabled=!invalid&&!pending;
  field.setAttribute("aria-invalid",String(!field.disabled&&bad));
  $("planError").textContent=invalid?t[25]:!pending?t[40]:bad?t[39]:"";
  if(invalid||!pending||bad)return;
  for(const score of scores){
    const value=sum+pending*score;
    const card=document.createElement("div"), label=document.createElement("small"), result=document.createElement("b");
    label.textContent=t[35]+" "+fixed(score);
    result.textContent=t[36]+" "+ratio(value,total);
    card.append(label,result);
    if(target!==null)card.append(value>=target*total?t[37]:t[38]);
    area.append(card);
  }
}
$("estimates").oninput=update;
rows.oninput=update; $("target").oninput=update;
$("example").onclick=()=>load([[t[30],"20","90"],[t[31],"30","76"],[t[32],"50",""]],"80","60, 75, 90");
$("reset").onclick=()=>load([[t[29]+" 1","1",""],[t[29]+" 2","1",""]]);
$("add").onclick=()=>{add([t[29]+" "+(rows.children.length+1),"1",""]);update();rows.lastChild.querySelector("input").select();};
$("replace").onclick=()=>{
  const data=$("tsv").value.replace(/^\uFEFF/,"").split(/\r?\n/).filter(row=>row.trim()).map(row=>row.split("\t"));
  const header=data[0]?.join("\t");
  if(data.length && Object.values(words).some(s=>[3,4].some(n=>s.split("|").slice(13,13+n).join("\t")===header))){
    const columns=data.shift().length;
    if(columns===4)for(const row of data)if(row.length===4)row.pop();
  }
  if(!data.length||data.length>100||data.some(row=>row.length<2||row.length>3||parse(row).valid.includes(false))){
    $("importError").textContent=t[26];return;
  }
  $("importError").textContent=""; $("import").open=false; load(data,$("target").value,$("estimates").value);
  rows.querySelector("input").focus();
};
$("copy").onclick=async()=>{
  const lines=[t.slice(13,17)];
  for(const row of rows.children){
    const values=Array.from(row.querySelectorAll("input"),input=>input.value.trim());
    if(/^[=+@-]/.test(values[0])) values[0]="'"+values[0];
    lines.push([...values,row.querySelector("b").textContent]);
  }
  const body=lines.map(line=>line.join("\t")).join("\n"), rev=version;
  try{await navigator.clipboard.writeText(body);if(rev===version)$("notice").textContent=t[27];}
  catch{if(rev!==version)return;$("notice").textContent=t[28];$("fallback").hidden=false;$("fallback").value=body;$("fallback").select();}
};
$("reset").click();
})();
