// Run against the real desktop host started with --gamemate-test.
// No browser or native process is replaced by a mock.
import assert from 'node:assert/strict';
import { mkdir, writeFile } from 'node:fs/promises';
import path from 'node:path';

const port = Number(process.argv[2]);
const output = path.resolve(process.argv[3] ?? 'out/verification');
const probeId = process.argv[4];
if (!Number.isInteger(port) || port < 1024 || port > 65535) throw new Error('Usage: node tests/smoke-host.mjs <debug-port> [output-dir]');
const checks = [];
function check(name, condition) { assert.ok(condition, name); checks.push(name); }
await mkdir(output, { recursive: true });

let targets;
for (let attempt = 0; attempt < 50; attempt++) {
  try {
    targets = await (await fetch(`http://127.0.0.1:${port}/json/list`, { signal: AbortSignal.timeout(1000) })).json();
    if (targets.some(target => target.type === 'page')) break;
  } catch { /* Startup has a bounded 10-second readiness window. */ }
  await new Promise(resolve => setTimeout(resolve, 200));
}
const target = targets?.find(item => item.type === 'page' && item.url.startsWith('https://app.xin-gamemate.invalid/'));
assert.ok(target, 'real host exposes its local document in explicit test mode');
const socket = new WebSocket(target.webSocketDebuggerUrl);
await new Promise((resolve, reject) => { socket.addEventListener('open', resolve, { once: true }); socket.addEventListener('error', reject, { once: true }); });
const pending = new Map();
const exceptions = [];
let nextId = 0;
socket.addEventListener('message', event => {
  const message = JSON.parse(event.data);
  if (message.method === 'Runtime.exceptionThrown') exceptions.push(message.params.exceptionDetails.text);
  if (!message.id) return;
  const operation = pending.get(message.id);
  if (!operation) return;
  clearTimeout(operation.timer);
  pending.delete(message.id);
  if (message.error) operation.reject(new Error(message.error.message));
  else operation.resolve(message.result);
});
function send(method, params = {}) {
  return new Promise((resolve, reject) => {
    const id = ++nextId;
    const timer = setTimeout(() => { pending.delete(id); reject(new Error(`Timed out: ${method}`)); }, 7000);
    pending.set(id, { resolve, reject, timer });
    socket.send(JSON.stringify({ id, method, params }));
  });
}
async function evaluate(expression) {
  const response = await send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true });
  if (response.exceptionDetails) throw new Error(response.exceptionDetails.text);
  return response.result.value;
}
function query(request, persistent = false) {
  return evaluate(`new Promise(resolve => window.gamemateQuery({request:${JSON.stringify(request)},persistent:${persistent},onSuccess:response=>resolve({ok:true,data:JSON.parse(response)}),onFailure:code=>resolve({ok:false,code})}))`);
}
const call = method => query(JSON.stringify({ version: 1, method }));
let currentAction;
async function click(selector) {
  const point = await evaluate(`(() => { const element = document.querySelector(${JSON.stringify(selector)}); if (!element) throw Error('Missing test control'); const rect = element.getBoundingClientRect(); return { x: rect.x + rect.width / 2, y: rect.y + rect.height / 2 }; })()`);
  currentAction = { selector, point };
  await send('Input.dispatchMouseEvent', { type: 'mouseMoved', ...point });
  await send('Input.dispatchMouseEvent', { type: 'mousePressed', button: 'left', clickCount: 1, ...point });
  await send('Input.dispatchMouseEvent', { type: 'mouseReleased', button: 'left', clickCount: 1, ...point });
  await evaluate('new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)))');
}
async function waitFor(expression) {
  for (let attempt = 0; attempt < 60; attempt++) {
    if (await evaluate(expression)) return true;
    await new Promise(resolve => setTimeout(resolve, 100));
  }
  return false;
}
let companionSocket;

