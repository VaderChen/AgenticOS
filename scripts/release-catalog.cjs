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
    if (Buffer.byteLength(body) > limit) throw Error('發行索引超過 OTA 用戶端的 1 MiB 限制');
    return body;
}
module.exports = {encodeCatalog};
