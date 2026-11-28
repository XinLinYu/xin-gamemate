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
for (let attempt = 0; attempt < 150; attempt++) {
  try {
    targets = await (await fetch(`http://127.0.0.1:${port}/json/list`, { signal: AbortSignal.timeout(1000) })).json();
    if (targets.some(target => target.type === 'page')) break;
  } catch { /* Allow a bounded cold start for the real CEF process. */ }
  await new Promise(resolve => setTimeout(resolve, 200));
}
const target = targets?.find(item => item.type === 'page' && item.url === 'https://app.xin-gamemate.invalid/index.html');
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
  await evaluate(`document.querySelector(${JSON.stringify(selector)})?.scrollIntoView({block:'nearest',inline:'nearest'})`);
  const measure = () => evaluate(`(() => { const element = document.querySelector(${JSON.stringify(selector)}); if (!element) throw Error('Missing test control'); const rect = element.getBoundingClientRect(); return { x: rect.x + rect.width / 2, y: rect.y + rect.height / 2 }; })()`);
  let point = await measure();
  await send('Input.dispatchMouseEvent', { type: 'mouseMoved', ...point });
  assert.ok(await waitFor(`(()=>{const element=document.querySelector(${JSON.stringify(selector)}),rect=element?.getBoundingClientRect();if(!element||!rect)return false;const hit=document.elementFromPoint(rect.x+rect.width/2,rect.y+rect.height/2);return hit===element||element.contains(hit)})()`), 'Control is not hit-testable: ' + selector);
  await evaluate('new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)))');
  point = await measure(); currentAction = { selector, point };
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
async function press(key, code, keyCode) {
  for (const type of ['keyDown', 'keyUp']) await send('Input.dispatchKeyEvent', { type, key, code, windowsVirtualKeyCode: keyCode, nativeVirtualKeyCode: keyCode });
}
async function searchFor(text) {
  await click('input[aria-label="搜索游戏"]');
  await evaluate(`document.querySelector('input[aria-label="搜索游戏"]').select()`);
  await press('Backspace', 'Backspace', 8);
  if (text) await send('Input.insertText', { text });
}
let companionSocket;

