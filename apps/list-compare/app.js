'use strict';
const $ = id => document.getElementById(id);
const locale = navigator.language.split('-')[0];
const messages = {
  zh:'清單核對|範例|交換|清除|貼上試算表，依序配對最多 8 欄（如 A 用 1,2，B 用 2,1）。列號顯示前 8 筆。|欄號|略過標題|去除前後空白|忽略大小寫|全部|數量不同|僅 A|僅 B|共有|重複|複製結果|項目|筆數|列號|已複製|請檢查欄號、內容或長度|上一頁|下一頁|A 較多|B 較多|差額由大到小|未配對|數量相同|共有但數量不同',
  en:'Compare lists|Example|Swap|Clear|Match up to 8 spreadsheet columns in order (A 1,2 and B 2,1). First 8 row numbers shown.|Column|Skip header|Trim|Ignore case|All|Different counts|Only A|Only B|Both|Duplicates|Copy results|Item|Count|Rows|Copied|Check column, content or length|Previous|Next|More in A|More in B|Largest gap first|Unmatched|Equal counts|Shared with different counts',
  ja:'リスト照合|例|入替|クリア|表の最大8列を順に照合（例 A 1,2 と B 2,1）。行番号は最初の8件を表示。|列|見出しを除く|空白を除く|大小文字を無視|すべて|件数の差|Aのみ|Bのみ|共通|重複|結果をコピー|項目|件数|行番号|コピー済み|列、内容、長さを確認してください|前へ|次へ|A が多い|B が多い|差の大きい順|未照合|件数が同じ|共通で件数が異なる',
  ko:'목록 비교|예시|교환|지우기|최대 8개 열을 순서대로 비교합니다 (예 A 1,2 및 B 2,1). 처음 8개 행 번호를 표시합니다.|열|제목 제외|공백 제거|대소문자 무시|전체|개수 다름|A만|B만|공통|중복|결과 복사|항목|개수|행 번호|복사됨|열과 내용 및 길이를 확인하세요|이전|다음|A가 더 많음|B가 더 많음|차이가 큰 순|미일치|개수 같음|공통 항목 중 개수 다름'
};
document.documentElement.lang = messages[locale] ? navigator.language : 'en';
const t = (messages[locale] || messages.en).split('|');
document.title = t[0];
['title','demo','swap','reset','hint'].forEach((id,i)=>$(id).textContent=t[i]);
$('trimName').textContent=t[7];
$('foldName').textContent=t[8];
$('filter').setAttribute('aria-label',t[0]);
$('gapName').textContent=t[25];
t.slice(9,15).concat(t.slice(23,25),t.slice(27,29)).forEach(label=>$('filter').add(new Option(label)));
const unmatchedLabel=({zh:'未配對列',ja:'未照合の行',ko:'미대응 행'})[locale]||'Unmatched rows';
$('filter').add(new Option(unmatchedLabel,'unmatched'));
const pairLabel=({zh:'已配對列',ja:'照合済みの行',ko:'대응 행'})[locale]||'Paired rows';
$('filter').add(new Option(pairLabel,'paired'));
const cleanText=({
  zh:['去重後保留列','去重後排除列','來源','保留首筆','保留末筆','保留列號','複製完整列','依選定清單的比對欄去重，點列號可查看原文。複製完整列會包含所有頁面，不會改動來源。'],
  en:['Kept rows','Discarded rows','Source','Keep first','Keep last','Kept row','Copy full rows','Deduplicate the selected list by key. Select a row number to inspect it. Copy includes every page and leaves the source intact.'],
  ja:['重複除去後の行','除外した行','対象','先頭を残す','末尾を残す','残す行番号','行全体をコピー','選択したリストのキー列で重複を除きます。行番号で原文を確認できます。全ページをコピーし、元のデータは変更しません。'],
  ko:['유지한 행','제외한 행','원본','첫 행 유지','마지막 행 유지','유지한 행 번호','전체 행 복사','선택한 목록의 키 열로 중복을 제거합니다. 행 번호를 눌러 원문을 확인하세요. 원본은 변경하지 않고 모든 페이지를 복사합니다.']
});
const c=cleanText[locale]||cleanText.en;
$('filter').add(new Option(c[0],'retained'));
$('filter').add(new Option(c[1],'discarded'));
$('sourceName').textContent=c[2];
$('keep').add(new Option(c[3],'first'));
$('keep').add(new Option(c[4],'last'));
$('keep').setAttribute('aria-label',c[5]);
const cleaning=()=>['retained','discarded'].includes($('filter').value);
const sourceSide=()=>$('source').selectedIndex;
const paired=()=>$('filter').value==='paired';
$('copy').textContent=t[15];
$('prev').ariaLabel=t[21];
$('next').ariaLabel=t[22];
const sides = ['A','B'].map(name=>{
  const panel=$('side').content.firstElementChild.cloneNode(true);
  panel.querySelector('strong').textContent=name;
  panel.querySelectorAll('span').forEach((el,i)=>el.textContent=t[i+5]);
  const text=panel.querySelector('textarea');
  text.setAttribute('aria-label',name);
  $('inputs').append(panel);
  return [text,...panel.querySelectorAll('input')];
});
let headers=[];
function setHeaders(columns){
  document.querySelector('thead tr').replaceChildren();
  const keys=columns[0].map((n,i)=>columns[0].length===1?t[16]:'A'+n+' ↔ B'+columns[1][i]);
  const label=$('filter').value==='unmatched'?unmatchedLabel:t[18];
  headers=[...keys];
  if(!paired()) headers.push('A '+t[17],'B '+t[17]);
  headers.push('A '+label,'B '+label);
  if($('gap').checked) headers.push('A − B');
  if(cleaning()){
    const side=sourceSide(),name=side?'B':'A';
    headers=[...columns[side].map(n=>name+n),name+' '+t[18]];
    if($('filter').value==='discarded')headers.push(c[5]);
  }
  for(const title of headers){
    const th=document.createElement('th');
    th.scope='col';
    th.textContent=title;
    document.querySelector('thead tr').append(th);
  }
}
let page=0, data=[], keptLines=null, sourceRows=null;
// 切換保留規則只重建列號索引，顯示或複製時才讀取該側實際欄值。
function displayRow(item){
  if(!cleaning())return item;
  const fields=sourceRows[item-1].split('\t');
  const parts=cached.columns[sourceSide()].map(n=>$('trim').checked?fields[n-1].trim():fields[n-1]);
  return item===keptLines[item]?[parts,item]:[parts,item,keptLines[item]];
}
const grid=document.querySelector('.grid');
function rowValues(row){
  if(cleaning())return row.slice(1).map(n=>[n]);
  if(paired()) return [[row[1]],[row[2]]];
  const skip=$('filter').value==='unmatched'?Math.min(row[1],row[2]):0;
  return [row[1],row[2],row[3].slice(skip,skip+8),row[4].slice(skip,skip+8)];
}
function locate(side,number){
  if(!cached) return;
  const input=sides[side][0];
  const lines=input.value.split('\n');
  let start=0;
  for(let i=0;i<number-1;i++) start+=lines[i].length+1;
  input.focus();
  input.setSelectionRange(start,start+lines[number-1].length);
  input.scrollTop=Math.max(0,(number-0.5)*parseFloat(getComputedStyle(input).lineHeight)-input.clientHeight/2);
}
function render(){
  const body=document.querySelector('tbody');
  body.replaceChildren();
  for(const item of data.slice(page*50,page*50+50)){
    const row=displayRow(item);
    const tr=body.insertRow();
    if(!cleaning() && !paired() && row[1]!==row[2]) tr.dataset.diff='';
    const th=document.createElement('th');
    th.scope='row';
    th.textContent=row[0][0];
    tr.append(th);
    for(const part of row[0].slice(1)) tr.insertCell().textContent=part;
    rowValues(row).forEach((value,i)=>{
      const cell=tr.insertCell();
      if(!Array.isArray(value)){
        cell.className='count';
        cell.textContent=value;
        return;
      }
      const side=cleaning()?sourceSide():i%2;
      for(const number of value){
        if(cell.childNodes.length) cell.append(',');
        const jump=document.createElement('button');
        jump.className='line';
        jump.textContent=number;
        jump.setAttribute('aria-label',(side===0?'A ':'B ')+t[18]+' '+number);
        jump.onclick=()=>locate(side,number);
        cell.append(jump);
      }
    });
    if($('gap').checked) tr.insertCell().textContent=row[1]-row[2];
  }
  grid.scrollTop=0;
  $('prev').disabled=!page;
  $('next').disabled=(page+1)*50>=data.length;
  $('copy').disabled=!data.length;
  $('copyRows').disabled=!data.length;
  $('copyRows').textContent=c[6]+' ('+data.length+')';
  $('sourceActions').hidden=!paired() && $('filter').value!=='unmatched';
  for(const [i,key] of ['A','B'].entries()){
    const button=$('copy'+key);
    const n=paired()?data.length:cached?.unmatched[i]||0;
    button.disabled=!n;
    if(paired()) button.textContent=({zh:'複製 '+key+' 已配對列',ja:key+' の照合済み行をコピー',ko:key+' 대응 행 복사'})[locale]||'Copy paired '+key+' rows';
    else button.textContent=({zh:'複製 '+key+' 未配對列',ja:key+' の未照合行をコピー',ko:key+' 미대응 행 복사'})[locale]||'Copy unmatched '+key+' rows';
    button.textContent+=' ('+n+')';
  }
  $('page').textContent=data.length ? (page*50+1)+'–'+Math.min(data.length,50*(page+1))+' / '+data.length : '0';
}
const encoder=new TextEncoder();
let cached=null;
const summary=()=>cached.summary+(paired()?' · '+pairLabel+' '+data.length:'');
function applyFilter(){
  $('hint').textContent=paired()?({
    zh:'相同項目依出現順序逐筆配對。複製 A、B 完整列時，兩份結果都依 A 的列號排列。',
    ja:'同じ項目を出現順に照合します。A と B の行はどちらも A の行番号順にコピーされます。',
    ko:'같은 항목을 등장 순서대로 연결합니다. 양쪽의 전체 행을 A의 행 번호 순으로 복사합니다.'
  })[locale]||'Repeated items pair in order. Copying full rows from either list follows the row order in A.':t[4];
  $('clean').hidden=!cleaning();
  if(cleaning())$('hint').textContent=c[7];
  $('gap').disabled=paired()||cleaning();
  if($('gap').disabled) $('gap').checked=false;
  sourceRows=keptLines=null;
  if(!cached) return;
  page=0;
  setHeaders(cached.columns);
  const filter=$('filter').selectedIndex;
  if(cleaning()){
    const side=sourceSide(),last=$('keep').value==='last',retain=$('filter').value==='retained';
    // 以原始列號直接定位，沿用已分組的列號，不必對整份清單重新排序。
    sourceRows=sides[side][0].value.replace(/^\uFEFF/,'').split('\n');
    keptLines=new Uint16Array(sourceRows.length+1);
    for(const row of cached.rows){
      const lines=row[3+side];
      if(!lines.length)continue;
      const kept=last?lines.at(-1):lines[0];
      for(const line of lines)if((line===kept)===retain)keptLines[line]=kept;
    }
    data=[];
    for(let i=1;i<keptLines.length;i++)if(keptLines[i])data.push(i);
  }else if(paired()){
    // 依 A 實際列號排列，兩側相同鍵值的第 n 筆只配對一次。
    const ordered=[];
    for(const [parts,,,left,right] of cached.rows){
      for(let i=0;i<Math.min(left.length,right.length);i++)
        ordered[left[i]-1]=[parts,left[i],right[i]];
    }
    data=ordered.filter(Boolean);
  }else data=cached.rows.filter(([,a,b])=>[true,a!==b,!b,!a,a&&b,a>1||b>1,a>b,b>a,a===b,a&&b&&a!==b,a!==b][filter]);
  if($('gap').checked) data.sort((x,y)=>Math.abs(y[1]-y[2])-Math.abs(x[1]-x[2]));
  $('status').textContent=summary();
  render();
}
function compare(){
  clearTimeout(timer);
  cached=null;
  const rows=new Map(), totals=[0,0];
  page=0;
  try {
    const trim=$('trim').checked,fold=$('fold').checked;
    const columns=sides.map(([,col])=>{
      const tokens=col.value.split(/[,，、]/).map(v=>v.trim());
      const nums=tokens.map(Number);
      if(nums.length>8 || new Set(nums).size!==nums.length ||
         tokens.some((v,i)=>!/^\d+$/.test(v)||nums[i]<1||nums[i]>16384)) throw Error(t[20]);
      return nums;
    });
    if(columns[0].length!==columns[1].length) throw Error(t[20]);
    sides.forEach(([input,col,header],side)=>{
      if(!col.validity.valid || encoder.encode(input.value).length>1048576) throw Error(t[20]);
      const lines=input.value.replace(/^\uFEFF/,'').split('\n');
      if(lines.at(-1)==='') lines.pop();
      if(lines.length>50000) throw Error(t[20]);
      lines.forEach((line,i)=>{
        if((!i && header.checked)||!line.trim()) return;
        const fields=line.split('\t');
        const parts=columns[side].map(n=>{
          const value=fields[n-1];
          if(value===undefined || /\p{Cc}/u.test(value)) throw Error(t[20]+' · '+(side?'B':'A')+' '+(i+1));
          return trim ? value.trim() : value;
        });
        if(parts.some(v=>!v.trim())) return;
        if(encoder.encode(parts.join('\t')).length>1024) throw Error(t[20]);
        const key=(fold ? parts.map(v=>v.toLowerCase()) : parts).join('\t');
        if(!rows.has(key)) rows.set(key,[parts,0,0,[],[]]);
        const row=rows.get(key);
        row[1+side]++;
        row[3+side].push(i+1);
        totals[side]++;
      });
    });
    let both=0, paired=0;
    for(const [,a,b] of rows.values()){
      if(a&&b) both++;
      paired+=Math.min(a,b);
    }
    cached={columns,unmatched:totals.map(n=>n-paired),rows:[...rows.values()],summary:'A '+totals[0]+' · B '+totals[1]+' · '+t[13]+' '+both+
      ' · '+t[26]+' A '+(totals[0]-paired)+' / B '+(totals[1]-paired)};
    return applyFilter();
  } catch(e){sourceRows=keptLines=null;data=[]; $('status').textContent=e.message;}
  render();
}
let timer;
document.oninput=event=>{
  if(['filter','gap','keep','source'].includes(event.target.id)) return;
  cached=null;
  clearTimeout(timer);
  $('copyRows').disabled=$('copyA').disabled=$('copyB').disabled=true;
  $('copy').disabled=$('prev').disabled=$('next').disabled=true;
  timer=setTimeout(compare,100);
};
$('keep').onchange=$('source').onchange=$('filter').onchange=$('gap').onchange=applyFilter;
$('next').onclick=()=>{page++;render()};
$('prev').onclick=()=>{page--;render()};
$('swap').onclick=()=>{
  sides[0].forEach((a,i)=>{
    const b=sides[1][i], key=i===2?'checked':'value';
    [a[key],b[key]]=[b[key],a[key]];
  });
  compare();
};
$('reset').onclick=()=>{
  for(const [input,col,header] of sides){input.value='';col.value=1;header.checked=false;}
  $('source').selectedIndex=$('keep').selectedIndex=0;
  $('gap').checked=false;$('filter').selectedIndex=0;$('trim').checked=true;$('fold').checked=false;
  compare();
};
$('demo').onclick=()=>{
  $('reset').click();
  sides[0][0].value='A01\nB02\nB02\nC03';
  sides[1][0].value='B02\nC03\nD04';
  compare();
};
const escape=s=>/^\s*[=+@-]/.test(s)?"'"+s:s;
function copySource(side){
  const lines=sourceRows||sides[side][0].value.replace(/^\uFEFF/,'').split('\n');
  const column=side+1;
  copyText(data.map(row=>lines[(cleaning()?row:row[column])-1].split('\t').map(escape).join('\t')).join('\n'));
}
$('copyRows').onclick=()=>{if(cached&&cleaning())copySource(sourceSide())};
for(const [side,key] of ['A','B'].entries()){
  $('copy'+key).onclick=()=>{
    if(!cached) return;
    if(paired()){
      copySource(side);
      return;
    }
    if(!cached.unmatched[side]) return;
    const selected=new Set();
    for(const item of data){
      const lines=item[3+side];
      for(let i=Math.min(item[1],item[2]);i<lines.length;i++) selected.add(lines[i]);
    }
    const lines=sides[side][0].value.replace(/^\uFEFF/,'').split('\n');
    const text=lines.filter((_,i)=>selected.has(i+1))
      .map(line=>line.split('\t').map(escape).join('\t')).join('\n');
    copyText(text);
  };
}
$('copy').onclick=()=>{
  const rows=data.map(raw=>{
    const item=displayRow(raw);
    const parts=item[0], rest=rowValues(item);
    const row=[...parts.map(escape),...rest];
    if($('gap').checked) row.push(rest[0]-rest[1]);
    return row.join('\t');
  });
  const text=[headers.join('\t'),...rows].join('\n');
  copyText(text);
};
async function copyText(text){
  const source=cached;
  try {
    const bridge=window.webkit?.messageHandlers?.documentEditor;
    if(!bridge || await bridge.postMessage('clip\n'+text)!=='OK') await navigator.clipboard.writeText(text);
    if(source===cached) $('status').textContent=summary()+' · '+t[19];
  } catch {
    if(source!==cached) return;
    const output=document.createElement('textarea');
    output.readOnly=true;output.value=text;output.ariaLabel=t[15];
    $('status').replaceChildren(output);output.select();
  }
};
compare();
