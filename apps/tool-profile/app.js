'use strict';
const $ = id => document.getElementById(id);
const labels = {
 zh:'工具效能|載入範例|清除|複製表格|工具紀錄 · JSON|僅在本機分析，每組最多 512 筆，共 64 KiB|累計耗時|P95 耗時|失敗次數|工具耗時排行|使用範例或貼上工具紀錄，查看耗時分布。|工具|次數|已計時|失敗|中位數|P95|累計耗時|依累計耗時顯示前 12 種工具。長條表示占全部計時的比例。|資料格式或工具狀態無效|只統計目前這一頁|已複製表格|無法複製表格|項工具|累計時間包含並行呼叫，可能高於實際等待時間。|耗時以毫秒計，空白表示沒有讀值。|範例資料|資料超過上限|未具名|一般回傳|已驗證|失敗|結果未確認|未送出|執行中|僅提出要求',
 en:'Tool Performance|Example|Clear|Copy table|Tool records · JSON|Local only · 512 calls per set, 64 KiB total|Total time|P95 latency|Failures|Time by tool|Paste tool records or try the example to see timing data.|Tool|Calls|Timed|Failed|Median|P95|Total time|Top 12 by total time. Bars show the share of all recorded time.|Invalid record or tool status|This page only|Table copied|Copy failed|tools|Parallel calls overlap. Total time can exceed elapsed time.|Times in milliseconds. Blank cells indicate missing data.|Example data|Input exceeds limit|Unnamed|Returned|Verified|Failed|Unknown outcome|Not dispatched|Running|Requested only',
 ja:'ツールの性能|例を表示|クリア|表をコピー|ツールの記録 · JSON|端末内で処理 · 各組 512 件、合計 64 KiB|合計時間|P95 時間|失敗回数|ツール別の処理時間|記録を貼り付けるか、例を表示してください。|ツール|回数|計測済み|失敗|中央値|P95|合計時間|合計時間の上位 12 件。棒は全計測時間の割合です。|記録または状態が無効です|現在のページのみ|コピーしました|コピーできません|ツール|並列実行を含むため、合計時間が実時間を超える場合があります。|単位はミリ秒。空欄は未計測です。|サンプル|上限を超えました|名前なし|応答あり|検証済み|失敗|結果未確認|未送信|実行中|要求のみ',
 ko:'도구 성능|예시|지우기|표 복사|도구 기록 · JSON|로컬 분석 · 그룹당 512건, 총 64 KiB|누적 시간|P95 지연|실패 횟수|도구별 누적 시간|도구 기록을 붙여넣거나 예시를 확인하세요.|도구|횟수|측정|실패|중앙값|P95|누적 시간|누적 시간 상위 12개입니다. 막대는 전체 시간에서 차지하는 비율입니다.|기록 또는 상태가 잘못되었습니다|현재 페이지만 집계|복사했습니다|복사 실패|개 도구|병렬 실행을 포함하므로 누적 시간이 실제 시간보다 길 수 있습니다.|단위는 밀리초입니다. 빈칸은 측정값이 없습니다.|예시 데이터|입력 한도 초과|이름 없음|반환|확인됨|실패|결과 미확인|미전송|실행 중|요청만 있음'
};
const lang = navigator.language.split('-')[0];
const t = (labels[lang] || labels.en).split('|');
const states = ['returned','state_verified','failed','outcome_unknown','not_dispatched','running','requested'];
const cols = t.slice(11,18);
document.documentElement.lang = labels[lang] ? navigator.language : 'en';
document.title = t[0];
const snapshot=$('snapshot').content.textContent;
const snapshotLabel={zh:'對話快照',en:'Chat snapshot',ja:'会話の記録',ko:'대화 기록'}[lang]||'Chat snapshot';
const snapshotHint={zh:'開啟視窗時，此對話已儲存的工具紀錄',en:'Tool records saved in this chat when the window opened',ja:'ウィンドウを開いた時点で保存済みの記録',ko:'창을 열 때 이 대화에 저장된 도구 기록'}[lang]||'Tool records saved in this chat when the window opened';
$('current').textContent=snapshotLabel;
$('current').title=snapshotHint;
$('current').hidden=!snapshot;
['title','demo','reset','copy','source','hint','timeLabel','tailLabel','failLabel','heading','empty'].forEach((id,i) => $(id).textContent=t[i]);
$('caption').textContent=t[18];
$('data').placeholder='agenticos --tool-log --latest-question --profile-json';
function element(tag,text) {
  const node=document.createElement(tag);
  if(text!==undefined)node.textContent=text;
  return node;
}
for(const label of cols) {
  const th=element('th',label);
  th.scope='col';
  $('headers').append(th);
}
const num = new Intl.NumberFormat(document.documentElement.lang);
const fmt = n => n==null ? '—' : num.format(n);
const ms = n => n==null ? '—' : fmt(n)+' ms';
const compare = (a,b) => (a>b)-(a<b);
const orderLabels={
 zh:['工具排行','排序方式','顯示前 12 名','摘要只有原排行前 12 名。請貼入完整紀錄以切換排行。'],
 en:['Tool ranking','Rank by','Top 12','Only the original top 12 are available. Paste full records to change the ranking.'],
 ja:['ツール順位','並べ替え','上位 12 件','元の上位 12 件のみです。順位を変更するには全記録を貼り付けてください。'],
 ko:['도구 순위','정렬 기준','상위 12개','기존 상위 12개만 있습니다. 순위를 변경하려면 전체 기록을 붙여 넣으세요.']
};
const [heading,orderLabel,topLabel,limited]=orderLabels[lang]||orderLabels.en;
const order=$('rank'), modes=['duration','failures','calls','p95'], columns=[6,3,1,5];
$('heading').textContent=heading;
order.setAttribute('aria-label',orderLabel);
modes.forEach((mode,i)=>order.add(new Option(cols[columns[i]],mode)));
const score=(row,mode)=>mode==='failures'?row.status_counts.failed||0:
  mode==='calls'?row.total:mode==='p95'?row.p95_ms??-1:row.duration_sum_ms;
