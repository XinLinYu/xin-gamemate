// Real CEF + the native DX11 target. Local fixture checks are explicitly
// separate from real website results and never stand in for a real game.
import assert from 'node:assert/strict';
import { createServer } from 'node:http';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { execFile, spawn } from 'node:child_process';
import { promisify } from 'node:util';
import path from 'node:path';

const [portArg, probeId, hostPid, targetArg, outputArg, mediaArg] = process.argv.slice(2);
const port = Number(portArg), targetExe = path.resolve(targetArg), output = path.resolve(outputArg);
if (!Number.isInteger(port) || !probeId || !/^\d+$/.test(hostPid)) throw Error('Usage: <debug-port> <probe-id> <host-pid> <graphics-test-exe> <output>');
await mkdir(output, { recursive: true });
const videoBytes = await readFile(path.resolve(mediaArg));
assert.ok(videoBytes.includes(Buffer.from('V_VP8')), 'the pinned media fixture contains VP8 video');
const checks = [], sessions = [], skipped = [];
const run = promisify(execFile);
let graphics;
let graphicsLog = '';
const fixture = createServer((request, response) => {
  if (request.url === '/video.webm') {
    response.writeHead(200, { 'Content-Type': 'video/webm', 'Content-Length': videoBytes.length }); response.end(videoBytes); return;
  }
  if (request.url === '/download') { response.writeHead(200, { 'Content-Type': 'application/octet-stream', 'Content-Disposition': 'attachment; filename="blocked.txt"' }); response.end('explicit fixture'); return; }
  response.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8' });
  response.end(`<!doctype html><meta charset="utf-8"><title>网页链路验证</title><style>body{font:16px system-ui;padding:16px;background:#fff;color:#16334a}input,select,button{font:inherit;padding:8px;margin:8px 0;display:block}h1{font-size:22px}video{width:240px}</style><h1>网页链路验证</h1><label>中文输入<input id="text" placeholder="输入中文"></label><select id="select"><option>选项一</option><option>选项二</option></select><a href="/download" download>下载验证</a><button onclick="window.open('/next')">网页新窗口</button><p>${request.url === '/next' ? '跨页导航完成' : '仅用于验证，非真实游戏或网站'}</p>`);
});
await new Promise(resolve => fixture.listen(0, '127.0.0.1', resolve));
const local = `http://127.0.0.1:${fixture.address().port}`;
function check(label, condition) { assert.ok(condition, label); checks.push(label); console.log('PASS ' + label); }
const delay = ms => new Promise(resolve => setTimeout(resolve, ms));
async function waitFor(action, label, attempts = 100) { for (let i = 0; i < attempts; i++) { if (await action()) return; await delay(100); } throw Error(label); }
async function pages() { return (await fetch(`http://127.0.0.1:${port}/json/list`, { signal: AbortSignal.timeout(7000) })).json(); }
async function connect(target) {
  const socket = new WebSocket(target.webSocketDebuggerUrl), pending = new Map(); let id = 0;
  await new Promise((resolve, reject) => { socket.addEventListener('open', resolve, { once: true }); socket.addEventListener('error', reject, { once: true }); });
  socket.addEventListener('message', event => { const message = JSON.parse(event.data), operation = pending.get(message.id); if (!operation) return; pending.delete(message.id); clearTimeout(operation.timer); message.error ? operation.reject(Error(message.error.message)) : operation.resolve(message.result); });
  const send = (method, params = {}) => new Promise((resolve, reject) => { const call = ++id; const timer = setTimeout(() => { pending.delete(call); reject(Error('Timed out: ' + method)); }, 30000); pending.set(call, { resolve, reject, timer }); socket.send(JSON.stringify({ id: call, method, params })); });
  const evaluate = async expression => { const result = await send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true }); if (result.exceptionDetails) throw Error(result.exceptionDetails.exception?.description ?? result.exceptionDetails.text); return result.result.value; };
  const query = async (method, params) => evaluate(`new Promise(resolve=>window.gamemateQuery({request:${JSON.stringify(JSON.stringify({ version: 1, method, ...(params ? { params } : {}) }))},persistent:false,onSuccess:value=>resolve({ok:true,value:JSON.parse(value)}),onFailure:(code,message)=>resolve({ok:false,code,message})}))`);
  const call = async (method, params) => { const result = await query(method, params); if (!result.ok) throw Error(result.message); return result.value; };
  const session = { socket, send, evaluate, query, call, close() { socket.close(); for (const item of pending.values()) clearTimeout(item.timer); pending.clear(); } }; sessions.push(session); return session;
}
let main, companion, web;
try {
  await waitFor(async () => { try { return (await pages()).some(page => page.url === 'https://app.xin-gamemate.invalid/index.html'); } catch { return false; } }, 'host did not start', 300);
  main = await connect((await pages()).find(page => page.url === 'https://app.xin-gamemate.invalid/index.html'));
  await waitFor(() => main.evaluate(`typeof gamemateQuery === 'function' && !!document.querySelector('.app-shell')`), 'trusted host UI did not become ready');
  // Let the normal session recognizer associate the actual graphics process.
  // Host PID 0 disables the fixture's legacy explicit overlay-attach message.
  graphics = spawn(targetExe, ['--serve', '0'], { windowsHide: true, stdio: ['ignore', 'pipe', 'pipe'] });
  graphics.stdout.on('data', data => { graphicsLog += data; }); graphics.stderr.on('data', data => { graphicsLog += data; }); graphics.on('error', error => { graphicsLog += error.message; });
  await waitFor(async () => (await main.call('session.status')).entries.some(entry=>entry.id===probeId && entry.status==='running'), 'actual graphics process was not recognized');
  await run(targetExe, ['--focus', String(graphics.pid)], { windowsHide: true });
  let target;
  await waitFor(async () => { target = (await pages()).find(page => page.url.endsWith('#companion/' + probeId)); return !!target; }, 'companion not created');
  companion = await connect(target);
  await waitFor(() => companion.evaluate(`!!document.querySelector('.companion-nav') && !!document.querySelector('.floating-entry')`), 'companion entry not ready');
  await waitFor(async () => (await companion.call('overlay.status')).presents > 0, 'automatic game entry did not reach the native frame channel', 160);
  check('actual game detection displays an entry without expanding content', (await companion.call('overlay.status')).collapsed);
  await companion.evaluate(`document.querySelector('.floating-entry').click()`);
  await waitFor(() => companion.evaluate(`!document.querySelector('.floating-entry')`), 'game entry did not expand');
  check('companion has compact window controls without a game title or source block', await companion.evaluate(`!document.querySelector('.companion-header img,.companion-header h1,.companion-header .game-source') && !!document.querySelector('.companion-header .companion-mode + button[aria-label="最小化为悬浮图标"]')`));
  check('companion footer exposes inline opacity on the left and shortcuts aligned right', await companion.evaluate(`!!document.querySelector('.companion-shortcuts #companion-opacity') && getComputedStyle(document.querySelector('.companion-shortcuts > small')).textAlign==='right' && !document.querySelector('button[aria-label="窗口设置"]')`));
  await companion.evaluate(`document.querySelector('.companion-header button[aria-label="最小化为悬浮图标"]').click()`);
  await waitFor(() => companion.evaluate(`!!document.querySelector('.floating-entry')`), 'game companion did not collapse to its floating entry');
  check('game minimization keeps a usable floating entry', (await companion.call('overlay.status')).collapsed && (await companion.call('overlay.status')).visible);
  await writeFile(path.join(output, 'companion-floating.png'), Buffer.from((await companion.send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
  await companion.evaluate(`document.querySelector('.floating-entry').click()`);
  await waitFor(() => companion.evaluate(`!document.querySelector('.floating-entry')`), 'game entry did not restore the companion');
  check('companion uses the trusted document and normal host bridge', (await companion.call('overlay.status')).visible);
  check('main UI cannot operate the companion browser', !(await main.query('browser.open', { source: 'baidu', query: 'test' })).ok);
  check('arbitrary URL and unknown source rejected', (await companion.query('browser.open', { source: 'file', query: 'test' })).code === 400);
  check('negative browser rectangle rejected', (await companion.query('browser.bounds', { x: -1, y: 0, width: 100, height: 100 })).code === 400);
  await companion.evaluate(`document.querySelectorAll('.companion-nav button')[1].click()`);
  await waitFor(() => companion.evaluate(`!!document.querySelector('.web-viewport')`), 'browser viewport missing');
  check('browser content gets more than half the companion height', await companion.evaluate(`document.querySelector('.web-viewport').getBoundingClientRect().height > innerHeight / 2`));
  await companion.evaluate(`document.querySelector('.companion-search').requestSubmit()`);
  let webTarget;
  await waitFor(async () => { webTarget = (await pages()).find(page => page.type === 'page' && !page.url.startsWith('https://app.xin-gamemate.invalid/')); return !!webTarget; }, 'external browser missing');
  web = await connect(webTarget); await web.send('Page.enable');
  await web.send('Page.navigate', { url: local });
  await waitFor(() => web.evaluate(`document.title === '网页链路验证'`), 'local webpage not loaded');
  check('external page has no host bridge', await web.evaluate(`typeof gamemateQuery === 'undefined' && typeof gamemateQueryCancel === 'undefined'`));
  check('trusted UI remains isolated while browsing', (await companion.call('library.get', { id: probeId })).id === probeId);
  await web.evaluate(`document.querySelector('#text').focus()`);
  await web.send('Input.imeSetComposition', { text: '中文组合', selectionStart: 4, selectionEnd: 4 });
  check('real CEF supports Chinese composition in the offscreen webpage', await web.evaluate(`document.querySelector('#text').value === '中文组合'`));
  await web.send('Input.insertText', { text: '中文输入' });
  check('real CEF commits Chinese text', await web.evaluate(`document.querySelector('#text').value.includes('中文输入')`));
  await web.evaluate(`document.querySelector('#text').value=''`);
  await run(targetExe, ['--capture', hostPid, path.join(output, 'desktop-web.bmp')], { windowsHide: true });
  await waitFor(async () => (await companion.call('overlay.status')).presents > 0, 'native target did not receive the browser frame', 160);
  check('normal host controller loads the native component into the explicit DX11 test target', (await companion.call('overlay.status')).api === 11);
  await web.evaluate(`document.querySelector('#text').scrollIntoView({block:'center'});new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(resolve)))`);
  const point = await companion.evaluate(`(()=>{const r=document.querySelector('.web-viewport').getBoundingClientRect();return {x:r.x,y:r.y,scale:devicePixelRatio}})()`);
  const field = await web.evaluate(`(()=>{const r=document.querySelector('#text').getBoundingClientRect();return {x:r.x+12,y:r.y+r.height/2}})()`);
  let nativeFocus = true;
  try { await run(targetExe, ['--input', String(graphics.pid), String(Math.round(24 + (point.x + field.x) * point.scale)), String(Math.round(24 + (point.y + field.y) * point.scale)), '游戏内中文'], { windowsHide: true }); }
  catch (error) {
    if (!error.stderr?.includes('foreground focus')) throw error;
    nativeFocus = false; skipped.push('Windows denied foreground focus: native input/keyboard lease checks require manual verification');
  }
  if (nativeFocus) {
    await waitFor(() => web.evaluate(`document.querySelector('#text').value === '游戏内中文'`), 'native input did not reach the offscreen webpage');
    check('native target forwards mouse focus and Unicode keyboard input to the correct webpage', true);
    await run(targetExe, ['--lease', String(graphics.pid), 'block'], { windowsHide: true });
    check('interaction mode blocks game keyboard messages', true);
  }
  await companion.call('overlay.mode', { interactive: false });
  check('companion mode gives up the input lease', !(await companion.call('overlay.status')).interactive);
  if (nativeFocus) {
    await run(targetExe, ['--lease', String(graphics.pid), 'pass'], { windowsHide: true });
    check('companion mode returns keyboard input to the native target', true);
  }
  await companion.call('overlay.mode', { interactive: true });
  check('interaction mode can be restored', (await companion.call('overlay.status')).interactive);
  const beforeVideo = (await companion.call('overlay.status')).frames;
  const video = await web.evaluate(`(async () => {
    const player=document.createElement('video'); player.id='video'; player.style.width='190px'; player.muted=true; player.loop=true; player.src=${JSON.stringify(local + '/video.webm')}; document.body.prepend(player); player.scrollIntoView({block:'start'});
    await player.play();
    await new Promise(resolve=>setTimeout(resolve,600));
    return {time:player.currentTime,decoded:player.getVideoPlaybackQuality().totalVideoFrames};
  })()`);
  check('real CEF decodes the pinned Chromium VP8 fixture over local HTTP', video.time > 0 && video.decoded > 3);
  await waitFor(async () => (await companion.call('overlay.status')).frames > beforeVideo + 4, 'video frames did not update the native frame channel');
  check('video updates reach the same native frame channel', true);
  const webIdBeforeCollapse = webTarget.id;
  const frameBeforeCollapse = await companion.call('overlay.status');
  await companion.evaluate(`document.querySelector('.companion-header button[aria-label="最小化为悬浮图标"]').click()`);
  await waitFor(() => companion.evaluate(`!!document.querySelector('.floating-entry')`), 'game companion did not collapse to its floating entry');
  await waitFor(() => web.evaluate(`document.querySelector('#video').paused`), 'collapsed companion did not pause video');
  const collapsedState = await companion.call('overlay.status');
  check('game minimization keeps the entry visible and gives input back to the game', collapsedState.collapsed && collapsedState.visible && !collapsedState.interactive);
  check('collapse preserves the full browser canvas', collapsedState.frameWidth === frameBeforeCollapse.frameWidth && collapsedState.frameHeight === frameBeforeCollapse.frameHeight);
  if (nativeFocus) {
    await run(targetExe, ['--lease', String(graphics.pid), 'pass'], { windowsHide: true });
    await run(targetExe, ['--floating', String(graphics.pid)], { windowsHide: true });
    check('cross-boundary floating gestures stay paired without expanding the window', (await companion.call('overlay.status')).collapsed);
    await run(targetExe, ['--drag', String(graphics.pid), '46', '46', '46', '46'], { windowsHide: true });
  } else await companion.evaluate(`document.querySelector('.floating-entry').click()`);
  await waitFor(() => companion.evaluate(`!document.querySelector('.floating-entry')`), 'floating entry did not expand the companion');
  await waitFor(async () => (await companion.call('overlay.status')).uiFrames > collapsedState.uiFrames, 'expanded content did not repaint');
  check('floating entry restores the same webpage and search page', (await pages()).some(page => page.id === webIdBeforeCollapse) && await companion.evaluate(`!!document.querySelector('.companion-nav button[aria-current="page"]') && document.querySelector('.companion-nav button[aria-current="page"]').textContent === '搜索'`));
  check('restoring the companion keeps video paused for manual playback', await web.evaluate(`document.querySelector('#video').paused`));
  await companion.call('window.show');
  check('restoring an attached companion keeps its desktop host hidden', !(await companion.call('app.info')).windowVisible);
  await run(targetExe, ['--capture', hostPid, path.join(output, 'companion-expanded.bmp')], { windowsHide: true });
  await companion.call('window.hide');
  await waitFor(() => web.evaluate(`document.querySelector('#video').paused`), 'hidden companion did not pause the video');
  check('hiding pauses the video through the normal host lifecycle', true);
  await companion.call('window.show');
  await web.evaluate(`document.querySelector('a[download]').click()`);
  await waitFor(async () => (await companion.call('browser.status')).error.includes('下载'), 'download was not rejected');
  check('download remains blocked without a save dialog', true);
  await web.evaluate(`window.open('steam://run/123456789')`);
  await waitFor(async () => (await companion.call('browser.status')).error.includes('外部应用'), 'external application was not blocked');
  check('webpage cannot invoke external applications', true);
  await web.evaluate(`document.querySelector('button').click()`);
  await waitFor(() => web.evaluate(`location.pathname === '/next'`), 'web popup did not navigate internally');
  check('ordinary popup navigation stays in the existing low-privilege browser', (await pages()).filter(page => page.type === 'page').length === 3);
  await companion.call('browser.action', { action: 'close' });
  check('browser close request returns through the trusted bridge', true);
  await companion.call('browser.open', { source: 'bing', query: 'closing lifecycle verification' });
  check('new search is accepted while the old browser closes', true);
  let reopenedTarget;
  await waitFor(async () => { reopenedTarget = (await pages()).find(page => page.type === 'page' && page.id !== webTarget.id && page.url.startsWith('https://www.bing.com/')); return !!reopenedTarget; }, 'search submitted during close did not reopen');
  check('search during asynchronous browser close opens a fresh browser', true);
  const reopened = await connect(reopenedTarget);
  await reopened.send('Page.enable'); await reopened.send('Page.navigate', { url: local });
  await waitFor(() => reopened.evaluate(`document.title === '网页链路验证'`), 'reopened browser did not render');
  check('reopened browser retains the low-privilege boundary', await reopened.evaluate(`typeof gamemateQuery === 'undefined'`));
  await companion.evaluate(`(()=>{const input=document.querySelector('#companion-opacity');Object.getOwnPropertyDescriptor(HTMLInputElement.prototype,'value').set.call(input,'75');input.dispatchEvent(new Event('input',{bubbles:true}))})()`);
  await waitFor(async () => (await companion.call('overlay.status')).opacity === 75, 'footer opacity did not apply while browsing');
  check('inline opacity can be adjusted while the same external page remains open', (await pages()).some(page => page.id === reopenedTarget.id));
  await companion.call('window.opacity', { id: probeId, opacity: 100 });
  check('the removed disconnect operation is rejected by the host', !(await companion.query('overlay.detach')).ok);
  await companion.call('browser.action', { action: 'close' });
  await waitFor(async () => !(await pages()).some(page => page.id === reopenedTarget.id), 'external browser did not close');
  check('web browser closes through the CEF lifecycle', true);
  if (nativeFocus) {
    const before = await companion.call('overlay.status');
    const x = before.left + Math.floor(before.frameWidth / 2), y = before.top + 35;
    await run(targetExe, ['--drag', String(graphics.pid), String(x), String(y), String(x + 34), String(y + 22)], { windowsHide: true });
    await waitFor(async () => { const state = await companion.call('overlay.status'); return state.left === before.left + 34 && state.top === before.top + 22; }, 'native header drag did not move the overlay');
    check('game header dragging updates the presented position through normal input', true);
    const previousPixel = await run(targetExe, ['--pixel', String(graphics.pid), String(before.left + 2), String(before.top + 2)], { windowsHide: true });
    check('moving the companion clears its old pixels from the real verification back buffer', Number(previousPixel.stdout.trim()) === 0);
    const moved = await companion.call('overlay.status');
    const right = moved.left + moved.frameWidth - 2, bottom = moved.top + moved.frameHeight - 2;
    await run(targetExe, ['--drag', String(graphics.pid), String(right), String(bottom), String(right + 36), String(bottom + 24)], { windowsHide: true });
    // Native geometry uses physical pixels; CEF rounds through integral DIPs.
    const scale = await companion.evaluate('devicePixelRatio');
    const framePixels = value => Math.ceil(Math.floor(value / scale) * scale);
    await waitFor(async () => { const state = await companion.call('overlay.status'); return state.geometryWidth === moved.geometryWidth + 36 && state.geometryHeight === moved.geometryHeight + 24 && state.frameWidth === framePixels(state.geometryWidth) && state.frameHeight === framePixels(state.geometryHeight); }, 'native edge drag did not resize the geometry and its CEF frame');
    check('game edge resizing updates the actual CEF frame dimensions', true);
    const resized = await companion.call('overlay.status');
    await companion.call('window.minimize');
    await waitFor(async () => (await companion.call('overlay.status')).collapsed, 'entry did not collapse for dragging');
    await run(targetExe, ['--drag', String(graphics.pid), String(resized.left + 20), String(resized.top + 20), String(resized.left + 60), String(resized.top + 55)], { windowsHide: true });
    await waitFor(async () => { const state = await companion.call('overlay.status'); return state.left === resized.left + 40 && state.top === resized.top + 35; }, 'floating entry did not move');
    check('dragging the game floating entry preserves its collapsed state', (await companion.call('overlay.status')).collapsed);
    const dragged = await companion.call('overlay.status');
    await run(targetExe, ['--cancel-drag', String(graphics.pid), String(dragged.left + 20), String(dragged.top + 20)], { windowsHide: true });
    await waitFor(async () => { const state = await companion.call('overlay.status'); return state.left === dragged.left + 10 && state.top === dragged.top + 5; }, 'floating drag cancellation did not release the gesture');
    check('a cancelled floating drag does not follow later button-free mouse movement', (await companion.call('overlay.status')).collapsed);
    await companion.call('window.show');
  }
  await writeFile(path.join(output, 'browser-smoke.json'), JSON.stringify({ verifiedAt: new Date().toISOString(), checks, skipped, video, evidence: 'Real CEF, pinned Chromium VP8 fixture over local HTTP, native DX11 target through normal host controller', unverified: ['real games', 'exclusive fullscreen', 'protected environments', 'manual Chinese IME candidate UI', 'real video websites', 'performance targets'] }, null, 2));
  console.log(`Verified ${checks.length} browser/native integration checks; ${skipped.length} explicit skips.`);
} catch (error) {
  const diagnostics = {};
  diagnostics.graphics = { pid: graphics?.pid, exitCode: graphics?.exitCode, signal: graphics?.signalCode };
  try { diagnostics.sessions = await main?.call('session.status'); diagnostics.entry = await main?.call('library.get', { id: probeId }); } catch {}
  try { diagnostics.overlay = await companion?.call('overlay.status'); diagnostics.companion = await companion?.evaluate(`({active:document.activeElement?.tagName,search:document.querySelector('.companion-search input')?.value,scale:devicePixelRatio,header:(()=>{const h=document.querySelector('.companion-header');const r=h?.getBoundingClientRect();return h?{x:r.x,y:r.y,width:r.width,height:r.height,region:getComputedStyle(h).webkitAppRegion,point:document.elementFromPoint(320,35)?.outerHTML}:null})()})`); diagnostics.web = await web?.evaluate(`({active:document.activeElement?.tagName,value:document.querySelector('#text')?.value,scale:devicePixelRatio,visibility:document.visibilityState,video:(()=>{const p=document.querySelector('#video');if(!p)return null;const r=p.getBoundingClientRect();return {time:p.currentTime,paused:p.paused,decoded:p.getVideoPlaybackQuality().totalVideoFrames,rect:{x:r.x,y:r.y,width:r.width,height:r.height}}})()})`); } catch {}
  await writeFile(path.join(output, 'browser-failure.json'), JSON.stringify({ error: error.message, checks, diagnostics, graphicsLog }, null, 2)); throw error;
} finally {
  if (main) { try { await main.call('app.quit'); } catch {} }
  if (graphics?.pid) graphics.kill();
  for (const session of sessions) session.close();
  await new Promise(resolve => fixture.close(resolve));
}
