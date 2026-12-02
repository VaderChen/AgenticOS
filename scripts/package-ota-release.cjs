// 將兩種架構的已簽章元件和安裝 ISO 整理到不可變的版本目錄。
const fs = require('node:fs/promises');
const {createReadStream} = require('node:fs');
const {createHash} = require('node:crypto');
const {execFileSync} = require('node:child_process');
const path = require('node:path');

const [version, rev, kernels, boards, target, previous] = process.argv.slice(2);
const sequence = Number(rev);
const safe = /^[a-zA-Z0-9][a-zA-Z0-9_.-]*$/;
const keys = path.resolve(process.env.AGENTICOS_PACKAGE_KEYS || 'build/host/installer/sign');
async function digest(file) {
    const h = createHash('sha256');
    for await (const part of createReadStream(file)) h.update(part);
    return h.digest('hex');
}
async function run() {
    if (!target || !safe.test(version) || !Number.isSafeInteger(sequence) || sequence < 1)
        throw Error('用法：node scripts/package-ota-release.cjs 版本 序號 核心目錄 板級套件目錄 輸出目錄 [前一版 versions.json]');
    const origin = (await fs.readFile('linux/installer/release-url','utf8')).trim();
    if (new URL(origin).protocol !== 'https:' || !origin.endsWith('/')) throw Error('發行站台必須為 HTTPS 目錄');
    const root = path.resolve(target), releases = path.join(root, 'releases');
    await fs.mkdir(releases, {recursive:true});
    const final = path.join(releases, version);
    const work = await fs.mkdtemp(path.join(releases, '.staging-'));
    if(previous)execFileSync('openssl',['dgst','-sha256','-verify','build/host/installer/trust/package.rsa.pub','-signature',previous+'.sig',previous],{stdio:'inherit'});
    const previousCatalog = previous ? JSON.parse(await fs.readFile(previous,'utf8')) : {schema_version:1, releases:[]};
    if (previousCatalog.schema_version !== 1 || previousCatalog.releases.some(r => r.version === version || r.sequence >= sequence))
        throw Error('版本或序號未遞增');
    for(const r of previousCatalog.releases){
        const entries=[...r.installers,...Object.values(r.packages).flat(),...Object.values(r.repositories)];
        for(const entry of entries){
            if(!entry.path.split('/').every(part=>safe.test(part)))throw Error('既有版本路徑不符');
            entry.url=origin+entry.path;
        }
    }
    const release = {version, sequence, installers:[], packages:{}, repositories:{}};
    async function add(input, dir) {
        const name = path.basename(input);
        if (!safe.test(name)) throw Error('資源檔名無效');
        const folder = path.join(work,dir);
        await fs.mkdir(folder,{recursive:true});
        const dst=path.join(folder,name);
        if(path.resolve(input)!==dst){
            try{await fs.link(input,dst);} catch(e){if(e.code!=='EXDEV')throw e;await fs.copyFile(input,dst,1);}
        }
        const relative='releases/'+version+'/'+dir+'/'+name;
        return {path:relative,url:origin+relative,size:(await fs.stat(dst)).size,sha256:await digest(dst)};
    }
    try {
        const versions=(await fs.readFile('linux/installer/versions.tsv','utf8')).split('\n').filter(s=>s && !s.startsWith('#')).map(s=>s.split(/\s+/));
        for(const [arch,flavor] of [['aarch64','ARM64'],['x86_64','X64']]){
            const dir='repository/'+arch;
            const pkgs=release.packages[arch]=[];
            for(const [component,v] of versions){
                const name='agenticos-'+component;
                const kind=component==='desktop'?'ui':component==='network'?'tools':'optional';
                const input=path.join('dist/InstallerSource',dir,name+'-'+v+'.apk');
                pkgs.push({kind,name,version:v,...await add(input,dir)});
            }
            const files=await fs.readdir(path.join(kernels,arch));
            for(const name of ['linux-lts','linux-virt']){
                const matches=files.filter(f=>f.startsWith(name+'-') && f.endsWith('.apk'));
                if(matches.length!==1)throw Error(arch+' 核心版本不明確 '+name);
                const f=matches[0],v=f.slice(name.length+1,-4);
                pkgs.push({kind:'kernel',name,version:v,...await add(path.join(kernels,arch,f),dir)});
            }
            if(arch==='aarch64'){
                const matches=(await fs.readdir(boards)).filter(f=>/^TB-X705F-[1-9]\d*\.aos$/.test(f));
                if(matches.length!==1)throw Error('板級套件版本不明確');
                const f=matches[0],v=f.match(/-(\d+)\.aos$/)[1];
                pkgs.push({kind:'board-kernel',name:'tb-x705f-boot',board:'TB-X705F',version:v,...await add(path.join(boards,f),'boards/TB-X705F')});
            }
            // 僅收錄本次發布的 APK，套件檔案與索引皆交由 apk 驗章。
            execFileSync('docker',['run','--rm','--platform',arch==='aarch64'?'linux/arm64':'linux/amd64',
                '-v',path.join(work,dir)+':/repo','-v',keys+':/sign:ro','-v',path.resolve('build/host/installer/trust/package.rsa.pub')+':/etc/apk/keys/package.rsa.pub:ro',
                'alpine:3.24.4','sh','-ec','cd /repo; apk verify *.apk >/dev/null; apk mkndx --sign-key /sign/package.rsa -o Packages.adb *.apk; apk verify Packages.adb'],{stdio:'inherit'});
            release.repositories[arch]=await add(path.join(work,dir,'Packages.adb'),dir);
            for(const edition of ['standard','development']){
                const iso='AgenticOS-'+flavor+'-'+edition+'.iso';
                release.installers.push({arch,edition,...await add(path.join('dist',iso),'installer/'+flavor+'/'+edition)});
            }
        }
        const catalog={schema_version:1,latest:version,releases:[...previousCatalog.releases,release]};
        const json=path.join(work,'versions.json'),sig=json+'.sig';
        await fs.writeFile(json,JSON.stringify(catalog,null,2)+'\n',{flag:'wx'});
        execFileSync('openssl',['dgst','-sha256','-sign',path.join(keys,'package.rsa'),'-out',sig,json]);
        execFileSync('openssl',['dgst','-sha256','-verify','build/host/installer/trust/package.rsa.pub','-signature',sig,json],{stdio:'inherit'});
        await fs.chmod(work,0o755);
        await fs.rename(work,final);
        console.log(final);
    } finally {
        await fs.rm(work,{recursive:true,force:true});
    }
}
run().catch(e=>{console.error(e.message);process.exitCode=1;});
