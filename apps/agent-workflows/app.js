'use strict';
const $ = id => document.getElementById(id);
const form = $('workflow');
const host = window.webkit?.messageHandlers?.documentEditor;
const encoder = new TextEncoder();
const bytes = value => encoder.encode(value).length;
const fields = new Map();
const drafts = new Map();
let catalog = [], selected, sequence = 0, copied = '', pending = false;
const examples = {
  get 'context-review'(){
    return {request:JSON.stringify({budget_bytes:12288,compare_bytes:[4096,8192,16384],draft:'還有哪些工作未完成？',messages:[
      {role:'user',content:'整理發行前的測試清單。'},
      {role:'assistant',content:'早期紀錄，測試環境與原始結果。'.repeat(200)},
      {role:'user',content:'列出手機測試。'},{role:'assistant',content:'直向和橫向均通過。'},
      {role:'user',content:'還有桌面嗎？'},{role:'assistant',content:'等待桌面測試。'}
    ]},null,2)};
  },
  'reconcile-review': {request:JSON.stringify({ledger:'A-10,60\nA-10,40\nB-02,-20\nC-03,10',statement:'A-10,100\nB-02,-10',filter:'review'},null,2)},
  'budget-review': {request:JSON.stringify({data:'設備,12000,8900,4100\n場地,8000,6000,500'},null,2)},
  'aging-review': {request:JSON.stringify({as_of:'2026-12-31',data:'青禾,A001,2026-12-01,1200,300\n明川,B013,2027-01-10,850'},null,2)},
  'output-regression': {request:JSON.stringify({suite:{expect:[{pointer:'/數量',gte:1}],cases:[{id:'A'},{id:'B'}]},outputs:{A:{數量:0},B:{數量:3}},baseline:{A:{數量:2},B:{數量:0}}},null,2)},
  'output-review': {request:JSON.stringify({schema:{type:'object',required:['編號'],properties:{編號:{type:'integer',minimum:1}}},value:{編號:0}},null,2)},
  'pivot-review': {text:'門市,月份,收入\n北,一月,80\n北,一月,40\n北,二月,60\n南,一月,30',from:'csv',query:JSON.stringify({group_by:[1],pivot:[2],sum:[3],avg:[3]},null,2)},
  'table-quality': {request:JSON.stringify({data:'編號,日期\n001,2026-12-01\n001,2026-02-29',rules:[{column:1,unique:true},{column:2,kind:'date'}]},null,2)},
  'cashflow-review': {request:JSON.stringify({data:'2026-12-01,稿費,1800\n2026-12-02,交通,-60.50',group:'category'},null,2)},
  'storage-review': {request:JSON.stringify({data:'120,src/main.rs\n80,src/lib.rs\n60,README',group:'extension'},null,2)},
  'list-reconciliation': {left:'A-102\nA-103\nA-104\nA-104', right:'A-102\nA-104\nA-105'},
  'json-record-changes': {before:'[{"id":1,"name":"檔案","count":3}]',after:'[{"id":1,"name":"檔案","count":4}]',key:'/id'},
  'log-review': {text:'09:00 INFO 開始同步\n09:02 WARN 連線較慢\n09:03 ERROR 等候逾時\n09:04 INFO 重試成功'},
  'mail-merge-preview': {request:JSON.stringify({template:'{{name}} 您好，請在 {{day}} 前確認出席。',data:'name,day\n林小姐,週五\n黃先生,週三'},null,2)},
  'table-review': {request:JSON.stringify({before:'ID,庫存\nA01,3\nA02,8',after:'ID,庫存\nA01,4\nA03,5',keys:['ID']},null,2)},
  'project-review': {request:JSON.stringify({start:'2026-12-18',rows:'A\t規劃\t2\nB\t實作\t3\tA\nC\t測試\t2\tB',weekdays:true},null,2)},
  'attendance-review': {shifts:'2026-12-16\t14:00\t22:00\n2026-12-17\t06:00\t14:00',minimum_minutes:'660'},
  'score-target': {items:'[{"name":"平時","weight":"40","score":"84"},{"name":"期末","weight":"60"}]',target:'80'},
  'bill-settlement': {people:'[{"name":"小林","paid":"600"},{"name":"小陳","paid":"360"},{"name":"小許","paid":"0"}]',decimals:'0'},
  'schedule-review': {expression:'0 9 * * MON-FRI',after:'2026-12-16T08:00'},
  'image-layout': {source:'4032x3024',target:'1920x1080',anchor:'center',paper:'297x210',ppi:'300'}
};
const shortFields = new Set(['path','source','target','anchor','paper','ppi','pid','decimals','expression','after','minimum_minutes','key']);
const names = {
  references:'全部單號數',reference:'單號',review:'待核對',ledger:'帳本',statement:'對帳單',ledger_rows:'帳本筆數',statement_rows:'對帳單筆數',
  ledger_count:'該單帳本筆數',statement_count:'該單對帳單筆數',ledger_total:'帳本合計',statement_total:'對帳單合計',difference:'差額',absolute_difference:'差額絕對值合計',
  mismatch:'金額不同',netted:'明細不同',ledger_only:'僅帳本',statement_only:'僅對帳單',
  as_of:'基準日',billed:'原額',paid:'已結清額',outstanding:'未結清',overdue:'已逾期',earliest_due:'最早到期日',
  max_days_overdue:'最長逾期天數',open_count:'未結清筆數',settled_count:'已結清筆數',invoice:'單號',buckets:'帳齡分布',
  comparison:'與基準比較',regressions:'退步',fixes:'修復',passed:'通過',failed:'未通過',missing_outputs:'缺少輸出',baseline_passed:'基準通過',pass_rate_bps:'通過率（基點）',
  valid:'符合規格',issues:'問題',keyword:'規則',pointer:'路徑',truncated:'已節錄',
  both:'兩邊都有', unique:'不重複項目',duplicates:'重複項目',left_only:'只有左側',right_only:'只有右側',
  completed_percent:'完成權重（%）',maximum:'最高總分',minimum:'最低總分',weight:'權重',
  name:'名稱',contribution:'加權分數',share_percent:'占比（%）',score:'分數',counts:'次數',lines:'行號',
  offset:'起點',blank_rows:'空白列',tasks:'任務',critical_count:'關鍵任務數',days:'天數',
  start:'開始',finish:'完成',weekdays:'僅計工作日',attendance_days:'出勤日數',break_minutes:'休息分鐘',
  work_minutes:'工作分鐘',longest_streak_days:'最長連續天數',gross_minutes:'總分鐘',duration:'時長',
  expression:'排程規則',complete:'已完成',day_match:'日期條件',anchor:'對齊方式',source:'來源',
  total:'總計', left:'原始清單', right:'待核對清單', different:'差異項目', same:'相同項目',
  matched:'符合筆數', total_rows:'總列數', added:'新增', removed:'移除', changed:'變更',
  average:'目前平均', required_average:'待評平均至少', target:'目標', status:'狀態', count:'數量',
  next_offset:'下一頁起點', items:'明細', rows:'資料列', records:'紀錄', before:'原始', after:'更新',
  value:'內容', key:'鍵值', left_count:'左側次數',right_count:'右側次數', browser_state:'瀏覽器狀態',
  p95_us:'P95（微秒）', over_budget:'超時次數', elapsed_ms:'取樣間隔（毫秒）'
};
function el(tag, text, css) {
  const node=document.createElement(tag);
  if(text!==undefined) node.textContent=text;
  if(css) node.className=css;
  return node;
}
function status(text,kind='') {
  $('status').textContent=text;
  $('status').dataset.kind=kind;
}
function resetOutput() {
  $('result').hidden=true;
  $('output').replaceChildren();
  copied='';
}
function inputs() {
  return Object.fromEntries(Array.from(fields, ([name,input])=>[name,input.value]));
}
function idle() {
  resetOutput();
  status(fields.size ? '先檢查參數，或直接執行唯讀範本。' : '不需要填入資料。執行後會在本機取樣。');
}
function busy(flag) {
  pending=flag;
  $('detail').setAttribute('aria-busy',String(flag));
  for(const control of document.querySelectorAll('button, input, textarea, select')) control.disabled=flag;
  if(!flag && copied) $('copy').disabled=bytes(copied)>16384;
}
async function request(method,params={}) {
  const id=++sequence;
  const payload=JSON.stringify({jsonrpc:'2.0',id,method,params});
  if(bytes(payload)>262144) throw Error('單次請求上限為 256 KiB，請縮短資料。');
  if(!host) throw Error('請從 AgenticOS 應用程式庫開啟內建的「Agent 工作範本」。');
  const raw=await host.postMessage('prompt\n'+payload);
  if(typeof raw!=='string'||!raw.startsWith('{')) throw Error('工作範本無法使用，請回到已解鎖的視窗重試。');
  const response=JSON.parse(raw);
  if(response.jsonrpc!=='2.0'||response.id!==id) throw Error('回應識別碼不符，請重新載入。');
  if(response.error) throw Error(response.error.message);
  return response.result;
}
const steps = item => item._meta?.['agenticos/tools'] || [];
function select(item) {
  if(pending||!item||item===selected) return;
  if(selected) drafts.set(selected.name,inputs());
  selected=item;
  for(const button of $('list').children) {
    if(button.dataset.name===item.name) button.setAttribute('aria-current','true');
    else button.removeAttribute('aria-current');
  }
  $('heading').textContent=item.title;
  $('description').textContent=item.description;
  $('steps').replaceChildren();
  steps(item).forEach((name,i)=>{
    const li=el('li');
    li.append(el('b',i+1),el('code',name));
    $('steps').append(li);
  });
  fields.clear();
  $('fields').replaceChildren();
  for(const arg of item.arguments) {
    const choices=item._meta?.['agenticos/choices']?.[arg.name];
    const menu=Array.isArray(choices)&&choices.length>0;
    const multiline=!menu&&!shortFields.has(arg.name);
    const row=el('div',undefined,'field'+(multiline?' multiline':'')+(arg.name==='request'||arg.name==='text'||arg.name==='path'?' wide':''));
    const input=el(menu?'select':multiline?'textarea':'input');
    if(menu)for(const value of choices){
      const label=item.name==='process-io'?ioLabels[value]:value;
      const initial=item.name==='process-io'&&value==='total';
      input.add(new Option(label||value,value,initial,initial));
    }
    input.name=arg.name;
    input.id='arg-'+arg.name;
    input.required=arg.required;
    input.spellcheck=false;
    if(['pid','decimals','minimum_minutes','ppi'].includes(input.name)) input.inputMode='numeric';
    if(multiline) input.rows=item.arguments.length===1?6:4;
    input.value=drafts.get(item.name)?.[arg.name]??input.value;
    const label=el('label',arg.description);
    label.htmlFor=input.id;
    row.append(label,input);
    fields.set(arg.name,input);
    $('fields').append(row);
  }
  $('sample').hidden=!Object.hasOwn(examples,item.name);
  $('reset').hidden=$('fields').hidden=!fields.size;
  $('inputTitle').textContent=fields.size?'輸入資料':'本機唯讀查詢';
  form.hidden=false;
  $('detail').scrollTop=0;
  idle();
}
function filter() {
  const words=$('filter').value.trim().normalize('NFKC').toLowerCase().split(/\s+/);
  let count=0;
  for(const button of $('list').children) {
    button.hidden=!words.every(word=>button.dataset.search.includes(word));
    if(!button.hidden) count++;
  }
  $('count').textContent=count===catalog.length?String(count):count+' / '+catalog.length;
  $('empty').hidden=!!count;
}
async function load() {
  if(pending) return;
  busy(true);
  status('正在讀取本機範本…');
  let items;
  try {
    items=(await request('prompts/list')).prompts;
    if(!Array.isArray(items)) throw Error('無法讀取範本清單。');
  } catch(e) { status(e.message,'error');return; }
  finally { busy(false); }
  const previous=selected?.name;
  if(selected) drafts.set(previous,inputs());
  selected=null;
  catalog=items;
  $('list').replaceChildren();
  for(const item of items) {
    const button=el('button');
    button.type='button';
    button.dataset.name=item.name;
    button.dataset.search=[item.title,item.name,item.description,...steps(item)].join(' ').normalize('NFKC').toLowerCase();
    button.append(el('span',item.title),el('span',item.name,'slug'));
    button.onclick=()=>select(item);
    $('list').append(button);
  }
  filter();
  if(items.length) {
    const first=items.find(item=>item.name===previous)||items[0];
    select(first);
    const active=$('list').querySelector('[aria-current]');
    if(active&&!active.hidden) active.scrollIntoView({block:'nearest',inline:'nearest'});
  } else {
    form.hidden=true;
    resetOutput();
    status('此工作階段沒有可用的唯讀範本。');
  }
}
function display(value) {
  if(value===null) return '—';
  if(typeof value==='boolean') return value?'是':'否';
  return String(value);
}
const scalar=value=>value==null||typeof value!=='object';
const caption=key=>Object.hasOwn(names,key)?names[key]:key;
// 僅為可讀的小型資料列建立表格。長文字和深層物件留在可展開的詳細資料。
function cell(value) {
  return scalar(value) || (Array.isArray(value) && value.length<=8 && value.every(scalar));
}
function table(rows) {
  if(!Array.isArray(rows)||!rows.length) return null;
  const sample=rows.slice(0,20);
  if(!sample.every(row=>row&&typeof row==='object'&&!Array.isArray(row))) return null;
  const keys=[...new Set(sample.flatMap(row=>Object.keys(row)))];
  if(!keys.length||keys.length>10||!sample.every(row=>Object.values(row).every(cell))) return null;
  const wrap=el('div',undefined,'table'), grid=el('table');
  const head=grid.createTHead().insertRow();
  for(const key of keys) head.append(el('th',caption(key)));
  const body=grid.createTBody();
  for(const row of sample) {
    const tr=body.insertRow();
    for(const key of keys) tr.insertCell().textContent=Object.hasOwn(row,key)?display(row[key]):'—';
  }
  wrap.append(grid);
  if(rows.length>sample.length) wrap.append(el('small','僅顯示前 20 筆，共 '+rows.length+' 筆。'));
  return wrap;
}
// 圖與數值來自同一份快照。重複的長條只作視覺提示，名稱和數值留在表格裡。
function amount(kib) {
  if(kib==null) return '—';
  const [unit,scale]=kib>=1048576?['GiB',1048576]:kib>=1024?['MiB',1024]:['KiB',1];
  return (kib/scale).toLocaleString('zh-TW',{maximumFractionDigits:2})+' '+unit;
}
function meter(n,max) {
  const track=el('span',undefined,'meter'),fill=el('i');
  track.setAttribute('aria-hidden','true');
  fill.style.width=(max>0?Math.min(100,100*n/max):0)+'%';
  track.append(fill);
  return track;
}
function memoryValues(entries) {
  const list=el('dl',undefined,'memory-values');
  for(const [label,value] of entries){
    const pair=el('div');
    pair.append(el('dt',label),el('dd',value));
    list.append(pair);
  }
  return list;
}
function systemMemory(data) {
  const view=el('div',undefined,'memory-summary');
  const pct=(data.used_bytes*100/data.total_bytes).toFixed(1);
  view.append(memoryValues([
    ['使用中 · '+pct+'%',amount(data.used_bytes/1024)],
    [data.available_estimated?'估計可用':'可用',amount(data.available_bytes/1024)],
    ['實體容量',amount(data.total_bytes/1024)]
  ]),meter(data.used_bytes,data.total_bytes));
  if(data.swap?.total_bytes) view.append(el('small','交換空間已用 '+amount(data.swap.used_bytes/1024)+' / '+amount(data.swap.total_bytes/1024)));
  const percent=v=>Number.isFinite(v)?v.toFixed(2)+'%':'未知';
  view.append(el('small','記憶體停等（10 秒平均） · 部分工作 '+percent(data.pressure?.some?.avg10)+
    ' · 全部工作 '+percent(data.pressure?.full?.avg10)));
  return view;
}
function memoryChanges(data) {
  const view=el('div',undefined,'memory-summary');
  view.append(memoryValues([['已比對',String(data.compared)],['增加',String(data.increased)],
    ['減少',String(data.decreased)],['取樣間隔',data.elapsed_ms+' ms']]));
  const groups=[['增加',data.largest_increases],['減少',data.largest_decreases]];
  // 兩個方向使用同一尺度，讓兩張表上的長條可以直接比較。
  const max=Math.max(...groups.map(([,rows])=>Math.abs(rows[0]?.delta_kib||0)));
  if(!max) view.append(el('p',data.compared?'可比對程序的 RSS 均無變化。':'沒有可比對的程序，請稍後重新取樣。','coverage'));
  for(const [direction,rows] of groups){
    if(!rows.length) continue;
    const grid=el('table',undefined,'ranking');
    grid.createCaption().textContent='常駐記憶體'+direction+' · 前 '+rows.length+' 筆';
    const head=grid.createTHead().insertRow();
    for(const label of ['程序 / PID','增減','目前 RSS']){
      const cell=el('th',label);
      cell.scope='col';
      head.append(cell);
    }
    const body=grid.createTBody();
    for(const item of rows){
      const row=body.insertRow(),name=el('th'),n=Math.abs(item.delta_kib);
      name.scope='row';
      name.append(el('bdi',item.name),el('small',String(item.pid)));
      row.append(name);
      row.insertCell().append(el('span',(item.delta_kib>0?'+':'−')+amount(n)),meter(n,max));
      row.insertCell().textContent=amount(item.rss_kib);
    }
    view.append(grid);
  }
  view.append(el('small','兩輪可讀程序 '+data.first_readable+' / '+data.second_readable+'。僅比較 PID 與啟動時間相同的程序。RSS 含共享頁，請勿加總。'));
  return view;
}
function treeMemory(data) {
  const view=el('div',undefined,'memory-summary');
  const {sampled,visible,discovery:d,skipped:s,limited,complete}=data;
  view.append(memoryValues([
    ['分攤 PSS'+(complete?'':' 小計'),amount(data.pss_kib)],['私有常駐',amount(data.private_kib)],
    ['常駐 RSS',amount(data.rss_kib)],['取樣程序',sampled+' / '+visible]
  ]));
  if(!complete) {
    const gaps=[[d.vanished+d.unreadable+d.changed,'筆索引缺漏（所屬未知）'],[s.vanished,'個程序已退出'],
      [s.changed,'個程序身分變更'],[s.unreadable,'個程序無法讀取'],[limited,'個程序超過取樣上限']];
    view.append(el('p',(sampled?'部分資料':'無可用資料')+' · '+gaps.filter(([n])=>n).map(([n,reason])=>n+' '+reason).join('、'),'coverage'));
  }
  if(data.top.length) {
    const grid=el('table',undefined,'ranking');
    grid.createCaption().textContent='根 PID '+data.pid+' · 分攤常駐量前 '+data.top.length+' 名';
    const head=grid.createTHead().insertRow();
    for(const label of ['程序 / PID','PSS','私有常駐']) {
      const cell=el('th',label);
      cell.scope='col';
      head.append(cell);
    }
    const body=grid.createTBody(),max=data.top[0].pss_kib;
    for(const member of data.top) {
      const row=body.insertRow(),label=el('th');
      label.scope='row';
      const name=el('bdi',member.name+(member.name_truncated?'…':''));
      label.append(name,el('small',String(member.pid)+(member.pid===data.pid?' · 根':'')));
      row.append(label);
      const pss=row.insertCell();
      pss.append(el('span',amount(member.pss_kib)),meter(member.pss_kib,max));
      row.insertCell().textContent=amount(member.private_kib);
    }
    view.append(grid);
  }
  view.append(el('small','PSS 按比例分攤共用頁面。RSS 可能重複計入共用頁面，請勿將兩者相加。'));
  return view;
}
const ioLabels={
  total:'儲存讀寫合計',read:'儲存讀取',write:'儲存寫入',
  logical_total:'邏輯讀寫合計',logical_read:'邏輯讀取',logical_write:'邏輯寫入',
  calls:'系統呼叫合計',read_calls:'讀取系統呼叫',write_calls:'寫入系統呼叫'
};
function ioRanking(data){
  const view=el('div',undefined,'memory-summary io-summary');
  const {sort_by:key,compared_rates:rates,compared_processes:n,active_processes:active,processes}=data;
  const calls=key.endsWith('calls'),logical=key.startsWith('logical_');
  const field=direction=>(logical?'logical_':'')+direction+(calls?'_calls':'_bytes')+'_per_sec';
  const selected=key.includes('read')?'read':key.includes('write')?'write':'total';
  function rate(value){
    if(!n||!Number.isFinite(value))return '未知';
    if(calls)return value.toLocaleString('zh-TW',{maximumFractionDigits:1})+' 次/s';
    return value<1024?value.toLocaleString('zh-TW',{maximumFractionDigits:1})+' B/s':amount(value/1024)+'/s';
  }
  const maximum=processes[0]?.[field(selected)];
  view.append(memoryValues([['可比對程序',String(n)],['指標有活動',String(active)],
    ['全部讀取',rate(rates?.read)],['全部寫入',rate(rates?.write)]]));
  if(processes.length){
    const grid=el('table',undefined,'ranking');
    grid.createCaption().textContent=ioLabels[key]+' · 前 '+processes.length+' 名';
    const head=grid.createTHead().insertRow();
    for(const label of ['程序 / PID','讀取','寫入']){
      const cell=el('th',label);
      cell.scope='col';
      head.append(cell);
    }
    const body=grid.createTBody();
    for(const item of processes){
      const row=body.insertRow(),name=el('th');
      name.scope='row';
      name.append(el('bdi',item.name),el('small',String(item.pid)),meter(item[field(selected)],maximum));
      row.append(name);
      for(const direction of ['read','write'])row.insertCell().textContent=rate(item[field(direction)]);
    }
    view.append(grid);
  }else view.append(el('p',n?'可比對程序在所選指標上沒有活動。':'沒有可比對的程序，請稍後重新取樣。','coverage'));
  const scans=[data.first_scan,data.second_scan];
  const counts=key=>scans.map(s=>s?.[key]??'未知').join(' / ');
  view.append(el('small','兩輪可讀 '+counts('readable')+'，權限不足 '+counts('permission_denied')+
    '，無法讀取或已結束 '+counts('unavailable_or_exited')+'。合計含榜外程序及已回收子程序的記帳。'));
  view.append(el('small',calls?'讀寫系統呼叫含快取、管線及通訊端，與裝置 IOPS 不同。':
    logical?'邏輯讀寫含快取與管線，無法據此推算磁碟流量。':'寫入依核心標記髒頁的時間記帳。程序合計與裝置實際吞吐量可能不同。'));
  return view;
}
function directorySpace(data) {
  const view=el('div',undefined,'memory-summary directory-space');
  const size=n=>n<1024?n+' B':amount(n/1024);
  const labels={
    images:'圖片',audio:'音訊',video:'影片',documents:'文件',archives:'壓縮檔',packages:'套件',
    'disk-images':'磁碟映像',models:'模型',code:'程式碼','hard-links':'硬連結',other:'其他',metadata:'中繼資料',
    week:'7 天內',month:'超過 7 至 30 天',year:'超過 30 至 365 天',older:'超過 365 天',future:'未來時間',unknown:'時間未知',
    zero:'未配置空間',under_1m:'未滿 1 MiB','1m_10m':'1 至未滿 10 MiB','10m_100m':'10 至未滿 100 MiB',
    '100m_1g':'100 MiB 至未滿 1 GiB',at_least_1g:'1 GiB 以上'
  };
  const modes=[
    ['類型','kind',data.categories,data.allocated_bytes],
    ['修改時間','period',data.ages.buckets,data.ages.allocated_bytes],
    ['配置大小','range',data.sizes.buckets,data.sizes.allocated_bytes]
  ];
  view.append(memoryValues([['總配置空間',size(data.allocated_bytes)],['一般檔案',data.files_count.toLocaleString('zh-TW')+' 個'],
    ['檔案配置空間',size(data.regular_allocated_bytes)],['檔案邏輯大小',size(data.regular_logical_bytes)]]));
  const skipped=[['讀取失敗',data.read_errors],['略過掛載點',data.skipped_mounts],['略過循環',data.skipped_cycles],
    ['略過重複硬連結',data.duplicate_links]].filter(([,n])=>n>0).map(([label,n])=>label+' '+n);
  if(skipped.length)view.append(el('p',skipped.join('，')+'。','coverage'));
  const label=el('label','分組方式','row'),select=el('select'),groups=el('div');
  for(const [title,key] of modes)select.add(new Option(title,key));
  label.append(select);
  view.append(label,groups);
  function render(){
    const [,key,rows,total]=modes[select.selectedIndex];
    groups.replaceChildren(el('small',key==='kind'?'含中繼資料，按檔案類型統計。':'僅計一般檔案。'));
    if(!rows.length)groups.append(el('p','此資料夾沒有一般檔案。'));
    for(const row of rows){
      const header=el('div',undefined,'row');
      header.append(el('b',labels[row[key]]||row[key]),el('small',row.items+' 項'),el('span',size(row.allocated_bytes),'push'));
      const files=row.largest_files||[],item=el(files.length?'details':'div',undefined,'group');
      const title=files.length?el('summary'):item;
      title.append(header,meter(row.allocated_bytes,total));
      if(files.length)item.append(title);
      for(const file of files){
        const line=el('div',undefined,'file');
        line.append(el('bdi',file.name),el('small',size(file.allocated_bytes)));
        item.append(line);
      }
      groups.append(item);
    }
  }
  select.onchange=render;
  render();
  return view;
}
function contextReport(data) {
  const comparison=data.comparison;
  const view=el('div',undefined,'memory-summary context-report');
  const number=n=>n.toLocaleString('zh-TW');
  const capacity=n=>n==null?'無符合項目':n%1024?number(n)+' B':n/1024+' KiB';
  const range=([start,end])=>start===end?'第 '+start+' 則':'第 '+start+'–'+end+' 則';
  view.append(memoryValues([
    ['完整原文最小容量',capacity(comparison.smallest_full_bytes)],
    ['無須新摘要的最小容量',capacity(comparison.smallest_fit_bytes)],
    ['歷史訊息',data.history_messages+' 則'+(data.draft_included?' ＋ 草稿':'')]
  ]));
  const wrap=el('div',undefined,'table'),grid=el('table');
  wrap.tabIndex=0;
  wrap.setAttribute('role','region');
  wrap.setAttribute('aria-label','對話容量比較');
  grid.createCaption().textContent='依候選容量試算，單位為位元組。';
  const head=grid.createTHead().insertRow();
  for(const title of ['容量','已用與餘量','保留原文','略過原文','摘要計畫']){
    const th=el('th',title);th.scope='col';head.append(th);
  }
  const body=grid.createTBody();
  for(const row of comparison.items){
    const tr=body.insertRow(),plan=row.compaction_plan;
    tr.dataset.plan=plan.status;
    const header=el('th',capacity(row.budget_bytes));
    header.scope='row';
    if(row.budget_bytes===data.budget_bytes)header.append(el('small','主預算'));
    tr.append(header);
    const spare=row.remaining_bytes;
    tr.insertCell().append(number(row.dialogue_bytes),meter(row.dialogue_bytes,row.budget_bytes),
      el('small',(spare<0?'超出 ':'剩餘 ')+number(Math.abs(spare)),spare<0?'over':''));
    const retained=tr.insertCell();
    retained.append(row.retained_history_messages+' 則');
    if(row.summarized_history_messages)retained.append(el('small','另摘要 '+row.summarized_history_messages+' 則'));
    const omitted=tr.insertCell();
    omitted.append(row.omitted_history_messages+' 則');
    if(row.omitted_range)omitted.append(el('small',range(row.omitted_range)));
    if(row.recalled_history_messages)omitted.append(el('small','另引 '+row.recalled_history_messages+' 則片段'));
    const action=tr.insertCell();
    if(plan.status==='ready'){
      action.append('可摘要 '+plan.batches+' 批',el('small',range([plan.first,plan.through])));
    }else{
      action.textContent=({fits:row.summarized_history_messages?'沿用摘要':'完整保留',
        manual:'超過自動批次上限',no_room:'近期訊息過長',no_history:'無舊問答可摘要'})[plan.status]||'無法判定';
    }
  }
  wrap.append(grid);
  view.append(wrap,el('p','只計對話 JSON，未計工具與系統提示。摘要計畫尚未執行。','coverage'));
  return view;
}
function drawStep({name,result},index) {
  const out=$('output');
  out.append(el('p',(index+1)+' · '+name,'muted'));
  let data=result;
  if(typeof result?.stdout==='string') {
    try { data=JSON.parse(result.stdout); } catch { data=result.stdout; }
  }
  const info=el('dl');
  const summary=name==='context_preview'&&Array.isArray(data?.comparison?.items)?contextReport(data)
    :name==='directory_file_rankings'&&data?.categories&&data.ages?.buckets&&data.sizes?.buckets?directorySpace(data)
    :name==='rank_io_processes'&&Array.isArray(data?.processes)?ioRanking(data)
    :name==='process_tree_memory'&&Array.isArray(data?.top)?treeMemory(data)
    :name==='top_memory_changes'&&Array.isArray(data?.largest_increases)&&Array.isArray(data?.largest_decreases)?memoryChanges(data)
    :name==='memory_status'&&data?.total_bytes>0?systemMemory(data):null;
  let grid=summary||table(data);
  if(!summary&&data&&typeof data==='object'&&!Array.isArray(data)) {
    for(const [key,value] of Object.entries(data)) {
      if(value==null) continue;
      if(!grid) grid=table(value);
      if(scalar(value)&&info.childElementCount<12&&display(value).length<=200) {
        const pair=el('div');
        pair.append(el('dt',caption(key)),el('dd',key==='status'&&value==='pending'?'待評':display(value)));
        info.append(pair);
      }
    }
  }
  if(info.childElementCount) out.append(info);
  if(grid) out.append(grid);
  const raw=el('details');
  raw.open=!info.childElementCount&&!grid;
  const text=typeof data==='string'?data:JSON.stringify(data,null,2);
  const clipped=text.length>16000;
  raw.append(el('summary',clipped?'詳細資料（節錄）':'詳細資料'),el('pre',clipped?text.slice(0,16000)+'…':text));
  out.append(raw);
}
function show(title,text) {
  copied=text;
  $('resultTitle').textContent=title;
  $('result').hidden=false;
  $('copy').textContent=title==='提示預覽'?'複製提示':'複製結果';
  if(bytes(text)>16384) $('output').prepend(el('small','超過剪貼簿 16 KiB 上限，可手動選取文字或透過 CLI 取得完整資料。'));
  $('resultTitle').scrollIntoView({block:$('output').querySelector('.memory-summary')?'start':'nearest'});
}
async function act(method) {
  if(pending||!selected) return;
  for(const field of fields.values()) field.setCustomValidity(bytes(field.value)>32768?'每個欄位最多 32 KiB。':'');
  if(!form.reportValidity()) return;
  resetOutput();
  const run=method==='agenticos/runPrompt';
  busy(true);
  status(run?'正在執行唯讀範本…':'正在檢查參數…');
  try {
    const result=await request(method,{name:selected.name,arguments:inputs()});
    if(run) {
      result.results.forEach(drawStep);
      status('已完成 '+result.results.length+' 個步驟。','ok');
      show('執行結果',JSON.stringify(result));
    } else if(method==='prompts/get') {
      const text=result.messages.map(message=>message.content.text).join('\n');
      $('output').append(el('pre',text));
      status('已產生提示，尚未執行工具。','ok');
      show('提示預覽',text);
    } else {
      status('已通過 '+result.tools.length+' 個步驟的檢查，尚未執行工具。','ok');
    }
  } catch(e) { status(e.message,'error'); }
  finally { busy(false); }
}
$('copy').onclick=async()=>{
  if(pending||!copied) return;
  busy(true);
  try {
    if(await host.postMessage('clip\n'+copied)!=='OK') throw Error();
    status('已複製到剪貼簿。','ok');
  } catch { status('無法複製，請手動選取文字。','error'); }
  finally { busy(false); }
};
$('sample').onclick=()=>{
  if(pending||!selected) return;
  const sample=examples[selected.name];
  for(const [name,field] of fields) {
    if(!field.value) field.value=sample[name]??'';
    field.setCustomValidity('');
  }
  idle();
  status('已填入空白欄位，保留原本的輸入。');
};
form.onreset=()=>{
  for(const field of fields.values()) field.setCustomValidity('');
  idle();
};
form.oninput=event=>{ event.target.setCustomValidity('');idle(); };
form.addEventListener('invalid',event=>{
  resetOutput();
  status(event.target.validity.customError?event.target.validationMessage:'請填寫必填欄位。','error');
},true);
$('preview').onclick=()=>act('prompts/get');
$('check').onclick=()=>act('agenticos/checkPrompt');
form.onsubmit=event=>{ event.preventDefault();act('agenticos/runPrompt'); };
$('filter').oninput=filter;
$('filter').onkeydown=event=>{
  if(event.key==='Enter'&&!event.isComposing) $('list').querySelector('button:not([hidden])')?.click();
};
$('reload').onclick=load;
load();
