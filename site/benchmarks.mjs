import { readFile } from 'node:fs/promises';

async function readRows(file, date = '2026-12-12') {
  const source = new URL('../docs/local-ai/'+date+'/'+file, import.meta.url);
  const [header, ...lines] = (await readFile(source, 'utf8')).trim().split(/\r?\n/);
  const keys = header.split(',');
  // 此版本測程輸出為無引號欄位。格式發生變化時中止建置，避免錯列。
  return lines.map(line => {
    const fields = line.split(',');
    if (line.includes('"') || fields.length !== keys.length) throw Error('實測 CSV 欄位異常');
    return Object.fromEntries(keys.map((key,i) => [key, fields[i]]));
  });
}
const [data,overview,radeon] = await Promise.all([
  readRows('text.csv'), readRows('matched-overview.csv'), readRows('radeon.csv','2026-12-18')
]);
const nv = 'Local_NVidia', amd = 'Local_AMD2-2';
const qwen = 'Qwen4-35B-A3B', ink = 'Inkling-2-Mini';
const platforms = [{site:nv,vendor:'nvidia',gpu:'NVIDIA GeForce RTX 4060 Ti'},{site:amd,vendor:'amd',gpu:'AMD Radeon 8060S'}];
const measurements = [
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
    return {label, prefill:median('預填_token_s')};
  });
  return {...platforms.find(p=>p.site===site),model,input,test,results};
});

const cards = platforms.flatMap(p=>measurements.filter(m=>m.site===p.site));

function samples(gpu, model, mode, unit) {
  const rows = overview.filter(r => gpu.endsWith(r.顯示卡) && r.模型===model &&
    r.思考模式或生圖版本===mode && r.單位===unit);
  if (!rows.length || rows.some(r => ![+r.基準值,+r.實測值].every(v=>Number.isFinite(v) && v>0) ||
      !r.生成速度增益百分比 || !Number.isFinite(+r.生成速度增益百分比))) throw Error('生成實測資料不完整 '+gpu+' '+model);
  return rows;
}

function resultsFor(card, metric) {
  if (metric==='prefill') return card.results;
  const {gpu,model,vendor} = card;
  if (vendor==='amd') {
    // 只配對本次顯存調整後的兩組數據，避免選到舊輪次的較高值。
    const run = model===qwen ? 'vram48-qwen' : 'vram48-ink';
    const [profile,engine] = model===qwen ? ['gfxvalue2','Vulkan · MTP 2 · V Q8'] :
                                            ['ds2comboV','ROCm · DSpark 2 · K FP16 · V Q8'];
    const [base,opt] = ['base',profile].map(variant=>{
      const rows = radeon.filter(r=>r.平台==='amd' && r.設定===run+'-'+variant).sort((a,b)=>a.題號-b.題號);
      if (rows.length!==5 || rows.some((r,i)=>+r.題號!==i+1 || r.基本檢查通過!=='True' || r.思考串流!=='是' ||
          r.思考模式!==(model===qwen?'low':'medium') || r.結束原因!=='stop' ||
          ![+r.生成token每秒,+r.整題秒數].every(v=>Number.isFinite(v) && v>0)))
        throw Error('五題重測資料不完整 '+run+' '+variant);
      return rows;
    });
    const keys = ['請求SHA256','模板SHA256','輸入token','模型檔','暖機提示SHA256','輸出上限'];
    if (!opt.some(r=>+r.草稿token>0) || opt.some((r,i)=>keys.some(k=>!r[k] || r[k]!==base[i][k])))
      throw Error('重測資料無法配對 '+run);
    const median = values => values.sort((a,b)=>a-b)[2];
    return [base,opt].map((rows,i)=>({
      label:i?engine:'Vulkan', decode:median(rows.map(r=>+r.生成token每秒)), elapsed:median(rows.map(r=>+r.整題秒數)),
      gain:median(rows.map((r,j)=>r.生成token每秒/base[j].生成token每秒-1))
    }));
  }
  const rows = samples(gpu,model.replaceAll('-',' '),model===qwen?'low':'medium','tokens/秒');
  const winner = rows.reduce((a,b)=>+b.實測值>+a.實測值?b:a);
  const strataKV = {q4_0:'Q4',q8_0:'Q8',fp16:'FP16'};
  const draft = /^int8d([2-8])$/.exec(winner.設定);
  const engine = 'Strata'+(draft?' · INT8 · MTP '+draft[1]:strataKV[winner.設定]?' · '+strataKV[winner.設定]:'');
  if (![+winner.基準整題秒數,+winner.實測整題秒數].every(v=>Number.isFinite(v) && v>0))
    throw Error('缺少同輪問答時間 '+winner.設定);
  return [{label:'CUDA',decode:+winner.基準值,elapsed:+winner.基準整題秒數},
          {label:engine,decode:+winner.實測值,elapsed:+winner.實測整題秒數,gain:+winner.生成速度增益百分比/100}];
}

