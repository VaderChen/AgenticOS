'use strict';
const labels={
 zh:'專案甘特圖|載入範例|清除|開工日期|跳過週末|ID　任務　天數　前置 ID（逗號分隔）|總工期（天）|預計完工|關鍵任務／全部|關鍵任務|可延後|任務|工期分布|開始|完成|可延後天數|複製 JSON 請求|複製表格|從試算表貼上資料，以 Tab 分欄，不含標題。|請確認日期|請檢查欄位、ID 與天數|找不到前置任務|任務相依關係有循環|最多 64 項，請求上限 8 KiB|已複製|無法使用剪貼簿|需求確認|介面設計|資料整理|開發|驗收測試|上線|以工作日計算，未扣除國定假日。|以日曆天計算。|前置 ID',
 en:'Project Schedule|Example|Clear|Start date|Skip weekends|ID · Task · Days · Predecessor IDs (comma-separated)|Duration (days)|Finish date|Critical / total|Critical|Flexible|Task|Timeline|Start|Finish|Slack (days)|Copy JSON request|Copy table|Paste tab-separated rows without a header.|Check the date|Check columns, IDs and duration|Missing predecessor|Circular dependency|Up to 64 tasks and 8 KiB per request|Copied|Clipboard unavailable|Scope|Design|Data preparation|Development|Testing|Launch|Weekdays only. Public holidays are included.|Calendar days.|Predecessors',
 ja:'プロジェクト工程表|例を表示|クリア|開始日|土日を除く|ID・作業・日数・先行 ID（カンマ区切り）|総日数|完了予定日|クリティカル／全体|クリティカル|余裕あり|作業|工程|開始|完了|余裕日数|JSON リクエストをコピー|表をコピー|見出しなしのタブ区切りデータを貼り付けます。|日付を確認してください|列、ID、日数を確認してください|先行作業がありません|循環参照があります|最大64件、8 KiBまで|コピーしました|コピーできません|要件確認|設計|データ整理|開発|受入試験|公開|平日のみ。祝日は含みます。|暦日で計算します。|先行 ID',
 ko:'프로젝트 일정|예시|지우기|시작일|주말 제외|ID · 작업 · 일수 · 선행 ID (쉼표 구분)|기간 (일)|완료 예정일|핵심 작업 / 전체|핵심 작업|여유 있음|작업|일정|시작|완료|여유 일수|JSON 요청 복사|표 복사|제목 없이 탭으로 구분한 행을 붙여 넣으세요.|날짜를 확인하세요|열, ID, 일수를 확인하세요|선행 작업이 없습니다|순환 의존성이 있습니다|최대 64개 작업, 요청당 8 KiB|복사됨|복사할 수 없습니다|요구 사항|디자인|데이터 정리|개발|검수|출시|평일 기준이며 공휴일은 포함합니다.|달력 기준입니다.|선행 ID'
};
const lang=navigator.language.split('-')[0], t=(labels[lang]||labels.en).split('|');
const $=id=>document.getElementById(id);
document.title=t[0];
document.documentElement.lang=labels[lang]?navigator.language:'en';
for(const n of document.querySelectorAll('[data-i]')) n.textContent=t[n.dataset.i];
const size=s=>new TextEncoder().encode(s).length;
const day=86400000;
const iso=d=>new Date(d).toISOString().slice(0,10);
const now=new Date();
$('start').value=iso(now.getTime()-now.getTimezoneOffset()*60000);
const example=()=>['A','B','C','D','E','F'].map((id,i)=>
 [id,t[26+i],[2,4,3,5,2,1][i],['','A','A','B,C','D','E'][i]].join('\t')).join('\n');
$('rows').placeholder=example().split('\n').slice(0,3).join('\n');

