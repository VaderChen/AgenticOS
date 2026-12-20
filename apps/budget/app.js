const example = [
  '設備,12000,8900,4100','設計,6000,5200,1100','場地,8000,6000,500',
  '印刷,2500,1860.50,300','交通,3000,2100,900','餐飲,4500,3220,400'
].join('\n');
const limit=12;
const states={over:'超支',exact:'用罄',under:'有餘額'};
$('title').textContent='預算執行分析';
$('intro').textContent='同名項目會合併加總。可用餘額已扣除實支和已承諾未付的金額。';
$('label').textContent='預算明細（必填）';
$('hint').textContent='每列填項目、預算、實支，可附已承諾未付金額。限同一幣別，省略標題列。追加支出時預算填 0。';
$('data').name='data';
$('data').placeholder=example.split('\n').slice(0,2).join('\n');
function select(id,title,values){
  const label=node('label',title), field=node('select');
  field.name=field.id=label.htmlFor=id;
  for(const [key,text] of Object.entries(values))field.add(new Option(text,key));
  label.append(field);
  $('controls').append(label);
  return field;
}
const format=select('format','資料格式',{csv:'CSV · 逗號',tsv:'TSV · 定位字元'});
const filter=select('filter','篩選明細',{'':'所有項目',...states});
document.head.append(node('style',`
  #rows .over td:last-child,#rows .over th {color:var(--error);font-weight:650}
  #rows .over .bar i {background:var(--error)}
  #rows td,#rows th,#columns th {padding:8px 6px;font-size:.88rem}
  #summary {grid-template-columns:repeat(3,minmax(0,1fr))}
  #summary dd {overflow-wrap:anywhere}
  @media(max-width:480px){#summary{grid-template-columns:repeat(2,minmax(0,1fr))}}
`));
function money(text){
  return text.replace(/\B(?=(\d{3})+\.)/g,',');
}
async function report(offset){
  const input={data:$('data').value,format:format.value,offset,limit};
  if(filter.value)input.status=filter.value;
  const text=JSON.stringify(input);
  if(size(text)>65536)throw Error('報表請求超過 64 KiB，請分批處理。');
  const rpc=await request('tools/call',{name:'budget_report',arguments:{request:text}});
  const result=rpc.structuredContent;
  const {items,summary:s,groups,next_offset:next}=result;
  const metrics={'總預算':money(s.budget),'已實支':money(s.actual),'承諾未付':money(s.committed),
    '可用餘額':money(s.remaining),'超支項目':s.over_count+' / '+s.groups,'超支合計':money(s.over_amount)};
  const caption=(states[input.status]||'所有項目')+' · '+groups+' 項 · 按餘額由低至高';
  show(result,metrics,caption,['項目','預算','實支','承諾未付','使用率','餘額'],
    items.map(v=>[v.name,v.budget,v.actual,v.committed,v.utilization===null?'—':v.utilization+'%',v.remaining]),
    items.map(v=>Number(v.utilization)));
  items.forEach((v,i)=>$('rows').children[i].className=v.status);
  $('nav').hidden=groups<=limit;
  $('page').textContent=(offset+1)+'–'+(offset+items.length)+' / '+groups;
  $('prev').dataset.enabled=String(offset>0);
  $('next').dataset.enabled=String(next!==null);
  $('prev').onclick=()=>task(()=>report(Math.max(0,offset-limit)));
  $('next').onclick=()=>task(()=>report(next));
  status('摘要涵蓋全表。使用率含承諾未付金額，零預算以「—」顯示。');
}
setup(example,()=>report(0));