const words = {
  'zh-Hant': ["本機 AI 效能", "回答速度", "閱讀速度", "原生 llama.cpp", "最佳化", "文件", "長答 · 67–71 tokens", "短問答 · 29 tokens · 容量 16K → 512K", "較原生", "測試方法與設定", "長條越長，AI 每秒處理的文字越多。回答包含思考，實際等待還取決於回答長度。", "以相同五題比較原生與最佳化設定的速度中位數。Radeon 回答速度於 12 月 18 日以 48 GiB 顯存重測，其他項目沿用 12 月 10 至 13 日數據。提升幅度先逐題比較，再取中位數。閱讀另用文件或短題測量，512K 指可用容量。", "五題 · 思考"],
  en: ["Local AI performance", "Writing speed", "Reading speed", "Native llama.cpp", "Optimized", "Document", "Long answers · 67–71 tokens", "Short prompt · 29 tokens · 16K → 512K window", "vs native", "Methods and settings", "Longer bars mean more tokens per second. Writing includes reasoning. Longer answers can still take more time.", "Each model uses the same five questions. Bars compare native and optimized medians. Radeon writing speed was retested on December 18 with 48 GiB of VRAM. Other results are from December 10–13. Gains use the median of per-question ratios. Reading uses separate prompts. 512K is window capacity.", "5 questions · Reasoning"],
  ja: ["ローカル AI 性能", "回答速度", "読み取り速度", "標準 llama.cpp", "最適化", "文書", "長文回答 · 67–71 tokens", "短文 · 29 tokens · 容量 16K → 512K", "標準比", "測定方法と設定", "棒が長いほど毎秒の処理量が多くなります。回答には思考も含まれ、回答の長さで待ち時間が変わります。", "同じ5問で標準と最適化の中央値を比較しました。Radeonの回答速度は12月18日にVRAM 48 GiBで再測定し、他は12月10〜13日の結果を使用しました。向上率は各問の速度比の中央値です。読み取りは別の課題で測定し、512K は設定容量です。", "5問 · 思考"],
  ko: ["로컬 AI 성능", "답변 속도", "읽기 속도", "기본 llama.cpp", "최적화", "문서", "긴 답변 · 67–71 tokens", "단문 · 29 tokens · 용량 16K → 512K", "기본 대비", "측정 방법 및 설정", "막대가 길수록 초당 더 많은 토큰을 처리합니다. 답변 속도에는 추론이 포함되며 답변 길이에 따라 대기 시간이 달라집니다.", "같은 다섯 문항으로 기본 설정과 최적화 설정의 중앙값을 비교합니다. Radeon 답변 속도는 12월 18일 VRAM 48 GiB로 다시 측정했습니다. 나머지는 12월 10~13일 결과입니다. 향상률은 문항별 속도 비율의 중앙값입니다. 읽기는 별도로 측정하며 512K는 설정 용량입니다.", "5문항 · 추론"],
};

const units = {
  'zh-Hant': ['tokens/秒','秒'],
  en: ['tokens/s','s'],
  ja: ['トークン/秒','秒'],
  ko: ['토큰/초','초']
};

