// 驗證各語言首頁採用同輪的基準、生成速度和整題時間。
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {benchmarks} from '../site/benchmarks.mjs';

async function readRows(path) {
  const file = new URL('../docs/local-ai/'+path, import.meta.url);
  const [header,...lines] = (await readFile(file,'utf8')).trim().split(/\r?\n/);
  const keys = header.split(',');
  return lines.map(line => {
    const values = line.split(',');
    assert.equal(values.length, keys.length);
    return Object.fromEntries(keys.map((k,i)=>[k,values[i]]));
  });
}
const rows = await readRows('2026-12-12/matched-overview.csv');
const amd = await readRows('2026-12-18/radeon.csv');
function measured(card) {
  const model = card.includes('Qwen4') ? 'qwen' : 'ink';
  const groups = [true,false].map(base => amd.filter(r=>r.設定.startsWith('vram48-'+model+'-') &&
    r.設定.endsWith('-base')===base).sort((a,b)=>a.題號-b.題號));
  for (const group of groups) assert.deepEqual(group.map(r=>+r.題號),[1,2,3,4,5]);
  const [base,opt] = groups;
  const median = values => values.sort((a,b)=>a-b)[2];
  const metric = (group,key) => median(group.map(row=>+row[key]));
  for (const [i,r] of opt.entries()) {
    assert.ok(card.includes(' · '+r.思考模式));
    for (const key of ['請求SHA256','模板SHA256','輸入token','思考模式']) assert.equal(base[i][key],r[key]);
  }
  return {基準值:metric(base,'生成token每秒'),實測值:metric(opt,'生成token每秒'),
    基準整題秒數:metric(base,'整題秒數'),實測整題秒數:metric(opt,'整題秒數'),
    gain:median(opt.map((r,i)=>r.生成token每秒/base[i].生成token每秒-1))};
}
for (const [lang,sec] of Object.entries({'zh-Hant':'秒',en:'s',ja:'秒',ko:'초'})) {
  const html = benchmarks(lang);
  assert.doesNotMatch(html,/\.csv|undefined|NaN|Infinity/);
  const cards = [...html.matchAll(/<article class="score" data-vendor="(.*?)">([\s\S]*?)<\/article>/g)];
  assert.deepEqual(cards.map(c=>c[1]), 'nvidia nvidia amd amd nvidia nvidia amd amd nvidia nvidia nvidia nvidia amd amd amd amd'.split(' '));
  assert.equal(html.match(/class="task duration"/g)?.length,4);
  assert.equal(html.match(/48 GiB VRAM/g)?.length,2);
  for (const [,vendor,card] of cards.slice(0,4)) {
    const candidates = rows.filter(r=>r.單位==='tokens/秒' && card.includes(r.顯示卡)
      && card.includes('<h3>'+r.模型+'</h3>') && card.includes(' · '+r.思考模式或生圖版本));
    assert.ok(candidates.length);
    const best = vendor==='amd' ? measured(card) : candidates.reduce((a,b)=>Number(b.實測值)>Number(a.實測值)?b:a);
    if (vendor==='amd') {
      const pct = new Intl.NumberFormat(lang,{style:'percent',signDisplay:'exceptZero',maximumFractionDigits:1});
      assert.ok(card.includes(pct.format(best.gain)));
    }
    const format = (v,n)=>Number(v).toLocaleString(lang,{minimumFractionDigits:n,maximumFractionDigits:n});
    assert.deepEqual([...card.matchAll(/<td>([\d.]+) <small>/g)].map(m=>m[1]),
      [best.基準值,best.實測值].map(v=>format(v,1)));
    const times = [best.基準整題秒數,best.實測整題秒數].map(v=>format(v,2)+' '+sec);
    assert.ok(card.includes(times.join(' → ')));
  }
}
console.log('四語首頁生成速度與整題時間核對通過。');
