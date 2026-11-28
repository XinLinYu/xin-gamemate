// Real CEF + real owned fixture processes. No overlay is loaded by these checks.
import assert from 'node:assert/strict';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { DatabaseSync } from 'node:sqlite';
import { createServer } from 'node:http';
import { randomUUID } from 'node:crypto';
import { spawn, spawnSync } from 'node:child_process';
import path from 'node:path';

const [phase, profile, output, portText, hostPidText, firstPidText, secondPidText, firstProgram, secondProgram, fallbackProgram] = process.argv.slice(2);
const guides = process.argv.includes('--guides');
if (!['prepare', 'save', 'restore'].includes(phase) || !profile || !output) throw new Error('Invalid session verification arguments');
await mkdir(output, { recursive: true });
const fixtureFile = path.join(output, 'fixture.json');
if (phase === 'prepare') {
  await mkdir(profile, { recursive: true });
  const database = new DatabaseSync(path.join(profile, 'library.sqlite3'));
  const entries = [firstProgram, secondProgram, fallbackProgram].map((program, index) => ({ id: randomUUID(), name: index < 2 ? '同名测试游戏' : '本机入口验证', launch: path.resolve(program) }));
  try {
    database.exec("CREATE TABLE games(id TEXT PRIMARY KEY,name TEXT NOT NULL,source TEXT NOT NULL,launch TEXT NOT NULL,identity TEXT NOT NULL UNIQUE,cover TEXT NOT NULL DEFAULT ''); CREATE TABLE preferences(key TEXT PRIMARY KEY,value TEXT NOT NULL);");
    const insert = database.prepare("INSERT INTO games(id,name,source,launch,identity,cover) VALUES(?,?,'manual',?,?,'')");
    for (const entry of entries) insert.run(entry.id, entry.name, entry.launch, 'manual:' + entry.launch.toLowerCase());
  } finally { database.close(); }
  await writeFile(fixtureFile, JSON.stringify({ first: entries[0].id, second: entries[1].id, fallback: entries[2].id }, null, 2));
  console.log('Prepared isolated session fixture');
  process.exit(0);
}
const fixture = JSON.parse(await readFile(fixtureFile, 'utf8'));
const port = Number(portText), hostPid = Number(hostPidText), firstPid = Number(firstPidText), secondPid = Number(secondPidText);
const checks = [], skipped = [], clients = [], extraGames = [];
const check = (name, condition) => { assert.ok(condition, name); checks.push(name); };
const pages = async () => (await fetch(`http://127.0.0.1:${port}/json/list`, { signal: AbortSignal.timeout(1000) })).json();
async function waitUntil(operation, message, attempts = 100) {
  for (let attempt = 0; attempt < attempts; attempt++) {
    try { if (await operation()) return; } catch { /* A real navigation may replace the V8 context. */ }
    await new Promise(resolve => setTimeout(resolve, 100));
  }
  throw new Error(message);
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
  send(method, params = {}) {
    return new Promise((resolve, reject) => {
      const id = ++this.next;
      const timer = setTimeout(() => { this.pending.delete(id); reject(new Error('Session check timed out: ' + method)); }, 7000);
      this.pending.set(id, { timer, resolve, reject }); this.socket.send(JSON.stringify({ id, method, params }));
    });
  }
  async evaluate(expression) {
    const result = await this.send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (result.exceptionDetails) throw new Error(result.exceptionDetails.text);
    return result.result.value;
  }
  call(method, params) {
    const request = JSON.stringify({ version: 1, method, ...(params ? { params } : {}) });
    return this.evaluate(`new Promise(resolve => window.gamemateQuery({request:${JSON.stringify(request)},persistent:false,onSuccess:r=>resolve({ok:true,data:JSON.parse(r)}),onFailure:(code,message)=>resolve({ok:false,code,message})}))`);
  }
  async wait(expression) { await waitUntil(() => this.evaluate(expression), 'Missing expected session UI state'); }
  async click(selector) {
    await this.evaluate(`(() => { const element = document.querySelector(${JSON.stringify(selector)}); if (!element) throw Error('Missing session control'); element.scrollIntoView({block:'center',inline:'nearest'}); })()`);
    await this.evaluate('new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)))');
    const point = await this.evaluate(`(() => { const element = document.querySelector(${JSON.stringify(selector)}); if (!element) throw Error('Missing session control'); const rect = element.getBoundingClientRect(); if (!rect.width || !rect.height || element.matches(':disabled')) throw Error('Session control is not actionable'); return {x:rect.x+rect.width/2,y:rect.y+rect.height/2}; })()`);
    for (const type of ['mousePressed', 'mouseReleased']) await this.send('Input.dispatchMouseEvent', { type, ...point, button: 'left', clickCount: 1 });
  }
  async screenshot(name) { await writeFile(path.join(output, name), Buffer.from((await this.send('Page.captureScreenshot', { format: 'png' })).data, 'base64')); }
  close() { for (const task of this.pending.values()) clearTimeout(task.timer); this.socket.close(); }
}
async function connect(target) {
  const socket = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((resolve, reject) => { socket.addEventListener('open', resolve, { once: true }); socket.addEventListener('error', reject, { once: true }); });
  const client = new Client(socket); clients.push(client); await client.send('Runtime.enable'); await client.send('Page.enable'); return client;
}
let main, companion;
async function companionClient() {
  if (companion) return companion;
  let target;
  await waitUntil(async () => { target = (await pages()).find(item => /#(companion|association)\//.test(item.url) || item.url.endsWith('#entry')); return !!target; }, 'Companion did not open');
  companion = await connect(target); return companion;
}
function reveal(pid, foreground = false) {
  const result = spawnSync(firstProgram, [foreground ? '--foreground-reveal' : '--reveal', String(hostPid), String(pid)], { windowsHide: true, timeout: 7000, stdio: 'ignore' });
  if (result.error) throw result.error;
  return result.status;
}
async function revealEntry(pid, id) {
  check('targeted real process window is accepted by the bounded session test entry', reveal(pid) === 0);
  const client = await companionClient();
  await client.wait(`location.hash === ${JSON.stringify('#companion/' + id)} && !!document.querySelector('.companion-nav')`);
  return client;
}
async function pageIs(page) { await companion.wait(`document.querySelector('.companion-nav button[aria-current="page"]')?.textContent === ${JSON.stringify(page === 'records' ? '记录' : '搜索')}`); }
async function candidate() {
  const token = (await companion.call('session.status')).data.associationToken;
  await companion.wait(`document.querySelector('.association-shell')?.dataset.token===${JSON.stringify(token)}`);
  await companion.wait(`document.querySelector('.association-modal')?.open && document.querySelector('.association-modal')?.dataset.closing !== 'true' && !!document.querySelector('.association-modal .launch-entry')?.getBoundingClientRect().width`);
  const native = spawnSync(path.join(path.dirname(firstProgram), 'companion_tests.exe'), ['--window', String(hostPid), 'activate'], { windowsHide: true, encoding: 'utf8', timeout: 7000 });
  check('association and main windows remain without a Windows title bar after non-client redraw', native.status === 0 && !JSON.parse(native.stdout).caption && !JSON.parse(native.stdout).mainCaption);
  return token;
}
async function chooseEntry(id) {
  await companion.evaluate(`(() => { const select = document.querySelector('#association-game'); select.value = ${JSON.stringify(id)}; select.dispatchEvent(new Event('change',{bubbles:true})); })()`);
  await companion.wait(`document.querySelector('.association-entry')?.textContent.includes('GameMateSessionGameOther.exe')`);
  await companion.click('.association-confirm input');
}

async function verifyGuides() {
  const httpPort = port + 100, origin = `http://127.0.0.1:${httpPort}`;
  const titles = { '/login': '网站会话夹具', '/first': '古城入口攻略', '/second': '遗迹机关攻略', '/other': '另一份安装的攻略' };
  const server = createServer((request, response) => {
    const route = new URL(request.url, origin).pathname;
    if (route === '/login') response.setHeader('Set-Cookie', 'guideFixture=shared; Path=/; Max-Age=3600; SameSite=Lax');
    response.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8' });
    response.end(`<!doctype html><meta charset="utf-8"><title>${titles[route] ?? '跨站攻略'}</title><h1>${titles[route] ?? '跨站攻略'}</h1><p><a id="guide-link" href="/first">进入攻略</a></p><p><a id="cross-link" href="http://localhost:${httpPort}/cross">跨站阅读</a></p>`);
  });
  await new Promise((resolve, reject) => { server.once('error', reject); server.listen(httpPort, '127.0.0.1', resolve); });
  const db = new DatabaseSync(path.join(profile, 'library.sqlite3'));
  const guideRow = id => db.prepare("SELECT value FROM entry_data WHERE game_id=? AND key='browser.guide-session'").get(id);
  const status = async () => {
    const result = await companion.call('browser.status');
    assert.ok(result.ok, result.message); return result.data;
  };
  const browserTargets = async () => (await pages()).filter(item => item.type === 'page' && !item.url.startsWith('https://app.xin-gamemate.invalid/'));
  const findPage = async (url) => {
    let target;
    await waitUntil(async () => { target = (await browserTargets()).find(item => item.url === url); return !!target; }, 'Missing CEF guide page: ' + url);
    return connect(target);
  };
  const searchPage = async () => {
    // The explicit-window route is allowed without granting Windows focus.
    await companion.evaluate(`document.querySelector('.companion-nav button:nth-child(2)').click()`);
    await pageIs('search');
    await companion.wait(`!document.querySelector('.companion-search button[type="submit"]').disabled`);
  };
  const add = async (route, keyword) => {
    const before = new Set((await browserTargets()).map(item => item.id));
    await companion.evaluate(`(() => { const input=document.querySelector('.companion-search input'); Object.getOwnPropertyDescriptor(HTMLInputElement.prototype,'value').set.call(input,${JSON.stringify(keyword)}); input.dispatchEvent(new Event('input',{bubbles:true})); })()`);
    await companion.evaluate(`document.querySelector('.companion-search').requestSubmit()`);
    let target;
    await waitUntil(async () => { target = (await browserTargets()).find(item => !before.has(item.id) && item.url.startsWith('https://www.baidu.com/')); return !!target; }, 'Search did not create an independent CEF browser');
    check('search submits the selected entry name and keyword', new URL(target.url).searchParams.get('wd') === '同名测试游戏 ' + keyword);
    const client = await connect(target);
    await client.send('Page.navigate', { url: origin + route });
    await client.wait(`document.title===${JSON.stringify(titles[route])}`);
    return client;
  };
  const select = async index => {
    const selector = `.guide-tab:nth-child(${index + 1}) .guide-tab-label`;
    await companion.click(selector);
    await companion.wait(`!!document.querySelector(${JSON.stringify(selector + '[aria-current="page"]')})`);
  };
  const readCookie = client => client.evaluate(`document.cookie.includes('guideFixture=shared')`);

  try {
    await revealEntry(firstPid, fixture.first); await pageIs('records');
    check('first reveal starts at records without creating restored web pages', (await browserTargets()).length === 0);
    await searchPage();
    if (phase === 'save') {
      check('a new game has no guide tabs', (await status()).tabs.length === 0);
      const first = await add('/login', '古城');
      await first.click('#guide-link');
      await first.wait(`location.pathname==='/first' && document.title===${JSON.stringify(titles['/first'])}`);
      check('ordinary links navigate within the existing tab', (await status()).tabs.length === 1);
      await first.click('#cross-link');
      await first.wait(`location.hostname==='localhost'`);
      await companion.wait(`!document.querySelector('[aria-label="网页后退"]').disabled`);
      await companion.click('[aria-label="网页后退"]');
      await first.wait(`location.href===${JSON.stringify(origin + '/first')}`);
      check('ordinary cross-site links stay internal and back returns to the guide', (await status()).tabs.length === 1);
      await first.evaluate('window.__guideDraft = 42');
      const second = await add('/second', '机关');
      await companion.wait(`document.querySelectorAll('.guide-tab-label').length===2`);
      check('two searches retain two independent browser instances', (await browserTargets()).length === 2 && (await status()).tabs.length === 2);
      await select(0);
      check('switching back keeps the loaded page and its own document state', await first.evaluate('window.__guideDraft===42') && await second.evaluate(`location.pathname==='/second'`));
      await companion.screenshot('guide-tabs.png');

      db.exec('BEGIN IMMEDIATE');
      try {
        await select(1);
        check('a write failure leaves both tabs open and shows retry', !!(await status()).storageError && (await status()).tabs.length === 2);
      } finally { db.exec('ROLLBACK'); }
      await companion.click('.browser-storage-error button');
      await waitUntil(async () => !(await status()).storageError, 'guide save retry did not recover');
      check('retry saves the selection after the lock is released', JSON.parse(guideRow(fixture.first).value).selected === 1);
      await select(0);

      await revealEntry(secondPid, fixture.second); await pageIs('records'); await searchPage();
      check('a different installation with the same name starts with its own tabs', (await status()).tabs.length === 0);
      const other = await add('/other', '另一份');
      check('both game entries use the same site cookie', await readCookie(other));
      const stale = await companion.call('browser.open', { entryId: fixture.first, source: 'bing', query: 'stale' });
      check('an old entry command cannot mutate the new entry', !stale.ok && (await status()).tabs.length === 1);
      const raw = await companion.call('data.read', { id: fixture.first, key: 'browser.guide-session' });
      check('generic bridge cannot read raw saved guide URLs', !raw.ok && raw.code === 400);
      await revealEntry(firstPid, fixture.first); await pageIs('search');
      await findPage(origin + '/first');
      check('returning to the first entry restores its original selection', (await status()).tabs.map(tab => tab.title).join('|') === [titles['/first'], titles['/second']].join('|') && (await status()).selected === (await status()).tabs[0].id);
    } else {
      const restored = await findPage(origin + '/first');
      const state = await status();
      check('host restart restores tab order and selection', state.tabs.map(tab => tab.title).join('|') === [titles['/first'], titles['/second']].join('|') && state.selected === state.tabs[0].id);
      check('website state survived a full host restart', await readCookie(restored));
      await select(1);
      await findPage(origin + '/second');
      check('inactive restored tabs load when selected', (await status()).selected === state.tabs[1].id);
      check('removing an entry with live tabs succeeds', (await main.call('library.remove', { id: fixture.first })).ok);
      await waitUntil(async () => (await browserTargets()).length === 0, 'deleted game left a live web page');
      check('deletion removes only the selected entry guide session by cascade', !guideRow(fixture.first) && !!guideRow(fixture.second));
      await revealEntry(secondPid, fixture.second); await pageIs('records'); await searchPage();
      const other = await findPage(origin + '/other');
      check('the other game keeps its guide and login after deletion', (await status()).tabs.length === 1 && await readCookie(other));
      check('search source dropdown exposes Xiaoheihe on a single line', await companion.evaluate(`(() => {
        const s = document.querySelector('.companion-search select');
        const opt = [...s.options].find(o => o.value === 'xiaoheihe');
        if (!opt || opt.textContent !== '小黑盒') return false;
        Object.getOwnPropertyDescriptor(HTMLSelectElement.prototype, 'value').set.call(s, 'xiaoheihe');
        s.dispatchEvent(new Event('change', { bubbles: true }));
        const r = s.getBoundingClientRect();
        return s.value === 'xiaoheihe' && r.height <= 32 && s.scrollHeight <= s.clientHeight + 1;
      })()`));
      const beforeXhh = new Set((await browserTargets()).map(item => item.id));
      await companion.evaluate(`(() => {
        const input = document.querySelector('.companion-search input');
        Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, 'value').set.call(input, '黑盒攻略');
        input.dispatchEvent(new Event('input', { bubbles: true }));
      })()`);
      await companion.evaluate(`document.querySelector('.companion-search').requestSubmit()`);
      let xhhTarget;
      await waitUntil(async () => {
        xhhTarget = (await browserTargets()).find(item => !beforeXhh.has(item.id) && item.url.startsWith('https://www.xiaoheihe.cn/app/search/list'));
        return !!xhhTarget;
      }, 'Xiaoheihe search did not open its official search page in CEF');
      check('Xiaoheihe search opens official search URL with game name and keyword in a new tab',
        new URL(xhhTarget.url).searchParams.get('q') === '同名测试游戏 黑盒攻略' && (await status()).tabs.length === 2);
      await companion.screenshot('xiaoheihe-search.png');
    }
    check('guide sessions preserve foreign-key integrity', db.prepare('PRAGMA foreign_key_check').all().length === 0);
    check('web addresses are not written to diagnostics', !(await readFile(path.join(profile, 'logs/host.log'), 'utf8')).includes(origin));
  } finally {
    db.close();
    server.closeAllConnections();
    await new Promise(resolve => server.close(resolve));
  }
}

try {
  let target;
  await waitUntil(async () => { target = (await pages()).find(item => item.url === 'https://app.xin-gamemate.invalid/index.html'); return !!target; }, 'Host did not start');
  main = await connect(target);
  await main.wait(`document.querySelector('.app-shell')?.dataset.hostState === 'ready'`);
  await main.call('window.show');
  await waitUntil(async () => {
    const state = (await main.call('session.status')).data;
    return state.entries.some(entry => entry.id === (phase === 'save' ? fixture.first : fixture.second) && entry.status === 'running');
  }, 'Existing game processes were not recognized');
  await companionClient();
  check('background discovery never expands a companion', (await companion.call('overlay.status')).data.collapsed);
  check('public status does not expose process handles or executable paths', !(JSON.stringify((await main.call('session.status')).data).includes(firstProgram)));
  if (guides) {
    await verifyGuides();
  } else if (phase === 'save') {
    const initial = (await main.call('session.status')).data;
    check('same-name installations are independently running', [fixture.first, fixture.second].every(id => initial.entries.some(entry => entry.id === id && entry.status === 'running')));
    check('records for both entries save independently', (await main.call('data.write', { id: fixture.first, key: 'records', value: 'A original records' })).ok && (await main.call('data.write', { id: fixture.second, key: 'records', value: 'B original records' })).ok);
    await main.screenshot('library-running.png');
    const foreground = reveal(firstPid, true);
    if (foreground === 3) { skipped.push('Windows did not grant the fixture foreground focus; explicit-window route is tested separately.'); await revealEntry(firstPid, fixture.first); }
    else { check('real foreground is captured before creating the companion', foreground === 0); await companionClient(); await companion.wait(`location.hash === ${JSON.stringify('#companion/' + fixture.first)} && !!document.querySelector('.companion-nav')`); }
    await pageIs('records');
    check('first reveal selects the foreground installation', (await companion.call('session.current')).data.id === fixture.first);
    await revealEntry(secondPid, fixture.second); await pageIs('records');
    check('switching the foreground installation selects its own entry', (await companion.call('session.current')).data.id === fixture.second);
    await revealEntry(firstPid, fixture.first);
    await companion.wait(`!document.querySelector('button[aria-label="纠正游戏识别"]').disabled`);
    await companion.click('button[aria-label="纠正游戏识别"]');
    const token = await candidate();
    check('association displays the captured program path', await companion.evaluate(`document.querySelector('.association-modal .launch-entry').textContent.endsWith('GameMateSessionGame.exe')`));
    await chooseEntry(fixture.second);
    check('association footer remains visible in the native companion viewport', await companion.evaluate(`(() => { const rect = document.querySelector('.association-modal .modal-footer').getBoundingClientRect(); return rect.bottom <= innerHeight && rect.top >= 0; })()`));
    await companion.screenshot('correct-match.png');
    await companion.click('.association-modal .primary-button');
    await companion.wait(`location.hash === ${JSON.stringify('#companion/' + fixture.second)} && !!document.querySelector('.companion-nav')`);
    await companion.wait(`!document.querySelector('.association-modal')`);
    check('manual correction changes the current entry through the normal UI', (await companion.call('session.current')).data.id === fixture.second);
    check('correction preserves each original record', (await main.call('data.read', { id: fixture.first, key: 'records' })).data.value === 'A original records' && (await main.call('data.read', { id: fixture.second, key: 'records' })).data.value === 'B original records');
    check('consumed association token cannot be reused', !(await companion.call('session.bind', { token, id: fixture.first })).ok);
    for (const [name, method, params] of [
      ['arbitrary executable', 'session.bind', { token, id: fixture.first, executable: firstProgram }],
      ['arbitrary HWND', 'session.candidate', { token, hwnd: 123 }],
      ['reserved match namespace', 'data.write', { id: fixture.first, key: 'recognition.injected', value: firstProgram }],
      ['invalid page', 'session.page', { id: fixture.second, page: 'execute' }],
    ]) { const result = await companion.call(method, params); check('bridge rejects ' + name, !result.ok && result.code === 400); }
    check('main window cannot initiate companion association', !(await main.call('session.correct')).ok);
    await companion.click('.companion-nav button:nth-child(2)'); await pageIs('search');
    await companion.evaluate('window.__module05PageMarker = 1');
    await companion.click('button[aria-label="最小化为悬浮图标"]');
    await companion.wait(`!!document.querySelector('.floating-entry')`);
    await revealEntry(firstPid, fixture.second); await pageIs('search');
    check('same-session reveal preserves the existing renderer and last page', await companion.evaluate('window.__module05PageMarker === 1'));
    check('temporary library opening is accepted', (await main.call('library.open', { id: fixture.fallback })).ok);
    check('library launch does not replace the running game companion', (await companion.call('session.current')).data.id === fixture.second);
    await revealEntry(firstPid, fixture.second); await pageIs('search');
    check('temporary viewing does not overwrite the saved installation match', (await companion.call('session.current')).data.id === fixture.second);
  } else {
    await revealEntry(firstPid, fixture.second); await pageIs('records');
    check('software restart restores correction but resets first page to records', (await companion.call('session.current')).data.id === fixture.second);
    check('both entry records survive the full host restart', (await main.call('data.read', { id: fixture.first, key: 'records' })).data.value === 'A original records' && (await main.call('data.read', { id: fixture.second, key: 'records' })).data.value === 'B original records');
    await companion.wait(`!document.querySelector('button[aria-label="纠正游戏识别"]').disabled`);
    await companion.click('button[aria-label="纠正游戏识别"]'); const canceled = await candidate();
    const before = (await main.call('library.list')).data.map(entry => entry.id);
    check('native close request cancels an association instead of collapsing an empty canvas', (await companion.call('window.close')).ok);
    await companion.wait(`location.hash === ${JSON.stringify('#companion/' + fixture.second)} && !!document.querySelector('.companion-nav')`);
    check('canceling association preserves the entry set', JSON.stringify((await main.call('library.list')).data.map(entry => entry.id)) === JSON.stringify(before));
    check('canceled association token cannot write later', !(await companion.call('session.bind', { token: canceled, id: fixture.first })).ok);
    await companion.wait(`!document.querySelector('button[aria-label="纠正游戏识别"]').disabled`);
    await companion.click('button[aria-label="纠正游戏识别"]'); const removed = await candidate();
    check('removing a pending target entry succeeds', (await main.call('library.remove', { id: fixture.second })).ok);
    check('deletion invalidates the old confirmation', !(await companion.call('session.bind', { token: removed, id: fixture.second })).ok);
    check('expired confirmation can still be closed natively', (await companion.call('window.close')).ok);
    await waitUntil(async () => !(await companion.call('app.info')).data.windowVisible, 'Expired association close did not hide the window');
    const database = new DatabaseSync(path.join(profile, 'library.sqlite3'), { readOnly: true });
    try { check('removal deletes the saved process match by cascade', database.prepare("SELECT count(*) AS n FROM entry_data WHERE key GLOB 'recognition.*'").get().n === 0); } finally { database.close(); }
    check('explicit reveal of an unimported process is routed without creating a game entry', reveal(secondPid) === 0);
    await companion.wait(`!document.querySelector('.association-modal')`);
    check('unimported process leaves no confirmation token or activated companion', !(await companion.call('session.status')).data.associationToken && !(await companion.call('app.info')).data.windowVisible);
    const blocked = await companion.call('session.addCurrent', { token: removed, name: 'late addition' });
    check('the retired current-game import method is rejected at the bridge boundary', !blocked.ok && blocked.code === 400);
    check('unimported reveal and retired method leave entries unchanged', (await main.call('library.list')).data.length === before.length - 1);
    // Seed the normal library import outcome for the session checks. The main
    // import UI and PrepareManual/Import are exercised by their own suites.
    const addedId = randomUUID(), imported = new DatabaseSync(path.join(profile, 'library.sqlite3'));
    try { imported.prepare("INSERT INTO games(id,name,source,launch,identity,cover) VALUES(?,'重新导入的游戏','manual',?,?,'')").run(addedId, path.resolve(secondProgram), 'manual:' + path.resolve(secondProgram).toLowerCase()); } finally { imported.close(); }
    await revealEntry(secondPid, addedId); await pageIs('records');
    check('a newly imported stable entry becomes available to the companion', (await companion.call('session.current')).data.id === addedId && (await main.call('library.list')).data.some(entry => entry.id === addedId));
    check('fresh entry has no deleted records', (await main.call('data.read', { id: addedId, key: 'records' })).data.value === null);
    check('other entry records survive removal and re-addition', (await main.call('data.read', { id: fixture.first, key: 'records' })).data.value === 'A original records');
    await companion.click('.companion-nav button:nth-child(2)'); await pageIs('search');
    await companion.evaluate('window.__sameEntryRestartMarker = 1');
    check('manual hide is recorded for the current game before it exits', (await companion.call('window.hide')).ok);
    await waitUntil(async () => (await main.call('session.status')).data.entries.some(entry => entry.id === addedId && entry.status === 'running'), 'Confirmed current game did not become running');
    process.kill(secondPid);
    await waitUntil(async () => (await main.call('session.status')).data.entries.some(entry => entry.id === addedId && entry.status === 'exited'), 'Exited process was not observed');
    await waitUntil(async () => (await main.call('session.status')).data.currentId !== addedId || !(await companion.call('app.info')).data.windowVisible, 'Exited current game left its own companion visible');
    const afterExit = (await main.call('session.status')).data;
    check('an exited game is hidden or replaced by the remaining foreground game', !(await companion.call('app.info')).data.windowVisible || (afterExit.currentId !== addedId && afterExit.entries.some(entry=>entry.id===afterExit.currentId && entry.status==='running')));
    check('main window can remain hidden during gameplay', (await main.call('window.hide')).ok);
    process.kill(firstPid);
    await waitUntil(async () => !(await main.call('session.status')).data.entries.some(entry=>entry.status==='running') && !(await companion.call('app.info')).data.windowVisible, 'Last game exit left a companion visible');
    await companion.wait(`!!document.querySelector('.floating-entry')`);
    check('confirmed last game exit leaves no desktop entry', !(await companion.call('app.info')).data.windowVisible && await companion.evaluate(`document.querySelector('.companion-shell').classList.contains('is-collapsed')`));
    check('last game exit never reopens the main window', !(await main.call('app.info')).data.windowVisible);
    const extra = spawn(secondProgram, [], { windowsHide: true, stdio: 'ignore' }); extraGames.push(extra);
    await new Promise((resolve, reject) => { extra.once('spawn', resolve); extra.once('error', reject); });
    await waitUntil(async () => (await main.call('session.status')).data.entries.some(entry => entry.id === addedId && entry.status === 'running'), 'Restarted game was not discovered');
    check('background restart keeps a manually hidden companion hidden', !(await companion.call('app.info')).data.windowVisible);
    const focus = spawnSync(firstProgram, ['--focus', String(hostPid), String(extra.pid)], { windowsHide: true, timeout: 7000 });
    if (focus.status === 3) {
      await writeFile(path.join(output, 'focus-required.json'), JSON.stringify({ pid: extra.pid }));
      console.log('Waiting for the restarted session fixture to receive foreground focus; the check will not be skipped.');
      await waitUntil(() => spawnSync(firstProgram, ['--foreground-state', String(hostPid), String(extra.pid)], { windowsHide: true, timeout: 7000 }).status === 0, 'Focus the explicit restarted session fixture to verify foreground restore', 1200);
    } else check('the restarted fixture foreground request succeeds', focus.status === 0);
    check('the restarted fixture can become foreground without revealing', spawnSync(firstProgram, ['--foreground-state', String(hostPid), String(extra.pid)], { windowsHide: true, timeout: 7000 }).status === 0);
    await new Promise(resolve => setTimeout(resolve, 900));
    check('automatic foreground recognition also preserves manual hide after restart', !(await companion.call('app.info')).data.windowVisible);
    await revealEntry(extra.pid, addedId); await pageIs('records');
    check('a new play session restores the restarted game records after foreground changes', (await companion.call('session.current')).data.id === addedId);
    check('manual hide after reveal succeeds', (await companion.call('window.hide')).ok);
    extra.kill();
    await waitUntil(async () => (await main.call('session.status')).data.entries.some(entry => entry.id === addedId && entry.status === 'exited'), 'Restarted fixture exit was not observed');
    check('exit preserves the manually hidden entry choice', !(await companion.call('app.info')).data.windowVisible);
  }
  check('session interactions leave no uncaught JavaScript errors', clients.every(client => client.exceptions.length === 0));
  const scope = guides ? 'Real CEF and SQLite with two self-built game windows and local HTTP pages; website login is represented by a fixture cookie.' : 'Real CEF, SQLite and self-built process windows; no real game or overlay rendering validation.';
  await writeFile(path.join(output, phase + '.json'), JSON.stringify({ verifiedAt: new Date().toISOString(), checks, skipped, scope }, null, 2));
  console.log(`${checks.length} real CEF ${guides ? 'guide' : 'session'} checks passed (${phase}); ${skipped.length} foreground checks skipped`);
} catch (error) {
  await writeFile(path.join(output, phase + '-failure.json'), JSON.stringify({ error: error.message, checks, skipped, exceptions: clients.flatMap(client => client.exceptions) }, null, 2));
  try { await (companion ?? main)?.screenshot(phase + '-failure.png'); } catch { /* Preserve the original failure. */ }
  throw error;
} finally {
  for (const child of extraGames) if (child.exitCode === null && child.signalCode === null) child.kill();
  if (main?.socket.readyState === WebSocket.OPEN) { try { await main.call('app.quit'); } catch { /* Launcher verifies final process state. */ } }
  for (const client of clients) client.close();
}
