'use strict';
const assert = require('node:assert/strict');
const {execFileSync} = require('node:child_process');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const {chromium, webkit} = require('playwright');

const [bin = 'target/debug/agenticos', output] = process.argv.slice(2);
const apps = JSON.parse(execFileSync(bin, ['--bundled-apps-json'], {maxBuffer: 32 << 20}));
const views = new Map(apps.map(a => [a.id, JSON.parse(a.package).view]));
const app = views.get('development.inference-report');
const names = ['classic', 'workbench', 'studio', 'midnight'];

// 使用 WebView 實際產生的主題，避免在測試中再複製一份色票。
function loadThemes() {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'aos-theme-'));
  const file = path.join(dir, 'css');
  try {
    execFileSync(process.env.CC || 'cc', ['-x', 'c', '-std=c11', '-o', file, '-'], {input: `
#include "linux/webview/theme-style.h"
int main(void) {
  char css[WEB_THEME_CSS_MAX];
  for (unsigned i=0; i<THEME_PRESET_COUNT; i++) {
    if (!web_theme_css(i, css, sizeof css)) return 1;
    puts(css);
  }
  return 0;
}`});
    return execFileSync(file, {encoding: 'utf8'}).trim().split('\n');
  } finally {
    fs.rmSync(file, {force: true});
    fs.rmdirSync(dir);
  }
}

function luminance(rgb) {
  const linear = rgb.match(/\d+/g).map(n => n / 255).map(
    x => x <= 0.04045 ? x / 12.92 : ((x + 0.055) / 1.055) ** 2.4);
  assert.equal(linear.length, 3, rgb);
  return linear[0] * 0.2126 + linear[1] * 0.7152 + linear[2] * 0.0722;
}

function checkCatalog() {
  let count = 0;
  for (const [id, view] of views) {
    const source = [view?.html, view?.script].join('\n');
    if (source.includes('var(--aos-on-accent,')) count++;
    for (const block of source.split(/[{}]/)) {
      if (/background(?:-color)?:\s*var\(--(?:accent|blue|calc-accent)\)/.test(block)) {
        assert.doesNotMatch(block, /(?:^|;)\s*color:\s*(white|#fff(?:fff)?)\b/i, id);
      }
    }
  }
  assert.ok(count > 0);
  console.log('使用主題按鈕前景色的內建項目', count);
}

(async () => {
  checkCatalog();
  const themes = loadThemes();
  assert.equal(themes.length, names.length);
  for (const engine of [chromium, webkit]) {
    const browser = await engine.launch(engine === webkit ? {executablePath: process.env.WEBKIT_BIN} : {});
    try {
      const page = await browser.newPage({locale: 'zh-TW', viewport: {width: 880, height: 650}});
      page.setDefaultTimeout(4000);
      await page.route('**/*', r => r.fulfill(r.request().url().endsWith('/app.js')
        ? {body: app.script, contentType: 'text/javascript; charset=utf-8'}
        : {body: app.html, contentType: 'text/html; charset=utf-8'}));
      await page.goto('https://theme.test/');
      for (const id of ['demo', 'pin', 'demo']) await page.click('#' + id);
      for (const [index, css] of themes.entries()) {
        for (const fallback of [true, false]) {
          const sheet = await page.addStyleTag({content: fallback ? css.split('@supports')[0] : css});
          const result = await page.locator('#copy').evaluate(button => {
            const style = getComputedStyle(button);
            const swatch = document.createElement('span');
            document.body.append(swatch);
            swatch.style.color = 'var(--aos-accent)';
            const accent = getComputedStyle(swatch).color;
            swatch.remove();
            return {enabled: !button.disabled, bg: style.backgroundColor, fg: style.color, accent};
          });
          assert.ok(result.enabled);
          assert.equal(result.bg, result.accent);
          const [dark, light] = [result.fg, result.bg].map(luminance).sort((a, b) => a - b);
          const ratio = (light + 0.05) / (dark + 0.05);
          console.log(engine.name(), names[index], fallback ? '相容' : '預設', result.fg, ratio.toFixed(2));
          assert.ok(ratio >= 4.5, JSON.stringify(result));
          if (output && !fallback) {
            await page.screenshot({path: path.join(output, engine.name() + '-' + names[index] + '.png')});
          }
          await sheet.evaluate(el => el.remove());
        }
      }
    } finally {
      await browser.close();
    }
  }
})().catch(e => { console.error(e); process.exitCode = 1; });
