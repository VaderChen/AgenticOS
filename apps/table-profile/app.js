const limit = 12;
const example = [
  '訂單,日期,品項,數量',
  'A01,2026-12-05,濾紙,12',
  'A02,2026-12-06,咖啡豆,4',
  'A02,2026-12-07,咖啡豆,4',
  'A04,2026-02-29,磨豆機,2',
  'A05,2026-12-09,,8',
  'A06,2026-12-09,濾紙,6'
].join('\n');
$('label').textContent = '匯入前檢查';
$('title').textContent = '欄位摘要';
$('run').textContent = '檢查資料';
$('intro').textContent = '貼上表格即可統計缺值和重複。指定規則後，可查出需要修正的資料列。';
$('hint').textContent = '欄號從 1 開始，多欄用逗號分隔。規則留空只做統計。問題列範圍與僅統計不含欄名。';
$('data').placeholder = example.split('\n').slice(0,3).join('\n');
function field(id, title, options) {
  const label = node('label',title);
  label.htmlFor = id;
  const field = node(options ? 'select' : 'input');
  field.id = field.name = id;
  if (options) {
    for (const [value,name] of Object.entries(options)) field.add(new Option(name,value));
  } else {
    field.setAttribute('aria-describedby','hint');
    field.placeholder = '選填';
    field.autocomplete = 'off';
  }
  label.append(field);
  $('controls').append(label);
}
field('format','資料格式',{csv:'CSV',tsv:'TSV',json:'二維 JSON',records:'物件陣列',jsonl:'JSON Lines'});
field('header','第一列',{yes:'欄位名稱',no:'資料'});
field('view','報表內容',{columns:'欄位摘要',ranges:'問題列範圍',summary:'僅統計'});
$('view').setAttribute('aria-describedby','hint');
field('required','必填欄號');
field('unique','不可重複欄號');
const kinds = {date:'日期',integer:'整數',decimal:'十進位數',boolean:'布林值'};
const formats = {typed:'date',integer:'integer',decimal:'decimal',boolean:'boolean'};
for (const [id,kind] of Object.entries(formats)) field(id,kinds[kind]+'欄號');
$('typed').placeholder='選填 · YYYY-MM-DD';
$('boolean').placeholder='選填 · true / false';
const toggle = $('describe');
toggle.setAttribute('aria-controls','results');
$('format').onchange = () => {
  if (['records','jsonl'].includes($('format').value)) $('header').value='yes';
};
function rules() {
  const checks = new Map();
  const fields = [['required','required',true],['unique','unique',true],
    ...Object.entries(formats).map(([id,kind])=>[id,'kind',kind])];
  for (const [id,key,value] of fields) {
    const list = $(id).value.trim();
    if (!list) continue;
    for (const token of list.split(/[,，]/)) {
      const column = Number(token);
      if (!/^[1-9][0-9]*$/.test(token.trim()) || !Number.isSafeInteger(column)) {
        $(id).setAttribute('aria-invalid','true');
        throw Error('欄號須為正整數，多欄用逗號分隔。');
      }
      if (!checks.has(column)) checks.set(column,{column});
      const rule = checks.get(column);
      if (key==='kind' && rule.kind && rule.kind!==value) {
        $(id).setAttribute('aria-invalid','true');
        throw Error('第 '+column+' 欄同時指定了'+kinds[rule.kind]+'和'+kinds[value]+'，請只選一種格式。');
      }
      rule[key] = value;
    }
  }
  return [...checks.values()];
}
const pages = {columns:0,issues:0,ranges:0,summary:0};
async function inspect(offset,issues=false) {
  const input = {data:$('data').value,format:$('format').value,header:$('header').value==='yes',rules:rules(),offset,limit};
  const view=issues?'issues':$('view').value;
  if (view!=='columns') input.view=view;
  const text = JSON.stringify(input);
  if (size(text)>65536) throw Error('請求上限為 64 KiB。');
  const rpc = await request('tools/call',{name:'table_profile',arguments:{request:text}});
  const result = rpc.structuredContent;
  const {summary:s,valid,items,next_offset:next} = result;
  const metrics = {'資料列':s.rows,'空白格':s.blank,'問題列':valid===null?'未檢查':s.invalid_rows};
  const titles={columns:'欄位摘要',issues:'問題明細',ranges:'問題列範圍',summary:'全表統計'};
  $('title').textContent=titles[view];
  toggle.hidden=valid!==false || view==='summary';
  toggle.textContent=issues?'回到'+titles[$('view').value]:view==='ranges'?'查看含欄名的明細':'查看問題明細';
  pages[view]=offset;
  toggle.onclick=()=>task(()=>inspect(pages[issues?$('view').value:'issues'],!issues));
  const fieldName=r=>r.column+(r.name?' · '+r.name:'');
  if (view==='summary') {
    $('nav').hidden=true;
    show(result,metrics,'不含欄名與原始資料',['項目','數量'],[
      ['欄位',s.columns],['重複格',s.duplicate],['違規格',valid===null?'未檢查':result.issue_count]
    ]);
    return status(valid===null?'未指定檢查規則。':valid?'所有資料列都符合指定規則。':'有資料未通過檢查。請選擇問題列範圍再檢查。');
  }
  if (view==='ranges') {
    show(result,metrics,valid===null?'尚未指定規則':result.range_count?'共 '+result.range_count+' 段 · 不含標題列':'沒有問題列',
      ['起始列','結束列','列數'],items.map(r=>[r.first_row,r.last_row,r.rows]));
  } else if (issues) {
    const rows=items.map(r=>[fieldName(r),r.row,r.duplicate_of??'—',
      [r.required_missing?'必填未填':'',r.duplicate_of?'重複':'',r.expected_kind?'應為'+kinds[r.expected_kind]:''].filter(Boolean).join('、')]);
    show(result,metrics,'共 '+result.issue_count+' 格違規 · 同一格的原因合併顯示',
      ['欄位','資料列','首次出現列','問題原因'],rows,[],true);
  } else {
    const rows=items.map(r=>[fieldName(r),r.distinct,r.blank,r.duplicate,valid===null?'—':r.invalid,
      r.first_rows.join('、')+(r.invalid>r.first_rows.length?'…':'') || '—']);
    show(result,metrics,'共 '+s.columns+' 欄 · 色條表示非空比例',['欄位','相異','空白','重複','違規','問題列號'],rows,
      items.map(r=>(s.rows-r.blank)*100/s.rows));
  }
  const total=issues?result.issue_count:view==='ranges'?result.range_count:s.columns;
  $('nav').hidden = total<=limit;
  $('page').textContent = (offset+1)+'–'+(offset+items.length)+' / '+total;
  $('prev').dataset.enabled = String(offset>0);
  $('next').dataset.enabled = String(next!==null);
  $('prev').onclick = ()=>task(()=>inspect(Math.max(0,offset-limit),issues));
  $('next').onclick = ()=>task(()=>inspect(next,issues));
  if (view==='ranges') return status(valid===null?'請指定至少一項規則以篩出問題列。':'相鄰的問題列合併為一段，含起訖兩列。同一列只計一次。');
  if (issues) return status('依欄號、資料列排序。列號不含標題，明細不含儲存格原文。');
  status(valid===null?'僅統計，重複值從第二次起算。':valid?'所有資料列都符合指定規則。':
    '每欄最多列出前 5 筆問題。列號從 1 起算，不含標題列。');
}
setup(example,()=>inspect(0));
function clearView() {
  pages.columns=pages.issues=pages.ranges=pages.summary=0;
  toggle.hidden=true;
  $('title').textContent='欄位摘要';
  for(const field of $('controls').querySelectorAll('[aria-invalid]')) field.removeAttribute('aria-invalid');
}
$('form').addEventListener('input',clearView);
$('form').addEventListener('reset',clearView);
$('demo').onclick = () => {
  $('form').reset();
  $('data').value=example;
  $('required').value='1,2,3';
  $('unique').value='1';
  $('typed').value='2';
  $('integer').value='4';
  reset();
  $('form').requestSubmit();
};
