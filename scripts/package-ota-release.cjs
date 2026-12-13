// 將兩種架構的已簽章元件和安裝 ISO 整理到不可變的版本目錄。
const fs = require('node:fs/promises');
const {createReadStream} = require('node:fs');
const {createHash} = require('node:crypto');
const {execFileSync} = require('node:child_process');
const path = require('node:path');

const {current, parse} = require('./release-version.cjs');
const {packageAppDownloads, releaseAssets, validateAppRevisions} = require('./package-app-downloads.cjs');
const [kernels, boards, target, previous] = process.argv.slice(2);
const {display: version, id, apk, sequence} = current();
const safe = /^[a-zA-Z0-9][a-zA-Z0-9_.+-]*$/;
const keys = path.resolve(process.env.AGENTICOS_PACKAGE_KEYS || 'build/host/installer/sign');
async function digest(file) {
    const h = createHash('sha256');
    for await (const part of createReadStream(file)) h.update(part);
    return h.digest('hex');
}
function packageAppleDesktop(repository, packages, stage) {
    const names=['agenticos-desktop','agenticos-fonts'].map(name=>{
        const asset=packages.find(pkg=>pkg.name===name);
        if(!asset) throw Error('缺少 Apple 桌面更新套件 '+name);
        return path.basename(asset.path);
    });
    execFileSync('docker',['run','--rm','--network','none','--platform','linux/arm64',
        '-v',repository+':/repo:ro','-v',stage+':/out',
        '-v',path.resolve('build/host/installer/trust/package.rsa.pub')+':/etc/apk/keys/package.rsa.pub:ro',
        'alpine:3.24.4','sh','-ec',
        'set -o pipefail; cd /repo; mkdir /tmp/root; apk verify "$@"; apk extract --no-chown --destination /tmp/root "$@"; '+
        'cd /tmp/root; tar -cf - etc/agenticos/version opt/agenticos usr/share | gzip -n >/out/agenticos-arm64.tar.gz',
        'apple-desktop',...names],{stdio:'inherit'});
}
async function run() {
    if (!target || process.argv.length > 6)
        throw Error('用法：node scripts/package-ota-release.cjs 核心目錄 板級套件目錄 輸出目錄 [前一版 versions.json]');
    const origin = (await fs.readFile('linux/installer/release-url','utf8')).trim();
    if (new URL(origin).protocol !== 'https:' || !origin.endsWith('/')) throw Error('發行站台必須為 HTTPS 目錄');
    const root = path.resolve(target), releases = path.join(root, 'releases');
    await fs.mkdir(releases, {recursive:true});
    const final = path.join(releases, id);
    const work = await fs.mkdtemp(path.join(releases, '.staging-'));
    if(previous)execFileSync('openssl',['dgst','-sha256','-verify','build/host/installer/trust/package.rsa.pub','-signature',previous+'.sig',previous],{stdio:'inherit'});
    const previousCatalog = previous ? JSON.parse(await fs.readFile(previous,'utf8')) : {schema_version:1, releases:[]};
    if (previousCatalog.schema_version !== 1 || previousCatalog.releases.some(r => r.version === version || r.sequence >= sequence))
        throw Error('版本或序號未遞增');
    for(const r of previousCatalog.releases){
        for(const entry of releaseAssets(r)){
            if(!entry.path.split('/').every(part=>safe.test(part)))throw Error('既有版本路徑不符');
            entry.url=origin+entry.path;
        }
    }
    const release = {version, id, sequence, installers:[], packages:{}, repositories:{}};
    async function add(input, dir, name = path.basename(input)) {
        if (!safe.test(name)) throw Error('資源檔名無效');
        const folder = path.join(work,dir);
        await fs.mkdir(folder,{recursive:true});
        const dst=path.join(folder,name);
        if(path.resolve(input)!==dst){
            try{await fs.link(input,dst);} catch(e){if(e.code!=='EXDEV')throw e;await fs.copyFile(input,dst,1);}
        }
        const relative='releases/'+id+'/'+dir+'/'+name;
        return {path:relative,url:origin+relative,size:(await fs.stat(dst)).size,sha256:await digest(dst)};
    }
    try {
        release.applications = await packageAppDownloads(work,version,id,add);
        validateAppRevisions(release.applications,previousCatalog.releases);
        const versions=(await fs.readFile('linux/installer/versions.tsv','utf8')).split('\n').filter(s=>s && !s.startsWith('#')).map(s=>s.split(/\s+/));
        const admin=(await fs.readFile('linux/installer/admin/versions.tsv','utf8')).split('\n').filter(s=>s && !s.startsWith('#')).map(s=>s.split(/\s+/));
        const graphics=(await fs.readFile('linux/installer/graphics-apk.tsv','utf8'))
            .split('\n').filter(line=>line && !line.startsWith('#')).map(line=>{
                const [id,arch,device,drivers,packages,...extra]=line.split('\t');
                if(!/^[a-z][a-z0-9-]*$/.test(id) || !['any','x86_64','aarch64'].includes(arch) ||
                   !device || !drivers || extra.length ||
                   !packages || !packages.split(' ').every(name=>/^[a-z][a-z0-9._+-]*$/.test(name)))
                    throw Error('圖形套件設定無效');
                return {id,arch,packages};
            });
        if(new Set(graphics.map(profile=>profile.id)).size!==graphics.length)
            throw Error('重複的圖形套件設定');
        for(const [arch,flavor] of [['aarch64','ARM64'],['x86_64','X64']]){
            const dir='repository/'+arch;
            const platform=arch==='aarch64'?'linux/arm64':'linux/amd64';
            const pkgs=release.packages[arch]=[];
            for(const [component,pinned,packageArch] of versions){
                if(packageArch && packageArch!==arch) continue;
                const v=pinned==='@build'?apk:pinned;
                const name='agenticos-'+component;
                const kind=['desktop','fonts'].includes(component)?'ui':component==='network'?'tools':'optional';
                const input=path.join('dist/InstallerSource',dir,name+'-'+v+'.apk');
                pkgs.push({kind,name,version:v,...await add(input,dir)});
            }
            for(const [name,version] of admin){
                const input=path.join('dist/InstallerSource',dir,name+'-'+version+'.apk');
                pkgs.push({kind:'tools',name,version,...await add(input,dir)});
            }
            // 共享的圖形相依項只存一份，記下所有會用到它的硬體設定。
            const drivers=graphics.filter(profile=>profile.arch==='any'||profile.arch===arch);
            const dependencies=await fs.mkdtemp(path.join(work,'.dependencies-'));
            try {
                const previousRepo=path.resolve(kernels,arch);
                const reuse=await fs.stat(path.join(previousRepo,'Packages.adb')).then(
                    entry=>entry.isFile(),error=>{if(error.code!=='ENOENT')throw error;return false;}
                );
                const cached=reuse?[
                    '-v',previousRepo+':/previous:ro',
                    '-v',path.resolve('build/host/installer/trust/package.rsa.pub')+':/etc/apk/keys/package.rsa.pub:ro',
                ]:[];
                execFileSync('docker',['run','--rm','--platform',platform,
                    ...cached,
                    '-v',dependencies+':/deps',
                    '-v',path.resolve('linux/installer/browser-apk-dependencies')+':/browser-apk-dependencies:ro',
                    'alpine:3.24.4','sh','-ec',
                    '. /browser-apk-dependencies; repos=/etc/apk/repositories; '+
                    'if [ -f /previous/Packages.adb ]; then apk verify /previous/Packages.adb; '+
                    '{ printf "%s\\n" /previous/Packages.adb; cat "$repos"; } >/tmp/ota-repositories; repos=/tmp/ota-repositories; fi; '+
                    'packages() { apk --repositories-file "$repos" "$@"; }; packages update; mkdir /deps/media; '+
                    'packages fetch -R -o /deps alsa-utils $wifi_apk_dependencies $firewall_apk_dependencies $pdf_apk_dependencies $webview_apk_dependencies $chrome_apk_dependencies $storage_apk_dependencies; '+
                    'packages fetch -R -o /deps/media $media_apk_dependencies; '+
                    'while [ "$#" -gt 0 ]; do mkdir "/deps/$1"; packages fetch -R -o "/deps/$1" $2; shift 2; done',
                    'fetch-ota',...drivers.flatMap(profile=>[profile.id,profile.packages])],
                    {stdio:'inherit'});
                const included=new Map();
                const groups=[
                    {folder:dependencies,kind:'tools'},
                    ...drivers.map(profile=>({folder:path.join(dependencies,profile.id),kind:'optional',hardware:profile.id})),
                    {folder:path.join(dependencies,'media'),kind:'optional'},
                ];
                for(const {folder,kind,hardware} of groups){
                    for(const file of (await fs.readdir(folder,{withFileTypes:true})).filter(entry=>entry.isFile()).map(entry=>entry.name).sort()){
                        const match=/^(.+)-([0-9a-zA-Z._]+-r[0-9]+)\.apk$/.exec(file);
                        if(!match)throw Error('相依套件檔名無效 '+file);
                        const [,name,version]=match;
                        // 開機媒體已提供基底套件。
                        if(['busybox','busybox-binsh','musl'].includes(name))continue;
                        const previous=included.get(name);
                        if(previous){
                            if(previous.version!==version)throw Error('相依套件版本不一致 '+name);
                            if(hardware && previous.hardware){
                                previous.hardware=[].concat(previous.hardware,hardware);
                            }
                            continue;
                        }
                        const input=path.join(folder,file);
                        let artifact=await add(input,dir);
                        if(file.includes('+')){
                            // APK 索引依原名下載。別名沿用既有 OTA 用戶端的路徑字元限制。
                            (release.repository_assets ??= []).push(artifact);
                            artifact=await add(input,dir+'/ota',artifact.sha256+'.apk');
                        }
                        const entry={kind,name,version,...(hardware && {hardware}),...artifact};
                        included.set(name,entry);
                        pkgs.push(entry);
                    }
                }
            } finally {
                await fs.rm(dependencies,{recursive:true,force:true});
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
            execFileSync('docker',['run','--rm','--network','none','--platform',platform,
                '-v',path.join(work,dir)+':/repo','-v',keys+':/sign:ro','-v',path.resolve('build/host/installer/trust/package.rsa.pub')+':/etc/apk/keys/package.rsa.pub:ro',
                'alpine:3.24.4','sh','-ec','cd /repo; apk verify *.apk >/dev/null; apk mkndx --sign-key /sign/package.rsa -o Packages.adb *.apk; apk verify Packages.adb'],{stdio:'inherit'});
            release.repositories[arch]=await add(path.join(work,dir,'Packages.adb'),dir);
            if(arch==='aarch64'){
                const stage=path.join(work,'apple');
                await fs.mkdir(stage);
                packageAppleDesktop(path.join(work,dir),pkgs,stage);
                release.apple_userland=await add(path.join(stage,'agenticos-arm64.tar.gz'),'apple');
            }
            const iso='AgenticOS-'+flavor+'-standard.iso';
            const artifact=await add(path.join('dist',iso),'installer/'+flavor+'/standard');
            // 套件更新可以沿用已驗章的開機媒體。以內容而非檔名判斷，連續沿用時保留原始建置版號。
            let media_version=version;
            if(process.env.AGENTICOS_INSTALLER_VERSION){
                const media=parse(process.env.AGENTICOS_INSTALLER_VERSION);
                if(media.sequence>sequence) throw Error('安裝媒體晚於本次發行');
                media_version=media.display;
            }
            for(const prior of previousCatalog.releases){
                const same=prior.installers.find(i=>i.arch===arch && i.edition==='standard' && i.size===artifact.size && i.sha256===artifact.sha256);
                if(same){media_version=same.media_version??prior.version;break;}
            }
            release.installers.push({arch,edition:'standard',media_version,...artifact});
        }
        const retained=previousCatalog.releases.toSorted((a,b)=>a.sequence-b.sequence).slice(-4);
        const catalog={schema_version:1,latest:version,releases:[...retained,release]};
        const json=path.join(work,'versions.json'),sig=json+'.sig';
        const body=JSON.stringify(catalog)+'\n';
        if(Buffer.byteLength(body)>1024*1024)throw Error('發行索引超過 OTA 用戶端的 1 MiB 限制');
        await fs.writeFile(json,body,{flag:'wx'});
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
