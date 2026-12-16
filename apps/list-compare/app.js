'use strict';
const $ = id => document.getElementById(id);
const locale = navigator.language.split('-')[0];
const messages = {
  zh:'清單核對|範例|交換|清除|每行一筆。可貼上試算表，指定比對欄。列號顯示前 8 筆。|欄號|略過標題|去除前後空白|忽略大小寫|全部|數量不同|僅 A|僅 B|共有|重複|複製結果|項目|筆數|列號|已複製|請檢查欄號、內容或長度|上一頁|下一頁',
  en:'Compare lists|Example|Swap|Clear|One item per line. Paste spreadsheet columns. First 8 row numbers shown.|Column|Skip header|Trim|Ignore case|All|Different counts|Only A|Only B|Both|Duplicates|Copy results|Item|Count|Rows|Copied|Check column, content or length|Previous|Next',
  ja:'リスト照合|例|入替|クリア|改行区切り、表の貼り付けに対応。行番号は最初の8件を表示。|列|見出しを除く|空白を除く|大小文字を無視|すべて|件数の差|Aのみ|Bのみ|共通|重複|結果をコピー|項目|件数|行番号|コピー済み|列、内容、長さを確認してください|前へ|次へ',
  ko:'목록 비교|예시|교환|지우기|한 줄에 하나씩 또는 표를 붙여 넣으세요. 처음 8개 행 번호를 표시합니다.|열|제목 제외|공백 제거|대소문자 무시|전체|개수 다름|A만|B만|공통|중복|결과 복사|항목|개수|행 번호|복사됨|열과 내용 및 길이를 확인하세요|이전|다음'
};
document.documentElement.lang = messages[locale] ? navigator.language : 'en';
const t = (messages[locale] || messages.en).split('|');
document.title = t[0];
['title','demo','swap','reset','hint'].forEach((id,i)=>$(id).textContent=t[i]);
$('trimName').textContent=t[7];
$('foldName').textContent=t[8];
$('filter').setAttribute('aria-label',t[0]);
t.slice(9,15).forEach(label=>$('filter').add(new Option(label)));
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
const headers=[t[16], 'A '+t[17], 'B '+t[17], 'A '+t[18], 'B '+t[18]];
for(const title of headers){
  const th=document.createElement('th');
  th.scope='col';
  th.textContent=title;
  document.querySelector('thead tr').append(th);
}
let page=0, data=[];
const grid=document.querySelector('.grid');
function render(){
  const body=document.querySelector('tbody');
  body.replaceChildren();
  for(const row of data.slice(page*50,page*50+50)){
    const tr=body.insertRow();
    if(row[1]!==row[2]) tr.dataset.diff='';
    const th=document.createElement('th');
    th.scope='row';
    th.textContent=row[0];
    tr.append(th);
    for(const value of row.slice(1)) tr.insertCell().textContent=value;
  }
  grid.scrollTop=0;
  $('prev').disabled=!page;
  $('next').disabled=(page+1)*50>=data.length;
  $('copy').disabled=!data.length;
  $('page').textContent=data.length ? (page*50+1)+'–'+Math.min(data.length,50*(page+1))+' / '+data.length : '0';
}
const encoder=new TextEncoder();
function compare(){
  const rows=new Map(), totals=[0,0];
  page=0;
  try {
    sides.forEach(([input,col,header],side)=>{
      if(!col.validity.valid || encoder.encode(input.value).length>1048576) throw Error(t[20]);
      const lines=input.value.replace(/^\uFEFF/,'').split('\n');
      if(lines.at(-1)==='') lines.pop();
      if(lines.length>50000) throw Error(t[20]);
      lines.forEach((line,i)=>{
        if((!i && header.checked)||!line.trim()) return;
        let value=line.split('\t')[col.valueAsNumber-1];
        if(value===undefined || /\p{Cc}/u.test(value)) throw Error(t[20]+' · '+(side?'B':'A')+' '+(i+1));
        if(!value.trim()) return;
        if($('trim').checked) value=value.trim();
        if(encoder.encode(value).length>1024) throw Error(t[20]);
        const key=$('fold').checked ? value.toLowerCase() : value;
        if(!rows.has(key)) rows.set(key,[value,0,0,[],[]]);
        const row=rows.get(key);
        if(++row[1+side]<=8) row[3+side].push(i+1);
        totals[side]++;
      });
    });
    data=[...rows.values()].filter(([,a,b])=>[true,a!==b,!b,!a,a&&b,a>1||b>1][$('filter').selectedIndex]);
    $('status').textContent='A '+totals[0]+'   ·   B '+totals[1]+'   ·   '+t[13]+' '+[...rows.values()].filter(([,a,b])=>a&&b).length;
  } catch(e){data=[]; $('status').textContent=e.message;}
  render();
}
let timer;
document.oninput=()=>{clearTimeout(timer);$('copy').disabled=true;timer=setTimeout(compare,100)};
$('filter').onchange=compare;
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
  $('filter').selectedIndex=0;$('trim').checked=true;$('fold').checked=false;
  compare();
};
$('demo').onclick=()=>{
  $('reset').click();
  sides[0][0].value='A01\nB02\nB02\nC03';
  sides[1][0].value='B02\nC03\nD04';
  compare();
};
$('copy').onclick=async()=>{
  const text=[headers,...data].map(row=>row.map(s=>/^\s*[=+@-]/.test(s)?"'"+s:s).join('\t')).join('\n');
  try {
    const bridge=window.webkit?.messageHandlers?.documentEditor;
    if(!bridge || await bridge.postMessage('clip\n'+text)!=='OK') await navigator.clipboard.writeText(text);
    $('status').textContent=t[19];
  } catch {
    const output=document.createElement('textarea');
    output.readOnly=true;output.value=text;output.ariaLabel=t[15];
    $('status').replaceChildren(output);output.select();
  }
};
compare();
