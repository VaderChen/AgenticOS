const assert = require('node:assert/strict');
const {validateAppRevisions} = require('../scripts/package-app-downloads.cjs');

function bundle(revision,sha256) {
    return {apps:[{id:'studio.paint',revision,packages:[{format:'aosapp',sha256}]}]};
}
const releases = [
    {sequence:3,applications:{apps:[]}},
    {sequence:2,applications:bundle(4,'b')},
    {sequence:1,applications:bundle(3,'a')},
    {sequence:0}
];
validateAppRevisions(bundle(1,'a'),[]);
validateAppRevisions(bundle(4,'b'),releases);
validateAppRevisions(bundle(5,'c'),releases);
assert.throws(()=>validateAppRevisions(bundle(4,'c'),releases),/studio\.paint/);
assert.throws(()=>validateAppRevisions(bundle(3,'a'),releases),/studio\.paint/);
console.log('OTA 應用程式版次、同版內容及降版檢查通過');
