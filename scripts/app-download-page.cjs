// 靜態的四語下載頁，所有連結都取自同一份版本索引。
const path = require('node:path').posix;

const languages = [
    {code:'zh-TW', page:'index.html', label:'繁體中文', title:'應用程式下載', app:'應用程式', download:'下載套件', source:'下載原始碼', language:'語言',
        categories:{productivity:'生產力',utilities:'工具',development:'開發',media:'影音',games:'遊戲',other:'其他'}},
    {code:'en', page:'en.html', label:'English', title:'Application downloads', app:'Application', download:'Download package', source:'Download source', language:'Languages',
        categories:{productivity:'Productivity',utilities:'Utilities',development:'Development',media:'Media',games:'Games',other:'Other'}},
    {code:'ja', page:'ja.html', label:'日本語', title:'アプリのダウンロード', app:'アプリ', download:'パッケージをダウンロード', source:'ソースをダウンロード', language:'言語',
        categories:{productivity:'生産性',utilities:'ユーティリティ',development:'開発',media:'メディア',games:'ゲーム',other:'その他'}},
    {code:'ko', page:'ko.html', label:'한국어', title:'앱 다운로드', app:'앱', download:'패키지 다운로드', source:'소스 다운로드', language:'언어',
        categories:{productivity:'생산성',utilities:'유틸리티',development:'개발',media:'미디어',games:'게임',other:'기타'}},
];
const escapes = {'&':'&amp;', '<':'&lt;', '>':'&gt;', '"':'&quot;', "'":'&#39;'};
const escape = value => String(value).replace(/[&<>"']/g, letter => escapes[letter]);
const size = bytes => bytes < 1024*1024
    ? `${(bytes/1024).toFixed(1)} KiB`
    : `${(bytes/1024/1024).toFixed(1)} MiB`;

function page(catalog, locale) {
    const local = asset => escape(path.relative(`releases/${catalog.id}/apps`, asset.path)
        .split('/').map(encodeURIComponent).join('/'));
    const nav = languages.map(item =>
        `<a href="${item.page}" lang="${item.code}" hreflang="${item.code}"${item === locale ? ' aria-current="page"' : ''}>${item.label}</a>`).join(' ');
    const rows = catalog.apps.map(app => {
        const translated = app.name[locale.code] ?? app.name.en;
        const label = escape(translated);
        const lang = !app.name[locale.code] && locale.code !== 'en' ? ' lang="en"' : '';
        const files = app.packages.map(file => {
            const action = file.arch === 'any' ? locale.download : `${locale.download} · ${file.arch.toUpperCase()}`;
            const description = `${action} · ${translated} · ${file.format}`;
            return `<li><a href="${local(file)}" download aria-label="${escape(description)}">${escape(action)}</a> <small>.${escape(file.format)} · ${size(file.size)}</small></li>`;
        }).join('');
        const sources = app.extra_sources.map(file =>
            `<li><a href="${local(file)}" download>${locale.source} · ${escape(file.name)}</a> <small>${size(file.size)}</small></li>`).join('');
        return `<tr><th scope="row"><span${lang}>${label}</span><small>${locale.categories[app.category] ?? locale.categories.other}</small></th>
<td><ul>${files}</ul></td><td><ul><li><a href="${local(app.source)}" download>${locale.source}</a> <small>${size(app.source.size)}</small></li>${sources}</ul></td></tr>`;
    }).join('\n');
    return `<!doctype html>
<html lang="${locale.code}">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>${locale.title} · AgenticOS</title>
<style>
:root{color-scheme:light dark;font:100%/1.55 system-ui,sans-serif}
body{margin:0;padding:clamp(.75rem,4vw,2rem)}
header,main{max-inline-size:56rem;margin-inline:auto}
nav{display:flex;flex-wrap:wrap;gap:.35rem 1rem}
a{display:inline-block;padding-block:.1875rem;overflow-wrap:anywhere}
:where(a):focus-visible{outline:2px solid LinkText;outline-offset:2px}
table{inline-size:100%;border-collapse:collapse;text-align:start}
caption{text-align:start;font-size:1.125rem;margin-block-end:.5rem}
th,td{text-align:start;padding:.45rem .5rem;border-block-end:1px solid GrayText;vertical-align:top}
tbody th small{display:block;font-weight:normal}
td ul{margin:0;padding-inline-start:1rem}
small{font-variant-numeric:tabular-nums}
</style>
</head>
<body>
<header><nav aria-label="${locale.language}">${nav}</nav></header>
<main>
<h1>${locale.title}</h1>
<table>
<caption>AgenticOS ${escape(catalog.version)}</caption>
<thead><tr><th scope="col">${locale.app}</th><th scope="col">${locale.download}</th><th scope="col">${locale.source}</th></tr></thead>
<tbody>${rows}</tbody>
</table>
</main>
</body>
</html>
`;
}

module.exports = {languages, page};
