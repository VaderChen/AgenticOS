'use strict';
const $=id=>document.getElementById(id);
const words={
 zh:[
  '批次套版|載入範例|清除|來源表格|文字範本|草稿預覽|允許空白值|複製這筆|複製全部|第一列為欄名。從試算表貼上時請選 TSV。|點選欄位，插入游標所在位置。',
  '表格格式|上一筆|下一筆|貼上表格並插入欄位，即可預覽草稿。|欄名重複或無效|請檢查欄數或引號|至少需要一筆資料|請檢查範本中的雙括號|請在範本中插入欄位|找不到欄位|空白值|資料超過上限|整批超過 16 KiB，可逐筆複製。|已複製|無法複製，請手動選取草稿。|資料列|有空白值的筆數|只產生草稿，不會寄送。|草稿超過 16 KiB|範本上限為 4 KiB',
  '姓名,課程,日期,教室\n小安,水彩插畫,4 月 12 日,201\n家瑜,攝影入門,4 月 15 日,103\n子文,木作設計,4 月 16 日,106\n小晴,陶藝體驗,4 月 18 日,203',
  '{{姓名}} 您好，\n\n您報名的「{{課程}}」將於 {{日期}} 開課。請提前十分鐘到 {{教室}} 教室報到。\n\n期待與您見面！'
 ],
 en:[
  'Mail Merge|Example|Clear|Source table|Template|Draft preview|Allow blanks|Copy draft|Copy all|Use a header row. Choose TSV for spreadsheets.|Select a field to insert it at the cursor.',
  'Table format|Previous|Next|Paste a table and insert a field to preview a draft.|Duplicate or invalid header|Check columns and quotes|Add at least one record|Check double braces|Insert a field into the template|Unknown field|Blank value|Data limit exceeded|Over 16 KiB. Copy one draft at a time.|Copied|Copy failed. Select the draft manually.|Row|Records with blanks|Drafts only. Nothing will be sent.|Draft exceeds 16 KiB|Template exceeds 4 KiB',
  'Name,Class,Date,Room\nSam,Watercolor,April 12,201\nAlex,Photography,April 15,103\nJo,Woodwork,April 16,106\nLee,Pottery,April 18,203',
  'Hello {{Name}},\n\nYour {{Class}} class starts on {{Date}}. Please arrive ten minutes early at room {{Room}}.\n\nSee you soon!'
 ],
 ja:[
  '差し込み作成|サンプル|クリア|データ表|テンプレート|下書きの確認|空欄を許可|この下書きをコピー|すべてコピー|先頭行は列名です。表計算には TSV を選択します。|列名を選ぶとカーソル位置に挿入します。',
  '表の形式|前へ|次へ|表を貼り付けて列名を挿入すると下書きが表示されます。|列名が重複または無効です|列数や引用符を確認してください|データを追加してください|二重波括弧を確認してください|列名を挿入してください|不明な列名|空欄|上限を超えました|16 KiB を超えました。個別にコピーできます。|コピーしました|コピーできません。手動で選択してください。|行|空欄を含む件数|送信せずに下書きだけを作成します。|下書きが 16 KiB を超えました|上限は 4 KiB です',
  '名前,講座,日付,教室\n葵,水彩画,4月12日,201\n凛,写真,4月15日,103\n光,木工,4月16日,106',
  '{{名前}}様\n\n{{講座}}の初回は{{日付}}です。開始10分前に{{教室}}教室へお越しください。'
 ],
 ko:[
  '일괄 문서 작성|예시|지우기|원본 표|서식|초안 미리 보기|빈칸 허용|현재 복사|모두 복사|첫 행은 열 이름입니다. 스프레드시트는 TSV를 선택하세요.|열을 선택하면 커서 위치에 삽입됩니다.',
  '표 형식|이전|다음|표를 붙여넣고 필드를 삽입하면 초안이 표시됩니다.|중복되거나 잘못된 열 이름|열 수와 따옴표를 확인하세요|데이터를 추가하세요|중괄호 쌍을 확인하세요|필드를 삽입하세요|알 수 없는 필드|빈 값|한도 초과|16 KiB를 초과했습니다. 하나씩 복사하세요.|복사했습니다|복사할 수 없습니다. 초안을 직접 선택하세요.|행|빈칸이 있는 행 수|초안만 만들고 보내지 않습니다.|초안이 16 KiB를 초과했습니다|서식 한도는 4 KiB입니다',
  '이름,수업,날짜,교실\n지민,수채화,4월 12일,201\n서준,사진,4월 15일,103\n수현,목공,4월 16일,106',
  '{{이름}} 님, 안녕하세요.\n\n{{수업}} 수업은 {{날짜}}에 시작합니다. 10분 전까지 {{교실}}호로 와 주세요.'
 ]
};
const lang=navigator.language.split('-')[0];
const [titles,messages,sample,pattern]=words[lang]||words.en;
document.documentElement.lang=words[lang]?navigator.language:'en';
'title example clear source pattern preview empty copy all help insert'.split(' ').forEach((id,i)=>$(id).textContent=titles.split('|')[i]);
document.title=$('title').textContent;
const [format,prev,next,start,headerError,syntax,noData,braces,noField,unknown,blank,large,tooMany,copied,failed,rowLabel,blanks,offline,tooLong,patternLimit]=messages.split('|');
for(const [id,label] of Object.entries({format,prev,next,jump:rowLabel})) $(id).setAttribute('aria-label',label);
$('template').placeholder=pattern.split('\n')[0];
const encoder=new TextEncoder(),bytes=s=>encoder.encode(s).length;
const fail=(message,id='data')=>{throw Object.assign(new Error(message),{id})};
const rowName=n=>rowLabel+' '+(n+2);
function parse(raw,d){
 const s=raw.replace(/^\uFEFF/,''),rows=[];
 let i=0,cells=0;
 while(i<s.length){
  const row=[],bad=()=>fail(rowLabel+' '+(rows.length+1)+' · '+syntax);
  do{
   let v="";
   if(s[i]==='"'){
    i++;
    for(;;){
     const j=s.indexOf('"',i);
     if(j<0)bad();
     v+=s.slice(i,j);i=j+1;
     if(s[i]!=='"')break;
     v+='"';i++;
    }
   }else{
    const start=i;
    while(i<s.length&&s[i]!==d&&s[i]!=="\n"&&s[i]!=="\r"){
     if(s[i]==='"')bad();
     i++;
    }
    v=s.slice(start,i);
   }
   row.push(v);
   if(++cells>32768||row.length>64)fail(large);
   if(s[i]!==d)break;
   i++;
  }while(true);
  if(i<s.length&&s[i]!=="\r"&&s[i]!=="\n")bad();
  if(s[i]==="\r")i++;
  if(s[i]==="\n")i++;
  if(!rows.length){
   const names=row.map(x=>x.trim());
   if(names.some(x=>!x||bytes(x)>128||/[{}\x00-\x1f\x7f-\x9f]/.test(x))||new Set(names).size!==names.length)fail(headerError);
   rows.push(names);
  }else{
   if(row.length!==rows[0].length)bad();
   rows.push(row);
   if(rows.length>4097)fail(large);
  }
 }
 return rows;
}
function compile(template,headers){
 const parts=[],uses=new Map();
 let fixed=0,count=0;
 function literal(s){
  if(s.includes('}}'))fail(braces,'template');
  if(s)parts.push(s);
  fixed+=bytes(s);
 }
 let cursor=0,begin;
 while((begin=template.indexOf('{{',cursor))>=0){
  literal(template.slice(cursor,begin));
  const end=template.indexOf('}}',begin+2);
  if(end<0)fail(braces,'template');
  const name=template.slice(begin+2,end).trim();
  const index=headers.indexOf(name);
  if(index<0)fail(unknown+' · '+name,'template');
  if(++count>64)fail(large,'template');
  uses.set(index,(uses.get(index)||0)+1);
  parts.push(index);
  cursor=end+2;
 }
 literal(template.slice(cursor));
 if(!count)fail(noField,'template');
 return {parts,uses,fixed};
}
let batch=null,current=0,version=0,timer;
function status(text,error=false){
 $('status').textContent=text;
 $('status').classList.toggle('error',error);
}
let fieldNames=[];
function setFields(names){
 if(names.length===fieldNames.length&&names.every((v,i)=>v===fieldNames[i]))return;
 fieldNames=names;
 $('fields').replaceChildren();
 for(const name of names){
  const chip=document.createElement('button');
  chip.textContent=name;
  chip.onclick=()=>{
   const box=$('template');
   box.setRangeText('{{'+name+'}}',box.selectionStart,box.selectionEnd,'end');
   box.focus();
   update(false);
  };
  $('fields').append(chip);
 }
}
function validate(){
 const template=$('template').value,data=$('data').value,allow_empty=$('allow').checked;
 const format=document.querySelector('[name=format]:checked').value;
 const size=template.length>4096?template.length:bytes(template);
 $('size').textContent=(size>4096?'>4096':size)+' / 4096 B';
 $('data').placeholder=sample.split('\n').slice(0,2).join('\n').replaceAll(',',format==='csv'?',':'\t');
 if(!data&&!template)return;
 if(data.length>65536||data.includes('\0'))fail(large);
 if(size>4096||template.includes('\0'))fail(patternLimit,'template');
 if(bytes(JSON.stringify({data,template,format,allow_empty}))>65536)fail(large);
 const [headers,...rows]=parse(data,format==='csv'?',':'\t');
 if(headers)setFields(headers);
 if(!rows.length)fail(noData);
 if(!template)return;
 const {parts,uses,fixed}=compile(template,headers);
 let total=2*(rows.length-1),blankCount=0;
 for(const [n,row] of rows.entries()){
  let length=fixed,missing=false;
  for(const [index,repeats] of uses){
   length+=bytes(row[index])*repeats;
   if(!row[index].trim()){
    if(!allow_empty)fail(rowName(n)+' · '+headers[index]+' · '+blank);
    missing=true;
   }
  }
  if(missing)blankCount++;
  if(length>16384)fail(rowName(n)+' · '+tooLong);
  total+=length;
 }
 return {rows,parts,total,blankCount,first:uses.keys().next().value};
}
function textFor(row){
 return batch.parts.map(part=>typeof part==='number'?row[part]:part).join('');
}
function display(index){
 version++;
 const {rows,parts,total,blankCount,first}=batch;
 current=Math.min(Math.max(index,0),rows.length-1);
 const row=rows[current],draft=$('draft');
 draft.replaceChildren();
 draft.classList.remove('empty');
 for(const part of parts){
  if(typeof part==='string')draft.append(part);
  else{
   const mark=document.createElement('mark');
   mark.textContent=row[part];
   draft.append(mark);
  }
 }
 draft.scrollTop=0;
 $('jump').disabled=false;
 $('jump').max=rows.length;
 $('jump').value=current+1;
 $('total').textContent='/ '+rows.length;
 $('prev').disabled=!current;
 $('next').disabled=current===rows.length-1;
 $('copy').disabled=!draft.textContent;
 $('all').disabled=!total||total>16384;
 const from=Math.max(0,Math.min(current-1,rows.length-4));
 $('records').replaceChildren();
 for(let i=from;i<Math.min(rows.length,from+4);i++){
  const button=document.createElement('button'),num=document.createElement('small'),value=document.createElement('span');
  num.textContent=rowName(i);
  value.textContent=rows[i][first]||'—';
  button.setAttribute('aria-current',String(i===current));
  button.append(num,value);
  button.onclick=()=>{display(i);$('records').querySelector('[aria-current=true]').focus()};
  $('records').append(button);
 }
 status([blankCount?blanks+' '+blankCount:'',total>16384?tooMany:''].filter(Boolean).join(' · ')||offline);
}
function resetPreview(){
 version++;
 batch=null;
 clearTimeout(timer);
 for(const id of ['prev','next','copy','all'])$(id).disabled=true;
 for(const id of ['template','data'])$(id).setAttribute('aria-invalid','false');
 $('jump').disabled=true;
 $('jump').value='';
 $('total').textContent='/ 0';
 $('records').replaceChildren();
 $('draft').classList.add('empty');
 $('draft').textContent=start;
 status(offline);
}
function update(show){
 resetPreview();
 try{
  batch=validate();
  if(batch)display(current);
 }catch(e){
  if(!e.id)throw e;
  if(show){
   $(e.id).setAttribute('aria-invalid','true');
   status(e.message,true);
  }else status('');
 }
}
async function copy(all){
 if(!batch)return;
 const text=all?batch.rows.map(textFor).join('\n\n'):textFor(batch.rows[current]);
 const rev=version;
 try{
  await navigator.clipboard.writeText(text);
  if(version===rev)status(copied);
 }catch{
  if(version===rev)status(failed,true);
 }
}
$('copy').onclick=()=>copy(false);
$('all').onclick=()=>copy(true);
$('jump').onchange=()=>{
 if(batch)display(Math.trunc(Number($('jump').value)||1)-1);
};
$('jump').onkeydown=e=>{if(e.key==='Enter')$('jump').blur()};
$('prev').onclick=()=>display(current-1);
$('next').onclick=()=>display(current+1);
function load(example){
 current=0;
 setFields([]);
 $('data').value=example?sample:'';
 $('template').value=example?pattern:'';
 $('allow').checked=false;
 document.querySelector('[value=csv]').checked=true;
 update(false);
}
$('example').onclick=()=>load(true);
$('clear').onclick=()=>load(false);
$('format').onchange=()=>{current=0;setFields([]);update(true)};
$('allow').onchange=()=>update(true);
for(const id of ['data','template']){
 $(id).oninput=()=>{
  if(id==='data'){current=0;setFields([])}
  resetPreview();
  timer=setTimeout(()=>update(false),110);
 };
 $(id).onblur=event=>{
  if(batch||event.relatedTarget?.closest('#fields')||event.relatedTarget===$('template'))return;
  update(true);
 };
}
update(false);
