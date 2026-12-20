// 沿用報表的本機訊息通道，兩份明細僅存於本次視窗。
const samples=[
  'A-101,3000\nB-204,900\nB-204,1500\nC-318,1580.50\nR-004,-80\nD-625,720',
  'B-204,2400\nA-101,3000\nC-318,1460.50\nR-004,-80\nE-770,840'
];
const states={mismatch:'金額不同',ledger_only:'僅帳本',statement_only:'僅對帳單',netted:'明細不同',matched:'逐筆相符'};
const names={all:'全部',review:'待核對',...states};
const limit=12;
const ledger=$('data'), statement=ledger.cloneNode(false);
ledger.required=statement.required=false;
ledger.name='ledger';
statement.id=statement.name='statement';
$('label').textContent='帳本';
$('hint').textContent='每列填單號、金額，省略標題列。兩表請用同一幣別及正負方向，退款可填負數。';
$('title').textContent='對帳結果';
$('intro').textContent='依單號逐筆核對。相同單號會合計金額，也會標出總額相同但明細不同的單號。';
$('run').textContent='開始對帳';
const statementLabel=node('label','對帳單');
statementLabel.htmlFor='statement';
ledger.after(statementLabel,statement);
function select(id,name,options){
  const field=node('select'), label=node('label',name);
  label.htmlFor=field.id=id;
  for(const [value,text] of Object.entries(options))field.add(new Option(text,value));
  label.append(field);
  $('controls').append(label);
  return field;
}
const format=select('format','兩表格式',{csv:'CSV · 逗號',tsv:'TSV · 定位字元'});
const filter=select('filter','篩選單號',names);
document.head.append(node('style',`
  .grid>form,.grid>section{padding:12px;gap:9px}
  label[for=statement]{font-size:1.03rem;font-weight:650;color:inherit}
  textarea{min-height:7rem;line-height:1.5;resize:vertical}
  #rows .reference{border:0;background:none;padding:2px 0;color:var(--accent);font-weight:650;text-align:start;text-decoration:underline;text-underline-offset:3px;overflow-wrap:anywhere;white-space:normal}
  #lineTools{display:flex;align-items:center;gap:8px;flex-wrap:wrap}
  #lineTools strong{flex:1;min-width:6em;overflow-wrap:anywhere}
  #lineTools button{font-size:.88rem}
  #lineTools button[aria-pressed=true]{background:var(--tint);border-color:var(--accent)}
  #rows tr[data-line=unpaired] td:last-child{color:var(--error);font-weight:650}
  #breakdown{display:flex;flex-wrap:wrap;gap:5px}
  #breakdown button{flex:auto;padding:4px 6px;font-size:.84rem;min-height:32px}
  #breakdown b{margin-inline-start:.4em}
  #breakdown button[aria-pressed=true]{background:var(--tint);border-color:var(--accent)}
  #rows td,#rows th{padding:7px 5px}
  #rows td:last-child{font-size:.86rem;color:var(--muted)}
  #rows tr[data-state=mismatch] td:nth-child(4),
  #rows tr[data-state=ledger_only] td:nth-child(4),
  #rows tr[data-state=statement_only] td:nth-child(4){font-weight:650;color:var(--error)}
  #rows tr[data-state=netted] td:last-child{font-weight:650;color:var(--accent)}
  #totals{background:var(--canvas);padding:7px 10px;border-radius:8px;color:var(--muted);font-size:.87rem;overflow-wrap:anywhere}
  @container (width < 425px){
    #rows td{padding:4px 7px}
    #rows td::before{font-weight:400}
  }
  @media(pointer:coarse){#breakdown button,#rows .reference,#lineTools button{min-height:44px}}
`));
const breakdown=node('div'),totals=node('p');
breakdown.id='breakdown';
breakdown.setAttribute('role','group');
breakdown.setAttribute('aria-label','依核對狀態篩選，再按一次顯示全部');
totals.id='totals';
$('summary').after(totals,breakdown);
const tools=node('div'),back=node('button','返回單號'),ref=node('strong'),only=node('button','只看未配對');
tools.id='lineTools';
tools.hidden=true;
back.id='backToList';
only.id='onlyUnpaired';
back.type=only.type='button';
tools.append(back,ref,only);
totals.after(tools);
let listPage=null;
const buttons=new Map();
for(const [id,name] of Object.entries(states)){
  const button=node('button',name+' '),count=node('b');
  button.type='button';
  button.append(count);
  button.onclick=()=>{
    filter.value=filter.value===id?'all':id;
    refresh();
  };
  breakdown.append(button);
  buttons.set(id,{button,count});
}
function meter(){
  $('size').textContent=(size(ledger.value)+size(statement.value)).toLocaleString()+' B';
  $('demo').disabled=Boolean(ledger.value||statement.value);
}
// 共用複製流程結束時會依第一欄重設控制項，雙表須同時檢查兩欄。
for(const id of ['tsv','copy']){
  const copy=$(id).onclick;
  $(id).onclick=()=>copy().finally(meter);
}
function clearReport(){
  reset();
  breakdown.hidden=totals.hidden=tools.hidden=true;
  listPage=null;
  ref.textContent='';
  $('title').textContent='對帳結果';
  const sep=format.value==='csv'?',':'\t';
  ledger.placeholder='A-101'+sep+'1200.50\nA-101'+sep+'300';
  statement.placeholder='A-101'+sep+'1500.50';
  meter();
}
function money(s){
  const [whole,part]=s.split('.');
  return whole.replace(/\B(?=(\d{3})+(?!\d))/g,',')+'.'+part;
}
async function fetchPage(offset,options){
  if(!ledger.value&&!statement.value)throw Error('帳本或對帳單至少一邊要有資料。');
  const text=JSON.stringify({ledger:ledger.value,statement:statement.value,format:format.value,...options,offset,limit});
  if(size(text)>65536)throw Error('報表請求超過 64 KiB，請依單號分批核對。');
  const {structuredContent:result}=await request('tools/call',{name:'reconcile_report',arguments:{request:text}});
  return result;
}
function paginate({offset,items,groups,next_offset:next},load){
  $('nav').hidden=groups<=limit;
  $('page').textContent=groups?(offset+1)+'–'+(offset+items.length)+' / '+groups:'';
  $('prev').dataset.enabled=String(offset>0);
  $('next').dataset.enabled=String(next!==null);
  $('prev').onclick=()=>load(Math.max(0,offset-limit));
  $('next').onclick=()=>load(next);
}
function openLines(reference,offset=0,review=false){
  const opening=tools.hidden;
  task(async()=>{
    const result=await fetchPage(offset,{reference,filter:review?'review':'all'});
    const {detail:d,items,groups}=result;
    const table=items.map(r=>[reference,r.amount,r.ledger_row??'—',r.statement_row??'—',
      r.ledger_row===null?'僅對帳單':r.statement_row===null?'僅帳本':'已配對']);
    show(result,{'已配對':d.matched_pairs+' 組','帳本未配對':d.ledger_unmatched+' 筆','對帳單未配對':d.statement_unmatched+' 筆'},
      (review?'未配對':'全部明細')+' · '+groups+' 筆 · 來源列號從 1 起算',
      ['單號','金額','帳本列','對帳單列','配對結果'],table);
    items.forEach((r,i)=>{$('rows').children[i].dataset.line=r.ledger_row&&r.statement_row?'paired':'unpaired';});
    breakdown.hidden=true;
    tools.hidden=false;
    $('title').textContent='單號明細';
    totals.textContent='帳本 '+money(d.ledger_total)+'　 ·　對帳單 '+money(d.statement_total)+'　 ·　差額 '+money(d.difference);
    ref.textContent=reference;
    only.setAttribute('aria-pressed',String(review));
    only.onclick=()=>openLines(reference,0,!review);
    back.onclick=()=>task(()=>{
      renderList(listPage);
    }).finally(()=>{
      meter();
      const i=listPage.items.findIndex(r=>r.reference===reference);
      $('rows').children[i]?.querySelector('button')?.focus();
    });
    paginate(result,n=>openLines(reference,n,review));
    status(groups?'同額依出現順序配對。列號對應兩份輸入的原始資料列。':'此單號已全部配對。');
  }).finally(()=>{meter();if(opening&&!tools.hidden)back.focus();});
}
function renderList(result){
  listPage=result;
  tools.hidden=true;
  $('title').textContent='對帳結果';
  const {items,groups,summary:s}=result;
  for(const [key,{button,count}] of buttons){
    button.setAttribute('aria-pressed',String(result.filter===key));
    count.textContent=s.counts[key];
  }
  const labels=['單號','帳本','對帳單','差額','核對狀態'];
  const table=items.map(r=>[r.reference,r.ledger??'—',r.statement??'—',r.difference,states[r.status]]);
  const caption=names[result.filter]+' · '+groups+' 個單號 · 差額為帳本減對帳單';
  show(result,{'待核對單號':s.review+' / '+s.references,'淨差額':money(s.difference),'差額絕對值合計':money(s.absolute_difference)},caption,labels,table);
  items.forEach((item,i)=>{
    const tr=$('rows').children[i];
    tr.dataset.state=item.status;
    const link=node('button',item.reference);
    link.className='reference';
    link.type='button';
    link.setAttribute('aria-label','查看單號明細 '+item.reference);
    link.onclick=()=>openLines(item.reference);
    tr.cells[0].replaceChildren(link);
    if(item.ledger_count>1||item.statement_count>1){
      tr.cells[0].append(node('br'),node('small',item.ledger_count+' 筆 / '+item.statement_count+' 筆'));
    }
  });
  totals.textContent='帳本 '+s.ledger_rows+' 筆　'+money(s.ledger_total)+'　 ·　對帳單 '+s.statement_rows+' 筆　'+money(s.statement_total);
  breakdown.hidden=totals.hidden=false;
  paginate(result,run);
  status('共 '+s.references+' 個單號，'+s.review+' 個待核對。'+(groups?'目前顯示 '+items.length+' 個。':'此篩選沒有符合的單號。'));
}
function run(offset){
  task(async()=>{
    try{renderList(await fetchPage(offset,{filter:filter.value}));}
    catch(error){clearReport();throw error;}
  }).finally(meter);
}
function refresh(){if(listPage)run(0);}
$('form').oninput=e=>{if(e.target!==filter)clearReport();};
filter.onchange=refresh;
$('form').onsubmit=e=>{e.preventDefault();run(0);};
for(const field of [ledger,statement])field.onkeydown=e=>{
  if(!e.isComposing&&e.key==='Enter'&&(e.ctrlKey||e.metaKey)){e.preventDefault();$('form').requestSubmit();}
};
$('demo').onclick=()=>{
  if(ledger.value||statement.value)return;
  $('form').reset();
  [ledger.value,statement.value]=samples;
  clearReport();
  run(0);
};
$('clear').onclick=()=>{$('form').reset();clearReport();ledger.focus();};
clearReport();
