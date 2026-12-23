// 每個可下載的 App 都與原始碼資產一起進入同一個不可變版本。
const fs = require('node:fs/promises');
const {createReadStream} = require('node:fs');
const {execFileSync} = require('node:child_process');
const {createHash} = require('node:crypto');
const path = require('node:path');
const {languages, page} = require('./app-download-page.cjs');
const root = path.join(__dirname, '..');
const slug = /^[a-zA-Z0-9][a-zA-Z0-9_.-]*$/;
const validSlug = value => typeof value === 'string' && slug.test(value);

function bundledApps() {
    const text = execFileSync('sh', ['-ec',
        '. ./scripts/build-env.sh; exec cargo run --quiet --release --locked --bin agenticos -- --bundled-apps-json'],
        {cwd:root, encoding:'utf8', maxBuffer:16*1024*1024});
    return JSON.parse(text);
}

async function sourceArchive(directory, app, files, projectFiles, projectRoot) {
    if (!files.length) throw Error('缺少原始碼檔案 '+app.id);
    for (const file of files) {
        if (typeof file !== 'string' || !file.split('/').every(validSlug) || !projectFiles.has(file))
            throw Error('應用程式來源路徑無效 '+app.id);
        const input = path.join(projectRoot,file);
        if (!(await fs.lstat(input)).isFile() || await fs.realpath(input) !== input)
            throw Error('原始碼封裝只收錄專案內的普通檔案 '+file);
    }
    // 直接把 tar 串流送入 gzip，固定標頭並省去未壓縮的中間檔。
    const archive = path.join(directory,`${app.id}-r${app.revision}-source.tar.gz`);
    execFileSync('tar',['--no-xattrs','--use-compress-program','gzip -n','-cf',archive,'--null','-T','-'],{
        cwd:projectRoot, input:files.join('\0')+'\0', env:{...process.env,COPYFILE_DISABLE:'1'},
    });
    return archive;
}

function applicationAssets(applications) {
    if (!applications) return [];
    const {catalog} = applications;
    const base = catalog?.path && catalog.url?.endsWith(catalog.path)
        ? catalog.url.slice(0, -catalog.path.length) : '';
    const expand = file => !file.url && file.path && base ? {...file, url:base+file.path} : file;
    return [applications.index,applications.catalog,...applications.pages,
        ...applications.apps.flatMap(app => [expand(app.source),...(app.extra_sources??[]),...app.packages.map(expand)])];
}

function releaseAssets(release) {
    const packages = Object.entries(release.packages).flatMap(([arch, files]) => {
        const index = release.repositories[arch];
        const base = index?.path && index.url?.endsWith(index.path)
            ? index.url.slice(0, -index.path.length) : '';
        return files.map(file => !file.url && file.path && base ? {...file, url:base+file.path} : file);
    });
    return [...release.installers,...packages,
        ...Object.values(release.repositories),...(release.repository_assets??[]),
        ...(release.apple_userland ? [release.apple_userland] : []),...applicationAssets(release.applications)];
}

