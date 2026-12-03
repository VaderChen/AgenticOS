// 從發行索引產生 GitHub Release 的四語標準 ISO 連結。
const fs = require('node:fs');
const [catalog, id] = process.argv.slice(2);
const release = JSON.parse(fs.readFileSync(catalog, 'utf8')).releases.find(r => r.id === id);
if (!release) throw Error('找不到指定版本');
const languages = [
    ['繁體中文', '標準版 ISO', '安裝媒體'],
    ['English', 'Standard ISO', 'installation media'],
    ['日本語', '標準版 ISO', 'インストールメディア'],
    ['한국어', '표준 ISO', '설치 미디어'],
];
for (const [language, label, media] of languages) {
    console.log('## ' + language + '\n');
    for (const [arch, name] of [['x86_64', 'x64'], ['aarch64', 'ARM64']]) {
        const iso = release.installers.find(i => i.arch === arch && i.edition === 'standard');
        if (!iso || new URL(iso.url).protocol !== 'https:' || !iso.url.endsWith('.iso')) {
            throw Error('缺少標準 ISO 下載網址');
        }
        const version = iso.media_version && iso.media_version !== release.version
            ? ' (' + media + ' ' + iso.media_version + ')' : '';
        console.log('- [' + name + ' ' + label + version + '](' + iso.url + ')');
    }
    console.log();
}
