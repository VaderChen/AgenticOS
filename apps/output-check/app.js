const demoSchema = {
  type:'object',required:['訂單','品項'],additionalProperties:false,
  properties:{
    訂單:{type:'string',minLength:1},
    品項:{type:'array',minItems:1,items:{
      type:'object',required:['品名','數量'],
      properties:{品名:{type:'string'},數量:{type:'integer',minimum:1}}
    }}
  }
};
const demoValue = {訂單:'',品項:[{品名:'滑鼠',數量:0},{品名:'鍵盤'}]};
const descriptions = {
  type:'核對資料型別',required:'補上必填欄位',additionalProperties:'核對額外欄位',
  minItems:'增加陣列項目',maxItems:'減少陣列項目',minLength:'字串太短',maxLength:'字串太長',
  minProperties:'物件欄位不足',maxProperties:'物件欄位過多',
  minimum:'數值低於下限',exclusiveMinimum:'數值須大於下限',
  maximum:'數值高於上限',exclusiveMaximum:'數值須小於上限',
  enum:'請使用允許的值',const:'與指定值不同',oneOf:'須符合且只符合一項',
  anyOf:'須符合至少一項',allOf:'須符合所有條件',not:'符合禁止條件',false:'此處不允許任何值'
};
const value = $('data'), spec = node('textarea');
spec.id='schema';
$('title').textContent='檢查結果';
$('label').textContent='待檢查的 JSON（必填）';
$('hint').textContent='貼上模型或工具的輸出。數字依原文送交本機檢查。';
$('intro').textContent='貼上待檢查的輸出，再指定 JSON Schema 或提供參考樣本。';
$('run').textContent='檢查輸出';
const schemaLabel = node('label');
schemaLabel.htmlFor=spec.id;
const hint = node('p');
hint.id='specHint';
const examples=node('textarea');
examples.id='examples';
examples.placeholder='{"編號":1,"備註":"急件"}\n{"編號":2}';
const sources=node('div'),manual=node('button','指定規格'),sample=node('button','參考樣本');
sources.id='sources';
sources.setAttribute('role','group');
sources.setAttribute('aria-label','規格來源');
manual.type=sample.type='button';
manual.id='manualMode';
sample.id='sampleMode';
sources.append(manual,sample);
$('controls').before(sources,schemaLabel,hint,spec,examples);
const draft=node('div'),draftTitle=node('strong'),copyDraft=node('button','複製規格');
const preview=node('details'),draftText=node('pre'),bar=node('div');
draft.id='draft';
draft.hidden=true;
copyDraft.id='copyDraft';
copyDraft.type='button';
bar.className='row';
bar.append(draftTitle,copyDraft);
draftText.tabIndex=0;
preview.append(node('summary','查看推導規格'),draftText);
draft.append(bar,node('p','請確認必填欄位和型別。規格含樣本欄名，分享前請先核對。'),preview);
$('detail').before(draft);
document.head.append(node('style',`
  #form{gap:8px}
  #sources{display:flex;gap:3px;background:var(--canvas);padding:3px;border-radius:10px}
  #sources button{flex:1;background:transparent;border-color:transparent;color:var(--muted)}
  #sources button[aria-pressed=true]{color:var(--accent);background:var(--paper);border-color:var(--accent);font-weight:650}
  #draft{border-top:1px solid var(--line);padding-top:10px;display:grid;gap:6px}
  #draft strong{margin-inline-end:auto}
  #draft pre{max-height:14rem;overflow:auto}
`));
function sourceMode(useSamples){
  spec.hidden=useSamples;
  examples.hidden=!useSamples;
  spec.required=!useSamples;
  examples.required=useSamples;
  manual.setAttribute('aria-pressed',String(!useSamples));
  sample.setAttribute('aria-pressed',String(useSamples));
  schemaLabel.htmlFor=useSamples?examples.id:spec.id;
  schemaLabel.textContent=useSamples?'JSONL 參考樣本（必填）':'JSON Schema（必填）';
  hint.textContent=useSamples?'每行貼一份正確輸出。僅用這些樣本推導規格。':'支援型別、必填、長度、範圍與組合條件。無法使用外部引用。';
  reset();sync();
}
manual.onclick=()=>sourceMode(false);
sample.onclick=()=>sourceMode(true);
copyDraft.onclick=()=>task(async()=>{
  if(await host?.postMessage('clip\n'+draftText.textContent)!=='OK')throw Error('無法複製，請確認視窗在前景。');
  status('已複製推導規格。');
});