async function packageAppDownloads(stage,version,id,add) {
    const work = await fs.mkdtemp(path.join(stage,'.apps-'));
    // 僅移除本次產生的暫存檔。外部提供的發行資產仍由原呼叫端管理。
    async function publishGenerated(file,dir) {
        if (path.dirname(file) !== work) throw Error('暫存檔位置不符');
        const asset = await add(file,dir);
        await fs.rm(file,{force:true});
        return asset;
    }
    try {
        const available = bundledApps();
        const downloads = JSON.parse(await fs.readFile(path.join(root,'apps/downloads.json'),'utf8'));
        const ids = new Set(available.map(app => app.id));
        for (const id of Object.keys(downloads))
            if (!ids.has(id)) throw Error('下載設定找不到對應的應用程式 '+id);

        // 只封裝個別 App 指定、且在 Git 原始碼範圍內的檔案。
        const projectRoot = await fs.realpath(root);
        const projectFiles = new Set(execFileSync('git',['ls-files','--cached','--others',
            '--exclude-standard','-z'],{cwd:projectRoot, encoding:'utf8'}).split('\0'));
        const apps = [];
        for (const app of available) {
            const {id,name,revision,category,package:manifest} = app;
            if (!validSlug(id) || !Number.isSafeInteger(revision) || revision < 1)
                throw Error('應用程式識別碼或版次無效');
            const settings = downloads[id];
            const files = new Set(settings?.source_files ?? []);
            if (app.source !== null) files.add(app.source);
            const sourceDir = 'apps/source/'+id;
            const source = await publishGenerated(await sourceArchive(
                work,app,[...files].sort(),projectFiles,projectRoot),sourceDir);
            const appPath = path.join(work,id+'.aosapp');
            await fs.writeFile(appPath,manifest,{flag:'wx'});
            const packages = [{format:'aosapp',arch:'any',...await publishGenerated(appPath,'apps/files')}];
            const extra_sources = [];
            if (settings?.files?.length && !settings.sources?.length)
                throw Error('缺少執行檔對應的原始碼資產 '+id);
            for (const {file,name} of settings?.sources ?? []) {
                if (!validSlug(file) || !validSlug(name)) throw Error('應用程式來源設定無效 '+id);
                extra_sources.push({name,...await add(path.join(root,'dist',file),sourceDir)});
            }
            for (const {file,arch,format} of settings?.files ?? []) {
                if (!validSlug(file) || !['arm64','x64','any'].includes(arch) ||
                    !validSlug(format) || !file.endsWith('.'+format) ||
                    packages.some(item => item.arch === arch && item.format === format))
                    throw Error('應用程式下載檔案設定不符 '+id);
                packages.push({format,arch,...await add(path.join(root,'dist',file),'apps/files')});
            }
            apps.push({id,name,revision,category,packages,source,extra_sources});
        }
        const data = {schema_version:1,id,version,apps};
        const saved = path.join(work,'app-downloads.json');
        await fs.writeFile(saved,JSON.stringify(data,null,2)+'\n',{flag:'wx'});
        const catalog = await publishGenerated(saved,'apps');
        const pages = [];
        for (const locale of languages) {
            const input = path.join(work,locale.page);
            await fs.writeFile(input,page(data,locale),{flag:'wx'});
            pages.push({language:locale.code,...await publishGenerated(input,'apps')});
        }
        const [index] = pages;
        return {index,catalog,pages,apps};
    } finally {
        await fs.rm(work,{recursive:true,force:true});
    }
}

// 內建套件以識別碼和版次辨認內容，同版換檔會使升級後的程式庫拒絕載入。
function validateAppRevisions(applications, previousReleases) {
    const latest = new Map();
    for (const release of previousReleases.toSorted((a,b)=>a.sequence-b.sequence))
        for (const app of release.applications?.apps ?? []) latest.set(app.id,app);
    const digest = app => app.packages.find(item=>item.format==='aosapp')?.sha256;
    for (const app of applications.apps) {
        const prior = latest.get(app.id);
        if (prior && (app.revision < prior.revision ||
            (app.revision === prior.revision && digest(app) !== digest(prior))))
            throw Error('應用程式內容變更須提高版次 '+app.id+' (前版 '+prior.revision+')');
    }
}

module.exports = {packageAppDownloads, releaseAssets, validateAppRevisions};
if (require.main === module) {
    (async () => {
        if (process.argv[2] === '--release-files' && [4,5].includes(process.argv.length)) {
            const index = JSON.parse(await fs.readFile(process.argv[3],'utf8'));
            const release = index.releases.find(item => process.argv[4]
                ? item.id === process.argv[4] : item.version === index.latest);
            if (!release) throw Error('找不到指定的版本');
            for (const file of new Set(releaseAssets(release).map(item => item.path))) console.log(file);
            return;
        }
        if (process.argv.length !== 3) throw Error('用法 node scripts/package-app-downloads.cjs 輸出目錄');
        const output = path.resolve(process.argv[2]);
        const {display,id} = require('./release-version.cjs').current();
        const existing = await fs.lstat(output).catch(error => {
            if (error.code === 'ENOENT') return null;
            throw error;
        });
        if (existing) throw Error('輸出目錄已存在');
        const stage = await fs.mkdtemp(path.join(path.dirname(output),'.app-downloads-'));
        try {
            const add = async (source,dir) => {
                const name = path.basename(source), folder = path.join(stage,dir);
                await fs.mkdir(folder,{recursive:true});
                const file = path.join(folder,name);
                await fs.copyFile(source,file,fs.constants.COPYFILE_EXCL | fs.constants.COPYFILE_FICLONE);
                const hash = createHash('sha256');
                for await (const chunk of createReadStream(file)) hash.update(chunk);
                return {path:`releases/${id}/${dir}/${name}`,url:path.posix.relative('apps',dir+'/'+name),
                    size:(await fs.stat(file)).size,sha256:hash.digest('hex')};
            };
            await packageAppDownloads(stage,display,id,add);
            await fs.chmod(stage,0o755);
            await fs.rename(stage,output);
            console.log(path.join(output,'apps','index.html'));
        } finally {
            await fs.rm(stage,{recursive:true,force:true});
        }
    })().catch(error => { console.error(error.message); process.exitCode = 1; });
}
