'use strict';

// 只連到隔離測試機轉送的本機 CDP 連接埠。每輪使用空白瀏覽器環境。
const { chromium } = require('playwright');
const sites = [
  'https://www.google.com/',
  'https://en.wikipedia.org/wiki/Web_browser',
  'https://www.rust-lang.org/',
  'https://developer.mozilla.org/en-US/docs/Web/CSS'
];

async function measure(page, url, sustained) {
  const response = await page.goto(url, { waitUntil: 'load', timeout: 15000 });
  if (!response?.ok()) throw Error('HTTP ' + response?.status());
  await page.waitForFunction(() => performance.getEntriesByName('first-contentful-paint').length &&
    document.body?.innerText.trim().length, null, { timeout: 5000 });
  const metrics = await page.evaluate(async sustained => {
    const nav = performance.getEntriesByType('navigation')[0];
    const fcp = performance.getEntriesByName('first-contentful-paint')[0].startTime;
    const max = Math.min(1800, document.scrollingElement.scrollHeight - innerHeight);
    const intervals = [];
    let last, distance = 0;
    if (max > 0) {
      const start = performance.now();
      const frames = sustained ? 80 : 45;
      for (let i = 0; sustained ? performance.now() - start < 12000 : i <= 90; i++) {
        const now = await new Promise(requestAnimationFrame);
        if (i) intervals.push(now - last);
        last = now;
        const phase = i % (2 * frames);
        scrollTo({ top: max * (1 - Math.abs(phase - frames) / frames), behavior: 'instant' });
        distance = Math.max(distance, scrollY);
      }
    }
    intervals.sort((a, b) => a - b);
    return { ttfb_ms: Math.round(nav.responseStart), fcp_ms: Math.round(fcp),
      load_ms: Math.round(nav.loadEventEnd), scroll_px: distance,
      raf_samples: intervals.length,
      raf_over_25_ms: intervals.filter(ms => ms > 25).length,
      raf_max_ms: intervals.length ? +intervals.at(-1).toFixed(1) : null,
      raf_p95_ms: intervals.length ? +intervals[Math.ceil(intervals.length * 0.95) - 1].toFixed(1) : null };
  }, sustained);
  console.log(JSON.stringify({ url, status: response.status(), ...metrics }));
  if (url !== sites[0] && !metrics.scroll_px) throw Error('頁面沒有實際捲動');
}

// 只觀察 Agent 已開啟的分頁，不另行導覽補足結果。
async function verifyTabs(context) {
  const expected = sites.slice(1).map(url => new URL(url).hostname.replace(/^www\./, '')).sort();
  let last = [];
  for (let i = 0; i < 100; i++) {
    const pages = context.pages();
    if (pages.length) {
      last = await Promise.all(pages.map(page => page.evaluate(() => ({
        host: location.hostname.replace(/^www\./, ''),
        status: performance.getEntriesByType('navigation')[0]?.responseStatus,
        chars: document.body?.innerText.trim().length || 0
      })).catch(() => null)));
      if (last.length === expected.length && last.every(row => row?.status === 200 && row.chars > 100)
          && last.map(row => row.host).sort().join(',') === expected.join(',')) {
        console.log(JSON.stringify(last));
        return;
      }
    }
    await new Promise(resolve => setTimeout(resolve, 50));
  }
  throw Error('分頁或網站回覆未符合預期 ' + JSON.stringify(last));
}

// 只檢查桌面送出 F5 後的新導覽，避免用 Playwright 代為重載。
async function verifyReload(context) {
  for (let i = 0; i < 160; ++i) {
    for (const page of context.pages()) {
      if (page.url() !== sites[1]) continue;
      const result = await page.evaluate(() => {
        const nav = performance.getEntriesByType('navigation')[0];
        return { type: nav?.type, status: nav?.responseStatus, title: document.title,
          chars: document.body?.innerText.trim().length || 0 };
      }).catch(() => null);
      if (result?.type === 'reload' && result.status === 200 && result.chars > 100) {
        console.log(JSON.stringify(result));
        return;
      }
    }
    await new Promise(resolve => setTimeout(resolve, 50));
  }
  throw Error('未收到 F5 重新載入完成的網頁');
}

async function verifyMiddle(context) {
  const page = context.pages()[0] || await context.waitForEvent('page', {timeout: 5000});
  await page.waitForURL(sites[1], {waitUntil: 'domcontentloaded', timeout: 5000});
  const target = 'https://en.wikipedia.org/wiki/World_Wide_Web';
  // 將真實連結置於畫面中央，容許 Chrome 工具列與縮放差異。按鍵由桌面通道送出。
  await page.evaluate(url => {
    const link = Array.from(document.links).find(a => a.href === url);
    if (!link) throw Error('找不到 Wikipedia 的測試連結');
    document.body.append(link);
    link.style.cssText = 'position:fixed;inset:20%;display:block;z-index:2147483647;background:white';
  }, target);
  const tab = await context.waitForEvent('page', {timeout: 7000});
  await tab.waitForURL(target, {waitUntil:'domcontentloaded', timeout:5000});
  const status = await tab.evaluate(() => performance.getEntriesByType('navigation')[0]?.responseStatus);
  if (status !== 200 || page.url() !== sites[1] || context.pages().length !== 2 ||
      !await page.evaluate(() => document.visibilityState === 'visible'))
    throw Error('中鍵未保留原分頁或新分頁載入失敗');
  console.log(JSON.stringify({target, status, background:true}));
}

