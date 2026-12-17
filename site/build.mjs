import { mkdir, copyFile, readFile, writeFile } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';
import MarkdownIt from 'markdown-it';
import { home } from './home.mjs';
import { benchmarks } from './benchmarks.mjs';

const root = new URL('../', import.meta.url);
const output = new URL('build/pages/', root);
const base = new URL('https://vaderchen.github.io/AgenticOS/');
const repository = 'https://github.com/VaderChen/AgenticOS/blob/main/';
const languages = [
  { lang: 'zh-Hant', label: '繁體中文', file: 'README.md', path: '', nav: '語言' },
  { lang: 'en', label: 'English', file: 'README.en.md', path: 'en/', nav: 'Language' },
  { lang: 'ja', label: '日本語', file: 'README.ja.md', path: 'ja/', nav: '言語' },
  { lang: 'ko', label: '한국어', file: 'README.ko.md', path: 'ko/', nav: '언어' },
];

await mkdir(output, { recursive: true });
await copyFile(new URL('assets/agenticos-mark.svg', root), new URL('mark.svg', output));
await copyFile(new URL('style.css', import.meta.url), new URL('style.css', output));

for (const file of ['voice.png','agenticos.mp4','agenticos.vtt']) {
  await copyFile(new URL(file, import.meta.url), new URL(file, output));
}

const source = await readFile(new URL('README.md', root), 'utf8');
const downloads = ['X64','ARM64'].map(arch => {
  const url = source.match(new RegExp('https://github[.]com/VaderChen/AgenticOS/releases/download/[a-zA-Z0-9.-]+/AgenticOS-'+arch+'-standard[.]iso'));
  if (!url) throw Error('找不到安裝映像 ' + arch);
  return url[0];
});
const icons = [
  'M12 2a3 3 0 0 0-3 3v7a3 3 0 0 0 6 0V5a3 3 0 0 0-3-3ZM5 10v2a7 7 0 0 0 14 0v-2M12 19v3M9 22h6',
  'M3 4h18v13H3zM3 8h18M12 17v4M8 21h8',
  'M3 6h5m4 0h9M3 18h9m4 0h5M10 4a2 2 0 1 0 0 4 2 2 0 1 0 0-4M14 16a2 2 0 1 0 0 4 2 2 0 1 0 0-4',
  'M3 18a10 10 0 1 1 18 0H3ZM12 15l5-6M5 13h1M8 8l1 1M12 6v1M18 13h1',
  'M10 17H4a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h14a2 2 0 0 1 2 2v2M6 21h4M9 17v4M15 10h6a1 1 0 0 1 1 1v9a1 1 0 0 1-1 1h-6a1 1 0 0 1-1-1v-9a1 1 0 0 1 1-1ZM17 18h2',
  'M7 7l-5 5 5 5M17 7l5 5-5 5M14 4l-4 16'
];
for (const page of languages) {
  const copy = home[page.lang];
  if (copy.features.length !== icons.length) throw Error(page.lang + ' 的特色與圖示數量不符');
  const markdown = new MarkdownIt();
  const escape = markdown.utils.escapeHtml;
  const desktop = await readFile(new URL(`desktop/${page.lang}.md`, import.meta.url), 'utf8');
  const heading = escape(desktop.match(/^# (.+)$/m)[1]);
  const guide = repository + page.file;
  const prefix = page.path ? '../' : './';
  function layout(file, content) {
    const links = languages.map(({ lang, label, path }) =>
      `<a href="${prefix}${path}${file}" lang="${lang}" hreflang="${lang}"${lang === page.lang ? ' aria-current="page"' : ''}>${label}</a>`
    ).join('\n');
    const alternates = languages.map(({ lang, path }) =>
      `<link rel="alternate" hreflang="${lang}" href="${new URL(path + file, base)}">`
    ).join('\n');
    return `<!doctype html>
<html lang="${page.lang}">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="description" content="${escape(copy.intro + " " + copy.sourceTitle)}">
<title>AgenticOS · ${file ? heading : escape(copy.title.replaceAll('\n',' '))}</title>
<link rel="canonical" href="${new URL(page.path + file, base)}">
${alternates}
<link rel="icon" href="${prefix}mark.svg" type="image/svg+xml">
<link rel="stylesheet" href="${prefix}style.css?v=11">
</head>
<body id="top">
<header>
<a class="brand" href="./"><img src="${prefix}mark.svg" alt="" width="36" height="36">AgenticOS</a>
<nav><a href="./#features">${copy.nav[0]}</a><a href="./#benchmarks">${copy.nav[1]}</a><a href="./#download">${copy.nav[2]}</a><a href="desktop.html"${file ? ' aria-current="page"' : ''}>${heading}</a></nav>
<nav class="languages" aria-label="${page.nav}">${links}</nav>
</header>
<main${file ? ' class="desktop-guide"' : ''}>
${content}
</main>
<footer><a href="https://github.com/VaderChen/AgenticOS">AgenticOS · GitHub ↗</a><a href="${repository}LICENSE">${copy.license} ↗</a><a href="#top">${copy.back} ↑</a></footer>
</body>
</html>
`;
  }
  const landing = `<section class="hero">
<div><h1>${copy.title.split('\n').map(escape).join('<br>')}</h1>
<p>${copy.intro}</p>
<div class="source-info">
<strong>${copy.sourceTitle}</strong>
${copy.sourceText}
</div>
<div class="actions"><a class="button" href="#download">${copy.get} ↓</a><a href="https://github.com/VaderChen/AgenticOS">${copy.sourceLink} ↗</a></div></div>
<figure>
<video controls playsinline preload="none" poster="${prefix}voice.png" width="1920" height="1080" aria-label="${copy.film}">
  <source src="${prefix}agenticos.mp4?v=2" type="video/mp4">
  <track kind="captions" srclang="zh-Hant" label="繁體中文 / English" src="${prefix}agenticos.vtt?v=2">
  ${copy.alt}
</video>
<figcaption>${copy.film} · <a href="${prefix}agenticos.mp4?v=2" download>MP4 ↓</a></figcaption>
</figure>
</section>
<section id="features" aria-label="${copy.nav[0]}">
${copy.features.map(([title,text],i)=>`<article><svg aria-hidden="true" width="26" height="26" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-linecap="round" stroke-linejoin="round" stroke-width="1.7"><path d="${icons[i]}"/></svg><h2>${title}</h2><p>${text}</p></article>`).join('')}
</section>
${benchmarks(page.lang)}
<section id="download"><h2>${copy.get}</h2>
<div class="actions">${downloads.map((url,i)=>`<a class="button" href="${url}">${copy.devices[i]} · ${i?'ISO':'x64 ISO'} ↓</a>`).join('')}
<a href="${guide}">${copy.nav[3]} ↗</a></div>
<p>${copy.extra}</p><div class="sources"><a href="${repository}ota/README.md">Lenovo Tab P10 ↗</a><a href="${repository}apple-app/${page.file}">${copy.apple} ↗</a></div>
</section>
`;
  const directory = new URL(page.path, output);
  await mkdir(directory, { recursive: true });
  await writeFile(new URL('index.html', directory), layout('', landing));
  await writeFile(new URL('desktop.html', directory), layout('desktop.html', markdown.render(desktop)));
}
console.log(fileURLToPath(output));
