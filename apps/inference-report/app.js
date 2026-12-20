'use strict';
const $=id=>document.getElementById(id);
const translations={
 zh:'推論效能報表|載入範例|清除|貼上本機模型測速的 JSON。每次比較同一模型與後端，最多 128 筆。|首段文字 · P50|總耗時 · P50|整體生成速度|首段文字|後續耗時|各次耗時|首段 ms|總計 ms|測速結果 · JSON|複製表格|請貼上測速結果|請檢查資料格式與計時|請分開分析不同模型或後端|已複製|無法複製|超過 64 KiB 或筆數不符',
 en:'Inference Performance|Example|Clear|Paste local benchmark JSON for one model and backend, up to 128 runs.|First text · P50|Elapsed · P50|Generation rate|First text|Remaining|Run duration|First ms|Total ms|Benchmark results · JSON|Copy table|Paste results|Check the format and timing|Use one model and backend|Copied|Copy failed|Over 64 KiB or invalid run count',
 ja:'推論パフォーマンス|例を表示|クリア|同じモデルとバックエンドの測定 JSON を貼り付けます（最大128件）。|最初の文字 · P50|総時間 · P50|生成速度|最初の文字|残り時間|所要時間|最初 ms|合計 ms|測定結果 · JSON|表をコピー|結果を貼り付けてください|形式と時間を確認してください|モデルとバックエンドを分けてください|コピーしました|コピー失敗|64 KiB 超過または件数エラー',
 ko:'추론 성능|예시|지우기|같은 모델 및 백엔드의 벤치마크 JSON을 붙여 넣으세요. 최대 128개입니다.|첫 텍스트 · P50|총 시간 · P50|생성 속도|첫 텍스트|남은 시간|소요 시간|시작 ms|전체 ms|측정 결과 · JSON|표 복사|결과를 입력하세요|형식과 시간을 확인하세요|모델 및 백엔드를 분리하세요|복사됨|복사 실패|64 KiB 초과 또는 잘못된 개수'
};
const lang=navigator.language.split('-')[0],t=(translations[lang]||translations.en).split('|');
document.documentElement.lang=translations[lang]?navigator.language:'en';
document.title=t[0];
['title','demo','reset','hint','firstTitle','totalTitle','speedTitle','key','rest','chart','start','end','source','copy'].forEach((id,i)=>$(id).textContent=t[i]);
const label=s=>typeof s==='string' && /^[a-zA-Z0-9._:/-]{1,128}$/.test(s);
const uint=n=>Number.isInteger(n)&&n>=0&&n<=4294967295;
const fmt=new Intl.NumberFormat(navigator.language);
const labels={
 zh:'端到端速度|含等待時間|設為基準|移除基準|本次|基準|本次測速|複製比較表|複製 JSON|請貼上同一模型的另一組測速結果|請比較相同模型|請核對兩組工作負載及輸出上限|缺少測試條件，請自行確認負載一致|請先移除已設的基準|基準已包含在輸入資料中|載入對照範例|模擬資料|變化|桌面剪貼簿上限為 16 KiB|基準格式有誤|貼上測速 JSON，可將結果設為基準，再貼入同一模型的新結果。|每次生成速度|已套用基準',
 en:'End-to-end rate|Includes waiting|Set baseline|Remove baseline|Current|Baseline|Current runs|Copy comparison|Copy JSON|Paste another run for the same model|Compare the same model|Check workload and output limits|Missing settings. Verify matching workloads.|Remove the pinned baseline first|Input already includes a baseline|Comparison example|Simulated data|Change|Desktop clipboard limit is 16 KiB|Invalid baseline|Paste benchmark JSON. Set a baseline, then paste new results for the same model.|Run generation rate|Baseline applied',
 ja:'全体の生成速度|待ち時間を含む|基準に設定|基準を解除|今回|基準|今回の測定|比較表をコピー|JSON をコピー|同じモデルの別の測定値を貼り付けてください|同じモデルを比較してください|負荷と出力上限を確認してください|設定が不足しています。負荷が同じか確認してください|先に基準を解除してください|入力にはすでに基準があります|比較例を表示|模擬データ|変化|クリップボード上限は 16 KiB です|基準の形式が無効です|測定 JSON を貼り付けて基準に設定し、同じモデルの新しい結果を貼り付けます。|各回の生成速度|基準を適用しました',
 ko:'전체 생성 속도|대기 시간 포함|기준 설정|기준 해제|현재|기준|현재 측정|비교표 복사|JSON 복사|같은 모델의 다른 측정 결과를 붙여 넣으세요|같은 모델을 비교하세요|작업 부하와 출력 한도를 확인하세요|설정이 없습니다. 부하가 같은지 확인하세요|먼저 기준을 해제하세요|입력에 기준이 포함되어 있습니다|비교 예시|모의 데이터|변화|클립보드 한도는 16 KiB입니다|잘못된 기준 형식|측정 JSON을 붙여 넣고 기준을 설정한 뒤 같은 모델의 새 결과를 붙여 넣으세요.|회차별 생성 속도|기준 적용됨'
};
const [wallTitle,wallTail,setBase,clearBase,now,base,runs,copyPair,copyJson,nextPrompt,badModel,badWork,unverified,conflict,embedded,otherDemo,simulated,deltaName,tooLong,badBase,hint,runSpeed,applied]=(labels[lang]||labels.en).split('|');
for(const [key,value] of Object.entries({wallTitle,runs,json:copyJson,hint}))$(key).textContent=value;
$('end').nextElementSibling.title=runSpeed;
const encoder=new TextEncoder();
const metrics=['first','total','speed','wall'];
const changes=metrics.map(id=>{
 const bars=document.createElement('div'),change=document.createElement('div');
 bars.className='bars';bars.setAttribute('aria-hidden','true');
 bars.append(document.createElement('i'),document.createElement('i'));
 change.className='change';
 change.append(document.createElement('span'),document.createElement('b'));
 $(id).parentNode.append(bars,change);
 return {bars,change};
});
const rate=v=>v==null?'—':v.toFixed(1)+' token/s';
const info=r=>r.model+' · '+r.backend.toUpperCase()+' · n = '+r.samples.length;
const ms=v=>fmt.format(v)+' ms';
let pinned=null,valid=null,version=0,tsv='',payload='';
function summarize(input){
 const {samples,workload,max_output_tokens}=input;
 if(!Array.isArray(samples)||!samples.length||samples.length>128)throw t[19];
 const {model,backend}=samples[0];
 if(!label(model)||!label(backend))throw t[15];
 let count=0,duration=0,elapsed=0;
 const start=[],end=[];
 // 暫存與匯出只保留測速欄位，不帶提示、回覆或程序資訊。
 const clean=samples.map(s=>{
  const {first_text_ms:a,elapsed_ms:b,generated_tokens:n,generation_ms:m}=s;
  if(!uint(a)||!uint(b)||a>b||!uint(n)||!n||!Number.isFinite(m)||m<=0||m>4294967295||n*1000/m>=1e9)throw t[15];
  if(s.model!==model||s.backend!==backend)throw t[16];
  count+=n;duration+=m;elapsed+=b;start.push(a);end.push(b);
  return {model,backend,first_text_ms:a,elapsed_ms:b,generated_tokens:n,generation_ms:m};
 });
 start.sort((a,b)=>a-b);end.sort((a,b)=>a-b);
 const rank=p=>Math.ceil(p*samples.length/100)-1;
 const values=[start[rank(50)],end[rank(50)],count*1000/duration,elapsed?count*1000/elapsed:null];
 const tails=[start[rank(95)],end[rank(95)]];
 const safe={samples:clean};
 if(label(workload))safe.workload=workload;
 if(uint(max_output_tokens)&&max_output_tokens)safe.max_output_tokens=max_output_tokens;
 return {model,backend,workload,max_output_tokens,count,values,tails,samples:clean,safe};
}
function compatible(a,b){
 if(a.model!==b.model)throw badModel;
 if(a.workload!==b.workload||a.max_output_tokens!==b.max_output_tokens||
    (a.workload!==undefined&&!label(a.workload))||
    (a.max_output_tokens!==undefined&&(!uint(a.max_output_tokens)||!a.max_output_tokens)))throw badWork;
 return Boolean(a.workload&&a.max_output_tokens);
}
function renderRuns(report){
 const {samples}=report;
 const lines=['run\tfirst_text_ms\telapsed_ms\tgenerated_tokens\tgeneration_ms\ttokens_per_second'];
 const fragment=document.createDocumentFragment(),max=Math.max(1,...samples.map(s=>s.elapsed_ms));
 samples.forEach(({first_text_ms:a,elapsed_ms:b,generated_tokens:n,generation_ms:m},i)=>{
  const row=document.createElement('tr');
  const head=document.createElement('th');head.scope='row';head.textContent=i+1;row.append(head);
  const cell=value=>{const td=document.createElement('td');td.textContent=value;row.append(td);return td};
  const track=document.createElement('div'),bar=document.createElement('div');
  track.className='track';bar.className='first';track.setAttribute('aria-hidden','true');
  track.style.width=b*100/max+'%';bar.style.width=a*100/Math.max(1,b)+'%';
  track.append(bar);cell('').append(track);
  cell(fmt.format(a));cell(fmt.format(b));cell((n*1000/m).toFixed(1));
  fragment.append(row);
  lines.push([i+1,a,b,n,m,(n*1000/m).toFixed(2)].join('\t'));
 });
 $('rows').replaceChildren(fragment);
 return lines.join('\n');
}
const changePct=(a,b)=>a==null||!b?null:(a-b)*100/b;
function comparison(a,b){
 const lines=[['metric','baseline','current','delta','change_pct','baseline_runs','current_runs','baseline_backend','current_backend','model']];
 const names=['first_text_ms_p50','elapsed_ms_p50','generation_tokens_per_second','end_to_end_tokens_per_second','first_text_ms_p95','elapsed_ms_p95'];
 const old=b.values.concat(b.tails);
 a.values.concat(a.tails).forEach((v,i)=>{
  const ref=old[i],pct=changePct(v,ref);
  lines.push([names[i],ref,v,v==null||ref==null?null:v-ref,pct,b.samples.length,a.samples.length,b.backend,a.backend,a.model]);
 });
 return lines.map(row=>row.join('\t')).join('\n');
}
function draw(a,b){
 $('hint').hidden=!!b;
 $('runs').closest('section').hidden=!a;
 $('model').textContent=a?now+'  '+info(a):'—';
 $('reference').hidden=!b;
 $('reference').textContent=b?base+'  '+info(b):'';
 $('firstTail').textContent=a?'P95 · '+ms(a.tails[0]):'—';
 $('totalTail').textContent=a?'P95 · '+ms(a.tails[1]):'—';
 $('tokens').textContent=a?fmt.format(a.count)+' tokens':'—';
 $('wallTail').textContent=wallTail;
 metrics.forEach((id,i)=>{
  const format=i<2?ms:rate;
  $(id).textContent=a?format(a.values[i]):'—';
  const {bars,change}=changes[i];
  bars.hidden=change.hidden=!a||!b;
  if(!a||!b)return;
  const v=a.values[i],ref=b.values[i],pct=changePct(v,ref);
  const max=Math.max(v||0,ref||0)||1;
  bars.firstChild.style.width=(v||0)*100/max+'%';
  bars.lastChild.style.width=(ref||0)*100/max+'%';
  change.firstChild.textContent=base+' '+(ref==null?'—':i<2?ms(ref):ref.toFixed(1));
  const mark=change.lastChild;
  mark.textContent=pct==null?'—':(pct>0?'+':'')+pct.toFixed(1)+'%';
  mark.title=deltaName+' · '+mark.textContent;
  mark.dataset.trend=!pct?'':(i<2?pct<0:pct>0)?'better':'worse';
 });
}
const limitText={
 zh:'效能門檻|達標|未達標|門檻設定有誤|由 JSON 設定|樣本數',
 en:'Performance limits|Pass|Fail|Invalid limits|From JSON|Runs',
 ja:'性能基準|合格|未達|設定が無効です|JSON で指定|測定回数',
 ko:'성능 기준|통과|미달|잘못된 기준|JSON에서 지정|측정 횟수'
};
const [heading,pass,fail,invalid,fromJson,nRuns]=(limitText[lang]||limitText.en).split('|');
const regressionText={
 zh:'延遲增幅|速度降幅|需有相同工作負載與輸出上限的基準。負值表示改善，無法比較時列為未達標。',
 en:'Latency rise|Rate drop|Match the baseline workload and output cap. Negative means better. Missing comparisons fail.',
 ja:'遅延増加|速度低下|基準と同じ負荷と出力上限が必要です。負数は改善、比較不能は未達です。',
 ko:'지연 증가|속도 하락|기준과 작업 및 출력 한도가 같아야 합니다. 음수는 개선이며 비교 불가는 미달입니다.'
};
const [rise,drop,rule]=(regressionText[lang]||regressionText.en).split('|');
$('rule').textContent=rule;
const keys=['max_first_text_p95_ms','max_elapsed_p95_ms','min_generation_tps','min_end_to_end_tps','min_runs',
 'max_first_text_p95_rise_pct','max_elapsed_p95_rise_pct','max_generation_drop_pct','max_end_to_end_drop_pct'];
