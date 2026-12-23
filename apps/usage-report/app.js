'use strict';
const $=id=>document.getElementById(id);
const labels={
 zh:'模型用量報表|載入範例|清除|每行一筆，最多 128 筆。輸出含推理量，比率只計有回報的紀錄。|總 Token 數|快取命中率|用量紀錄 · JSONL|輸入|快取|輸出|合計|複製表格|快取回報|請輸入用量|資料格式錯誤|已複製|複製失敗|超過 64 KiB 或 128 筆',
 en:'Token Usage|Example|Clear|Paste up to 128 independent usage records, one per line. Output includes reasoning. Each ratio uses only records reporting that metric.|Total tokens|Cache hit rate|Usage · JSONL|Input|Cached|Output|Total|Copy table|Cache reports|Enter usage|Invalid record|Copied|Copy failed|Over 64 KiB or 128 records',
 ja:'トークン使用量|例を表示|クリア|独立した使用量を 1 行に 1 件、最大 128 件貼り付けます。推論は出力に含まれ、各比率は報告のある記録のみを対象とします。|総トークン数|キャッシュヒット率|使用量 · JSONL|入力|キャッシュ|出力|合計|表をコピー|キャッシュ報告|入力してください|形式エラー|コピー済み|コピー失敗|64 KiB または128件を超えています',
 ko:'토큰 사용량|예시|지우기|독립적인 사용량을 한 줄에 하나씩 최대 128개 붙여 넣으세요. 추론은 출력에 포함되며 각 비율은 해당 값이 보고된 기록만 사용합니다.|총 토큰|캐시 적중률|사용량 · JSONL|입력|캐시|출력|합계|표 복사|캐시 보고|사용량 입력|잘못된 형식|복사됨|복사 실패|64 KiB 또는 128개 초과'
};
const lang=navigator.language.split('-')[0],t=(labels[lang]||labels.en).split('|');
document.documentElement.lang=labels[lang]?navigator.language:'en';
document.title=t[0];
['title','demo','reset','hint','total','rate','source',null,null,null,null,'copy'].forEach((id,i)=>{if(id)$(id).textContent=t[i]});
const notes={
 zh:['推理占輸出','推理','推理回報','其中推理','逐筆用量','筆紀錄'],
 en:['Reasoning share','Reasoning','Reasoning data','Of which reasoning','Usage details','records'],
 ja:['出力の推論比率','推論','推論の報告','うち推論','使用量の詳細','件'],
 ko:['출력 중 추론 비율','추론','추론 보고','추론 포함','사용량 내역','건']
};
const n=notes[lang]||notes.en;
const auditLabels={
 zh:['預檢範例','輸入量核對','預檢','實際','差額','低估','高估','最大絕對差額','核對筆數','差額為實際減預檢。','可加 preflight_tokens 核對預檢輸入量。'],
 en:['Preflight example','Input check','Estimate','Actual','Delta','Low','High','Max absolute delta','Checked','Delta is actual minus estimate.','Add preflight_tokens to compare input estimates.'],
 ja:['事前確認の例','入力の照合','見積','実績','差分','過小','過大','最大絶対誤差','照合件数','差分は実績から見積を引いた値です。','preflight_tokens で入力の見積を照合できます。'],
 ko:['사전 점검 예시','입력 비교','예상','실제','차이','과소','과대','최대 절대 오차','비교 건수','차이는 실제 값에서 예상 값을 뺀 결과입니다.','preflight_tokens로 예상 입력량을 비교하세요.']
};
const audit=auditLabels[lang]||auditLabels.en;
$('exampleAudit').textContent=audit[0];
$('compareLabel').textContent=audit[1];
$('hint').textContent+=' '+audit[10];
$('reasonRate').textContent=n[0];
const modelLabels={
 zh:['按模型分組','模型用量排名','模型','筆數','未標示','命中率','推理占比'],
 en:['Group by model','Top models','Model','Calls','Unlabeled','Cache hit','Reasoning %'],
 ja:['モデル別','使用量順','モデル','件数','未指定','ヒット率','推論比率'],
 ko:['모델별 보기','사용량 순위','모델','건수','미지정','적중률','추론 비율']
};
const m=modelLabels[lang]||modelLabels.en;
$('groupLabel').textContent=m[0];
const modelColumns=[m[2],m[3],t[7],t[9],m[5],m[6],t[10]];
const columns=['#',t[7],t[8],t[9],n[1],t[10]];
const costLabels={
 zh:['費用試算','每百萬 Token 的單價，請使用同一幣別。輸入與輸出需成對填寫，快取留空時按輸入費率計算。','預設費率','輸入','快取（選填）','輸出','總預算（選填）','按模型設定費率','清除費率','套用費率','費用下限','費用上限','預算','預算內','已超支','尚無法判定','費率不全','已計價','快取量待確認','缺費率','請輸入非負數，整數最多九位，小數最多六位。','請填寫輸入與輸出費率。','未設定','關閉輸入量核對可檢視費用欄。'],
 en:['Estimate cost','Enter prices per million tokens in one currency. Enter both input and output. Blank cache rates use the input price.','Default rates','Input','Cached (optional)','Output','Budget (optional)','Set rates by model','Clear rates','Apply rates','Minimum cost','Maximum cost','Budget','Within budget','Over budget','Uncertain','Missing rates','Priced','Cache unknown','Unpriced','Use a nonnegative amount with up to 9 integer and 6 decimal digits.','Enter both input and output rates.','Not set','Turn off Input check to see cost columns.'],
 ja:['費用の試算','100万トークン当たりの単価を同じ通貨で入力してください。入力と出力はセットで指定し、キャッシュを省略すると入力単価を使います。','標準料金','入力','キャッシュ（任意）','出力','合計予算（任意）','モデル別料金','料金を消去','適用','費用の下限','費用の上限','予算','予算内','予算超過','判定保留','料金未設定','計算済み','キャッシュ不明','未設定','整数9桁、小数6桁以内の非負の数値を入力してください。','入力と出力の両方を指定してください。','未設定','入力の照合をオフにすると費用が表示されます。'],
 ko:['비용 추정','같은 통화로 백만 토큰당 요금을 입력하세요. 입력과 출력을 함께 지정하고 캐시를 비워 두면 입력 요금이 적용됩니다.','기본 요금','입력','캐시 (선택)','출력','총예산 (선택)','모델별 요금','요금 지우기','요금 적용','최소 비용','최대 비용','예산','예산 이내','예산 초과','판단 보류','요금 누락','계산한 기록','캐시 미확인','요금 없음','정수 9자리, 소수 6자리 이하의 음이 아닌 값을 입력하세요.','입력과 출력 요금을 모두 입력하세요.','미설정','입력 비교를 끄면 비용 열이 표시됩니다.']
};
const fee=costLabels[lang]||costLabels.en;
['costTitle','priceHint','defaultRate','inputLabel','cacheLabel','outputLabel','budgetLabel','byModel','clearRates','apply','lowerTitle','upperTitle','budgetTitle']
 .forEach((id,i)=>$(id).textContent=fee[i]);
