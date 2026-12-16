// 保留五版的所有下載路徑、簽章覆蓋的雜湊及版次。舊版的多語名稱可由該版 App 目錄取得。
function encodeCatalog(releases, limit = 1024 * 1024) {
    const rows = structuredClone(releases);
    const latest = rows.at(-1).version;
    const encode = () => JSON.stringify({schema_version:1, latest, releases:rows}) + '\n';
    let body = encode();
    for (const release of rows.slice(0, -1)) {
        if (Buffer.byteLength(body) <= limit) break;
        if (!release.applications?.catalog?.sha256) continue;
        for (const app of release.applications.apps) {
            delete app.name;
            delete app.category;
            if (app.extra_sources?.length === 0) delete app.extra_sources;
        }
        body = encode();
    }
    // 舊版 App 的完整網址仍在該版簽章涵蓋的下載目錄中。
    // 僅省略可從同站目錄還原的冗餘網址，保留相對路徑、大小及 SHA-256。
    for (const {applications} of rows.slice(0, -1)) {
        if (Buffer.byteLength(body) <= limit) break;
        const catalog = applications?.catalog;
        if (!catalog?.sha256 || !catalog.path || !catalog.url?.endsWith(catalog.path)) continue;
        const base = catalog.url.slice(0, -catalog.path.length);
        if (!base.startsWith('https://') || !base.endsWith('/')) continue;
        for (const app of applications.apps) {
            for (const file of [app.source, ...app.packages]) {
                if (file.sha256 && file.path && file.url === base + file.path) delete file.url;
            }
        }
        body = encode();
    }
    // 舊版系統套件由 OTA 用戶端依 path 下載。保留索引網址以還原同站的套件網址。
    for (const row of rows.slice(0, -1)) {
        if (Buffer.byteLength(body) <= limit) break;
        for (const [arch, files] of Object.entries(row.packages ?? {})) {
            const index = row.repositories?.[arch];
            if (!index?.sha256 || !index.path || !index.url?.endsWith(index.path)) continue;
            const base = index.url.slice(0, -index.path.length);
            if (!base.startsWith('https://') || !base.endsWith('/')) continue;
            for (const file of files) {
                if (file.sha256 && file.path && file.url === base + file.path) delete file.url;
            }
        }
        body = encode();
    }
    if (Buffer.byteLength(body) > limit) throw Error('發行索引超過 OTA 用戶端的 1 MiB 限制');
    return body;
}
module.exports = {encodeCatalog};
