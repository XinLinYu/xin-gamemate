// Real CEF host, SQLite profile and Win32 windows; no real-game compatibility claim.
import assert from 'node:assert/strict';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { DatabaseSync } from 'node:sqlite';
import { randomUUID } from 'node:crypto';
import { spawn, spawnSync } from 'node:child_process';
import path from 'node:path';

const [phase, profile, output, portText, hostPidText, firstPidText, secondPidText, firstProgram, secondProgram, helper] = process.argv.slice(2);
await mkdir(output, { recursive: true });
const fixtureFile = path.join(output, 'fixture.json');
if (phase === 'prepare') {
  await mkdir(profile, { recursive: true });
  const fixture = { first: randomUUID(), second: randomUUID() };
  const database = new DatabaseSync(path.join(profile, 'library.sqlite3'));
  try {
    database.exec("CREATE TABLE games(id TEXT PRIMARY KEY,name TEXT NOT NULL,source TEXT NOT NULL,launch TEXT NOT NULL,identity TEXT NOT NULL UNIQUE,cover TEXT NOT NULL DEFAULT ''); CREATE TABLE preferences(key TEXT PRIMARY KEY,value TEXT NOT NULL);");
    const insert = database.prepare("INSERT INTO games(id,name,source,launch,identity,cover) VALUES(?,?,'manual',?,?,'')");
    for (const [id, program] of [[fixture.first, firstProgram], [fixture.second, secondProgram]]) insert.run(id, '同名窗口测试', path.resolve(program), 'manual:' + path.resolve(program).toLowerCase());
  } finally { database.close(); }
  await writeFile(fixtureFile, JSON.stringify(fixture)); process.exit(0);
}
if (!['save', 'restore'].includes(phase)) throw new Error('Invalid window test phase');
const fixture = JSON.parse(await readFile(fixtureFile, 'utf8'));
const port = Number(portText), hostPid = Number(hostPidText);
const checks = [], skipped = [], clients = [];
const check = (name, condition) => { assert.ok(condition, name); checks.push(name); };
const run = (...args) => spawnSync(helper, args.map(String), { encoding: 'utf8', windowsHide: true, timeout: 7000 });
const native = (...args) => { const result = run('--window', hostPid, ...args); assert.equal(result.status, 0, result.stderr); return JSON.parse(result.stdout); };
async function waitUntil(operation, name) {
  for (let i = 0; i < 100; i++) { try { if (await operation()) return; } catch {} await new Promise(resolve => setTimeout(resolve, 100)); }
  throw new Error(name);
}
class Client {
  constructor(socket) {
    this.socket = socket; this.next = 0; this.pending = new Map(); this.exceptions = [];
    socket.addEventListener('message', event => {
      const message = JSON.parse(event.data);
      if (message.method === 'Runtime.exceptionThrown') this.exceptions.push(message.params.exceptionDetails.text);
      const task = this.pending.get(message.id); if (!task) return;
      clearTimeout(task.timer); this.pending.delete(message.id);
      if (message.error) task.reject(new Error(message.error.message)); else task.resolve(message.result);
    });
  }
  send(method, params = {}) { return new Promise((resolve, reject) => { const id = ++this.next; const timer = setTimeout(() => { this.pending.delete(id); reject(new Error(method + ' timed out')); }, 7000); this.pending.set(id, { resolve, reject, timer }); this.socket.send(JSON.stringify({ id, method, params })); }); }
  async evaluate(expression) { const result = await this.send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true }); if (result.exceptionDetails) throw new Error(result.exceptionDetails.text); return result.result.value; }
  call(method, params) { const request = JSON.stringify({ version: 1, method, ...(params ? { params } : {}) }); return this.evaluate(`new Promise(resolve=>window.gamemateQuery({request:${JSON.stringify(request)},persistent:false,onSuccess:r=>resolve({ok:true,data:JSON.parse(r)}),onFailure:(code,message)=>resolve({ok:false,code,message})}))`); }
  wait(expression) { return waitUntil(() => this.evaluate(expression), expression); }
  async click(selector) {
    const point = await this.evaluate(`(()=>{const element=document.querySelector(${JSON.stringify(selector)});element.scrollIntoView({block:'center'});const r=element.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2}})()`);
    for (const type of ['mousePressed', 'mouseReleased']) await this.send('Input.dispatchMouseEvent', { type, ...point, button: 'left', clickCount: 1 });
  }
  async screenshot(name) { await writeFile(path.join(output, name), Buffer.from((await this.send('Page.captureScreenshot', { format: 'png' })).data, 'base64')); }
}
const pages = async () => (await fetch(`http://127.0.0.1:${port}/json/list`, { signal: AbortSignal.timeout(1000) })).json();
async function connect(url) {
  let target; await waitUntil(async () => { target = (await pages()).find(page => page.url === url || (url.endsWith('#entry') && page.url.includes('#companion/'))); return !!target; }, 'Missing host document');
  const socket = new WebSocket(target.webSocketDebuggerUrl); await new Promise((resolve, reject) => { socket.addEventListener('open', resolve, { once: true }); socket.addEventListener('error', reject, { once: true }); });
  const client = new Client(socket); clients.push(client); await client.send('Runtime.enable'); await client.send('Page.enable'); return client;
}
let main, companion, occupied;
const status = async () => (await companion.call('overlay.status')).data;
async function reveal(pid, id) {
  const result = spawnSync(firstProgram, ['--reveal', String(hostPid), String(pid)], { windowsHide: true, timeout: 7000 }); assert.equal(result.status, 0);
  await companion.wait(`location.hash===${JSON.stringify('#companion/' + id)} && document.querySelectorAll('.companion-nav button').length===4`);
}
const inside = value => value.bounds.x >= value.work.x && value.bounds.y >= value.work.y && value.bounds.x + value.bounds.width <= value.work.x + value.work.width && value.bounds.y + value.bounds.height <= value.work.y + value.work.height;
try {
  main = await connect('https://app.xin-gamemate.invalid/index.html');
  await main.wait(`document.querySelector('.app-shell')?.dataset.hostState==='ready'`);
  companion = await connect('https://app.xin-gamemate.invalid/index.html#entry');
  await main.call('window.show');
  check('main window can take foreground independently of companion restoration', native('focus-main').mainForeground);
  await waitUntil(async () => !(await status()).visible && !native('snapshot').visible, 'The game entry remained visible over the main window');
  await companion.wait(`!!document.querySelector('.floating-entry')`);
  const initial = native('snapshot');
  const dip = value => Math.round(value * initial.dpi / 96);
  const focusGame = () => spawnSync(firstProgram, ['--focus', String(hostPid), firstPidText], { windowsHide: true, timeout: 7000 }).status;
  check('normal library use keeps the floating entry hidden', !initial.visible && !(await status()).visible);
  check('main and companion never have Windows caption styles after activation', !native('activate').caption && !native('snapshot').mainCaption);
  check('main window cannot adjust companion opacity', !(await main.call('window.opacity', { id: fixture.first, opacity: 50 })).ok);
  if (phase === 'save') {
    const original = (await main.call('settings.get')).data;
    check('two defaults retain the established combinations', original.toggleShortcut === 'Ctrl+Alt+Space' && original.modeShortcut === 'Ctrl+Alt+M');
    const free = ['F6', 'F7', 'F8', 'F9', 'F10', 'F11', 'F13'].map(key => 'Ctrl+Alt+' + key).filter(key => run('--probe', key).status === 0);
    check('isolated checks have three available test combinations', free.length >= 3);
    fixture.toggle = free[0]; fixture.mode = free[1]; fixture.conflict = free[2];
    check('both shortcuts can be changed without restart', (await main.call('settings.set', { key: 'toggleShortcut', value: fixture.toggle })).ok && (await main.call('settings.set', { key: 'modeShortcut', value: fixture.mode })).ok);
    check('new shortcut combinations are actually registered in Windows', run('--probe', fixture.toggle).status === 1 && run('--probe', fixture.mode).status === 1);
    if (original.toggleAvailable) check('the previous reveal combination is released', run('--probe', original.toggleShortcut).status === 0);
    check('the two actions reject the same combination', !(await main.call('settings.set', { key: 'modeShortcut', value: fixture.toggle })).ok);
    occupied = spawn(helper, ['--occupy', fixture.conflict], { windowsHide: true, stdio: ['pipe', 'pipe', 'pipe'] });
    await new Promise((resolve, reject) => { const timer = setTimeout(() => reject(new Error('Conflict fixture did not start')), 5000); occupied.stdout.once('data', data => { clearTimeout(timer); data.toString().includes('ready') ? resolve() : reject(new Error('Conflict fixture failed')); }); occupied.once('error', reject); });
    check('an OS-occupied shortcut is rejected', !(await main.call('settings.set', { key: 'toggleShortcut', value: fixture.conflict })).ok);
    check('failed registration keeps the saved and registered old shortcut', (await main.call('settings.get')).data.toggleShortcut === fixture.toggle && run('--probe', fixture.toggle).status === 1);
    await main.click('button[title="设置"]'); await main.wait(`document.querySelectorAll('.shortcut-editor input').length===2`);
    await main.wait(`document.querySelector('.shortcut-editor input').value===${JSON.stringify(fixture.toggle)}`);
    check('settings expose two editable shortcut controls with actual values', await main.evaluate(`document.querySelector('.shortcut-editor input').value===${JSON.stringify(fixture.toggle)}`));
    await main.click('.shortcut-editor input');
    const functionKey = fixture.conflict.split('+').at(-1);
    for (const type of ['keyDown', 'keyUp']) await main.send('Input.dispatchKeyEvent', { type, key: functionKey, code: functionKey, modifiers: 3, windowsVirtualKeyCode: 111 + Number(functionKey.slice(1)) });
    await main.wait(`document.querySelector('.shortcut-editor input').value===${JSON.stringify(fixture.conflict)}`);
    await main.click('.shortcut-editor button');
    await main.wait(`document.querySelector('.toast')?.textContent.includes('占用')`);
    check('the shortcut editor records keys and retains the draft when registration fails', await main.evaluate(`document.querySelector('.shortcut-editor input').value===${JSON.stringify(fixture.conflict)}`) && (await main.call('settings.get')).data.toggleShortcut === fixture.toggle);
    occupied.stdin.end('\n');
    await main.screenshot('shortcut-settings.png');
    const initialFocus = spawnSync(firstProgram, ['--focus', String(hostPid), firstPidText], { windowsHide: true, timeout: 7000, encoding: 'utf8' });
    assert.equal(initialFocus.status, 0, 'Foreground fixture failed: ' + JSON.stringify({ status: initialFocus.status, error: initialFocus.error?.message, stderr: initialFocus.stderr }));
    check('the actual game can take foreground without a reveal request', true);
    await companion.wait(`location.hash===${JSON.stringify('#companion/' + fixture.first)} && !!document.querySelector('.floating-entry')`);
    await waitUntil(async () => (await status()).visible && native('snapshot').visible, 'Detected foreground game did not show its entry');
    check('automatic discovery shows only the entry and preserves first manual reveal', (await status()).collapsed && (await main.call('session.status')).data.entries.find(entry=>entry.id===fixture.first).firstReveal);
    await main.call('window.hide');
    check('floating entry remains frameless when activated', !native('activate').caption);
    native('click-entry'); await companion.wait(`!!document.querySelector('.records-panel') && !document.querySelector('.floating-entry')`);
    check('native floating-entry click expands a frameless companion', !native('activate').caption);
    check('frameless companion native pixels can be captured', spawnSync(path.join(path.dirname(helper), 'overlay_tests.exe'), ['--capture', String(hostPid), path.join(output, 'companion-native-frameless.bmp')], { windowsHide: true, timeout: 7000 }).status === 0);
    check('clicking the floating entry opens the companion without opening the main window', native('snapshot').visible && !native('snapshot').mainVisible);
    await reveal(firstPidText, fixture.first);
    check('first reveal shows records and all three navigation destinations', await companion.evaluate(`document.querySelector('.companion-nav button[aria-current="page"]').textContent==='记录' && [...document.querySelectorAll('.companion-nav button')].some(b=>b.textContent==='AI')`));
    const first = native('move', dip(100), dip(90), dip(720), dip(530)); fixture.firstBounds = first.bounds;
    check('the companion client covers the whole native window without a Windows title bar', first.client.width === first.bounds.width && first.client.height === first.bounds.height);
    check('the companion header blank area remains a native drag region', native('hittest', Math.round(first.client.width / 2), Math.round(35 * first.dpi / 96)).hit === 2);
    check('frameless companion corners keep native resizing', native('hittest', 2, 2).hit === 13 && native('hittest', first.client.width - 2, first.client.height - 2).hit === 17);
    await companion.screenshot('companion-frameless.png');
    await companion.wait(`!!document.querySelector('.companion-shortcuts #companion-opacity')`);
    await companion.evaluate(`(()=>{const input=document.querySelector('#companion-opacity');Object.getOwnPropertyDescriptor(HTMLInputElement.prototype,'value').set.call(input,'75');input.dispatchEvent(new Event('input',{bubbles:true}))})()`);
    await companion.wait(`document.querySelector('.companion-opacity output').textContent.includes('75%')`);
    await waitUntil(async () => (await status()).opacity === 75, 'Inline opacity did not save automatically');
    check('opacity is adjusted in the footer and saved without an extra settings or save button', !await companion.evaluate(`!!document.querySelector('button[aria-label="窗口设置"]')`) && Math.abs(native('snapshot').alpha - 191) <= 1);
    check('opacity is left aligned and shortcut hints are right aligned', await companion.evaluate(`(()=>{const control=document.querySelector('.companion-opacity').getBoundingClientRect(),hint=document.querySelector('.companion-shortcuts small');return control.x<hint.getBoundingClientRect().x && getComputedStyle(hint).textAlign==='right'})()`));
    await companion.screenshot('companion-inline-opacity.png');
    const narrow = native('move', first.bounds.x, first.bounds.y, dip(400), dip(330));
    await companion.wait(`innerWidth===${Math.floor(narrow.client.width * 96 / narrow.dpi)}`);
    check('a narrow companion keeps both footer controls inside the window without overlapping', await companion.evaluate(`(()=>{const control=document.querySelector('.companion-opacity').getBoundingClientRect(),hint=document.querySelector('.companion-shortcuts small').getBoundingClientRect(),footer=document.querySelector('.companion-shortcuts').getBoundingClientRect();return control.right<=hint.left && footer.right<=innerWidth && footer.bottom<=innerHeight && document.documentElement.scrollWidth<=innerWidth})()`));
    await companion.screenshot('companion-inline-opacity-narrow.png');
    native('move', first.bounds.x, first.bounds.y, first.bounds.width, first.bounds.height);
    await companion.wait(`innerWidth===${Math.floor(first.client.width * 96 / first.dpi)}`);
    check('out-of-range opacity is rejected', !(await companion.call('window.opacity', { id: fixture.first, opacity: 29 })).ok);
    const database = new DatabaseSync(path.join(profile, 'library.sqlite3'));
    try {
      database.exec('BEGIN EXCLUSIVE');
      await companion.evaluate(`(()=>{const input=document.querySelector('#companion-opacity');Object.getOwnPropertyDescriptor(HTMLInputElement.prototype,'value').set.call(input,'50');input.dispatchEvent(new Event('input',{bubbles:true}))})()`);
      await companion.wait(`document.querySelector('#companion-opacity').value==='75' && !!document.querySelector('.toast') && document.querySelector('.companion-opacity').getAttribute('aria-busy')==='false'`);
      check('a real save failure restores the inline slider and reports the error', true);
    }
    finally { database.exec('ROLLBACK'); database.close(); }
    check('failed opacity saving restores the previous visible value', (await status()).opacity === 75 && Math.abs(native('snapshot').alpha - 191) <= 1);
    await companion.click('.companion-mode');
    await waitUntil(async () => !(await status()).interactive, 'Desktop companion mode did not engage');
    check('desktop companion mode keeps the window visible and enables actual click-through style', native('snapshot').visible && native('snapshot').transparent);
    const hotkey = run('--hotkey', fixture.mode);
    if (hotkey.status === 0) { await waitUntil(async () => (await status()).interactive, 'Mode hotkey did not return to interaction'); check('registered global mode shortcut is triggered by real SendInput', !native('snapshot').transparent); }
    else { skipped.push('physical mode shortcut injection was denied by Windows'); check('the actual game regains focus before tray recovery', focusGame() === 0); check('mode can recover through the tray action', native('tray', 103).visible); }
    await companion.wait(`!document.querySelector('.companion-shell').classList.contains('is-passive')`);
    await companion.click('.companion-nav button:nth-child(3)'); await companion.wait(`!!document.querySelector('.companion-ai')`);
    await main.call('window.show');
    check('leaving the game actually focuses the main window', native('focus-main').mainForeground);
    await waitUntil(async () => !(await status()).visible && !native('snapshot').visible, 'Switching out of the game did not hide the companion');
    check('switching to the library temporarily hides expanded content', !native('snapshot').visible);
    check('the fixture can return to the actual game without revealing again', focusGame() === 0);
    await waitUntil(async () => (await status()).visible && native('snapshot').visible, 'Returning to the game did not restore the companion');
    check('returning to the game restores the expanded AI page', !(await status()).collapsed && await companion.evaluate(`!!document.querySelector('.companion-ai')`));
    await companion.click('button[aria-label="最小化为悬浮图标"]'); await companion.wait(`!!document.querySelector('.floating-entry')`);
    check('collapsed entry stays opaque and interactive', native('snapshot').alpha === 255 && !native('snapshot').transparent);
    check('collapsed entry has no caption after activation or repaint', !native('activate').caption && native('snapshot').client.height === native('snapshot').bounds.height);
    check('frameless floating-entry native pixels can be captured', spawnSync(path.join(path.dirname(helper), 'overlay_tests.exe'), ['--capture', String(hostPid), path.join(output, 'floating-entry-native-frameless.bmp')], { windowsHide: true, timeout: 7000 }).status === 0);
    run('--hotkey', fixture.mode); await new Promise(resolve => setTimeout(resolve, 150));
    check('mode shortcut does not expand a collapsed companion', (await status()).collapsed);
    await main.call('window.show');
    check('leaving the collapsed game actually focuses the main window', native('focus-main').mainForeground);
    await waitUntil(async () => !(await status()).visible && !native('snapshot').visible, 'Switching out left the floating entry visible');
    check('switching out also hides the floating entry', !native('snapshot').visible);
    check('the game can regain foreground while collapsed', focusGame() === 0);
    await waitUntil(async () => (await status()).visible && native('snapshot').visible, 'Returning did not restore the floating entry');
    check('returning preserves the collapsed state', (await status()).collapsed);
    await companion.click('.floating-entry'); await companion.wait(`!document.querySelector('.floating-entry')`);
    check('expansion restores the same AI page in interaction mode', (await status()).interactive && await companion.evaluate(`!!document.querySelector('.companion-ai')`));
    native('tray', 105); await waitUntil(async () => !(await status()).visible, 'Tray hide failed');
    check('tray hide removes both companion and entry', !native('snapshot').visible);
    run('--hotkey', fixture.mode); await new Promise(resolve => setTimeout(resolve, 150));
    check('mode shortcut does not reveal a hidden companion', !native('snapshot').visible);
    await main.call('window.show');
    check('the main window is foreground before testing a desktop shortcut', native('focus-main').mainForeground);
    run('--hotkey', fixture.toggle); await new Promise(resolve => setTimeout(resolve, 150));
    check('the reveal shortcut outside a game never opens a desktop companion', !native('snapshot').visible);
    check('the game can regain foreground while manually hidden', focusGame() === 0);
    await new Promise(resolve => setTimeout(resolve, 150));
    check('returning to the game preserves manual hide', !native('snapshot').visible);
    if (run('--hotkey', fixture.toggle).status === 0) {
      await waitUntil(async () => (await status()).visible && !(await status()).collapsed, 'Reveal hotkey did not restore hidden content');
      check('registered reveal shortcut restores a hidden companion into interaction mode', (await status()).interactive);
      native('tray', 105); await waitUntil(async () => !(await status()).visible, 'Second tray hide failed');
    } else skipped.push('physical reveal shortcut injection was denied by Windows');
    native('tray', 104); await companion.wait(`!!document.querySelector('.floating-entry')`);
    check('tray can restore only the floating entry', native('snapshot').visible && (await status()).collapsed);
    native('tray', 103); await companion.wait(`!document.querySelector('.floating-entry')`);
    check('tray can restore the content window', native('snapshot').visible && (await status()).interactive);
    await reveal(secondPidText, fixture.second);
    await companion.wait(`document.querySelector('#companion-opacity').value==='100'`);
    check('changing entries restores their own opacity and rejects a late save for the old entry', !(await companion.call('window.opacity', { id: fixture.first, opacity: 30 })).ok && (await status()).opacity === 100);
    native('move', dip(180), dip(160), dip(610), dip(450)); check('second entry saves its own opacity', (await companion.call('window.opacity', { id: fixture.second, opacity: 40 })).ok);
    fixture.secondBounds = native('snapshot').bounds;
    check('switching back to the first game can use automatic foreground recognition', focusGame() === 0);
    await companion.wait(`location.hash===${JSON.stringify('#companion/' + fixture.first)} && !!document.querySelector('.companion-ai') && !document.querySelector('.floating-entry')`);
    check('switching between running games restores the first game expanded state and page', !(await status()).collapsed);
    await reveal(firstPidText, fixture.first);
    check('switching entries restores the first size and opacity', native('snapshot').bounds.width === fixture.firstBounds.width && (await status()).opacity === 75);
    const repaired = native('move', 50000, -50000, dip(720), dip(530));
    check('an offscreen native window is brought fully inside a work area', inside(repaired));
    fixture.firstBounds = repaired.bounds;
    await companion.screenshot('companion-records.png');
    await writeFile(fixtureFile, JSON.stringify(fixture));
  } else {
    const settings = (await main.call('settings.get')).data;
    check('both changed shortcuts restore on restart and register with Windows', settings.toggleShortcut === fixture.toggle && settings.modeShortcut === fixture.mode && settings.toggleAvailable && settings.modeAvailable && run('--probe', fixture.toggle).status === 1 && run('--probe', fixture.mode).status === 1);
    for (const [pid, id, bounds, opacity] of [[firstPidText, fixture.first, fixture.firstBounds, 75], [secondPidText, fixture.second, fixture.secondBounds, 40]]) {
      await reveal(pid, id); const window = native('snapshot');
      check('entry window size and opacity survive restart: ' + id, window.bounds.width === bounds.width && window.bounds.height === bounds.height && (await status()).opacity === opacity && inside(window));
      check('restart resets the first page to records: ' + id, await companion.evaluate(`document.querySelector('.companion-nav button[aria-current="page"]').textContent==='记录'`));
    }
  }
  check('real CEF documents have no runtime exceptions', clients.every(client => client.exceptions.length === 0));
  await writeFile(path.join(output, phase + '.json'), JSON.stringify({ checks, skipped, count: checks.length, failed: 0 }, null, 2));
  await main.call('app.quit'); console.log(JSON.stringify({ phase, passed: checks.length, skipped: skipped.length }));
} catch (error) {
  const diagnostics = {};
  try { diagnostics.overlay = await status(); diagnostics.window = native('snapshot'); diagnostics.dom = await companion.evaluate(`({hash:location.hash,active:document.activeElement?.tagName,mode:document.querySelector('.companion-mode')?.getAttribute('aria-pressed')})`); } catch {}
  await writeFile(path.join(output, phase + '-failure.json'), JSON.stringify({ checks, skipped, diagnostics, error: error.stack }, null, 2));
  throw error;
} finally {
  if (occupied && occupied.exitCode === null) occupied.stdin.end('\n');
  for (const client of clients) { for (const task of client.pending.values()) clearTimeout(task.timer); client.socket.close(); }
}