$('controls').hidden=true;
value.placeholder='{"編號": 1}';
spec.placeholder='{"type": "object", "required": ["編號"]}';
for (const field of [value,spec,examples]) {
  field.name=field.id;
  field.required=true;
  field.spellcheck=false;
  field.setAttribute('autocorrect','off');
  field.setAttribute('autocapitalize','none');
  field.autocomplete='off';
  field.style.minHeight='8rem';
  field.style.height='9rem';
  field.style.fontSize='1rem';
  field.style.whiteSpace='pre-wrap';
  field.style.overflowWrap='anywhere';
}
function fieldError(field,problem,focus=true) {
  const ids = [field===value?'hint':'specHint'];
  field.setAttribute('aria-invalid',String(Boolean(problem)));
  if(problem)ids.push('status');
  field.setAttribute('aria-describedby',ids.join(' '));
  field.style.borderColor=problem?'var(--error)':'';
  if (problem) {
    status(problem,true);
    // 共用通道在請求完成後才解除控制項鎖定。
    if(focus)setTimeout(()=>{if(field.getAttribute('aria-invalid')==='true')field.focus();},0);
  }
}
function sync() {
  draft.hidden=true;
  preview.open=false;
  draftText.textContent='';
  for(const field of [value,spec,examples])fieldError(field,'');
  $('demo').disabled=Boolean(value.value||spec.value||examples.value);
  $('size').textContent=(size(value.value)+size(spec.hidden?examples.value:spec.value)).toLocaleString()+' B';
}
async function inspect() {
  for(const field of spec.hidden?[value]:[value,spec]) {
    try {JSON.parse(field.value);}
    catch {return fieldError(field,(field===spec?'規格':'輸出')+'的 JSON 語法錯誤，請檢查括號、引號和逗號。');}
  }
  // 不重新序列化兩個輸入，確保長整數和重複鍵都由 Rust 檢查。
  const rule=spec.hidden?'"examples_jsonl":'+JSON.stringify(examples.value):'"schema":'+spec.value;
  const text='{'+rule+',"value":'+value.value+'}';
  if(size(text)>65536)throw Error('請求上限為 64 KiB。');
  const reply=await request('tools/call',{name:'output_check',arguments:{request:text}});
  const result=reply.structuredContent;
  const rows=result.issues.map(({pointer,keyword})=>[
    pointer===null?'路徑過長':pointer||'整份輸出',keyword,descriptions[keyword]||'請核對規格'
  ]);
  show(result,{'判定':result.valid?'通過':'未通過','問題數':result.count,'列出':rows.length},
    result.valid?'輸出符合所有指定條件':'JSON Pointer · 陣列索引從 0 起算',['欄位路徑','規則','修正方向'],rows,[],true);
  $('results').hidden=result.valid;
  if(result.inferred_schema){
    draft.hidden=false;
    draftTitle.textContent='規格草稿 · '+result.example_count+' 筆樣本';
    draftText.textContent=JSON.stringify(result.inferred_schema,null,2);
    copyDraft.disabled=size(draftText.textContent)>16384;
    copyDraft.hidden=copyDraft.disabled;
    if(copyDraft.hidden)draftTitle.textContent+=' · 超過 16 KiB，請手動選取';
  }
  status(result.valid?'輸出符合指定結構。':result.truncated?'只列出前 32 筆問題。':'請依欄位路徑檢查原始資料。',!result.valid);
}
setup('',inspect);
spec.onkeydown=examples.onkeydown=value.onkeydown;
$('form').oninput=()=>{reset();sync();};
$('form').addEventListener('invalid',e=>fieldError(e.target,'請填寫兩個必填欄位。',false),true);
$('demo').onclick=()=>{
  if(value.value||spec.value||examples.value)return;
  if(spec.hidden){
    value.value=JSON.stringify({編號:'A3',品名:'滑鼠'},null,2);
    examples.value='{"編號":1,"品名":"鍵盤","數量":3,"備註":"急件"}\n{"編號":2,"品名":"螢幕","數量":1}';
  }else{
    value.value=JSON.stringify(demoValue,null,2);
    spec.value=JSON.stringify(demoSchema,null,2);
  }
  reset();sync();$('form').requestSubmit();
};
$('clear').onclick=()=>{$('form').reset();reset();sync();value.focus();};
sourceMode(false);
