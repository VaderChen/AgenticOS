'use strict';
// 範本和每次輸入分開保存。可輸入的範例都是本機純計算，不從網路取得資料。
const $=id=>document.getElementById(id);
const host=window.webkit?.messageHandlers?.documentEditor;
const encoder=new TextEncoder();
const bytes=s=>encoder.encode(s).byteLength;
const pretty=v=>JSON.stringify(v,null,2);
const object=v=>v!==null&&typeof v==='object'&&!Array.isArray(v);
const node=(tag,text)=>{const el=document.createElement(tag);el.textContent=text;return el;};
const ref=(from,pointer)=>({from,pointer});
const field=name=>ref('inputs','/'+name);
const call=(name,arguments_)=>({name,arguments:arguments_});
const strings=(...names)=>({type:'object',required:names,additionalProperties:false,
  properties:Object.fromEntries(names.map(n=>[n,{type:'string',minLength:1}]))});
const trimTable=name=>call('table_tools',{action:'trim',from:'csv',to:'csv',text:field(name)});
const examples={
  itinerary:{
    hint:'每筆填行程、含時差的時間和目的地時區。保留 CSV 表頭，行程名稱須唯一。',
    inputs:{行程表:'行程,時間,時區\n台北晨會,2026-03-09T01:30:00Z,Asia/Taipei\n倫敦展覽,2026-03-29T01:30:00Z,Europe/London\n東京接機,2026-04-02T15:30:00Z,Asia/Tokyo'},
    plan:{batch:{pointer:'/行程表',format:'csv',id:'/行程'},input_schema:strings('行程','時間','時區'),
      calls:[call('timestamp_zoned',{text:field('時間'),from:'rfc3339',zone:field('時區')})],
      outputs:{當地時間:ref(0,'/local'),時區:ref(0,'/zone')}}
  },
  prices:{
    hint:'從試算表複製含表頭的三欄，以定位字元分隔。調整率填 -10 代表九折，編號須唯一。',
    inputs:{商品表:'編號\t原價\t調整率\n001\t1200\t-10\n002\t450\t-5\n003\t1680\t15'},
    plan:{batch:{pointer:'/商品表',format:'tsv',id:'/編號'},input_schema:strings('編號','原價','調整率'),
      calls:[call('percentage_calc',{request:{json:{mode:'adjust',a:null,b:null},
        bindings:{'/a':field('原價'),'/b':field('調整率')}}})],
      outputs:{調整後金額:ref(0,'/value')}}
  },
  quotes:{
    hint:'稅率只需填一次。每筆品名需唯一，調整率填 -10 表示九折，折後再計稅。',
    inputs:{設定:{'稅率（%）':'5'},商品:[{品名:'鍵盤',原價:'1200',調整率:'-10'},{品名:'滑鼠',原價:'450',調整率:'-5'},
      {品名:'螢幕支架',原價:'1680',調整率:'-15'},{品名:'集線器',原價:'890',調整率:'0'}]},
    plan:{batch:{pointer:'/商品',id:'/品名',shared:'/設定',shared_schema:strings('稅率（%）')},input_schema:strings('品名','原價','調整率'),
      calls:[call('percentage_calc',{request:{json:{mode:'adjust',a:null,b:null},
        bindings:{'/a':field('原價'),'/b':field('調整率')}}}),
        call('percentage_calc',{request:{json:{mode:'adjust',a:null,b:null},
          bindings:{'/a':ref(0,'/value'),'/b':ref('shared','/稅率（%）')}}})],
      outputs:{折後金額:ref(0,'/value'),含稅金額:ref(1,'/value')}}
  },
  compare:{
    hint:'每列填品號與件數，保留欄名。比對前會移除儲存格首尾的空白。',
    inputs:{原始表:'品號,件數\nA01,10\nA02,6\nA03,12',新版表:'品號,件數\nA01,12\nA03,12\nA04,8'},
    plan:{input_schema:strings('原始表','新版表'),calls:[trimTable('原始表'),trimTable('新版表'),
      call('table_compare',{request:{json:{before:null,after:null,keys:['品號']},
        bindings:{'/before':ref(0,'/text'),'/after':ref(1,'/text')}}})],
      outputs:{新增:ref(2,'/summary/added'),刪除:ref(2,'/summary/removed'),修改:ref(2,'/summary/changed'),未變動:ref(2,'/summary/unchanged')}}
  },
  mask:{
    hint:'保留客戶、金額欄名。客戶改用代號，其他欄位一律排除。複製結果可取得彙總，完整請求仍含原始名單。',
    inputs:{訂單:'客戶,電話,金額\n小安,分機 101,280\n小晴,分機 103,450\n小安,分機 101,120'},
    plan:{input_schema:strings('訂單'),calls:[
      call('table_mask',{request:{json:{format:'csv',data:null,columns:[
        {name:'客戶',action:'alias'},{name:'金額',action:'keep'}]},bindings:{'/data':field('訂單')}}}),
      call('table_query',{text:ref(0,'/text'),from:'csv',to:'records',
        query:JSON.stringify({header:true,group_by:[1],sum:[2]})})],
      outputs:{訂單筆數:ref(0,'/rows'),客戶數:ref(0,'/aliases'),移除欄數:ref(0,'/removed'),各客戶合計:{...ref(1,'/text'),json_pointer:'',each:{客戶代號:'/客戶',筆數:'/count',金額:'/sum_2'}}}}
  },
  inventory:{
    hint:'依品號比對兩份庫存。每頁讀取 2 筆異動，逐頁核對全表統計，最多 16 頁。大量資料可在範本提高 limit 至 100。',
    inputs:{盤點前:'品號,件數\nA01,10\nA02,6\nA03,12\nA04,3',盤點後:'品號,件數\nA01,12\nA03,12\nA04,9\nA05,8'},
    plan:{input_schema:strings('盤點前','盤點後'),calls:[{
      name:'table_compare',arguments:{request:{json:{before:null,after:null,keys:['品號'],limit:2},
        bindings:{'/before':field('盤點前'),'/after':field('盤點後')}}},
      collect:{pointer:'/changes',each:{品號:'/key/0',異動:'/kind'},metadata:{統計:'/summary'},max_pages:16}
    }],outputs:{新增:ref(0,'/metadata/統計/added'),刪除:ref(0,'/metadata/統計/removed'),
      修改:ref(0,'/metadata/統計/changed'),未變動:ref(0,'/metadata/統計/unchanged'),異動清單:ref(0,'/items')}}
  },
  ledger:{
    hint:'每列填單號與金額，省略標題列。使用相同幣別與正負方向。',
    inputs:{帳本:'A,60\nA,40\nB,-20\nC,10',對帳單:'A,100\nB,-10'},
    plan:{input_schema:strings('帳本','對帳單'),calls:[
      call('reconcile_report',{request:{json:{ledger:null,statement:null,filter:'review'},
        bindings:{'/ledger':field('帳本'),'/statement':field('對帳單')}}})],
      outputs:{待核對:ref(0,'/summary/review'),淨差額:ref(0,'/summary/difference'),差額絕對值合計:ref(0,'/summary/absolute_difference')}}
  },
  trace:{
    hint:'先按單號核對兩份帳目。若有差異，就追查第一個待核對單號的未配對明細。把兩邊改成相同內容可試看略過結果。',
    inputs:{帳本:'A,40\nB,-20\nC,10',對帳單:'A,40\nB,-10\nC,10'},
    plan:{input_schema:strings('帳本','對帳單'),calls:[
      call('reconcile_report',{request:{json:{ledger:null,statement:null,filter:'review',limit:1},
        bindings:{'/ledger':field('帳本'),'/statement':field('對帳單')}}}),
      {name:'reconcile_report',
        when:{from:0,expect:[{pointer:'/summary/review',gt:0}],otherwise:{metadata:{單號:'無'},items:[]}},
        arguments:{request:{json:{ledger:null,statement:null,filter:'review',reference:null,limit:50},
          bindings:{'/ledger':field('帳本'),'/statement':field('對帳單'),'/reference':ref(0,'/items/0/reference')}}},
        collect:{pointer:'/items',metadata:{單號:'/reference'},max_pages:15}}],
      outputs:{待核對:ref(0,'/summary/review'),淨差額:ref(0,'/summary/difference'),首筆單號:ref(1,'/metadata/單號'),
        未配對明細:{...ref(1,'/items'),each:{帳本列:'/ledger_row',對帳單列:'/statement_row',金額:'/amount'}}}}
  },
  usage:{
    inputs:{records:[{input_tokens:100,cached_input_tokens:60,output_tokens:10},{prompt_tokens:40,completion_tokens:3}]},
    plan:{input_schema:{type:'object',required:['records'],properties:{records:{type:'array',minItems:1}}},
      calls:[call('usage_report',{request:{...ref('inputs',''),format:'json'}})],
      outputs:{輸入:ref(0,'/input_tokens'),輸出:ref(0,'/output_tokens'),總用量:ref(0,'/total_tokens')}}
  },
  calc:{
    hint:'填入算式，第二步會計算結果的字元數，包含符號與小數點。',
    inputs:{算式:'137 * 2'},plan:{input_schema:strings('算式'),
      calls:[call('calculate',{expression:field('算式')}),call('text_stats',{text:ref(0,'/result')})],
      outputs:{答案:ref(0,'/result'),字元數:ref(1,'/characters')},output_schema:{type:'object',required:['答案','字元數']}}
  }
};
const messages={
  invalid_shared_input:'請確認 batch.shared 指向獨立的共用設定物件。',
  shared_schema_mismatch:'請檢查共用設定的必填欄位、型別與範圍。整批都尚未執行。',
  shared_schema_limit:'共用設定的檢查超過容量，請簡化 batch.shared_schema。',
  invalid_condition:'請核對 when 的來源、expect 檢查規則與 otherwise 替代值。來源可用 inputs、已指定的 shared 或先前步驟。',
  condition_limit:'條件檢查超出容量，請縮小陣列或簡化檢查規格。',
  input_schema_mismatch:'輸入資料不符合 input_schema，請核對欄位名稱、型別與範圍。',
  input_schema_limit:'輸入規格過於複雜，請分批處理。',
  output_schema_mismatch:'結果不符合 output_schema，請核對輸出欄位。',
  output_schema_limit:'輸出規格過於複雜，請簡化規格。',
  unavailable:'請確認工具名稱及存取權限。',not_calculable:'這項工具不支援本機純計算。',
  invalid_reference:'請確認來源是 inputs 或先前步驟的編號，並檢查指標格式。',
  missing_reference:'找不到引用的資料，請核對 JSON Pointer。',
  embedded_json_type:'json_pointer 需要內含 JSON 的字串。',
  invalid_embedded_json:'請核對字串內的 JSON 格式、重複鍵和數值精度。',
  reference_type:'請改用純量欄位，或指定 format 為 json。',
  missing_output:'請確認輸出欄位的指標。',expectation_failed:'檢查條件未通過，請核對 expect。',
  invalid_input:'請核對資料格式、範圍與欄位內容。',invalid_tool_arguments:'請核對工具參數的型別、選項與必填欄位。',
  input_too_large:'輸入過大，請分批處理。',result_too_large:'結果過大，請縮小資料範圍。',
  metadata_mismatch:'分頁間的共用欄位不一致。請檢查 metadata 是否指向全表統計或固定欄位。',
  invalid_collect:'請核對收集欄位、頁數上限及 metadata 的具名指標。',
  page_limit:'已達頁數上限，請調整 max_pages。',call_limit:'整份流程含所有資料及續頁最多可呼叫 16 次，請分批執行。',
  invalid_row:'每一筆輸入都須為 JSON 物件。',invalid_row_id:'識別碼須為非空白字串，不含控制字元，最多 64 位元組。',
  duplicate_row_id:'這一筆的識別碼已經用過。請為每筆資料指定不同的識別碼。',
  batch_output_too_large:'整批結果超過 64 KiB。只需檢查時可勾選「只列失敗」，要保留成功結果請減少輸出欄位或分批執行。'
};
let template='',inputs='',mode='values',hint='',result='',busy=false,dirty=false,seq=0;
const source=$('source'),form=$('form'),timeout=$('timeout');
function limitError(show){
  timeout.setAttribute('aria-invalid',String(show));
  timeout.setAttribute('aria-describedby',show?'timeoutHint timeoutError':'timeoutHint');
  $('timeoutError').hidden=!show;
}
function syncLimit(plan){
  const fixed=!!plan&&Object.hasOwn(plan,'timeout_ms');
  timeout.disabled=busy||fixed;
  if(fixed){
    timeout.value=Number.isInteger(plan.timeout_ms)?String(plan.timeout_ms):'';
    limitError(false);
  }
  $('timeoutHint').textContent=fixed?'由流程範本指定，請在範本修改。':'留空不限時，整批共用。';
}
timeout.oninvalid=()=>limitError(true);
timeout.onblur=()=>{
  if(!timeout.disabled&&!timeout.validity.valid){
    limitError(true);
    status($('timeoutError').textContent,true);
  }
};
timeout.oninput=()=>{
  if(timeout.validity.valid){
    limitError(false);
    if($('status').textContent===$('timeoutError').textContent)status('');
  }
};
let retryIndices=[];
function clearRetry(){
  retryIndices=[];
  $('retryRows').checked=false;
}
function selectedRows(){
  return $('retryRows').checked&&retryIndices.length?retryIndices:null;
}
function rowNumbers(indices){
  return indices.map(i=>i+1).join('、');
}
function status(text,error=false){
  $('status').dataset.error=String(error);
  $('status').textContent=text;
}
function notice(text,error=false){
  result='';
  $('copyTable').hidden=true;
  $('metrics').replaceChildren();
  $('metrics').classList.remove('audit');
  $('metrics').hidden=true;
  $('batchTable').replaceChildren();
  $('batchTable').hidden=$('viewBatch').hidden=true;
  $('copy').disabled=true;
  $('json').hidden=true;
  $('json').textContent='';
  $('resultNote').dataset.error=String(error);
  $('resultNote').textContent=text;
  $('resultNote').hidden=false;
}
const policies=[$('continueRows'),$('failuresOnly')];
function controls(){
  $('size').textContent=(bytes(inputs)+bytes(template)).toLocaleString()+' B';
  $('load').disabled=dirty||busy;
  const plan=parse(template);
  syncLimit(plan);
  const planOnly=plan?.plan_only===true;
  $('rowPolicy').hidden=!object(plan?.batch);
  const hints=[];
  for(const toggle of policies){
    const preset=!!plan&&Object.hasOwn(plan,toggle.name);
    toggle.disabled=busy||preset;
    if(preset){
      toggle.checked=plan[toggle.name]===true;
      hints.push('「'+toggle.labels[0].textContent+'」由範本指定。');
    }
  }
  if($('failuresOnly').checked)hints.push('成功列只保留統計。'+($('continueRows').checked?'':'遇到第一筆錯誤就停止。'));
  hints.push('預檢未通過或超過用量上限時，整批停止。');
  $('retryScope').hidden=!retryIndices.length;
  $('retryRows').disabled=busy||!retryIndices.length;
  $('retryLabel').textContent='只重跑第 '+rowNumbers(retryIndices)+' 筆';
  const indices=plan?.row_indices??selectedRows();
  const scoped=Array.isArray(indices)&&indices.length>0&&indices.length<=16&&
    indices.every(i=>Number.isInteger(i)&&i>=0&&i<16);
  if(scoped&&Object.hasOwn(plan,'row_indices'))hints.unshift('範本指定只處理第 '+rowNumbers(indices)+' 筆。');
  $('rowHint').textContent=hints.join('');
  $('check').hidden=planOnly;
  $('check').textContent=scoped?'預檢 '+indices.length+' 筆':'預檢流程';
  $('run').textContent=planOnly?$('check').textContent:scoped?'執行 '+indices.length+' 筆':'執行流程';
  $('copyPlan').disabled=busy||!template.trim();
  $('copyRequest').disabled=busy||!template.trim();
  $('copy').disabled=busy||!result||bytes(result)>16384;
}
function problem(text=''){
  source.setCustomValidity(text);
  source.setAttribute('aria-invalid',String(!!text));
  source.setAttribute('aria-describedby',text?'hint problem':'hint');
  $('problem').textContent=text;
  $('problem').hidden=!text;
}
function parse(text){
  try{const v=JSON.parse(text);return object(v)?v:null;}catch{return null;}
}
function editorIssue(id,text){
  const v=parse(text);
  if(!v)return '請填入完整的 JSON 物件。';
  if(id!=='template')return '';
  if(Object.hasOwn(v,'inputs'))return '範本請移除 inputs，將該物件貼到「輸入 JSON」。';
  if(!Array.isArray(v.calls)||!v.calls.length||v.calls.length>16)return '請在 calls 陣列提供 1 至 16 個步驟。';
  if(Object.hasOwn(v,'timeout_ms')&&(!Number.isInteger(v.timeout_ms)||v.timeout_ms<1||v.timeout_ms>600000))
    return '請將 timeout_ms 設為 1 至 600000 的整數，或移除這個欄位。';
  return '';
}
function checkEditor(){
  if(mode==='values')return true;
  const issue=editorIssue(mode,source.value);
  problem(issue);
  return !issue;
}
// 只在資料全部是字串時提供表單。切換檢視不會重寫原始 JSON 的數字。
function stringFields(){
  if(inputs.length>65536)return null;
  const obj=parse(inputs);
  const list=obj&&Object.entries(obj);
  const spec=parse(template)?.batch;
  if(spec&&!['csv','tsv'].includes(spec.format)){
    // 表單僅呈現能完整往返的直接欄位。階層式指標與非文字值留在 JSON 編輯器。
    const hasShared=Object.hasOwn(spec,'shared');
    if(!list||list.length!==(hasShared?2:1))return null;
    const lookup=path=>list.find(([name])=>'/'+name.replaceAll('~','~0').replaceAll('/','~1')===path)?.[1];
    const rows=lookup(spec.pointer),shared=hasShared?lookup(spec.shared):null;
    if(!Array.isArray(rows)||!rows.length||rows.length>16||!object(rows[0]))return null;
    const flat=(item,keys)=>object(item)&&keys.length>0&&keys.length<=16&&Object.keys(item).length===keys.length&&
      keys.every(k=>k.trim()&&Object.hasOwn(item,k)&&typeof item[k]==='string'&&!/[\r\n]/.test(item[k]));
    const keys=Object.keys(rows[0]);
    if(!rows.every(row=>flat(row,keys)))return null;
    const common=object(shared)?Object.keys(shared):[];
    if(hasShared&&!flat(shared,common))return null;
    const count=list.length+2*(rows.length*keys.length+common.length);
    if(inputs.match(/"(?:[^"\\]|\\.)*"/g)?.length!==count)return null;
    return {obj,keys,rows,shared};
  }
  if(!list||!list.length||list.length>16||!list.every(([k,v])=>k.trim()&&typeof v==='string'&&!v.includes('\r')))return null;
  // 純文字物件每欄恰有兩個字串。重複鍵不能在切換表單時被 JSON.parse 靜默覆蓋。
  return inputs.match(/"(?:[^"\\]|\\.)*"/g)?.length===2*list.length?list:null;
}
function editBatch({obj,keys,rows,shared}){
  const panel=$('fields');
  $('hint').textContent=hint||'每一筆都使用同一份流程範本。各欄位會以文字送出，整批含續頁最多 16 次呼叫。';
  function refresh(at){
    inputs=pretty(obj);
    form.dispatchEvent(new Event('input',{bubbles:true}));
    switchTo('values');
    $('entry'+at+'-0')?.focus();
  }
  function fields(row,columns,i){
    const common=i===undefined;
    const group=node('fieldset',''),cells=node('div','');
    group.className=common?'shared':'entry';
    cells.className='cells';
    group.append(node('legend',common?'共用設定 · 套用至每一筆':'第 '+(i+1)+' 筆'));
    for(const [j,key] of columns.entries()){
      const label=node('label',key),input=document.createElement('input');
      input.id=input.name=(common?'shared':'entry'+i)+'-'+j;
      if(!common)input.dataset.rowIndex=String(i);
      label.htmlFor=input.id;
      input.type='text';
      input.value=row[key];
      input.spellcheck=false;
      input.autocapitalize='none';
      input.setAttribute('autocorrect','off');
      input.setAttribute('aria-describedby','hint');
      input.oninput=()=>{row[key]=input.value;inputs=pretty(obj);};
      label.append(input);
      cells.append(label);
    }
    group.append(cells);
    panel.append(group);
    return cells;
  }
  if(shared)fields(shared,Object.keys(shared));
  for(const [i,row] of rows.entries()){
    const cells=fields(row,keys,i),remove=node('button','移除');
    remove.type='button';
    remove.disabled=rows.length===1;
    remove.setAttribute('aria-label','移除第 '+(i+1)+' 筆');
    remove.onclick=()=>{rows.splice(i,1);refresh(Math.min(i,rows.length-1));};
    cells.append(remove);
  }
  const add=node('button','＋ 新增一筆');
  add.id='addRow';
  add.type='button';
  const calls=parse(template)?.calls;
  const callsPerRow=Array.isArray(calls)?calls.reduce((sum,c)=>sum+
    (Number.isSafeInteger(c?.collect?.max_pages)?c.collect.max_pages:1),0):1;
  const limit=Math.floor(16/Math.max(1,callsPerRow));
  add.disabled=rows.length>=limit;
  if(add.disabled)add.textContent='此範本每批最多 '+limit+' 筆';
  add.onclick=()=>{
    rows.push(Object.fromEntries(keys.map(key=>[key,''])));
    refresh(rows.length-1);
  };
  panel.append(add);
}
function switchTo(next){
  const list=stringFields();
  if(next==='values'&&!list)next='inputs';
  mode=next;
  problem();
  $('values').disabled=!list;
  for(const id of ['values','inputs','template'])$(id).setAttribute('aria-pressed',String(next===id));
  $('fields').hidden=next!=='values';
  $('fields').replaceChildren();
  $('edit').hidden=source.disabled=next==='values';
  source.required=!source.disabled;
  if(next==='values'){
    source.value='';
    if(!Array.isArray(list)){editBatch(list);controls();return;}
    $('hint').textContent=hint||'每個欄位對應 inputs 中的同名文字。修改後可重新執行。';
    for(const [i,[key,value]] of list.entries()){
      const spec=parse(template)?.batch;
      const table=['csv','tsv'].includes(spec?.format)&&spec.pointer==='/'+key.replaceAll('~','~0').replaceAll('/','~1');
      const label=node('label',table?key+'（'+spec.format.toUpperCase()+'，含表頭）':key),area=document.createElement('textarea');
      if(table){
        area.dataset.table=spec.format;
        area.wrap='off';
      }
      area.id=area.name='field'+i;
      label.htmlFor=area.id;
      area.value=value;
      area.spellcheck=false;
      area.autocapitalize='none';
      area.setAttribute('autocorrect','off');
      area.setAttribute('aria-describedby','hint');
      area.oninput=()=>{list[i][1]=area.value;inputs=pretty(Object.fromEntries(list));};
      label.append(area);
      $('fields').append(label);
    }
  }else{
    $('editorTitle').textContent=(next==='inputs'?'輸入 JSON':'流程範本')+'（必填）';
    $('hint').textContent=next==='inputs'?(hint||'請貼上 inputs 的 JSON 物件。若欄位值全為文字，可切換成表單填寫。'):
      '在 calls 中設定 1 至 16 步。from 填 "inputs"、批次指定的 "shared" 或之前的步驟編號（從 0 起算）。';
    source.value=next==='inputs'?inputs:template;
    source.placeholder=next==='inputs'?'{"文字":"範例"}':'{"calls":[{"name":"text_stats","arguments":{"text":{"from":"inputs","pointer":"/文字"}}}]}';
  }
  controls();
}
function preview(step){
  // 僅預覽可安全顯示的數值。實際傳送與複製一律使用原始文字。
  let unsafe=false;
  const text=JSON.stringify(step,(_,v)=>{
    if(typeof v==='number'&&(!Number.isFinite(v)||(Number.isInteger(v)&&!Number.isSafeInteger(v))))unsafe=true;
    return v;
  },2);
  return unsafe?'這一步含超出瀏覽器精確範圍的數值，請切到「流程範本」查看原文。':text;
}
const stages={preflight:'流程預檢',input_schema:'輸入檢查',condition:'判斷條件',resolve:'解析參數',call:'工具呼叫',
  collect:'收集分頁',select:'擷取輸出',output_schema:'輸出檢查'};