const baseRate=[$('billInput'),$('billCached'),$('billOutput')];
let pricing=null,rateFields=new Map(),modelKeys=[];
function syncModels(keys){
 $('perModel').hidden=!keys.length;
 modelKeys=keys;
 if(!$('perModel').open||keys.length===rateFields.size&&keys.every(k=>rateFields.has(k)))return;
 const next=new Map(),fragment=document.createDocumentFragment();
 keys.forEach((model,i)=>{
  const field=document.createElement('fieldset'),title=document.createElement('legend');
  title.textContent=model;
  const row=document.createElement('div');row.className='rateInputs';
  const inputs=baseRate.map((base,j)=>{
   const label=document.createElement('label'),input=base.cloneNode();
   input.id=input.name=base.id+'-'+i;
   input.removeAttribute('aria-invalid');
   input.value=rateFields.get(model)?.[j].value??'';
   label.htmlFor=input.id;label.textContent=fee[3+j];
   const cell=document.createElement('div');cell.append(label,input);row.append(cell);
   return input;
  });
  next.set(model,inputs);field.append(title,row);fragment.append(field);
 });
 $('overrides').replaceChildren(fragment);
 rateFields=next;
}
$('perModel').ontoggle=()=>{if($('perModel').open)syncModels(modelKeys)};
function invalid(field,reason){
 if($('overrides').contains(field))$('perModel').open=true;
 field.setAttribute('aria-invalid','true');
 field.setAttribute('aria-describedby','costError');
 $('costError').textContent=reason;
 field.focus();
}
const money=units=>{
 const n=units.toString().padStart(13,'0');
 return (n.slice(0,-12)+'.'+n.slice(-12)).replace(/0+$/,'').replace(/\.$/,'');
};
function readPrice(input){
 const s=input.value.trim();
 if(!s)return null;
 if(!/^\d{1,9}(?:\.\d{1,6})?$/.test(s))return invalid(input,fee[20]);
 const [whole,part='']=s.split('.');
 return BigInt(whole+part.padEnd(6,'0'));
}
function clearErrors(){
 $('costError').textContent='';
 for(const el of $('costForm').querySelectorAll('[aria-invalid]')){
  el.removeAttribute('aria-invalid');el.removeAttribute('aria-describedby');
 }
}
$('costForm').oninput=()=>{
 clearErrors();
 if(pricing){pricing=null;update()}
};
$('costForm').onsubmit=e=>{
 e.preventDefault();clearErrors();
 const rates=new Map();
 for(const [key,fields] of [[null,baseRate],...rateFields]){
  if(key!==null&&!modelKeys.includes(key))continue;
  const values=[];
  for(const field of fields){
   const value=readPrice(field);
   if(value===undefined)return;
   values.push(value);
  }
  const [input,cached,output]=values;
  if(values.every(v=>v===null))continue;
  if(input===null||output===null)return invalid(fields[input===null?0:2],fee[21]);
  rates.set(key,{input,cached:cached??input,output});
 }
 if(!rates.size)return invalid(baseRate[0],fee[21]);
 const budget=readPrice($('budget'));
 if(budget===undefined)return;
 pricing={rates,budget:budget===null?null:budget*1000000n};
 update();
};
function clearRates(){
 $('costForm').reset();clearErrors();pricing=null;
}
$('clearRates').onclick=()=>{clearRates();update()};
function quote([x,y,z,,model]){
 const rate=pricing.rates.get(model)??pricing.rates.get(null);
 if(!rate)return {low:0n,high:0n,missing:1,unknown:0};
 const cost=c=>BigInt(x-c)*rate.input+BigInt(c)*rate.cached+BigInt(z)*rate.output;
 const a=cost(y??0),b=cost(y??x);
 return {low:a<b?a:b,high:a>b?a:b,missing:0,unknown:Number(a!==b)};
}
function priceCells(s){
 return [money(s.low),s.missing?null:money(s.high)];
}
function showCosts(s,compare){
 $('costResult').hidden=!pricing||!s.count;
 if($('costResult').hidden)return;
 const {budget}=pricing;
 const state=budget===null?'none':s.low>budget?'over':!s.missing&&s.high<=budget?'within':'uncertain';
 $('lower').textContent=money(s.low);
 $('upper').textContent=s.missing?fee[16]:money(s.high);
 $('decision').dataset.status=state;
 $('decision').textContent=fee[{none:22,within:13,over:14,uncertain:15}[state]];
 $('budgetTitle').textContent=fee[12]+(budget===null?'':' · '+money(budget));
 $('costNote').textContent=[fee[17]+' '+(s.count-s.missing)+' / '+s.count,fee[18]+' '+s.unknown,fee[19]+' '+s.missing,...(compare?[fee[23]]:[])].join(' · ');
}
const number=new Intl.NumberFormat(navigator.language);
const encoder=new TextEncoder();
const valid=n=>Number.isInteger(n)&&n>=0&&n<=4294967295;
const validModel=name=>typeof name==='string'&&!/\p{Cc}/u.test(name)&&encoder.encode(name).length<=128;
function parseRow(row,grouped){
 const event=row?.params&&Object.hasOwn(row.params,'tokenUsage')?row.params.tokenUsage:row?.tokenUsage;
 let a,b,c,r;
 if(event!==undefined){
  const last=event.last;
  a=last.inputTokens;b=last.outputTokens;c=last.cachedInputTokens;r=last.reasoningOutputTokens;
 }else{
  const msg=row?.type==='event_msg'?row.payload:row;
  const u=msg?.type==='token_count'?msg.info?.last_token_usage:
   row?.response&&Object.hasOwn(row.response,'usage')?row.response.usage:
   Object.hasOwn(row,'usage')?row.usage:row;
  const responses=Object.hasOwn(u,'input_tokens');
  const [input,output]=responses?['input_tokens','output_tokens']:['prompt_tokens','completion_tokens'];
  a=u[input];b=u[output];
  const d=u[input+'_details'],o=u[output+'_details'];
  c=d&&Object.hasOwn(d,'cached_tokens')?d.cached_tokens:u.cached_input_tokens;
  r=o&&Object.hasOwn(o,'reasoning_tokens')?o.reasoning_tokens:u.reasoning_output_tokens;
 }
 if(!valid(a)||!valid(b))throw Error();
 let model=null;
 const name=row.model??row.response?.model;
 if(name!=null){
  if(validModel(name))
   model=name.trim()||null;
  else if(grouped||pricing)throw Error();
 }
 const estimate=row.preflight_tokens??null;
 if(estimate!==null&&!valid(estimate))throw Error();
 return [a,valid(c)&&c<=a?c:null,b,valid(r)&&r<=b?r:null,model,estimate];
}
function stats(){
 return {low:0n,high:0n,missing:0,unknown:0,noCache:0,count:0,a:0,b:0,c:0,base:0,reports:0,reasoning:0,covered:0,reasonReports:0,checked:0,estimate:0,actual:0,under:0,over:0,peak:0};
}
function add(s,[x,y,z,r,,estimate,cost]){
 if(cost){
  s.low+=cost.low;s.high+=cost.high;s.missing+=cost.missing;s.unknown+=cost.unknown;
 }
 if(estimate!==null){
  s.checked++;s.estimate+=estimate;s.actual+=x;
  if(x>estimate)s.under++;
  if(x<estimate)s.over++;
  s.peak=Math.max(s.peak,Math.abs(x-estimate));
 }
 s.count++;s.a+=x;s.b+=z;
 if(y!==null){s.base+=x;s.c+=y;s.reports++}else if(x>0)s.noCache++;
 if(r!==null){s.reasoning+=r;s.covered+=z;s.reasonReports++}
}
const percent=(x,y)=>y?(100*x/y).toFixed(1)+'%':null;
function modelRow(label,s){
 return [label,s.count,s.a,s.b,percent(s.c,s.base),percent(s.reasoning,s.covered),s.a+s.b,...(pricing?priceCells(s):[])];
}
const logWords={
 zh:['匯入日誌','返回逐筆','選取本機日誌','逐行讀取 JSONL 或 SSE，支援 gzip。只保留各模型統計，不上傳檔案。','或貼上事件','分析貼上內容','取消','事件','略過','重複','沒有逐次用量','已取消','讀取失敗','單行超過 8 MiB','最多 128 個模型與 128 個執行緒','最多一百萬筆用量','讀取進度','行','讀取中','只在本機分析。切換回逐筆模式會清除匯入結果。'],
 en:['Import log','Back to records','Choose a local log','Read JSONL or SSE locally, including gzip. Only model summaries are kept. No upload.','Or paste events','Analyze pasted events','Cancel','Events','Skipped','Duplicates','No per-call usage','Canceled','Could not read log','Line exceeds 8 MiB','Up to 128 models and 128 threads','Up to one million calls','Read progress','Line','Reading','Processed locally. Returning to records clears this import.'],
 ja:['ログを読込','明細に戻る','ローカルログを選択','JSONL または SSE（gzip 対応）を端末で読み取り、モデル別の集計のみ保持します。アップロードは行いません。','イベントを貼り付け','貼り付けた内容を分析','キャンセル','イベント','除外','重複','個別使用量なし','中止しました','読み込み失敗','1 行が 8 MiB を超えています','モデルとスレッドは各 128 件まで','100 万件まで','読み込み状況','行','読み込み中','端末内で処理します。明細に戻ると集計結果を消去します。'],
 ko:['로그 가져오기','내역으로 돌아가기','로컬 로그 선택','JSONL 또는 SSE(gzip 지원)를 기기에서 읽고 모델별 통계만 보관합니다. 파일을 업로드하지 않습니다.','또는 이벤트 붙여넣기','붙여넣은 내용 분석','취소','이벤트','건너뜀','중복','개별 사용량 없음','취소됨','읽기 실패','한 줄이 8 MiB 초과','모델과 스레드는 각각 최대 128개','최대 100만 건','읽기 진행률','행','읽는 중','기기에서 분석합니다. 내역으로 돌아가면 가져온 결과가 삭제됩니다.']
};
const w=logWords[lang]||logWords.en;
const sources={
 zh:['統計來源','逐次推論（預設）','Codex CLI  ·  完成回合','LocalAI  ·  串流結尾','不計入 Codex 回合總量。若串流中途也回報用量，請選串流結尾。','只計完成回合的總量。每個回合可能包含多次推論。','只計 choices 為空陣列且附有用量的聊天片段。','其中失敗回合'],
 en:['Usage source','Per request (default)','Codex CLI · Completed turns','LocalAI · Stream trailers','Excludes Codex turn totals. Select trailers for streams with partial usage.','Counts completed turns only. A turn may include several requests.','Counts chat chunks with usage and an empty choices array only.','Failed turns skipped'],
 ja:['集計対象','リクエストごと（既定）','Codex CLI · 完了ターン','LocalAI · ストリーム末尾','ターン合計を除外します。途中の使用量がある場合は末尾を選択してください。','完了ターンの合計のみ集計します。複数のリクエストを含む場合があります。','使用量があり choices が空配列のチャットチャンクだけを集計します。','除外した失敗ターン'],
 ko:['집계 대상','요청별 (기본값)','Codex CLI · 완료된 턴','LocalAI · 스트림 끝','턴 합계는 제외합니다. 중간 사용량이 있으면 스트림 끝을 선택하세요.','완료된 턴만 집계합니다. 한 턴에 여러 요청이 포함될 수 있습니다.','사용량이 있고 choices가 빈 배열인 채팅 청크만 집계합니다.','제외된 실패 턴']
};
const sourceText=sources[lang]||sources.en,format=$('eventFormat');
$('formatTitle').textContent=sourceText[0];
for(const option of format.options)option.textContent=sourceText[1+option.index];
function formatHint(){$('formatHelp').textContent=sourceText[4+format.selectedIndex]}
formatHint();
format.onchange=()=>{
 formatHint();
 imported=null;
 $('fileName').textContent=$('logStatus').textContent='';
 update();
};
for(const [key,i] of Object.entries({fileTitle:2,logHint:3,pasteTitle:4,analyze:5,stop:6}))$(key).textContent=w[i];
$('progress').setAttribute('aria-label',w[16]);
let imported=null,reading=0,wasGrouped=false,wasCompared=false;
function selectMode(logMode){
 if(logMode!==$('importPane').hidden)return;
 if(logMode){wasGrouped=$('group').checked;wasCompared=$('compare').checked}
 $('compare').checked=logMode?false:wasCompared;
 $('group').checked=logMode||wasGrouped;
 $('group').disabled=logMode;
 $('mode').textContent=w[logMode?1:0];
 $('mode').setAttribute('aria-pressed',String(logMode));
 $('manual').hidden=logMode;$('importPane').hidden=!logMode;
 $('source').textContent=logMode?'JSONL · SSE':t[6];
 $('hint').textContent=logMode?w[19]:t[3]+' '+audit[10];
 resetImport();
}
function resetImport(){
 ++reading;imported=null;
 $('events').value='';$('file').value='';$('fileName').textContent='';$('logStatus').textContent='';
 busy(false);
}
function busy(active){
 const returnFocus=!active&&document.activeElement===$('stop');
 $('progress').hidden=$('stop').hidden=!active;
 for(const key of ['analyze','file','events','eventFormat'])$(key).disabled=active;
 if(returnFocus)$('file').focus();
}
$('mode').textContent=w[0];
$('mode').onclick=()=>{selectMode($('importPane').hidden);update()};
$('stop').onclick=()=>{++reading;busy(false);$('logStatus').textContent=w[11];$('file').focus()};
$('file').onchange=()=>{
 const file=$('file').files[0];$('file').value='';
 if(file)readLog(file);
};
$('analyze').onclick=()=>readLog(new Blob([$('events').value]));
function duplicate(log,key,total,camel){
 const a=total?.[camel?'inputTokens':'input_tokens'],b=total?.[camel?'outputTokens':'output_tokens'];
 if(![a,b].every(Number.isInteger)||a<0||b<0){log.last.delete(key);return false}
 if(!Number.isSafeInteger(a)||!Number.isSafeInteger(b))throw Error();
 const prev=log.last.get(key);
 if(prev&&prev[0]===a&&prev[1]===b){log.duplicates++;return true}
 log.last.set(key,[a,b]);
 if(log.last.size>128)throw new RangeError(w[14]);
 return false;
}
function readEvent(line,log){
 let text=line.trim();
 if(!text||/^(?:event:|id:|retry:|:)/.test(text))return;
 if(text.startsWith('data:'))text=text.slice(5).trim();
 if(!text||text==='[DONE]')return;
 const row=JSON.parse(text);
 if(!row||typeof row!=='object'||Array.isArray(row))throw Error();
 log.events++;
 if(log.format!=='mixed'){
  const turn=log.format==='codex_exec';
  if(turn){
   if(row.type==='turn.failed')log.failed++;
   if(row.type!=='turn.completed')return;
  }else if(row.object!=='chat.completion.chunk'||!Array.isArray(row.choices)||row.choices.length)return;
  if(row.usage==null)return;
  return addEvent(log,{usage:row.usage,model:row.model,preflight_tokens:turn?null:row.preflight_tokens});
 }
 if(row.type==='session_meta'){log.last.delete('rollout');log.model=null;return}
 if(row.type==='turn_context'){
  log.model=row.payload?.model??null;
  if(log.model!==null&&!validModel(log.model))throw Error();
  return;
 }
 if(row.type==='event_msg'||row.type==='token_count'){
  const msg=row.type==='event_msg'?row.payload:row;
  if(msg?.type!=='token_count'||msg.info?.last_token_usage==null)return;
  if(duplicate(log,'rollout',msg.info.total_token_usage,false))return;
  row.model??=log.model;
 }else if(row.method==='thread/tokenUsage/updated'||row.tokenUsage!=null||(row.method==null&&row.params!=null)){
  const info=row.params??row;
  if(info.tokenUsage?.last==null)return;
  const id=typeof info.threadId==='string'?info.threadId:'';
  if(encoder.encode(id).length>252)throw Error();
  if(duplicate(log,'app/'+id,info.tokenUsage.total,true))return;
 }else if(['response.completed','response.incomplete'].includes(row.type)||(!row.type&&row.response!=null)){
  if(row.response?.usage==null)return;
 }else if(row.method!=null||row.type||row.usage==null&&row.input_tokens==null&&row.prompt_tokens==null)return;
 addEvent(log,row);
}
function addEvent(log,row){
 const values=parseRow(row,true),key=values[4];
 if(!log.groups.has(key)){
  if(log.groups.size>=128)throw new RangeError(w[14]);
  log.groups.set(key,stats());
 }
 if(log.totals.count>=1000000)throw new RangeError(w[15]);
 add(log.totals,values);add(log.groups.get(key),values);
}
async function* chunks(file,bar,id){
 const header=new Uint8Array(await file.slice(0,2).arrayBuffer());
 if(id!==reading)return;
 if(header[0]!==31||header[1]!==139){
  const block=128*1024;
  for(let start=0;start<file.size&&id===reading;start+=block){
   const chunk=new Uint8Array(await file.slice(start,start+block).arrayBuffer());
   bar.value=start+chunk.length;
   yield chunk;
  }
  return;
 }
 if(typeof DecompressionStream!=='function'||typeof file.stream!=='function'){
  throw new RangeError(({zh:'此環境請選擇未壓縮日誌',en:'Choose an uncompressed log in this browser',ja:'この環境では未圧縮のログを選択してください',ko:'이 환경에서는 압축하지 않은 로그를 선택하세요'})[lang]||'Choose an uncompressed log');
 }
 bar.removeAttribute('value');
 const reader=file.stream().pipeThrough(new DecompressionStream('gzip')).getReader();
 let last=performance.now();
 try{
  while(id===reading){
   const {done,value}=await reader.read();
   if(done)return;
   yield value;
   if(performance.now()-last>25){await new Promise(resolve=>setTimeout(resolve,0));last=performance.now()}
  }
 }finally{await reader.cancel().catch(()=>{});reader.releaseLock()}
}
async function readLog(file){
 const id=++reading,bar=$('progress');
 bar.max=file.size||1;bar.value=0;
 $('fileName').textContent=file.name||'';
 imported=null;busy(true);update();$('logStatus').textContent=w[18];
 const log={format:format.value,failed:0,events:0,duplicates:0,groups:new Map(),last:new Map(),totals:stats(),model:null};
 let lineNo=1,pending='',bytes=0;
 try{
  const decoder=new TextDecoder('utf-8',{fatal:true});
  const consume=line=>{readEvent(line,log);lineNo++};
  const max=8*1024*1024;
  for await(const chunk of chunks(file,bar,id)){
   if(id!==reading)return;
   let at=0;
   while(at<chunk.length){
    const end=chunk.indexOf(10,at),part=chunk.subarray(at,end<0?chunk.length:end);
    bytes+=part.length;
    if(bytes>max+1)throw new RangeError(w[13]);
    pending+=decoder.decode(part,{stream:true});
    if(end<0)break;
    if(bytes>max&&!pending.endsWith('\r'))throw new RangeError(w[13]);
    consume(pending+decoder.decode());pending='';bytes=0;
    at=end+1;
   }
  }
  if(id!==reading)return;
  if(bytes>max&&!pending.endsWith('\r'))throw new RangeError(w[13]);
  consume(pending+decoder.decode());
  if(!log.totals.count){$('logStatus').textContent=w[10];return}
  imported={totals:log.totals,groups:log.groups};
  $('events').value='';
  const summary=[w[7]+' '+number.format(log.events),w[8]+' '+number.format(log.events-log.totals.count-log.duplicates),w[9]+' '+number.format(log.duplicates)];
  if(log.failed)summary.push(sourceText[7]+' '+number.format(log.failed));
  $('logStatus').textContent=summary.join(' · ');
  update();
 }catch(e){
  if(id===reading)$('logStatus').textContent=(e instanceof RangeError?e.message:w[12])+' · '+w[17]+' '+lineNo;
 }finally{if(id===reading)busy(false)}
}
// 費率可在讀完檔案後調整。已知與未知快取分開累加，可直接計算費用上下限。
function priceGroup(model,s,totals){
 const rate=pricing.rates.get(model)??pricing.rates.get(null);
 if(!rate){s.missing=s.count;totals.missing+=s.count;return}
 const known=BigInt(s.base-s.c)*rate.input+BigInt(s.c)*rate.cached+BigInt(s.b)*rate.output;
 const uncached=BigInt(s.a-s.base)*rate.input,cached=BigInt(s.a-s.base)*rate.cached;
 s.low=known+(uncached<cached?uncached:cached);s.high=known+(uncached>cached?uncached:cached);
 s.unknown=uncached===cached?0:s.noCache;
 totals.low+=s.low;totals.high+=s.high;totals.unknown+=s.unknown;
}
let table='',generation=0;
function update(){
 generation++;
 let error='';
 const grouped=$('group').checked;
 const data=[],raw=$('manual').hidden?'':$('data').value;
 if(raw.length>65536||encoder.encode(raw).length>65536)error=t[17];
 else for(const [i,line] of raw.split(/\r?\n/).entries()){
  if(!line.trim())continue;
  if(data.length>=128){error=t[17];break}
  try{data.push(parseRow(JSON.parse(line),grouped))}catch{error=t[14]+' · '+(i+1);break}
 }
 if(error)data.length=0;
 if(!error)syncModels(imported?[...imported.groups.keys()].filter(Boolean):[...new Set(data.map(row=>row[4]).filter(Boolean))]);
 const totals=imported?{...imported.totals}:stats(),groups=new Map();
 if(imported)for(const [model,source] of imported.groups){
  const bucket={...source};
  if(pricing)priceGroup(model,bucket,totals);
  groups.set(model,bucket);
 }
 for(const row of data){
  if(pricing)row.push(quote(row));
  add(totals,row);
  if(grouped){
   const key=row[4];
   if(!groups.has(key))groups.set(key,stats());
   add(groups.get(key),row);
  }
 }
 const {a,b,c,base,reports,reasoning,covered,reasonReports}=totals;
 $('auditChoice').hidden=!totals.checked;
 const compare=totals.checked>0&&$('compare').checked;
 showCosts(totals,compare);
 const costColumns=!!pricing&&!compare;
 const headers=compare?[grouped?m[2]:'#',...(grouped?[audit[8]]:[]),...audit.slice(2,5),...(grouped?audit.slice(5,7):[])]:
  [...(grouped?modelColumns:columns),...(costColumns?fee.slice(10,12):[])];
 $('audit').hidden=!compare;
 $('audit').textContent=compare?
  [audit[8]+' '+totals.checked+' / '+totals.count,audit[5]+' '+totals.under,audit[6]+' '+totals.over,
   audit[7]+' '+number.format(totals.peak),audit[9]].join(' · '):'';
 $('detailTitle').textContent=grouped?m[1]:n[4];
 $('rows').closest('table').classList.toggle('models',grouped);
 $('headers').replaceChildren(...headers.map(text=>{
  const th=document.createElement('th');th.scope='col';th.textContent=text;return th;
 }));
 const fragment=document.createDocumentFragment(),lines=[headers.join('\t')];
 const auditRow=(name,s)=>[name,...(grouped?[s.checked]:[]),s.estimate,s.actual,s.actual-s.estimate,...(grouped?[s.under,s.over]:[])];
 const rows=grouped?Array.from(groups).sort(([,x],[,y])=>(y.a+y.b)-(x.a+x.b))
    .map(([key,s])=>compare?(s.checked?auditRow(key??m[4],s):[key??m[4],0,null,null,null,null,null]):modelRow(key??m[4],s)):
  data.flatMap(([x,y,z,r,,e,cost],i)=>compare?(e===null?[]:[[i+1,e,x,x-e]]):[[i+1,x,y,z,r,x+z,...(costColumns?priceCells(cost):[])]]);
 rows.forEach(values=>{
  const tr=document.createElement('tr');
  if(grouped)tr.style.setProperty('--share',100*(compare?(values[3]??0)/(totals.actual||1):values[6]/(a+b||1))+'%');
  values.forEach((v,j)=>{
   const cell=document.createElement(j?'td':'th');
   if(j)cell.dataset.label=headers[j];
   else cell.scope='row';
   cell.textContent=typeof v==='number'?number.format(v):v??'—';
   tr.append(cell);
  });
  fragment.append(tr);
  if(grouped&&/^[=+@\-]/.test(values[0]))values[0]="'"+values[0];
  lines.push(values.join('\t'));
 });
 $('rows').replaceChildren(fragment);
 $('sum').textContent=totals.count?number.format(a+b):'—';
 $('ratio').textContent=base?(100*c/base).toFixed(1)+'%':'—';
 $('records').textContent=totals.count+' '+n[5];
 $('share').textContent=covered?(100*reasoning/covered).toFixed(1)+'%':'—';
 $('reasonCoverage').textContent=n[2]+' '+reasonReports+' / '+totals.count;
 const fraction=(part,whole)=>number.format(part)+' / '+number.format(whole);
 $('cacheBase').textContent=reports?fraction(c,base):'—';
 $('reasonBase').textContent=reasonReports?fraction(reasoning,covered):'—';
 $('reasonCount').textContent=n[3]+' '+(reasonReports?number.format(reasoning):'—');
 $('input').textContent=t[7]+' '+number.format(a);
 $('output').textContent=t[9]+' '+number.format(b);
 $('coverage').textContent=t[12]+' '+reports+' / '+totals.count;
 $('in').style.width=(100*a/(a+b||1))+'%';
 $('out').style.width=(100*b/(a+b||1))+'%';
 $('status').textContent=error||(totals.count||$('manual').hidden?'':t[13]);
 $('copy').disabled=!totals.count;
 lines.push((compare?auditRow(t[10],totals):grouped?modelRow(t[10],totals):[t[10],a,reports?c:null,b,reasonReports?reasoning:null,a+b,...(costColumns?priceCells(totals):[])]).join('\t'));
 table=totals.count?lines.join('\n'):'';
}
$('compare').onchange=update;
$('group').onchange=update;
$('data').oninput=update;
$('reset').onclick=()=>{selectMode(false);clearRates();$('data').value='';update()};
$('exampleAudit').onclick=()=>{
 selectMode(false);
 $('compare').checked=true;
 $('data').value=[
  {model:'local-a',preflight_tokens:248,usage:{prompt_tokens:248,completion_tokens:18}},
  {model:'local-b',preflight_tokens:385,usage:{prompt_tokens:393,completion_tokens:21}},
  {model:'local-a',preflight_tokens:148,input_tokens:141,output_tokens:36},
  {model:'local-b',input_tokens:90,output_tokens:12}
 ].map(row=>JSON.stringify(row)).join('\n');
 update();
};
$('demo').onclick=()=>{
 selectMode(false);
 $('data').value=[
  {model:'agent-a',tokenUsage:{last:{inputTokens:1200,cachedInputTokens:960,outputTokens:240,reasoningOutputTokens:120}}},
  {model:'local-b',usage:{prompt_tokens:600,prompt_tokens_details:{cached_tokens:300},completion_tokens:180,completion_tokens_details:{reasoning_tokens:48}}},
  {model:'agent-a',input_tokens:800,output_tokens:120}
 ].map(row=>JSON.stringify(row)).join('\n');
 update();
};
$('copy').onclick=async()=>{
 const id=generation;
 try{await navigator.clipboard.writeText(table);if(id===generation)$('status').textContent=t[15]}
 catch{if(id===generation)$('status').textContent=t[16]}
};
update();
