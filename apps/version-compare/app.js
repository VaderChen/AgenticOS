'use strict';
const $=id=>document.getElementById(id);
const language=navigator.language.split('-')[0];
const labels={
 zh:'版本比較|載入範例|清除|依 SemVer 排序，每行一個版本，最多 48 筆。建置資訊不影響順位。|最高版本|目前版本（選填）|版本清單|只顯示正式版|版本|類型|與目前比較|複製表格|複製最高版本|正式版|先行版|較新|同順位|較舊|格式錯誤|已複製|複製失敗|已排除|請輸入版本|沒有正式版',
 en:'Compare Versions|Example|Clear|SemVer order, one version per line, up to 48. Build metadata does not affect precedence.|Highest|Current (optional)|Versions|Releases only|Version|Type|vs. current|Copy table|Copy highest|Release|Prerelease|Newer|Equal|Older|Invalid input|Copied|Copy failed|Excluded|Enter versions|No releases',
 ja:'バージョン比較|例|クリア|SemVer 順。1 行に 1 件、最大 48 件。ビルド情報は順位に影響しません。|最高バージョン|現在のバージョン（任意）|バージョン一覧|正式版のみ|バージョン|種類|現在と比較|表をコピー|最高版をコピー|正式版|リリース前|新しい|同順位|古い|入力エラー|コピー済み|コピー失敗|除外|入力してください|正式版なし',
 ko:'버전 비교|예시|지우기|SemVer 순서로 한 줄에 하나씩 최대 48개. 빌드 정보는 순위에 영향을 주지 않습니다.|최고 버전|현재 버전 (선택)|버전 목록|정식 버전만|버전|유형|현재와 비교|표 복사|최고 버전 복사|정식|사전 출시|최신|동일 순위|이전|입력 오류|복사됨|복사 실패|제외|버전을 입력하세요|정식 버전 없음'
};
const t=(labels[language]||labels.en).split('|');
document.documentElement.lang=labels[language]?navigator.language:'en';
document.title=t[0];
['title','demo','reset','hint','latest','base','list','only','version','type','relation','copy','copyTop'].forEach((id,i)=>$(id).textContent=t[i]);
const ranges={
 zh:'版本範圍（選填）|只顯示較新版|目前版本符合範圍|目前版本不在範圍內|請先輸入目前版本|沒有符合條件的版本|Cargo 語法 · 多個條件用逗號分隔',
 en:'Requirement (optional)|Newer only|Current version matches|Current version outside range|Enter a current version|No matching versions|Cargo syntax · Separate constraints with commas',
 ja:'バージョン範囲（任意）|新しい版のみ|現在の版は範囲内です|現在の版は範囲外です|現在の版を入力してください|該当する版はありません|Cargo 形式 · 複数条件はカンマ区切り',
 ko:'버전 범위 (선택)|새 버전만|현재 버전이 범위에 포함됨|현재 버전이 범위를 벗어남|현재 버전을 입력하세요|일치하는 버전 없음|Cargo 형식 · 쉼표로 조건 구분'
};
const [rangeLabel,newerLabel,inside,outside,missing,noMatch,syntax]=(ranges[language]||ranges.en).split('|');
for(const [id,text] of Object.entries({rangeLabel,newerLabel,syntax}))$(id).textContent=text;
const numeric=s=>/^\d+$/.test(s);
function comparePart(a,b){
 if(a===b)return 0;
 if(numeric(a)!==numeric(b))return numeric(a)?-1:1;
 if(numeric(a)&&a.length!==b.length)return a.length-b.length;
 return a<b?-1:1;
}
function parse(value,index,max=128){
 const m=value.length<=max&&/^v?(\d+)\.(\d+)\.(\d+)(?:-([\w.-]+))?(?:\+([\w.-]+))?$/.exec(value);
 const invalid=()=>{throw Error(t[18]+' · '+index)};
 if(!m||value.includes('_'))invalid();
 const core=m.slice(1,4), pre=m[4]?.split('.')||[];
 if(core.some(s=>comparePart(s,'18446744073709551615')>0)||
    [...core,...pre].some(s=>/^0\d+$/.test(s))||[...pre,...(m[5]?.split('.')||[])].includes(''))invalid();
 return {core,pre,value:value.replace(/^v/,'')};
}
function compare(a,b){
 for(let i=0;i<3;i++){
  const d=comparePart(a.core[i],b.core[i]);
  if(d)return d;
 }
 return comparePre(a,b);
}
function comparePre(a,b){
 if(!a.pre.length||!b.pre.length)return b.pre.length-a.pre.length;
 for(let i=0;i<Math.min(a.pre.length,b.pre.length);i++){
  const d=comparePart(a.pre[i],b.pre[i]);
  if(d)return d;
 }
 return a.pre.length-b.pre.length;
}
// 保留數字字串，不把 64 位元版本號轉成浮點數，也不必計算上界加一。
function requirement(text){
 const invalid=()=>{throw Error(t[18]+' · '+rangeLabel)};
 if(text.length>256||/[^ -~]/.test(text))invalid();
 if(/^[xX*]$/.test(text))return [];
 const parts=text.split(',');
 if(parts.length>32)invalid();
 return parts.map(part=>{
  const m=/^(>=|<=|[=<>~^])? *(\d+)(?:\.(\d+|[xX*]))?(?:\.(\d+|[xX*]))?([-+].*)?$/.exec(part.trim());
  if(!m)invalid();
  const fields=m.slice(2,5).filter(v=>v!==undefined);
  const core=fields.filter(numeric);
  const wild=fields.length!==core.length;
  if((wild&&numeric(m[4]))||(m[5]&&core.length!==3))invalid();
  const full=[...core,'0','0'].slice(0,3).join('.')+(m[5]||'');
  return {...parse(full,rangeLabel,256),length:core.length,op:m[1]||(wild?'=':'^')};
 });
}
function matches(v,terms){
 let allowPre=!v.pre.length;
 for(const c of terms){
  const major=comparePart(v.core[0],c.core[0]);
  const minor=comparePart(v.core[1],c.core[1]);
  const patch=comparePart(v.core[2],c.core[2]);
  const pre=comparePre(v,c);
  if(!major&&!minor&&!patch&&c.pre.length)allowPre=true;
  // 省略的次版本或修訂號只比較已指定的部分。
  const diff=major||(c.length>=2?minor:0)||(c.length===3?patch||pre:0);
  const equal=!diff&&!pre;
  switch(c.op){
   case '=': if(!equal)return false;break;
   case '>': if(diff<=0)return false;break;
   case '<': if(diff>=0)return false;break;
   case '>=': if(diff<=0&&!equal)return false;break;
   case '<=': if(diff>=0&&!equal)return false;break;
   case '~':
    if(major||(c.length>=2&&minor)||(c.length===3?patch||pre:pre)<0)return false;
    break;
   case '^':
    if(major||diff<0)return false;
    if(c.core[0]==='0'&&c.length>=2&&minor)return false;
    if(c.core[0]==='0'&&c.core[1]==='0'&&c.length===3&&patch)return false;
  }
 }
 return allowPre;
}
let table='',generation=0;
function update(){
 generation++;
 $('rows').replaceChildren();
 $('copy').disabled=$('copyTop').disabled=true;
 $('count').textContent='';
 $('top').textContent='—';
 $('match').hidden=true;
 $('count').removeAttribute('data-error');
 for(const id of ['current','requirement','versions'])$(id).removeAttribute('aria-invalid');
 let field='current';
 try{
  const current=$('current').value.trim();
  const base=current?parse(current,t[5]):null;
  const newer=$('newer').checked;
  if(newer&&!base)throw Error(missing);
  field='requirement';
  const text=$('requirement').value.trim();
  const terms=text?requirement(text):null;
  if(terms&&base){
   const ok=matches(base,terms);
   $('match').textContent=ok?inside:outside;
   $('match').toggleAttribute('data-miss',!ok);
   $('match').hidden=false;
  }
  field='versions';
  const list=[];
  for(const [i,line] of $('versions').value.split('\n').entries()){
   if(!line.trim())continue;
   if(list.length>=48)throw Error(t[18]+' · 48');
   list.push(parse(line.trim(),i+1));
  }
  const sorted=list.filter(v=>(!$('stable').checked||!v.pre.length)&&
    (!terms||matches(v,terms))&&(!newer||compare(v,base)>0)).sort((a,b)=>compare(b,a));
  $('top').textContent=sorted[0]?.value||(list.length?(terms||newer?noMatch:t[23]):t[22]);
  $('count').textContent=sorted.length+' / '+list.length+(list.length>sorted.length?' · '+t[21]+' '+(list.length-sorted.length):'');
  const rows=[t.slice(8,11)];
  for(const version of sorted){
   const diff=base?compare(version,base):0;
   const row=[version.value,version.pre.length?t[14]:t[13],!base?'—':diff>0?t[15]:diff<0?t[17]:t[16]];
   rows.push(row);
   const tr=$('rows').insertRow();
   if(diff>0)tr.className='newer';
   for(const value of row)tr.insertCell().textContent=value;
  }
  table=rows.map(r=>r.join('\t')).join('\n');
  $('copy').disabled=$('copyTop').disabled=!sorted.length;
 }catch(e){
  $(field).setAttribute('aria-invalid','true');
  $('count').dataset.error='';
  $('count').textContent=e.message;
 }
}
async function copy(text){
 const id=generation;
 try{
  const bridge=window.webkit?.messageHandlers?.documentEditor;
  if(!bridge||await bridge.postMessage('clip\n'+text)!=='OK')await navigator.clipboard.writeText(text);
  if(id===generation)$('count').textContent=t[19];
 }catch{if(id===generation)$('count').textContent=t[20]}
}
$('copy').onclick=()=>copy(table);
$('copyTop').onclick=()=>copy($('top').textContent);
function fill(current,versions){
 $('current').value=current;
 $('versions').value=versions;
 $('stable').checked=$('newer').checked=false;
 $('requirement').value='';
 update();
}
$('reset').onclick=()=>fill('','');
$('demo').onclick=()=>fill('1.9.0','1.10.0\n1.9.0+linux\nv2.0.0-rc.2\n2.0.0-rc.10\n1.8.3');
document.oninput=update;
update();
