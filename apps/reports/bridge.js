'use strict';
// 報表與測試台共用同一個受限的本機請求通道。
const $ = id => document.getElementById(id);
const host = window.webkit?.messageHandlers?.documentEditor;
const encoder = new TextEncoder();
const size = text => encoder.encode(text).byteLength;
const node = (tag, text) => {
  const item = document.createElement(tag);
  if (text !== undefined) item.textContent = text;
  return item;
};
let seq = 0, busy = false, jsonText = '', tsv = '';
function status(message, error = false) {
  $('status').textContent = message;
  $('status').dataset.error = String(error);
}
async function request(method, params) {
  const id = ++seq;
  // 測試台保留 JSON 原文，避免 JS 重新編碼時改變大整數。
  const raw = typeof params === 'string' ? params : JSON.stringify(params);
  const body = '{"jsonrpc":"2.0","id":' + id + ',"method":"' + method + '","params":' + raw + '}';
  if (size(body) > 262144) throw Error('請求超過 256 KiB。');
  if (!host) throw Error('請從 AgenticOS 應用程式庫開啟此工具。');
  const reply = await host.postMessage('analysis\n' + body);
  if (typeof reply !== 'string' || !reply.startsWith('{')) throw Error('請回到已解鎖的前景視窗再試一次。');
  const rpc = JSON.parse(reply);
  if (rpc.jsonrpc !== '2.0' || rpc.id !== id) throw Error('回應識別碼不符。');
  if (rpc.error) throw Error(rpc.error.message);
  if (rpc.result.isError) throw Error(rpc.result.content[0].text);
  return rpc.result;
}
function reset() {
  jsonText = tsv = '';
  for (const id of ['summary','rows','columns','json']) $(id).replaceChildren();
  for (const id of ['summary','results','detail','nav']) $(id).hidden = true;
  $('empty').hidden = false;
  $('detail').open = false;
  $('copy').disabled = $('tsv').disabled = true;
  $('size').textContent = size($('data').value).toLocaleString() + ' B';
  $('demo').disabled = Boolean($('data').value);
  status('');
}
function show(result, metrics, caption, labels, rows, bars = [], note = false) {
  jsonText = JSON.stringify(result, null, 2);
  $('summary').replaceChildren(...Object.entries(metrics).map(([name,value]) => {
    const pair = node('div');
    pair.append(node('dt',name),node('dd',value));
    return pair;
  }));
  $('caption').textContent = caption;
  $('columns').replaceChildren(...labels.map(label => {
    const th = node('th',label);
    th.scope = 'col';
    return th;
  }));
  $('rows').replaceChildren(...rows.map((values, index) => {
    const row = node('tr');
    values.forEach((text,i) => {
      const cell = node(i ? 'td' : 'th',text);
      if (i) cell.dataset.label = labels[i];
      else {
        cell.scope = 'row';
        if (bars.length) {
          const track = node('div'), bar = node('i');
          track.className = 'bar';
          track.setAttribute('aria-hidden','true');
          bar.style.width = Math.max(0,Math.min(100,bars[index])) + '%';
          track.append(bar);
          cell.append(track);
        }
      }
      if (note && i === values.length-1) cell.className = 'note';
      row.append(cell);
    });
    return row;
  }));
  // 首欄始終當成文字，避免試算表把分類或檔名解讀成公式。
  tsv = rows.length ? [labels,...rows.map(([label,...data])=>["'"+label,...data])]
    .map(row=>row.map(v=>String(v).replace(/[\r\n\t]/g,' ')).join('\t')).join('\n') : '';
  $('empty').hidden = true;
  for (const id of ['summary','results','detail']) $(id).hidden = false;
  $('results').scrollTop = $('results').scrollLeft = 0;
  $('json').textContent = jsonText;
  $('copy').disabled = size(jsonText)>16384;
  $('tsv').disabled = !tsv || size(tsv)>16384;
}
async function task(work) {
  if (busy) return;
  busy = true;
  $('form').setAttribute('aria-busy','true');
  const focused = document.activeElement;
  const controls = document.querySelectorAll('button:enabled,textarea,input,select');
  for (const control of controls) control.disabled = true;
  try {
    await work();
  } catch (err) {
    status(err.message, true);
  } finally {
    busy = false;
    $('form').setAttribute('aria-busy','false');
    for (const control of controls) control.disabled = false;
    $('demo').disabled = Boolean($('data').value);
    $('copy').disabled = !jsonText || size(jsonText)>16384;
    $('tsv').disabled = !tsv || size(tsv)>16384;
    $('prev').disabled = $('prev').dataset.enabled !== 'true';
    $('next').disabled = $('next').dataset.enabled !== 'true';
    if (focused && document.activeElement === document.body) {
      const target = focused.disabled ? $('data') : focused;
      target.focus({preventScroll:true});
    }
  }
}
for (const id of ['tsv','copy']) $(id).onclick = () => task(async () => {
  if (await host?.postMessage('clip\n' + (id==='tsv' ? tsv : jsonText)) !== 'OK') throw Error('無法複製，請確認視窗在前景。');
  status('已複製本頁' + (id==='tsv' ? '表格。' : ' JSON。'));
});
function setup(example, run) {
  $('clear').onclick = () => {
    $('form').reset();
    reset();
    $('data').focus();
  };
  $('demo').onclick = () => {
    $('form').reset();
    $('data').value = example;
    reset();
    $('form').requestSubmit();
  };
  $('form').oninput = reset;
  $('form').onsubmit = event => {
    event.preventDefault();
    task(run);
  };
  $('data').onkeydown = event => {
    if (!event.isComposing && event.key==='Enter' && (event.ctrlKey || event.metaKey)) {
      event.preventDefault();
      $('form').requestSubmit();
    }
  };
  reset();
}