// 以播放器計數核對實際進度。桌面重繪通知與影片幀數分開統計。
async function verifyVideo(page, url) {
  if (new URL(url).protocol !== 'https:') throw Error('請使用公開 HTTPS 影片');
  const devtools = await page.context().newCDPSession(page);
  const players = new Map();
  devtools.on('Media.playerPropertiesChanged', ({ playerId, properties }) => {
    const record = players.get(playerId) || {};
    for (const {name, value} of properties) {
      if (name === 'kVideoDecoderName' || name === 'kIsPlatformVideoDecoder') record[name] = value;
    }
    players.set(playerId, record);
  });
  await devtools.send('Media.enable');
  await page.goto(url, {waitUntil: 'commit', timeout: 20000});
  const video = page.locator('video').first();
  await video.waitFor({state: 'visible', timeout: 20000});
  await video.evaluate(v => { v.muted = true; v.play().catch(() => {}); });
  await page.waitForFunction(() => {
    const v = document.querySelector('video');
    return v && !v.paused && v.currentTime > 1.5 && v.videoWidth;
  }, null, {timeout: 20000});
  const result = await video.evaluate(async v => {
    await v.requestFullscreen().catch(() => {});
    await new Promise(resolve => setTimeout(resolve, 1000));
    const start = v.getVideoPlaybackQuality();
    const position = v.currentTime;
    const size = [v.videoWidth, v.videoHeight];
    const t = performance.now();
    await new Promise(resolve => setTimeout(resolve, 9000));
    const end = v.getVideoPlaybackQuality();
    return {size, stable: v.isConnected && size[0] === v.videoWidth && size[1] === v.videoHeight,
      elapsed_ms: Math.round(performance.now() - t), played_s: v.currentTime - position,
      frames: end.totalVideoFrames - start.totalVideoFrames,
      dropped: end.droppedVideoFrames - start.droppedVideoFrames};
  });
  console.log(JSON.stringify({...result, decoders: [...players.values()].filter(p => p.kVideoDecoderName)}));
  if (!result.stable || result.frames <= 0 || result.dropped < 0 ||
      Math.abs(result.played_s - result.elapsed_ms / 1000) > 0.5)
    throw Error('播放中斷、跳轉或解析度改變，請重新取樣');
}

async function main() {
  const port = Number(process.argv[2]);
  if (!Number.isInteger(port) || port < 1 || port > 65535)
    throw Error('請指定測試機的 CDP 轉送連接埠');
  const browser = await chromium.connectOverCDP('http://127.0.0.1:' + port, { timeout: 5000 });
  try {
    if (process.argv[3] === '--video') {
      const context = await browser.newContext({ viewport: null });
      try {
        await verifyVideo(await context.newPage(), process.argv[4] || 'https://media.w3.org/2010/05/sintel/trailer.mp4');
      } finally { await context.close(); }
      return;
    }
    if (process.argv[3] === '--performance') {
      const context = browser.contexts()[0];
      let page;
      for (let i = 0; i < 100 && !page; ++i) {
        page = context.pages().find(tab => tab.url() === sites[1]);
        if (!page) await new Promise(resolve => setTimeout(resolve, 40));
      }
      if (!page) throw Error('未找到測試分頁');
      await page.waitForLoadState('domcontentloaded', {timeout: 4000});
      const result = await page.evaluate(async () => {
        const status = performance.getEntriesByType('navigation')[0]?.responseStatus;
        const start = performance.now();
        let distance = 0;
        let frames = 0;
        while (performance.now() - start < 3600) {
          await new Promise(requestAnimationFrame);
          const phase = frames++ % 200;
          scrollTo({top: 18 * Math.min(phase, 200 - phase), behavior: 'instant'});
          distance = Math.max(distance, scrollY);
        }
        return {status, distance, frames};
      });
      console.log(JSON.stringify(result));
      if (result.status !== 200 || result.distance < 1000) throw Error('未完成實際頁面捲動');
      return;
    }
    if (process.argv[3] === '--middle') {
      await verifyMiddle(browser.contexts()[0]);
      return;
    }
    if (process.argv[3] === '--reload') {
      await verifyReload(browser.contexts()[0]);
      return;
    }
    if (process.argv[3] === '--tabs') {
      await verifyTabs(browser.contexts()[0]);
      return;
    }
    const context = await browser.newContext({ viewport: null });
    try {
      let page = await context.newPage();
      const sustained = process.argv[3] === '--scroll';
      for (const url of sustained ? sites.slice(1) : sites) {
        try { await measure(page, url, sustained); }
        catch (error) {
          console.error(url, error.message);
          process.exitCode = 1;
          // 避免上一站延遲載入的錯誤頁打斷下一站導覽。
          if (url !== sites.at(-1)) {
            const failed = page;
            page = await context.newPage();
            await failed.close();
          }
        }
      }
    } finally { await context.close(); }
  } finally { await browser.close(); }
}
main().catch(error => { console.error(error.message); process.exitCode = 1; });
