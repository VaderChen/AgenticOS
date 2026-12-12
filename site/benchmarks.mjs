import { readFile } from 'node:fs/promises';

const source = new URL('../docs/local-ai/2026-12-12/text.csv', import.meta.url);
const [header, ...lines] = (await readFile(source, 'utf8')).trim().split(/\r?\n/);
const keys = header.split(',');
// 此版本測程輸出為無引號欄位。格式發生變化時中止建置，避免錯列。
const data = lines.map(line => {
  const fields = line.split(',');
  if (line.includes('"') || fields.length !== keys.length) throw Error('實測 CSV 欄位異常');
  return Object.fromEntries(keys.map((key,i) => [key, fields[i]]));
});
const nv = 'Local_NVidia', amd = 'Local_AMD2-2';
const qwen = 'Qwen4-35B-A3B', ink = 'Inkling-2-Mini';
const cards = [
  [nv,qwen,2547,'doc',[
    ['CUDA · 256/128', 'qwen-nvidia','cuda-base'],
    ['CUDA · 2048/1024 · MTP 2','qwen-nvidia','cuda-2048-mtp'],
    ['CUDA · MTP 2','qwen-nvidia','strata-mtp']]],
  [amd,qwen,0,'long',[
    ['Vulkan · MTP 2','round2-amd/decode-q2','q2'],
    ['Vulkan · MTP 4','round2-amd/decode-q4','q4'],
    ['HIP · MTP 3','round2-amd/decode-strata3','strata3']]],
  [nv,ink,29,'short',[
    ['CUDA · 16K','inkling-allocation','',16384],
    ['CUDA · 512K','inkling-allocation','',524288],
    ['CUDA · 512K','inkling-strata','',524288]]],
  [amd,ink,2502,'doc',[
    ['Vulkan · 128/64','inkling-radeon','vk-base'],
    ['Vulkan · 2048/1024','inkling-radeon','vk-large'],
    ['HIP · Auto','inkling-radeon','hip-auto']]]
].map(([site,model,input,test,settings]) => {
  const results = settings.map(([label,run,config,window]) => {
    const rows = data.filter(r => r.站台===site && r.模型===model && r.來源===run && r.配置===config &&
      (!input || +r.輸入_token===input) && (!window || +r.視窗_token===window) &&
      (test!=='doc' || (r.題型==='document' && ['1','2','3'].includes(r.序號))));
    if (rows.length !== (test==='short'?1:3)) throw Error('測量次數不符 '+run+' '+config);
    const median = key => {
      const values = rows.map(r=>Number(r[key])).sort((a,b)=>a-b);
      if (!values.every(v=>Number.isFinite(v) && v>0)) throw Error('缺少測量值 '+key);
      return values[Math.floor(values.length/2)];
    };
    return {label, decode:median('生成_token_s'), prefill:median('預填_token_s')};
  });
  return {gpu:site===nv?'NVIDIA GeForce RTX 4060 Ti':'AMD Radeon 8060S',model,input,test,results};
});