export function benchmarks(lang) {
  const [rate,seconds] = units[lang];
  const [title,decode,prefill,native,optimized,doc,long,short,vs,methods,help,note,questions] = words[lang];
  const stages = [native,optimized];
  const waitLabel = {'zh-Hant':'整題時間中位數',en:'Median time to complete',ja:'回答時間の中央値',ko:'답변 시간 중앙값'}[lang];
  const duration = new Intl.NumberFormat(lang,{minimumFractionDigits:2,maximumFractionDigits:2});
  const number = new Intl.NumberFormat(lang,{minimumFractionDigits:1,maximumFractionDigits:1});
  const percent = new Intl.NumberFormat(lang,{style:'percent',signDisplay:'exceptZero',maximumFractionDigits:1});
  const best = (rows,metric) => rows.reduce((a,b)=>b[metric]>a[metric]?b:a);
  const kept = {'zh-Hant':'保留原生',en:'Native retained',ja:'標準を維持',ko:'기본 유지'}[lang];
  const grid = metric => cards.map(card=>{
    const {gpu,vendor,model,input,test} = card;
    const all = resultsFor(card,metric);
    const results = metric==='decode' ? all : [all[0],best(all,metric)];
    const task = metric==='decode'?questions+' · '+(model===qwen?'low':'medium'):{doc:doc+' · '+input.toLocaleString(lang)+' tokens',long,short}[test].replace('16K → 512K',results[0]===results[1]?'16K':'16K → 512K');
    const maximum = Math.max(...results.map(row=>row[metric]));
    const diff = i => percent.format(results[i].gain ?? (results[i][metric]/results[0][metric]-1));
    return `<article class="score" data-vendor="${vendor}">
      <p class="device">${gpu}${metric==='decode' && vendor==='amd'?' · 48 GiB VRAM':''}</p>
      <h3>${model.replaceAll('-',' ')}</h3><p class="task">${task}</p>
      <table aria-label="${gpu} · ${model} · ${metric==='decode'?decode:prefill} (${rate})"><tbody>
      ${results.map((row,i)=>`<tr><th scope="row">${stages[i]}</th>
        <td><div class="track" aria-hidden="true"><div style="width:${(100*row[metric]/maximum).toFixed(3)}%"></div></div></td>
        <td>${number.format(row[metric])} <small>${rate}</small></td></tr>`).join('')}
      </tbody></table>
      <p class="gain">${vs} <b>${results[0]===results[1]?kept:optimized} ${diff(1)}</b></p>
      ${metric==='decode'?`<p class="task duration">${waitLabel} · ${results.map(r=>duration.format(r.elapsed)+' '+seconds).join(' → ')}</p>`:''}
    </article>`;
  }).join('');
  return `<section id="benchmarks" aria-labelledby="performance">
    <div class="section-head"><h2 id="performance">${title}</h2><span>2026.12.10 – 12.18 · ${rate}</span></div>
    <p class="guide">${help}</p>
    <fieldset><legend>${title}</legend>
      <input type="radio" name="metric" id="decode" checked><label for="decode">${decode}</label>
      <input type="radio" name="metric" id="prefill"><label for="prefill">${prefill}</label>
      <div class="scores generation">${grid('decode')}</div>
      <div class="scores prompt">${grid('prefill')}</div>
    </fieldset>
    <details><summary>${methods}</summary><p>${note}</p>
      ${[['decode',decode],['prefill',prefill]].map(([metric,name])=>`<table>
      <caption>${name}</caption><thead><tr><th>GPU / LLM</th>${stages.map(s=>`<th scope="col">${s}</th>`).join('')}</tr></thead>
      <tbody>${cards.map(c=>{
        const all = resultsFor(c,metric);
        const winner = metric==='decode' ? all[1] : best(all,metric);
        const engine = metric==='decode'?'':(winner===all[2]?'Strata · ':'llama.cpp · ');
        return `<tr><th scope="row">${c.gpu} · ${c.model}</th><td>${all[0].label}</td><td>${engine}${winner.label}</td></tr>`;
      }).join('')}</tbody></table>`).join('')}
    </details>
  </section>${imageCharts(lang,optimized,seconds)}`;
}

function imageCharts(lang,optimized,seconds) {
  const [title,unit,guide,stock,custom,base,saved] = {
    'zh-Hant':["AI 生圖速度", "首張耗時（秒）", "長條越短，第一張圖越快完成。快速模式可能改變畫面細節。", "原版", "越獄版", "標準", "節省時間"],
    en:["Image generation", "First image (seconds)", "Shorter bars mean less waiting for the first image. Fast mode may change image details.", "Original", "Jailbroken", "Standard", "Time saved"],
    ja:["画像生成速度", "最初の1枚（秒）", "棒が短いほど最初の1枚が早く完成します。高速モードでは細部が変わる場合があります。", "オリジナル", "脱獄版", "標準", "短縮率"],
    ko:["이미지 생성 속도", "첫 이미지 생성 시간(초)", "막대가 짧을수록 첫 이미지가 빨리 완성됩니다. 고속 모드에서는 세부 묘사가 달라질 수 있습니다.", "원본", "탈옥판", "기본", "시간 절약"],
  }[lang];
  const format = new Intl.NumberFormat(lang,{minimumFractionDigits:2,maximumFractionDigits:2});
  const percent = new Intl.NumberFormat(lang,{style:'percent',maximumFractionDigits:1});
  const variants = [stock,custom];
  return `<section id="image-speed">
    <div class="section-head"><h2>${title}</h2><span>${unit}</span></div>
    <p class="guide">${guide}</p>
    <div class="scores">${platforms.map(({site,gpu,vendor})=>variants.flatMap((name,index)=>['Qwen-Image 2.1 Turbo','Z-Image Turbo'].map(model=>{
      const first = samples(gpu,model,(index?'越獄版':'原版')+' 512×512','秒').filter(r=>r.輪次==='首張');
      if (first.length!==1) throw Error('首張資料重複或缺漏');
      const original = +first[0].基準值, reused = +first[0].實測值;
      const fastest = Math.min(original,reused);
      return `<article class="score" data-vendor="${vendor}">
        <p class="device">${gpu}</p><h3>${model}</h3>
        <p class="task">${name} · 512 × 512 · 8 ${{'zh-Hant':'步',en:'steps',ja:'ステップ',ko:'단계'}[lang]}</p>
        <table aria-label="${gpu} · ${model} · ${name} · ${unit}"><tbody>
        ${[original,fastest].map((value,i)=>`<tr><th scope="row">${i?optimized:base}</th>
          <td><div class="track" aria-hidden="true"><div style="width:${(value/original*100).toFixed(3)}%"></div></div></td>
          <td>${format.format(value)} <small>${seconds}</small></td></tr>`).join('')}
        </tbody></table><p class="gain">${saved} <b>${percent.format(1-fastest/original)}</b></p>
      </article>`;
    })).join('')).join('')}</div>
  </section>`;
}
