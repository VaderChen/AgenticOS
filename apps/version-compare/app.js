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
const numeric=s=>/^\d+$/.test(s);
function comparePart(a,b){
 if(a===b)return 0;
 if(numeric(a)!==numeric(b))return numeric(a)?-1:1;
 if(numeric(a)&&a.length!==b.length)return a.length-b.length;
 return a<b?-1:1;
}
function parse(value,index){
 const m=value.length<=128&&/^v?(\d+)\.(\d+)\.(\d+)(?:-([\w.-]+))?(?:\+([\w.-]+))?$/.exec(value);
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
 if(!a.pre.length||!b.pre.length)return b.pre.length-a.pre.length;
 for(let i=0;i<Math.min(a.pre.length,b.pre.length);i++){
  const d=comparePart(a.pre[i],b.pre[i]);
  if(d)return d;
 }
 return a.pre.length-b.pre.length;
}
let table='',generation=0;
function update(){
 generation++;
 $('rows').replaceChildren();
 $('copy').disabled=$('copyTop').disabled=true;
 $('count').textContent='';
 $('top').textContent='—';
 try{
  const current=$('current').value.trim();
  const base=current?parse(current,t[5]):null;
  const list=[];
  for(const [i,line] of $('versions').value.split('\n').entries()){
   if(!line.trim())continue;
   if(list.length>=48)throw Error(t[18]+' · 48');
   list.push(parse(line.trim(),i+1));
  }
  const sorted=list.filter(v=>!$('stable').checked||!v.pre.length).sort((a,b)=>compare(b,a));
  $('top').textContent=sorted[0]?.value||(list.length?t[23]:t[22]);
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
 }catch(e){$('count').textContent=e.message}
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
 $('stable').checked=false;
 update();
}
$('reset').onclick=()=>fill('','');
$('demo').onclick=()=>fill('1.9.0','1.10.0\n1.9.0+linux\nv2.0.0-rc.2\n2.0.0-rc.10\n1.8.3');
document.oninput=update;
update();
