'use strict';
const $=id=>document.getElementById(id);
const lang=navigator.language.split('-')[0];
const labels={
 zh:'載入範例|清除|複製表格|合計|請貼入試算表資料|格式或範圍錯誤|已複製|複製失敗|最多 128 行，以 Tab 分欄。|配置單位|磁碟空間估算|位元組、份數|逐檔進位，不含壓縮、稀疏檔與中繼資料。|檔案數|原始 B|配置 B|尾端空間 B|整箱補貨|現有、在途、目標、每箱件數|依每項庫存缺口向上取整箱。|缺口|箱數|採購件數|到貨後',
 en:'Example|Clear|Copy table|Total|Paste spreadsheet rows|Invalid value or range|Copied|Copy failed|Up to 128 tab-separated rows.|Block size|Disk Allocation|Bytes, copies|Rounded per file. Excludes compression, sparse files and metadata.|Files|Logical B|Allocated B|Slack B|Restock|On hand, incoming, target, pack size|Round each shortage up to full boxes.|Shortfall|Boxes|Units to buy|Projected',
 ja:'例を表示|クリア|表をコピー|合計|表を貼り付けてください|形式または範囲エラー|コピー済み|コピー失敗|タブ区切りで最大128行。|ブロック|ディスク使用量試算|バイト数、個数|ファイルごとに切り上げ。圧縮、スパース、メタデータを除く。|個数|論理 B|割当 B|余り B|発注計算|在庫、入荷予定、目標、入数|不足分を箱単位で切り上げます。|不足|箱数|発注数|入荷後',
 ko:'예시|지우기|표 복사|합계|표를 붙여넣으세요|형식 또는 범위 오류|복사됨|복사 실패|탭으로 구분한 최대 128행.|블록 크기|디스크 할당량|바이트, 개수|파일마다 올림. 압축, 희소 파일, 메타데이터 제외.|파일|논리 B|할당 B|여유 B|재고 보충|재고, 입고 예정, 목표, 상자당 수량|부족분을 상자 단위로 올림합니다.|부족|상자|주문량|입고 후'
};
const t=(labels[lang]||labels.en).split('|'),start=disk?10:17;
document.documentElement.lang=labels[lang]?navigator.language:'en';
document.title=$('title').textContent=t[start];
$('demo').textContent=t[0];$('reset').textContent=t[1];$('copy').textContent=t[2];
$('hint').textContent=t[8]+' '+t[start+2];
$('source').textContent=t[start+1];
const titles=['#',...t.slice(start+3,start+7)];
for(const title of titles){
 const th=document.createElement('th');th.textContent=title;$('columns').append(th);
}
const metrics=disk?[2,3]:[1,2];
$('labelA').textContent=titles[metrics[0]+1];$('labelB').textContent=titles[metrics[1]+1];
if(disk){
 $('settings').hidden=false;$('unit').textContent=t[9];
 for(let size=512;size<=1048576;size*=2){
  $('block').add(new Option(size<1024?'512 B':size/1024+' KiB',size));
 }
 $('block').value='4096';
 const captions={zh:['比較單位','不比較','差額 B'],en:['Compare with','Off','Change B'],ja:['比較先','なし','差分 B'],ko:['비교 단위','없음','차이 B']};
 const [against,off,change]=captions[lang]||captions.en;
 $('against').textContent=against;
 $('change').textContent=change;
 $('compare').add(new Option(off,''));
 for(const option of $('block').options)$('compare').add(new Option(option.text,option.value));
}
const fmt=new Intl.NumberFormat(navigator.language);
function calculate(line,unit){
 const fields=line.split('\t').map(v=>v.trim());
 if(fields.length!==(disk?2:4)||fields.some(v=>!/^\d+$/.test(v)||!Number.isSafeInteger(Number(v))))throw Error();
 const [a,b,c,d]=fields.map(Number);
 if(!(disk?b:d))throw Error();
 if(disk){
  const block=Number($('block').value),allocated=Math.ceil(a/block)*block*b;
  return [b,a*b,allocated,allocated-a*b,unit?Math.ceil(a/unit)*unit*b:0];
 }
 const gap=Math.max(0,c-a-b),boxes=Math.ceil(gap/d);
 return [gap,boxes,boxes*d,a+b+boxes*d];
}
let table='',generation=0;
function update(){
 generation++;
 const unit=Number($('compare').value);
 const sums=[0,0,0,0],lines=[titles.join('\t')],fragment=document.createDocumentFragment();
 let alternative=0,error='',raw=$('data').value;
 if(raw.length>16384||new TextEncoder().encode(raw).length>16384)error=t[5]+' · 16 KiB';
 else for(const [i,line] of raw.split(/\r?\n/).entries()){
  if(!line.trim())continue;
  try{
   if(lines.length>128)throw Error();
   const values=calculate(line,unit),tr=document.createElement('tr');
   if(disk){
    alternative+=values.pop();
    if(!Number.isSafeInteger(alternative))throw Error();
   }
   values.forEach((n,j)=>{sums[j]+=n;if(!Number.isSafeInteger(sums[j]))throw Error()});
   values.unshift(lines.length);
   lines.push(values.join('\t'));
   for(const n of values){
    const cell=document.createElement('td');cell.textContent=fmt.format(n);tr.append(cell);
   }
   fragment.append(tr);
  }catch{error=t[5]+' · '+(i+1);break}
 }
 const ok=!error&&lines.length>1;
 $('rows').replaceChildren(ok?fragment:document.createDocumentFragment());
 $('first').textContent=ok?fmt.format(sums[metrics[0]]):'—';
 $('second').textContent=ok?fmt.format(sums[metrics[1]]):'—';
 $('status').textContent=error||(ok?'':t[4]);
 $('copy').disabled=!ok;
 lines.push([t[3],...sums].join('\t'));
 $('comparison').hidden=!ok||!unit;
 if(ok&&unit){
  const delta=alternative-sums[2];
  $('other').textContent=$('compare').selectedOptions[0].text+' · '+titles[3];
  $('bytes').textContent=fmt.format(alternative);
  $('delta').textContent=(delta>0?'+':'')+fmt.format(delta);
  lines.push('',[t[9],titles[3],titles[4],$('change').textContent].join('\t'),
   [$('block').value,sums[2],sums[3],0].join('\t'),[unit,alternative,alternative-sums[1],delta].join('\t'));
 }
 table=ok?lines.join('\n'):'';
}
$('data').oninput=$('block').onchange=$('compare').onchange=update;
$('reset').onclick=()=>{$('data').value='';update()};
$('demo').onclick=()=>{
 $('data').value=disk?'1\t3\n4097\t2\n8192\t1':'5\t2\t20\t6\n10\t0\t8\t4\n0\t5\t15\t5';
 update();
};
$('copy').onclick=async()=>{
 const id=generation;
 try{
  const host=window.webkit?.messageHandlers?.documentEditor;
  if(host){
   if(await host.postMessage('clip\n'+table)!=='OK')throw Error();
  }else await navigator.clipboard.writeText(table);
  if(id===generation)$('status').textContent=t[6]}
 catch{if(id===generation)$('status').textContent=t[7]}
};
update();
