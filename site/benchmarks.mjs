import { readFile } from 'node:fs/promises';

async function readRows(file) {
  const source = new URL('../docs/local-ai/2026-12-12/'+file, import.meta.url);
  const [header, ...lines] = (await readFile(source, 'utf8')).trim().split(/\r?\n/);
  const keys = header.split(',');
  // 此版本測程輸出為無引號欄位。格式發生變化時中止建置，避免錯列。
  return lines.map(line => {
    const fields = line.split(',');
    if (line.includes('"') || fields.length !== keys.length) throw Error('實測 CSV 欄位異常');
    return Object.fromEntries(keys.map((key,i) => [key, fields[i]]));
  });
}
const [data,pairs,community] = await Promise.all(['text.csv','pairs.csv','community-images.csv'].map(readRows));
const nv = 'Local_NVidia', amd = 'Local_AMD2-2';
const qwen = 'Qwen4-35B-A3B', ink = 'Inkling-2-Mini';
const platforms = [{site:nv,gpu:'NVIDIA GeForce RTX 4060 Ti'},{site:amd,gpu:'AMD Radeon 8060S'}];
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
  return {...platforms.find(p=>p.site===site),model,input,test,results};
});

const words = {
  'zh-Hant': ['本機 AI 效能','回答速度','閱讀速度','原生 llama.cpp','最佳化','文件','長答 · 67–71 tokens','短問答 · 29 tokens · 容量 16K → 512K','較原生','測試方法與設定','想知道 AI 讀得多快、回答得多快？在同一張卡片裡，長條越長，速度越快。','依平台和模型，分別選出回答、閱讀最快的設定。比較原生 llama.cpp、調校版 llama.cpp 和 Strata。文件題排除暖機後取三次中位數，最多生成 128 tokens，含思考過程。長答取三題中位數。短題各測一次，512K 是配置容量，並未填滿視窗。','下載實測資料','測試紀錄'],
  en: ['Local AI performance','Writing speed','Reading speed','Native llama.cpp','Optimized','Document','Long answers · 67–71 tokens','Short prompt · 29 tokens · 16K → 512K window','vs native','Methods and settings','Higher tokens per second is faster. Compare within each card. Tasks and scales vary.','For each GPU and model, we select the fastest of native llama.cpp, tuned llama.cpp and Strata separately for writing and reading. Documents show the median of three runs after warm-up, capped at 128 generated tokens including reasoning. Long answers use the median of three prompts. Short prompts ran once per setting. 512K is capacity, not input length.','Download raw data','Test log'],
  ja: ['ローカル AI 性能','回答速度','読み取り速度','標準 llama.cpp','最適化','文書','長文回答 · 67–71 tokens','短文 · 29 tokens · 容量 16K → 512K','標準比','測定方法と設定','毎秒のトークン数が多いほど高速です。課題と目盛りが異なるため、各カード内で比較してください。','GPU とモデルごとに、標準の llama.cpp、チューニング版、Strata から回答と読み取りでそれぞれ最速の設定を選びました。文書は予備実行後 3 回の中央値で、思考を含め生成は最大 128 トークンです。長文回答は 3 問の中央値、短文は各 1 回です。512K は設定容量です。','測定データ','測定記録'],
  ko: ['로컬 AI 성능','답변 속도','읽기 속도','기본 llama.cpp','최적화','문서','긴 답변 · 67–71 tokens','단문 · 29 tokens · 용량 16K → 512K','기본 대비','측정 방법 및 설정','초당 토큰 수가 높을수록 빠릅니다. 과제와 눈금이 다르므로 각 카드 안에서 비교하세요.','GPU와 모델별로 기본 llama.cpp, 튜닝한 llama.cpp, Strata 중 답변과 읽기 각각에서 가장 빠른 설정을 선택했습니다. 문서는 예열 후 3회 중앙값이며 추론을 포함해 최대 128개 토큰을 생성했습니다. 긴 답변은 3문항 중앙값, 단문은 설정별 1회입니다. 512K는 설정 용량입니다.','측정 자료 다운로드','측정 기록']
};

const units = {
  'zh-Hant': ['tokens/秒','秒'],
  en: ['tokens/s','s'],
  ja: ['トークン/秒','秒'],
  ko: ['토큰/초','초']
};

