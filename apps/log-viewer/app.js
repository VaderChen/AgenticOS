'use strict';
(()=>{
const words={
 zh:'日誌檢視器|範例|清空|貼上文字或 JSON Lines 日誌。僅在本機分析，請先移除敏感資料。|前後各幾行|複製本頁 JSON|行號|層級|內容|上一頁|下一頁|找不到符合的行|搜尋原文…|全部|錯誤|警告|資訊|除錯|其他|已複製本頁|請手動複製選取內容|請求上限為 48 KiB、4096 行|符合|範例資料',
 en:'Log Viewer|Example|Clear|Paste text or JSON Lines logs. Processed locally. Remove sensitive data first.|Context lines|Copy page JSON|Line|Level|Content|Previous|Next|No matching lines|Search log…|All|Error|Warn|Info|Debug|Other|Page copied|Copy the selected text manually|Maximum 48 KiB and 4096 lines|Matches|Example data',
 ja:'ログビューア|例|クリア|テキストまたは JSON Lines を貼り付けます。ローカルで解析します。機密情報を除いてください。|前後の行数|ページの JSON をコピー|行番号|レベル|内容|前へ|次へ|該当する行がありません|ログを検索…|すべて|エラー|警告|情報|デバッグ|その他|コピーしました|選択範囲をコピーしてください|上限は 48 KiB、4096 行です|一致|サンプル',
 ko:'로그 뷰어|예시|지우기|텍스트 또는 JSON Lines를 붙여 넣으세요. 로컬에서 분석합니다. 민감한 정보는 먼저 삭제하세요.|앞뒤 줄 수|페이지 JSON 복사|행|수준|내용|이전|다음|일치하는 행이 없습니다|로그 검색…|전체|오류|경고|정보|디버그|기타|복사했습니다|선택한 내용을 복사하세요|최대 48 KiB, 4096행|일치|예시 데이터'
};
const $=id=>document.getElementById(id),lang=navigator.language.split('-')[0],t=(words[lang]||words.en).split('|');
document.documentElement.lang=words[lang]?navigator.language:'en';document.title=t[0];
['title','demo','clear','hint','around','copy','line','level','content','prev','next','empty'].forEach((id,i)=>$(id).textContent=t[i]);
$('query').placeholder=t[12];$('query').setAttribute('aria-label',t[12]);$('levels').setAttribute('aria-label',t[7]);
const filters={zh:['排除關鍵字…','從最新開始'],en:['Exclude text…','Newest page first'],ja:['除外する語句…','最新ページから'],ko:['제외할 단어…','최신 페이지부터']};
const [omitLabel,latestLabel]=filters[lang]||filters.en;
$('exclude').placeholder=omitLabel;$('exclude').setAttribute('aria-label',omitLabel);
$('latest').textContent=latestLabel;
const levels=['all','error','warn','info','debug','other'],limit=20;
const lower=s=>s.replace(/[A-Z]/g,c=>c.toLowerCase());
function severity(word){
 const key=lower(word);
 if(['emerg','alert','fatal','critical','crit','error','err','panic'].includes(key))return 'error';
 if(['warning','warn'].includes(key))return 'warn';
 if(['info','notice'].includes(key))return 'info';
 return ['debug','trace'].includes(key)?'debug':'other';
}
const fieldWords={
 zh:'JSON 欄位|存在|缺少|文字等於|文字包含|數值等於|欄位值|清除條件|請確認 JSON 路徑及比對值',
 en:'JSON field|Exists|Missing|Text equals|Text contains|Number equals|Field value|Reset field|Check JSON pointer and value',
 ja:'JSON 項目|存在|なし|文字列が一致|文字列を含む|数値が一致|値|条件を解除|JSON パスと値を確認してください',
 ko:'JSON 필드|있음|없음|문자열 일치|문자열 포함|숫자 일치|필드 값|조건 지우기|JSON 경로와 값을 확인하세요'
};
const f=(fieldWords[lang]||fieldWords.en).split('|');
const path=$('field-path'),mode=$('field-mode'),value=$('field-value'),toggle=$('field-toggle'),bar=$('field-bar');
toggle.textContent=f[0];path.setAttribute('aria-label',f[0]);mode.setAttribute('aria-label',f[0]);
value.placeholder=f[6];value.setAttribute('aria-label',f[6]);$('field-reset').textContent=f[7];
['exists','missing','equals','contains','number'].forEach((m,i)=>mode.add(new Option(f[i+1],m)));
const rangeWords={
 zh:'數值大於|數值大於等於|數值小於|數值小於等於|數值介於（含兩端）|下限|上限',
 en:'Greater than|At least|Less than|At most|Between (inclusive)|Minimum|Maximum',
 ja:'より大きい|以上|より小さい|以下|範囲内（両端を含む）|下限|上限',
 ko:'초과|이상|미만|이하|범위 내 (양 끝 포함)|최솟값|최댓값'
};
const ranges=(rangeWords[lang]||rangeWords.en).split('|'),upper=$('field-upper');
['gt','gte','lt','lte','between'].forEach((m,i)=>mode.add(new Option(ranges[i],m)));
upper.placeholder=ranges[6];upper.setAttribute('aria-label',ranges[6]);
const groupWords={
 zh:'＋ 新增條件|全部符合|任一符合|移除條件|比對方式',
 en:'＋ Add filter|Match all|Match any|Remove filter|Match mode',
 ja:'＋ 条件を追加|すべて一致|いずれか一致|条件を削除|一致条件',
 ko:'＋ 조건 추가|모두 일치|하나라도 일치|조건 삭제|일치 방식'
};
const g=(groupWords[lang]||groupWords.en).split('|');
const rules=$('field-rules'),add=$('field-add'),join=$('field-join');
add.textContent=g[0];join.setAttribute('aria-label',g[4]);
join.add(new Option(g[1],'all'));join.add(new Option(g[2],'any'));
join.onchange=()=>{offset=0;draw()};
function fieldInputs(row){
 const [,mode,value,upper]=row.children;
 value.hidden=mode.selectedIndex<2;
 upper.hidden=mode.value!=='between';
 value.placeholder=upper.hidden?f[6]:ranges[5];
 value.setAttribute('aria-label',value.placeholder);
}
function updateRules(){
 join.hidden=rules.childElementCount===1;
 add.disabled=rules.childElementCount>=8;
 offset=0;draw();
}
add.onclick=()=>{
 if(add.disabled)return;
 const row=rules.firstElementChild.cloneNode(true);
 for(const node of row.children){node.removeAttribute('id');node.value=''}
 row.children[1].selectedIndex=0;fieldInputs(row);
 const remove=cell('button','×');
 remove.title=g[3];remove.setAttribute('aria-label',g[3]);
 remove.onclick=()=>{row.remove();updateRules();add.focus()};
 row.append(remove);rules.append(row);updateRules();row.firstElementChild.focus();
};
rules.onchange=e=>{
 if(e.target.tagName!=='SELECT')return;
 const row=e.target.parentElement;
 fieldInputs(row);offset=0;draw();if(!row.children[2].hidden)row.children[2].focus();
};
const measureWords={
 zh:'數值統計|樣本|略過|最小|P50|P95|最大',
 en:'Statistics|Samples|Skipped|Min|P50|P95|Max',
 ja:'数値統計|件数|対象外|最小|P50|P95|最大',
 ko:'수치 통계|표본|제외|최소|P50|P95|최대'
};
const measure=(measureWords[lang]||measureWords.en).split('|');
$('stats-label').textContent=measure[0];
const bucketWords={
 zh:['分組欄位','組數','其他行','略過行','筆數','複製摘要'],
 en:['Group by','Groups','Other rows','Skipped rows','Count','Copy summary'],
 ja:['グループ化','グループ数','その他の行','対象外の行','件数','概要をコピー'],
 ko:['그룹 기준','그룹 수','기타 행','제외된 행','건수','요약 복사']
};
const bucketLabels=bucketWords[lang]||bucketWords.en;
$('group-label').textContent=bucketLabels[0];
$('summary-copy').textContent=bucketLabels[5];
const hourWords={
 zh:['每日時段','從','到（不含）','JSON 時間欄位','清除時段','按原文時間合計','時間不明','尖峰','請輸入不同的起訖時間（HH:MM），結束可用 24:00','點選長條篩選一小時'],
 en:['Hours','From','Until (exclusive)','JSON time field','Clear range','As logged','Unknown time','Peak','Enter distinct start and end times (HH:MM). End may be 24:00.','Select a bar for one hour'],
 ja:['時間帯','開始','終了（含まない）','JSON 時刻欄','時間帯を解除','記録時刻で集計','時刻不明','ピーク','異なる開始・終了時刻を HH:MM で指定してください。終了は 24:00 も可。','棒を選択して1時間に絞る'],
 ko:['시간대','시작','종료 (미포함)','JSON 시간 필드','시간대 지우기','기록 시각 기준','시각 미상','최다','서로 다른 시작과 종료 시각(HH:MM)을 입력하세요. 종료는 24:00도 가능합니다.','막대를 선택해 한 시간 보기']
};
const hourText=hourWords[lang]||hourWords.en;
const hourPanel=$('hours-panel'),hourToggle=$('hours-toggle'),from=$('hours-from'),until=$('hours-until'),timePath=$('time-path');
['hours-label','from-label','until-label','time-label','hours-clear'].forEach((id,i)=>$(id).textContent=hourText[i]);
const unitText=({
 zh:['Unix 時間戳','不解析','秒','毫秒','微秒','奈秒','Unix 時間以 UTC 起算，長整數請用字串。'],
 en:['Unix timestamps','Off','Seconds','Milliseconds','Microseconds','Nanoseconds','Unix time starts in UTC. Quote long integers.'],
 ja:['Unix 時刻','無効','秒','ミリ秒','マイクロ秒','ナノ秒','Unix 時刻の基準は UTC です。長い整数は文字列で指定します。'],
 ko:['유닉스 시간','끄기','초','밀리초','마이크로초','나노초','유닉스 시간은 UTC 기준입니다. 긴 정수는 문자열로 입력하세요.']
});
const unitNames=unitText[lang]||unitText.en,unixUnit=$('unix-unit');
$('unix-label').textContent=unitNames[0];
$('unix-tip').textContent=unitNames[6];
const scales={s:1n,ms:1000n,us:1000000n,ns:1000000000n};
['',...Object.keys(scales)].forEach((value,i)=>unixUnit.add(new Option(unitNames[i+1]+(value?' ('+value+')':''),value)));
unixUnit.onchange=()=>{$('unix-tip').hidden=!unixUnit.value;offset=0;draw()};
const zoneWords={
 zh:['統一時區','目標時區','無時區時採用','留空視為時間不明','偏移請填 Z 或 ±HH:MM'],
 en:['Normalize time','Target zone','If offset missing','Blank means unknown time','Enter Z or ±HH:MM'],
 ja:['時刻を統一','対象の時間帯','時差のない記録','空欄なら時刻不明','Z または ±HH:MM を入力してください'],
 ko:['시간대 통일','대상 시간대','오프셋 누락 시','비워 두면 시간 미상','Z 또는 ±HH:MM을 입력하세요']
};
const regionWords={
 zh:['請輸入地區時區或固定偏移，例如 Asia/Taipei 或 +08:00','地區時區需要完整日期，缺少偏移時請指定來源偏移。'],
 en:['Enter a zone or offset, e.g. Asia/Taipei or +08:00','Regions require a full date. Set a source offset if missing.'],
 ja:['Asia/Taipei や +08:00 などを指定してください','地域指定には日付が必要です。時差がない場合は元の時差を指定してください。'],
 ko:['Asia/Taipei 또는 +08:00 형식으로 입력하세요','지역에는 전체 날짜가 필요합니다. 누락된 경우 원본 오프셋을 지정하세요.']
};
const regionText=regionWords[lang]||regionWords.en;
const zoneText=zoneWords[lang]||zoneWords.en;
const zoneEnable=$('zone-enable'),zoneTarget=$('zone-target'),zoneAssume=$('zone-assume');
['zone-label','target-label','assume-label','zone-tip'].forEach((id,i)=>$(id).textContent=zoneText[i]);
zoneEnable.onchange=()=>{$('zone-fields').hidden=!zoneEnable.checked;offset=0;draw()};
function zoneMinutes(value){
 if(value==='Z'||value==='z')return 0;
 const m=/^([+-])([01][0-9]|2[0-3]):?([0-5][0-9])$/.exec(value);
 if(!m)throw Error(zoneText[4]);
 return (m[1]==='-'?-1:1)*(Number(m[2])*60+Number(m[3]));
}
function zoneName(n){
 const a=Math.abs(n);
 return (n<0?'-':'+')+hourLabel(Math.floor(a/60))+':'+hourLabel(a%60);
}
function resetHours(){
 zoneEnable.checked=false;$('zone-fields').hidden=true;zoneTarget.value='+00:00';zoneAssume.value='';
 hourPanel.hidden=true;hourToggle.setAttribute('aria-expanded','false');
 from.value=until.value=timePath.value=unixUnit.value='';$('unix-tip').hidden=true;
}
hourToggle.onclick=()=>{
 hourPanel.hidden=!hourPanel.hidden;hourToggle.setAttribute('aria-expanded',String(!hourPanel.hidden));
 offset=0;draw();
};
$('hours-clear').onclick=()=>{from.value=until.value='';offset=0;draw()};
// 與 log_viewer/hours.rs 共用相同的行首規則。不以瀏覽器的本地時區解讀。
const stamp=/^(\[)?(?:([0-9]{4}-(?:0[1-9]|1[0-2])-(?:0[1-9]|[12][0-9]|3[01]))(?:[Tt]|[ \t]+)|(?:Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec)[ \t]+(?:0?[1-9]|[12][0-9]|3[01])[ \t]+)?([01][0-9]|2[0-3]):([0-5][0-9])(?::([0-5][0-9])(?:[.,][0-9]+)?)?([Zz]|[+-](?:[01][0-9]|2[0-3]):?[0-5][0-9])?(\])?(?:[ \t]|$)/;
// 只在取出整秒後才轉成 Number，避免奈秒在分界被四捨五入。
// 負值需要向下取整。例如 -1 奈秒仍屬於前一天的 23:59。
function unixClock(raw,unit){
 let seconds;
 if(typeof raw==='number'){
  if(!Number.isFinite(raw)||Math.abs(raw)>Number.MAX_SAFE_INTEGER)return -1;
  if(unit==='s')seconds=Math.floor(raw);
  else if(!Number.isInteger(raw))return -1;
 }else if(typeof raw==='string'){
  const m=/^(-?[0-9]{1,21})(?:\.([0-9]{1,9}))?$/.exec(raw);
  if(!m||m[2]&&unit!=='s')return -1;
  raw=m[1];
  if(m[2])seconds=Number(raw)-(raw.startsWith('-')&&/[1-9]/.test(m[2])?1:0);
 }else return -1;
 if(seconds===undefined){
  const value=BigInt(raw),scale=scales[unit];
  seconds=Number(value/scale-(value%scale<0n?1n:0n));
 }
 if(seconds< -62135596800||seconds>=253402300800)return -1;
 const date=new Date(seconds*1000);
 return packClock(date.getUTCFullYear(),date.getUTCMonth(),date.getUTCDate(),date.getUTCHours()*60+date.getUTCMinutes(),date.getUTCSeconds(),1440);
}
function packClock(year,month,day,time,second,source){
 const index=(year*12+month)*31+day-1;
 const dated=index?index*60+second:0;
 return (dated*2880+source)*1440+time;
}
function minute(text,obj,parts,unit){
 if(obj!==invalid){
  text=parts?extract(obj,parts):undefined;
  if(!parts)for(const name of ['timestamp','time','@timestamp','ts']){
   if(typeof obj[name]==='string'||unit&&typeof obj[name]==='number'){text=obj[name];break}
  }
 }
 if(typeof text!=='string')return unit?unixClock(text,unit):-1;
 const start=text.trimStart();
 const m=stamp.exec(start);
 if(!m){
  if(!unit)return -1;
  const token=start.split(/[ \t]/,1)[0];
  return unixClock(token.startsWith('[')&&token.endsWith(']')?token.slice(1,-1):token,unit);
 }
 if(!!m[1]!==!!m[7])return -1;
 // 依年月日、秒、來源偏移、時分分段，總值小於 2^50。切換時區無須重新解析 JSON。
 const date=m[2],source=m[6]?zoneMinutes(m[6])+1440:0;
 return packClock(date?Number(date.slice(0,4)):0,date?Number(date.slice(5,7))-1:0,date?Number(date.slice(8)):1,
  60*m[3]+Number(m[4]),Number(m[5]||0),source);
}
let zoneFormatter;
function formatter(id){
 if(zoneFormatter?.id===id)return zoneFormatter.format;
 if(id!=='UTC'&&!/^[A-Za-z0-9_+-]+(?:\/[A-Za-z0-9_+-]+)+$/.test(id))throw Error(regionText[0]);
 try{
  const format=new Intl.DateTimeFormat('en-GB',{timeZone:id,hourCycle:'h23',hour:'2-digit',minute:'2-digit'});
  zoneFormatter={id,format};
  return format;
 }catch{throw Error(regionText[0])}
}
function localMinutes(times,spec){
 const key=JSON.stringify([spec.time_zone,spec.assume_offset]);
 if(times.zone?.key===key)return times.zone.values;
 const fmt=formatter(spec.time_zone),date=new Date(0);
 const assumed=spec.assume_offset?zoneMinutes(spec.assume_offset):null;
 const values=new Int16Array(times.length).fill(-1);
 for(let i=0;i<times.length;i++){
  const raw=times[i],packed=Math.floor(raw/1440),dated=Math.floor(packed/2880);
  const source=packed%2880?packed%2880-1440:assumed;
  if(dated<=0||source===null)continue;
  const day=Math.floor(dated/60),month=Math.floor(day/31),year=Math.floor(month/12);
  if(!year)continue;
  date.setUTCFullYear(year,month%12,day%31+1);
  if(date.getUTCMonth()!==month%12)continue;
  date.setUTCHours(0,raw%1440,dated%60,0);
  const clock=fmt.format(date.getTime()-source*60000);
  values[i]=Number(clock.slice(0,2))%24*60+Number(clock.slice(-2));
 }
 times.zone={key,values};
 return values;
}
function hourSpec(){
 if(hourPanel.hidden)return;
 const spec={};
 if(unixUnit.value)spec.unix_unit=unixUnit.value;
 if(zoneEnable.checked){
  const id=zoneTarget.value;
  if(id.includes('/')||id==='UTC'){
   formatter(id);
   spec.time_zone=id;
  }else{
   try{spec.utc_offset=zoneName(zoneMinutes(id))}catch{throw Error(regionText[0])}
  }
  $('zone-tip').textContent=spec.time_zone?regionText[1]:zoneText[3];
  if(zoneAssume.value)spec.assume_offset=zoneName(zoneMinutes(zoneAssume.value));
 }
 if(timePath.value){checkPointer(timePath.value);spec.pointer=timePath.value}
 if(from.value||until.value){
  const valid=v=>/^([01][0-9]|2[0-3]):[0-5][0-9]$/.test(v);
  if(!valid(from.value)||!(valid(until.value)||until.value==='24:00')||from.value===until.value)throw Error(hourText[8]);
  spec.from=from.value;spec.until=until.value;
 }
 return spec;
}
function inRange(n,lo,hi){return lo<hi?n>=lo&&n<hi:n>=lo||n<hi}
function timeBounds(spec){
 const minutes=v=>Number(v.slice(0,2))*60+Number(v.slice(3));
 return spec.from?[minutes(spec.from),minutes(spec.until)]:[0,1440];
}
function hourReport(indices,rows,times,spec){
 const bins=Array.from({length:24},(_,hour)=>({hour,count:0,error:0,warn:0,info:0,debug:0,other:0}));
 const [lo,hi]=timeBounds(spec);
 if(spec.time_zone)times=localMinutes(times,spec);
 const target=spec.utc_offset?zoneMinutes(spec.utc_offset):null;
 const assumed=spec.assume_offset?zoneMinutes(spec.assume_offset):null;
 let skipped=0,write=0;
 // 命中索引原地壓縮，圖表保留完整分布，明細與統計只取指定時段。
 for(const i of indices){
  const raw=times[i];
  let time=raw%1440;
  if(raw>=0&&target!==null){
   const code=Math.floor(raw/1440)%2880;
   const source=code?code-1440:assumed;
   time=source===null?-1:(time+target-source+2880)%1440;
  }
  if(time<0)skipped++;
  else{
   const bin=bins[Math.floor(time/60)];
   bin.count++;bin[rows[i].level]++;
  }
  if(!spec.from||time>=0&&inRange(time,lo,hi))indices[write++]=i;
 }
 indices.length=write;
 const result={bins,skipped};
 if(spec.unix_unit)result.unix_unit=spec.unix_unit;
 if(spec.time_zone)result.time_zone=spec.time_zone;
 if(spec.utc_offset)result.utc_offset=spec.utc_offset;
 if(spec.assume_offset)result.assume_offset=spec.assume_offset;
 return result;
}
const hourLabel=h=>String(h).padStart(2,'0');
let hourDetail='';
function drawHours(data,spec){
 const plot=$('hours-plot'),chart=$('hours-chart'),detail=$('hours-detail');
 plot.hidden=false;
 if(chart.data===data)return;
 chart.data=data;
 const peak=data.bins.reduce((a,b)=>a.count>=b.count?a:b);
 const [lo,hi]=timeBounds(spec);
 $('hours-info').textContent=(spec.utc_offset?'UTC'+spec.utc_offset:spec.time_zone||hourText[5])+' · '+hourText[6]+' '+data.skipped+(peak.count?' · '+hourText[9]:'');
 hourDetail=peak.count?hourText[7]+' '+hourLabel(peak.hour)+':00 · '+bucketLabels[4]+' '+peak.count:'';
 detail.textContent=hourDetail;
 for(const bin of data.bins){
  const h=bin.hour,at=hourLabel(h)+':00',end=hourLabel(h+1)+':00';
  let button=chart.children[h];
  if(!button){
   button=cell('button','');
   button.append(cell('i',''),cell('b',hourLabel(h)));
   button.onfocus=button.onmouseenter=()=>detail.textContent=button.getAttribute('aria-label');
   button.onblur=button.onmouseleave=()=>detail.textContent=hourDetail;
   button.onclick=()=>{
    const clear=from.value===at&&until.value===end;
    from.value=clear?'':at;until.value=clear?'':end;offset=0;draw();
   };
   chart.append(button);
  }
  button.disabled=!bin.count;
  const selected=!!spec.from&&(inRange(h*60,lo,hi)||inRange(h*60+59,lo,hi)||Math.floor(lo/60)===h);
  button.setAttribute('aria-pressed',String(selected));
  button.toggleAttribute('data-dim',!!spec.from&&!selected);
  // 切換選取時段只改變高亮狀態。資料更新也只重建筆數或比例改變的長條。
  const signature=[peak.count,bin.error,bin.warn,bin.info,bin.debug,bin.other].join(',');
  if(button.signature===signature)continue;
  button.signature=signature;
  const bar=button.firstChild,summary=[at,bucketLabels[4]+' '+bin.count];
  bar.replaceChildren();
  for(let i=5;i>0;i--){
   const count=bin[levels[i]];if(!count)continue;
   const part=cell('span','');part.className=levels[i];part.style.height=100*count/peak.count+'%';
   bar.append(part);summary.push(t[13+i]+' '+count);
  }
  button.title=summary.join(' · ');button.setAttribute('aria-label',button.title);
 }
}
function groupReport(matches,keys,values){
 const buckets=new Map(),encoder=new TextEncoder();
 let skipped=0;
 for(const i of matches){
  const key=keys[i];
  if(typeof key==='string'?encoder.encode(key).length>128:!Number.isSafeInteger(key)){
   skipped++;continue;
  }
  let group=buckets.get(key);
  if(!group){group={key,count:0};buckets.set(key,group)}
  group.count++;
 }
 // 穩定排序保留相同筆數各組的首次出現順序。只有顯示的群組才收集數值。
 const items=Array.from(buckets.values()).sort((a,b)=>b.count-a.count).slice(0,10);
 if(values){
  const indices=new Map(items.map(item=>[item.key,[]]));
  for(const i of matches)indices.get(keys[i])?.push(i);
  for(const item of items)item.stats=distribution(indices.get(item.key),values);
 }
 const other=matches.length-skipped-items.reduce((sum,item)=>sum+item.count,0);
 return {distinct:buckets.size,skipped,other,items};
}
function drawGroups(groups,stats){
 const box=$('groups');
 box.hidden=false;
 box.append(cell('small',bucketLabels[1]+' '+groups.distinct+' · '+bucketLabels[2]+' '+groups.other+' · '+bucketLabels[3]+' '+groups.skipped));
 const grid=cell('div','');
 grid.className=stats?'group-grid measured':'group-grid';
 for(const title of [bucketLabels[0],bucketLabels[4],...(stats?[measure[1],'P50','P95']:[])])grid.append(cell('small',title));
 for(const item of groups.items){
  const label=cell('code',JSON.stringify(item.key));
  label.style.setProperty('--share',100*item.count/groups.items[0].count+'%');
  grid.append(label,cell('b',item.count));
  if(stats)for(const v of [item.stats.count,item.stats.p50,item.stats.p95])grid.append(cell('span',v??'—'));
 }
 box.append(grid);
}
function distribution(matches,values){
 const samples=[];
 for(const i of matches)if(numeric(values[i]))samples.push(values[i]);
 samples.sort((a,b)=>a-b);
 const count=samples.length,rank=p=>samples[Math.ceil(count*p/100)-1]??null;
 return {count,skipped:matches.length-count,min:samples[0]??null,p50:rank(50),p95:rank(95),max:samples.at(-1)??null};
}
function resetField(){
 $('group').value=$('stats').value='';
 rules.replaceChildren(rules.firstElementChild);
 join.hidden=true;join.value='all';add.disabled=false;
 path.value=value.value=upper.value='';mode.selectedIndex=0;fieldInputs(rules.firstElementChild);bar.hidden=true;
 toggle.setAttribute('aria-expanded','false');
}
toggle.onclick=()=>{
 bar.hidden=!bar.hidden;toggle.setAttribute('aria-expanded',String(!bar.hidden));
 offset=0;draw();if(!bar.hidden)path.focus();
};
$('field-reset').onclick=()=>{resetField();offset=0;draw();toggle.focus()};

const numeric=n=>Number.isFinite(n)&&Math.abs(n)<=Number.MAX_SAFE_INTEGER;
function checkPointer(pointer){
 if(!pointer.startsWith('/')||/~(?![01])/.test(pointer)||pointer.split('/').length>33||
    new TextEncoder().encode(pointer).length>256)throw Error();
}
function fieldSpec(row){
 const [path,mode,value,upper]=row.children;
 const pointer=path.value;
 checkPointer(pointer);
 const spec={pointer,mode:mode.value};
 if(!value.hidden){
  spec.value=value.value;
  if(spec.mode==='contains'&&!spec.value)throw Error();
  if(spec.mode!=='equals'&&spec.mode!=='contains'){
   spec.value=JSON.parse(spec.value);
   if(!numeric(spec.value))throw Error();
   if(spec.mode==='between'){
    const high=JSON.parse(upper.value);
    if(!numeric(high)||high<spec.value)throw Error();
    spec.value=[spec.value,high];
   }
  }
 }
 return spec;
}
const invalid=Symbol(),complex=Symbol();
function extract(obj,parts){
 if(obj===invalid)return invalid;
 for(const part of parts){
  if(obj===null||typeof obj!=='object'||!Object.hasOwn(obj,part)||
     (Array.isArray(obj)&&!/^(0|[1-9][0-9]*)$/.test(part)))return undefined;
  obj=obj[part];
 }
 return obj!==null&&typeof obj==='object'?complex:obj;
}
function accepts(v,spec){
 if(v===invalid)return false;
 if(spec.mode==='exists')return v!==undefined;
 if(spec.mode==='missing')return v===undefined;
 if(spec.mode==='contains')return typeof v==='string'&&lower(v).includes(lower(spec.value));
 if(spec.mode==='equals')return v===spec.value;
 if(!numeric(v))return false;
 switch(spec.mode){
  case 'gt':return v>spec.value;
  case 'gte':return v>=spec.value;
  case 'lt':return v<spec.value;
  case 'lte':return v<=spec.value;
  case 'between':return spec.value[0]<=v&&v<=spec.value[1];
  default:return v===spec.value;
 }
}
function parseObject(text){
 const line=text.trimStart();
 if(!line.startsWith('{'))return invalid;
 try{return JSON.parse(line)}catch{return invalid}
}
function classify(text,o){
 const line=text.trimStart();
 if(line.startsWith('{')){
  try{
   if(o===invalid)return 'other';
   for(const k of ['level','severity','levelname'])if(typeof o[k]==='string')return severity(o[k].trim());
  }catch{}
  return 'other';
 }
 const fields=line.split(/[ \t\n\r\f]+/,5);
 const date=fields[0];
 const time=/^(Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec)$/.test(date)?2:
  date.length===10&&date[4]==='-'?1:0;
 const start=time&&fields[time]?.includes(':')?time+1:date[10]==='T'?1:0;
 if(start)for(const part of fields.slice(start,start+2)){
  const m=/^[a-zA-Z0-9]+\.([a-zA-Z]+)$/.exec(part);
  if(m&&severity(m[1])!=='other')return severity(m[1]);
  if(part.endsWith(':')||severity(part)!=='other')break;
 }
 for(const token of line.split(/[ \t\n\r\f]+/,4)){
  const word=token.replace(/^[\[\]:()]+|[\[\]:()]+$/g,'');
  if(!/^[0-9][0-9:.,/+TZ-]*$/.test(word))return severity(word);
 }
 return 'other';
}
const host=window.webkit?.messageHandlers?.documentEditor;
const logWords={
 zh:['開啟日誌檔','系統日誌','重新整理','每 5 秒更新','無法讀取或已取消，請確認讀取權限。','掃描範圍受限','讀取中…','尚無完整紀錄'],
 en:['Open log','System log','Refresh','Every 5 s','Read failed or cancelled. Check access.','Limited scan','Reading…','No complete lines'],
 ja:['ログを開く','システムログ','更新','5 秒ごと','読込失敗またはキャンセル。権限をご確認ください。','走査範囲に制限あり','読込中…','完全な行はありません'],
 ko:['로그 열기','시스템 로그','새로 고침','5초마다','읽기 실패 또는 취소됨. 권한을 확인하세요.','제한된 범위','읽는 중…','완료된 줄 없음']
};
const ui=logWords[lang]||logWords.en;
let source='',waiting=false,poll;
for(const [i,id] of ['open','system','refresh','auto'].entries())$(id).textContent=ui[i];
$('open').hidden=$('system').hidden=!host;
function pause(){
 clearTimeout(poll);$('follow').checked=false;
}
function detach(){
 pause();source='';$('live').hidden=true;$('origin').textContent=$('stamp').textContent='';
}
function schedule(){
 clearTimeout(poll);
 if(source&&$('follow').checked&&!waiting&&!document.hidden)
  poll=setTimeout(()=>snapshot(source),5000);
}
async function snapshot(cmd){
 if(waiting||!host||!cmd)return;
 clearTimeout(poll);waiting=true;
 const controls=['open','system','refresh','demo','clear','text'];
 for(const id of controls)$(id).disabled=true;
 const refresh=cmd===source;
 if(!refresh)pause();
 $('message').textContent=ui[6];
 try{
  const payload=JSON.parse(await host.postMessage(cmd));
  if(payload.exit_code!==0||typeof payload.stdout!=='string'||typeof payload.source!=='string')throw Error();
  const text=payload.stdout.replace(/\r\n?/g,'\n');
  if(new TextEncoder().encode(JSON.stringify({text})).length>49152||text.includes('\0')){
   detach();$('message').textContent=t[21];return;
  }
  if(!refresh){
   resetField();resetHours();active='all';$('query').value=$('exclude').value='';$('context').value='0';$('newest').checked=false;
  }
  source=cmd==='log-system'?cmd:'log-refresh';
  $('live').hidden=false;$('origin').textContent=source==='log-system'?ui[1]:payload.source.split('/').pop();
  $('stamp').textContent=new Date().toLocaleTimeString()+(payload.scan_limited?' · '+ui[5]:'');
  if(!refresh||text!==$('text').value){
   parsed=null;offset=0;$('text').value=text;draw(true);
   $('text').scrollTop=$('text').scrollHeight;
   const pane=document.querySelector('.scroll');pane.scrollTop=pane.scrollHeight;
  }else $('message').textContent='';
  if(!text)$('message').textContent=ui[7];
 }catch{
  pause();$('message').textContent=ui[4];
 }finally{
  waiting=false;
  for(const id of controls)$(id).disabled=false;
  schedule();
 }
}
$('open').onclick=()=>snapshot('log-open');
$('system').onclick=()=>snapshot('log-system');
$('refresh').onclick=()=>snapshot(source);
$('follow').onchange=schedule;
document.addEventListener('visibilitychange',schedule);
let parsed=null,active='all',offset=0,report=null,timer;
function cell(tag,s){const n=document.createElement(tag);n.textContent=s;return n}
const buttons=levels.map((level,i)=>{
 const btn=cell('button',t[13+i]);btn.className=level;btn.append(cell('strong','0'));
 btn.onclick=()=>{active=level;offset=0;draw()};
 $('levels').append(btn);return btn;
});
function collect(text,obj,paths){
 for(const [parts,values,clock] of paths)values.push(clock?minute(text,obj,parts,clock.unix_unit):extract(obj,parts));
}
function read(text,paths){
 const lines=text.split('\n');if(lines.at(-1)==='')lines.pop();
 if(!lines.length||lines.length>4096)throw Error();
 const counts={error:0,warn:0,info:0,debug:0,other:0};
 const rows=lines.map((text,i)=>{
  const obj=parseObject(text),level=classify(text,obj);counts[level]++;
  collect(text,obj,paths);
  return {line:i+1,level,text};
 });
 return {counts,rows};
}
function draw(tail=false){
 clearTimeout(timer);report=null;
 const text=$('text').value,query=$('query').value,needle=lower(query),context=+$('context').value;
 const exclude=$('exclude').value,omit=lower(exclude),newest=$('newest').checked;
 const stats=bar.hidden?undefined:$('stats').value||undefined;
 const group_by=bar.hidden?undefined:$('group').value||undefined;
 $('hours-plot').hidden=true;
 $('groups').hidden=true;$('groups').replaceChildren();
 const summary=$('stats-result');
 summary.hidden=true;summary.replaceChildren();
 const body=$('rows');body.replaceChildren();$('out').hidden=true;$('out').value='';$('message').textContent='';
 $('prev').disabled=$('next').disabled=$('summary-copy').disabled=$('copy').disabled=true;$('count').textContent='';$('empty').hidden=false;
 buttons.forEach((btn,i)=>{btn.setAttribute('aria-pressed',String(active===levels[i]));btn.lastChild.textContent='0'});
 toggle.textContent=f[0]+((path.value||stats||group_by)&&!bar.hidden?' ●':'');
 if(!text)return;
 let specs=[],hours;
 try{
  hours=hourSpec();
  if(stats)checkPointer(stats);
  if(group_by)checkPointer(group_by);
  if(!bar.hidden&&(path.value||rules.childElementCount>1))specs=Array.from(rules.children,fieldSpec);
 }catch(e){$('message').textContent=[hourText[8],zoneText[4],regionText[0]].includes(e.message)?e.message:f[8];return}
 const field=specs.length>1?specs:specs[0],field_mode=specs.length>1?join.value:undefined;
 const key=JSON.stringify([field,field_mode,stats,group_by,hours]);
 const clockKey=hours?'time:'+(hours.unix_unit||'')+':'+(hours.pointer||''):undefined;
 try{
  if(new TextEncoder().encode(JSON.stringify({text,query,exclude,newest,context,level:active,offset,limit,field,field_mode,stats,group_by,hours})).length>49152)throw Error();
  // 每個路徑只保留一份純量。新增多個路徑時每列仍只解析一次。
  const cache=new Map(),pending=[];
  const parts=pointer=>pointer.slice(1).split('/').map(p=>p.replaceAll('~1','/').replaceAll('~0','~'));
  if(hours){
   const times=parsed?.cache.get(clockKey)||[];
   if(!times.length)pending.push([hours.pointer?parts(hours.pointer):null,times,hours]);
   cache.set(clockKey,times);
  }
  for(const pointer of [...specs.map(s=>s.pointer),stats,group_by]){
   if(!pointer)continue;
   if(cache.has(pointer))continue;
   let values=parsed?.cache.get(pointer);
   if(!values){
    values=[];
    pending.push([parts(pointer),values]);
   }
   cache.set(pointer,values);
  }
  if(!parsed)parsed=read(text,pending);
  else if(pending.length)for(const row of parsed.rows){
   const obj=parseObject(row.text);
   collect(row.text,obj,pending);
  }
  parsed.cache=cache;
 }catch{$('message').textContent=t[21];return}
 const {counts,rows}=parsed;
 buttons.forEach((btn,i)=>btn.lastChild.textContent=i?counts[levels[i]]:rows.length);
 if(needle||omit)parsed.folded??=rows.map(r=>lower(r.text));
 const {folded}=parsed;
 const checks=specs.map(spec=>[spec,parsed.cache.get(spec.pointer)]);
 function acceptsRow(i){
  const any=field_mode==='any';
  for(const [spec,values] of checks)if(accepts(values[i],spec)===any)return any;
  return !any;
 }
 // 每組篩選條件只掃描一次，翻頁或切換方向時沿用命中索引。
 if(!parsed.matches||parsed.active!==active||parsed.needle!==needle||parsed.omit!==omit||parsed.key!==key){
  const matches=[];
  rows.forEach((r,i)=>{
   if((active==='all'||active===r.level)&&(!needle||folded[i].includes(needle))&&
      (!omit||!folded[i].includes(omit))&&acceptsRow(i))matches.push(i);
  });
  parsed.hours=hours?hourReport(matches,rows,parsed.cache.get(clockKey),hours):undefined;
  parsed.groups=group_by?groupReport(matches,parsed.cache.get(group_by),parsed.cache.get(stats)):undefined;
  parsed.stats=stats?distribution(matches,parsed.cache.get(stats)):undefined;
  Object.assign(parsed,{matches,active,needle,omit,key});
 }
 const {matches}=parsed,matched=matches.length;
 if(tail===true&&!newest&&matched)offset=Math.floor((matched-1)/limit)*limit;
 const last=newest?matched-offset:Math.min(matched,offset+limit);
 const hits=new Set(matches.slice(newest?Math.max(0,last-limit):offset,last));
 const end=offset+hits.size;
 report={total:rows.length,counts,matched,next_offset:end<matched?end:null,rows:[]};
 if(hours){report.hours=parsed.hours;drawHours(parsed.hours,hours)}
 if(group_by){report.groups=parsed.groups;drawGroups(parsed.groups,stats)}
 if(stats){
  report.stats=parsed.stats;
  Object.values(report.stats).forEach((v,i)=>{
   const item=cell('span',measure[i+1]);
   item.append(cell('b',v??'—'));summary.append(item);
  });
  summary.hidden=false;
 }
 const fragment=document.createDocumentFragment();
 let next=0;
 for(const hit of hits){
  const start=Math.max(next,hit-context);
  for(let i=start;i<=hit+context&&i<rows.length;i++){
   const r=rows[i],tr=document.createElement('tr'),badge=cell('td',''),message=cell('td',r.text);
   report.rows.push({...r,hit:hits.has(i)});
   tr.className=r.level;
   if(!hits.has(i))tr.classList.add('context');
   if(i===start&&start>next&&next)tr.classList.add('gap');
   badge.append(cell('b',r.level.toUpperCase()));
   if(needle&&hits.has(i)){
    const at=folded[i].indexOf(needle),right=at+needle.length;
    message.replaceChildren(r.text.slice(0,at),cell('mark',r.text.slice(at,right)),r.text.slice(right));
   }
   tr.append(cell('td',i+1),badge,message);fragment.append(tr);
  }
  next=hit+context+1;
 }
 body.append(fragment);document.querySelector('.scroll').scrollTop=0;
 $('empty').hidden=!!matched;$('prev').disabled=!offset;$('next').disabled=end>=matched;$('summary-copy').disabled=$('copy').disabled=false;
 $('count').textContent=t[22]+' '+(matched?(offset+1)+'–'+end+' / '+matched:'0');
}
for(const id of ['text','query','exclude','field-rules','stats','group','hours-from','hours-until','time-path','zone-target','zone-assume'])$(id).oninput=e=>{
 if(e.target.tagName==='SELECT')return;
 if(id==='text'){detach();parsed=null}
 offset=0;report=null;$('out').hidden=true;$('prev').disabled=$('next').disabled=$('summary-copy').disabled=$('copy').disabled=true;
 clearTimeout(timer);timer=setTimeout(draw,100);
};
$('context').onchange=()=>draw();
$('newest').onchange=()=>{offset=0;draw()};
$('prev').onclick=()=>{offset=Math.max(0,offset-limit);draw()};
$('next').onclick=()=>{offset+=limit;draw()};
$('copy').onclick=()=>copyReport(false);
$('summary-copy').onclick=()=>copyReport(true);
async function copyReport(summaryOnly){
 const current=report;if(!current)return;
 const data=JSON.stringify(summaryOnly?{...current,rows:[],next_offset:null}:current);
 try{
  if(host){if(await host.postMessage('clip\n'+data)!=='OK')throw Error()}
  else await navigator.clipboard.writeText(data);
  if(current===report)$('message').textContent=t[19];
 }catch{
  if(current!==report)return;
  $('out').hidden=false;$('out').value=data;$('out').select();$('message').textContent=t[20];
 }
};
function load(text){
 detach();
 resetField();resetHours();parsed=null;active='all';offset=0;$('text').value=text;$('query').value=$('exclude').value='';$('context').value='0';$('newest').checked=false;draw();
}
$('clear').onclick=()=>{load('');$('text').focus()};
$('demo').onclick=()=>{
 load(['08:14:00 INFO  worker started','08:14:02 DEBUG queue size=4','08:14:03 WARN  sync retry 1/3',
 '{"level":"error","service":"sync","message":"timeout"}','    at sync.read (worker.js:52)',
 '08:14:07 INFO  sync complete','08:14:08 INFO  queue empty'].join('\n'));
 $('message').textContent=t[23];
};
$('demo').click();
})();
