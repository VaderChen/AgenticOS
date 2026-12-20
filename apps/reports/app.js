const cash = document.body.dataset.app === 'office.cashflow';
const tool = cash ? 'cashflow_report' : 'storage_report';
const limit = 12;
let baseline = null;
const example = cash ? [
  '2026-11-03,專案款,38000','2026-11-07,交通,-325.50','2026-11-12,耗材,-1960',
  '2026-11-18,交通,-170','2026-12-03,專案款,29000','2026-12-05,設備,-12800',
  '2026-12-06,耗材,-885.25','2026-12-09,交通,-620','2026-12-16,場租,-4800'
] : [
  '52428800,Media/片頭.mp4','31457280,Media/片尾.MP4','500800,Docs/摘要.pdf',
  '5282072,Docs/設計稿.pdf','6594560,Artwork/01.png','9048653,Artwork/02.png',
  '18426450,Export/素材.zip','21456,README','98520,Docs/記錄.txt'
];
$('label').textContent = cash ? '收支明細' : '檔案清單';
$('title').textContent = cash ? '收支概覽' : '容量概覽';
$('hint').textContent = cash ? '每列依序填日期、分類、金額，可附備註。支出用負數，限單一幣別。' :
  '每列填位元組和路徑。匯入含隱藏檔，只列相對路徑與大小，略過符號連結。';
$('intro').textContent = cash ? '貼上沒有標題列的明細，依分類或月份比較收入、支出與淨額。' :
  '選擇本機資料夾或貼上清單，查看檔案大小和占比。產生報表後可設為基準，和下次清單比較。';
$('data').placeholder = example.slice(0,2).join('\n');
function field(id, title, options) {
  const label = node('label', title);
  label.htmlFor = id;
  const input = node(options ? 'select' : 'input');
  input.id = id;
  if (options) {
    for (const [key,name] of Object.entries(options)) input.add(new Option(name,key));
  } else input.type = 'date';
  label.append(input);
  $('controls').append(label);
}
const categories={images:'圖片',audio:'音訊',video:'影片',documents:'文件',archives:'壓縮檔',
  packages:'安裝套件','disk-images':'磁碟映像',models:'模型權重',code:'程式碼與設定',other:'其他檔案'};