function steps(report){
  const plan=parse(template);
  const list=Array.isArray(plan?.calls)?plan.calls.slice(0,16):[];
  $('steps').replaceChildren();
  $('empty').hidden=!!list.length;
  const stop=report?.stopped;
  const schemaError=/^(input|output)_schema/.test(report?.error)||stop?.stage==='output_schema';
  const planning=report?.plan_only===true;
  const partial=report?.error==='batch_rows_failed';
  const skipCounts=list.map((_,i)=>report?.batch?.skipped_by_step?.[i]??0);
  if(!planning&&(report?.ok||partial)){
    for(const row of report.batch?report.result:[report]){
      for(const i of row.skipped??[])skipCounts[i]++;
    }
  }
  const skipped=skipCounts.reduce((sum,n)=>sum+n,0);
  $('count').textContent=partial?'成功 '+report.batch.completed+' 筆 · 失敗 '+report.batch.failed+' 筆':report?.batch?(report.ok?(planning?'已檢查 ':'完成 ')+report.batch.rows+' 筆 × '+list.length+' 步':
    Number.isInteger(report.failed_row)?'第 '+(report.failed_row+1)+' 筆未通過':'共用設定未通過'):planning?(report.ok?'已檢查 '+report.planned+' 步':'預檢未通過'):report?.ok?'完成 '+report.completed+' 步':
    stop?'已完成 '+stop.completed+' / '+list.length+' 步':list.length+' 個步驟';
  if(skipped){
    if(!partial)$('count').textContent=(report.batch?report.batch.completed+' 筆 · ':'')+'執行 '+(report.completed-skipped)+' 步';
    $('count').textContent+=' · 略過 '+skipped+' 步';
  }
  for(const [i,step] of list.entries()){
    const item=node('li',''),line=node('div',''),meta=node('small','');
    line.className='line';
    const num=node('span',String(i+1));
    num.className='num';
    const name=typeof step?.name==='string'?step.name:'未指定工具';
    line.append(node('code',name),meta);
    const rejected=partial?report.result.filter(row=>row.failed_index===i).length:0;
    const failure=rejected>0||report?.failed_index===i&&!schemaError;
    const done=!planning&&(report?.ok||i<stop?.completed);
    const planned=report?.plan?.[i];
    const allSkipped=skipCounts[i]>0&&skipCounts[i]===(report.batch?.completed??1);
    item.dataset.state=planned?'planned':failure?'failed':allSkipped?'skipped':done?'done':stop||planning?'skipped':'ready';
    if(planned){
      meta.textContent=(planned.when?'符合條件時 · ':'')+(report.batch?'每筆':'')+'最多 '+planned.max_calls+' 次呼叫'+(planned.deferred?' · '+planned.deferred+' 個待驗參數':'');
    }else if(allSkipped&&!rejected){
      meta.textContent=(report.batch?'成功列均略過':'條件不符，已略過')+' · 0 次呼叫';
    }else if(partial){
      meta.textContent=rejected?'第 '+(i+1)+' 步有 '+rejected+' 筆未通過':'成功列 '+report.result_bytes[i].toLocaleString()+' B';
    }else if(report?.ok){
      const stat=report.profile?.[i],labels=[report.result_bytes[i].toLocaleString()+' B'];
      if(stat){
        const us=stat.elapsed_us;
        labels.unshift(us>=1000?(us/1000).toLocaleString(undefined,{maximumFractionDigits:2})+' ms':us+' μs');
        if(stat.calls>1)labels.unshift(stat.calls+' 次呼叫');
      }
      meta.textContent=labels.join(' · ');
    }else if(failure){
      meta.textContent=(stop?stages[stop.stage]+'失敗':'請核對')+(stop?.page?' · 第 '+stop.page+' 頁':'');
    }else if(stop)meta.textContent=done?'已完成':'未執行';
    if(skipCounts[i]&&(!allSkipped||rejected))meta.textContent+=' · '+skipCounts[i]+' 筆略過';
    const refs=new Set();
    function origin(from){
      if(from==='inputs')refs.add(plan.batch?'當筆資料':'輸入資料');
      else if(from==='shared')refs.add('共用設定');
      else if(!planned&&Number.isSafeInteger(from))refs.add('步驟 '+(from+1));
    }
    origin(step?.when?.from);
    for(const v of Object.values(object(step?.arguments)?step.arguments:{})){
      if(!object(v))continue;
      for(const r of object(v.bindings)?Object.values(v.bindings):[v])origin(r?.from);
    }
    if(planned){
      if(planned.shared)refs.add('共用設定');
      for(const index of planned.depends_on)refs.add('步驟 '+(index+1));
    }
    const info=node('details','');
    info.append(node('summary','來源　'+([...refs].join('、')||'固定參數')+(step?.when?'　·　條件執行':'')+(step?.expect?'　·　檢查結果':'')));
    info.ontoggle=()=>{
      if(info.open&&info.children.length===1){
        const pre=node('pre','');
        pre.tabIndex=0;
        pre.setAttribute('role','region');
        pre.setAttribute('aria-label','步驟 '+(i+1)+' 的來源與參數');
        pre.append(node('code',preview(step)));
        info.append(pre);
      }
    };
    item.append(num,line,info);
    $('steps').append(item);
  }
  // 只捲動步驟清單，避免帶走編輯器的鍵盤焦點或整頁位置。
  const container=$('steps'),failed=container.querySelector('[data-state=failed]');
  container.scrollTop=failed?container.scrollTop+failed.getBoundingClientRect().top-
    container.getBoundingClientRect().top-container.clientHeight/3:0;
  return skipped;
}
function resetOutput(){
  if($('steps').querySelector('li:not([data-state=ready])'))steps();
  $('heading').textContent='輸出結果';
  $('copy').textContent='複製結果';
  notice('執行後會顯示最後一步或範本指定的輸出。');
  status('');
  controls();
}
function load(example){
  clearRetry();
  dirty=false;
  timeout.value='';
  limitError(false);
  for(const toggle of policies)toggle.checked=false;
  template=example?pretty({...example.plan,profile:true}):'';
  inputs=example?pretty(example.inputs):'{}';
  hint=example?.hint||'';
  switchTo(example?'values':'template');
  steps();
  resetOutput();
  if(!example)source.focus();
}
function valid(planOnly=false){
  if(!timeout.reportValidity())return false;
  for(const id of planOnly?['template']:['template','inputs']){
    const issue=editorIssue(id,id==='template'?template:inputs);
    if(issue){
      if(mode!==id)switchTo(id);
      problem(issue);source.reportValidity();return false;
    }
  }
  return true;
}
// 保留匯入範本原文，只附加未由範本指定的設定。
function configuredTemplate(){
  const plan=parse(template);
  let extra='';
  if(!Object.hasOwn(plan,'timeout_ms')&&timeout.value!=='')extra+=',"timeout_ms":'+timeout.valueAsNumber;
  if(object(plan.batch))for(const toggle of policies){
    if(toggle.checked&&!Object.hasOwn(plan,toggle.name))extra+=',"'+toggle.name+'":true';
  }
  return extra?template.trimEnd().slice(0,-1)+extra+'}':template;
}
function requestText(){
  // 兩份原文都已檢查為物件。保留原字串，由本機端檢查重複鍵，不經 JS 浮點數轉換。
  const context=Object.hasOwn(parse(template),'failure_context')?'':',"failure_context":true';
  const indices=selectedRows();
  const selection=indices?',"row_indices":'+JSON.stringify(indices):'';
  return configuredTemplate().trimEnd().slice(0,-1)+context+selection+',"inputs":'+inputs+'}';
}
async function send(text){
  if(!host)throw Error('請從 AgenticOS 應用程式庫開啟工作台。');
  const value=await host.postMessage(text);
  if(typeof value!=='string'||value.startsWith('E\t'))throw Error('請回到已解鎖的前景視窗再試一次。');
  return value;
}
async function task(fn){
  if(busy)return;
  busy=true;
  form.setAttribute('aria-busy','true');
  const focused=document.activeElement;
  const enabled=document.querySelectorAll('button:enabled,textarea:enabled,select:enabled,input:enabled');
  for(const el of enabled)el.disabled=true;
  try{await fn();}catch(e){status(e.message,true);}
  finally{
    for(const el of enabled)el.disabled=false;
    busy=false;
    controls();
    form.setAttribute('aria-busy','false');
    if(focused&&document.activeElement===document.body)focused.focus({preventScroll:true});
  }
}
async function copy(text,what){
  if(bytes(text)>16384)throw Error('超過剪貼簿 16 KiB 上限，請縮小資料範圍。');
  if(await send('clip\n'+text)!=='OK')throw Error('無法複製，請確認視窗在前景。');
  status('已複製'+what+'。');
}
// 只匯出已完整呈現的表格。欄名與資料採相同的引號規則，避免文字在試算表被當成公式。
function tableText(){
  function cell(value){
    if(/^\s*[=+@-]/u.test(value))value="'"+value;
    return /[\t\r\n"]/.test(value)?'"'+value.replaceAll('"','""')+'"':value;
  }
  return Array.from($('batchTable').querySelectorAll('tr'),row=>
    Array.from(row.cells,c=>cell(c.textContent)).join('\t')).join('\n');
}
// 表格只呈現能完整顯示的純量。JSON 複製和檢視保留服務回傳的原文。
function showBatch(rows,detail,subset=false){
  if(!Array.isArray(rows)||!rows.length)return;
  const first=rows.find(row=>Object.hasOwn(row,'result'))?.result;
  const failed=rows.some(row=>row.error);
  const editable=failed&&!!stringFields()?.rows;
  const fields=object(first)?Object.keys((detail?parse(template)?.outputs?.[detail]?.each:parse(template)?.outputs)??first):null;
  const headings=fields??[failed&&first===undefined?'失敗原因':'結果'];
  if(!headings.length||headings.length>16)return;
  const table=node('table',''),head=table.createTHead().insertRow(),body=table.createTBody();
  table.createCaption().textContent=detail||'逐筆計算結果';
  table.caption.className='visuallyHidden';
  function header(row,label,scope){
    const th=node('th',label);
    th.scope=scope;
    row.append(th);
  }
  header(head,failed&&first===undefined?'筆次':failed||subset?'筆次與識別碼':rows[0].id===undefined?'筆次':'識別碼','col');
  for(const key of headings)header(head,key,'col');
  for(const {id,index,result:value,error,failed_index,stopped,skipped} of rows){
    const row=body.insertRow();
    header(row,failed||subset?String(index+1)+(id===undefined?'':' · '+id):id??String(index+1),'row');
    if(skipped?.length)row.cells[0].append(node('small',' · 略過步驟 '+rowNumbers(skipped)));
    if(error){
      row.dataset.error='true';
      const cell=row.insertCell();
      cell.colSpan=headings.length;
      cell.dataset.label='失敗';
      const stage=stopped?' · '+stages[stopped.stage]+(stopped.page?' · 第 '+stopped.page+' 頁':''):'';
      cell.textContent='步驟 '+(failed_index+1)+stage+'未通過（'+error+'）';
      if(editable){
        const fix=node('button','修正');
        fix.type='button';
        fix.setAttribute('aria-label','修正第 '+(index+1)+' 筆');
        fix.onclick=()=>{switchTo('values');$('entry'+index+'-0')?.focus();};
        cell.append(fix);
      }
      continue;
    }
    if(fields&&(!object(value)||Object.keys(value).length!==fields.length||!fields.every(k=>Object.hasOwn(value,k))))return;
    for(const key of headings){
      const v=fields?value[key]:value;
      if(!(v===null||typeof v==='boolean'||Number.isSafeInteger(v)||typeof v==='string'&&v.length<=120))return;
      const cell=row.insertCell();
      cell.textContent=v===null?'—':String(v);
      cell.dataset.label=key;
    }
  }
  $('batchTable').replaceChildren(table);
  $('copyTable').hidden=failed;
  $('batchTable').hidden=$('viewBatch').hidden=false;
  $('viewBatch').textContent='查看 JSON';
  $('json').hidden=true;
  $('heading').textContent=detail||'批次結果';
}
$('viewBatch').onclick=()=>{
  const show=$('batchTable').hidden;
  $('batchTable').hidden=!show;
  $('json').hidden=show;
  $('viewBatch').textContent=show?'查看 JSON':'查看表格';
};
async function execute(check=false){
  resetOutput();
  steps();
  const id=++seq;
  // 保留原始數值與重複鍵，預檢入口強制只檢查，範本本身不變。
  const request=requestText();
  const body=check?'{"jsonrpc":"2.0","id":'+id+',"method":"agenticos/planFlow","params":'+request+'}':
    JSON.stringify({jsonrpc:'2.0',id,method:'tools/call',params:{
      name:'desktop.calculate_flow',arguments:{request}}});
  if(bytes(body)>262144)throw Error('視窗請求超過 256 KiB，請分批執行。');
  status(check?'正在檢查流程…':'正在執行本機計算…');
  const response=JSON.parse(await send('analysis\n'+body));
  if(response.id!==id||response.jsonrpc!=='2.0')throw Error('本機回應識別碼不符。');
  if(response.error)throw Error(response.error.message);
  const report=check?response.result:response.result.structuredContent;
  if(typeof report?.ok!=='boolean'||(check&&report.plan_only!==true))throw Error(response.result?.content?.[0]?.text||'未取得流程檢查報告。');
  const skipped=steps(report);
  const compact=report.batch?.failures_only===true;
  const limit=report.timeout_ms?'流程時限 '+report.timeout_ms+' 毫秒。':'';
  if(report.plan_only){
    $('heading').textContent='預檢報告';
    $('copy').textContent='複製報告';
  }
  const partial=report.error==='batch_rows_failed';
  if(!report.ok&&!partial){
    const error=report.error;
    const prefix=report.batch&&!Number.isInteger(report.failed_row)?'共用設定 · ':report.batch?'第 '+(report.failed_row+1)+' 筆 · '+(report.batch.phase==='preflight'?'預檢 · ':''):'';
    const label=error==='batch_output_too_large'?'輸出檢查':!Number.isInteger(report.failed_index)?'資料檢查':
      error.startsWith('input_schema')?'輸入檢查':error.startsWith('output_schema')?
      '輸出檢查':'步驟 '+(report.failed_index+1)+(report.stopped?' · '+stages[report.stopped.stage]:'')+
        (report.stopped?.page?' · 第 '+report.stopped.page+' 頁':'');
    if(error==='flow_timeout'){
      notice('超過'+limit+'請增加時限、減少資料量或分批執行。',true);
      status(prefix+label+'逾時，已停止流程。未輸出部分結果。',true);
      return;
    }
    const issues=report.diagnostic?.argument_issues;
    const details=[];
    if(issues?.missing?.length)details.push('缺少參數 '+issues.missing.join('、'));
    if(issues?.unexpected_count)details.push('多出 '+issues.unexpected_count+' 個參數');
    const invalid=Object.keys(issues?.invalid_choices||{}).concat(Object.keys(issues?.invalid_json||{}));
    if(invalid.length)details.push('請修正 '+invalid.join('、'));
    notice(details.length?details.join('。')+'。':messages[error]||'請核對工具參數、引用位置和條件。',true);
    status(prefix+label+'未通過（'+error+'）。未輸出部分結果。',true);
    return;
  }
  if(report.plan_only){
    result=pretty(report);
    const deferred=report.plan.reduce((sum,row)=>sum+row.deferred,0);
    $('resultNote').textContent='尚未執行工具。'+limit+(report.batch?.row_indices?'選取第 '+rowNumbers(report.batch.row_indices)+' 筆，':report.batch?'整批 '+report.batch.rows+' 筆，':'')+'最多呼叫 '+report.max_calls+' 次，含續頁。'+
      (deferred?deferred+' 個參數需等執行時核對。':'')+'實際結果與條件仍需執行時確認。';
    status('流程規格通過。'+(compact?'執行時只列失敗。':'')+'報告中的步驟索引從 0 開始。');
    return;
  }
  result=response.result.content[0].text;
  // 簡短的純量輸出提供摘要。長整數只顯示原文，避免在瀏覽器轉型後四捨五入。
  // 明細陣列留在完整 JSON，讓同一次查詢的簡短統計仍可一眼閱讀。
  const rows=compact?[['檢查筆數',report.batch.rows],['成功',report.batch.completed],['失敗',report.batch.failed]]:
    object(report.result)?Object.entries(report.result).filter(([,v])=>!Array.isArray(v)):[];
  if(rows.length&&rows.length<=4&&rows.every(([k,v])=>k.length<=16&&
      (Number.isSafeInteger(v)||(typeof v==='string'&&v.length<=20)))){
    $('metrics').classList.toggle('audit',compact);
    for(const [key,value] of rows){
      const item=node('div','');
      item.append(node('dt',key),node('dd',String(value)));
      $('metrics').append(item);
    }
    $('metrics').hidden=false;
  }
  $('resultNote').hidden=true;
  $('json').hidden=false;
  $('json').textContent=result;
  $('json').scrollTop=0;
  const subset=report.batch?.row_indices;
  if(report.batch){
    showBatch(report.result,null,!!subset);
    if(compact){
      $('heading').textContent='失敗清單';
      $('copy').textContent='複製失敗清單';
      $('resultNote').hidden=false;
      $('resultNote').textContent=(subset?'本次只處理第 '+rowNumbers(subset)+' 筆。':'')+
        (partial?'':'全部通過。')+'成功列只保留統計。';
      if(!partial)$('json').hidden=true;
    }
    // 範本明訂的範圍不由表單覆寫。只記錄列號，絕不沿用舊結果或舊授權。
    if(partial&&!Object.hasOwn(parse(template),'row_indices')){
      const failed=report.result.filter(row=>row.error).map(row=>row.index);
      if(String(failed)!==String(retryIndices))clearRetry();
      retryIndices=failed;
    }else if(!subset)clearRetry();
    if(subset&&!compact)$('heading').textContent='第 '+rowNumbers(subset)+' 筆結果';
  }
  else if(object(report.result)&&!$('metrics').hidden){
    // 僅在摘要涵蓋所有其他欄位時顯示單一明細表。大量資料保留完整 JSON。
    const arrays=Object.entries(report.result).filter(([,v])=>Array.isArray(v));
    if(arrays.length===1){
      const [name,values]=arrays[0];
      if(values.length<=100&&object(parse(template)?.outputs?.[name]?.each)&&values.every(object))
        showBatch(values.map((result,index)=>({result,index})),name);
    }
  }
  if(partial){
    if(!compact){
      if(!subset)$('heading').textContent='逐筆結果';
      $('copy').textContent='複製逐筆結果';
    }
    status(limit+'成功 '+report.batch.completed+' 筆，失敗 '+report.batch.failed+' 筆。'+(skipped?'成功列依條件略過 '+skipped+' 步。':'')+'請依筆次修正後再執行。'+
      (bytes(result)>16384?'超過剪貼簿上限，可選取部分內容。':''),true);
    return;
  }
  const progress=skipped?'執行 '+(report.completed-skipped)+' 步，依條件略過 '+skipped+' 步':'完成 '+report.completed+' 步';
  status(limit+(subset?'本次只處理第 '+rowNumbers(subset)+' 筆。':'')+(report.batch?'共 '+report.batch.completed+' 筆，':'')+progress+'，輸出 '+bytes(result).toLocaleString()+' B。'+
    (bytes(result)>16384?'超過剪貼簿上限，可選取部分內容。':''));
}
for(const id of ['values','inputs','template'])$(id).onclick=()=>{
  switchTo(id);
};
source.oninput=()=>{
  problem();
  if(mode==='template'){
    template=source.value;hint='';
    if(timeout.disabled)timeout.value='';
    syncLimit(parse(template));
    // 換用另一份範本不沿用上一份的錯誤處理授權。
    for(const toggle of policies)toggle.checked=false;
  }
  else inputs=source.value;
  $('values').disabled=!stringFields();
};
source.oninvalid=()=>problem(source.validationMessage||'請填入 JSON 物件。');
source.onblur=()=>{if(!source.disabled)checkEditor();};
form.oninput=e=>{
  // 只有修正原失敗列能確定索引仍然有效。新增、刪除、修改其他列或改寫原始 JSON 都重設範圍。
  if(e.target===$('retryRows')){
    resetOutput();
    status(selectedRows()?'只處理第 '+rowNumbers(retryIndices)+' 筆，結果不會合併先前的成功列。':'已恢復整批執行。');
    return;
  }
  const wasSelected=selectedRows();
  // 整段貼入可能重排資料。保留上次失敗的筆次供核對，但須重新勾選才可縮小範圍。
  if(e.target.dataset.table)$('retryRows').checked=false;
  else if(e.target!==timeout&&!policies.includes(e.target)&&!retryIndices.includes(Number(e.target.dataset.rowIndex)))clearRetry();
  const first=!dirty;
  dirty=true;
  if(mode==='template'){$('steps').replaceChildren();$('count').textContent='編輯中';}
  if(first||result||$('heading').textContent==='預檢報告'||$('status').dataset.error==='true'||$('resultNote').dataset.error==='true'){
    resetOutput();
    status('已修改。若要載入其他範例，請先清除。');
  }else controls();
  if(wasSelected&&!selectedRows())status('資料範圍已變更，已取消選取。請確認後再執行。');
};
form.onchange=()=>{if(mode==='template')steps();};
form.onkeydown=e=>{
  if(!e.isComposing&&e.key==='Enter'&&(e.ctrlKey||e.metaKey)){e.preventDefault();form.requestSubmit();}
};
$('check').onclick=()=>{if(valid())task(()=>execute(true));};
form.onsubmit=e=>{e.preventDefault();if(valid())task(()=>execute(parse(template).plan_only===true));};
$('load').onclick=()=>{if(!dirty)load(examples[$('example').value]);};
$('clear').onclick=()=>load(null);
$('copyPlan').onclick=()=>{if(valid(true))task(()=>copy(configuredTemplate(),'流程範本，不含本次輸入資料'));};
$('copyRequest').onclick=()=>{if(valid())task(()=>copy(requestText(),'完整請求，包含本次輸入資料'));};
$('copyTable').onclick=()=>{if(!$('copyTable').hidden)task(()=>copy(tableText(),'試算表資料（TSV）'));};
$('copy').onclick=()=>task(()=>copy(result,$('heading').textContent));
load(examples.compare);
