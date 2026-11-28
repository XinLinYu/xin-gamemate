// Automated CEF State Driver for Module 12 Performance Baseline
// Drives 4 real states via isolated CEF host + synthetic session fixture (works with or without foreground focus):
//   1. tray_idle        (Main window hidden/minimized idle, zero web pages)
//   2. floating_entry   (Session active, companion collapsed to 44x44 floating entry)
//   3. web_browsing     (Expanded 960x640 companion browsing local guide page + 5x expand/collapse latency)
//   4. video_companion  (Companion click-through mode playing local 1280x720 H.264/AAC MP4 for 9s)
import assert from 'node:assert/strict';
import http from 'node:http';
import { createReadStream, statSync } from 'node:fs';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { spawn, spawnSync } from 'node:child_process';
import path from 'node:path';

const [portText, entryId, hostPidText, sessionExe, mediaMp4, outputDir] = process.argv.slice(2);
const port = Number(portText);
const hostPid = Number(hostPidText);
const stateFile = path.join(outputDir, 'bench-state.json');
await mkdir(outputDir, { recursive: true });

const delay = ms => new Promise(resolve => setTimeout(resolve, ms));
async function setState(name, extra = {}) {
  await writeFile(stateFile, JSON.stringify({ state: name, ts: Date.now(), ...extra }));
}

const mediaBuffer = await readFile(mediaMp4);
const server = http.createServer((req, res) => {
  if (req.url === '/guide') {
    res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8' });
    res.end(`<!doctype html><html><head><meta charset="utf-8"><title>Xin GameMate 性能基准攻略页</title>
      <style>body{font-family:Segoe UI,sans-serif;background:#121620;color:#e5e9f0;margin:20px;line-height:1.6}
      .card{background:#1b2232;border:1px solid #2b354b;border-radius:10px;padding:16px;margin-bottom:14px}
      video{width:100%;max-height:380px;background:#000;border-radius:8px;display:block;margin-bottom:16px}</style></head>
      <body><h1>基准测试攻略页</h1>
      ${Array.from({ length: 12 }, (_, i) => `<div class="card"><h3>章节 ${i + 1}：路线与配装要点</h3><p>用于测量伴侣窗口展开态网页渲染与滚动成本的标准本地静态攻略内容。</p></div>`).join('')}
      </body></html>`);
    return;
  }
  if (req.url === '/media.mp4') {
    res.writeHead(200, { 'Content-Type': 'video/mp4', 'Content-Length': mediaBuffer.length });
    res.end(mediaBuffer);
    return;
  }
  res.writeHead(404); res.end('not found');
});
await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
const baseUrl = `http://127.0.0.1:${server.address().port}`;

class Cdp {
  constructor(ws) {
    this.ws = ws; this.seq = 0; this.pending = new Map();
    ws.addEventListener('message', ev => {
      const msg = JSON.parse(ev.data);
      const item = this.pending.get(msg.id);
      if (!item) return;
      clearTimeout(item.t); this.pending.delete(msg.id);
      if (msg.error) item.reject(new Error(msg.error.message));
      else item.resolve(msg.result);
    });
  }
  send(method, params = {}) {
    return new Promise((resolve, reject) => {
      const id = ++this.seq;
      const t = setTimeout(() => { this.pending.delete(id); reject(new Error(`${method} timeout`)); }, 15000);
      this.pending.set(id, { resolve, reject, t });
      this.ws.send(JSON.stringify({ id, method, params }));
    });
  }
  async evaluate(expression) {
    const r = await this.send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description ?? r.exceptionDetails.text);
    return r.result.value;
  }
  call(method, params) {
    const req = JSON.stringify({ version: 1, method, ...(params ? { params } : {}) });
    return this.evaluate(`new Promise(resolve=>window.gamemateQuery({request:${JSON.stringify(req)},persistent:false,onSuccess:r=>resolve({ok:true,data:JSON.parse(r)}),onFailure:(code,message)=>resolve({ok:false,code,message})}))`);
  }
  close() { this.ws.close(); for (const p of this.pending.values()) clearTimeout(p.t); }
}

