'use strict';
const $=id=>document.getElementById(id);
const words={
 zh:'畫格分析|目標|範例|量測 3 秒|量測 WebView 動畫回呼間隔，或貼上桌面合成報告。超時次數無法直接換算為掉幀數。|中位數 · ms|最長 · ms|超出週期|週期內|超時|原始資料 · JSON|複製報告|分析|桌面合成至送出|WebView 回呼間隔|最長連續超時|量測中，請保持視窗可見|停止|請檢查 JSON、更新率與取樣值|資料已複製|已選取，請手動複製|範例資料|視窗已隱藏，量測取消|更新率未知|取樣序號|週期',
 en:'Frame Timing|Target|Example|Measure 3 s|Measure WebView callback intervals or paste a desktop report. Overruns do not indicate a dropped frame count.|Median · ms|Peak · ms|Over budget|Within budget|Over budget|Source · JSON|Copy report|Analyze|Desktop composition to submit|WebView intervals|Longest overrun streak|Measuring, keep this window visible|Stop|Check JSON, refresh rate and samples|Copied|Selected for manual copy|Example data|Measurement cancelled while hidden|Unknown refresh rate|Sample number|Budget',
 ja:'フレーム分析|目標|例|3 秒計測|WebView の描画間隔を計測するか、デスクトップのレポートを貼り付けます。超過数はフレーム落ちを示しません。|中央値 · ms|最大 · ms|周期超過|周期内|超過|入力 · JSON|コピー|分析|合成から送信まで|WebView の間隔|最長連続超過|計測中は画面を表示してください|停止|JSON、更新頻度と値を確認してください|コピーしました|選択範囲をコピーしてください|サンプル|非表示のため計測中止|更新頻度不明|サンプル番号|周期',
 ko:'프레임 분석|목표|예시|3초 측정|WebView 콜백 간격을 측정하거나 데스크톱 보고서를 붙여 넣으세요. 초과 횟수는 누락된 프레임 수와 다릅니다.|중앙값 · ms|최대 · ms|주기 초과|주기 이내|초과|원본 · JSON|복사|분석|합성부터 제출까지|WebView 간격|최장 연속 초과|측정 중 창을 열어 두세요|중지|JSON, 주사율과 값을 확인하세요|복사됨|선택 영역을 복사하세요|예시 데이터|창이 숨겨져 측정 취소|주사율 알 수 없음|샘플 번호|주기'
};
const lang=navigator.language.split('-')[0], t=(words[lang]||words.en).split('|');
document.documentElement.lang=words[lang]?navigator.language:'en';
document.title=t[0];
['title','rate','demo','record','hint','median','maximum','outside','normal','slow','input','copy','analyze'].forEach((id,i)=>$(id).textContent=t[i]);
const cursor=$('cursor'),plot=$('plot'),data=$('data'),hz=$('hz');
cursor.setAttribute('aria-label',t[24]);
let report=null,animation=null,edited=false;
const host=window.webkit?.messageHandlers?.documentEditor,desktop=$('desktop');
const labels=({
 zh:['讀取桌面','桌面取樣暫時無法使用，請稍後重試或貼上報告','最近的合成紀錄，含先前操作'],
 en:['Read desktop','Desktop samples unavailable. Retry or paste a report.','Recent submissions, including earlier activity'],
 ja:['デスクトップを読込','取得できません。再試行するかレポートを貼り付けてください。','過去の操作を含む直近の合成記録'],
 ko:['데스크톱 읽기','다시 시도하거나 보고서를 붙여 넣으세요.','이전 작업을 포함한 최근 합성 기록']
});
const desktopText=labels[lang]||labels.en;
desktop.hidden=!host;
desktop.textContent=desktopText[0];
desktop.onclick=async()=>{
 if(!host||desktop.disabled)return;
 const controls=[desktop,measure,$('demo'),$('record'),$('analyze'),data,hz,$('copy')];
 for(const el of controls)el.disabled=true;
 try{
  const input=JSON.parse(await host.postMessage('frame-samples'));
  if(input.source!=='desktop_submit')throw Error();
  load(input,desktopText[2],analyze(input));
 }catch{
  $('notice').textContent=desktopText[1];
 }finally{
  for(const el of controls)el.disabled=false;
  $('copy').disabled=edited||!report;
 }
};
const compareText=({
 zh:['設為基準','更新基準','清除基準','基準','取樣','本次 − 基準','來源或更新率不同，無法比較','超時比例','百分點'],
 en:['Set baseline','Replace baseline','Clear baseline','Baseline','samples','Current − baseline','Source or refresh rate differs','Overrun rate','pp'],
 ja:['基準に設定','基準を更新','基準を解除','基準','件','今回 − 基準','測定元または更新頻度が異なります','超過率','ポイント'],
 ko:['기준 설정','기준 변경','기준 삭제','기준','개','현재 − 기준','측정 대상 또는 주사율이 다릅니다','초과율','%p']
})[lang]||['Set baseline','Replace baseline','Clear baseline','Baseline','samples','Current − baseline','Source or refresh rate differs','Overrun rate','pp'];
let baseline=null;
const rawSeries=({source,refresh_millihertz,samples_us})=>({source,refresh_millihertz,samples_us});
const compatible=(a,b)=>a.source===b.source&&a.refresh_millihertz===b.refresh_millihertz;
const [differenceLabel,largestLabel]=({
 zh:['相鄰差值','最大差值'],en:['Adjacent difference','Largest change'],
 ja:['隣接差','最大差'],ko:['인접 차이','최대 차이']
})[lang]||['Adjacent difference','Largest change'];
const [tailLabel,nextSlow]=({
 zh:['最慢 5% 平均','跳至下一筆慢速取樣'],en:['Slowest 5% mean','Next slow sample'],
 ja:['遅い 5% の平均','次の遅いサンプルへ'],ko:['가장 느린 5% 평균','다음 느린 샘플']
})[lang]||['Slowest 5% mean','Next slow sample'];
function compare(now,base){
 if(!compatible(now,base))throw Error();
 const rate=v=>Math.round(v.over_budget*10000/v.count);
 const delta={baseline_count:base.count,over_budget_delta_bps:now.budget_us?rate(now)-rate(base):null};
 for(const k of ['p50','p95','p99','max'])delta[k+'_delta_us']=now[k+'_us']-base[k+'_us'];
 delta.slowest_5pct_mean_delta_us=now.slowest_5pct.mean_us-base.slowest_5pct.mean_us;
 delta.adjacent_p95_delta_us=now.adjacent&&base.adjacent?now.adjacent.p95_us-base.adjacent.p95_us:null;
 now.baseline=rawSeries(base);now.comparison=delta;
}
// 直接取各週期的整數微秒上限，避免 59.94 Hz 等更新率的累積捨入。
function periodIndex(us,hz){
 return us<=Math.floor(1e9/hz)?0:us<=Math.floor(2e9/hz)?1:us<=Math.floor(3e9/hz)?2:3;
}
function analyze({source,refresh_millihertz:r,samples_us:s,baseline:prior}){
 if(!['desktop_submit','webview_interval'].includes(source)||!Number.isInteger(r)||!(r===0||r>=1000&&r<=1000000)
    ||!Array.isArray(s)||!s.length||s.length>2048||s.some(v=>!Number.isInteger(v)||v<0||v>86400000000))throw Error();
 const sorted=s.slice().sort((a,b)=>a-b),n=s.length,p=q=>sorted[Math.ceil(n*q/100)-1];
 const budget=r?Math.floor(1e9/r):null;
 let over=0,longest=0,first=null,excess=0;
 const top=[];
 for(let i=0;r&&i<n;){
  if(s[i]<=budget){i++;continue}
  const start=i;
  let sum=0,peak=i;
  while(i<n&&s[i]>budget){
   if(s[i]>s[peak])peak=i;
   sum+=s[i++]-budget;
  }
  over+=i-start;excess+=sum;
  if(i-start>longest){longest=i-start;first=start+1}
  let rank=0;
  while(rank<top.length&&top[rank].excess_us>=sum)rank++;
  if(rank<5){
   if(top.length===5)top.pop();
   top.splice(rank,0,{start:start+1,end:i,peak_at:peak+1,excess_us:sum});
  }
 }
 const result={source,refresh_millihertz:r,samples_us:s,count:n,p50_us:p(50),p95_us:p(95),p99_us:p(99),max_us:p(100),
  peak_at:s.indexOf(p(100))+1,budget_us:budget,over_budget:r?over:null,longest_run:r?longest:null,run_start:first,
  excess_us:r?excess:null,top_overruns:r?top:null};
 const count=Math.ceil(n/20),cutoff_us=sorted[n-count];
 let total=0;
 for(let i=n-count;i<n;i++)total+=sorted[i];
 result.slowest_5pct={count,cutoff_us,mean_us:Math.round(total/count)};
 result.adjacent=null;
 if(n>1){
  let max_us=0,peak_at=2;
  // 沿用已完成分位數計算的陣列，保留原始樣本順序。
  for(let i=1;i<n;i++){
   const gap=Math.abs(s[i]-s[i-1]);
   sorted[i-1]=gap;
   if(gap>max_us){max_us=gap;peak_at=i+1}
  }
  sorted.length=n-1;sorted.sort((a,b)=>a-b);
  result.adjacent={p95_us:sorted[Math.ceil((n-1)*95/100)-1],max_us,peak_at};
 }
 result.period_counts=r?[0,0,0,0]:null;
 if(r)for(const us of s)result.period_counts[periodIndex(us,r)]++;
 if(prior!=null)compare(result,analyze(rawSeries(prior)));
 return result;
}
const ms=n=>(n/1000).toFixed(2);
const [totalLabel,jumpLabel]=({
 zh:['累計超時','跳到區段峰值'],en:['Total excess','Go to interval peak'],
 ja:['合計超過時間','区間のピークへ移動'],ko:['총 초과 시간','구간 최댓값으로 이동']
})[lang]||['Total excess','Go to interval peak'];
const periodText={
 zh:['週期','按一下跳到下一筆符合的取樣'],
 en:['cycles','Jump to the next matching sample'],
 ja:['周期','次の該当サンプルへ移動'],
 ko:['주기','다음 일치하는 샘플로 이동']
};
function periods(){
 const group=$('periods'),[unit,action]=periodText[lang]||periodText.en;
 group.replaceChildren();
 group.hidden=!report?.period_counts;
 if(group.hidden)return;
 group.setAttribute('aria-label',action);
 report.period_counts.forEach((count,i)=>{
  const button=document.createElement('button'),label=document.createElement('small');
  label.textContent=['≤ 1','1–2','2–3','> 3'][i]+' '+unit;
  button.append(label,String(count));
  button.style.setProperty('--share',(100*count/report.count)+'%');
  button.disabled=!count;
  button.title=label.textContent+' · '+count+' · '+action;
  button.setAttribute('aria-label',label.textContent+' · '+count+' · '+action);
  button.onclick=()=>{
   const {samples_us:s,count:n,refresh_millihertz:hz}=report;
   for(let j=0;j<n;j++){
    const index=(cursor.valueAsNumber+j)%n;
    if(periodIndex(s[index],hz)===i){cursor.value=index+1;draw();break}
   }
  };
  group.append(button);
 });
}
function intervals(){
 const group=$('intervals');
 group.replaceChildren();
 group.hidden=!report?.top_overruns?.length;
 if(group.hidden)return;
 const label=document.createElement('small');
 label.textContent=totalLabel+' '+ms(report.excess_us)+' ms';
 group.append(label);
 for(const v of report.top_overruns){
  const btn=document.createElement('button');
  btn.textContent='#'+v.start+(v.end===v.start?'':'–'+v.end)+'  +'+ms(v.excess_us)+' ms';
  btn.title=jumpLabel+' #'+v.peak_at;
  btn.setAttribute('aria-label',btn.textContent+' · '+btn.title);
  btn.onclick=()=>{cursor.value=v.peak_at;draw()};
  group.append(btn);
 }
}
// 只在載入報告時計算位置。先預留所有較慢的取樣，同值時取最早者。
const slowPositions=[];
$('slowest').onclick=()=>{
 if(!slowPositions.length)return;
 cursor.value=slowPositions.find(i=>i>cursor.valueAsNumber)??slowPositions[0];
 draw();
};
function adjacentView(){
 slowPositions.length=0;
 const pair=report?.adjacent;
 $('variation').hidden=!pair;
 if(!pair)return;
 const {count,cutoff_us,mean_us}=report.slowest_5pct;
 let ties=count;
 for(const v of report.samples_us)if(v>cutoff_us)ties--;
 report.samples_us.forEach((v,i)=>{
  if(v>cutoff_us)slowPositions.push(i+1);
  else if(v===cutoff_us&&ties){slowPositions.push(i+1);ties--}
 });
 $('slowest').textContent=tailLabel+' · '+ms(mean_us)+' ms';
 $('slowest').title=nextSlow+' ('+count+' / '+report.count+')';
 $('difference').textContent=differenceLabel+' P95 · '+ms(pair.p95_us)+' ms';
 $('jump-pair').textContent=largestLabel+' '+ms(pair.max_us)+' ms · #'+(pair.peak_at-1)+' → #'+pair.peak_at;
}
$('jump-pair').onclick=()=>{if(report?.adjacent){cursor.value=report.adjacent.peak_at;draw()}};
function draw(){
 const scale=Math.min(window.devicePixelRatio||1,2),w=plot.clientWidth,h=plot.clientHeight;
 if(!w||!h)return;
 const pw=Math.round(w*scale),ph=Math.round(h*scale);
 if(plot.width!==pw)plot.width=pw;
 if(plot.height!==ph)plot.height=ph;
 const g=plot.getContext('2d');
 g.setTransform(scale,0,0,scale,0,0);g.clearRect(0,0,w,h);g.setLineDash([]);
 if(!report)return;
 const {samples_us:s,count:n,max_us:peak,budget_us:b}=report;
 const pos=cursor.valueAsNumber-1,css=getComputedStyle(plot),color=k=>css.getPropertyValue('--'+k).trim();
 const top=Math.max(1,peak,b||0)*1.15,y=v=>h-v/top*h,dx=w/n;
 if(b){
  const selected=periodIndex(s[pos],report.refresh_millihertz);
  [...$('periods').children].forEach((el,i)=>el.setAttribute('aria-current',String(i===selected)));
 }
 report.top_overruns?.forEach((v,i)=>{
  const active=pos>=v.start-1&&pos<v.end;
  $('intervals').children[i+1].setAttribute('aria-pressed',String(active));
  if(active){
   g.fillStyle=color('slow');g.globalAlpha=.12;
   g.fillRect((v.start-1)*dx,0,Math.max(1,(v.end-v.start+1)*dx),h);g.globalAlpha=1;
  }
 });
 if(report.adjacent){
  $('slowest').setAttribute('aria-pressed',String(slowPositions.includes(pos+1)));
  $('jump-pair').setAttribute('aria-pressed',String(pos+1===report.adjacent.peak_at));
  const diff=s[pos]-s[pos-1];
  $('pair').textContent=pos?'#'+pos+' → #'+(pos+1)+' · '+ms(s[pos-1])+' → '+ms(s[pos])+' ms ('+(diff>0?'+':'')+ms(diff)+' ms)':'';
  if(pos){g.fillStyle=color('accent');g.globalAlpha=.12;g.fillRect((pos-1)*dx,0,Math.max(2,2*dx),h);g.globalAlpha=1}
 }
 g.fillStyle=color('line');for(let i=1;i<=4;i++)g.fillRect(0,h*i/4-1,w,1);
 const slow=color('slow'),bar=color('bar');
 let priorColor;
 s.forEach((v,i)=>{const ink=b&&v>b?slow:bar;if(ink!==priorColor){g.fillStyle=ink;priorColor=ink}g.fillRect(i*dx,y(v),Math.max(dx-1,1),Math.max(1,h-y(v)))});
 if(b){g.strokeStyle=color('muted');g.setLineDash([4,3]);g.beginPath();g.moveTo(0,y(b));g.lineTo(w,y(b));g.stroke()}
 g.fillStyle=color('accent');g.fillRect(Math.min(w-2,(pos+.5)*dx),0,2,h);
 $('sample').textContent='#'+(pos+1)+' / '+n+' · '+ms(s[pos])+' ms'+(b?'   ·   '+t[25]+' '+ms(b)+' ms':'');
}
function changes(){
 const box=$('changes'),label=$('basis');
 box.replaceChildren();box.hidden=true;
 $('pin').disabled=edited||!report;
 $('pin').textContent=compareText[baseline?1:0];
 $('forget').hidden=!baseline;$('forget').textContent=compareText[2];
 label.textContent='';
 if(!baseline)return;
 label.textContent=compareText[3]+' · '+t[baseline.source==='desktop_submit'?13:14]+' · '+(baseline.refresh_millihertz?baseline.refresh_millihertz/1000+' Hz':t[23])+' · '+baseline.count+' '+compareText[4];
 if(edited||!report)return;
 if(!compatible(report,baseline)){label.textContent+=' · '+compareText[6];return}
 compare(report,baseline);
 label.textContent+=' · '+compareText[5];
 box.hidden=false;
 const diff=report.comparison;
 function cell(title,value,unit){
  const el=document.createElement('div'),caption=document.createElement('small'),number=document.createElement('strong');
  caption.textContent=title;
  number.textContent=value===null?'—':(value>0?'+':'')+value.toFixed(2)+' '+unit;
  if(value)number.className=value>0?'worse':'better';
  el.append(caption,number);box.append(el);
 }
 for(const k of ['p50','p95','p99','max'])cell(k==='max'?t[6]:k.toUpperCase(),diff[k+'_delta_us']/1000,'ms');
 cell(tailLabel,diff.slowest_5pct_mean_delta_us/1000,'ms');
 cell(differenceLabel+' P95',diff.adjacent_p95_delta_us===null?null:diff.adjacent_p95_delta_us/1000,'ms');
 cell(compareText[7],diff.over_budget_delta_bps===null?null:diff.over_budget_delta_bps/100,compareText[8]);
}
$('pin').onclick=()=>{baseline=analyze(rawSeries(report));changes()};
$('forget').onclick=()=>{
 baseline=null;
 if(report){delete report.baseline;delete report.comparison}
 if(report&&!edited)data.value=JSON.stringify(rawSeries(report));
 changes();
};
function show(input,note='',validated){
 edited=false;
 try{
  report=validated||analyze(input);
  if(report.baseline)baseline=analyze(report.baseline);
  cursor.max=report.count;cursor.value=report.peak_at;
  $('source').textContent=t[report.source==='desktop_submit'?13:14];
  for(const key of ['p50','p95','max'])$(key).textContent=ms(report[key+'_us']);
  $('over').textContent=report.over_budget===null?'—':report.over_budget+' / '+report.count;
  $('run').textContent=report.budget_us?t[15]+' '+report.longest_run+(report.run_start?' · #'+report.run_start:''):t[23];
  $('notice').textContent=(note?note+' · ':'')+'P99 '+ms(report.p99_us)+' ms';
  if(![...hz.options].some(o=>+o.value===input.refresh_millihertz/1000)){
   hz.querySelector('[data-custom]')?.remove();
   const o=new Option(input.refresh_millihertz?input.refresh_millihertz/1000:'—',input.refresh_millihertz/1000);
   o.dataset.custom='';hz.add(o);
  }
  hz.value=String(input.refresh_millihertz/1000);
 }catch{
  report=null;
  for(const id of ['p50','p95','max','over','source','run','sample'])$(id).textContent='—';
  $('notice').textContent=t[18];
 }
 cursor.disabled=$('copy').disabled=!report;changes();periods();intervals();adjacentView();draw();
}
function load(input,note,validated){
 data.value=JSON.stringify(input);show(input,note,validated);
}
$('demo').onclick=()=>load({source:'webview_interval',refresh_millihertz:60000,samples_us:Array.from({length:72},(_,i)=>[14,35,36,37,58].includes(i)?25500+i*190:12200+(i*1759)%4200)},t[21]);
$('analyze').onclick=()=>{let input;try{input=JSON.parse(data.value)}catch{}show(input)};
data.oninput=()=>{edited=true;$('copy').disabled=true;changes()};
hz.onchange=()=>{if(report&&!edited)load({source:report.source,refresh_millihertz:Math.round(+hz.value*1000),samples_us:report.samples_us})};
cursor.oninput=draw;
plot.onclick=e=>{if(report){cursor.value=Math.floor(e.offsetX*report.count/plot.clientWidth)+1;draw()}};
window.addEventListener('resize',draw);
function stop(){
 if(animation!==null)cancelAnimationFrame(animation);
 animation=null;$('progress').style.transform='scaleX(0)';$('record').textContent=t[3];
 for(const e of [desktop,measure,$('demo'),$('analyze'),data,hz])e.disabled=false;
 $('copy').disabled=edited||!report;$('notice').textContent='';
}
$('record').onclick=()=>{
 if(animation!==null){stop();return}
 for(const e of [desktop,measure,$('demo'),$('analyze'),data,hz,$('copy')])e.disabled=true;
 $('record').textContent=t[17];$('notice').textContent=t[16];
 const samples=[];let start,last;
 function tick(now){
  if(start===undefined)start=now;
  else if(now>last)samples.push(Math.round((now-last)*1000));
  last=now;
  $('progress').style.transform='scaleX('+Math.min(1,(now-start)/3000)+')';
  if(now-start<3000&&samples.length<2048)animation=requestAnimationFrame(tick);
  else{stop();load({source:'webview_interval',refresh_millihertz:Math.round(+hz.value*1000),samples_us:samples})}
 }
 animation=requestAnimationFrame(tick);
};
document.addEventListener('visibilitychange',()=>{if(document.hidden&&animation!==null){stop();$('notice').textContent=t[22]}});
$('copy').onclick=async()=>{
 const value=JSON.stringify(report);
 if(edited||!report)return;
 try{
  if(host){if(await host.postMessage('clip\n'+value)!=='OK')throw Error()}
  else await navigator.clipboard.writeText(value);
  $('notice').textContent=t[19]
 }
 catch{if(edited||JSON.stringify(report)!==value)return;data.value=value;data.focus();data.select();$('notice').textContent=t[20]}
};