const names=[t[7]+' P95',t[11].replace(/ *ms$/,'')+' P95',t[6],wallTitle,nRuns];
names.push(...names.slice(0,4).map((name,i)=>name+' · '+(i<2?rise:drop)));
const fields=keys.map((key,i)=>{
 const box=document.createElement('label'),input=document.createElement('input'),note=document.createElement('b');
 input.type='number';input.id=key;input.step=i===4?'1':'any';
 input.min=i===4?'1':'0';input.max=i===4?'128':'4294967295';input.placeholder='—';
 input.oninput=refreshLimits;
 box.append(names[i]+(i<2?' (ms) ≤':i<4?' (token/s) ≥':i===4?' ≥':' (%) ≤'),input,note);
 $('fields').append(box);
 return {input,note};
});
let imported=false,previousSafe,reference;
function useLimits(data){
 const supplied=Object.hasOwn(data,'limits'),limits=data.limits;
 if(supplied){
  if(!limits||typeof limits!=='object'||Array.isArray(limits)||!Object.keys(limits).length||
     Object.entries(limits).some(([key,v])=>!keys.includes(key)||!Number.isFinite(v)||
       v<0||v>4294967295||(key==='min_runs'&&(!Number.isInteger(v)||v<1||v>128))))throw invalid;
  if(!imported)$('limits').open=true;
 }
 if(imported||supplied)fields.forEach(({input},i)=>{
  input.readOnly=supplied;input.value=supplied?limits[keys[i]]??'':'';
 });
 imported=supplied;
 $('limitLabel').textContent=heading+(supplied?' · '+fromJson:'');
}
function refreshLimits(){
 version++;payload='';$('json').disabled=true;
 const actual=valid&&[...valid.tails,...valid.values.slice(2),valid.samples.length];
 if(actual){
  for(let i=0;i<4;i++){
   const delta=reference?changePct(actual[i],reference[i]):null;
   actual.push(delta==null?null:i<2?delta:-delta);
  }
 }
 const limits={};
 let ok=true,error=false;
 fields.forEach(({input,note},i)=>{
  note.textContent='';delete note.dataset.trend;
  if(!input.validity.valid){error=true;note.textContent=invalid;note.dataset.trend='worse';return}
  if(!actual||!input.value)return;
  const v=actual[i],limit=limits[keys[i]]=input.valueAsNumber;
  const met=v!=null&&(i<2||i>=5?v<=limit:v>=limit);
  ok=ok&&met;
  note.dataset.trend=met?'better':'worse';
  note.textContent=(met?pass:fail)+' · '+(v==null?'—':i>=5?v.toFixed(2)+'%':i===2||i===3?v.toFixed(2):fmt.format(v));
 });
 const active=Object.keys(limits).length>0;
 if(valid&&!error){
  payload=JSON.stringify({...valid.safe,baseline:previousSafe,limits:active?limits:undefined});
  error=encoder.encode(payload).length>65536;
  $('json').disabled=error;
 }
 $('verdict').textContent=error?(payload?t[19]:invalid):active?(ok?pass:fail):'';
 $('verdict').dataset.trend=error||!ok?'worse':'better';
}
function update(){
 version++;valid=null;tsv='';payload='';
 const raw=$('data').value;
 let status='',pair=false,inner=false;
 $('data').removeAttribute('aria-invalid');
 try{
  if(raw.length>65536||encoder.encode(raw).length>65536)throw t[19];
  if(!raw.trim())throw pinned?nextPrompt:t[14];
  const data=JSON.parse(raw),current=summarize(data);
  inner=Object.hasOwn(data,'baseline');
  if(inner&&pinned)throw conflict;
  let previous=pinned;
  if(inner){
   try{previous=summarize(data.baseline)}catch{throw badBase}
  }
  pair=!!previous;
  if(pair)status=compatible(current,previous)?applied:unverified;
  useLimits(data);previousSafe=previous?.safe;
  reference=pair&&current.workload&&current.max_output_tokens?[...previous.tails,...previous.values.slice(2)]:null;
  const rows=renderRuns(current);
  tsv=pair?comparison(current,previous):rows;
  valid=current;
  draw(current,previous);
  if(current.workload==='demo-v1'&&(!pair||status===applied))status=simulated;
 }catch(e){
  status=typeof e==='string'?e:t[15];
  if(raw.trim())$('data').setAttribute('aria-invalid','true');
  $('rows').replaceChildren();
  draw(null,pinned);
 }
 $('status').textContent=status;
 $('pin').textContent=pinned?clearBase:setBase;
 $('pin').setAttribute('aria-pressed',String(!!pinned));
 $('pin').disabled=!pinned&&(!valid||inner);
 $('pin').title=inner&&!pinned?embedded:'';
 $('demo').textContent=pinned?.workload==='demo-v1'?otherDemo:t[1];
 $('demo').disabled=!!pinned&&pinned.workload!=='demo-v1';
 $('copy').textContent=valid&&pair?copyPair:t[13];
 $('copy').disabled=!valid;
 refreshLimits();
}
useLimits({});
$('data').oninput=update;
$('demo').onclick=()=>{
 const points=pinned?[[278,1690,60,1340],[112,1580,64,1420],[99,1390,56,1250],[124,1540,64,1360]]:
   [[510,2120,60,1590],[168,1800,64,1600],[132,1598,56,1410],[151,1780,64,1600]];
 const samples=points.map(([first_text_ms,elapsed_ms,generated_tokens,generation_ms])=>({model:'Demo-7B',backend:'cuda',first_text_ms,elapsed_ms,generated_tokens,generation_ms}));
 $('data').value=JSON.stringify({workload:'demo-v1',max_output_tokens:64,samples},null,2);update();
};
$('pin').onclick=()=>{
 if(pinned){pinned=null;update();return}
 pinned=valid;
 update();
 $('status').textContent=nextPrompt;
 $('data').focus();$('data').select();
};
$('reset').onclick=()=>{pinned=null;useLimits({});fields.forEach(({input})=>input.value='');$('data').value='';update();$('data').focus()};
async function copy(text){
 const current=version;
 if(window.webkit?.messageHandlers?.documentEditor&&encoder.encode(text).length>16384){
  $('status').textContent=tooLong;return;
 }
 try{await navigator.clipboard.writeText(text);if(current===version)$('status').textContent=t[17]}
 catch{if(current===version)$('status').textContent=t[18]}
}
$('copy').onclick=()=>copy(tsv);
$('json').onclick=()=>copy(payload);
update();