export function benchmarks(lang,prefix,repository) {
  const [rate,seconds] = units[lang];
  const [title,decode,prefill,native,optimized,doc,long,short,vs,methods,help,note,download,log] = words[lang];
  const stages = [native,optimized];
  const number = new Intl.NumberFormat(lang,{minimumFractionDigits:1,maximumFractionDigits:1});
  const percent = new Intl.NumberFormat(lang,{style:'percent',signDisplay:'exceptZero',maximumFractionDigits:1});
  const best = (rows,metric) => rows.reduce((a,b)=>b[metric]>a[metric]?b:a);
  const kept = {'zh-Hant':'保留原生',en:'Native retained',ja:'標準を維持',ko:'기본 유지'}[lang];
  const grid = metric => cards.map(({gpu,model,input,test,results:all})=>{
    const results = [all[0],best(all,metric)];
    const task = {doc:doc+' · '+input.toLocaleString(lang)+' tokens',long,short}[test].replace('16K → 512K',results[0]===results[1]?'16K':'16K → 512K');
    const maximum = Math.max(...results.map(row=>row[metric]));
    const diff = i => percent.format(results[i][metric]/results[0][metric]-1);
    return `<article class="score">
      <p class="device">${gpu}</p>
      <h3>${model.replaceAll('-',' ')}</h3><p class="task">${task}</p>
      <table aria-label="${gpu} · ${model} · ${metric==='decode'?decode:prefill} (${rate})"><tbody>
      ${results.map((row,i)=>`<tr><th scope="row">${stages[i]}</th>
        <td><div class="track" aria-hidden="true"><div style="width:${(100*row[metric]/maximum).toFixed(3)}%"></div></div></td>
        <td>${number.format(row[metric])} <small>${rate}</small></td></tr>`).join('')}
      </tbody></table>
      <p class="gain">${vs} <b>${results[0]===results[1]?kept:optimized} ${diff(1)}</b></p>
    </article>`;
  }).join('');
  return `<section id="benchmarks" aria-labelledby="performance">
    <div class="section-head"><h2 id="performance">${title}</h2><span>2026.12.10 – 12.12 · ${rate}</span></div>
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
        const winner = best(c.results,metric);
        const engine = winner===c.results[2]?'Strata':'llama.cpp';
        return `<tr><th scope="row">${c.gpu} · ${c.model}</th><td>${c.results[0].label}</td><td>${engine} · ${winner.label}</td></tr>`;
      }).join('')}</tbody></table>`).join('')}
    </details>
    <div class="sources"><a href="${prefix}benchmarks.csv" download>${download} (CSV)</a><a href="${repository}docs/local-ai/2026-12-12/README.md">${log} ↗</a></div>
  </section>${imageCharts(lang,optimized,repository,seconds)}`;
}

// 每批以第二張完成時計算，不能把兩個累計時間相加。
function imageTotals(site,variant) {
  const rows = variant ? community : pairs;
  const groups = ['cli','server'].map(mode=>[42,271,42].map((seed,index)=>{
    const batch = rows.filter(r=>r.站台===site && (r.模式??r.引擎)===mode && +(r.批次??r.批號)===index);
    const seeds = variant ? batch.map(r=>+r.種子) : batch.flatMap(r=>[+r.首張種子,+r.次張種子]);
    const hashes = variant ? batch.map(r=>r.RGB_SHA256) : batch.flatMap(r=>[r.首張_RGB_SHA256,r.次張_RGB_SHA256]);
    const seconds = +(variant?batch[1]?.累計秒:batch[0]?.整批耗時_s);
    if(seeds.join()!==[seed,seed+1].join() || (!variant && batch[0].邊長_px!=='512') ||
       !hashes.every(h=>/^[a-f0-9]{64}$/.test(h)) || !Number.isFinite(seconds) || seconds<=0)
      throw Error('生圖批次資料異常 '+site+' '+index);
    return {seconds,hashes:hashes.join()};
  }));
  if(groups[0].some((b,i)=>b.hashes!==groups[1][i].hashes)) throw Error('生圖像素不一致 '+site);
  return groups.map(group=>group.reduce((sum,b)=>sum+b.seconds,0));
}

function imageCharts(lang,optimized,repository,seconds) {
  const [title,unit,guide,stock,custom,base,saved] = {
    'zh-Hant':['AI 生圖速度','6 張總耗時（秒）','每批兩張，共三批。比較每批重新啟動與重用同一程序的時間。長條越短越快，同一組的圖片像素完全一致。','原版','社群編碼器','逐批啟動','節省時間'],
    en:['Image generation','Seconds for 6 images','Three batches of two images. Restarting for each batch is compared with reusing one process. Shorter bars are faster. Each pair of runs produced identical pixels.','Original','Community encoder','Restart','Time saved'],
    ja:['画像生成速度','6 枚の合計時間（秒）','2 枚ずつ 3 回生成。毎回起動する場合と同じプロセスを使い続ける場合を比較しました。棒が短いほど高速で、各組の画像は画素単位で一致しています。','オリジナル','コミュニティ版エンコーダー','毎回起動','短縮率'],
    ko:['이미지 생성 속도','6장 총 소요 시간(초)','두 장씩 세 번 생성했습니다. 매번 다시 시작할 때와 같은 프로세스를 재사용할 때를 비교했습니다. 막대가 짧을수록 빠르며 각 비교에서 이미지 픽셀이 일치했습니다.','원본','커뮤니티 인코더','매번 시작','시간 절약']
  }[lang];
  const format = new Intl.NumberFormat(lang,{minimumFractionDigits:2,maximumFractionDigits:2});
  const percent = new Intl.NumberFormat(lang,{style:'percent',maximumFractionDigits:1});
  const variants = [stock,custom];
  return `<section id="image-speed">
    <div class="section-head"><h2>${title}</h2><span>${unit}</span></div>
    <p class="guide">${guide}</p>
    <div class="scores">${variants.map((name,index)=>platforms.map(({site,gpu})=>{
      const [original,reused] = imageTotals(site,index);
      const fastest = Math.min(original,reused);
      return `<article class="score">
        <p class="device">${gpu}</p><h3>Qwen-Image 2.1 Turbo</h3>
        <p class="task">${name} · 512 × 512 · 8 ${{'zh-Hant':'步',en:'steps',ja:'ステップ',ko:'단계'}[lang]}</p>
        <table aria-label="${gpu} · ${name} · ${unit}"><tbody>
        ${[original,fastest].map((value,i)=>`<tr><th scope="row">${i?optimized:base}</th>
          <td><div class="track" aria-hidden="true"><div style="width:${(value/original*100).toFixed(3)}%"></div></div></td>
          <td>${format.format(value)} <small>${seconds}</small></td></tr>`).join('')}
        </tbody></table><p class="gain">${saved} <b>${percent.format(1-fastest/original)}</b></p>
      </article>`;
    }).join('')).join('')}</div>
    <div class="sources">${['pairs','community-images'].map((file,i)=>`<a href="${repository}docs/local-ai/2026-12-12/${file}.csv">${variants[i]} (CSV) ↗</a>`).join('')}</div>
  </section>`;
}