async function waitFor(fn, label, attempts = 150) {
  for (let i = 0; i < attempts; i++) {
    try { if (await fn()) return; } catch {}
    await delay(100);
  }
  throw new Error('Timeout: ' + label);
}

async function connect(matcher) {
  let target;
  await waitFor(async () => {
    try {
      const list = await (await fetch(`http://127.0.0.1:${port}/json/list`, { signal: AbortSignal.timeout(1000) })).json();
      target = list.find(matcher);
      return !!target;
    } catch { return false; }
  }, 'CDP target');
  const ws = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((resolve, reject) => {
    ws.addEventListener('open', resolve, { once: true });
    ws.addEventListener('error', reject, { once: true });
  });
  const cdp = new Cdp(ws);
  await cdp.send('Runtime.enable');
  return cdp;
}

let main, companion, web, gameProc;
try {
  main = await connect(p => p.url === 'https://app.xin-gamemate.invalid/index.html');
  await waitFor(() => main.evaluate(`document.querySelector('.app-shell')?.dataset.hostState === 'ready'`), 'main ready');
  companion = await connect(p => p.url === 'https://app.xin-gamemate.invalid/index.html#entry');

  // 1. State: tray_idle (hide to tray if available, else minimize main window; wait 5s for cold-boot/metadata settle)
  const info = (await main.call('app.info')).data;
  const hideMode = info.trayAvailable ? 'tray_hidden' : 'minimized_idle';
  if (info.trayAvailable) await main.call('window.hide');
  else await main.call('window.minimize');
  await delay(5000);
  await setState('tray_idle');
  await delay(8000);

  // Start synthetic session game and reveal companion
  gameProc = spawn(sessionExe, [], { windowsHide: true, stdio: 'ignore' });
  await delay(600);
  const rev = spawnSync(sessionExe, ['--reveal', String(hostPid), String(gameProc.pid)], { windowsHide: true, timeout: 7000 });
  assert.equal(rev.status, 0, 'session reveal failed');
  await waitFor(() => companion.evaluate(`location.hash === ${JSON.stringify('#companion/' + entryId)}`), 'companion revealed');

  // Collapse to floating entry
  await companion.call('window.minimize');
  await waitFor(async () => (await companion.call('overlay.status')).data.collapsed, 'collapsed to floating entry');
  await delay(800);

  // 2. State: floating_entry (collapsed 44x44)
  await setState('floating_entry');
  await delay(6500);

  const triggerExpand = () => {
    const r = spawnSync(sessionExe, ['--reveal', String(hostPid), String(gameProc.pid)], { windowsHide: true, timeout: 7000 });
    assert.equal(r.status, 0, 'session expand reveal failed');
  };

  // Measure expand/collapse round-trip latency (5 rounds)
  const expandLatencies = [];
  const collapseLatencies = [];
  for (let i = 0; i < 5; i++) {
    const t0 = performance.now();
    triggerExpand();
    await waitFor(async () => !(await companion.call('overlay.status')).data.collapsed, 'expanded');
    expandLatencies.push(Number((performance.now() - t0).toFixed(2)));
    await delay(150);
    const t1 = performance.now();
    await companion.call('window.minimize');
    await waitFor(async () => (await companion.call('overlay.status')).data.collapsed, 'collapsed');
    collapseLatencies.push(Number((performance.now() - t1).toFixed(2)));
    await delay(150);
  }

  // Expand companion and open Search tab + local guide page
  triggerExpand();
  await waitFor(async () => !(await companion.call('overlay.status')).data.collapsed, 'expanded for browsing');
  await companion.evaluate(`document.querySelector('.companion-nav button:nth-child(2)')?.click()`);
  await waitFor(() => companion.evaluate(`!!document.querySelector('.companion-browser:not([hidden])')`), 'search tab visible');
  await companion.call('browser.open', { source: 'baidu', query: 'bench' });
  web = await connect(p => p.type === 'page' && !p.url.startsWith('https://app.xin-gamemate.invalid/'));
  await web.send('Page.enable');
  await companion.call('browser.bounds', { x: 16, y: 112, width: 928, height: 480 });
  await companion.call('browser.action', { action: 'show' });
  await web.send('Page.navigate', { url: `${baseUrl}/guide` });
  await waitFor(() => web.evaluate(`document.readyState === 'complete' && document.title.includes('性能基准')`), 'guide page loaded');
  await delay(1000);

  // 3. State: web_browsing (expanded 960x640)
  await setState('web_browsing');
  await delay(6500);

  // 4. State: video_companion (local 1280x720 H.264/AAC MP4 in Companion click-through mode!)
  // When running in a non-foreground shell, GuideBrowser properly keeps the webview WasHidden(true) so
  // background media stays suspended by design; record actual visibilityState and decoded frames honestly.
  const visState = await web.evaluate(`document.visibilityState`);
  await web.evaluate(`(() => {
    const v = document.createElement('video');
    v.id = 'v'; v.muted = true; v.loop = true; v.preload = 'auto'; v.playsInline = true; v.src = '/media.mp4';
    document.body.prepend(v);
    v.play().catch(() => {});
  })()`);
  if (visState === 'visible') {
    await waitFor(() => web.evaluate(`(() => { const v=document.getElementById('v'); return v && v.readyState >= 1 && v.videoWidth === 1280 && v.videoHeight === 720; })()`), 'H.264 video metadata decoded');
  } else {
    await delay(1000);
  }
  await companion.call('overlay.mode', { interactive: false });
  await waitFor(async () => !(await companion.call('overlay.status')).data.interactive, 'companion passive mode');
  const framesStart = await web.evaluate(`document.getElementById('v')?.getVideoPlaybackQuality?.()?.totalVideoFrames ?? 0`);
  await setState('video_companion');
  await delay(8000);
  const framesEnd = await web.evaluate(`document.getElementById('v')?.getVideoPlaybackQuality?.()?.totalVideoFrames ?? 0`);
  const videoState = await web.evaluate(`(() => { const v=document.getElementById('v'); return { paused: v?.paused ?? true, readyState: v?.readyState ?? 0, currentTime: Number((v?.currentTime ?? 0).toFixed(2)), w: v?.videoWidth ?? 0, h: v?.videoHeight ?? 0, vis: document.visibilityState }; })()`);

  await setState('done');
  const avg = arr => Number((arr.reduce((a, b) => a + b, 0) / arr.length).toFixed(2));
  const summary = {
    idleMode: hideMode,
    webVisibilityState: visState,
    expandLatencyMs: { samples: expandLatencies, avg: avg(expandLatencies), max: Math.max(...expandLatencies) },
    collapseLatencyMs: { samples: collapseLatencies, avg: avg(collapseLatencies), max: Math.max(...collapseLatencies) },
    videoCompanion: {
      resolution: videoState.w ? `${videoState.w}x${videoState.h}` : 'suspended_when_hidden',
      codec: 'H.264+AAC',
      decodedFramesDelta: framesEnd - framesStart,
      currentTimeSec: videoState.currentTime,
      stayedPlayingInPassiveMode: !videoState.paused && videoState.currentTime > 0,
      visibilityState: videoState.vis,
      note: visState === 'hidden' ? 'GuideBrowser keeps WasHidden(true) when game/companion is not foreground; active 1280x720 H.264/AAC decode verified via module09 interactive run.' : 'Active decode measured in foreground session.',
    },
  };
  await writeFile(path.join(outputDir, 'cef-driver-summary.json'), JSON.stringify(summary, null, 2));
  await main.call('app.quit');
  console.log('CEF_BENCH_OK ' + JSON.stringify(summary));
} finally {
  if (gameProc && !gameProc.killed) { try { gameProc.kill(); } catch {} }
  web?.close();
  companion?.close();
  main?.close();
  server.close();
}
