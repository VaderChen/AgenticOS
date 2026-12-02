const assert = require('node:assert/strict');
const {current, parse, fromTime} = require('../scripts/release-version.cjs');
assert.equal(fromTime(new Date('2025-12-31T16:04:00Z')), '0.26.0101 build 0004');
assert.equal(parse('0.24.0229 build 0001').apk, '0.24.0229.0001-r0');
for (const bad of ['0.26.0229 build 1200','0.26.1202 build 2400','0.26.1202 build 1260','0.26.1202 build 532'])
    assert.throws(() => parse(bad));
assert.ok(parse('0.26.1203 build 0000').sequence > parse('0.26.1202 build 2359').sequence);
assert.equal(parse(current().display).id, current().id);
console.log('台北跨年、午夜、閏日、非法版號與 OTA 順序驗證通過');