const rank = (a,b) => score(b,order.value)-score(a,order.value) || b.duration_sum_ms-a.duration_sum_ms || b.timed-a.timed || b.total-a.total ||
  compare(a.namespace||'',b.namespace||'') || compare(a.server||'',b.server||'') || compare(a.name,b.name);
function check(ok,msg=t[19]) { if(!ok) throw new Error(msg); }
function identifier(value) {
  check(typeof value==='string' && /^[A-Za-z0-9_.-]{1,128}$/.test(value));
  return value;
}
function integer(n,max=Number.MAX_SAFE_INTEGER) {
  check(Number.isSafeInteger(n) && n>=0 && n<=max);
  return n;
}
function validName(ns,server,name) {
  check([null,'cli','desktop','system','mcp','function'].includes(ns));
  if(ns==='mcp') identifier(server);
  else check(server===null);
  if(name!=='' || ns==='mcp' || ns==='function') identifier(name);
}
const streamLabels={
 zh:['串流範例','事件','串流不完整，僅統計已收到的資料','串流格式或呼叫識別碼有誤。請貼上完整 Codex JSONL 或單一 LocalAI SSE 回應。','僅有模型要求，沒有工具執行時間。','請先移除敏感內容。只在本機分析。'],
 en:['Stream examples','events','Partial stream. Only received data is counted.','Invalid stream or call ID. Paste Codex JSONL or one LocalAI SSE response.','Model requests only. No execution times.','Remove sensitive data first. Processed locally.'],
 ja:['ストリームの例','イベント','受信した範囲のみ集計します。','形式または識別子が無効です。Codex JSONL または LocalAI SSE の応答を 1 件貼り付けてください。','モデルからの要求のみ。実行時間はありません。','機密情報を除いてください。端末内で処理します。'],
 ko:['스트림 예시','이벤트','받은 데이터만 집계합니다.','형식이나 식별자가 잘못되었습니다. Codex JSONL 또는 LocalAI SSE 응답 하나를 붙여 넣으세요.','모델 요청만 포함하며 실행 시간은 없습니다.','민감한 정보는 제거하세요. 기기에서 처리합니다.']
};
const [examples,eventLabel,incomplete,badStream,requestedOnly,privacy]=streamLabels[lang]||streamLabels.en;
const streamNames=new Map([['codex_jsonl','Codex JSONL'],['localai_sse','LocalAI SSE']]);
$('examples').textContent=examples;
$('privacy').textContent=privacy;
$('source').textContent=t[4].replace('JSON','JSON / JSONL / SSE');
$('inputLabel').textContent=$('source').textContent;
const ssePrefix=/^(?:data|event|id|retry)?:/;
function streamId(s){
  check(typeof s==='string'&&s.length>0&&new TextEncoder().encode(s).length<=256);
  return s;
}
function mcpState(item) {
  check(item.type==='mcpToolCall' && ['completed','failed'].includes(item.status));
  return item.status==='failed'||item.error!=null||item.result?.isError===true?'failed':'returned';
}
// 同一呼叫只採一筆完成狀態。識別碼只在本次分析中使用。
function codex(input,add){
  const calls=new Map();
  let events=0,partial=false;
  for(const line of input.split('\n')){
    if(!line.trim())continue;
    const {method,params}=JSON.parse(line);
    check(typeof method==='string');
    events++;
    if(!['item/started','item/completed'].includes(method))continue;
    const item=params.item;
    check(typeof item.type==='string');
    if(item.type!=='mcpToolCall')continue;
    const key=JSON.stringify([params.threadId,params.turnId,item.id].map(streamId));
    const {server,tool}=item, prior=calls.get(key);
    const start=method==='item/started';
    if(start)check(item.status==='inProgress');
    const state=start?'running':mcpState(item),ms=start?null:item.durationMs??null;
    if(prior){
      check(prior.server===server&&prior.tool===tool);
      if(start)continue;
      if(prior.state!=='running')check(prior.state===state&&prior.ms===ms);
    }
    calls.set(key,{server,tool,state,ms});
    check(calls.size<=512,t[27]);
  }
  for(const c of calls.values()){
    add('mcp',c.server,c.tool,c.state,c.ms);
    if(c.state==='running')partial=true;
  }
  return {events,source:'codex_jsonl',partial};
}
// 每個選項有獨立的索引。忽略函式參數，不把片段當成已執行的工具。
function localAi(input,add){
  const calls=new Map(),finished=new Map();
  let events=0,done=false,response,packet='';
  const lines=input.trim().split(/\r\n?|\n/);
  lines.push('');
  for(const line of lines){
    if(line.startsWith('data:')){
      packet+=(packet?'\n':'')+line.slice(5).replace(/^ /,'');
      continue;
    }
    if(line){check(ssePrefix.test(line));continue}
    if(!packet)continue;
    check(!done);
    if(packet.trim()==='[DONE]'){done=true;packet='';continue}
    const data=JSON.parse(packet);
    packet='';
    events++;
    check(data.error==null&&Array.isArray(data.choices));
    if(data.id!=null&&data.id!==''){
      check(response==null||response===data.id);
      response=streamId(data.id);
    }
    for(const choice of data.choices){
      const n=integer(choice.index,4294967295),delta=choice.delta,reason=choice.finish_reason;
      check(delta==null?reason!=null:typeof delta==='object'&&!Array.isArray(delta));
      const parts=delta?.tool_calls??[];
      check(Array.isArray(parts));
      for(const part of parts){
        check(!finished.has(n)&&[undefined,null,'function',''].includes(part.type));
        const key=n+'/'+integer(part.index,4294967295),c=calls.get(key)??{n};
        if(part.id!=null&&part.id!==''){
          check(c.id==null||c.id===part.id);
          c.id=streamId(part.id);
        }
        const f=part.function;
        check(f==null||typeof f==='object'&&!Array.isArray(f));
        if(f?.name!=null&&f.name!==''){
          check(c.name==null||c.name===f.name);
          c.name=identifier(f.name);
        }
        calls.set(key,c);
        check(calls.size<=512,t[27]);
      }
      if(reason!=null&&reason!==''){
        const ok=reason==='tool_calls'||reason==='stop';
        check(typeof reason==='string'&&(!finished.has(n)||finished.get(n)===ok));
        finished.set(n,ok);
      }
    }
  }
  let partial=!done;
  for(const c of calls.values()){
    check(done||finished.has(c.n));
    if(finished.get(c.n)===false)partial=true;
    add('function',null,c.name,'requested',null);
  }
  return {events,source:'localai_sse',partial};
}
function parseInput(input){
  if(ssePrefix.test(input.trimStart()))return {stream:input};
  let data;
  try {data=JSON.parse(input)}
  catch(e){if(input.trim().includes('\n'))return {stream:input};throw e}
  return data?.method==='item/started'?{stream:JSON.stringify(data)}:data;
}
function readEvent(row,add) {
  if(row.method==='item/completed') {
    const item=row.params.item;
    add('mcp',item.server,item.tool,mcpState(item),item.durationMs);
  } else if(Array.isArray(row.choices)) {
    let found=false;
    for(const choice of row.choices) {
      const calls=choice.message.tool_calls;
      if(calls==null) continue;
      check(Array.isArray(calls));
      for(const call of calls) {
        check(call.type==='function');
        add('function',null,call.function.name,'requested',null);
        found=true;
      }
    }
    check(found);
  } else {
    const ns=row.namespace??null, local='name' in row, state=local?row.status:row.execution_state;
    check(ns!=='mcp'&&ns!=='function'&&state!=='requested');
    add(ns,null,local?row.name:row.tool,state,row.duration_ms);
  }
}
function metric() {
  return {total:0,status_counts:{},duration_sum_ms:0,times:[]};
}
function finish(m) {
  const a=m.times.sort((x,y)=>x-y);
  m.timed=a.length;
  m.p50_ms=a[Math.ceil(a.length*.5)-1]??null;
  m.p95_ms=a[Math.ceil(a.length*95/100)-1]??null;
  m.max_duration_ms=a[a.length-1]??null;
  delete m.times;
  return m;
}
// 只取報表中允許顯示的欄位。複製前不會展開其餘鍵值。
function verifyMetric(m) {
  integer(m.total);
  integer(m.timed,m.total);
  integer(m.duration_sum_ms);
  const counts=Object.entries(m.status_counts);
  check(counts.reduce((sum,[k,n])=>{check(states.includes(k));return sum+integer(n,m.total)},0)===m.total);
  for(const v of [m.p50_ms,m.p95_ms,m.max_duration_ms]) {
    if(m.timed)integer(v,4294967295);
    else check(v===null);
  }
  check(m.p50_ms<=m.p95_ms && m.p95_ms<=m.max_duration_ms && (m.timed?m.max_duration_ms<=m.duration_sum_ms:m.duration_sum_ms===0));
}
function summarize(data) {
  const mode=Object.hasOwn(data,'rank_by')?data.rank_by:'duration';
  check(modes.includes(mode));
  order.value=mode;
  if(data.format==='agenticos.tool-profile.v1') {
    verifyMetric(data);
    if(Object.hasOwn(data,'stream')){
      check(streamNames.has(data.stream.source));
      check(integer(data.stream.events)>0);
    }
    integer(data.tool_count,data.total);
    check(typeof data.partial==='boolean' && Array.isArray(data.tools) && data.tools.length===Math.min(data.tool_count,12));
    const extra=Object.hasOwn(data,'extra_tools')?data.extra_tools:[];
    check(Array.isArray(extra)&&extra.length<=36&&extra.length+data.tools.length<=data.tool_count);
    const tools=data.tools.concat(extra);
    for(const row of tools) {
      verifyMetric(row);
      validName(row.namespace,row.server,row.name);
      check(row.total>0 && row.total<=data.total && row.duration_sum_ms<=data.duration_sum_ms);
    }
    return {...data,tools,locked:data.tool_count>12&&!Object.hasOwn(data,'extra_tools')};
  }
  const fromStream=Object.hasOwn(data,'stream')&&!Object.hasOwn(data,'choices');
  check(!Object.hasOwn(data,'rank_by')||Array.isArray(data.entries)||fromStream);
  const rows=Array.isArray(data)?data:('entries' in data ? data.entries : [data]);
  check(Array.isArray(rows));
  check(rows.length<=512,t[27]);
  const all=metric(), groups=new Map();
  function add(ns,server,name,state,time) {
    check(all.total<512,t[27]);
    validName(ns,server,name);
    check(states.includes(state));
    if(time!=null) integer(time,4294967295);
    const key=[ns,server,name].join('/');
    if(!groups.has(key))groups.set(key,{namespace:ns,server,name,...metric()});
    for(const m of [all,groups.get(key)]) {
      m.total++;
      m.status_counts[state]=(m.status_counts[state]||0)+1;
      if(time!=null && !['not_dispatched','running','requested'].includes(state)) {
        m.times.push(time);
        m.duration_sum_ms+=time;
      }
    }
  }
  if(fromStream){
    try{
      check(!('entries' in data)&&typeof data.stream==='string');
      const input=data.stream.replace(/^\uFEFF/,'');
      const {partial,source,events}=(ssePrefix.test(input.trimStart())?localAi:codex)(input,add);
      check(all.total>0);
      all.stream={source,events};
      all.partial=partial;
    }catch(e){throw new Error(e.message===t[27]?t[27]:badStream)}
  }else{
    for(const row of rows)readEvent(row,add);
    all.partial=data.total>rows.length || data.offset>0 || data.next_cursor!=null;
  }
  all.tool_count=groups.size;
  all.tools=Array.from(groups.values(),finish);
  return finish(all);
}
function statusList(m,keys) {
  return keys.filter(k=>m.status_counts[k]).map(k=>t[29+states.indexOf(k)]+' '+fmt(m.status_counts[k])).join(' · ');
}
const texts={
 zh:['比較兩組','結束比較','基準','本次','增減','兩組皆有','僅本次','僅基準','比較範例','對調','前一頁','下一頁','依增減排序','請貼上兩組原始工具紀錄。已彙整的排行無法還原完整明細。','缺少計時的項目不計耗時差。','基準資料格式有誤','出現範圍','基準計時','本次計時'],
 en:['Compare','End comparison','Baseline','Current','Change','Both','Current only','Baseline only','Compare example','Swap','Previous','Next','Rank by change','Paste two original tool logs. Ranked reports may omit tools.','Time changes require measurements on both sides.','Invalid baseline','Presence','Baseline timed','Current timed'],
 ja:['比較する','比較を終了','基準','今回','差分','両方','今回のみ','基準のみ','比較例','入れ替え','前へ','次へ','差分順','元のツール記録を2組貼り付けてください。集計済みの順位表は使えません。','両方に計測値がある場合のみ時間差を表示します。','基準データが無効です','対象','基準の計測数','今回の計測数'],
 ko:['비교','비교 종료','기준','현재','변화','양쪽','현재만','기준만','비교 예시','바꾸기','이전','다음','변화순','원본 도구 기록 두 개를 붙여넣으세요. 집계된 순위표는 사용할 수 없습니다.','양쪽에 측정값이 있을 때만 시간 차이를 표시합니다.','기준 데이터 오류','대상','기준 측정 수','현재 측정 수']
};
const c=texts[lang]||texts.en;
const base=$('baseline'), input=$('data'), toggle=$('compare');
const measures=['duration_sum_ms','failed','total','p95_ms'];
const fields=['total','timed','failed','p50_ms','p95_ms','duration_sum_ms'];
const identifierOrder=(a,b)=>compare(a.namespace||'',b.namespace||'')||compare(a.server||'',b.server||'')||compare(a.name,b.name);
const delta=(a,b,k)=>k.endsWith('_ms')&&(a?.[k]==null||b?.[k]==null)?null:(b?.[k]??0)-(a?.[k]??0);
const signed=n=>n>0?'+'+fmt(n):fmt(n);
function stats(m){
  return {total:m.total,timed:m.timed,failed:m.status_counts.failed||0,p50_ms:m.p50_ms,
    p95_ms:m.p95_ms,duration_sum_ms:m.timed?m.duration_sum_ms:null};
}
function difference(a,b){
  const map=new Map();
  for(const [side,group] of [['baseline',a],['current',b]])for(const row of group.tools){
    const {namespace,server,name}=row, key=JSON.stringify([namespace,server,name]);
    if(!map.has(key))map.set(key,{namespace,server,name});
    map.get(key)[side]=stats(row);
  }
  return {comparison:true,baseline:stats(a),current:stats(b),partial:a.partial||b.partial,
    requested:[a,b].some(m=>m.total>0&&m.total===m.status_counts.requested),
    tools:Array.from(map.values()),offset:0};
}
function changeView(r){
  const key=measures[modes.indexOf(order.value)], label=cols[columns[modes.indexOf(order.value)]];
  const labels=[cols[0],c[16],c[2],c[3],c[4],c[17],c[18]];
  const diff=row=>delta(row.baseline,row.current,key);
  r.tools.sort((a,b)=>compare(diff(b)??-Infinity,diff(a)??-Infinity)||identifierOrder(a,b));
  $('heading').textContent=c[12];
  $('caption').textContent=c[12]+' · '+label;
  $('count').textContent=[r.partial?t[20]:'',fmt(r.tools.length)+' '+t[23]].filter(Boolean).join(' · ');
  $('note').textContent=[label+' · '+c[3]+' − '+c[2],c[14],r.requested?requestedOnly:''].filter(Boolean).join(' ');
  $('note').hidden=false;
  $('headers').replaceChildren(...labels.map((title,i)=>{
    const th=element('th',title);th.scope='col';
    if(i===4)th.setAttribute('aria-sort','descending');
    return th;
  }));
  const suffix=key.endsWith('_ms')?' ms':'';
  const format=(n,diff=false)=>n==null?'—':(diff?signed(n):fmt(n))+suffix;
  for(const [metric,id,detail] of [['duration_sum_ms','duration','coverage'],['p95_ms','p95','p50'],['failed','failed','pending']]){
    const a=r.baseline[metric],b=r.current[metric],v=delta(r.baseline,r.current,metric);
    const show=x=>metric==='failed'?fmt(x):ms(x);
    $(id).textContent=show(b);
    $(detail).textContent=c[2]+' '+show(a)+' · '+c[4]+' '+signed(v)+(metric!=='failed'&&v!=null?' ms':'');
  }
  $('failed').toggleAttribute('data-alert',r.current.failed>r.baseline.failed);
  const fragment=document.createDocumentFragment();
  const lines=[[cols[0],c[16],...fields.flatMap((k,i)=>[c[2],c[3],c[4]].map(s=>s+' '+cols[i+1]+(k.endsWith('_ms')?' (ms)':'')))]];
  for(const row of r.tools.slice(r.offset,r.offset+12)){
    const {baseline:a,current:b}=row, presence=a&&b?c[5]:b?c[6]:c[7];
    const tr=element('tr'),name=row.name||t[28];
    const scope=row.server?'mcp / '+row.server:row.namespace;
    const th=element('th',name);th.scope='row';
    if(scope)th.append(element('small',scope));
    tr.append(th);
    const v=diff(row);
    [presence,format(a?.[key]),format(b?.[key]),format(v,true),fmt(a?.timed),fmt(b?.timed)].forEach((value,i)=>{
      const td=element('td',value);
      td.dataset.label=labels[i+1];
      if(i===3){td.dataset.ranked='';if(v>0&&key!=='total')td.className='warn'}
      tr.append(td);
    });
    fragment.append(tr);
    const id=scope?scope+' / '+name:name;
    lines.push([id.startsWith('-')?"'"+id:id,presence,...fields.flatMap(k=>[a?.[k],b?.[k],delta(a,b,k)])]);
  }
  $('rows').replaceChildren(fragment);
  $('pager').hidden=r.tools.length<=12;
  $('previous').disabled=r.offset===0;
  $('next').disabled=r.offset+12>=r.tools.length;
  $('page').textContent=(r.offset+1)+'–'+Math.min(r.offset+12,r.tools.length)+' / '+r.tools.length;
  $('copy').disabled=!r.tools.length;
  tsv=lines.map(line=>line.join('\t')).join('\n');
  scrollArea.scrollTop=0;
}
function showBaseline(enabled){
  $('inputs').classList.toggle('paired',enabled);
  $('baseBox').hidden=$('pairActions').hidden=!enabled;
  $('inputLabel').classList.toggle('visually-hidden',!enabled);
  $('inputLabel').textContent=enabled?c[3]:t[4];
  toggle.textContent=enabled?c[1]:c[0];
  toggle.setAttribute('aria-expanded',String(enabled));
}
showBaseline(false);
$('baseLabel').textContent=c[2];
base.placeholder='JSON · Codex JSONL · LocalAI SSE';
for(const [id,i] of [['compareDemo',8],['swap',9],['previous',10],['next',11]])$(id).textContent=c[i];
toggle.onclick=()=>{
  const enable=$('baseBox').hidden;
  showBaseline(enable);
  $('editor').open=true;
  update();
  (enable?base:input).focus();
};
$('compareDemo').onclick=()=>{
  const records=values=>JSON.stringify(values.flatMap(([name,...times])=>times.map(duration_ms=>({
    namespace:'cli',name,duration_ms,status:duration_ms===480?'failed':'returned'
  }))),null,2);
  base.value=records([['table_query',60,90],['text_stats',12],['list_apps',215],['json_tools',18]]);
  input.value=records([['table_query',78,480],['text_stats',12],['list_apps',122],['calculate',4]]);
  update(true);
};
$('swap').onclick=()=>{[base.value,input.value]=[input.value,base.value];update()};
base.addEventListener('input',()=>update());
for(const [id,step] of [['previous',-12],['next',12]])$(id).onclick=()=>{
  currentReport.offset=Math.max(0,currentReport.offset+step);
  render(currentReport,sourceMessage);
};

