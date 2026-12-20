'use strict';
const $=id=>document.getElementById(id);
const messages={
 zh:'列印用紙估算|範例|清除|每列代表一份文件。每份從新紙張開始，僅估算用量，不會送印。|用紙張數|節省張數|包數（500 張）|每面頁數|雙面|頁數與份數|貼上試算表，或以空格分欄。每欄填正整數，最多 128 列。|用紙明細|複製表格|文件|總頁數|印面|用紙|節省|合計|相較單面每面一頁，節省|請檢查資料列|已複製|無法存取剪貼簿|請輸入頁數和份數',
 en:'Print Planner|Example|Clear|Each row is a document. Each copy starts on a fresh sheet. This estimate does not print anything.|Sheets|Sheets saved|Packs of 500|Pages per side|Duplex|Pages and copies|Paste spreadsheet rows or separate columns with a space. Use positive integers, up to 128 rows.|Paper usage|Copy table|Doc|Pages|Sides|Sheets|Saved|Total|Savings vs. one page per sheet|Check input row|Copied|Clipboard unavailable|Enter pages and copies',
 ja:'印刷用紙の見積もり|例|クリア|1 行に 1 文書。各部は新しい用紙から開始します。見積もりのみで印刷は行いません。|必要枚数|節約枚数|包装数（500 枚）|片面のページ数|両面|ページ数と部数|表を貼り付けるか空白で区切ります。正の整数で最大 128 行。|用紙の内訳|表をコピー|文書|ページ|印刷面|用紙|節約|合計|片面 1 ページに比べて節約|入力行を確認|コピーしました|コピーできません|ページ数と部数を入力してください',
 ko:'인쇄 용지 계산|예시|지우기|행마다 문서 하나를 입력하세요. 각 부는 새 용지에서 시작합니다. 실제로 인쇄하지 않습니다.|필요한 장수|절약한 장수|포장 수 (500장)|면당 페이지|양면|페이지 수와 부수|표를 붙여넣거나 공백으로 구분하세요. 양의 정수로 최대 128행입니다.|용지 사용량|표 복사|문서|페이지|인쇄면|장수|절약|합계|단면 한 장에 한 페이지 대비 절약|입력 행 확인|복사됨|복사할 수 없음|페이지 수와 부수를 입력하세요'
};
const lang=navigator.language.split('-')[0];
const t=(messages[lang]||messages.en).split('|');
document.documentElement.lang=messages[lang]?navigator.language:'en';
document.title=t[0];
['title','demo','reset','hint','paper','saving','pack','per','both','source','note','details','copy'].forEach((id,i)=>$(id).textContent=t[i]);
const ranges={
 zh:['原始頁碼','全部','奇數頁','偶數頁','頁數、份數、範圍（選填）','用空格或 Tab 分欄，最多 128 列。範圍如 1-4,7,10-12，重疊頁只算一次。'],
 en:['Page numbers','All','Odd','Even','Pages, copies, optional range','Separate with spaces or tabs. Up to 128 rows. Example 1-4,7,10-12. Overlaps count once.'],
 ja:['元のページ番号','すべて','奇数','偶数','ページ数、部数、範囲（任意）','空白またはタブ区切りで最大 128 行。例 1-4,7,10-12。重複は 1 回のみ数えます。'],
 ko:['원본 페이지','전체','홀수','짝수','페이지 수, 부수, 범위(선택)','공백이나 탭으로 구분하며 최대 128행입니다. 예 1-4,7,10-12. 중복은 한 번만 계산합니다.']
};
const labels=ranges[lang]||ranges.en;
$('filter').textContent=labels[0];
Array.from($('parity').options).forEach((o,i)=>o.textContent=labels[i+1]);
$('source').textContent=labels[4];$('note').textContent=labels[5];
function selected(pages,range,parity){
 const through=n=>parity==='all'?n:parity==='odd'?Math.ceil(n/2):Math.floor(n/2);
 if(!range.trim())return through(pages);
 const spans=[];
 for(const item of range.split(',')){
  const pair=item.split('-').map(s=>s.trim());
  if(pair.length>2||pair.some(n=>!/^\d+$/.test(n)))return NaN;
  const [start,end=start]=pair.map(Number);
  if(!start||start>end||end>pages)return NaN;
  spans.push([start,end]);
 }
 spans.sort((a,b)=>a[0]-b[0]);
 let last=0,count=0;
 for(const [start,end] of spans)if(end>last){
  count+=through(end)-through(Math.max(last,start-1));
  last=end;
 }
 return count;
}
const format=new Intl.NumberFormat(navigator.language);
const percent=new Intl.NumberFormat(navigator.language,{style:'percent',maximumFractionDigits:1});
const columns=t.slice(13,18);
function cells(row,values,tag='td'){
 for(const value of values){
  const cell=document.createElement(tag);
  cell.textContent=typeof value==='number'?format.format(value):value;
  row.append(cell);
 }
}
cells($('columns'),columns,'th');
for(const n of [1,2,4,6,9,16])$('count').add(new Option(n,n));
let output='',revision=0;
function update(){
 revision++;
 const per=Number($('count').value),duplex=$('duplex').checked,parity=$('parity').value;
 const input=$('data').value,items=[],sums=[0,0,0,0];
 let error='';
 if(input.length>16384||new TextEncoder().encode(JSON.stringify({rows:input,per_side:per,duplex,parity})).length>16384)error='16 KiB';
 else for(const [i,line] of input.split(/\r?\n/).entries()){
  if(!line.trim())continue;
  const fields=line.includes('\t')?line.split('\t'):line.trim().split(/ +/);
  if(!line.includes('\t')&&fields.length>3)fields.splice(2,fields.length-2,fields.slice(2).join(' '));
  const [total,copies]=fields.slice(0,2).map(Number);
  const pages=selected(total,fields[2]||'',parity);
  const sides=Math.ceil(pages/per),sheets=Math.ceil(sides/(duplex?2:1))*copies;
  const values=[pages*copies,sides*copies,sheets,pages*copies-sheets];
  if(items.length>=128||fields.length<2||fields.length>3||fields.slice(0,2).some(f=>!/^\d+$/.test(f.trim())||Number(f)<=0||!Number.isSafeInteger(Number(f)))||
     values.some((v,j)=>!Number.isSafeInteger(sums[j]+v))){
   error=t[20]+' · '+(i+1);break;
  }
  values.forEach((v,j)=>sums[j]+=v);
  items.push([items.length+1,...values]);
 }
 const ok=!error&&items.length>0;
 const fragment=document.createDocumentFragment();
 $('total').replaceChildren();
 if(ok){
  for(const item of items){
   const row=document.createElement('tr');cells(row,item);fragment.append(row);
  }
  cells($('total').insertRow(),[t[18],...sums]);
 }
 $('rows').replaceChildren(fragment);
 $('sheets').textContent=ok?format.format(sums[2]):'—';
 $('saved').textContent=ok?format.format(sums[3]):'—';
 $('packs').textContent=ok?format.format(Math.ceil(sums[2]/500)):'—';
 const fraction=ok&&sums[0]?sums[3]/sums[0]:0;
 $('ratio').textContent=ok?t[19]+' '+percent.format(fraction):'—';
 $('bar').style.width=fraction*100+'%';
 $('status').textContent=error||(ok?'':t[23]);
 $('copy').disabled=!ok;
 output=ok?[columns,...items,[t[18],...sums]].map(row=>row.join('\t')).join('\n'):'';
}
function layout(){
 const n=Number($('count').value);
 $('sheet').style.gridTemplateColumns='repeat('+Math.floor(Math.sqrt(n))+',1fr)';
 $('sheet').replaceChildren(...Array.from({length:n},()=>document.createElement('i')));
 update();
}
$('count').onchange=layout;
$('parity').onchange=$('duplex').onchange=$('data').oninput=update;
$('demo').onclick=()=>{$('data').value='20\t3\t1-4,7,10-12\n12\t2\n31\t4\t2-9,15';$('parity').value='all';$('count').value='2';$('duplex').checked=true;layout()};
$('reset').onclick=()=>{$('data').value='';update();$('data').focus()};
$('copy').onclick=async()=>{
 const id=revision;
 try{
  const host=window.webkit?.messageHandlers?.documentEditor;
  if(host){if(await host.postMessage('clip\n'+output)!=='OK')throw Error()}
  else await navigator.clipboard.writeText(output);
  if(id===revision)$('status').textContent=t[21]}
 catch{if(id===revision)$('status').textContent=t[22]}
};
layout();
