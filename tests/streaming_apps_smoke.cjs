const assert = require("node:assert/strict");
const fs = require("node:fs");
const {EventEmitter} = require("node:events");
const {runInNewContext} = require("node:vm");
const code = fs.readFileSync("linux/browser/streaming/main.js", "utf8");
async function test(service, offline) {
  const home = service === "spotify" ? "https://open.spotify.com/" : "https://www.netflix.com/";
  const other = service === "spotify" ? "netflix" : "spotify";
  const app = new EventEmitter();
  const web = new EventEmitter();
  const loads = [];
  let sandbox = false, ready = false, quit = false;
  let permissionCheck, permissionRequest, prefs, popup, bounds;
  app.enableSandbox = () => sandbox = true;
  app.commandLine = {appendSwitch: name => assert.equal(name, "disable-setuid-sandbox")};
  app.setPath = (key, value) => assert(value.endsWith("/.config/agenticos-streaming"));
  app.requestSingleInstanceLock = () => true;
  app.whenReady = () => Promise.resolve();
  app.quit = () => quit = true;
  app.exit = status => assert.fail(`exit(${status})`);
  web.isDestroyed = () => false;
  web.close = () => web.closed = true;
  web.setWindowOpenHandler = fn => popup = fn;
  web.loadURL = async url => {
    loads.push(url);
    if (url.startsWith("https:")) {
      assert(ready);
      if (offline) throw new Error("offline");
    }
  };
  class BaseWindow extends EventEmitter {
    contentView = {addChildView() {}};
    maximize() {}
    getContentBounds() { return {width: 960, height: 520}; }
    show() {}
    close() { this.emit("closed"); }
  }
  class WebContentsView {
    constructor(options) { prefs = options.webPreferences; this.webContents = web; }
    setBounds(rect) { bounds = rect; }
  }
  const electron = {app, BaseWindow, WebContentsView,
    components: {whenReady: async () => ready = true},
    session: {fromPartition(name) {
      assert.equal(name, "persist:" + service);
      return {
        setPermissionCheckHandler: fn => permissionCheck = fn,
        setPermissionRequestHandler: fn => permissionRequest = fn,
      };
    }},
  };
  runInNewContext(code, {URL, process: {env: {AGENTICOS_STREAMING_APP: service}}, require: key => key === "electron" ? electron : require(key),
    console: {error: () => {}}});
  await new Promise(resolve => setImmediate(resolve));
  assert(sandbox && ready);
  assert(prefs.sandbox && prefs.contextIsolation && prefs.webSecurity && !prefs.nodeIntegration);
  assert.equal(bounds.height, 520);
  assert.equal(loads[1], home);
  assert.equal(loads.length, offline ? 3 : 2);
  if (offline) assert(decodeURIComponent(loads[2]).includes("無法連線"));
  assert.equal(popup().action, "deny");
  let denied = 0;
  const nav = {preventDefault: () => denied++};
  web.emit("will-navigate", nav, `https://accounts.${service}.com/login`);
  web.emit("will-redirect", {...nav, url: `https://${service}.com.evil.test/`});
  web.emit("will-navigate", nav, `http://www.${service}.com`);
  web.emit("will-navigate", nav, `https://www.${other}.com/`);
  assert.equal(denied, 3);
  assert(permissionCheck(web, "mediaKeySystem", home));
  assert(!permissionCheck(web, "mediaKeySystem", `https://${service}.com.evil.test/`));
  permissionRequest(web, "microphone", granted => assert(!granted), {requestingUrl: home});
  web.emit("before-input-event", nav, {type:"keyDown", control:true, shift:true, code:"KeyW"});
  assert(quit && web.closed);
}
(async () => {
  for (const service of ["spotify", "netflix"]) {
    await test(service, false);
    await test(service, true);
  }
  console.log("Spotify 與 Netflix WebView 導覽、DRM 權限、斷線提示與視窗關閉通過");
})().catch(error => {console.error(error); process.exitCode = 1;});
