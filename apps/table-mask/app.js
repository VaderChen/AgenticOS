'use strict';
const $=id=>document.getElementById(id);
const host=window.webkit?.messageHandlers?.documentEditor;
const bytes=text=>new TextEncoder().encode(text).length;
const node=(tag,text)=>{const el=document.createElement(tag);el.textContent=text;return el};
const main=document.querySelector('main');
const actions={mask:'遮蔽',alias:'改用代號',drop:'移除',keep:'保留'};
let revision=0,busy=false,table='',columns=[];
function status(text,error=false){
  $('message').classList.toggle('error',error);
  $('message').textContent=text;
}
function invalid(bad){
  $('source').setAttribute('aria-invalid',String(bad));
  $('source').setAttribute('aria-describedby',bad?'hint message':'hint');
}
function conceal(hidden){
  $('source').hidden=hidden;
  $('concealed').hidden=!hidden;
  $('hide').textContent=hidden?'展開原文':'收起原文';
}
function buttons(){
  main.setAttribute('aria-busy',String(busy));
  $('read').disabled=busy;
  $('demo').disabled=busy||!!$('source').value;
  $('hide').disabled=!$('source').value;
  for(const id of ['run','policy','all'])$(id).disabled=busy||!columns.length;
}
function reset(source=false){
  revision++;
  table=$('raw').value='';
  for(const id of ['head','rows','summary'])$(id).replaceChildren();
  $('result').hidden=true;
  if(source){
    columns=[];
    $('rules').replaceChildren();
    $('waiting').hidden=false;
    $('rules').hidden=true;
    invalid(false);
  }
  status('');
  buttons();
}
function policy(){
  return {format:$('format').value,to:$('to').value,columns:columns.map(({name,menu})=>({name,action:menu.value}))};
}
function rules(list){
  columns=list.map(({name,action},i)=>{
    const item=node('div',''),label=node('label',name),menu=node('select','');
    label.htmlFor=menu.id='col'+i;
    item.className='rule';
    for(const [value,text] of Object.entries(actions))menu.add(new Option(text,value));
    menu.dataset.action=menu.value=action;
    menu.onchange=()=>{menu.dataset.action=menu.value;reset()};
    item.append(node('span',String(i+1).padStart(2,'0')),label,menu);
    return {name,menu,item};
  });
  $('rules').replaceChildren(...columns.map(c=>c.item));
  $('rules').hidden=false;
  $('rules').scrollTop=0;
  $('waiting').hidden=true;
}
function raw(show){
  $('raw').hidden=!show;
  $('raw').value=show?table:'';
  $('grid').hidden=show;
  $('view').textContent=show?'回到預覽':'查看全文';
}
function render(result){
  const {text,rows,fields,sample,aliases,removed,masked,guarded}=result;
  table=text;
  raw(false);
  for(const [title,n] of [['資料列',rows],['輸出欄',fields.length],['移除欄',removed],['遮蔽格',masked],['不同代號',aliases]]){
    const box=node('div','');box.append(node('dt',title),node('dd',n.toLocaleString()));$('summary').append(box);
  }
  for(const name of ['列',...fields]){
    const cell=node('th',name);cell.scope='col';$('head').append(cell);
  }
  sample.forEach((values,i)=>{
    const tr=$('rows').insertRow(),number=node('th',String(i+1));
    number.scope='row';tr.append(number);
    for(const value of values)tr.append(node('td',value));
  });
  $('title').textContent='輸出預覽'+(rows>sample.length?' · 前 '+sample.length+' 列':'');
  $('result').hidden=false;
  $('grid').scrollTop=$('grid').scrollLeft=0;
  status('已產生 '+result.format.toUpperCase()+'。'+(guarded?'已為 '+guarded+' 格的公式起始符號加上文字前綴。':'')+
    (rows>sample.length?'複製會包含全部資料列。':''));
}
async function process(discover=false){
  if(busy)return;
  reset(discover);
  const data=$('source').value;
  const id=revision;
  const args=discover?{format:$('format').value,data,inspect:true}:{...policy(),data,preview:true};
  busy=true;buttons();
  try{
    if(!data)throw Error('請貼上表格或載入範例。');
    const request=JSON.stringify(args);
    if(bytes(request)>65536)throw Error('請求超過 64 KiB，請改用命令列的 --table-mask --policy。');
    if(!host)throw Error('請從 AgenticOS 應用程式庫開啟。');
    const message=JSON.stringify({jsonrpc:'2.0',id,method:'tools/call',params:{name:'table_mask',arguments:{request}}});
    const reply=await host.postMessage('analysis\n'+message);
    if(id!==revision)return;
    if(typeof reply!=='string'||reply[0]!=='{')throw Error('無法讀取回覆。請確認前景視窗已解鎖或減少資料列。');
    const rpc=JSON.parse(reply);
    if(rpc.jsonrpc!=='2.0'||rpc.id!==id)throw Error('回覆識別碼不符。');
    if(rpc.error||rpc.result?.isError||!rpc.result?.structuredContent)
      throw Error(rpc.error?.message||rpc.result?.content?.[0]?.text||'請核對輸入和規則。');
    if(discover){
      rules(rpc.result.structuredContent.columns);
      status('已讀取 '+columns.length+' 欄，請設定要保留或改用代號的欄位。');
    }else render(rpc.result.structuredContent);
    conceal(true);
  }catch(e){
    if(id!==revision)return;
    status(e.message,true);
    if(discover){conceal(false);invalid(true);$('source').focus()}
    else if(columns.every(c=>c.menu.value==='drop'))columns[0]?.menu.focus();
  }finally{busy=false;buttons()}
}
async function copy(text){
  const id=revision;
  try{
    if(!text)return;
    if(bytes(text)>16384)throw Error('超過剪貼簿 16 KiB 上限，請使用命令列匯出。');
    if(await host.postMessage('clip\n'+text)!=='OK')throw Error('無法複製。');
    if(id===revision)status('已複製到剪貼簿。');
  }catch(e){if(id===revision)status(e.message,true)}
}
$('source').oninput=()=>reset(true);
$('format').onchange=()=>{reset(true);conceal(false)};
$('to').onchange=()=>reset();
$('read').onclick=()=>process(true);
$('run').onclick=()=>process();
$('hide').onclick=()=>conceal(!$('source').hidden);
$('view').onclick=()=>raw($('raw').hidden);
$('policy').onclick=()=>copy(JSON.stringify(policy(),null,2));
$('copy').onclick=()=>copy(table);
$('clear').onclick=()=>{
  $('source').value='';reset(true);conceal(false);$('source').focus();
};
$('all').onclick=()=>{
  for(const {menu} of columns)menu.dataset.action=menu.value='mask';
  reset();
};
$('demo').onclick=()=>{
  $('format').value=$('to').value='csv';
  $('source').value='客戶,電話,地區,金額,備註\n小安,分機 101,北區,280,自取\n小晴,分機 103,中區,450,宅配\n小安,分機 101,北區,120,自取';
  rules(['客戶','電話','地區','金額','備註'].map((name,i)=>({name,action:['alias','mask','keep','keep','drop'][i]})));
  invalid(false);
  process();
};
document.addEventListener('keydown',e=>{
  if(e.key==='Enter'&&(e.metaKey||e.ctrlKey)&&!e.isComposing){e.preventDefault();process(!columns.length)}
});
buttons();
