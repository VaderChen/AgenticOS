const rows = [
  '青禾設計,A-071,2026-09-10,14500,2300','雲杉商行,B-142,2026-10-20,7900,3000',
  '安平製作,C-185,2026-11-05,9600.50,3600','青禾設計,A-211,2026-12-01,7800,2000',
  '松江商店,D-267,2026-12-14,8600','雲杉商行,B-302,2026-12-31,13000',
  '安平製作,C-336,2027-01-10,4800','松江商店,D-197,2026-11-26,1500,1500'
];
const names = {current:'未逾期',d1_30:'1–30 天',d31_60:'31–60 天',d61_90:'61–90 天',d91_plus:'91 天以上'};
const limit=12;
$('title').textContent='帳款餘額';
$('label').textContent='帳款明細（必填）';
$('hint').textContent='每列填往來對象、單號、到期日、原額，可附已結清額。日期用 YYYY-MM-DD，請省略標題列。';
$('intro').textContent='按基準日整理未結清款項與逾期天數。請將應收、應付及不同幣別分開統計。';
$('data').placeholder=rows.slice(0,2).join('\n');
$('data').name='data';
function control(id,text,values) {
  const label=node('label',text), field=node(values?'select':'input');
  field.name=field.id=id;
  label.htmlFor=id;
  if(values) for(const [value,title] of Object.entries(values))field.add(new Option(title,value));
  else {
    field.type='date';
    field.required=true;
    field.min='0001-01-01';
    field.max='9999-12-31';
  }
  label.append(field);
  $('controls').append(label);
  return field;
}
const asOf=control('as_of','基準日（必填）');
const format=control('format','資料格式',{csv:'CSV · 逗號',tsv:'TSV · 定位字元'});
const group=control('group','明細分組',{party:'往來對象',invoice:'單號'});
const bucket=control('bucket','篩選明細',{'':'全部未結清',...names});
// 日期以日曆日傳遞，不經 UTC 午夜換算。未支援 Temporal 時讀取本機日期欄位。
function today() {
  if(globalThis.Temporal?.Now?.plainDateISO)return Temporal.Now.plainDateISO().toString();
  const d=new Date(), pad=n=>String(n).padStart(2,'0');
  return [d.getFullYear(),pad(d.getMonth()+1),pad(d.getDate())].join('-');
}
asOf.defaultValue=today();
const css=node('style',`
  .grid>form,.grid>section {gap:8px;padding:12px}
  #periods {display:grid;gap:2px}
  #rows th,#rows td {padding-block:7px}
  #periods button {font-size:.86rem;display:grid;grid-template-columns:6em minmax(16px,1fr) minmax(6em,auto);
    align-items:center;gap:8px;padding:4px 8px;text-align:start;min-height:28px;border-color:transparent}
  #periods button[aria-pressed=true] {border-color:var(--accent);background:var(--tint)}
  #periods .track {background:var(--canvas);border-radius:3px;overflow:hidden;height:8px}
  #periods i {display:block;height:100%;background:var(--accent);border-radius:3px}
  #periods button:first-child i {background:var(--muted)}
  #periods strong {text-align:end;overflow-wrap:anywhere}
  #periods button:focus-visible {outline:2px solid var(--accent);outline-offset:1px}
  #periods button:hover {border-color:var(--accent)}
  @media(pointer:coarse){#periods button{min-height:44px}}
  @media(max-width:420px){#periods button{grid-template-columns:auto 1fr}#periods .track{grid-row:2;grid-column:1/-1}}
`);
document.head.append(css);
const chart=node('div');
chart.id='periods';
chart.hidden=true;
chart.setAttribute('role','group');
chart.setAttribute('aria-label','各帳齡未結清金額，按下篩選明細，再按一次取消');
$('summary').after(chart);
const buttons=new Map();
for(const [id,name] of Object.entries(names)) {
  const button=node('button'), value=node('strong'), track=node('span'), bar=node('i');
  track.className='track';
  track.setAttribute('aria-hidden','true');
  track.append(bar);
  button.type='button';
  button.append(node('span',name),track,value);
  button.onclick=()=>{bucket.value=bucket.value===id?'':id;refresh();};
  chart.append(button);
  buttons.set(id,{button,value,bar});
}
function money(s) {
  const [whole,fraction]=s.split('.');
  return whole.replace(/\B(?=(\d{3})+(?!\d))/g,',')+'.'+fraction;
}
async function report(offset) {
  const input={data:$('data').value,as_of:asOf.value,format:format.value,group:group.value,offset,limit};
  if(bucket.value)input.bucket=bucket.value;
  const text=JSON.stringify(input);
  if(size(text)>65536)throw Error('報表請求超過 64 KiB，請分批處理。');
  const rpc=await request('tools/call',{name:'aging_report',arguments:{request:text}});
  const result=rpc.structuredContent;
  const {items,summary:s,buckets,groups,next_offset:next}=result;
  const maximum=Math.max(...buckets.map(p=>Number(p.outstanding)));
  for(const {id,count,outstanding} of buckets){
    const {button,value,bar}=buttons.get(id);
    button.setAttribute('aria-pressed',String(input.bucket===id));
    value.textContent=money(outstanding);
    button.title=names[id]+' · '+count+' 筆 · '+value.textContent;
    bar.style.width=(maximum?Number(outstanding)*100/maximum:0)+'%';
  }
  const invoice=input.group==='invoice';
  const labels=invoice?['往來對象 · 單號','到期日','餘額','逾期天數']:['往來對象','筆數','餘額','已逾期','最長天數'];
  const data=items.map(item=>invoice?
    [item.name+' · '+item.invoice,item.earliest_due,item.outstanding,item.max_days_overdue]:
    [item.name,item.open_count,item.outstanding,item.overdue,item.max_days_overdue]);
  const caption=(names[input.bucket]||'全部未結清')+' · '+groups+(invoice?' 筆':' 組')+' · 按逾期金額排序';
  show(result,{'未結清總額':money(s.outstanding),'已逾期':money(s.overdue),'最長逾期':s.max_days_overdue+' 天'},caption,labels,data);
  chart.hidden=false;
  $('nav').hidden=groups<=limit;
  $('page').textContent=(offset+1)+'–'+(offset+items.length)+' / '+groups;
  $('prev').dataset.enabled=String(offset>0);
  $('next').dataset.enabled=String(next!==null);
  $('prev').onclick=()=>task(()=>report(Math.max(0,offset-limit)));
  $('next').onclick=()=>task(()=>report(next));
  status(result.as_of+' · 全表未結清 '+s.open_count+' 筆，已結清 '+s.settled_count+' 筆。按帳齡色條可篩選下方明細。');
}
function clearReport(){chart.hidden=true;reset();}
function refresh(){
  if(!chart.hidden)task(async()=>{
    try {await report(0);}
    catch(error){clearReport();throw error;}
  });
}
setup(rows.join('\n'),()=>report(0));
$('form').oninput=event=>{if(event.target!==bucket&&event.target!==group)clearReport();};
bucket.onchange=group.onchange=refresh;
$('demo').onclick=()=>{
  $('form').reset();
  $('data').value=rows.join('\n');
  asOf.value='2026-12-31';
  clearReport();
  $('form').requestSubmit();
};
$('clear').onclick=()=>{$('form').reset();asOf.value=today();clearReport();$('data').focus();};