try {
  await send('Runtime.enable');
  await send('Page.enable');
  for (let attempt = 0; attempt < 100; attempt++) {
    if (await evaluate(`document.querySelector('.app-shell')?.dataset.hostState === 'ready'`)) break;
    await new Promise(resolve => setTimeout(resolve, 100));
  }
  check('React connects the real library host', await evaluate(`document.querySelector('.app-shell')?.dataset.hostState === 'ready'`));
  check('app brand logo loads through the protected asset handler', await evaluate(`document.querySelector('.brand-icon').decode().then(() => document.querySelector('.brand-icon').naturalWidth === 1254)`));
  check('favicon uses the same approved icon', await evaluate(`(async () => { const icon = new Image(); icon.src = document.querySelector('link[rel="icon"]').href; await icon.decode(); return icon.naturalWidth === 1254 && icon.src === document.querySelector('.brand-icon').src; })()`));
  const info = (await call('app.info')).data;
  check('versioned bridge returns host information', info.version === '0.1.0-alpha' && info.cefVersion.startsWith('152.0.14+'));
  check('no user paths or payloads returned by info', Object.keys(info).sort().join(',') === 'cefVersion,trayAvailable,version,windowVisible');
  check('startup JavaScript has no uncaught exceptions', exceptions.length === 0);
  check('startup opens the library without promotional sections', await evaluate(`document.querySelector('h1').textContent === '游戏库' && !document.querySelector('.welcome, .archive-note, .masthead')`));
  check('source filters align with the left content edge', await evaluate(`(() => { const main = document.querySelector('.main-content'); return Math.abs(document.querySelector('.source-filters').getBoundingClientRect().left - main.getBoundingClientRect().left - parseFloat(getComputedStyle(main).paddingLeft)) < 1; })()`));
  await click('button[aria-label="紧凑列表"]');
  check('list view switches and persists through host storage', await waitFor(`document.querySelector('button[aria-label="紧凑列表"]').getAttribute('aria-pressed') === 'true'`));
  check('host remembers the selected list view', (await call('settings.get')).data.view === 'list');
  await click('button[aria-label="封面网格"]');
  check('grid view switches back', await waitFor(`document.querySelector('button[aria-label="封面网格"]').getAttribute('aria-pressed') === 'true'`));
  await click('button[title="设置"]');
  check('fixed settings entry opens actual preferences with the current version', await evaluate(`!!document.querySelector('#close-action') && !!document.querySelector('#library-view') && document.querySelector('.about-group p')?.textContent === ${JSON.stringify('版本 v' + info.version)}`));
  await click('button[title="游戏库"]');
  await click('.library-actions .primary-button');
  check('add-game dialog offers Steam and manual imports', await evaluate(`document.querySelector('dialog').open && document.querySelectorAll('.import-choice').length === 2`));
  await send('Input.dispatchKeyEvent', { type: 'keyDown', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27, nativeVirtualKeyCode: 27 });
  await send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27, nativeVirtualKeyCode: 27 });
  check('Escape closes the modal and restores focus', await waitFor(`!document.querySelector('dialog') && document.activeElement.textContent.includes('添加游戏')`));

  for (const [name, request, persistent, code] of [
    ['malformed JSON', '{', false, 400],
    ['unknown command', JSON.stringify({ version: 1, method: 'file.read' }), false, 400],
    ['wrong protocol version', JSON.stringify({ version: 2, method: 'app.info' }), false, 400],
    ['extra parameters', JSON.stringify({ version: 1, method: 'app.info', path: 'secret' }), false, 400],
    ['oversized valid JSON message', JSON.stringify({ version: 1, method: 'app.info', padding: 'x'.repeat(65536) }), false, 400],
    ['arbitrary launch path', JSON.stringify({ version: 1, method: 'library.open', params: { id: '../../private' } }), false, 400],
    ['unapproved import candidate', JSON.stringify({ version: 1, method: 'library.import', params: { ids: ['00000000-0000-0000-0000-000000000000'] } }), false, 500],
    ['persistent query', JSON.stringify({ version: 1, method: 'app.info' }), true, 403],
  ]) {
    const result = await query(request, persistent);
    check(`bridge rejects ${name}`, !result.ok && result.code === code);
  }

  for (const [width, height] of [[1120, 720], [640, 460], [390, 844]]) {
    await send('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: 1, mobile: false });
    check(`no horizontal overflow at ${width}x${height}`, await evaluate('document.documentElement.scrollWidth <= innerWidth'));
    const image = await send('Page.captureScreenshot', { format: 'png' });
    await writeFile(path.join(output, `ui-${width}.png`), Buffer.from(image.data, 'base64'));
  }
  await send('Emulation.clearDeviceMetricsOverride');

  if (probeId) {
    const entries = (await call('library.list')).data;
    const probe = entries.find(entry => entry.id === probeId);
    check('test fixture game comes from the real host database', !!probe);
    check('game action is labelled open game', await evaluate(`Array.from(document.querySelectorAll('.open-game')).every(button => button.textContent === '打开游戏')`));
    await click('input[aria-label="搜索游戏"]');
    await send('Input.insertText', { text: 'NoSuchGame-Verification-Only' });
    check('search uses real library entries and has an empty result', await waitFor(`document.querySelectorAll('.game-card').length === 0 && document.body.textContent.includes('没有找到游戏')`));
    await click('.empty-state .secondary-button');
    check('clear search restores library entries', await waitFor(`document.querySelectorAll('.game-card').length === ${entries.length}`));
    await click('.source-filters button:nth-child(2)');
    check('Steam filter contains only Steam entries', await evaluate(`Array.from(document.querySelectorAll('.game-source')).every(label => label.textContent === 'Steam') && document.querySelectorAll('.game-card').length === ${entries.filter(entry => entry.source === 'steam').length}`));
    await click('.source-filters button:first-child');
    await click('button[aria-label=' + JSON.stringify('打开游戏：' + probe.name) + ']');
    let companionTarget;
    for (let attempt = 0; attempt < 60; attempt++) {
      const pages = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
      companionTarget = pages.find(page => page.type === 'page' && page.url.endsWith('#companion/' + probeId));
      if (companionTarget) break;
      await new Promise(resolve => setTimeout(resolve, 100));
    }
    check('opening a game really creates its companion browser', !!companionTarget);
    companionSocket = new WebSocket(companionTarget.webSocketDebuggerUrl);
    await new Promise((resolve, reject) => { companionSocket.addEventListener('open', resolve, { once: true }); companionSocket.addEventListener('error', reject, { once: true }); });
    let companionId = 0;
    function companionEvaluate(expression) {
      return new Promise((resolve, reject) => {
        const id = ++companionId;
        const timer = setTimeout(() => { companionSocket.removeEventListener('message', onMessage); reject(new Error('Companion timed out')); }, 7000);
        function onMessage(event) {
          const message = JSON.parse(event.data);
          if (message.id !== id) return;
          clearTimeout(timer); companionSocket.removeEventListener('message', onMessage);
          if (message.error || message.result.exceptionDetails) reject(new Error('Companion evaluation failed'));
          else resolve(message.result.result.value);
        }
        companionSocket.addEventListener('message', onMessage);
        companionSocket.send(JSON.stringify({ id, method: 'Runtime.evaluate', params: { expression, returnByValue: true, awaitPromise: true } }));
      });
    }
    let matched = false;
    for (let attempt = 0; attempt < 40; attempt++) {
      matched = await companionEvaluate(`document.querySelector('h1')?.textContent === ${JSON.stringify(probe.name)}`);
      if (matched) break;
      await new Promise(resolve => setTimeout(resolve, 100));
    }
    check('companion is associated with the selected game', matched);
    check('companion can be hidden without quitting the library', await companionEvaluate(`new Promise(resolve => window.gamemateQuery({request:JSON.stringify({version:1,method:'window.hide'}),persistent:false,onSuccess:()=>resolve(true),onFailure:()=>resolve(false)}))`));
    check('main window remains responsive after companion hide', (await call('app.info')).ok);
    check('companion keeps its native window hidden', await companionEvaluate(`new Promise(resolve => window.gamemateQuery({request:JSON.stringify({version:1,method:'app.info'}),persistent:false,onSuccess:r=>resolve(!JSON.parse(r).windowVisible),onFailure:()=>resolve(false)}))`));
    const missing = entries.find(entry => entry.name === '失效入口验证');
    await click('button[aria-label=' + JSON.stringify('打开游戏：' + missing.name) + ']');
    check('failed game launch reports its actual missing entry', await waitFor(`document.querySelector('[role="alert"]')?.textContent.includes('游戏入口已不存在')`));
    check('failed launch does not show an unrelated companion', await companionEvaluate(`new Promise(resolve => window.gamemateQuery({request:JSON.stringify({version:1,method:'app.info'}),persistent:false,onSuccess:r=>resolve(!JSON.parse(r).windowVisible),onFailure:()=>resolve(false)}))`));
    await click('button[aria-label="关闭错误提示"]');
    await click('button[aria-label=' + JSON.stringify('移除游戏：' + probe.name) + ']');
    check('game removal asks for confirmation', await evaluate(`document.querySelector('dialog')?.textContent.includes('游戏安装文件会保留')`));
    await click('dialog .secondary-button');
    check('cancel removal preserves the library', (await call('library.list')).data.length === entries.length);
    await click('button[aria-label=' + JSON.stringify('移除游戏：' + probe.name) + ']');
    await click('dialog .danger-button');
    check('confirmed removal updates actual library storage', await waitFor(`document.querySelectorAll('.game-card').length === ${entries.length - 1} && !document.querySelector('dialog')`));
    check('other source entries remain after one game is removed', (await call('library.list')).data.length === entries.length - 1);
  }

  await send('Page.navigate', { url: 'https://example.com/' });
  check('external navigation leaves trusted page in place', await evaluate(`location.href === 'https://app.xin-gamemate.invalid/index.html'`));
  check('popup creation is blocked', await evaluate(`window.open('https://example.com/') === null`));
  check('host remains responsive after blocked navigation', (await call('app.info')).ok);
  check('tray is available in the target environment', info.trayAvailable);
  check('hide command succeeds', (await call('window.hide')).ok);
  check('native window is hidden', !(await call('app.info')).data.windowVisible);
  check('restore command succeeds', (await call('window.show')).ok);
  check('native window is visible again', (await call('app.info')).data.windowVisible);
  const closed = new Promise(resolve => socket.addEventListener('close', resolve, { once: true }));
  const companionClosed = companionSocket ? new Promise(resolve => companionSocket.addEventListener('close', resolve, { once: true })) : Promise.resolve();
  await Promise.race([call('app.quit'), closed]);
  let closeTimer;
  try {
    await Promise.race([Promise.all([closed, companionClosed]), new Promise((_resolve, reject) => {
      closeTimer = setTimeout(() => reject(new Error('Host browser did not close after app.quit')), 7000);
    })]);
  } finally { clearTimeout(closeTimer); }
  check('quit command completes the CEF browser close', true);
  if (companionSocket) check('app quit closes both main and companion browsers', companionSocket.readyState === WebSocket.CLOSED);
  const result = { verifiedAt: new Date().toISOString(), fixtureGames: !!probeId, info, checks, screenshots: ['ui-1120.png', 'ui-640.png', 'ui-390.png'], shutdown: 'Real CEF target(s) closed through app.quit; process exit is checked by the launcher.' };
  await writeFile(path.join(output, 'host-smoke.json'), JSON.stringify(result, null, 2));
  console.log(JSON.stringify(result, null, 2));
} catch (error) {
  await writeFile(path.join(output, 'failure-checks.json'), JSON.stringify({ error: error.message, currentAction, checks, exceptions }, null, 2));
  try {
    const state = await evaluate(`({url:location.href,ready:document.readyState,text:document.body?.innerText,resources:performance.getEntriesByType('resource').map(resource=>({name:resource.name,duration:resource.duration}))})`);
    await writeFile(path.join(output, 'failure-state.json'), JSON.stringify({ error: error.message, exceptions, state }, null, 2));
    const screenshot = await send('Page.captureScreenshot', { format: 'png' });
    await writeFile(path.join(output, 'failure.png'), Buffer.from(screenshot.data, 'base64'));
  } catch { /* Preserve the original integration failure. */ }
  throw error;
} finally {
  socket.close();
  companionSocket?.close();
  for (const operation of pending.values()) clearTimeout(operation.timer);
}
