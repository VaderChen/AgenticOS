'use strict';
(()=>{
const $=id=>document.getElementById(id);
const host=window.webkit?.messageHandlers?.documentEditor;
const pageSize=6;
for(const [zone,name] of [/* 城市 */].flat())$('cities').append(new Option(name,zone));
let revision=0,serial=0,data=null,selected=0;
function element(tag,text){
  const el=document.createElement(tag);
  if(text!=null)el.textContent=text;
  return el;
}
function message(text,error=false){
  $('message').textContent=text;
  $('message').classList.toggle('error',error);
}
function clear(){
  ++revision;
  data=null;
  $('results').hidden=true;
  $('empty').hidden=false;
  $('empty').textContent='設定各地成員的班表，再按「找共同時段」。只在本機計算，不發出邀請。';
  $('copySlots').disabled=$('poll').disabled=true;
  message('');
}
function edit(){
  clear();
  const rows=[...$('people').children];
  $('add').disabled=rows.length>=12;
  rows.forEach((row,i)=>{
    const remove=row.querySelector('.remove');
    remove.disabled=rows.length===1;
    for(const input of row.querySelectorAll('input')){
      input.setAttribute('aria-label',input.previousElementSibling.textContent+' · 成員 '+(i+1));
    }
    for(const day of row.querySelectorAll('.day'))day.setAttribute('aria-label','週'+day.textContent+' · 成員 '+(i+1));
    remove.setAttribute('aria-label','移除第 '+(i+1)+' 位成員');
  });
}
function add(name='',zone='',hours='09:00-18:00'){
  const row=element('div'),id='person'+(++serial);
  row.className='person';
  function field(key,label,value,max){
    const box=element('div'),input=element('input'),title=element('label',label);
    box.className=key;
    title.htmlFor=input.id=id+key;
    input.name=key;
    input.type='text';
    input.value=value;
    input.required=true;
    input.autocomplete='off';
    input.maxLength=max;
    box.append(title,input);
    row.append(box);
    return input;
  }
  const person=field('name','成員',name,80);
  field('zone','城市或 IANA 時區',zone,128).setAttribute('list','cities');
  const days=element('fieldset');
  days.append(element('legend','工作日'));
  [...'一二三四五六日'].forEach((day,index)=>{
    const button=element('button',day);
    button.type='button';
    button.className='day';
    button.value=index+1;
    button.setAttribute('aria-pressed',index<5);
    button.onclick=()=>{
      button.setAttribute('aria-pressed',button.getAttribute('aria-pressed')!=='true');
      clear();
    };
    days.append(button);
  });
  row.append(days);
  field('hours','當地時段',hours,100).setAttribute('aria-describedby','hint');
  const remove=element('button','×');
  remove.type='button';
  remove.className='remove';
  remove.onclick=()=>{
    const focus=row.nextElementSibling||row.previousElementSibling;
    row.remove();
    edit();
    focus.querySelector('input').focus();
  };
  row.append(remove);
  $('people').append(row);
  edit();
  return person;
}
function now(){
  $('at').value=new Date(Math.ceil(Date.now()/60000)*60000).toISOString().slice(0,16);
  clear();
}
function example(){
  $('people').replaceChildren();
  serial=0;
  $('at').value='2026-03-09T00:00';
  $('minutes').value='45';
  $('days').value='7';
  add('小安','台北','09:00-12:00,13:00-19:00');
  add('Sam','Europe/London','08:30-17:30');
  add('葵','東京','10:00-20:00');
}
function request(offset){
  const people=[...$('people').children].map((row,i)=>{
    const field=key=>row.querySelector('input[name='+key+']').value.trim();
    const weekdays=[...row.querySelectorAll('[aria-pressed=true]')].map(b=>b.value).join('');
    if(!weekdays){
      row.querySelector('.day').focus();
      throw Error('第 '+(i+1)+' 人須至少選擇一個工作日。');
    }
    return {name:field('name'),zone:field('zone'),hours:field('hours'),weekdays};
  });
  return {at:$('at').value+'Z',minutes:$('minutes').valueAsNumber,days:$('days').valueAsNumber,people,offset,limit:pageSize};
}
async function send(text){
  if(!host)throw Error('請從 AgenticOS 應用程式庫開啟排程。');
  const response=await host.postMessage(text);
  if(typeof response!=='string'||response.startsWith('E\t'))throw Error('請回到已解鎖的前景視窗再試一次。');
  return response;
}
const utc=s=>s.slice(0,16).replace('T',' ');
function detail(i){
  selected=i;
  const item=data.items[i];
  for(const label of $('choices').children)label.classList.toggle('selected',label.firstChild.checked);
  $('latest').textContent='最晚可在 '+utc(item.latest_start)+' UTC 開始，共有 '+item.available_minutes+' 分鐘重疊。';
  $('rows').replaceChildren();
  item.local.forEach((slot,j)=>{
    const tr=element('tr'),th=element('th',data.people[j].name);
    th.scope='row';
    th.title=data.people[j].zone;
    tr.append(th);
    for(const stamp of [slot.start,slot.end]){
      const cell=element('td',utc(stamp));
      cell.append(element('small','UTC'+stamp.slice(16)));
      tr.append(cell);
    }
    $('rows').append(tr);
  });
}
function render(report){
  data=report;
  const {offset,items,total,next_offset}=data;
  if(!items.length){
    $('empty').textContent='這段期間找不到足夠長的共同時段。可調整工作日、縮短會議或增加搜尋天數。';
    message('沒有共同時段');
    return;
  }
  $('empty').hidden=true;
  $('results').hidden=false;
  $('count').textContent='共 '+total+' 個';
  $('prev').disabled=offset===0;
  $('next').disabled=next_offset===null;
  $('pager').hidden=offset===0&&next_offset===null;
  $('page').textContent=(offset+1)+'–'+(offset+items.length)+' / '+total;
  $('copySlots').disabled=$('poll').disabled=false;
  $('choices').replaceChildren();
  items.forEach((item,i)=>{
    const label=element('label'),radio=element('input');
    label.className='choice';
    radio.name='window';
    radio.type='radio';
    radio.checked=i===0;
    radio.onchange=()=>detail(i);
    label.htmlFor=radio.id='option'+i;
    label.append(radio,element('strong',utc(item.start)),element('small',item.available_minutes+' 分鐘'));
    $('choices').append(label);
  });
  detail(0);
  message('每段取最早一場，每場 '+data.minutes+' 分鐘。');
}
async function run(offset=0){
  if($('form').getAttribute('aria-busy')==='true'||!$('form').reportValidity())return;
  clear();
  const id=revision;
  $('form').setAttribute('aria-busy','true');
  $('run').disabled=$('demo').disabled=true;
  try{
    const args={request:JSON.stringify(request(offset))};
    message('正在比對各地班表…');
    const response=JSON.parse(await send('analysis\n'+JSON.stringify({
      jsonrpc:'2.0',id,method:'tools/call',params:{name:'meeting_windows',arguments:args}
    })));
    if(id!==revision)return;
    if(response.id!==id||response.jsonrpc!=='2.0')throw Error('排程回覆識別碼不符。');
    if(response.error||response.result?.isError||!response.result?.structuredContent)
      throw Error(response.error?.message||response.result?.content?.[0]?.text||'請確認時區和工作時間。');
    render(response.result.structuredContent);
  }catch(error){if(id===revision)message(error.message,true)}
  finally{
    $('form').setAttribute('aria-busy','false');
    $('run').disabled=$('demo').disabled=false;
  }
}
async function copy(make){
  const id=revision;
  try{
    const text=make();
    if(new TextEncoder().encode(text).length>16384)throw Error('超過剪貼簿 16 KiB 上限。');
    if(await send('clip\n'+text)!=='OK')throw Error('無法複製。');
    if(id===revision)message('已複製到剪貼簿。');
  }catch(error){if(id===revision)message(error.message,true)}
}
$('form').oninput=clear;
$('form').onsubmit=e=>{e.preventDefault();run()};
$('add').onclick=()=>add().focus();
$('now').onclick=now;
$('demo').onclick=()=>{example();run()};
$('prev').onclick=()=>run(Math.max(0,data.offset-pageSize));
$('next').onclick=()=>run(data.next_offset);
$('copyRequest').onclick=()=>{if($('form').reportValidity())copy(()=>JSON.stringify(request(data?.offset||0)))};
$('copySlots').onclick=()=>copy(()=>data.slots.join('\n'));
$('poll').onclick=()=>copy(()=>JSON.stringify({slots:data.slots,people:data.people.map(p=>({name:p.name,votes:'-'.repeat(data.slots.length)}))}));
$('copyLocal').onclick=()=>copy(()=>[data.slots[selected],...data.items[selected].local.map((r,i)=>
  data.people[i].name+' ('+data.people[i].zone+') '+r.start+' / '+r.end)].join('\n'));
now();
add('小安','台北');
add('Sam','Europe/London');
})();
