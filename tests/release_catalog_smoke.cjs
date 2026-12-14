const assert = require('node:assert/strict');
const {encodeCatalog} = require('../scripts/release-catalog.cjs');
const {releaseAssets} = require('../scripts/package-app-downloads.cjs');
const releases = Array.from({length:5}, (_,i) => ({
    version:'版本'+i, installers:[], packages:{}, repositories:{},
    applications:{catalog:{sha256:'目錄'+i}, index:{}, pages:[], apps:[
        {id:'office.calendar', revision:i+1, name:{'zh-TW':'日曆'},category:'office',
         source:{path:'source'+i},packages:[{path:'app'+i}],extra_sources:[]}
    ]}
}));
const full = encodeCatalog(releases);
const slim = JSON.parse(encodeCatalog(releases,Buffer.byteLength(full)-1));
assert.equal(slim.latest,'版本4');
assert.deepEqual(slim.releases.slice(1),releases.slice(1));
assert.equal(slim.releases[0].applications.apps[0].name,undefined);
assert.deepEqual(slim.releases.map(releaseAssets),releases.map(releaseAssets));
assert.equal(encodeCatalog(releases),full);
assert.throws(()=>encodeCatalog(releases,1),/1 MiB/);
console.log('五版索引、下載資產、最新目錄及大小限制通過');
