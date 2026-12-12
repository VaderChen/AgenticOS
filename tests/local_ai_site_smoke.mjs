// 驗證各語言首頁採用同輪的基準、生成速度和整題時間。
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {benchmarks} from '../site/benchmarks.mjs';

const file = new URL('../docs/local-ai/2026-12-12/matched-overview.csv', import.meta.url);
const [header,...lines] = (await readFile(file,'utf8')).trim().split(/\r?\n/);
const keys = header.split(',');
const rows = lines.map(line => {
  const values = line.split(',');
  assert.equal(values.length, keys.length);
  return Object.fromEntries(keys.map((k,i)=>[k,values[i]]));
});
for (const [lang,sec] of Object.entries({'zh-Hant':'秒',en:'s',ja:'秒',ko:'초'})) {
  const html = benchmarks(lang);
  assert.doesNotMatch(html,/\.csv|undefined|NaN|Infinity/);
  const cards = [...html.matchAll(/<article class="score" data-vendor="(.*?)">([\s\S]*?)<\/article>/g)];
  assert.deepEqual(cards.map(c=>c[1]), 'nvidia nvidia amd amd nvidia nvidia amd amd nvidia nvidia nvidia nvidia amd amd amd amd'.split(' '));
  assert.equal(html.match(/class="task duration"/g)?.length,4);
  for (const [,,card] of cards.slice(0,4)) {
    const candidates = rows.filter(r=>r.單位==='tokens/秒' && card.includes(r.顯示卡)
      && card.includes('<h3>'+r.模型+'</h3>') && card.includes(' · '+r.思考模式或生圖版本));
    assert.ok(candidates.length);
    const best = candidates.reduce((a,b)=>Number(b.實測值)>Number(a.實測值)?b:a);
    const format = (v,n)=>Number(v).toLocaleString(lang,{minimumFractionDigits:n,maximumFractionDigits:n});
    assert.deepEqual([...card.matchAll(/<td>([\d.]+) <small>/g)].map(m=>m[1]),
      [best.基準值,best.實測值].map(v=>format(v,1)));
    const times = [best.基準整題秒數,best.實測整題秒數].map(v=>format(v,2)+' '+sec);
    assert.ok(card.includes(times.join(' → ')));
  }
}
console.log('四語首頁生成速度與整題時間核對通過。');