const scrollArea=document.querySelector('.scroll');
let revision=0,tsv='',currentReport=null,sourceMessage='';
order.onchange=()=>{
  if(currentReport?.comparison)currentReport.offset=0;
  render(currentReport,sourceMessage);
};
function render(r,message,error=false) {
  currentReport=r;
  sourceMessage=message;
  ++revision;
  tsv='';
  const visible=r?.comparison?!!r.tools.length:!!r?.total;
  $('heading').textContent=heading;
  $('pager').hidden=true;
  Array.from($('headers').children).forEach((th,i)=>th.textContent=cols[i]);
  order.disabled=!visible||!!r.locked;
  const column=columns[modes.indexOf(order.value)];
  Array.from($('headers').children).forEach((th,i)=>{
    if(i===column)th.setAttribute('aria-sort','descending');
    else th.removeAttribute('aria-sort');
  });
  $('copy').disabled=!visible;
  $('empty').hidden=visible;
  scrollArea.hidden=!visible;
  const baseError=error&&message===c[15]&&!$('baseBox').hidden;
  input.setAttribute('aria-invalid',String(error&&!baseError));
  $('data').setAttribute('aria-describedby',error?'hint privacy status':'hint privacy');
  $('status').toggleAttribute('data-alert',error);
  $('status').textContent=message;
  base.setAttribute('aria-invalid',String(baseError));
  if(r?.comparison)return changeView(r);
  $('duration').textContent=ms(r?.timed?r.duration_sum_ms:null);
  $('coverage').textContent=visible?t[13]+' '+fmt(r.timed)+' / '+fmt(r.total):'';
  $('p95').textContent=ms(r?.p95_ms);
  $('p50').textContent=visible?t[15]+' '+ms(r.p50_ms):'';
  const failed=r?.status_counts.failed||0;
  $('failed').textContent=visible?fmt(failed):'—';
  $('failed').toggleAttribute('data-alert',failed>0);
  $('pending').textContent=visible?(statusList(r,states.slice(3))||statusList(r,states.slice(0,2))):'';
  const source=r?.stream?streamNames.get(r.stream.source)+' · '+fmt(r.stream.events)+' '+eventLabel:r?.partial?t[20]:'';
  $('count').textContent=visible?[source,fmt(r.tool_count)+' '+t[23]].filter(Boolean).join(' · '):'';
  $('note').hidden=!visible;
  const note=r?.locked?limited:r?.tool_count>12?topLabel+' · '+cols[column]+' · '+t[24]:t[24];
  $('note').textContent=[r?.stream&&r.partial?incomplete:'',r?.stream?.source==='localai_sse'?requestedOnly:note,
    r?.locked&&r.stream?.source==='localai_sse'?limited:''].filter(Boolean).join(' ');
  $('caption').textContent=heading+' · '+cols[column];
  const fragment=document.createDocumentFragment();
  if(visible) {
    const lines=[[cols[0],...cols.slice(1,4),...cols.slice(4).map(c=>c+' (ms)'),...states.filter(s=>s!=='failed').map(k=>t[29+states.indexOf(k)])]];
    for(const m of r.tools.sort(rank).slice(0,12)) {
      const tr=element('tr'), name=m.name||t[28];
      const th=element('th',name);
      th.scope='row';
      const scope=m.server?'mcp / '+m.server:m.namespace;
      const detail=statusList(m,states.slice(3));
      if(scope||detail) th.append(element('small',[scope,detail].filter(Boolean).join(' · ')));
      tr.append(th);
      const sum=m.timed?m.duration_sum_ms:null;
      const values=[m.total,m.timed,m.status_counts.failed||0,m.p50_ms,m.p95_ms,sum];
      values.forEach((v,i)=>{
        const share=i===5 && v!=null && r.duration_sum_ms ? Math.round(v*100/r.duration_sum_ms)+'%  ·  ' : '';
        const td=element('td',i<3?fmt(v):share+ms(v));
        td.dataset.label=cols[i+1];
        if(i+1===column)td.dataset.ranked='';
        if(i===2 && v)td.className='warn';
        if(i===5 && sum!=null && r.duration_sum_ms) {
          const bar=element('span'),fill=element('span');
          bar.className='track';
          bar.setAttribute('aria-hidden','true');
          fill.style.width=100*sum/r.duration_sum_ms+'%';
          bar.append(fill);
          td.append(bar);
        }
        tr.append(td);
      });
      fragment.append(tr);
      const id=scope?scope+' / '+name:name;
      lines.push([id.startsWith('-')?"'"+id:id,...values,...states.filter(s=>s!=='failed').map(k=>m.status_counts[k]||0)]);
    }
    tsv=lines.map(line=>line.join('\t')).join('\n');
  }
  $('rows').replaceChildren(fragment);
  scrollArea.scrollTop=0;
}
function update(example=false) {
  const raw=input.value, paired=!$('baseBox').hidden, reference=paired?base.value:'';
  try {
    if(!raw.trim()||(paired&&!reference.trim()))return render(null,paired?c[13]:t[25]);
    const encoder=new TextEncoder();
    check(raw.length+reference.length<=65536&&encoder.encode(raw).length+encoder.encode(reference).length<=65536,t[27]);
    const data=parseInput(raw.replace(/^\uFEFF/,''));
    const embedded=Object.hasOwn(data,'baseline');
    if(!paired&&!embedded){
      check(!Object.hasOwn(data,'comparison_offset'));
      return render(summarize(data),example?t[26]:t[25]);
    }
    if(embedded)check(Object.hasOwn(data,'entries')||Object.hasOwn(data,'stream'),c[13]);
    check(!data.format&&!(paired&&embedded),c[13]);
    let before;
    try {
      const text=paired?reference:data.baseline;
      const ref=typeof text==='string'?parseInput(text.replace(/^\uFEFF/,'')):text;
      check(!Object.hasOwn(ref,'baseline')&&!Object.hasOwn(ref,'format'));
      before=summarize(ref);
    } catch(e) {throw new Error(c[15])}
    const result=difference(before,summarize(data));
    if(Object.hasOwn(data,'comparison_offset'))result.offset=integer(data.comparison_offset,Math.max(0,result.tools.length-1));
    render(result,example?t[26]:t[25]);
  } catch(e) {
    render(null,[t[27],badStream,c[13],c[15]].includes(e.message)?e.message:t[19],true);
  }
}
$('data').addEventListener('input',()=>update());
function tryStream(lines){
  $('data').value=lines;
  update(true);
}
$('codexDemo').onclick=()=>{
  const event=(id,tool,status,durationMs)=>JSON.stringify({
    method:status==='inProgress'?'item/started':'item/completed',
    params:{threadId:'demo',turnId:'a',item:{type:'mcpToolCall',id,server:'workspace',tool,status,durationMs}}
  });
  tryStream([event('1','search','inProgress'),event('2','read','inProgress'),event('2','read','completed',88),
    event('1','search','failed',340),event('3','search','completed',160)].join('\n'));
};
$('localDemo').onclick=()=>{
  const chunk=(tool_calls,finish_reason=null)=>'data: '+JSON.stringify({choices:[{index:0,delta:{tool_calls},finish_reason}]});
  tryStream([chunk(['search','open'].map((name,index)=>({index,type:'function',function:{name,arguments:'{'}}))),
    chunk([0,1].map(index=>({index,function:{arguments:'}'}}))),chunk([],'tool_calls'),'data: [DONE]'].join('\n\n'));
};
$('demo').onclick=()=>{
  const entries=[];
  for(const [namespace,name,values] of [
    ['desktop','open_app',[340,450,288,512,270]],['cli','table_query',[96,128,58,110]],
    ['cli','json_tools',[42,37,58]],['desktop','list_apps',[23,45,null]]
  ]) for(const duration_ms of values) entries.push({name,namespace,status:duration_ms===128?'failed':'returned',duration_ms});
  $('editor').open=!$('baseBox').hidden;
  $('data').value=JSON.stringify({entries},null,2);
  update(true);
};
$('current').onclick=()=>{
  if(!snapshot) return;
  showBaseline(false);
  $('editor').open=false;
  $('data').value=snapshot;
  update();
  if(!$('copy').disabled)$('status').textContent=snapshotHint;
};
$('reset').onclick=()=>{
  base.value='';showBaseline(false);
  $('editor').open=true;
  order.value='duration';
  $('data').value='';
  update();
  $('data').focus();
};
$('copy').onclick=async()=>{
  const current=revision;
  try {
    await navigator.clipboard.writeText(tsv);
    if(current===revision)$('status').textContent=t[21];
  } catch {
    if(current===revision)$('status').textContent=t[22];
  }
};
update();
