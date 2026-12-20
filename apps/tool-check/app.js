$('label').textContent = '批次請求 · JSON';
$('title').textContent = '預檢結果';
$('hint').textContent = '貼上 agenticos/checkTools 的參數。一次 1 至 16 筆。check_values 設為 true 才會試算並核對 expect。';
$('intro').textContent = '按「查看規格」核對必填欄位，或載入範例試試逐列驗證。只提供本機純計算工具。';
$('run').textContent = '執行預檢';
$('describe').hidden = false;
const sample = {check_values:true,calls:[
  {name:'cashflow_report',arguments:{request:JSON.stringify({data:'2026-12-01,銷售,1800\n2026-12-02,交通,-60'})},
    expect:[{pointer:'/summary/net',equals:'1740.00'},{pointer:'/items',each:'/count',gt:0},
      {pointer:'/summary',schema:{type:'object',required:['net'],properties:{net:{type:'string'}}}}]},
  {name:'storage_report',arguments:{request:JSON.stringify({data:'600,src/main.rs\n250,src/lib.rs'})},
    expect:[{pointer:'/items/0/name',contains:'rs'},{pointer:'/items',each:'/count',gte:2}]}
]};
const reasons = {
  invalid_schema:'規格格式有誤或含未支援的條件',schema_mismatch:'輸出與規格不符',schema_limit:'檢查規模過大',
  missing:'缺少欄位',unexpected:'出現非預期欄位',not_array:'需要陣列',empty_array:'陣列是空的',
  too_many_items:'陣列過長',value_mismatch:'值不符',type_mismatch:'型別不符',not_number:'需要數值',
  lower_bound_failed:'低於要求',upper_bound_failed:'超過上限',length_mismatch:'長度不符',
  no_length:'無法計算長度',not_contained:'未找到指定內容',not_searchable:'需文字或陣列',
  unavailable:'無法使用',invalid_input:'輸入無效',invalid_step_input:'轉換失敗',unsupported:'不支援試算',
  invalid_tool_arguments:'參數不符',invalid_expectations:'驗證條件無效',invalid_steps:'轉換設定無效',
  requires_check_values:'需啟用 check_values',invalid_each:'each 路徑無效'
};
function describeIssue(row) {
  const check = row.value_check;
  const issue = row.argument_issues;
  const notes = [];
  if (issue?.missing?.length) notes.push('缺少 '+issue.missing.join('、'));
  if (issue?.non_string?.length) notes.push('請改用字串 '+issue.non_string.join('、'));
  if (issue?.unexpected_count) notes.push('多填 '+issue.unexpected_count+' 欄');
  for (const part of [row.step_issues,row.expect_issues]) {
    if (!part) continue;
    for (const detail of part.details || [part]) {
      notes.push((detail.index==null ? '' : '#'+(detail.index+1)+' ')+(reasons[detail.reason]||detail.reason));
    }
  }
  for (const f of check?.failures || []) {
    const pos = f.item_index==null ? '' : ' 第 '+(f.item_index+1)+' 列';
    notes.push('條件 '+(f.index+1)+pos+' · '+(reasons[f.reason]||f.reason));
  }
  if (notes.length) return notes.join('，');
  const code = row.error || check?.status;
  if (code==='valid') return check.expectations_checked ? check.expectations_checked+' 個條件通過' : '試算通過';
  return reasons[code] || code || '僅核對規格';
}
function parseBatch() {
  let data;
  try { data = JSON.parse($('data').value); }
  catch { throw Error('JSON 格式有誤，請檢查引號、逗號和跳脫字元。'); }
  if (!Array.isArray(data?.calls) || data.calls.length<1 || data.calls.length>16) throw Error('請提供含 1 至 16 筆調用的 calls 陣列。');
  return data.calls;
}
function label(call,index) {
  return (index+1)+' · '+(typeof call?.name==='string' ? call.name.slice(0,64) : '未命名');
}
$('describe').onclick = () => task(async () => {
  const calls = parseBatch();
  const names = calls.map(call=>call?.name);
  const data = await request('agenticos/describeTools',{names,detail:'options'});
  const rows = data.indexes.map((id,index) => {
    const tool = data.tools[id];
    const fields = Object.entries(tool?.options || {}).map(([name,options])=>name+(options.length?' ('+options.join(' / ')+')':''));
    return [label(calls[index],index),tool?'可用':'不可用',tool ? fields.join('、') || '免參數' : '—'];
  });
  show(data,{'調用筆數':calls.length,'可用工具種類':data.tools.length},'工具規格 · 未試算',['工具','狀態','必填欄位與選項'],rows,[],true);
  status('已查詢工具規格。');
});
async function checkBatch() {
  const calls = parseBatch();
  const data = await request('agenticos/checkTools',$('data').value);
  const values = data.value_summary;
  const metrics = {'調用筆數':calls.length,'規格通過':data.valid_count,'試算通過':values?.valid_count ?? '未啟用'};
  const rows = data.results.map((row,i)=>[label(calls[i],i),row.schema_valid?'通過':'未通過',describeIssue(row)]);
  const ok = data.schema_valid && (!values || values.all_valid);
  show(data,metrics,values?'已試算 · 未派送工具':'只核對規格 · 未派送工具',['工具','規格','檢查明細'],rows,[],true);
  status(ok ? '全部通過。' : '部分檢查未通過，請核對明細。',!ok);
}
setup(JSON.stringify(sample,null,2),checkBatch);
