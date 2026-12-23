"use strict";
(() => {
const $ = id => document.getElementById(id);
const host = window.webkit?.messageHandlers?.documentEditor;
const lang = navigator.language.split("-")[0];
const words = {
 zh: [
  "方案評比|採購|模型測試|通勤|匯入|評分指標|＋ 指標|方案資料|＋ 方案|只看合格方案|開始評比|評比結果|複製設定|儲存設定|匯出 TSV",
  "指標|權重|零分值|滿分值|必要門檻|方案|移除|名次|總分|未達標|分數明細|原始值|加權得分",
  "滿分值較小時，數值越低越好。門檻可留空，剛好達標也合格。|貼上不含標題的方案資料（用 Tab 分欄），或貼上完整設定 JSON。|套用並評比|首選方案|並列第一|沒有合格方案|合格|未達標|選取方案查看各項得分。|總分使用未取整的各項貢獻計算，顯示值可能有尾差。|每項均須符合指定門檻。",
  "資料已修改，請重新評比。|正在評比…|請確認名稱唯一、數值格式及必要欄位。|無法讀取，原有資料已保留。|請填寫此欄。|最多 9 位整數、4 位小數，權重須為正。|名稱限 64 位元組，不可重複。|零分值與滿分值必須不同。|複製完成|已儲存|無法寫入|已取消|輸入上限為 64 KiB。|請從系統桌面開啟此工具。|範例",
  "含稅價|交期（天）|保固（月）|松林|海灣|晴川|品質|延遲 ms|記憶體 MiB|模型甲|模型乙|模型丙|分鐘|單程費用|轉乘次數|捷運|公車|火車"
 ],
 en: [
  "Decision Matrix|Purchasing|Model tests|Commute|Import|Criteria|＋ Criterion|Options|＋ Option|Eligible only|Compare|Ranking|Copy setup|Save setup|Export TSV",
  "Criterion|Weight|Zero|Full|Required|Option|Remove|Rank|Score|Missed|Score breakdown|Value|Points",
  "A lower full-score target rewards smaller values. Thresholds are optional and inclusive.|Paste tab-separated options without headers, or a full JSON setup.|Apply and compare|Top choice|Tied for first|No eligible options|Eligible|Excluded|Select an option to see its scores.|Totals use unrounded contributions. Displayed scores may not add up exactly.|All specified thresholds must be met.",
  "Inputs changed. Compare again.|Comparing…|Check unique names, numbers and required fields.|Import failed. Existing inputs were kept.|Complete this field.|Use up to 9 integer and 4 decimal digits. Weights must be positive.|Names must be unique and at most 64 bytes.|Zero and full targets must differ.|Copied|Saved|Could not write|Canceled|Input limit is 64 KiB.|Open this tool from the desktop.|Examples",
  "Total cost|Days|Warranty (mo)|Pine|Harbor|River|Quality|Latency ms|Memory MiB|Model A|Model B|Model C|Minutes|Fare|Transfers|Metro|Bus|Train"
 ],
 ja: [
  "選択肢の比較|調達|モデル評価|通勤|読み込む|評価項目|＋ 項目|候補|＋ 候補|条件を満たす候補のみ|比較する|順位|設定をコピー|設定を保存|TSV 出力",
  "項目|重み|0点の値|満点の値|必須条件|候補|削除|順位|合計点|未達|得点の内訳|実測値|加重点",
  "満点の値が小さければ、低いほど高得点です。必須条件は任意で、境界値を含みます。|見出しなしのタブ区切りの候補、または設定の JSON を貼り付けます。|適用して比較|最優先候補|同率1位|該当する候補なし|合格|未達|候補を選択して内訳を表示します。|合計は丸め前の値を使うため、表示値とずれる場合があります。|指定した全条件を満たす必要があります。",
  "入力が変更されました。再度比較してください。|計算中…|名前の重複、数値、必須項目を確認してください。|読み込めません。元の入力は保持されています。|入力してください。|整数9桁、小数4桁まで。重みは正の数です。|名前は重複せず64バイト以内にしてください。|0点と満点の値を変えてください。|コピーしました|保存しました|書き込めません|キャンセルしました|入力は64 KiB以内です。|デスクトップから開いてください。|サンプル",
  "税込価格|納期（日）|保証（月）|松林|港|晴川|品質|遅延 ms|メモリ MiB|モデルA|モデルB|モデルC|所要分|運賃|乗換回数|地下鉄|バス|電車"
 ],
 ko: [
  "대안 평가|구매|모델 평가|통근|가져오기|평가 기준|＋ 기준|대안|＋ 대안|적격만 보기|평가하기|순위|설정 복사|설정 저장|TSV 내보내기",
  "항목|가중치|0점 기준|만점 기준|필수 조건|대안|삭제|순위|총점|미달|점수 내역|측정값|가중 점수",
  "만점 기준이 작으면 낮은 값이 유리합니다. 조건은 선택 사항이며 경계값도 포함합니다.|탭으로 구분한 대안 데이터(제목 제외)나 설정 JSON을 붙여 넣으세요.|적용 및 비교|최상위 대안|공동 1위|적격 대안 없음|적격|미달|대안을 선택하여 점수를 확인하세요.|반올림 전 점수로 합산하므로 표시된 값과 차이가 날 수 있습니다.|지정된 모든 조건을 충족해야 합니다.",
  "입력이 바뀌었습니다. 다시 평가하세요.|계산 중…|중복 이름, 숫자와 필수 항목을 확인하세요.|읽을 수 없습니다. 기존 입력을 유지합니다.|입력해 주세요.|정수 9자리, 소수 4자리 이내로 양수 가중치를 입력하세요.|이름은 중복 없이 64바이트 이내로 입력하세요.|0점과 만점의 값은 달라야 합니다.|복사됨|저장됨|쓰기 실패|취소됨|입력 한도는 64 KiB입니다.|데스크톱에서 이 도구를 여세요.|예시",
  "총비용|납기(일)|보증(월)|솔숲|항구|강변|품질|지연 ms|메모리 MiB|모델 A|모델 B|모델 C|소요 시간|요금|환승 횟수|지하철|버스|기차"
 ]
};
const [titles,col,info,msg,examples] = (words[lang] || words.en).map(line=>line.split("|"));
document.documentElement.lang = lang==="zh"?"zh-Hant":words[lang]?lang:"en";
document.title = titles[0];
["title",null,null,null,"import","rulesTitle","addRule","rowsTitle","addRow","eligibleLabel","run","rankTitle","copy","save","export"].forEach((id,i)=>{if(id)$(id).textContent=titles[i]});
$("hint").textContent=info[0]; $("pasteHint").textContent=info[1]; $("apply").textContent=info[2]; $("winner").textContent=info[3]; $("rounding").textContent=info[9];
const bytes=s=>new TextEncoder().encode(s).length;
const element=(tag,text,cls)=>{
 const node=document.createElement(tag);
 if(text!==undefined)node.textContent=text;
 if(cls)node.className=cls;
 return node;
};
const status=(text,error=false)=>{
 $("status").textContent=(error?"⚠ ":"")+text;
 $("status").classList.toggle("error",error);
};
const numeric=/^-?[0-9]{1,9}(?:\.[0-9]{1,4})?$/;
const dataOf=id=>Array.from($(id).rows,row=>Array.from(row.querySelectorAll("input"),x=>x.value.trim()));
const textOf=rows=>rows.map(r=>r.join("\t")).join("\n");
const settings=()=>({criteria:dataOf("criteria"),rows:dataOf("rows"),eligible_only:$("eligible").checked});
let revision=0, current=null;
function clear(){
 current=null;
 for(const key of ["summary","actions","explain"])$(key).hidden=true;
 $("ranking").replaceChildren(); $("detail").replaceChildren();
}
function dirty(){
 stopImport();
 revision++;
 clear();$("run").disabled=false;
 status(msg[0]);
}
function errorFor(field,why){
 field.setAttribute("aria-invalid",String(!!why));
 field.setCustomValidity(why);
 const err=$(field.id+"-error");
 err.textContent=why?"⚠ "+why:"";
 if(why)field.setAttribute("aria-describedby",err.id);
 else field.removeAttribute("aria-describedby");
}
function validateField(field,seen){
 const {value}=field, v=value.trim(),row=field.closest("tr");
 const part=field.closest("tbody"), index=field.closest("th,td").cellIndex;
 let why="";
 if(!v && field.required)why=msg[4];
 else if(!index){
  const repeated=seen?seen.has(v):Array.from(part.rows).some(other=>other!==row&&other.querySelector("input").value.trim()===v);
  seen?.add(v);
  if(bytes(v)>64||/[\p{Cc}]/u.test(v)||repeated)why=msg[6];
 }else if(v && (!numeric.test(v)||(part.id==="criteria"&&index===1&&Number(v)<=0)))why=msg[5];
 else if(part.id==="criteria"&&index===3&&v&&Number(row.cells[2].querySelector("input").value)===Number(v))why=msg[7];
 errorFor(field,why);
 return !why;
}
function labels(id){
 return id==="criteria"?col.slice(0,5):[col[5],...dataOf("criteria").map((m,i)=>m[0]||col[0]+" "+(i+1))];
}
function header(id){
 const names=labels(id),tr=element("tr");
 for(const name of [...names,""]){
  const th=element("th",name);th.scope="col";tr.append(th);
 }
 $(id==="criteria"?"ruleHead":"dataHead").replaceChildren(tr);
 return names;
}
function relabel(){
 const names=header("rows");
 for(const row of $("rows").rows){
  for(let i=1;i<names.length;i++){
   row.cells[i].dataset.label=names[i];
   row.cells[i].querySelector("label").textContent=names[i]+" "+(row.sectionRowIndex+1);
  }
 }
}
function draw(id,data){
 const names=header(id),body=$(id);
 const batch=document.createDocumentFragment();
 data.forEach((cells,i)=>{
  const tr=element("tr");
  names.forEach((label,j)=>{
   const cell=element(j?"td":"th"),input=element("input"),caption=element("label",label+" "+(i+1),"sr");
   if(j)cell.dataset.label=label;else cell.scope="row";
   input.id=input.name=id+"-"+i+"-"+j;
   caption.htmlFor=input.id;
   input.required=!(id==="criteria"&&j===4);
   input.value=cells[j]??"";
   input.autocomplete="off";input.spellcheck=false;
   input.setAttribute("aria-invalid","false");
   if(j)input.inputMode="decimal";
   const error=element("span",undefined,"error sr"); error.id=input.id+"-error";
   cell.append(caption,input,error);
   tr.append(cell);
  });
  const last=element("td"),remove=element("button","×","remove");
  remove.type="button";remove.disabled=data.length===1;
  remove.title=col[6]+" "+names[0]+" "+(i+1);
  remove.setAttribute("aria-label",remove.title);
  remove.onclick=()=>edit(id,i);
  last.append(remove);tr.append(last);
  batch.append(tr);
 });
 body.replaceChildren(batch);
 body.closest(".scroll").classList.toggle("short",data.length<=3);
 $(id==="criteria"?"addRule":"addRow").disabled=data.length>=(id==="criteria"?10:256);
}
function replace(data){
 draw("criteria",data.criteria);draw("rows",data.rows);
 $("eligible").checked=data.eligible_only;
}
function edit(id,remove){
 const data=settings();
 const adding=remove===undefined;
 if(adding)data[id].push(id==="criteria"?["","1","0","100",""]:[""]);
 else data[id].splice(remove,1);
 if(id==="criteria")for(const row of data.rows){
  if(adding)row.push("");else row.splice(remove+1,1);
 }
 dirty();
 if(id==="criteria")draw("criteria",data.criteria);
 draw("rows",data.rows);
 const target=adding?data[id].length-1:Math.min(remove,data[id].length-1);
 $(id+"-"+target+"-0").focus();
}
$("addRule").onclick=()=>edit("criteria");$("addRow").onclick=()=>edit("rows");
$("settings").addEventListener("input",e=>{
 dirty();
 const field=e.target;
 if(field.type==="checkbox")return;
 for(const bad of $("settings").querySelectorAll('[aria-invalid=true]'))validateField(bad);
});
$("settings").addEventListener("change",e=>{
 if(e.target.id.startsWith("criteria-")&&e.target.id.endsWith("-0"))relabel();
 if(e.target.type!=="checkbox" && !validateField(e.target))status(e.target.validationMessage,true);
});
$("settings").noValidate=true;
$("settings").onsubmit=e=>{
 e.preventDefault();
 for(const body of $("settings").querySelectorAll("tbody")){
  const seen=new Set();
  for(const input of body.querySelectorAll("input")){
   if(!validateField(input)){status(input.validationMessage,true);input.focus();input.reportValidity();return;}
  }
 }
 calculate(settings());
};
function explain(data,item){
 $("explain").hidden=false;
 $("detailTitle").textContent=item.name+" · "+col[10];
 $("detail").replaceChildren();
 data.criteria.forEach(([name,weight,zero,full,threshold],i)=>{
  const row=element("div");
  const small=element("small");
  const failed=item.blocked.includes(name);
  small.classList.toggle("error",failed);
  const limit=threshold?" · "+col[4]+(Number(full)>Number(zero)?" ≥ ":" ≤ ")+threshold:"";
  small.textContent=col[11]+" "+item.values[i]+" · "+col[1]+" "+weight+limit+(failed?" · "+col[9]:"");
  row.append(element("dt",name),element("dd",col[12]+" "+item.points[i]),small);
  $("detail").append(row);
 });
 for(const el of $("ranking").children)el.setAttribute("aria-pressed",String(el.dataset.row===String(item.row)));
}
function show(data,report){
 current={data,report};
 $("summary").hidden=$("actions").hidden=false;
 $("leader").textContent=report.winner??(report.leaders?info[4]+" × "+report.leaders:info[5]);
 $("best").textContent=report.best_score??"—";
 $("counts").textContent=info[6]+" "+report.eligible+" / "+report.total+"　·　"+info[7]+" "+report.rejected;
 status(report.items.length?info[8]:info[10]);
 const batch=document.createDocumentFragment();
 for(const item of report.items){
  const el=element("button",undefined,"result"+(item.rank?"":" rejected"));
  el.type="button";el.dataset.row=item.row;
  const track=element("span",undefined,"track"),bar=element("span",undefined,"fill");
  track.setAttribute("aria-hidden","true");bar.style.width=item.score+"%";track.append(bar);
  el.append(element("span",item.rank?"#"+item.rank:"—","rank"),element("span",item.name,"name"),element("strong",item.score),track);
  if(item.blocked.length)el.append(element("small",col[9]+" · "+item.blocked.join("、")));
  el.onclick=()=>explain(data,item);
  batch.append(el);
 }
 $("ranking").replaceChildren(batch);
 if(report.items.length)explain(data,report.items[0]);else $("explain").hidden=true;
}
function request(data){
 return {criteria:textOf(data.criteria),rows:textOf(data.rows),eligible_only:data.eligible_only};
}
let importing=false;
async function calculate(data,load=false){
 const id=++revision;
 importing=load;
 $("run").disabled=$("apply").disabled=true;
 $("loadError").textContent="";
 if(!load)clear();
 status(msg[1]);
 try{
  if(!host)throw new Error(msg[13]);
  const base=request(data);
  let offset=0,report;
  do{
   const raw=JSON.stringify({...base,limit:50,offset});
   if(bytes(raw)>65536)throw new Error(msg[12]);
   const params={name:"decision_matrix",arguments:{request:raw}};
   const reply=JSON.parse(await host.postMessage("analysis\n"+JSON.stringify({jsonrpc:"2.0",id,method:"tools/call",params})));
   if(id!==revision)return;
   if(reply.id!==id||reply.result?.isError||!reply.result?.structuredContent){
    const reason=reply.result?.content?.[0]?.text;
    throw new Error(lang==="zh"&&reason?reason:msg[2]);
   }
   const page=reply.result.structuredContent;
   if(page.offset!==offset||page.groups>256||!Array.isArray(page.items))throw new Error(msg[2]);
   if(!report)report=page;else report.items.push(...page.items);
   offset=page.next_offset;
   if(offset!==null&&(!page.items.length||offset!==report.items.length||offset>256))throw new Error(msg[2]);
  }while(offset!==null);
  if(report.items.length!==report.groups)throw new Error(msg[2]);
  if(load){
   replace(data);$("load").hidden=true;$("import").setAttribute("aria-expanded","false");
   $("text").value="";$("import").focus();
  }
  show(data,report);
  if(!load&&$("ranking").getBoundingClientRect().top>=window.innerHeight)$("summary").scrollIntoView({block:"start"});
 }catch(error){
  if(id!==revision)return;
  if(load)importError();else{status(error.message||msg[2],true);$("status").focus();}
 }finally{if(id===revision){importing=false;$("run").disabled=$("apply").disabled=false;}}
}
function stopImport(){
 if(importing){revision++;importing=false;$("run").disabled=$("apply").disabled=false;status(current?info[8]:msg[0]);}
 $("loadError").textContent="";$("text").setAttribute("aria-invalid","false");$("text").removeAttribute("aria-describedby");
}
function importError(){
 $("text").setAttribute("aria-invalid","true");
 $("text").setAttribute("aria-describedby","loadError");
 $("loadError").textContent="⚠ "+msg[3];$("text").focus();
 status(current?info[8]:msg[0]);
}
$("import").onclick=()=>{
 stopImport();$("load").hidden=!$("load").hidden;
 $("import").setAttribute("aria-expanded",String(!$("load").hidden));
 if(!$("load").hidden)$("text").focus();
};
$("text").oninput=stopImport;
function asTable(value,max){
 const table=typeof value==="string"?value.split(/\r?\n/).filter(line=>line.trim()).map(line=>line.split("\t")):value;
 if(!Array.isArray(table)||!table.length||table.length>max)throw Error();
 return table.map(row=>row.map(v=>{
  if(typeof v!=="string"||/[\t\r\n]/.test(v))throw Error();
  return v.trim();
 }));
}
$("apply").onclick=()=>{
 try{
  const text=$("text").value;
  if(bytes(text)>65536)throw Error();
  const setup=text.trimStart().startsWith("{")?JSON.parse(text):{...settings(),rows:text};
  if(Object.keys(setup).some(k=>!["criteria","rows","eligible_only","limit","offset"].includes(k))||
     ("eligible_only" in setup&&typeof setup.eligible_only!=="boolean"))throw Error();
  const criteria=asTable(setup.criteria,10),rows=asTable(setup.rows,256);
  if(criteria.some(r=>!r[0]||![4,5].includes(r.length))||rows.some(r=>!r[0]||r.length!==criteria.length+1))throw Error();
  calculate({criteria,rows,eligible_only:setup.eligible_only??false},true);
 }catch{importError();}
};
// 試算表文字欄一律視為資料，避免將使用者命名當成公式。
const safe=s=>/^[=+@\-＝＋＠－'"]|^0\d/u.test(s)?"'"+s:s;
function exportTable({data,report}){
 const head=[col[7],col[5],col[8],col[9],...data.criteria.flatMap(([name])=>[safe(name),safe(name+" · "+col[12])])];
 const lines=report.items.map(item=>[item.rank??"",safe(item.name),item.score,safe(item.blocked.join("、")),
   ...item.values.flatMap((v,i)=>[v,item.points[i]])]);
 return textOf([head,...lines]);
}
async function send(mode){
 if(!current||importing)return;
 const id=revision;
 const text=mode==="tsv"?exportTable(current):JSON.stringify(request(current.data));
 const copy=mode==="clip";
 if(copy&&bytes(text)>16384){status(msg[10],true);return;}
 try{
  const answer=await host.postMessage((copy?"clip\n":"table-copy\n"+mode+"\n")+text);
  if(id!==revision)return;
  if(answer==="C")status(msg[11]);
  else if(copy&&answer==="OK")status(msg[8]);
  else if(answer.startsWith("S\t"))status(msg[9]+" · "+answer.slice(2));
  else status(msg[10],true);
 }catch{if(id===revision)status(msg[10],true);}
}
$("copy").onclick=()=>send("clip");$("save").onclick=()=>send("json");$("export").onclick=()=>send("tsv");
function sample(i){
 stopImport();
 const sets=[
  [[[45,90000,50000,80000],[25,30,5,21],[30,6,36,12]],[[62000,12,24],[72000,8,36],[52000,22,36]]],
  [[[50,60,100,80],[30,1200,200,900],[20,4096,1024,3072]],[[92,400,2048],[98,950,1024],[86,250,1536]]],
  [[[50,70,15,55],[30,100,10],[20,3,0,1]],[[32,45,1],[52,15,0],[25,65,2]]]
 ];
 const table=k=>sets[i][k].map((row,r)=>[examples[6*i+3*k+r],...row.map(String)]);
 const data={criteria:table(0),rows:table(1),eligible_only:false};
 replace(data);calculate(data);
}
$("samples").append(element("span",msg[14],"note"));
for(let i=0;i<3;i++){
 const btn=element("button",titles[1+i]);
 btn.type="button";btn.onclick=()=>sample(i);
 $("samples").append(btn);
}
sample(0);
})();