// 獨立保留傳輸快照，避免覆蓋使用者正在分析的畫格資料。
const transferLabels={
 zh:'畫格傳輸與記憶體|同步量測 1 秒|複製傳輸資料|量測中…|無法取樣，請保持視窗在前景再試。|瀏覽器|尚無可取樣的畫面|工作階段已變更，請重新量測|DMA-BUF 匯入 / 拒絕|軟體畫格 / 差分|軟體傳輸量|解碼緩衝區|更新批次 / 重繪通知|更新像素|畫布與前幀|解碼暫存|傳輸次數不代表螢幕 FPS。緩衝區不含 GPU 記憶體。|複製失敗，請重試。|可見視窗 / 已連接|可見|隱藏',
 en:'Frame transfer and memory|Sample both · 1 s|Copy transfer data|Sampling…|Keep this window in front and retry.|Browser|No frame available|Session changed. Sample again.|DMA-BUF imports / rejects|CPU frames / deltas|CPU payload|Decode buffers|Batches / redraws|Updated pixels|Current + previous frame|Decode scratch|Transfers do not measure display FPS. Buffers exclude GPU memory.|Copy failed. Retry.|Visible / attached|Visible|Hidden',
 ja:'フレーム転送とメモリ|同時計測 1 秒|転送情報をコピー|計測中…|前面で再試行してください。|ブラウザ|表示データなし|セッション変更。再計測してください。|DMA-BUF 取込 / 拒否|CPU フレーム / 差分|CPU 転送量|デコードバッファ|更新 / 再描画通知|更新ピクセル|現在と直前の画面|一時バッファ|転送は画面 FPS を示しません。GPU メモリは含みません。|コピーに失敗しました。|表示 / 接続|表示|非表示',
 ko:'프레임 전송과 메모리|동시 측정 1초|전송 정보 복사|측정 중…|창을 앞에 두고 다시 시도하세요.|브라우저|표시할 프레임 없음|세션 변경. 다시 측정하세요.|DMA-BUF 가져오기 / 거부|CPU 프레임 / 차분|CPU 전송량|디코딩 버퍼|업데이트 / 다시 그리기|변경 픽셀|현재 및 이전 화면|임시 버퍼|전송 횟수는 화면 FPS가 아닙니다. GPU 메모리는 제외됩니다.|복사 실패|표시 / 연결|표시|숨김'
};
const u=(transferLabels[lang]||transferLabels.en).split('|');
const payloadLabels={
 zh:['跨列差分幀 / 傳輸量','與完整畫格相比少傳'],
 en:['Row deltas / payload','Saved vs. full frames'],
 ja:['行差分フレーム / 転送量','全画面転送との差'],
 ko:['행 차분 프레임 / 전송량','전체 프레임 대비 절감']
};
u.push(...(payloadLabels[lang]||payloadLabels.en));
const memoryLabels={
 zh:['背景畫布回收','起始','結束','無背景畫布','保留'],
 en:['Hidden canvas reclaimed','Start','End','No hidden canvas','Retained'],
 ja:['背景キャンバスの回収','開始','終了','背景キャンバスなし','保持'],
 ko:['숨긴 캔버스 회수','시작','종료','숨긴 캔버스 없음','유지']
};
const measure=$('measure'),transferCopy=$('transferCopy'),note=$('transferNote');
let snapshot=null;
$('transfer').hidden=!host;
$('transferTitle').textContent=u[0];measure.textContent=u[1];transferCopy.textContent=u[2];note.textContent=u[16];
function channel(name,subtitle,rows){
 const el=document.createElement('article'),list=document.createElement('dl');
 function append(parent,tag,text){
  const child=document.createElement(tag);child.textContent=text;parent.append(child);
 }
 append(el,'b',name);append(el,'small',subtitle);
 for(const [key,value] of rows){append(list,'dt',u[key]);append(list,'dd',value)}
 el.append(list);return el;
}
const transferBytes=n=>n<1024?n+' B':n<1048576?(n/1024).toFixed(1)+' KiB':(n/1048576).toFixed(2)+' MiB';
function canvasMemory(parent,sample){
 // 舊版桌面可能沒有背景畫布計數。保留「無資料」和「沒有隱藏畫布」的區別。
 if(!sample||sample.hidden_canvas_bytes_start==null||sample.hidden_canvas_bytes_end==null)return;
 const [title,start,end,empty,held]=memoryLabels[lang]||memoryLabels.en;
 const group=document.createElement('div'),heading=document.createElement('strong');
 group.className='canvasMemory';heading.textContent=title;group.append(heading);
 for(const [suffix,label] of [['start',start],['end',end]]){
  const capacity=sample['hidden_canvas_bytes_'+suffix],released=sample['reclaimed_canvas_bytes_'+suffix];
  if(!Number.isSafeInteger(capacity)||!Number.isSafeInteger(released)||released<0||released>capacity)throw Error();
  const row=document.createElement('div'),at=document.createElement('span'),details=document.createElement('span');
  at.textContent=label;
  if(capacity){
   const rate=sample['reclaimed_canvas_bps_'+suffix]??Math.round(released*10000/capacity);
   const text=(rate/100).toFixed(2)+'%';
   details.textContent=transferBytes(released)+' / '+transferBytes(capacity)+' · '+text;
   const meter=document.createElement('meter');
   meter.max=capacity;meter.value=released;
   meter.setAttribute('aria-label',title+' · '+label);
   meter.setAttribute('aria-valuetext',details.textContent);
   const retained=document.createElement('small');
   retained.textContent=held+' '+transferBytes(capacity-released);
   row.append(at,details,meter,retained);
  }else{details.textContent=empty;row.append(at,details)}
  group.append(row);
 }
 parent.append(group);
}
function transferView({webview:w,browser:b,browser_state:state}){
 const bytes=transferBytes;
 const pair=(a,b)=>a+' / '+b;
 if(!w||!['sampled','unavailable','changed'].includes(state)||(state==='sampled')!==!!b)throw Error();
 const web=channel('WebView',w.elapsed_ms+' ms',[
  [18,pair(w.visible_end,w.attached_end)],[8,pair(w.dma_imports,w.dma_rejections)],
  [9,pair(w.raw_frames+w.rle_frames+w.delta_frames,w.delta_frames)],
  [10,bytes(w.cpu_payload_bytes)],
  ...(w.cpu_full_frame_bytes==null?[]:[
   [21,pair(w.row_delta_frames,bytes(w.row_delta_bytes))],
   [22,w.cpu_full_frame_bytes?bytes(w.cpu_saved_bytes)+' · '+(100*w.cpu_saved_bytes/w.cpu_full_frame_bytes).toFixed(1)+'%':'—']
  ]),[11,bytes(w.decode_buffer_bytes_end)]]);
 const browser=b?channel(b.app,b.elapsed_ms+' ms · '+u[b.visible_end?19:20],[
  [12,pair(b.update_batches,b.redraw_notifications)],[13,b.updated_pixels.toLocaleString()],
  [14,bytes(b.frame_buffer_bytes_end+b.previous_frame_bytes_end)],[15,bytes(b.scratch_bytes_end)]])
  :channel(u[5],u[state==='changed'?7:6],[]);
 canvasMemory(web,w);canvasMemory(browser,b);
 $('channels').replaceChildren(web,browser);$('channels').hidden=false;
}
measure.onclick=async()=>{
 if(!host||measure.disabled||animation!==null)return;
 measure.disabled=transferCopy.disabled=$('record').disabled=desktop.disabled=true;
 note.textContent=u[3];
 try{
  const next=JSON.parse(await host.postMessage('frame-transfer'));
  transferView(next);snapshot=next;transferCopy.hidden=false;
  note.textContent=new Date().toLocaleTimeString()+' · '+u[16];
 }catch{note.textContent=u[4]}
 finally{measure.disabled=transferCopy.disabled=$('record').disabled=desktop.disabled=false}
};
transferCopy.onclick=async()=>{
 const value=snapshot;
 if(!value||transferCopy.disabled)return;
 try{
  if(await host.postMessage('clip\n'+JSON.stringify(value))!=='OK')throw Error();
  if(value===snapshot&&!measure.disabled)note.textContent=t[19];
 }catch{if(value===snapshot&&!measure.disabled)note.textContent=u[17]}
};
$('demo').click();