function schedule(req){
 const week=req.weekdays;
 let base=Date.parse(req.start+'T00:00:00Z');
 if(!Number.isFinite(base)||iso(base)!==req.start||req.start<'0001-01-01')throw Error(t[19]);
 const dow=(new Date(base).getUTCDay()+6)%7;
 if(week&&dow>4) base+=(7-dow)*day;
 const weekday=(new Date(base).getUTCDay()+6)%7;
 function date(i){
  const value=base+(i+(week?2*Math.floor((weekday+i)/5):0))*day;
  if(new Date(value).getUTCFullYear()>9999)throw Error(t[19]);
  return iso(value);
 }
 const items=[], index=new Map();
 for(const [i,row] of req.rows.split('\n').entries()){
  if(!row.trim())continue;
  const parts=row.split('\t').map(v=>v.trim());
  const [id,name,d,p='']=parts, deps=p?p.split(',').map(x=>x.trim()):[];
  if(parts.length<3||parts.length>4||!name||size(name)>96||/[\x00-\x1f\x7f-\x9f]/.test(name)||
     !/^[a-z0-9][a-z0-9_.-]{0,15}$/i.test(id)||index.has(id)||!/^\d+$/.test(d)||+d<1||+d>365||
     deps.includes('')||new Set(deps).size!==deps.length)throw Error('#'+(i+1)+' · '+t[20]);
  const item={id,name,days:+d,deps,after:[],remaining:deps.length,first:0};
  items.push(item); index.set(id,item);
  if(items.length>64)throw Error(t[23]);
 }
 for(const item of items)for(const dep of item.deps){
  const parent=index.get(dep);
  if(!parent)throw Error(item.id+' · '+t[21]);
  parent.after.push(item);
 }
 const order=items.filter(v=>!v.remaining);
 let days=0;
 for(const task of order){
  const end=task.first+task.days;
  days=Math.max(days,end);
  for(const child of task.after){
   child.first=Math.max(end,child.first);
   if(!--child.remaining)order.push(child);
  }
 }
 if(order.length!==items.length)throw Error(t[22]);
 for(const v of order.reverse()){
  v.latest=Math.min(days,...v.after.map(c=>c.latest))-v.days;
  v.slack=v.latest-v.first;
  v.start=date(v.first);v.finish=date(v.first+v.days-1);
 }
 return {items,days,start:date(0),finish:date(days-1)};
}

let version=0,request='',table='';
function render(){
 version++;
 $('output').hidden=true;
 $('json').disabled=$('copy').disabled=true;
 $('tasks').replaceChildren();
 $('status').textContent=request=table='';
 const req={start:$('start').value,weekdays:$('weekdays').checked,rows:$('rows').value};
 if(!req.rows.trim()){ $('message').textContent=t[18];return; }
 try{
  request=JSON.stringify(req);
  if(size(request)>8192)throw Error(t[23]);
  const result=schedule(req);
  const {items,days,start,finish}=result;
  $('days').textContent=days;
  $('finish').textContent=finish;
  $('count').textContent=items.filter(i=>!i.slack).length+' / '+items.length;
  $('span').textContent=start+' → '+finish;
  const exportRows=[['ID',t[11],t[34],t[6],t[13],t[14],t[15]]];
  const fragment=document.createDocumentFragment();
  for(const item of items){
   const {id,name,first,days:length,start,finish,slack,deps}=item;
   const row=document.createElement('tr');
   const cell=row.insertCell(),tag=document.createElement('small');
   tag.textContent=id;cell.append(tag,name);
   const track=document.createElement('div'),bar=document.createElement('i');
   track.className='bar';track.title=String(length)+' · '+(slack?t[10]:t[9]);
   if(!slack)bar.className='key';
   bar.style.left=100*first/days+'%';bar.style.width=100*length/days+'%';
   track.append(bar);row.insertCell().append(track);
   for(const v of [start,finish,slack])row.insertCell().textContent=v;
   fragment.append(row);
   exportRows.push([id,name,deps.join(','),length,start,finish,slack]);
  }
  $('tasks').append(fragment);
  table=exportRows.map(row=>row.map(v=>/^[=+@-]/.test(v)?"'"+v:v).join('\t')).join('\n');
  $('message').textContent=t[req.weekdays?32:33];
  $('output').hidden=false;
  $('json').disabled=$('copy').disabled=false;
 }catch(err){$('message').textContent=err.message}
}
async function copy(text){
 const v=version;
 try{await navigator.clipboard.writeText(text);if(version===v)$('status').textContent=t[24]}
 catch{if(version===v)$('status').textContent=t[25]}
}
$('json').onclick=()=>copy(request);
$('copy').onclick=()=>copy(table);
$('demo').onclick=()=>{$('rows').value=example();render()};
$('reset').onclick=()=>{$('rows').value='';render();$('rows').focus()};
// 單列尚未輸入第四欄時，Tab 直接插入欄位分隔符。Shift+Tab 保留焦點導覽。
$('rows').onkeydown=e=>{
 if(e.key!=='Tab'||e.shiftKey||e.ctrlKey||e.metaKey||e.altKey||e.isComposing)return;
 const box=e.target;
 if(box.selectionStart!==box.selectionEnd)return;
 const line=box.value.slice(0,box.selectionStart).split('\n').pop();
 if(!line.trim()||line.split('\t').length>=4)return;
 e.preventDefault();
 box.setRangeText('\t',box.selectionStart,box.selectionEnd,'end');
 render();
};
for(const id of ['rows','weekdays','start'])$(id).oninput=render;
render();