try {
  await send('Runtime.enable');
  await send('Page.enable');
  for (let attempt = 0; attempt < 200; attempt++) {
    if (await evaluate(`document.querySelector('.app-shell')?.dataset.hostState === 'ready'`)) break;
    await new Promise(resolve => setTimeout(resolve, 100));
  }
  check('React connects the real library host', await evaluate(`document.querySelector('.app-shell')?.dataset.hostState === 'ready'`));
  await call('window.show');
  check('app brand logo loads through the protected asset handler', await evaluate(`document.querySelector('.brand-icon').decode().then(() => document.querySelector('.brand-icon').naturalWidth === 1254)`));
  check('favicon uses the same approved icon', await evaluate(`(async () => { const icon = new Image(); icon.src = document.querySelector('link[rel="icon"]').href; await icon.decode(); return icon.naturalWidth === 1254 && icon.src === document.querySelector('.brand-icon').src; })()`));
  const info = (await call('app.info')).data;
  check('default native window fits at least four columns and at least two and a half rows when the work area permits', await evaluate(`(()=>{if(screen.availWidth<1280||screen.availHeight<1000)return innerWidth<=screen.availWidth&&innerHeight<=screen.availHeight;const grid=document.querySelector('.games-grid'),card=grid.querySelector('.game-card'),style=getComputedStyle(grid);return style.gridTemplateColumns.split(' ').length>=4&&(innerHeight-grid.getBoundingClientRect().top+parseFloat(style.rowGap))/(card.getBoundingClientRect().height+parseFloat(style.rowGap))>=2.5})()`));
  check('grid fills content width evenly without leaving an unused right strip', await evaluate(`(()=>{const grid=document.querySelector('.games-grid'),count=getComputedStyle(grid).gridTemplateColumns.split(' ').length,cards=grid.querySelectorAll('.game-card');return count<2||Math.abs(cards[count-1].getBoundingClientRect().right-grid.getBoundingClientRect().right)<1})()`));
  check('versioned bridge returns host information', info.version === '1.1.0' && info.cefVersion.startsWith('152.0.14+') && typeof info.elevated === 'boolean');
  check('no user paths or payloads returned by info', Object.keys(info).sort().join(',') === 'cefVersion,elevated,maximized,trayAvailable,version,windowVisible');
  const sessionSnap = (await call('session.status')).data;
  check('session status reports host and Steam elevation booleans alongside per-entry accessStatus', typeof sessionSnap.hostElevated === 'boolean' && typeof sessionSnap.steamElevated === 'boolean' && sessionSnap.entries.every(entry => entry.accessStatus === 'ok'));
  const relaunchProbe = await call('app.relaunchElevated');
  check('elevated relaunch stays non-destructive and cancelled in test mode', relaunchProbe.ok && relaunchProbe.data.relaunching === false && relaunchProbe.data.cancelled === true);
  check('startup JavaScript has no uncaught exceptions', exceptions.length === 0);
  check('startup opens the library without promotional sections', await evaluate(`document.querySelector('h1').textContent === '游戏库' && !document.querySelector('.welcome, .archive-note, .masthead')`));
  check('integrated window controls, top drag toolbar and brand name are present', await evaluate(`document.querySelectorAll('.window-controls button').length === 3 && document.querySelector('.brand-name').textContent === 'Xin GameMate' && getComputedStyle(document.querySelector('.topbar')).webkitAppRegion === 'drag'`));
  check('brand icon, title and ordered flat bottom dock render cleanly without overlap', await evaluate(`(() => { const icon = document.querySelector('.brand-icon'); const name = document.querySelector('.brand-name'); const dock = [...document.querySelectorAll('.bottom-dock .dock-item')]; return icon.width === 28 && parseFloat(getComputedStyle(name).fontSize) === 14 && parseFloat(getComputedStyle(name).lineHeight) === 14 && Number(getComputedStyle(name).fontWeight) >= 700 && dock.map(item => item.textContent).join(',') === '添加游戏,游戏库,模型配置,设置'; })()`));
  check('admin badge CSS aligns optically with topbar brand title and hides unhovered disabled open-game buttons', await evaluate(`(() => { const probe = document.createElement('span'); probe.className = 'admin-mode-badge'; probe.textContent = '管理员模式'; document.querySelector('.topbar-brand').appendChild(probe); const bRect = probe.getBoundingClientRect(); const nRect = document.querySelector('.brand-name').getBoundingClientRect(); const bHeight = parseFloat(getComputedStyle(probe).height); probe.remove(); const aligned = Math.abs((bRect.top + bRect.bottom) / 2 - (nRect.top + nRect.bottom) / 2) <= 1.2 && bHeight === 20; const firstBtn = document.querySelector('.poster-frame .open-game'); if (!firstBtn) return aligned; const prevDisabled = firstBtn.disabled; firstBtn.disabled = true; const hiddenWhenDisabled = getComputedStyle(firstBtn).opacity === '0'; firstBtn.disabled = prevDisabled; return aligned && hiddenWhenDisabled; })()`));
  await click('button[aria-label="最大化"]');
  check('maximize control changes the real native window and updates its label', await waitFor(`document.querySelector('button[aria-label="还原窗口"]') !== null`) && (await call('app.info')).data.maximized);
  check('maximized library adds columns instead of over-stretching covers', await evaluate(`(()=>{const cards=[...document.querySelectorAll('.games-grid .poster-frame')];return cards.length>0 && cards.every(card=>card.getBoundingClientRect().width<=230) && getComputedStyle(document.querySelector('.games-grid')).gridTemplateColumns.split(' ').length>=4})()`));
  await writeFile(path.join(output, 'library-maximized.png'), Buffer.from((await send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
  await click('button[aria-label="还原窗口"]');
  check('restore returns the native window to its normal state', await waitFor(`document.querySelector('button[aria-label="最大化"]') !== null`) && !(await call('app.info')).data.maximized);
  check('source filters and view switch sit left-aligned above the library heading', await evaluate(`(() => { const main = document.querySelector('.main-content'), filters = document.querySelector('.library-toolbar .source-filters'), view = document.querySelector('.library-toolbar .view-switch'), title = document.querySelector('.library-header h1'); return !!filters && !!view && Math.abs(filters.getBoundingClientRect().left - main.getBoundingClientRect().left - parseFloat(getComputedStyle(main).paddingLeft)) < 1 && filters.getBoundingClientRect().bottom <= title.getBoundingClientRect().top; })()`));
  for (const type of ['keyDown', 'keyUp']) await send('Input.dispatchKeyEvent', { type, key: 'k', code: 'KeyK', modifiers: 2, windowsVirtualKeyCode: 75, nativeVirtualKeyCode: 75 });
  check('Ctrl+K opens the global command palette over the library', await waitFor(`!!document.querySelector('.cmd-panel') && document.querySelectorAll('.cmd-item').length >= 4 && getComputedStyle(document.querySelector('.topbar')).webkitAppRegion === 'no-drag'`));
  await evaluate(`new Promise(resolve => setTimeout(resolve, 220))`);
  await writeFile(path.join(output, 'command-palette.png'), Buffer.from((await send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
  await press('Escape', 'Escape', 27);
  check('Escape dismisses the command palette cleanly', await waitFor(`!document.querySelector('.cmd-panel')`));
  await send('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-reduced-motion', value: 'reduce' }] });
  await evaluate(`(() => { const record = event => { if (event.animationName === 'content-enter') { window.__libraryMotion = true; document.removeEventListener('animationstart', record); } }; document.addEventListener('animationstart', record); })()`);
  await evaluate(`window.__resultOrigin = { x: document.querySelector('.library-results').getBoundingClientRect().x, y: document.querySelector('.library-results').getBoundingClientRect().y }; window.__resultPositions = []; window.__snapshotFrames = []; window.__measureResults = true; const sample = () => { const rect = document.querySelector('.library-results').getBoundingClientRect(); window.__resultPositions.push({x:rect.x,y:rect.y}); const style = getComputedStyle(document.documentElement, '::view-transition-new(library-results)'); if (style.animationName === 'content-enter') window.__snapshotFrames.push({transform:style.transform,groupAnimation:getComputedStyle(document.documentElement, '::view-transition-group(library-results)').animationName}); if (window.__measureResults) requestAnimationFrame(sample); }; requestAnimationFrame(sample);`);
  await click('button[aria-label="紧凑列表"]');
  check('view switching animates the actual result snapshot', await waitFor(`window.__libraryMotion === true`));
  await evaluate(`delete window.__libraryMotion`);
  check('list view switches and persists through host storage', await waitFor(`document.querySelector('button[aria-label="紧凑列表"]').getAttribute('aria-pressed') === 'true'`));
  await evaluate(`new Promise(resolve => setTimeout(resolve, 220))`);
  await writeFile(path.join(output, 'library-list.png'), Buffer.from((await send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
  check('host remembers the selected list view', (await call('settings.get')).data.view === 'list');
  await click('button[aria-label="封面网格"]');
  check('grid view switches back', await waitFor(`document.querySelector('button[aria-label="封面网格"]').getAttribute('aria-pressed') === 'true'`));
  await click('.source-filters button:nth-child(2)');
  await click('.source-filters button:first-child');
  await evaluate(`new Promise(resolve => setTimeout(() => { window.__measureResults = false; resolve(); }, 220))`);
  check('view and source changes keep the results anchored without snapshot displacement', await evaluate(`window.__resultPositions.length > 2 && window.__resultPositions.every(point => Math.abs(point.x - window.__resultOrigin.x) < 1 && Math.abs(point.y - window.__resultOrigin.y) < 1) && window.__snapshotFrames.length > 0 && window.__snapshotFrames.every(frame => frame.transform === 'none' && frame.groupAnimation === 'none') && getComputedStyle(document.querySelector('.main-content')).scrollbarGutter === 'stable'`));
  await send('Emulation.setEmulatedMedia', { features: [] });
  await click('button[title="设置"]');
  check('fixed settings entry opens actual preferences with the current version', await evaluate(`!!document.querySelector('#close-action') && !!document.querySelector('#library-view') && !!document.querySelector('#main-theme') && !!document.querySelector('#companion-theme') && document.querySelector('.about-group p')?.textContent === ${JSON.stringify('版本 v' + info.version)} && document.querySelector('.about-cef')?.textContent?.includes('CEF 152.0.14') && document.querySelectorAll('.about-actions button').length === 3 && document.querySelector('.about-actions')?.textContent?.includes('检查更新')`));
  check('settings retain close preferences, theme switchers, privilege status, onboarding replay and both shortcut editors', await evaluate(`document.querySelectorAll('.setting-row').length === 8 && document.querySelectorAll('.shortcut-editor').length === 2 && document.querySelector('.settings-page').textContent.includes('运行权限') && !document.querySelector('.settings-page').textContent.includes('隐藏主界面') && !!document.querySelector('#close-action option[value="hide"]')`));
  check('settings use themed in-page select pickers', await evaluate(`CSS.supports('appearance', 'base-select') && [...document.querySelectorAll('select')].every(select => getComputedStyle(select).appearance === 'base-select' && getComputedStyle(select, '::picker(select)').borderRadius === '9px')`));
  await click('#main-theme'); await press('ArrowDown', 'ArrowDown', 40); await press('Enter', 'Enter', 13);
  check('switching main theme updates the document palette live', await waitFor(`document.documentElement.dataset.theme === 'light'`));
  await evaluate(`new Promise(resolve => setTimeout(resolve, 240))`);
  await writeFile(path.join(output, 'settings-light.png'), Buffer.from((await send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
  await click('#main-theme'); await press('ArrowUp', 'ArrowUp', 38); await press('Enter', 'Enter', 13);
  check('returning main theme restores the default dark palette', await waitFor(`document.documentElement.dataset.theme === 'dark'`));
  await click('#library-view');
  check('themed options open with a selected state', await evaluate(`document.querySelector('#library-view').matches(':open') && document.querySelector('#library-view option:checked').value === 'grid'`));
  await evaluate(`new Promise(resolve => setTimeout(resolve, 220))`);
  await writeFile(path.join(output, 'settings-picker.png'), Buffer.from((await send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
  await press('ArrowDown', 'ArrowDown', 40);
  await press('Enter', 'Enter', 13);
  check('keyboard selection in the styled picker persists through the host', await waitFor(`document.querySelector('#library-view').value === 'list'`) && (await call('settings.get')).data.view === 'list');
  await click('#library-view'); await press('ArrowUp', 'ArrowUp', 38); await press('Enter', 'Enter', 13);
  check('styled picker can return to the grid selection', await waitFor(`document.querySelector('#library-view').value === 'grid'`));
  await click('.settings-page > .settings-group:nth-of-type(5) .secondary-button');
  check('onboarding replay opens the 4-step interactive guide', await waitFor(`!!document.querySelector('.onboarding-shell')`));
  await evaluate(`new Promise(resolve => setTimeout(resolve, 420))`);
  await writeFile(path.join(output, 'onboarding-step1.png'), Buffer.from((await send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
  await click('.onboarding-step-pill[data-step="2"]');
  await waitFor(`!!document.querySelector('.onboarding-import') && !document.querySelector('.onboarding-import [role="status"]')`);
  await evaluate(`new Promise(resolve => setTimeout(resolve, 420))`);
  await writeFile(path.join(output, 'onboarding-step2.png'), Buffer.from((await send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
  await click('.onboarding-step-pill[data-step="3"]');
  check('onboarding step 3 renders the interactive 44 DIP companion sandbox', await waitFor(`!!document.querySelector('.playground-stage .floating-entry')`));
  await click('.playground-stage .floating-entry');
  check('clicking the sandbox floating entry expands the interactive companion preview', await waitFor(`!!document.querySelector('.playground-hud')`));
  await evaluate(`new Promise(resolve => setTimeout(resolve, 420))`);
  await writeFile(path.join(output, 'onboarding-step3.png'), Buffer.from((await send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
  await click('.onboarding-step-pill[data-step="4"]');
  await waitFor(`!!document.querySelector('.onboarding-close-step')`);
  await evaluate(`new Promise(resolve => setTimeout(resolve, 420))`);
  await writeFile(path.join(output, 'onboarding-step4.png'), Buffer.from((await send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
  await click('.onboarding-step-pill[data-step="1"]');
  await waitFor(`!!document.querySelector('.onboarding-welcome')`);
  await click('.onboarding-actions .secondary-button');
  check('skipping onboarding returns cleanly to the library', await waitFor(`!document.querySelector('.onboarding-shell') && document.querySelector('h1')?.textContent === '游戏库'`));
  await click('.bottom-dock .dock-primary');
  check('add-game dialog offers Steam and manual imports', await evaluate(`document.querySelector('dialog').open && document.querySelectorAll('.import-choice').length === 2`));
  check('modal entry animates with the requested timing', await evaluate(`getComputedStyle(document.querySelector('dialog')).animationName === 'modal-enter' && getComputedStyle(document.querySelector('dialog')).animationDuration === '0.16s' && getComputedStyle(document.querySelector('.topbar')).webkitAppRegion === 'no-drag'`));
  await send('Input.dispatchKeyEvent', { type: 'keyDown', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27, nativeVirtualKeyCode: 27 });
  await send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27, nativeVirtualKeyCode: 27 });
  check('modal remains mounted for its exit transition', await evaluate(`document.querySelector('dialog')?.dataset.closing === 'true' && getComputedStyle(document.querySelector('dialog')).animationName === 'modal-leave'`));
  check('Escape closes the modal and restores focus', await waitFor(`!document.querySelector('dialog') && document.activeElement.textContent.includes('添加游戏')`));

  await evaluate(`(() => {
    window.__steamMeasurements = [];
    window.__steamObserver = new MutationObserver(() => {
      const dialog = document.querySelector('.steam-modal');
      if (!dialog) return;
      const rect = dialog.getBoundingClientRect();
      window.__steamMeasurements.push({width:dialog.offsetWidth,height:dialog.offsetHeight,scanning:dialog.querySelector('.steam-stage')?.getAttribute('aria-busy') === 'true'});
    });
    window.__steamObserver.observe(document.body, {subtree:true,childList:true,attributes:true});
  })()`);
  await click('.bottom-dock .dock-primary');
  await click('.import-choice:first-child');
  check('real Steam scan completes in its import dialog', await waitFor(`document.querySelector('.steam-stage')?.getAttribute('aria-busy') === 'false'`));
  check('Steam scanning and results keep the cover-grid dialog dimensions', await evaluate(`window.__steamMeasurements.length > 0 && window.__steamMeasurements.some(rect => rect.scanning) && window.__steamMeasurements.every(rect => rect.width === 760 && rect.height === 620)`));
  check('Steam footer replaces return with a rescan action', await evaluate(`document.querySelector('.steam-modal .modal-footer .secondary-button').textContent==='重新扫描' && ![...document.querySelectorAll('.steam-modal button')].some(button=>button.textContent==='返回')`));
  if (await evaluate(`document.querySelectorAll('.candidate-card').length>0`)) {
    check('Steam candidates use the library cover and caption without launch controls', await evaluate(`!!document.querySelector('.candidate-list.games-grid .game-cover') && !!document.querySelector('.candidate-card .candidate-title') && !document.querySelector('.candidate-card .open-game, .candidate-row')`));
    if (await evaluate(`!!document.querySelector('.candidate-card:not(:disabled)')`)) {
      await click('.candidate-card:not(:disabled)');
      check('clicking the whole candidate selects its cover frame and updates the count', await waitFor(`document.querySelectorAll('.candidate-card:not(:disabled)[aria-pressed="true"]').length===1 && document.querySelector('.selection-count').textContent.startsWith('1 /') && getComputedStyle(document.querySelector('.candidate-card[aria-pressed="true"] .game-cover')).borderColor==='rgb(34, 136, 255)'`));
      await click('.steam-controls button[aria-label="紧凑列表"]');
      check('import list shares the saved view and preserves selection', await waitFor(`!!document.querySelector('.candidate-list.games-list .game-cover') && document.querySelectorAll('.candidate-card:not(:disabled)[aria-pressed="true"]').length===1`) && (await call('settings.get')).data.view==='list');
      await writeFile(path.join(output, 'steam-list.png'), Buffer.from((await send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
      await click('.steam-controls button[aria-label="封面网格"]');
      check('import returns to the same cover grid', await waitFor(`!!document.querySelector('.candidate-list.games-grid')`));
      await click('.select-all input');
      check('select all selects every available candidate but never enables imported games', await evaluate(`[...document.querySelectorAll('.candidate-card')].every(button=>button.getAttribute('aria-pressed')==='true')`));
    }
  }
  await writeFile(path.join(output, 'steam-results.png'), Buffer.from((await send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
  await evaluate(`window.__steamObserver.disconnect(); delete window.__steamObserver; delete window.__steamMeasurements;`);
  await click('dialog .modal-footer .secondary-button');
  check('rescan refreshes candidates in the same dialog and clears the old selection', await waitFor(`document.querySelector('.steam-stage')?.getAttribute('aria-busy')==='false' && !document.querySelector('.candidate-card:not(:disabled)[aria-pressed="true"]')`));
  await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 700, deviceScaleFactor: 1, mobile: false });
  check('Steam dialog and its footer fit a narrow viewport', await waitFor(`(()=>{const dialog=document.querySelector('.steam-modal').getBoundingClientRect(),footer=document.querySelector('.steam-modal .modal-footer').getBoundingClientRect();return dialog.width<=innerWidth && dialog.left>=0 && footer.bottom<=innerHeight && document.documentElement.scrollWidth<=innerWidth})()`));
  await writeFile(path.join(output, 'steam-narrow.png'), Buffer.from((await send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
  await send('Emulation.clearDeviceMetricsOverride');
  const importName = await evaluate(`document.querySelector('.candidate-card:not(:disabled)')?.getAttribute('aria-label')`);
  if (importName) {
    await click('.candidate-card:not(:disabled)');
    await click('.steam-modal .modal-footer .primary-button');
    check('frame-selected Steam game imports through the real dialog and host', await waitFor(`!document.querySelector('dialog') && [...document.querySelectorAll('.game-title')].some(button=>button.textContent===${JSON.stringify(importName)})`) && (await call('library.list')).data.some(game=>game.source==='steam' && game.name===importName));
    await click('.toast-success button');
    check('import feedback closes before the next library action', await waitFor(`!document.querySelector('.toast-success')`));
    await click('.bottom-dock .dock-primary'); await click('.import-choice:first-child');
    check('rescanning after import marks the installed game as already in the library', await waitFor(`(()=>{const button=[...document.querySelectorAll('.candidate-card')].find(button=>button.getAttribute('aria-label')===${JSON.stringify(importName)});return button?.disabled && button.getAttribute('aria-pressed')==='true' && button.textContent.includes('已在游戏库')})()`));
  }
  await click('dialog button[aria-label="关闭对话框"]');
  check('Steam close returns to the library after its transition', await waitFor(`!document.querySelector('dialog') && document.querySelector('h1').textContent === '游戏库'`));

  for (const [name, request, persistent, code] of [
    ['malformed JSON', '{', false, 400],
    ['unknown command', JSON.stringify({ version: 1, method: 'file.read' }), false, 400],
    ['wrong protocol version', JSON.stringify({ version: 2, method: 'app.info' }), false, 400],
    ['extra parameters', JSON.stringify({ version: 1, method: 'app.info', path: 'secret' }), false, 400],
    ['oversized valid JSON message', JSON.stringify({ version: 1, method: 'app.info', padding: 'x'.repeat(65536) }), false, 400],
    ['arbitrary launch path', JSON.stringify({ version: 1, method: 'library.open', params: { id: '../../private' } }), false, 400],
    ['unapproved import candidate', JSON.stringify({ version: 1, method: 'library.import', params: { ids: ['00000000-0000-0000-0000-000000000000'] } }), false, 500],
    ['persistent query', JSON.stringify({ version: 1, method: 'app.info' }), true, 403],
    ['invalid close decision', JSON.stringify({ version: 1, method: 'window.resolveClose', params: { action: 'execute', remember: false } }), false, 400],
    ['invalid close remember type', JSON.stringify({ version: 1, method: 'window.resolveClose', params: { action: 'cancel', remember: 'yes' } }), false, 400],
    ['close decision without a pending prompt', JSON.stringify({ version: 1, method: 'window.resolveClose', params: { action: 'quit', remember: false } }), false, 409],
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
    const more = 'button[aria-label=' + JSON.stringify('更多操作：' + probe.name) + ']';
    await click(more);
    check('three dots open four real game actions instead of removing immediately', await waitFor(`document.querySelectorAll('.game-menu:popover-open [role="menuitem"]').length===4 && !document.querySelector('dialog')`));
    await evaluate(`new Promise(resolve => setTimeout(resolve, 180))`);
    await writeFile(path.join(output, 'game-menu.png'), Buffer.from((await send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
    await press('ArrowDown', 'ArrowDown', 40);
    check('menu supports keyboard item navigation', await evaluate(`document.activeElement.dataset.action==='directory'`));
    await press('Escape', 'Escape', 27);
    check('Escape closes the menu and returns focus to its trigger', await waitFor(`!document.querySelector('.game-menu:popover-open') && document.activeElement.getAttribute('aria-label')===${JSON.stringify('更多操作：' + probe.name)}`));
    await click(more); await click('.game-menu:popover-open [data-action="rename"]');
    check('rename opens an accessible name editor', await waitFor(`!!document.querySelector('#rename-game-name') && document.activeElement.id==='rename-game-name'`));
    await send('Input.insertText', { text: '取消的名称' }); await click('dialog .secondary-button');
    check('cancelling rename preserves the saved name', await waitFor(`!document.querySelector('dialog')`) && (await query(JSON.stringify({version:1,method:'library.get',params:{id:probeId}}))).data.name===probe.name);
    await click(more); await click('.game-menu:popover-open [data-action="rename"]');
    await evaluate(`document.querySelector('#rename-game-name').select()`); await send('Input.insertText', { text: '重命名功能验收' });
    await click('dialog .primary-button');
    check('rename saves through the real host and updates the library', await waitFor(`!document.querySelector('dialog') && !!document.querySelector('button[aria-label="查看详情：重命名功能验收"]')`));
    check('renamed game is searchable by its new display name', (await query(JSON.stringify({version:1,method:'library.get',params:{id:probeId}}))).data.name==='重命名功能验收');
    await query(JSON.stringify({version:1,method:'library.rename',params:{id:probeId,name:probe.name}}));
    await waitFor(`!!document.querySelector(${JSON.stringify(more)})`);
    const pinned = entries.find(entry => entry.source === 'steam');
    for (const id of [probeId,pinned.id]) check('pin persists through the bounded host method', (await query(JSON.stringify({version:1,method:'library.pin',params:{id,pinned:true}}))).ok);
    check('latest pin precedes earlier pins', (await call('library.list')).data.slice(0,2).map(entry=>entry.id).join(',')===pinned.id+','+probeId);
    await query(JSON.stringify({version:1,method:'library.pin',params:{id:probeId,pinned:false}}));
    check('unpin preserves the other pinned game', (await call('library.list')).data[0].id===pinned.id);
    if (await evaluate(`!!document.querySelector('.toast-success')`)) {
      await click('.toast-success button');
      await waitFor(`!document.querySelector('.toast-success')`);
    }
    const dimensions = [];
    for (const width of [1280,1001,999,761,759,640,390]) {
      await send('Emulation.setDeviceMetricsOverride', {width,height:844,deviceScaleFactor:1,mobile:false});
      dimensions.push(await evaluate(`(()=>{const css=s=>getComputedStyle(document.querySelector(s));return [document.documentElement.scrollWidth<=innerWidth,css('.cover-fallback-name').fontSize,css('.game-title').fontSize,css('.source-filters button').fontSize,css('.view-switch button').width,css('.poster-frame .game-more').width]})()`));
    }
    check('typography, toolbar controls and overflow stay consistent across every window breakpoint', dimensions.every(value=>value[0] && JSON.stringify(value)===JSON.stringify(dimensions[0])));
    await send('Emulation.clearDeviceMetricsOverride');
    for (const [method,params] of [['library.pin',{id:probeId,pinned:'yes'}],['library.rename',{id:'../private',name:'x'}],['library.directory',{id:probeId,path:'C:\\'}]]) check('new actions reject unchecked parameters', !(await query(JSON.stringify({version:1,method,params}))).ok);
    check('test fixture game comes from the real host database', !!probe);
    check('imported entries remain pending compatibility verification', entries.every(entry => entry.compatibility === 'unverified'));
    check('library listing does not expose launch paths', entries.every(entry => !('launchEntry' in entry)));
    await click('button[aria-label=' + JSON.stringify('查看详情：' + probe.name) + ']');
    check('game title opens the inline Theater View with details and live records', await waitFor(`!!document.querySelector('.theater-view.game-details-modal .launch-entry') && !!document.querySelector('.theater-right .records-panel')`));
    const detail = await query(JSON.stringify({ version: 1, method: 'library.get', params: { id: probeId } }));
    check('details use the saved launch entry and source', detail.ok && detail.data.source === probe.source && await evaluate(`document.querySelector('.launch-entry').textContent === ${JSON.stringify(detail.data.launchEntry)}`));
    check('details separate unsent requests from unconfirmed running state', await evaluate(`document.querySelector('.launch-status').textContent.includes('未发送') && document.querySelector('.launch-status').textContent.includes('未运行') && !document.querySelector('.launch-status').textContent.includes('正在运行')`));
    check('pending compatibility includes its conditions without claiming support', await evaluate(`document.querySelector('.compatibility-details').textContent.includes('待验证') && document.querySelector('.compatibility-details').textContent.includes('保护状态')`));
    for (const [width, height] of [[1120, 760], [390, 720]]) {
      await send('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: 1, mobile: false });
      check(`details fit the viewport at ${width}x${height}`, await evaluate(`(() => { const view = document.querySelector('.theater-view'); const rect = view.getBoundingClientRect(); return rect.left >= 0 && rect.right <= innerWidth && document.documentElement.scrollWidth <= innerWidth; })()`));
      await writeFile(path.join(output, `game-details-${width}.png`), Buffer.from((await send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
    }
    await send('Emulation.clearDeviceMetricsOverride');
    await press('Escape', 'Escape', 27);
    check('closing details restores focus to the game title', await waitFor(`!document.querySelector('.theater-view') && document.activeElement.getAttribute('aria-label') === ${JSON.stringify('查看详情：' + probe.name)}`));
    check('game action is labelled open game', await evaluate(`Array.from(document.querySelectorAll('.open-game')).every(button => button.textContent === '打开游戏')`));
    await click('input[aria-label="搜索游戏"]');
    await send('Input.insertText', { text: 'NoSuchGame-Verification-Only' });
    check('search uses real library entries and has an empty result', await waitFor(`document.querySelectorAll('.game-card').length === 0 && document.body.textContent.includes('没有找到相关游戏')`));
    await click('.empty-state .secondary-button');
    check('clear search restores library entries', await waitFor(`document.querySelectorAll('.game-card').length === ${entries.length}`));
    await click('.source-filters button:nth-child(2)');
    check('Steam filter contains only Steam entries', await waitFor(`Array.from(document.querySelectorAll('.game-source')).every(label => label.textContent === 'Steam') && document.querySelectorAll('.game-card').length === ${entries.filter(entry => entry.source === 'steam').length}`));
    await searchFor('法环');
    check('search suggestions match the actual current-source library entries', await waitFor(`document.querySelectorAll('[role="option"]').length === 1 && document.querySelector('[role="option"] span').textContent === '艾尔登法环' && document.querySelectorAll('.game-card').length === 1`));
    await writeFile(path.join(output, 'search-suggestions.png'), Buffer.from((await send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
    const libraryTargets = (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).length;
    await press('ArrowDown', 'ArrowDown', 40);
    check('keyboard suggestion selection keeps input focus and identifies the active option', await evaluate(`document.activeElement.getAttribute('role') === 'combobox' && document.activeElement.getAttribute('aria-activedescendant') === document.querySelector('[role="option"][aria-selected="true"]').id`));
    await press('Enter', 'Enter', 13);
    check('confirming a suggestion fills its name, filters and closes the popup without launching', await waitFor(`document.querySelector('input[role="combobox"]').value === '艾尔登法环' && !document.querySelector('[role="listbox"]') && document.querySelectorAll('.game-card').length === 1 && document.querySelector('button[aria-label="封面网格"]').getAttribute('aria-pressed') === 'true'`));
    check('search confirmation creates no companion', (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).length === libraryTargets);
    await searchFor('本机');
    check('suggestions respect the current Steam filter', await waitFor(`!document.querySelector('[role="option"]') && document.querySelector('.search-suggestions')?.textContent.includes('没有匹配的游戏')`));
    await press('Escape', 'Escape', 27);
    check('Escape hides suggestions without clearing the typed query', await evaluate(`!document.querySelector('.search-suggestions') && document.querySelector('input[role="combobox"]').value === '本机'`));
    await click('.source-filters button:first-child');
    await searchFor('本机');
    check('all-source suggestions include matching manual entries', await waitFor(`document.querySelector('[role="option"] span')?.textContent === ${JSON.stringify(probe.name)}`));
    await click('[role="option"]');
    check('mouse suggestion confirmation keeps focus and uses the same filter behavior', await waitFor(`document.activeElement.getAttribute('role') === 'combobox' && !document.querySelector('.search-suggestions') && document.querySelector('input[role="combobox"]').value === ${JSON.stringify(probe.name)}`));
    await searchFor('');
    check('clearing search restores all real library entries', await waitFor(`document.querySelectorAll('.game-card').length === ${entries.length}`));
    await evaluate(`window.__feedbackOrigin = { top: document.querySelector('.library-results').getBoundingClientRect().top, scroll: document.querySelector('.main-content').scrollTop };`);
    await click('button[aria-label=' + JSON.stringify('打开游戏：' + probe.name) + ']');
    check('successful action uses a floating Toast without shifting the page', await waitFor(`document.querySelector('.toast-success')?.matches(':popover-open') && document.querySelector('.library-results').getBoundingClientRect().top === window.__feedbackOrigin.top && document.querySelector('.main-content').scrollTop === window.__feedbackOrigin.scroll`));
    check('success Toast has the flat hairline style and a three-second countdown', await waitFor(`(() => { const toast = document.querySelector('.toast-success'); const progress = toast?.querySelector('.toast-countdown > div'); return toast && getComputedStyle(toast).position === 'fixed' && getComputedStyle(toast).borderRadius === '10px' && progress?.getAnimations().some(animation => animation.effect.getTiming().duration === 3000); })()`));
    const pages = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
    const companionTarget = pages.find(page => page.type === 'page' && page.url.endsWith('#entry'));
    check('a launch request does not prematurely select or expand a companion', !!companionTarget && !pages.some(page=>page.url.endsWith('#companion/' + probeId)) && (await call('session.status')).data.currentId==='');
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
    check('launching a non-game program leaves the floating entry hidden', await companionEvaluate(`new Promise(resolve => window.gamemateQuery({request:JSON.stringify({version:1,method:'app.info'}),persistent:false,onSuccess:r=>resolve(!JSON.parse(r).windowVisible),onFailure:()=>resolve(false)}))`));
    check('companion surface cannot trigger elevated relaunch', await companionEvaluate(`new Promise(resolve => window.gamemateQuery({request:JSON.stringify({version:1,method:'app.relaunchElevated'}),persistent:false,onSuccess:()=>resolve(false),onFailure:code=>resolve(code===403)}))`));
    check('companion can be hidden without quitting the library', await companionEvaluate(`new Promise(resolve => window.gamemateQuery({request:JSON.stringify({version:1,method:'window.hide'}),persistent:false,onSuccess:()=>resolve(true),onFailure:()=>resolve(false)}))`));
    check('main window remains responsive after companion hide', (await call('app.info')).ok);
    check('companion keeps its native window hidden', await companionEvaluate(`new Promise(resolve => window.gamemateQuery({request:JSON.stringify({version:1,method:'app.info'}),persistent:false,onSuccess:r=>resolve(!JSON.parse(r).windowVisible),onFailure:()=>resolve(false)}))`));
    await click('button[aria-label=' + JSON.stringify('查看详情：' + probe.name) + ']');
    check('successful launch is recorded only as a request in details', await waitFor(`document.querySelector('.launch-status')?.textContent.includes('已发出') && document.querySelector('.launch-status')?.textContent.includes('未运行')`));
    check('opening a game does not promote its compatibility status', (await query(JSON.stringify({ version: 1, method: 'library.get', params: { id: probeId } }))).data.compatibility === 'unverified');
    await press('Escape', 'Escape', 27);
    check('details close after showing the request result', await waitFor(`!document.querySelector('.theater-view')`));
    const missing = entries.find(entry => entry.name === '失效入口验证');
    await evaluate(`document.querySelector(${JSON.stringify('button[aria-label=' + JSON.stringify('打开游戏：' + missing.name) + ']')}).scrollIntoView({block:'nearest'})`);
    await evaluate(`window.__feedbackOrigin = { top: document.querySelector('.library-results').getBoundingClientRect().top, scroll: document.querySelector('.main-content').scrollTop };`);
    await click('button[aria-label=' + JSON.stringify('打开游戏：' + missing.name) + ']');
    check('failed game launch reports its actual missing entry', await waitFor(`document.querySelector('[role="alert"]')?.textContent.includes('游戏入口已不存在')`));
    check('error Toast is in the top layer without shifting content or stealing focus', await evaluate(`document.querySelector('.toast-error').matches(':popover-open') && document.querySelector('.library-results').getBoundingClientRect().top === window.__feedbackOrigin.top && document.querySelector('.main-content').scrollTop === window.__feedbackOrigin.scroll && !document.querySelector('.toast-error').contains(document.activeElement)`));
    await evaluate(`new Promise(resolve => setTimeout(resolve, 400))`);
    await evaluate(`document.querySelector('.toast-error button').focus()`);
    check('keyboard focus pauses the Toast countdown', await waitFor(`document.querySelector('.toast-error')?.dataset.paused === 'true' && document.querySelector('.toast-error .toast-countdown > div').getAnimations()[0]?.playState === 'paused'`));
    await writeFile(path.join(output, 'error-toast.png'), Buffer.from((await send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
    await evaluate(`document.querySelector('input[aria-label="搜索游戏"]').focus()`);
    await send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: 225, y: 40 });
    check('leaving the Toast resumes its remaining countdown', await waitFor(`document.querySelector('.toast-error')?.dataset.paused === 'false' && document.querySelector('.toast-error .toast-countdown > div').getAnimations()[0]?.playState === 'running'`));
    check('failed launch does not show an unrelated companion', await companionEvaluate(`new Promise(resolve => window.gamemateQuery({request:JSON.stringify({version:1,method:'app.info'}),persistent:false,onSuccess:r=>resolve(!JSON.parse(r).windowVisible),onFailure:()=>resolve(false)}))`));
    await click('button[aria-label="关闭错误提示"]');
    check('manual Toast dismissal plays an exit before removal', await evaluate(`document.querySelector('.toast-error')?.dataset.closing === 'true'`) && await waitFor(`!document.querySelector('.toast-error')`));
    await click('button[aria-label=' + JSON.stringify('查看详情：' + missing.name) + ']');
    check('failed launch has a separate request failure and keeps compatibility pending', await waitFor(`document.querySelector('.launch-status')?.textContent.includes('发送失败') && document.querySelector('.launch-status')?.textContent.includes('游戏入口已不存在') && document.querySelector('.compatibility-details')?.textContent.includes('待验证')`));
    await press('Escape', 'Escape', 27);
    check('failed-entry details close normally', await waitFor(`!document.querySelector('.theater-view')`));
    await click('button[aria-label=' + JSON.stringify('查看详情：' + probe.name) + ']');
    check('details can be reopened before removal', await waitFor(`!!document.querySelector('.game-details-modal .launch-entry')`));
    await click('.details-remove');
    check('details open a single removal confirmation without nested dialogs', await waitFor(`document.querySelectorAll('dialog').length === 1 && !!document.querySelector('dialog .danger-button')`));
    await evaluate(`new Promise(resolve => setTimeout(resolve, 200))`);
    await writeFile(path.join(output, 'remove-modal.png'), Buffer.from((await send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
    check('game removal asks for confirmation', await evaluate(`document.querySelector('dialog')?.textContent.includes('游戏安装文件会完整保留')`));
    check('removal names the source and complete data boundaries', await evaluate(`(() => { const text = document.querySelector('dialog').textContent; return ['手动添加', '待办', '备忘录', '攻略标签页', 'AI 对话与摘要', '窗口设置', '游戏存档', '共享网页登录状态'].every(value => text.includes(value)); })()`));
    await click('dialog .secondary-button');
    check('cancel removal finishes its exit transition', await waitFor(`!document.querySelector('dialog')`));
    check('cancel removal preserves the library', (await call('library.list')).data.length === entries.length);
    await click('.theater-back');
    await waitFor(`!document.querySelector('.theater-view')`);
    await click('button[aria-label=' + JSON.stringify('更多操作：' + probe.name) + ']');
    await click('.game-menu:popover-open [data-action="remove"]');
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
  await query(JSON.stringify({ version: 1, method: 'settings.set', params: { key: 'closeAction', value: 'ask' } }));
  await click('button[aria-label="关闭窗口"]');
  check('native close request opens the animated in-app prompt', await waitFor(`document.querySelector('dialog')?.textContent.includes('记住我的选择')`));
  await evaluate(`new Promise(resolve => setTimeout(resolve, 220))`);
  await writeFile(path.join(output, 'close-prompt.png'), Buffer.from((await send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
  await click('.remember-close input');
  await click('.close-footer > .secondary-button');
  check('cancel close leaves the window and remembered policy unchanged', await waitFor(`!document.querySelector('dialog')`) && (await call('app.info')).data.windowVisible && (await call('settings.get')).data.closeAction === 'ask');
  await click('button[aria-label="关闭窗口"]');
  await click('.remember-close input');
  await click('.close-footer .primary-button');
  check('remembered hide finishes the animation before hiding the native window', await waitFor(`!document.querySelector('dialog')`) && !(await call('app.info')).data.windowVisible && (await call('settings.get')).data.closeAction === 'hide');
  await call('window.show');
  await call('window.close');
  check('subsequent close honors the saved tray action without prompting', await waitFor(`document.querySelector('dialog') === null`) && !(await call('app.info')).data.windowVisible);
  await writeFile(path.join(output, 'library-before-restart.json'), JSON.stringify((await call('library.list')).data, null, 2));
  await call('window.show');
  await query(JSON.stringify({ version: 1, method: 'settings.set', params: { key: 'closeAction', value: 'ask' } }));
  await click('button[aria-label="关闭窗口"]');
  const closed = new Promise(resolve => socket.addEventListener('close', resolve, { once: true }));
  const companionClosed = companionSocket ? new Promise(resolve => companionSocket.addEventListener('close', resolve, { once: true })) : Promise.resolve();
  await click('.close-footer > div .secondary-button');
  let closeTimer;
  try {
    await Promise.race([Promise.all([closed, companionClosed]), new Promise((_resolve, reject) => {
      closeTimer = setTimeout(() => reject(new Error('Host browser did not close after the exit confirmation')), 7000);
    })]);
  } finally { clearTimeout(closeTimer); }
  check('in-app exit confirmation completes the CEF browser close', true);
  if (companionSocket) check('app quit closes both main and companion browsers', companionSocket.readyState === WebSocket.CLOSED);
  check('interaction checks leave no uncaught JavaScript errors', exceptions.length === 0);
  const result = { verifiedAt: new Date().toISOString(), fixtureGames: !!probeId, info, checks, screenshots: ['ui-1120.png', 'ui-640.png', 'ui-390.png', 'steam-results.png', 'settings-picker.png', 'close-prompt.png', ...(probeId ? ['search-suggestions.png', 'error-toast.png', 'game-details-1120.png', 'game-details-390.png'] : [])], shutdown: 'Real CEF target(s) closed through the animated close confirmation; process exit is checked by the launcher.' };
  await writeFile(path.join(output, 'host-smoke.json'), JSON.stringify(result, null, 2));
  console.log(JSON.stringify(result, null, 2));
} catch (error) {
  await writeFile(path.join(output, 'failure-checks.json'), JSON.stringify({ error: error.message, currentAction, checks, exceptions }, null, 2));
  try {
    const state = await evaluate(`({url:location.href,ready:document.readyState,text:document.body?.innerText,active:document.activeElement?.outerHTML,resources:performance.getEntriesByType('resource').map(resource=>({name:resource.name,duration:resource.duration}))})`);
    await writeFile(path.join(output, 'failure-state.json'), JSON.stringify({ error: error.message, exceptions, state }, null, 2));
    const screenshot = await send('Page.captureScreenshot', { format: 'png' });
    await writeFile(path.join(output, 'failure.png'), Buffer.from(screenshot.data, 'base64'));
  } catch { /* Preserve the original integration failure. */ }
  throw error;
} finally {
  if (socket.readyState === WebSocket.OPEN) {
    try { await Promise.race([call('app.quit'), new Promise(resolve => socket.addEventListener('close', resolve, { once: true }))]); }
    catch { /* Preserve test failures while still attempting the normal host exit. */ }
  }
  socket.close();
  companionSocket?.close();
  for (const operation of pending.values()) clearTimeout(operation.timer);
}