const words = {
  'zh-Hant': ['本機 AI 效能','回答速度','閱讀速度','原生','調整後','文件','長答 · 67–71 tokens','短問答 · 29 tokens · 容量 16K → 512K','較原生','測試方法與設定','想知道 AI 讀得多快、回答得多快？在同一張卡片裡，長條越長，速度越快。','原生與調整後均使用 llama.cpp，第三組改用 Strata。文件題排除暖機後取三次中位數，最多生成 128 tokens，含思考過程。長答取三題中位數。短題各測一次，512K 是配置容量，並未填滿視窗。','下載實測資料','測試紀錄'],
  en: ['Local AI performance','Writing speed','Reading speed','Native','Tuned','Document','Long answers · 67–71 tokens','Short prompt · 29 tokens · 16K → 512K window','vs native','Methods and settings','Higher tokens per second is faster. Compare within each card. Tasks and scales vary.','Native and tuned runs use llama.cpp. The third run uses Strata. Documents show the median of three runs after warm-up, capped at 128 generated tokens including reasoning. Long answers use the median of three prompts. Short prompts ran once per setting. 512K is capacity, not input length.','Download raw data','Test log'],
  ja: ['ローカル AI 性能','回答速度','読み取り速度','標準','調整後','文書','長文回答 · 67–71 tokens','短文 · 29 tokens · 容量 16K → 512K','標準比','測定方法と設定','毎秒のトークン数が多いほど高速です。課題と目盛りが異なるため、各カード内で比較してください。','標準と調整後は llama.cpp、3 番目は Strata です。文書は予備実行後 3 回の中央値で、思考を含め生成は最大 128 トークンです。長文回答は 3 問の中央値、短文は各 1 回です。512K は設定容量です。','測定データ','測定記録'],
  ko: ['로컬 AI 성능','답변 속도','읽기 속도','기본','조정 후','문서','긴 답변 · 67–71 tokens','단문 · 29 tokens · 용량 16K → 512K','기본 대비','측정 방법 및 설정','초당 토큰 수가 높을수록 빠릅니다. 과제와 눈금이 다르므로 각 카드 안에서 비교하세요.','기본 및 조정 후에는 llama.cpp를, 세 번째에는 Strata를 사용했습니다. 문서는 예열 후 3회 중앙값이며 추론을 포함해 최대 128개 토큰을 생성했습니다. 긴 답변은 3문항 중앙값, 단문은 설정별 1회입니다. 512K는 설정 용량입니다.','측정 자료 다운로드','측정 기록']
};

export function benchmarks(lang,prefix,repository) {
  const [title,decode,prefill,native,tuned,doc,long,short,vs,methods,help,note,download,log] = words[lang];
  const stages = [native,tuned,'Strata'];
  const number = new Intl.NumberFormat(lang,{minimumFractionDigits:1,maximumFractionDigits:1});
  const percent = new Intl.NumberFormat(lang,{style:'percent',signDisplay:'exceptZero',maximumFractionDigits:1});
  const grid = metric => cards.map(({gpu,model,input,test,results})=>{
    const task = {doc:doc+' · '+input.toLocaleString(lang)+' tokens',long,short}[test];
    const maximum = Math.max(...results.map(row=>row[metric]));
    const diff = i => percent.format(results[i][metric]/results[0][metric]-1);
    return `<article class="score">
      <p class="device">${gpu}</p>
      <h3>${model.replaceAll('-',' ')}</h3><p class="task">${task}</p>
      <table aria-label="${gpu} · ${model} · ${metric==='decode'?decode:prefill} (token/s)"><tbody>
      ${results.map((row,i)=>`<tr><th scope="row">${stages[i]}</th>
        <td><div class="track" aria-hidden="true"><div style="width:${(100*row[metric]/maximum).toFixed(3)}%"></div></div></td>
        <td>${number.format(row[metric])}</td></tr>`).join('')}
      </tbody></table>
      <p class="gain">${vs} <b>${tuned} ${diff(1)}</b> <b>Strata ${diff(2)}</b></p>
    </article>`;
  }).join('');
  return `<section id="benchmarks" aria-labelledby="performance">
    <div class="section-head"><h2 id="performance">${title}</h2><span>2026.12.10 – 12.12 · token/s</span></div>
    <p class="guide">${help}</p>
    <fieldset><legend>${title}</legend>
      <input type="radio" name="metric" id="decode" checked><label for="decode">${decode}</label>
      <input type="radio" name="metric" id="prefill"><label for="prefill">${prefill}</label>
      <div class="scores generation">${grid('decode')}</div>
      <div class="scores prompt">${grid('prefill')}</div>
    </fieldset>
    <details><summary>${methods}</summary><p>${note}</p>
      <table><thead><tr><th>GPU / LLM</th>${stages.map(s=>`<th scope="col">${s}</th>`).join('')}</tr></thead>
      <tbody>${cards.map(c=>`<tr><th scope="row">${c.gpu} · ${c.model}</th>${c.results.map(r=>`<td>${r.label}</td>`).join('')}</tr>`).join('')}</tbody></table>
    </details>
    <div class="sources"><a href="${prefix}benchmarks.csv" download>${download} (CSV)</a><a href="${repository}docs/local-ai/2026-12-12/README.md">${log} ↗</a></div>
  </section>`;
}
