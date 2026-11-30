// Real CEF + a native DX11 or Vulkan target. Local fixture checks are explicitly
// separate from real website results and never stand in for a real game.
import assert from 'node:assert/strict';
import { createServer } from 'node:http';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { execFile, spawn } from 'node:child_process';
import { promisify } from 'node:util';
import path from 'node:path';

const arguments_ = process.argv.slice(2), nativeIme = arguments_.includes('--native-ime'), nativeImeReset = arguments_.includes('--ime-reset'), nativeImeGetMessage = arguments_.includes('--get-message');
const [portArg, probeId, hostPid, targetArg, outputArg, mediaArg, h264AacArg] = arguments_.filter(argument => !['--native-ime','--ime-reset','--get-message','--compatibility','--vulkan'].includes(argument) && !argument.startsWith('--graphics-helper='));
const port = Number(portArg), targetExe = path.resolve(targetArg), output = path.resolve(outputArg);
const helperExe = path.resolve(arguments_.find(argument => argument.startsWith('--graphics-helper='))?.slice('--graphics-helper='.length) ?? targetExe);
const vulkan = arguments_.includes('--vulkan');
if (!Number.isInteger(port) || !probeId || !/^\d+$/.test(hostPid)) throw Error('Usage: <debug-port> <probe-id> <host-pid> <graphics-test-exe> <output> <vp8-webm> [h264-aac-mp4]');
await mkdir(output, { recursive: true });
const videoBytes = await readFile(path.resolve(mediaArg));
assert.ok(videoBytes.includes(Buffer.from('V_VP8')), 'the pinned media fixture contains VP8 video');
const h264AacBytes = h264AacArg ? await readFile(path.resolve(h264AacArg)) : null;
if (h264AacBytes) assert.ok(h264AacBytes.includes(Buffer.from('avc1')) && h264AacBytes.includes(Buffer.from('mp4a')), 'the additional MP4 fixture contains AVC video and AAC audio');
const checks = [], sessions = [], skipped = [];
const resizeTrace = [], foregroundInterruptions = [];
const guideLayouts = {};
const run = promisify(execFile);
let graphics;
let graphicsLog = '';
let h264Aac = null;
let nativeImeProof = null;
const fixture = createServer((request, response) => {
  if (request.url === '/video.mp4' && h264AacBytes) {
    response.writeHead(200, { 'Content-Type': 'video/mp4', 'Content-Length': h264AacBytes.length }); response.end(h264AacBytes); return;
  }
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
  const evaluate = async (expression, userGesture = false) => { const result = await send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true, userGesture }); if (result.exceptionDetails) throw Error(result.exceptionDetails.exception?.description ?? result.exceptionDetails.text); return result.result.value; };
  const query = async (method, params) => evaluate(`new Promise(resolve=>window.gamemateQuery({request:${JSON.stringify(JSON.stringify({ version: 1, method, ...(params ? { params } : {}) }))},persistent:false,onSuccess:value=>resolve({ok:true,value:JSON.parse(value)}),onFailure:(code,message)=>resolve({ok:false,code,message})}))`);
  const call = async (method, params) => { const result = await query(method, params); if (!result.ok) throw Error(result.message); return result.value; };
  const session = { socket, send, evaluate, query, call, close() { socket.close(); for (const item of pending.values()) clearTimeout(item.timer); pending.clear(); } }; sessions.push(session); return session;
}
let main, companion, web;
const center = selector => companion.evaluate(`(() => {
  const r = document.querySelector(${JSON.stringify(selector)}).getBoundingClientRect();
  return { x: r.x + r.width / 2, y: r.y + r.height / 2, scale: devicePixelRatio };
})()`);
async function guideLayout() {
  return companion.evaluate(`(() => {
    const bounds = node => { const {x,y,right,bottom,width,height} = node.getBoundingClientRect(); return {x,y,right,bottom,width,height}; };
    const rect = selector => bounds(document.querySelector(selector));
    const nav = document.querySelector('.companion-nav');
    const selected = getComputedStyle(nav.querySelector('[aria-current]')), other = getComputedStyle(nav.querySelector('button:not([aria-current])'));
    return { width: innerWidth, height: innerHeight, scale: devicePixelRatio,
      nav: [...nav.querySelectorAll('button')].map(bounds),
      pillNav: selected.boxShadow === 'none' && selected.borderWidth === '0px' &&
        selected.backgroundColor !== other.backgroundColor,
      search: rect('.companion-search button[type="submit"]'), input: rect('.companion-search input'),
      mode: rect('.companion-mode'), minimize: rect('[aria-label="最小化为悬浮图标"]'),
      tabs: rect('.guide-tabs'), web: rect('.web-viewport'), notice: document.querySelector('.browser-error')?.textContent ?? null };
  })()`);
}
async function focusGraphics() {
  try { await run(helperExe, ['--focus', String(graphics.pid)], { windowsHide: true }); }
  catch (error) {
    if (error.code !== 3) throw error;
    await writeFile(path.join(output, 'focus-required.json'), JSON.stringify({ pid: graphics.pid, error: error.stderr }));
    console.log('Waiting for the graphics verification window to be focused; no input checks will be skipped.');
    await waitFor(async () => { try { await run(helperExe, ['--foreground', String(graphics.pid)], { windowsHide: true }); return true; } catch { return false; } }, 'Focus the explicit graphics verification window to run the native input checks', 1800);
  }
}
try {
  await waitFor(async () => { try { return (await pages()).some(page => page.url === 'https://app.xin-gamemate.invalid/index.html'); } catch { return false; } }, 'host did not start', 300);
  main = await connect((await pages()).find(page => page.url === 'https://app.xin-gamemate.invalid/index.html'));
  await waitFor(() => main.evaluate(`typeof gamemateQuery === 'function' && !!document.querySelector('.app-shell')`), 'trusted host UI did not become ready');
  // Let the normal session recognizer associate the actual graphics process.
  // Host PID 0 disables the fixture's legacy explicit overlay-attach message.
  const compatibility = process.argv.includes('--compatibility');
  graphics = spawn(targetExe, ['--serve', '0', ...(nativeImeReset ? ['--ime-reset'] : nativeIme ? ['--ime-disabled'] : []), ...(nativeImeGetMessage ? ['--get-message'] : []), ...(compatibility ? ['--no-present'] : [])], { windowsHide: true, stdio: ['ignore', 'pipe', 'pipe'] });
  graphics.stdout.on('data', data => { graphicsLog += data; }); graphics.stderr.on('data', data => { graphicsLog += data; }); graphics.on('error', error => { graphicsLog += error.message; });
  await waitFor(async () => (await main.call('session.status')).entries.some(entry=>entry.id===probeId && entry.status==='running'), 'actual graphics process was not recognized');
  await focusGraphics();
  let target;
  await waitFor(async () => { target = (await pages()).find(page => page.url.endsWith('#companion/' + probeId)); return !!target; }, 'companion not created');
  companion = await connect(target);
  await waitFor(() => companion.evaluate(`!!document.querySelector('.companion-nav') && !!document.querySelector('.floating-entry')`), 'companion entry not ready');
  if (compatibility) {
    const initial = await main.call('overlay.status');
    await waitFor(async () => (await main.call('overlay.status')).phase === 'waiting', 'missing presentation did not produce a diagnosable waiting state', 200);
    const failure = await main.call('overlay.status');
    check('component readiness without actual presentation is not reported as usable', failure.failureStage === 'presentation_entry' && failure.failureCode === 258 && failure.presentCalls === 0 && failure.entryId === probeId);
    const entries = await main.call('library.list'), entry = entries.find(item => item.id === probeId);
    await main.evaluate(`[...document.querySelectorAll('.game-title')].find(button=>button.textContent===${JSON.stringify(entry.name)})?.click()`);
    await waitFor(() => main.evaluate(`document.querySelector('[aria-label="伴侣接入状态"]')?.textContent.includes('等待游戏画面')`), 'main window does not expose the waiting in-game connection');
    const screenshot = await main.send('Page.captureScreenshot', { format: 'png' }); await writeFile(path.join(output, 'overlay-waiting-details.png'), Buffer.from(screenshot.data, 'base64'));
    check('connection diagnostics remain available outside the invisible companion', await main.evaluate(`document.querySelector('[aria-label="伴侣接入状态"]').textContent.includes('0x102')`));
    await delay(1200);
    check('waiting for the same target does not trigger a polling injection loop', (await main.call('overlay.status')).phase === 'waiting');
    await run(helperExe, ['--presentation', String(graphics.pid), 'resume'], { windowsHide: true });
    await waitFor(async () => (await main.call('overlay.status')).phase === 'attached', 'late game presentation did not recover the same process and window', 160);
    check('late game presentation displays the entry without restarting or changing focus', (await main.call('overlay.status')).targetPid === graphics.pid);
    const recovered = await main.call('overlay.status');
    await writeFile(path.join(output, 'recovery-geometry.json'), JSON.stringify({ initial, recovered }, null, 2));
    check('waiting and automatic recovery preserve the game window geometry', recovered.geometryWidth === initial.geometryWidth && recovered.geometryHeight === initial.geometryHeight);
    await main.evaluate(`document.querySelector('.theater-back')?.click()`);
    await focusGraphics();
  }
  await waitFor(async () => (await companion.call('overlay.status')).presents > 0, 'automatic game entry did not reach the native frame channel', 160);
  check('actual game detection displays an entry without expanding content', (await companion.call('overlay.status')).collapsed);
  await companion.evaluate(`document.querySelector('.floating-entry').click()`);
  await waitFor(() => companion.evaluate(`!document.querySelector('.floating-entry')`), 'game entry did not expand');
  check('companion has compact window controls without a game title or source block', await companion.evaluate(`!document.querySelector('.companion-header img,.companion-header h1,.companion-header .game-source') && !!document.querySelector('.companion-header .companion-mode + button[aria-label="最小化为悬浮图标"]')`));
  check('companion footer exposes inline opacity on the left and shortcuts aligned right', await companion.evaluate(`!!document.querySelector('.companion-shortcuts #companion-opacity') && getComputedStyle(document.querySelector('.companion-shortcuts > small')).textAlign==='right' && !document.querySelector('button[aria-label="窗口设置"]')`));
  const expandedAnchor = await companion.call('overlay.status');
  const minimizeAnchor = await companion.evaluate(`(()=>{const r=document.querySelector('button[aria-label="最小化为悬浮图标"]').getBoundingClientRect();return {x:(r.x+r.width/2-22)*devicePixelRatio,y:(r.y+r.height/2-22)*devicePixelRatio}})()`);
  await companion.evaluate(`document.querySelector('.companion-header button[aria-label="最小化为悬浮图标"]').click()`);
  await waitFor(() => companion.evaluate(`!!document.querySelector('.floating-entry')`), 'game companion did not collapse to its floating entry');
  check('game minimization keeps a usable floating entry', (await companion.call('overlay.status')).collapsed && (await companion.call('overlay.status')).visible);
  await waitFor(async () => { const state = await companion.call('overlay.status'); return Math.abs(state.left - expandedAnchor.left - minimizeAnchor.x) <= 1 && Math.abs(state.top - expandedAnchor.top - minimizeAnchor.y) <= 1; }, 'floating entry is not anchored to the actual minimize button');
  check('floating entry is centered at the minimize button rather than the window origin', true);
  await writeFile(path.join(output, 'companion-floating.png'), Buffer.from((await companion.send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
  await companion.evaluate(`document.querySelector('.floating-entry').click()`);
  await waitFor(() => companion.evaluate(`!document.querySelector('.floating-entry')`), 'game entry did not restore the companion');
  check('companion uses the trusted document and normal host bridge', (await companion.call('overlay.status')).visible);
  check('main UI cannot operate the companion browser', !(await main.query('browser.open', { source: 'baidu', query: 'test' })).ok);
  check('companion cannot launch the main-window file picker', (await companion.query('library.pickManual')).code === 403);
  check('companion cannot start the main-window import workflow', (await companion.query('library.scanSteam')).code === 403);
  check('arbitrary URL and unknown source rejected', (await companion.query('browser.open', { source: 'file', query: 'test' })).code === 400);
  check('negative browser rectangle rejected', (await companion.query('browser.bounds', { x: -1, y: 0, width: 100, height: 100 })).code === 400);
  check('a superseded native layout is distinct from an invalid bridge request',
    (await companion.query('browser.bounds', { x: await companion.evaluate('innerWidth'), y: 0, width: 1, height: 10 })).code === 409);
  await companion.evaluate(`document.querySelectorAll('.companion-nav button')[1].click()`);
  await waitFor(() => companion.evaluate(`!!document.querySelector('.web-viewport')`), 'browser viewport missing');
  check('browser content gets more than half the companion height', await companion.evaluate(`document.querySelector('.web-viewport').getBoundingClientRect().height > innerHeight / 2`));
  check('browser controls precede the source selector and the association row is removed', await companion.evaluate(`!document.querySelector('.companion-browser input[type="checkbox"]') && document.querySelector('.companion-search').firstElementChild.classList.contains('companion-browser-tools')`));
  await waitFor(() => companion.evaluate(`!document.querySelector('.companion-search button[type="submit"]').disabled`), 'search did not become actionable');
  await companion.evaluate(`document.querySelector('.companion-search').requestSubmit()`);
  let webTarget;
  await waitFor(async () => { webTarget = (await pages()).find(page => page.type === 'page' && !page.url.startsWith('https://app.xin-gamemate.invalid/')); return !!webTarget; }, 'external browser missing');
  web = await connect(webTarget); await web.send('Page.enable');
  const searchUrl = new URL(webTarget.url);
  const expectedName = (await companion.call('library.get', { id: probeId })).name;
  check('search still automatically includes the current game name without a checkbox', (searchUrl.searchParams.get('wd') ?? searchUrl.searchParams.get('word')) === expectedName);
  await web.send('Page.navigate', { url: local });
  await waitFor(() => web.evaluate(`document.title === '网页链路验证'`), 'local webpage not loaded');
  check('external page has no host bridge', await web.evaluate(`typeof gamemateQuery === 'undefined' && typeof gamemateQueryCancel === 'undefined'`));
  check('companion root document stays transparent so composited web pages remain visible in dark theme', await companion.evaluate(`getComputedStyle(document.documentElement).backgroundColor === 'rgba(0, 0, 0, 0)' && getComputedStyle(document.body).backgroundColor === 'rgba(0, 0, 0, 0)'`));
  check('search source selector keeps 4-character source labels on a single line', await companion.evaluate(`(() => { const s = document.querySelector('.companion-search select'); const prev = s.value; s.value = 'bilibili'; s.dispatchEvent(new Event('change', { bubbles: true })); const r = s.getBoundingClientRect(); const ok = r.height <= 29 && s.scrollHeight <= s.clientHeight + 1; s.value = prev; s.dispatchEvent(new Event('change', { bubbles: true })); return ok; })()`));
  check('search source selector includes Xiaoheihe and keeps it on a single line', await companion.evaluate(`(() => { const s = document.querySelector('.companion-search select'); const opt = [...s.options].find(o => o.value === 'xiaoheihe'); if (!opt || opt.textContent !== '小黑盒') return false; const prev = s.value; s.value = 'xiaoheihe'; s.dispatchEvent(new Event('change', { bubbles: true })); const r = s.getBoundingClientRect(); const ok = r.height <= 29 && s.scrollHeight <= s.clientHeight + 1; s.value = prev; s.dispatchEvent(new Event('change', { bubbles: true })); return ok; })()`));
  check('trusted UI remains isolated while browsing', (await companion.call('library.get', { id: probeId })).id === probeId);
  const savedUrl = await web.evaluate('location.href');
  await companion.evaluate(`(()=>{const input=document.querySelector('.companion-search input');Object.getOwnPropertyDescriptor(HTMLInputElement.prototype,'value').set.call(input,'保留搜索草稿');input.dispatchEvent(new Event('input',{bubbles:true}));document.querySelectorAll('.companion-nav button')[0].click()})()`);
  await waitFor(() => companion.evaluate(`document.querySelector('.companion-browser').hidden`), 'search page did not hide');
  check('leaving search retains the existing low-privilege browser instance', (await pages()).some(page => page.id === webTarget.id));
  await companion.evaluate(`document.querySelectorAll('.companion-nav button')[1].click()`);
  await waitFor(() => companion.evaluate(`!document.querySelector('.companion-browser').hidden`), 'search page did not return');
  check('returning to search retains the draft and current webpage without navigation', await companion.evaluate(`document.querySelector('.companion-search input').value==='保留搜索草稿'`) && await web.evaluate(`location.href === ${JSON.stringify(savedUrl)}`));
  await waitFor(() => companion.evaluate(`document.querySelector('button[aria-label="纠正游戏识别"]')?.disabled === false`), 'recognized game correction control did not become ready');
  await companion.evaluate(`document.querySelector('button[aria-label="纠正游戏识别"]').click()`);
  await waitFor(() => companion.evaluate(`!!document.querySelector('.association-modal[open]')`), 'in-game correction layer did not open');
  check('correction stays on the same companion document with the native overlay attached', (await companion.call('overlay.status')).phase === 'attached' && (await companion.call('overlay.status')).targetForeground && !(await companion.call('app.info')).windowVisible && (await pages()).some(page => page.id === webTarget.id));
  await companion.evaluate(`document.querySelector('.association-modal .modal-footer button').click()`);
  await waitFor(() => companion.evaluate(`!document.querySelector('.association-modal')`), 'correction layer did not close');
  check('cancelling correction keeps the search draft, webpage and foreground game', await companion.evaluate(`document.querySelector('.companion-search input').value==='保留搜索草稿'`) && (await companion.call('overlay.status')).targetForeground && (await pages()).some(page => page.id === webTarget.id));
  await companion.evaluate(`document.querySelector('button[aria-label="纠正游戏识别"]').click()`);
  await waitFor(() => companion.evaluate(`!!document.querySelector('#association-game')`), 'correction options did not load');
  await companion.evaluate(`(()=>{const select=document.querySelector('#association-game');select.value=${JSON.stringify(probeId)};select.dispatchEvent(new Event('change',{bubbles:true}));document.querySelector('.association-confirm input').click()})()`);
  await waitFor(() => companion.evaluate(`!document.querySelector('.association-modal .primary-button').disabled`), 'correction confirmation did not become available');
  await companion.evaluate(`document.querySelector('.association-modal .primary-button').click()`);
  await waitFor(() => companion.evaluate(`!document.querySelector('.association-modal')`), 'confirmed correction did not close');
  check('confirming the existing installation retains the overlay, webpage and draft without leaving the game', (await companion.call('overlay.status')).targetForeground && (await companion.call('overlay.status')).phase === 'attached' && (await pages()).some(page => page.id === webTarget.id) && await companion.evaluate(`document.querySelector('.companion-search input').value==='保留搜索草稿'`));
  check('external webpage uses 100 percent default zoom independently of companion controls', Math.abs((await web.evaluate('devicePixelRatio')) / (await companion.evaluate('devicePixelRatio')) - 1.0) < 0.02);
  check('external webpage defaults to mobile view UA for portrait reading', (await companion.call('browser.status')).desktopMode === false && (await web.evaluate('navigator.userAgent')).includes('Mobile'));
  await companion.evaluate(`document.querySelector('.companion-view-mode').click()`);
  await waitFor(async () => (await companion.call('browser.status')).desktopMode === true, 'view mode button did not switch tab to desktop mode');
  await waitFor(async () => !(await web.evaluate('navigator.userAgent')).includes('Mobile'), 'desktop view mode did not clear mobile UA');
  check('per-tab view mode toggle switches cleanly to desktop UA', true);
  await companion.evaluate(`document.querySelector('.companion-view-mode').click()`);
  await waitFor(async () => (await companion.call('browser.status')).desktopMode === false, 'view mode button did not switch tab back to mobile mode');
  await waitFor(async () => (await web.evaluate('navigator.userAgent')).includes('Mobile'), 'mobile view mode did not restore mobile UA');
  check('per-tab view mode toggle switches cleanly back to mobile UA', true);
  await web.evaluate(`document.querySelector('#text').focus()`);
  await web.send('Input.imeSetComposition', { text: '中文组合', selectionStart: 4, selectionEnd: 4 });
  check('real CEF supports Chinese composition in the offscreen webpage', await web.evaluate(`document.querySelector('#text').value === '中文组合'`));
  await web.send('Input.insertText', { text: '中文输入' });
  check('real CEF commits Chinese text', await web.evaluate(`document.querySelector('#text').value.includes('中文输入')`));
  await web.evaluate(`document.querySelector('#text').value=''`);
  await run(helperExe, ['--capture', hostPid, path.join(output, 'desktop-web.bmp')], { windowsHide: true });
  await waitFor(async () => (await companion.call('overlay.status')).presents > 0, 'native target did not receive the browser frame', 160);
  check('normal host controller uses the actual ' + (vulkan ? 'Vulkan' : 'DX11') + ' test backend', (await companion.call('overlay.status')).api === (vulkan ? 100 : 11));
  await web.evaluate(`document.querySelector('#text').scrollIntoView({block:'center'});new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(resolve)))`);
  const point = await companion.evaluate(`(()=>{const r=document.querySelector('.web-viewport').getBoundingClientRect();return {x:r.x,y:r.y,scale:devicePixelRatio}})()`);
  const field = await web.evaluate(`(()=>{const r=document.querySelector('#text').getBoundingClientRect();return {x:r.x+12,y:r.y+r.height/2}})()`);
  let nativeFocus = true;
  const webZoom = (await web.evaluate('devicePixelRatio')) / point.scale;
  const gamePosition = await companion.call('overlay.status');
  if (nativeIme) {
    const contextBefore = Number((await run(helperExe, ['--ime-context', String(graphics.pid)], { windowsHide: true })).stdout.trim());
    const draft = await companion.evaluate(`document.querySelector('.companion-search input').value`);
    await companion.evaluate(`(()=>{window.__nativeImeEvents=[];const input=document.querySelector('.companion-search input');for(const type of ['compositionstart','compositionupdate','compositionend','input'])input.addEventListener(type,event=>window.__nativeImeEvents.push({type:event.type,data:event.data,isComposing:event.isComposing}));Object.getOwnPropertyDescriptor(HTMLInputElement.prototype,'value').set.call(input,'');input.dispatchEvent(new Event('input',{bubbles:true}))})()`);
    const query = await companion.evaluate(`(()=>{const r=document.querySelector('.companion-search input').getBoundingClientRect();return {x:r.x+12,y:r.y+r.height/2}})()`);
    await run(helperExe, ['--input', String(graphics.pid), String(Math.round(gamePosition.left + query.x * point.scale)), String(Math.round(gamePosition.top + query.y * point.scale)), ''], { windowsHide: true });
    await waitFor(async () => (await companion.call('overlay.status')).imeActive, 'the native input context did not activate for the trusted search field');
    const prepare = await run(helperExe, ['--prepare-ime', String(graphics.pid)], { windowsHide: true });
    const initialMode = Number(prepare.stdout.match(/IME_STATE (\d+)/)?.[1]);
    const physical = (action,...values) => run(helperExe, ['--game-'+action,String(graphics.pid),targetExe,...values], { windowsHide:true });
    let candidateProof, imeFailure;
    try {
      await physical('type','abc');
      await physical('toggle');
      await physical('type','zhongwen');
      await waitFor(()=>companion.evaluate(`window.__nativeImeEvents.filter(event=>event.type==='compositionupdate').at(-1)?.data?.replaceAll("'",'')==='zhongwen'`),'the complete phonetic input was not processed before candidate selection');
      let state;
      await waitFor(async()=>{state=await companion.call('overlay.status');return state.candidateCount>=2 && state.candidateWords?.length===state.candidateCount;},'Chinese composition has no visible, selectable candidate list');
      candidateProof = { words:state.candidateWords,bounds:{left:state.candidateLeft,top:state.candidateTop,width:state.candidateWidth,height:state.candidateHeight},tsf:state.imeTsfState,events:state.imeCandidateEvents,bytes:state.imeCandidateBytes };
      nativeImeProof = {initialMode,candidates:candidateProof};
      await physical('capture',path.join(output,'native-ime-composition.bmp'));
      const expected = 'abc'+state.candidateWords[1];
      await physical('click',String(state.candidateLeft+Math.round(24*point.scale)),String(state.candidateTop+Math.round((6+45)*point.scale)));
      await waitFor(()=>companion.evaluate(`document.querySelector('.companion-search input').value===${JSON.stringify(expected)} && window.__nativeImeEvents.some(event=>event.type==='compositionend')`),'clicking the second visible candidate did not commit that word');
      check('the rendered second candidate is clickable and commits its actual word',true);
      await physical('toggle'); await physical('type','abc'); await physical('toggle'); await physical('type','ceshi');
      await waitFor(async()=>(await companion.call('overlay.status')).candidateCount>0,'the candidate list did not reopen after switching back to Chinese');
      await physical('type',' ');
      await waitFor(()=>companion.evaluate(`window.__nativeImeEvents.filter(event=>event.type==='compositionend').length>=2`),'Space did not commit the second Chinese composition');
      await waitFor(async()=>(await companion.call('overlay.status')).candidateCount===0,'candidate list did not close after commit');
      const valueBeforeWidths = await companion.evaluate(`document.querySelector('.companion-search input').value`);
      const compose = async (phonetic, file) => {
        await physical('type',phonetic);
        await waitFor(()=>companion.evaluate(`window.__nativeImeEvents.filter(event=>event.type==='compositionupdate').at(-1)?.data?.replaceAll("'",'')===${JSON.stringify(phonetic)}`),'complete width-test composition did not arrive');
        let value;
        await waitFor(async()=>{value=await companion.call('overlay.status');return value.candidateCount>0&&value.candidateWords?.length===value.candidateCount;},'width-test candidates missing');
        await physical('capture',path.join(output,file));return value;
      };
      const chooseFirst = async value => physical('click',String(value.candidateLeft+Math.round(20*point.scale)),String(value.candidateTop+Math.round(21*point.scale)));
      const long = await compose('zhonghuarenmingongheguo','native-ime-width-long.bmp');
      check('long actual IME candidates expand to their measured word width',long.candidateWidth>candidateProof.bounds.width);
      await chooseFirst(long);
      const afterLong = valueBeforeWidths+long.candidateWords[0];
      await waitFor(()=>companion.evaluate(`document.querySelector('.companion-search input').value===${JSON.stringify(afterLong)}`),'long candidate did not commit');
      const short = await compose('ni','native-ime-width-short.bmp');
      check('short actual IME candidates shrink again without a fixed blank panel',short.candidateWidth<long.candidateWidth);
      candidateProof.widths = {short:short.candidateWidth,long:long.candidateWidth};
      const pageDown = await physical('key','PageDown');
      console.log(pageDown.stdout.match(/KEY_SCAN .*/)?.[0] ?? 'candidate navigation scan not reported');
      let nextPage;
      await waitFor(async()=>{nextPage=await companion.call('overlay.status');assert.ok(nextPage.targetForeground,'External foreground change interrupted candidate paging');return nextPage.candidateCount>0&&JSON.stringify(nextPage.candidateWords)!==JSON.stringify(short.candidateWords);},'PageDown did not change the visible candidates');
      await physical('capture',path.join(output,'native-ime-page2.bmp'));
      await physical('key','PageUp');
      await waitFor(async()=>JSON.stringify((await companion.call('overlay.status')).candidateWords)===JSON.stringify(short.candidateWords),'PageUp did not restore the first candidate page');
      check('candidate paging changes the actual visible list and restores its original page',true);
      await chooseFirst(short);
      await waitFor(()=>companion.evaluate(`document.querySelector('.companion-search input').value===${JSON.stringify(afterLong+short.candidateWords[0])}`),'short candidate did not commit after paging');
      candidateProof.widths = {short:short.candidateWidth,long:long.candidateWidth,nextPage:nextPage.candidateWidth};
    } catch (error) { imeFailure=error; throw error; }
    finally { try { await run(helperExe,['--restore-ime',String(graphics.pid)],{windowsHide:true}); } catch(error) { if(!imeFailure) throw error; console.error('IME fixture restoration failed after the original error:',error.message); } }
    nativeImeProof = await companion.evaluate(`({value:document.querySelector('.companion-search input').value,events:window.__nativeImeEvents})`);
    nativeImeProof.candidates = candidateProof;
    nativeImeProof.initialMode = initialMode;
    nativeImeProof.shortcut = 'Ctrl+Space';
    check('system Chinese IME composes and commits into the trusted search field', /[\u3400-\u9fff]/u.test(nativeImeProof.value) && nativeImeProof.events.some(event=>event.type==='compositionstart') && nativeImeProof.events.some(event=>event.type==='compositionend'));
    const firstComposition = nativeImeProof.events.findIndex(event=>event.type==='compositionstart');
    check('the first Ctrl+Space enables Chinese from an English starting state', !(nativeImeProof.initialMode & 1) && firstComposition >= 0 && nativeImeProof.events.slice(0,firstComposition).filter(event=>event.type==='input').map(event=>event.data??'').join('')==='abc');
    const englishInput = nativeImeProof.events.filter(event=>event.type==='input' && !event.isComposing && /^[a-z]$/i.test(event.data??'')).map(event=>event.data).join('');
    check('Ctrl+Space switches the native IME to English and back', /abc/i.test(englishInput) && nativeImeProof.events.filter(event=>event.type==='compositionend').length >= 2);
    check('real IME typing leaves the game in the foreground', (await companion.call('overlay.status')).targetForeground);
    await companion.evaluate(`(()=>{const input=document.querySelector('.companion-search input');Object.getOwnPropertyDescriptor(HTMLInputElement.prototype,'value').set.call(input,${JSON.stringify(draft)});input.dispatchEvent(new Event('input',{bubbles:true}))})()`);
    await run(helperExe, ['--input', String(graphics.pid), '1', '1', ''], { windowsHide: true });
    await waitFor(async () => !(await companion.call('overlay.status')).imeActive, 'the game input context was not released after clicking the game area');
    const contextAfter = Number((await run(helperExe, ['--ime-context', String(graphics.pid)], { windowsHide: true })).stdout.trim());
    nativeImeProof.contextBefore = contextBefore; nativeImeProof.contextAfter = contextAfter;
    check('leaving the search field restores the game input context even when the game disabled IME', contextBefore === 0 && contextAfter === 0);
    await run(helperExe, ['--lease', String(graphics.pid), 'pass'], { windowsHide: true });
    check('clicking the game after IME typing restores game keyboard input', true);
  }
  try { await run(helperExe, ['--input', String(graphics.pid), String(Math.round(gamePosition.left + (point.x + field.x * webZoom) * point.scale)), String(Math.round(gamePosition.top + (point.y + field.y * webZoom) * point.scale)), '游戏内中文'], { windowsHide: true }); }
  catch (error) {
    if (!error.stderr?.includes('foreground focus')) throw error;
    nativeFocus = false; skipped.push('Windows denied foreground focus: native input/keyboard lease checks require manual verification');
  }
  if (nativeFocus) {
    await waitFor(() => web.evaluate(`document.querySelector('#text').value === '游戏内中文'`), 'native input did not reach the offscreen webpage');
    check('native target forwards mouse focus and Unicode keyboard input to the correct webpage', true);
    await run(helperExe, ['--lease', String(graphics.pid), 'block'], { windowsHide: true });
    check('interaction mode blocks game keyboard messages', true);
    await run(helperExe, ['--routing', String(graphics.pid), String(gamePosition.left + Math.round((point.x + 8) * point.scale)), String(gamePosition.top + Math.round((point.y + 8) * point.scale))], { windowsHide: true });
    check('expanded input routing preserves game-area input and keeps cross-boundary gestures paired', true);
    await web.evaluate(`document.body.style.background='#d34242'`);
    const sourcePoint = await companion.evaluate(`(()=>{const r=document.querySelector('.companion-search select').getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2}})()`);
    await run(helperExe, ['--input', String(graphics.pid), String(Math.round(gamePosition.left + sourcePoint.x * point.scale)), String(Math.round(gamePosition.top + sourcePoint.y * point.scale)), ''], { windowsHide: true });
    await waitFor(() => companion.evaluate(`document.querySelector('.companion-search select').matches(':open')`), 'source picker did not open through native input');
    await companion.evaluate(`Promise.all(document.querySelector('.companion-search select').getAnimations({subtree:true}).map(animation=>animation.finished))`);
    await run(helperExe, ['--capture', hostPid, path.join(output, 'source-picker.bmp')], { windowsHide: true });
    const option = await companion.evaluate(`(()=>{const r=document.querySelector('.companion-search option[value="google"]').getBoundingClientRect();return {x:r.right-12,y:r.y+r.height/2}})()`);
    let pickerColor;
    await waitFor(async () => {
      const pixel = await run(helperExe, ['--pixel', String(graphics.pid), String(Math.round(gamePosition.left + option.x * point.scale)), String(Math.round(gamePosition.top + option.y * point.scale))], { windowsHide: true });
      pickerColor = Number(pixel.stdout.trim());
      const [r, g, b] = [pickerColor & 255, (pickerColor >>> 8) & 255, (pickerColor >>> 16) & 255];
      return (r + g + b) > 20 && !(r > 150 && g < 110 && b < 110);
    }, 'source picker paints above the contrasting external webpage in the real game buffer', 20);
    check('source picker paints above the contrasting external webpage in the real game buffer', true);
    await writeFile(path.join(output, 'source-picker-pixel.json'), JSON.stringify({ color: pickerColor, option, scale: point.scale, left: gamePosition.left, top: gamePosition.top }, null, 2));
    await run(helperExe, ['--input', String(graphics.pid), String(Math.round(gamePosition.left + option.x * point.scale)), String(Math.round(gamePosition.top + option.y * point.scale)), ''], { windowsHide: true });
    await waitFor(() => companion.evaluate(`document.querySelector('.companion-search select').value==='google' && !document.querySelector('.companion-search select').matches(':open')`), 'source picker click went through to the external webpage');
    check('source picker native hit testing targets the trusted UI instead of the webpage underneath', true);
    await web.evaluate(`document.body.style.background='#fff'`);
  }
  if (nativeFocus) {
    if (!(await companion.call('overlay.status')).targetForeground) await focusGraphics();
    const mode = await center('.companion-mode'), before = await companion.call('overlay.status');
    await run(helperExe, ['--game-click', String(graphics.pid), targetExe, String(Math.round(before.left + mode.x * mode.scale)), String(Math.round(before.top + mode.y * mode.scale))], { windowsHide: true });
  } else await companion.evaluate(`document.querySelector('.companion-mode').click()`);
  await waitFor(async () => !(await companion.call('overlay.status')).interactive, 'search-row mode button did not change the input lease');
  check('companion mode gives up the input lease', !(await companion.call('overlay.status')).interactive);
  if (nativeFocus) {
    await run(helperExe, ['--lease', String(graphics.pid), 'pass'], { windowsHide: true });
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
  if (h264AacBytes) {
    const beforeH264 = (await companion.call('overlay.status')).frames;
    const decoded = await web.evaluate(`(async () => {
      document.querySelector('#video').pause(); document.querySelector('#video').remove();
      const player=document.createElement('video'); player.id='video'; player.style.width='190px'; player.muted=true; player.loop=true;
      player.src=${JSON.stringify(local + '/video.mp4')}; document.body.prepend(player); player.scrollIntoView({block:'start'});
      await player.play(); await new Promise(resolve=>setTimeout(resolve,1000));
      const context=new OfflineAudioContext(2,1,48000);
      const audio=await context.decodeAudioData(await (await fetch(player.src)).arrayBuffer());
      let peak=0; for(let channel=0;channel<audio.numberOfChannels;channel++) for(const sample of audio.getChannelData(channel)) peak=Math.max(peak,Math.abs(sample));
      const canvas=document.createElement('canvas'); canvas.width=player.videoWidth; canvas.height=player.videoHeight; canvas.getContext('2d').drawImage(player,0,0);
      return {time:player.currentTime,frames:player.getVideoPlaybackQuality().totalVideoFrames,width:player.videoWidth,height:player.videoHeight,
        audio:{channels:audio.numberOfChannels,sampleRate:audio.sampleRate,frames:audio.length,seconds:audio.duration,peak},picture:canvas.toDataURL('image/png').split(',')[1]};
    })()`);
    const { picture, ...measurements } = decoded;
    h264Aac = { fixture: path.basename(h264AacArg), ...measurements };
    check('real companion browser decodes H.264 picture frames', h264Aac.time > 0 && h264Aac.frames > 3 && h264Aac.width > 0 && h264Aac.height > 0);
    check('AAC audio is actually decoded into nonzero PCM samples', h264Aac.audio.frames > 0 && h264Aac.audio.channels > 0 && h264Aac.audio.peak > 0.0001);
    await writeFile(path.join(output, 'h264-decoded-frame.png'), Buffer.from(picture, 'base64'));
    await waitFor(async () => (await companion.call('overlay.status')).frames > beforeH264 + 4, 'H.264 frames did not reach the native overlay');
    check('H.264 playback reaches the native frame channel before lifecycle checks', true);
  }
  if (nativeFocus && !(await companion.call('overlay.status')).targetForeground) await focusGraphics();
  const fullscreenStart = await companion.call('overlay.status');
  await web.evaluate(`(() => {
    const video = document.querySelector('#video'), player = document.createElement('div');
    player.id = 'fullscreen-player';
    video.before(player); player.append(video);
    const style = document.createElement('style');
    style.textContent = '#fullscreen-player:fullscreen{display:grid;place-items:center;background:#1a509a}#fullscreen-player:fullscreen video{width:76%!important;height:85%;object-fit:contain}';
    document.head.append(style);
    return player.requestFullscreen();
  })()`, true);
  const fullscreenFillsCompanion = async () => {
    const state = await companion.call('overlay.status');
    const page = await web.evaluate(`({full:document.fullscreenElement?.id, width:innerWidth*devicePixelRatio,height:innerHeight*devicePixelRatio})`);
    return page.full === 'fullscreen-player' && Math.abs(page.width - state.frameWidth) < 2 && Math.abs(page.height - state.frameHeight) < 2;
  };
  await waitFor(fullscreenFillsCompanion, 'the fullscreen player did not fill the companion canvas', 40);
  const fullscreenState = await companion.call('overlay.status');
  check('web fullscreen fills the companion without maximizing or moving the game or host',
    fullscreenState.left === fullscreenStart.left && fullscreenState.top === fullscreenStart.top &&
    fullscreenState.geometryWidth === fullscreenStart.geometryWidth && fullscreenState.geometryHeight === fullscreenStart.geometryHeight &&
    fullscreenState.dxgiFullscreen === fullscreenStart.dxgiFullscreen && fullscreenState.targetForeground === fullscreenStart.targetForeground);
  const videoFrameCount = () => web.evaluate("document.querySelector('#video').getVideoPlaybackQuality().totalVideoFrames");
  const playingBeforeMode = await videoFrameCount();
  await companion.call('overlay.mode', { interactive: false });
  await main.call('window.hide');
  await waitFor(async () => await videoFrameCount() > playingBeforeMode + 4, 'visible companion playback stopped when its mode changed or the main window was hidden');
  check('visible companion mode and hiding the main window preserve fullscreen playback',
    await fullscreenFillsCompanion() && await web.evaluate("!document.querySelector('#video').paused") &&
    !(await companion.call('overlay.status')).interactive && !(await main.call('app.info')).windowVisible);
  await web.evaluate("document.querySelector('#video').pause()");
  const fullscreenPausedAt = await web.evaluate("document.querySelector('#video').currentTime");
  await companion.call('overlay.mode', { interactive: true });
  check('switching modes does not start an already paused video', await web.evaluate("document.querySelector('#video').paused"));
  if (nativeFocus) {
    if (!(await companion.call('overlay.status')).targetForeground) await focusGraphics();
    const scale = await companion.evaluate('devicePixelRatio');
    await waitFor(async () => {
      const pixel = await run(helperExe, ['--pixel', String(graphics.pid),
        String(fullscreenState.left + Math.round(20 * scale)), String(fullscreenState.top + Math.round(20 * scale))], { windowsHide: true });
      const rgb = Number(pixel.stdout.trim());
      return [26, 80, 154].every((channel, i) => Math.abs(channel - ((rgb >>> (8 * i)) & 255)) < 5);
    }, 'web fullscreen did not paint over the former navigation rail', 20);
    check('the real game buffer contains the fullscreen webpage over the old chrome', true);
    await run(helperExe, ['--game-capture', String(graphics.pid), targetExe, path.join(output, 'companion-video-fullscreen.bmp')], { windowsHide: true });
    const x = fullscreenState.left + 2, y = fullscreenState.top + fullscreenState.geometryHeight - 2;
    await run(helperExe, ['--drag', String(graphics.pid), String(x), String(y), String(x - 24), String(y + 16)], { windowsHide: true });
    await waitFor(async () => {
      const size = await companion.call('overlay.status');
      return size.geometryWidth === fullscreenState.geometryWidth + 24 && size.geometryHeight === fullscreenState.geometryHeight + 16 &&
        size.frameWidth === Math.ceil(Math.floor(size.geometryWidth / scale) * scale) &&
        size.frameHeight === Math.ceil(Math.floor(size.geometryHeight / scale) * scale) &&
        await fullscreenFillsCompanion();
    }, 'the fullscreen video did not follow the resized companion');
    check('edge resize updates the fullscreen player without exiting fullscreen', true);
    const grip = await center('.companion-drag');
    await web.evaluate("document.fullscreenElement.addEventListener('click', () => window.__fullscreenClick = true, { once: true })");
    await run(helperExe, ['--game-click', String(graphics.pid), targetExe,
      String(fullscreenState.left + Math.round(grip.x * grip.scale)), String(fullscreenState.top + Math.round(grip.y * grip.scale))], { windowsHide: true });
    await waitFor(() => web.evaluate('window.__fullscreenClick === true'), 'the hidden drag strip intercepted fullscreen player input');
    await run(helperExe, ['--game-key', String(graphics.pid), targetExe, 'Escape'], { windowsHide: true });
  } else await web.evaluate('document.exitFullscreen()');
  await waitFor(async () => {
    const width = (await companion.call('overlay.status')).frameWidth;
    return web.evaluate(`!document.fullscreenElement && innerWidth*devicePixelRatio < ${width} - 12`);
  }, 'exiting fullscreen did not restore the normal web viewport');
  check('fullscreen exit restores the same webpage, video and paused position', await web.evaluate(`(() => {
    const video = document.querySelector('#fullscreen-player #video');
    return location.pathname === '/' && video?.paused && Math.abs(video.currentTime - ${fullscreenPausedAt}) < .05;
  })()`));
  await web.evaluate("document.querySelector('#video').play()", true);
  await companion.evaluate(`document.querySelector('.companion-nav button').click()`);
  await waitFor(() => web.evaluate("document.querySelector('#video').paused"), 'leaving search for records did not pause the video');
  const recordsPausedAt = await web.evaluate("document.querySelector('#video').currentTime");
  await companion.evaluate(`document.querySelector('.companion-nav button:nth-child(2)').click()`);
  await waitFor(() => web.evaluate("document.visibilityState === 'visible'"), 'the video was not visible again after returning from records');
  check('returning from records preserves video progress without autoplay',
    await web.evaluate(`document.querySelector('#video').paused && Math.abs(document.querySelector('#video').currentTime - ${recordsPausedAt}) < .05`));
  await web.evaluate("document.querySelector('#video').play()", true);
  await web.evaluate("document.querySelector('#fullscreen-player').requestFullscreen()", true);
  await waitFor(fullscreenFillsCompanion, 'video did not reenter fullscreen before switching tabs');
  const videoTab = (await companion.call('browser.status')).selected;
  const second = await companion.call('browser.open', { source: 'bing', query: 'second guide tab' });
  await waitFor(() => web.evaluate(`!document.fullscreenElement && document.querySelector('#video').paused`), 'opening another guide did not leave fullscreen and pause video');
  check('switching away from a fullscreen video clears fullscreen and pauses the old tab', true);
  const pausedAt = await web.evaluate(`document.querySelector('#video').currentTime`);
  check('new search creates a separate selected tab without destroying the first page',
    second.tabs.length === 2 && second.selected !== videoTab && (await pages()).some(page => page.id === webTarget.id));
  await waitFor(() => companion.evaluate(`document.querySelectorAll('.guide-tab-label').length === 2`), 'second tab did not appear in the companion');
  if (nativeFocus && !(await companion.call('overlay.status')).targetForeground) await focusGraphics();
  const beforeTabSwitch = (await companion.call('overlay.status')).webFrames;
  await companion.evaluate(`document.querySelectorAll('.guide-tab-label')[0].click()`);
  await waitFor(async () => (await companion.call('browser.status')).selected === videoTab, 'video tab could not be selected');
  check('returning to the video tab preserves the paused position without autoplay',
    await web.evaluate(`document.querySelector('#video').paused && Math.abs(document.querySelector('#video').currentTime - ${pausedAt}) < 0.05`));
  if (nativeFocus && !(await companion.call('overlay.status')).targetForeground) await focusGraphics();
  await waitFor(async () => (await companion.call('overlay.status')).webFrames > beforeTabSwitch, 'the selected tab did not repaint through the compositor');
  const layout = guideLayouts.default = await guideLayout();
  check('the four navigation actions sit horizontally in the top pill bar above the webpage',
    layout.nav.length === 4 && layout.nav.every((button, i) => button.bottom <= layout.web.y && (!i || button.x >= layout.nav[i - 1].right - 1)));
  check('the top pill navigation highlights the active action cleanly', layout.pillNav);
  check('mode and minimize align cleanly on row 1 with navigation so anchor stays fixed',
    layout.nav.at(-1).right <= layout.mode.x && layout.mode.right <= layout.minimize.x &&
    Math.abs(layout.nav[0].y - layout.mode.y) <= 4 && Math.abs(layout.mode.y - layout.minimize.y) <= 1 && layout.minimize.right <= layout.width);
  check('the browser gets generous vertical reading space with two tabs open',
    layout.web.height / layout.height >= .68 && layout.search.bottom <= layout.tabs.y + 4 && layout.tabs.bottom <= layout.web.y);
  if (nativeFocus) {
    if (!(await companion.call('overlay.status')).targetForeground) await focusGraphics();
    await run(helperExe, ['--game-capture', String(graphics.pid), targetExe, path.join(output, 'guide-tabs.bmp')], { windowsHide: true });
    const width = Math.round(360 * layout.scale), height = Math.round(480 * layout.scale);
    let resized = false;
    for (let attempt = 0; attempt < 2 && !resized; attempt++) {
      if (!(await companion.call('overlay.status')).targetForeground) await focusGraphics();
      const before = await companion.call('overlay.status');
      if (before.geometryWidth !== width || before.geometryHeight !== height) {
        const left = before.left + 2, bottom = before.top + before.geometryHeight - 2;
        await run(helperExe, ['--drag', String(graphics.pid), String(left), String(bottom),
          String(left + before.geometryWidth - width), String(bottom + height - before.geometryHeight)], { windowsHide: true });
      }
      await waitFor(async () => {
        const state = await companion.call('overlay.status');
        resized = state.geometryWidth === width && state.geometryHeight === height &&
          state.frameWidth === Math.ceil(Math.floor(width / layout.scale) * layout.scale) &&
          state.frameHeight === Math.ceil(Math.floor(height / layout.scale) * layout.scale);
        return resized || !state.targetForeground;
      }, 'native guide window did not reach the requested test size');
      if (!resized) foregroundInterruptions.push({ stage: 'guide resize' });
    }
    assert.ok(resized, 'foreground interruptions prevented narrow guide verification');
    const narrow = guideLayouts.narrow = await guideLayout();
    check('the narrow portrait search row and window controls fit cleanly without wrapping or covering the webpage',
      narrow.input.width >= 56 && narrow.nav.at(-1).right <= narrow.mode.x && narrow.mode.right <= narrow.minimize.x &&
      narrow.minimize.right <= narrow.width && narrow.search.right <= narrow.width &&
      narrow.tabs.bottom <= narrow.web.y && narrow.web.height >= 260 && narrow.web.bottom < narrow.height && !narrow.notice);
    if (!(await companion.call('overlay.status')).targetForeground) await focusGraphics();
    await run(helperExe, ['--game-capture', String(graphics.pid), targetExe, path.join(output, 'guide-tabs-narrow.bmp')], { windowsHide: true });
  }
  await companion.evaluate(`document.querySelectorAll('.guide-tab-close')[1].click()`);
  await waitFor(async () => (await companion.call('browser.status')).tabs.length === 1, 'unselected tab did not close');
  check('closing an unselected tab keeps the existing active page', (await companion.call('browser.status')).selected === videoTab);
  await web.evaluate(`document.querySelector('#video').play()`, true);
  const webIdBeforeCollapse = webTarget.id;
  if (nativeFocus && !(await companion.call('overlay.status')).targetForeground) await focusGraphics();
  const frameBeforeCollapse = await companion.call('overlay.status');
  const minimize = await center('button[aria-label="最小化为悬浮图标"]');
  if (nativeFocus) {
    await run(helperExe, ['--game-click', String(graphics.pid), targetExe, String(Math.round(frameBeforeCollapse.left + minimize.x * minimize.scale)), String(Math.round(frameBeforeCollapse.top + minimize.y * minimize.scale))], { windowsHide: true });
  } else await companion.evaluate(`document.querySelector('.companion-header button[aria-label="最小化为悬浮图标"]').click()`);
  await waitFor(() => companion.evaluate(`!!document.querySelector('.floating-entry')`), 'game companion did not collapse to its floating entry');
  await waitFor(() => web.evaluate(`document.querySelector('#video').paused`), 'collapsed companion did not pause video');
  const collapsedState = await companion.call('overlay.status');
  check('game minimization keeps the entry visible and gives input back to the game', collapsedState.collapsed && collapsedState.visible && !collapsedState.interactive);
  check('the search-row minimize control anchors the floating entry at its new location',
    Math.abs(collapsedState.left - frameBeforeCollapse.left - (minimize.x - 22) * minimize.scale) <= 1 &&
    Math.abs(collapsedState.top - frameBeforeCollapse.top - (minimize.y - 22) * minimize.scale) <= 1);
  check('collapse preserves the full browser canvas', collapsedState.frameWidth === frameBeforeCollapse.frameWidth && collapsedState.frameHeight === frameBeforeCollapse.frameHeight);
  if (nativeFocus) {
    await run(helperExe, ['--lease', String(graphics.pid), 'pass'], { windowsHide: true });
    await run(helperExe, ['--floating', String(graphics.pid), String(collapsedState.left + 22), String(collapsedState.top + 22)], { windowsHide: true });
    check('cross-boundary floating gestures stay paired without expanding the window', (await companion.call('overlay.status')).collapsed);
    if (!(await companion.call('overlay.status')).targetForeground) await focusGraphics();
    await waitFor(async () => { const state = await companion.call('overlay.status'); return state.targetForeground && state.visible; }, 'fixture lost focus before the native entry click');
    const entry = await companion.call('overlay.status');
    await run(helperExe, ['--game-click', String(graphics.pid), targetExe, String(entry.left + 22), String(entry.top + 22)], { windowsHide: true });
  } else await companion.evaluate(`document.querySelector('.floating-entry').click()`);
  await waitFor(() => companion.evaluate(`!document.querySelector('.floating-entry')`), 'floating entry did not expand the companion');
  await waitFor(async () => (await companion.call('overlay.status')).uiFrames > collapsedState.uiFrames, 'expanded content did not repaint');
  check('floating entry restores the same webpage and search page', (await pages()).some(page => page.id === webIdBeforeCollapse) && await companion.evaluate(`!!document.querySelector('.companion-nav button[aria-current="page"]') && document.querySelector('.companion-nav button[aria-current="page"]').textContent === '搜索'`));
  check('restoring the companion keeps video paused for manual playback', await web.evaluate(`document.querySelector('#video').paused`));
  await companion.call('window.show');
  check('restoring an attached companion keeps its desktop host hidden', !(await companion.call('app.info')).windowVisible);
  await run(helperExe, ['--capture', hostPid, path.join(output, 'companion-expanded.bmp')], { windowsHide: true });
  await web.evaluate(`document.querySelector('#video').play()`, true);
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
  // CDP's playback gesture can remain active even in a later evaluation.
  await waitFor(() => web.evaluate('!navigator.userActivation.isActive'), 'previous webpage user activation did not expire');
  await web.evaluate(`window.open('/next'); undefined`);
  await delay(250);
  const afterAutoPopup = await companion.call('browser.status');
  check('automatic popup leaves the original tab selected and opens no new page', afterAutoPopup.selected === videoTab && afterAutoPopup.tabs.length === 1);
  await web.evaluate(`document.querySelector('button').click()`, true);
  let popup;
  await waitFor(async () => { popup = (await pages()).find(page => page.type === 'page' && page.url === local + '/next'); return !!popup; }, 'explicit popup did not open in a guide tab');
  const popupPage = await connect(popup);
  check('explicit new-window link opens a low-privilege guide tab and keeps the original page',
    await popupPage.evaluate(`typeof gamemateQuery === 'undefined'`) && await web.evaluate(`location.pathname === '/'`) && (await companion.call('browser.status')).tabs.length === 2);
  await companion.call('browser.action', { action: 'close' });
  await waitFor(async () => !(await pages()).some(page => page.id === popup.id), 'popup tab did not close');
  check('closing the selected tab returns to the remaining tab', (await companion.call('browser.status')).selected === videoTab);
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
    const grip = await center('.companion-drag');
    const x = before.left + Math.round(grip.x * grip.scale), y = before.top + Math.round(grip.y * grip.scale);
    await run(helperExe, ['--drag', String(graphics.pid), String(x), String(y), String(x - 64), String(y + 22)], { windowsHide: true });
    await waitFor(async () => { const state = await companion.call('overlay.status'); return state.left === before.left - 64 && state.top === before.top + 22; }, 'native header drag did not move the overlay');
    check('game header dragging updates the presented position through normal input', true);
    const previousPixel = await run(helperExe, ['--pixel', String(graphics.pid), String(before.left + before.frameWidth - 2), String(before.top + 2)], { windowsHide: true });
    check('moving the companion clears its old pixels from the real verification back buffer', Number(previousPixel.stdout.trim()) === 0);
    const moved = await companion.call('overlay.status');
    const right = moved.left + moved.frameWidth - 2, bottom = moved.top + moved.frameHeight - 2;
    await run(helperExe, ['--drag', String(graphics.pid), String(right), String(bottom), String(right + 36), String(bottom + 24)], { windowsHide: true });
    // Native geometry uses physical pixels; CEF rounds through integral DIPs.
    const scale = await companion.evaluate('devicePixelRatio');
    const framePixels = value => Math.ceil(Math.floor(value / scale) * scale);
    await waitFor(async () => {
      const state = await companion.call('overlay.status');
      const sample = { geometryWidth: state.geometryWidth, geometryHeight: state.geometryHeight, frameWidth: state.frameWidth, frameHeight: state.frameHeight, targetForeground: state.targetForeground };
      if (JSON.stringify(sample) !== JSON.stringify(resizeTrace.at(-1))) resizeTrace.push(sample);
      if (!state.targetForeground) {
        const foreground = await run(helperExe, ['--foreground', hostPid], { windowsHide: true }).then(result => Number(result.stdout.trim()), error => { if (error.code !== 3) throw error; return Number(error.stdout.trim()); });
        assert.notEqual(foreground, Number(hostPid), 'edge resizing must not activate the desktop host');
        if (foreground !== graphics.pid) {
          assert.ok(!foregroundInterruptions.some(item => item.stage === 'edge resize'), 'repeated external focus changes interrupted resize verification');
          foregroundInterruptions.push({ stage: 'edge resize', pid: foreground, ...sample });
          console.log('External foreground interruption during resize; returning once to the explicit graphics target.');
          await focusGraphics();
        }
        return false;
      }
      return state.geometryWidth === moved.geometryWidth + 36 && state.geometryHeight === moved.geometryHeight + 24 && state.frameWidth === framePixels(state.geometryWidth) && state.frameHeight === framePixels(state.geometryHeight);
    }, 'native edge drag did not resize the geometry and its CEF frame');
    check('game edge resizing updates the actual CEF frame dimensions', true);
    await companion.call('window.minimize');
    await waitFor(async () => (await companion.call('overlay.status')).collapsed, 'entry did not collapse for dragging');
    const resized = await companion.call('overlay.status');
    await run(helperExe, ['--drag', String(graphics.pid), String(resized.left + 20), String(resized.top + 20), String(resized.left - 20), String(resized.top + 55)], { windowsHide: true });
    await waitFor(async () => { const state = await companion.call('overlay.status'); return state.left === resized.left - 40 && state.top === resized.top + 35; }, 'floating entry did not move');
    check('dragging the game floating entry preserves its collapsed state', (await companion.call('overlay.status')).collapsed);
    const dragged = await companion.call('overlay.status');
    await run(helperExe, ['--cancel-drag', String(graphics.pid), String(dragged.left + 20), String(dragged.top + 20)], { windowsHide: true });
    await waitFor(async () => { const state = await companion.call('overlay.status'); return state.left === dragged.left + 10 && state.top === dragged.top + 5; }, 'floating drag cancellation did not release the gesture');
    check('a cancelled floating drag does not follow later button-free mouse movement', (await companion.call('overlay.status')).collapsed);
    await companion.call('window.show');
  }
  await writeFile(path.join(output, 'browser-smoke.json'), JSON.stringify({ verifiedAt: new Date().toISOString(), checks, skipped, guideLayouts, video, h264Aac, nativeImeProof, resizeTrace, foregroundInterruptions, evidence: 'Real CEF, local Chromium media fixtures, native ' + (vulkan ? 'Vulkan' : 'DX11') + ' target through normal host controller', unverified: ['real games', 'exclusive fullscreen', 'protected environments', nativeIme ? 'other input methods' : 'native Chinese IME candidate UI', 'real video websites', 'performance targets'] }, null, 2));
  console.log(`Verified ${checks.length} browser/native integration checks; ${skipped.length} explicit skips.`);
} catch (error) {
  const diagnostics = {};
  diagnostics.graphics = { pid: graphics?.pid, exitCode: graphics?.exitCode, signal: graphics?.signalCode };
  if (graphics?.pid) {
    try { diagnostics.foregroundPid = Number((await run(helperExe,['--foreground',String(graphics.pid)],{windowsHide:true})).stdout.trim()); }
    catch(error) { if(error.code===3) diagnostics.foregroundPid=Number(error.stdout.trim()); else diagnostics.foregroundError=error.message; }
  }
  try { diagnostics.sessions = await main?.call('session.status'); diagnostics.entry = await main?.call('library.get', { id: probeId }); } catch {}
  try { diagnostics.overlay = await companion?.call('overlay.status'); diagnostics.companion = await companion?.evaluate(`({active:document.activeElement?.tagName,search:document.querySelector('.companion-search input')?.value,scale:devicePixelRatio,header:(()=>{const h=document.querySelector('.companion-header');const r=h?.getBoundingClientRect();return h?{x:r.x,y:r.y,width:r.width,height:r.height,region:getComputedStyle(h).webkitAppRegion,point:document.elementFromPoint(320,35)?.outerHTML}:null})()})`); diagnostics.web = await web?.evaluate(`({active:document.activeElement?.tagName,value:document.querySelector('#text')?.value,scale:devicePixelRatio,visibility:document.visibilityState,video:(()=>{const p=document.querySelector('#video');if(!p)return null;const r=p.getBoundingClientRect();return {time:p.currentTime,paused:p.paused,decoded:p.getVideoPlaybackQuality().totalVideoFrames,rect:{x:r.x,y:r.y,width:r.width,height:r.height}}})()})`); } catch {}
  await writeFile(path.join(output, 'browser-failure.json'), JSON.stringify({ error: error.message, checks, guideLayouts, nativeImeProof, diagnostics, graphicsLog, resizeTrace, foregroundInterruptions }, null, 2)); throw error;
} finally {
  if (main) { try { await main.call('app.quit'); } catch {} }
  if (graphics?.pid) graphics.kill();
  for (const session of sessions) session.close();
  await new Promise(resolve => fixture.close(resolve));
}