field('format','資料格式',{csv:'CSV · 逗號',tsv:'TSV · 定位字元'});
field('group','分組方式',cash ? {category:'分類',month:'月份'} : {extension:'副檔名',category:'檔案類別',folder:'直屬資料夾',tree:'逐層瀏覽',file:'檔案路徑排行'});
if (cash) {
  field('from','起始日（選填）');
  field('to','結束日（選填）');
} else {
  field('category','類別篩選',{'':'所有類別',...categories});
  $('category').parentElement.style.gridColumn='1 / -1';
  $('group').addEventListener('input',()=>{
    if ($('group').value==='category') $('category').value='';
  });
  const label = node('label','單檔大小（選填）');
  label.htmlFor = 'sizeRange';
  label.style.gridColumn = '1 / -1';
  const input = node('input');
  input.id = 'sizeRange';
  input.placeholder = '不限 · 例如 >=10MiB 或 1KB..2MB';
  input.autocomplete = 'off';
  input.spellcheck = false;
  const choices = node('datalist');
  choices.id = 'sizes';
  for (const value of ['0','<1MiB','1MiB..10MiB','>=10MiB','>=100MiB','>=1GiB'])
    choices.append(new Option(value,value));
  input.setAttribute('list',choices.id);
  label.append(input,choices);
  $('controls').append(label);
}
function storageUnit(bytes) {
  let n = Number(bytes), i = 0;
  const units = ['B','KiB','MiB','GiB','TiB','PiB','EiB'];
  while (Math.abs(n) >= 1024 && i < units.length-1) { n /= 1024; i++; }
  return n.toLocaleString('zh-TW',{maximumFractionDigits:2}) + ' ' + units[i];
}
function signedUnit(bytes) {
  return (Number(bytes)>0 ? '+' : '')+storageUnit(bytes);
}
const rowName=(data,row)=>!cash && data.group==='category' ? categories[row.name] : row.name||'無副檔名';
function showChanges(data,tree,name) {
  const {summary:s,items}=data;
  const metrics={'基準容量':storageUnit(s.baseline_bytes),'目前容量':storageUnit(s.bytes),'淨增減':signedUnit(s.delta_bytes)};
  const labels=tree?['名稱','類型']: [name];
  labels.push('基準','目前','增減');
  const rows=items.map(row=>{
    const cells=tree?[row.name,row.kind==='folder'?'資料夾':'檔案']:[rowName(data,row)];
    const state=!row.baseline_count?'新增 ':!row.count?'移除 ':'';
    // 「—」表示清單內沒有這一組。空檔案保留 0 B。
    cells.push(row.baseline_count?storageUnit(row.baseline_bytes):'—',row.count?storageUnit(row.bytes):'—',
               state+signedUnit(row.delta_bytes));
    return cells;
  });
  const bars=items.map(row=>share(Math.abs(Number(row.delta_bytes)),s.max_abs_delta_bytes));
  const caption='新增 '+s.added_groups+' 組 · 移除 '+s.removed_groups+' 組 · 容量或筆數變動 '+s.changed_groups+' 組'+
    (data.groups?' · 依增減幅度排序':' · 沒有符合篩選條件的檔案')+
    (data.excluded?' · 篩選排除基準 '+data.baseline_excluded.count+' 筆、目前 '+data.excluded.count+' 筆':'');
  show(data,metrics,caption,labels,rows,bars);
  items.forEach((item,i)=>{
    const row=$('rows').rows[i], cells=row.cells;
    const count=tree?2:1;
    cells[count].title=item.baseline_count+' 筆 · '+item.baseline_bytes+' B';
    cells[count+1].title=item.count+' 筆 · '+item.bytes+' B';
    cells[count+2].title=item.delta_bytes+' B';
    if(Number(item.delta_bytes)<0)row.querySelector('.bar i').style.background='var(--muted)';
  });
}
function money(value) {
  const [whole,part] = value.split('.');
  return whole.replace(/\B(?=(\d{3})+(?!\d))/g,',') + '.' + part;
}
const share = (value, total) => +total ? (+value/+total)*100 : 0;
// 只保存目錄名稱與頁碼，回到上層時沿用原始清單重新計算。
function browse(items, trail, offset) {
  const scope = trail.at(-1)?.path || '';
  const nav = node('div');
  nav.className = 'row';
  nav.style.marginBottom = '6px';
  const open = (text, position, pages) => {
    const button = node('button',text);
    button.type = 'button';
    button.style.cssText = 'color:var(--accent);overflow-wrap:anywhere;text-align:start;max-width:100%';
    button.onclick = () => task(async () => {
      await report(position,pages);
      $('results').focus({preventScroll:true});
    });
    return button;
  };
  if (trail.length) {
    const parent = open('↑ 上一層',trail.at(-1).offset,trail.slice(0,-1));
    parent.id = 'parent';
    nav.append(parent);
    if (trail.length>1) {
      const root = open('回清單根層',trail[0].offset,[]);
      root.id = 'root';
      nav.append(root);
    }
  }
  const location = node('strong',scope || '清單根層');
  location.style.overflowWrap = 'anywhere';
  nav.append(location);
  $('caption').prepend(nav);
  items.forEach((entry,i)=>{
    if (entry.kind!=='folder') return;
    const path = scope + (scope && scope!=='/' ? '/' : '') + entry.name;
    const button = open(entry.name+' ›',0,[...trail,{path,offset}]);
    button.setAttribute('aria-label','查看資料夾 '+entry.name);
    const cell = $('rows').rows[i].cells[0];
    cell.firstChild.replaceWith(button);
  });
}
function browseCategories(data) {
  function choose(text,key) {
    const button=node('button',text);
    button.type='button';
    button.style.color='var(--accent)';
    button.onclick=()=>task(async()=>{
      $('group').value=key?'file':'category';
      $('category').value=key;
      reset();
      await report(0);
      $('results').focus({preventScroll:true});
    });
    return button;
  }
  if (data.category) {
    const nav=node('div');
    nav.className='row';
    nav.append(choose('回類別總覽',''),node('strong',categories[data.category]));
    $('caption').prepend(nav);
  }
  if (data.group==='category') data.items.forEach((item,i)=>{
    const title=categories[item.name];
    const button=choose(title+' ›',item.name);
    button.setAttribute('aria-label','查看'+title+'的檔案排行');
    $('rows').rows[i].cells[0].firstChild.replaceWith(button);
  });
}
async function report(offset,trail=[]) {
  const input = {data:$('data').value,format:$('format').value,group:$('group').value,limit,offset};
  const tree = !cash && input.group==='tree';
  if (baseline) Object.assign(input,{baseline:baseline.data,baseline_format:baseline.format});
  if (!cash && $('category').value) input.category=$('category').value;
  if (!cash && $('sizeRange').value.trim()) input.size = $('sizeRange').value.trim();
  if (tree && trail.length) input.scope = trail.at(-1).path;
  if (cash) for (const name of ['from','to']) if ($(name).value) input[name] = $(name).value;
  const text = JSON.stringify(input);
  if (size(text)>65536) throw Error(baseline?'兩份清單合計超過 64 KiB，請縮小範圍或使用 CLI 的 --compare。':'報表請求超過 64 KiB，請分批處理。');
  const rpc = await request('tools/call',{name:tool,arguments:{request:text}});
  const data = rpc.structuredContent;
  const {summary:s,items,groups,next_offset:next} = data;
  const name = $('group').selectedOptions[0].text;
  if (baseline) showChanges(data,tree,name);
  else showSingle(data,tree,name);
  if (tree) browse(items,trail,offset);
  if (!cash && (input.group==='category' || input.category)) browseCategories(data);
  $('nav').hidden = groups <= limit;
  $('page').textContent = (offset+1)+'–'+(offset+items.length)+' / '+groups;
  $('prev').dataset.enabled = String(offset>0);
  $('next').dataset.enabled = String(next !== null);
  $('prev').onclick = () => task(()=>report(Math.max(0,offset-limit),trail));
  $('next').onclick = () => task(()=>report(next,trail));
  status(baseline?'已比較基準 '+s.baseline_count+' 筆與目前 '+s.count+' 筆。':
    '已統計 '+s.count+' 筆。'+(cash && s.count<data.rows ? '另有 '+(data.rows-s.count)+' 筆在日期範圍外。' : ''));
}
function showSingle(data,tree,name) {
  const {summary:s,items,groups}=data;
  const bars = items.map(row=>cash ? share(row.expense,s.expense) : share(row.bytes,s.bytes));
  const metrics = cash ? {'收入':money(s.income),'支出':money(s.expense),'淨額':money(s.net)} :
    {'總容量':storageUnit(s.bytes),'檔案數':s.count,'最大單檔':storageUnit(s.largest_bytes)};
  const labels = tree ? ['名稱','類型','檔案數','容量','占比'] : cash ? [name,'筆數','收入','支出','淨額'] : [name,'檔案數','位元組','占比'];
  const rows = items.map((row,i)=>tree ?
    [row.name,row.kind==='folder'?'資料夾':'檔案',row.count,storageUnit(row.bytes),bars[i].toFixed(1)+'%'] : cash ?
    [row.name,row.count,row.income,row.expense,row.net] :
    [rowName(data,row),row.count,row.bytes,bars[i].toFixed(1)+'%']);
  const caption = cash ? (s.count ? '共 '+s.count+' 筆 · 色條表示支出占比' : '此期間無收支明細') :
    !s.count ? '沒有符合篩選條件的檔案，請調整類別或單檔大小。' :
    tree ? '共 '+groups+' 項 · 點資料夾查看下一層，占比依目前目錄計算' :
    '共 '+groups+' 組 · 按邏輯大小排序';
  const excluded = data.excluded;
  const note = excluded ? ' · 已排除 '+excluded.count+' 筆（'+storageUnit(excluded.bytes)+'）' : '';
  show(data,metrics,caption+note,labels,rows,bars);
  // 表格複製保留精確整數，畫面改用較易閱讀的容量單位。
  if (!cash && !tree && (data.group==='category' || data.category)) {
    $('columns').cells[2].textContent='容量';
    items.forEach((item,i)=>{
      const cell=$('rows').rows[i].cells[2];
      cell.dataset.label='容量';
      cell.title=item.bytes+' B';
      cell.textContent=storageUnit(item.bytes);
    });
  }
}
setup(example.join('\n'),()=>report(0));
if (!cash) {
  const pin=node('button','設為基準'), cancel=node('button','移除基準');
  const details=node('details'), summary=node('summary'), previous=node('pre');
  pin.id='pinStorage';
  cancel.id='dropStorage';
  pin.type=cancel.type='button';
  details.id='baseline';
  details.hidden=true;
  previous.tabIndex=0;
  summary.id='baselineLabel';
  previous.setAttribute('aria-labelledby',summary.id);
  details.append(summary,previous);
  $('data').before(details);
  $('run').before(pin,cancel);
  const sync=()=>{
    pin.hidden=!!baseline;
    pin.disabled=busy||!jsonText;
    cancel.hidden=!baseline;
    if(baseline)cancel.textContent=$('data').value?'移除基準':'還原清單';
  };
  function setBaseline(value) {
    baseline=value;
    details.open=false;
    details.hidden=!value;
    previous.textContent=value?.data||'';
    summary.textContent=value?'基準清單 · '+value.format.toUpperCase()+' · '+size(value.data).toLocaleString()+' B':'';
    $('label').textContent=value?'目前清單':'檔案清單';
    $('title').textContent=value?'容量變化':'容量概覽';
    $('run').textContent=value?'比較容量':'產生報表';
    $('intro').textContent=value?'基準清單已保留。選擇資料夾或貼上另一份清單，依容量增減排序。':
      '選擇本機資料夾或貼上清單，查看檔案大小和占比。產生報表後可設為基準，和下次清單比較。';
    reset();
    sync();
    $('data').focus();
  }
  pin.onclick=()=>{
    const value={data:$('data').value,format:$('format').value};
    $('data').value='';
    setBaseline(value);
    status('已保留基準。請選取資料夾或貼上目前清單。');
  };
  cancel.onclick=()=>{
    if(!$('data').value) {
      $('data').value=baseline.data;
      $('format').value=baseline.format;
    }
    setBaseline(null);
    task(()=>report(0));
  };
  const clear=$('clear').onclick, demo=$('demo').onclick;
  $('clear').onclick=()=>{clear();setBaseline(null);};
  $('demo').onclick=()=>{
    if(!baseline)return demo();
    $('data').value=example.join('\n');
    $('format').value='csv';
    reset();
    $('form').requestSubmit();
  };
  new MutationObserver(sync).observe($('form'),{attributes:true,attributeFilter:['aria-busy']});
  $('form').addEventListener('input',sync);
  sync();
}
if (!cash && host) {
  const pick = node('button','選擇資料夾…');
  pick.id = 'pickFolder';
  pick.type = 'button';
  $('demo').before(pick);
  // 與範例共用覆寫保護，匯入後須先清除才能換目錄。
  const sync = () => { pick.disabled = $('demo').disabled; };
  new MutationObserver(sync).observe($('demo'),{attributes:true,attributeFilter:['disabled']});
  sync();
  pick.onclick = () => task(async () => {
    if ($('data').value) return;
    status('請選擇資料夾，最多匯入 4,096 筆。');
    const reply = await host.postMessage('storage-pick');
    if (reply === 'C') return status('已取消選擇。');
    if (typeof reply !== 'string' || !reply.startsWith('{'))
      throw Error('無法匯入。請選擇較小、可讀且含一般檔案的資料夾，或使用 CLI 的 --directory。');
    const list = JSON.parse(reply);
    if (!list.data || list.format !== 'tsv' || list.group !== 'tree') throw Error('清單格式無效。');
    $('data').value = list.data;
    $('format').value = list.format;
    if(!baseline && $('group').value==='extension' && !$('category').value)$('group').value = list.group;
    reset();
    await report(0);
  });
}
