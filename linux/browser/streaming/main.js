"use strict";

const { app, BaseWindow, WebContentsView, session, components } = require("electron");
const path = require("node:path");
const os = require("node:os");

app.enableSandbox();
// 映像以非特權帳號執行，以 Chromium 的使用者命名空間沙箱隔離網頁。
app.commandLine.appendSwitch("disable-setuid-sandbox");
app.setPath("userData", path.join(os.homedir(), ".config", "agenticos-streaming"));

const service = process.env.AGENTICOS_STREAMING_APP;
const info = new Map([
  ["netflix", { title: "Netflix", home: "https://www.netflix.com/" }],
  ["spotify", { title: "Spotify", home: "https://open.spotify.com/" }],
]).get(service);
if (!info) throw new Error("找不到這個影音服務");
const domain = service + ".com";

function servicePage(value) {
  try {
    const url = new URL(value);
    return url.protocol === "https:" && !url.username && !url.password && !url.port &&
      (url.hostname === domain || url.hostname.endsWith("." + domain));
  } catch {
    return false;
  }
}

async function open() {
  const runtime = components || app.components;
  if (!runtime || typeof runtime.whenReady !== "function") {
    throw Error("Castlabs Widevine runtime missing");
  }

  const profile = session.fromPartition("persist:" + service);
  profile.setPermissionCheckHandler((_contents, permission, origin) =>
    permission === "mediaKeySystem" && servicePage(origin));
  profile.setPermissionRequestHandler((_contents, permission, reply, details) => {
    reply(permission === "mediaKeySystem" && servicePage(details.requestingUrl));
  });

  const window = new BaseWindow({
    title: info.title,
    backgroundColor: "#14151a",
    width: 960,
    height: 540,
    show: false,
    autoHideMenuBar: true
  });
  const view = new WebContentsView({
    webPreferences: {
      session: profile,
      sandbox: true,
      contextIsolation: true,
      nodeIntegration: false,
      webSecurity: true
    }
  });
  window.contentView.addChildView(view);
  const fit = () => {
    const { width, height } = window.getContentBounds();
    view.setBounds({ x: 0, y: 0, width, height });
  };
  window.on("resize", fit);
  window.on("closed", () => {
    if (!view.webContents.isDestroyed()) view.webContents.close();
    app.quit();
  });
  const web = view.webContents;
  web.setWindowOpenHandler(() => ({ action: "deny" }));
  for (const event of ["will-navigate", "will-redirect"]) {
    web.on(event, (request, url) => {
      if (!servicePage(typeof url === "string" ? url : request.url)) request.preventDefault();
    });
  }
  web.on("before-input-event", (event, input) => {
    if (input.type === "keyDown" && input.control && input.shift && input.code === "KeyW") {
      event.preventDefault();
      window.close();
    }
  });
  window.maximize();
  fit();
  window.show();
  const status = message => web.loadURL("data:text/html;charset=utf-8," + encodeURIComponent(
    `<!doctype html><meta charset="utf-8"><meta name="color-scheme" content="dark">
    <title>${info.title}</title><p style="font:16px system-ui;margin:24px">${message}</p>`));
  await status("正在準備 " + info.title + " 影音 WebView…");
  try {
    await runtime.whenReady();
  } catch (error) {
    if (web.isDestroyed()) return;
    console.error("Widevine:", error.message);
    await status("無法準備 Widevine 播放元件。請檢查網路，重新開啟此 App。");
    return;
  }
  if (web.isDestroyed()) return;
  try {
    await web.loadURL(info.home);
  } catch (error) {
    if (web.isDestroyed() || error.code === "ERR_ABORTED") return;
    console.error(info.title + ":", error.message);
    await status("無法連線至 " + info.title + "。請檢查網路，重新開啟此 App。");
  }
}

if (app.requestSingleInstanceLock()) {
  app.whenReady().then(open).catch(error => {
    console.error("streaming webview:", error.message);
    app.exit(1);
  });
} else {
  app.quit();
}
