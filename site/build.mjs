import { mkdir, copyFile, readFile, writeFile } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';
import MarkdownIt from 'markdown-it';
import GithubSlugger from 'github-slugger';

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

for (const page of languages) {
  const md = new MarkdownIt();
  const slugger = new GithubSlugger();
  const escape = md.utils.escapeHtml;
  const source = await readFile(new URL(page.file, root), 'utf8');
  // README 的標誌、網頁版按鈕及語言列由網站自己的頁首取代。
  const navEnd = source.match(/^\[繁體中文\]\(README\.md\).*\n\n/m);
  if (!navEnd) throw Error('找不到 README 語言列：' + page.file);
  const tokens = md.parse(source.slice(navEnd.index + navEnd[0].length), {});
  for (const [index, token] of tokens.entries()) {
    if (token.type === 'heading_open') token.attrSet('id', slugger.slug(tokens[index + 1].content));
    for (const child of token.children ?? []) {
      if (child.type !== 'link_open') continue;
      const href = child.attrGet('href');
      if (!href.startsWith('#') && !URL.canParse(href)) child.attrSet('href', repository + href);
    }
  }
  const summary = tokens.find(token => token.type === 'inline').content;
  const prefix = page.path ? '../' : './';
  const links = languages.map(({ lang, label, path }) =>
    `<a href="${prefix}${path}" lang="${lang}" hreflang="${lang}"${lang === page.lang ? ' aria-current="page"' : ''}>${label}</a>`
  ).join('\n');
  const alternates = languages.map(({ lang, path }) =>
    `<link rel="alternate" hreflang="${lang}" href="${new URL(path, base)}">`
  ).join('\n');
  const html = `<!doctype html>
<html lang="${page.lang}">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="description" content="${escape(summary)}">
<title>AgenticOS · ${page.label}</title>
<link rel="canonical" href="${new URL(page.path, base)}">
${alternates}
<link rel="icon" href="${prefix}mark.svg" type="image/svg+xml">
<link rel="stylesheet" href="${prefix}style.css">
</head>
<body>
<header><img src="${prefix}mark.svg" alt="" width="46" height="46">
<nav aria-label="${page.nav}">${links}</nav></header>
<main><h1>AgenticOS</h1>
${md.renderer.render(tokens, md.options, {})}
</main>
</body>
</html>
`;
  const directory = new URL(page.path, output);
  await mkdir(directory, { recursive: true });
  await writeFile(new URL('index.html', directory), html);
}
console.log(fileURLToPath(output));
