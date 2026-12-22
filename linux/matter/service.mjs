// 只有這個程序持有 Matter 的 fabric、私鑰與訂閱。介面只接受本機 Unix socket。
import { chmodSync, lstatSync, mkdirSync, unlinkSync } from 'node:fs';
import { createServer, createConnection } from 'node:net';
import { join } from 'node:path';
import { homedir } from 'node:os';

process.umask(0o077);
const mac = process.platform === 'darwin';
const directory = mac ? join(homedir(), 'Library/Application Support/AgenticOS/Matter') : '/run/agenticos-matter';
if (mac) {
    mkdirSync(directory, { recursive: true, mode: 0o700 });
    process.env.HOME = directory;
}
const dir = lstatSync(directory);
if (!dir.isDirectory() || dir.uid !== process.getuid() || (dir.mode & 0o022)) {
    throw Error('Matter 控制目錄的擁有者或權限不符');
}
// macOS 的 Unix socket 路徑有長度上限。控制器為獨立程序，從私人目錄綁定相對檔名。
if (mac) process.chdir(directory);
const socket = mac ? 'control.sock' : join(directory, 'control.sock');
// 不記錄配對碼或底層通訊內容。啟動時也不開放控制器本身供配對。
// 在載入資料庫前排除重複啟動，異常中斷留下的 socket 經確認無監聽才移除。
const stale = lstatSync(socket, { throwIfNoEntry: false });
if (stale) {
    if (!stale.isSocket() || stale.uid !== process.getuid()) throw Error('控制端點已被占用');
    await new Promise((resolve, reject) => {
        const test = createConnection(socket);
        test.once('connect', () => { test.destroy(); reject(Error('Matter 控制器已啟動')); });
        test.once('error', err => err.code === 'ECONNREFUSED' ? resolve() : reject(err));
    });
    unlinkSync(socket);
}
const { Logger, LogLevel, Seconds, ServerNode } = await import('@matter/main');
const { OnOffClient } = await import('@matter/main/behaviors/on-off');
const { LevelControlClient } = await import('@matter/main/behaviors/level-control');
const { TemperatureMeasurementClient } = await import('@matter/main/behaviors/temperature-measurement');
const { RelativeHumidityMeasurementClient } = await import('@matter/main/behaviors/relative-humidity-measurement');
Logger.defaultLogLevel = LogLevel.FATAL;
const controller = await ServerNode.create({ id: 'agenticos', commissioning: { enabled: false } });
const peers = () => [...controller.peers].filter(node => node.lifecycle.isCommissioned);
const starts = new Map();
function connect(node) {
    if (starts.has(node)) return starts.get(node);
    if (node.lifecycle.isOnline) return Promise.resolve();
    const task = node.start().finally(() => starts.delete(node));
    starts.set(node, task);
    return task;
}
for (const node of peers()) connect(node).catch(() => {});
// 不對風扇、窗簾等同樣有 Level Control 的端點發出燈光命令。
function isLight(ep) {
    return ep.state.descriptor?.deviceTypeList?.some(type =>
        [0x100, 0x101, 0x10c, 0x10d].includes(type.deviceType)) ?? false;
}
function dimmable(ep) {
    return ep.behaviors.has(OnOffClient) && ep.behaviors.has(LevelControlClient) && isLight(ep);
}
const sensors = [
    [TemperatureMeasurementClient, 'temperatureMeasurement', 'temperature_c', -27315, 32767],
    [RelativeHumidityMeasurementClient, 'relativeHumidityMeasurement', 'humidity_percent', 0, 10000],
];
function summary(node) {
    const info = node.state.basicInformation ?? {};
    const live = node.lifecycle.isConnected;
    const endpoints = [];
    for (const ep of node.parts) {
        // 欄位存在表示該能力可用。已知能力但離線或沒有讀值時只傳 null。
        const data = { endpoint: ep.number };
        if (ep.behaviors.has(OnOffClient)) {
            data.light = isLight(ep);
            data.on = live ? ep.state.onOff?.onOff ?? null : null;
            if (dimmable(ep)) {
                const level = ep.state.levelControl?.currentLevel;
                data.brightness_percent = data.on && Number.isInteger(level) && level >= 1 && level <= 254
                    ? Math.max(1, Math.round(level * 100 / 254)) : null;
            }
        }
        for (const [client, cluster, field, low, high] of sensors) {
            if (!ep.behaviors.has(client)) continue;
            const raw = live ? ep.state[cluster]?.measuredValue : null;
            data[field] = Number.isInteger(raw) && raw >= low && raw <= high ? raw / 100 : null;
        }
        if ('on' in data || sensors.some(([, , field]) => field in data)) endpoints.push(data);
    }
    return { id: node.id, online: live, vendor: info.vendorName, product: info.productName,
        label: info.nodeLabel, endpoints };
}
const failure = error => ({ error });
let busy = false;
async function dispatch(request) {
    const { action, id, endpoint, code } = request;
    if (action === 'status') return { running: true, paired: peers().length, busy };
    if (action === 'list') return { running: true, busy, devices: peers().map(summary) };
    if (busy) return failure('busy');
    busy = true;
    try {
        if (action === 'discover') {
            const found = await controller.peers.discover({ timeout: Seconds(5) });
            return { candidates: found.filter(n => !n.lifecycle.isCommissioned).map(n => {
                const { vendorId, productId, discriminator, deviceType } = n.state.commissioning;
                return { vendorId, productId, discriminator, deviceType };
            }) };
        }
        if (action === 'pair') {
            if (typeof code !== 'string' || !/^(?:[0-9]{11}|[0-9]{21}|MT:[0-9A-Z. -]{8,256})$/.test(code))
                return failure('invalid_code');
            const node = await controller.peers.commission({ pairingCode: code, timeout: Seconds(45) });
            connect(node).catch(() => {});
            return { paired: true, id: node.id };
        }
        if (!['on', 'off', 'brightness', 'unpair'].includes(action) || typeof id !== 'string') return failure('invalid_request');
        const node = peers().find(n => n.id === id);
        if (!node) return failure('unknown_device');
        await connect(node);
        if (!node.lifecycle.isConnected) return failure('offline');
        if (action === 'unpair') {
            await node.decommission();
            return { removed: id };
        }
        if (!Number.isInteger(endpoint) || endpoint < 1 || endpoint > 65534) return failure('invalid_endpoint');
        const ep = node.parts.get(endpoint);
        if (action === 'brightness') {
            if (!ep || !dimmable(ep)) return failure('unsupported_brightness');
            const { percent } = request;
            if (!Number.isInteger(percent) || percent < 1 || percent > 100) return failure('invalid_percent');
            if (ep.state.onOff?.onOff !== true) return failure('light_off');
            // 單一 MoveToLevel，禁止在燈具關閉時執行。開關與調光是兩個獨立動作。
            const level = Math.round(percent * 254 / 100);
            await ep.commandsOf(LevelControlClient).moveToLevel({
                level, transitionTime: 0, optionsMask: { executeIfOff: true }, optionsOverride: { executeIfOff: false },
            });
            return { id, endpoint, accepted: true, requested: action, percent };
        }
        if (!ep?.behaviors.has(OnOffClient)) return failure('unsupported_endpoint');
        // 明確指定開或關，逾時後不自動重送。實際狀態由裝置訂閱回報。
        await ep.commandsOf(OnOffClient)[action]();
        return { id, endpoint, accepted: true, requested: action };
    } finally {
        busy = false;
    }
}

const server = createServer(client => {
    let bytes = 0, message = '', sent = false;
    function respond(value) {
        if (client.destroyed) return;
        const line = JSON.stringify(value);
        client.end((Buffer.byteLength(line) <= 65536 ? line : '{"error":"too_large"}') + '\n');
    }
    client.setTimeout(5000, () => client.destroy());
    client.on('error', () => client.destroy());
    client.on('data', data => {
        if (sent || (bytes += data.length) > 1024) return client.destroy();
        message += data.toString('utf8');
        if (!message.includes('\n')) return;
        sent = true;
        client.setTimeout(90000);
        let request;
        try { request = JSON.parse(message); } catch { return respond(failure('invalid_request')); }
        message = '';
        dispatch(request).then(respond, () => respond(failure('operation_unconfirmed')));
    });
});
server.maxConnections = 16;
server.listen(socket, () => chmodSync(socket, mac ? 0o600 : 0o660));
let closing = false;
async function shutdown() {
    if (closing) return;
    closing = true;
    server.close();
    await controller.close();
    process.exit(0);
}
process.on('SIGTERM', shutdown);
process.on('SIGINT', shutdown);
