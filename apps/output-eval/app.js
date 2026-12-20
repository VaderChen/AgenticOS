// 案例與輸出分開，方便沿用同一份測試集。只檢查語法，送出前不轉換數值。
const sample = {
  suite: `{
  "expect": [{"pointer":"/分類","type":"string"}],
  "cases": [
    {"id":"重設密碼","expect":[{"pointer":"/分類","equals":"帳戶"}]},
    {"id":"退款進度","expect":[{"pointer":"/分類","equals":"帳務"}]},
    {"id":"開立發票","expect":[{"pointer":"/分類","equals":"帳務"}]},
    {"id":"查詢配送","expect":[{"pointer":"/分類","equals":"物流"}]},
    {"id":"更新地址","expect":[{"pointer":"/分類","equals":"物流"}]},
    {"id":"變更姓名","expect":[{"pointer":"/分類","equals":"帳戶"}]}
  ]
}`,
  data: `{"重設密碼":{"分類":"一般"}, "退款進度":{"分類":"帳務"},
 "開立發票":{"分類":"帳務"}, "查詢配送":{"分類":"物流"},
 "更新地址":{"分類":"物流"}, "變更姓名":{}}`,
  baseline: `{"重設密碼":{"分類":"帳戶"}, "退款進度":{"分類":"一般"},
 "開立發票":{"分類":"帳務"}, "查詢配送":{"分類":"物流"},
 "更新地址":{"分類":"帳戶"}, "變更姓名":{}}`
};
const names={all:'全部',failed:'未通過',regressed:'退步',persistent:'持續未通過',fixed:'修復'};
const labels={...names,passed:'通過'};
const reasons={
  missing_output:'缺少整筆輸出',missing:'缺少欄位',unexpected:'多出欄位',type_mismatch:'型別不符',
  schema_mismatch:'結構不符',value_mismatch:'值不符',not_contained:'不含指定值',
  not_searchable:'無法搜尋',not_number:'不是數字',lower_bound_failed:'低於要求',upper_bound_failed:'超過限制',
  no_length:'沒有長度',length_mismatch:'長度不符',not_array:'並非陣列',empty_array:'空陣列',too_many_items:'項目過多'
};
const styles=node('style',`
  form,section{gap:8px;padding:12px}
  form textarea{min-height:5.1rem;height:6.3rem;white-space:pre-wrap;overflow-wrap:anywhere;padding:7px 10px;line-height:1.4}
  #suite{height:8.2rem}
  form label,#label{font-size:.94rem;font-weight:600;color:inherit}
  textarea[aria-invalid=true]{border-color:var(--error)}
  #compare{display:grid;gap:5px}
  #compare>div{display:grid;align-items:center;grid-template-columns:auto 1fr 5.2em;gap:10px;font-size:.88rem}
  #compare strong{text-align:end}
  #compare i{display:block;height:100%;background:var(--accent);border-radius:4px}
  #compare>div+div i{background:var(--muted)}
  #compare .bar{height:8px;margin:0;background:var(--canvas)}
  #filters{display:flex;flex-wrap:wrap;gap:5px}
  #filters button{flex:auto;font-size:.87rem;padding:4px 6px;min-height:32px}
  #filters button[aria-pressed=true]{background:var(--tint);font-weight:700;border-color:var(--accent);box-shadow:inset 0 -2px var(--accent)}
  #causes{display:flex;gap:6px;align-items:center;flex-wrap:wrap;font-size:.86rem;color:var(--muted)}
  #causes button{font-size:inherit;border-radius:16px;padding:4px 9px;min-height:30px}
  #causes button[aria-pressed=true]{border-color:var(--accent);background:var(--tint);font-weight:700}
  #causes strong{font-variant-numeric:tabular-nums;margin-left:6px}
  #summary{padding:8px 12px}
  #results{max-block-size:clamp(248px,calc(100vh - 400px),600px)}
  td,th{padding:7px 6px}
  td:not(:nth-child(2)){white-space:normal;overflow-wrap:anywhere}
  td:nth-child(2){font-weight:650}
  tr[data-state=regressed] td:nth-child(2){color:var(--error)}
  tr[data-state=fixed] td:nth-child(2){color:var(--aos-success-text,#205d44)}
  @container(width < 425px){tbody th{border-top:1px solid var(--line)}}
  @media(pointer:coarse){#filters button,#causes button{min-height:44px}form textarea{font-size:1rem}}
`);
document.head.append(styles);
$('title').textContent='測試結果';
$('intro').textContent='貼上測試集和本次輸出，可另加基準找出退步與修復的案例。只在本機比對，不呼叫模型。';
$('run').textContent='執行測試';
$('label').textContent='本次輸出（必填）';
$('hint').textContent='以案例 ID 為鍵。若缺少輸出，該案例會列為未通過。';
$('data').placeholder='{"A":{"數量":2}}';
const suite=node('textarea'), baseline=node('textarea');
function field(control,id,name,placeholder){
  control.id=id;
  control.placeholder=placeholder;
  const label=node('label',name);
  label.htmlFor=id;
  return [label,control];
}
const hint=node('p','每個案例都要有 ID，共用與個別條件須全數通過。');
hint.id='rules';
$('form').prepend(...field(suite,'suite','測試集（必填）','{"cases":[{"id":"A","expect":[{"pointer":"/數量","gte":1}]}]}'));
suite.before(hint);
suite.setAttribute('aria-describedby','rules');
suite.required=true;
$('controls').before(...field(baseline,'baseline','基準輸出（選填，須涵蓋所有案例）','請提供同一套案例的完整輸出'));
$('controls').hidden=true;
const controls=[suite,$('data'),baseline];
const pin=node('button','設為基準');
pin.type='button';
pin.id='pin';
$('run').before(pin);
const plot=node('div'),filters=node('div');
plot.id='compare';
filters.id='filters';
filters.setAttribute('role','group');
filters.setAttribute('aria-label','篩選案例');
const causes=node('div'), causeTitle=node('span');
causes.id='causes';
causes.setAttribute('role','group');
causeTitle.id='causeTitle';
causes.setAttribute('aria-labelledby',causeTitle.id);
causes.append(causeTitle);
$('summary').after(plot,filters,causes);
function showCauses(filter,counts,selected){
  causeTitle.textContent=filter==='fixed'?'基準失敗原因':'本次失敗原因';
  const entries=Object.entries(counts).sort((a,b)=>b[1]-a[1]);
  causes.hidden=!entries.length;
  // 相同篩選器沿用按鈕，翻頁和取消選取時保留鍵盤焦點。
  if(causes.dataset.scope!==filter){
    causes.replaceChildren(causeTitle);
    causes.dataset.scope=filter;
    for(const [code,n] of entries){
      const button=node('button',reasons[code]||code);
      button.type='button';
      button.dataset.reason=code;
      button.append(node('strong',n));
      button.onclick=()=>task(()=>report(filter,0,button.getAttribute('aria-pressed')==='true'?'':code));
      causes.append(button);
    }
  }
  for(const b of causes.querySelectorAll('button'))b.setAttribute('aria-pressed',String(b.dataset.reason===selected));
}
const buttons={};
for(const [key,label] of Object.entries(names)){
  const button=node('button',label);
  button.type='button';
  button.dataset.filter=key;
  button.onclick=()=>task(()=>report(key));
  buttons[key]=button;
  filters.append(button);
}
function refresh(){
  reset();
  for(const el of controls)el.removeAttribute('aria-invalid');
  plot.hidden=filters.hidden=causes.hidden=true;
  delete causes.dataset.scope;
  $('size').textContent=controls.reduce((n,f)=>n+size(f.value),0).toLocaleString()+' B';
  $('demo').disabled=controls.some(f=>f.value);
  pin.disabled=true;
  pin.title='請先執行測試';
}
function describe(issue){
  if(!issue)return '通過';
  const label=reasons[issue.reason]||issue.reason;
  if(!issue.scope)return label;
  const index=(issue.scope==='suite'?'共用 ':'個別 ')+(issue.index+1);
  return index+(issue.item_index===undefined?'':' · 第'+(issue.item_index+1)+'項')+' · '+label;
}
function bar(name,n,total){
  const row=node('div'),track=node('span'),fill=node('i');
  track.className='bar';
  track.setAttribute('aria-hidden','true');
  fill.style.width=n/total*100+'%';
  track.append(fill);
  row.append(node('span',name),track,node('strong',n+' / '+total));
  plot.append(row);
}
function pct(bps){return Number((bps/100).toFixed(2));}
const limit=10;
async function report(filter='all',offset=0,reason=''){
  const compare=!!baseline.value.trim();
  for(const field of controls){
    if(field===baseline&&!compare)continue;
    try { JSON.parse(field.value); }
    catch {
      field.setAttribute('aria-invalid','true');
      field.setAttribute('aria-errormessage','status');
      status(field.labels[0].textContent+'的 JSON 語法錯誤，請核對引號和括號。',true);
      setTimeout(()=>{if(field.getAttribute('aria-invalid')==='true')field.focus();},0);
      return;
    }
  }
  const text='{"suite":'+suite.value+',"outputs":'+$('data').value+
    (compare?',"baseline":'+baseline.value:'')+(reason?',"reason":'+JSON.stringify(reason):'')+',"filter":"'+filter+'","limit":'+limit+',"offset":'+offset+'}';
  if(size(text)>65536)throw Error('整份測試請求上限為 64 KiB，請分批處理。');
  const {structuredContent:r}=await request('tools/call',{name:'output_eval',arguments:{request:text}});
  const {summary:s,comparison:c,items,matched,next_offset:next}=r;
  const metrics=c?{'本次通過率':pct(s.pass_rate_bps)+'%','基準通過率':pct(c.baseline_rate_bps)+'%','差異':(c.delta_bps>0?'+':'')+pct(c.delta_bps)+' 百分點'}:
    {'通過率':pct(s.pass_rate_bps)+'%','未通過':s.failed,'缺少輸出':s.missing_outputs};
  const columns=['案例','結果','本次'];
  if(c)columns.push('基準');
  const rows=items.map(i=>[i.id,labels[i.status],describe(i.issue),...(c?[describe(i.baseline_issue)]:[])]);
  const label=names[filter]+(reason?' · '+reasons[reason]:'');
  show(r,metrics,label+' · '+matched+' 筆，列出首個未通過的條件',columns,rows);
  Array.from($('rows').rows).forEach((row,i)=>{row.dataset.state=items[i].status;});
  plot.replaceChildren();
  bar('本次通過',s.passed,s.total);
  if(c)bar('基準通過',c.baseline_passed,s.total);
  for(const [key,n] of Object.entries({all:s.total,failed:s.failed,regressed:c?.regressions,persistent:c?s.failed-c.regressions:undefined,fixed:c?.fixes})){
    const b=buttons[key];
    b.hidden=n===undefined;
    b.setAttribute('aria-pressed',String(key===filter));
    b.textContent=names[key]+' '+(n??0);
  }
  showCauses(filter,r.reason_counts,reason);
  filters.hidden=plot.hidden=false;
  pin.disabled=compare||!!s.missing_outputs;
  pin.title=compare?'請先清空基準輸出':s.missing_outputs?'請先補齊本次輸出':'保留本次輸出，再貼入新結果';
  $('nav').hidden=matched<=limit;
  $('page').textContent=(offset+1)+'–'+(offset+items.length)+' / '+matched;
  $('prev').dataset.enabled=String(offset>0);
  $('next').dataset.enabled=String(next!==null);
  $('prev').onclick=()=>task(()=>report(filter,Math.max(0,offset-limit),reason));
  $('next').onclick=()=>task(()=>report(filter,next,reason));
  status(label+' '+matched+' 筆。'+(c?'退步 '+c.regressions+' 筆，修復 '+c.fixes+' 筆。':'')+
    (s.missing_outputs?'有 '+s.missing_outputs+' 筆缺少輸出。':'')+'條件編號從 1 起算。');
}
setup('',()=>report());
for(const field of controls){
  field.onkeydown=$('data').onkeydown;
  field.autocomplete='off';
  field.spellcheck=false;
  field.setAttribute('autocapitalize','none');
  field.setAttribute('autocorrect','off');
  field.name=field.id;
}
$('form').oninput=refresh;
$('demo').onclick=()=>{
  if(controls.some(f=>f.value))return;
  for(const el of controls)el.value=sample[el.id];
  refresh();
  $('form').requestSubmit();
};
$('clear').onclick=()=>{$('form').reset();refresh();suite.focus();};
pin.onclick=()=>{
  if(baseline.value.trim()||!$('data').value)return;
  baseline.value=$('data').value;
  refresh();
  $('data').select();
  status('已將本次輸出設為基準。貼入新輸出後再執行測試。');
};
refresh();
