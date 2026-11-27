// Real CEF UI, native bridge and SQLite; always launched with an isolated profile.
import assert from 'node:assert/strict';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { DatabaseSync } from 'node:sqlite';
import { randomUUID } from 'node:crypto';
import { spawnSync } from 'node:child_process';
import path from 'node:path';

const [phase, profile, output, portText, hostPid, firstPid, secondPid, firstProgram, secondProgram] = process.argv.slice(2);
await mkdir(output, { recursive: true });
const fixtureFile = path.join(output, 'fixture.json');
if (phase === 'prepare') {
  await mkdir(profile, { recursive: true });
  const fixture = { first: randomUUID(), second: randomUUID() };
  const db = new DatabaseSync(path.join(profile, 'library.sqlite3'));
  try {
    db.exec("CREATE TABLE games(id TEXT PRIMARY KEY,name TEXT NOT NULL,source TEXT NOT NULL,launch TEXT NOT NULL,identity TEXT NOT NULL UNIQUE,cover TEXT NOT NULL DEFAULT ''); CREATE TABLE preferences(key TEXT PRIMARY KEY,value TEXT NOT NULL); CREATE TABLE entry_data(game_id TEXT NOT NULL REFERENCES games(id) ON DELETE CASCADE,key TEXT NOT NULL,value TEXT NOT NULL,PRIMARY KEY(game_id,key)); CREATE TABLE credentials(id TEXT PRIMARY KEY,protected BLOB NOT NULL); PRAGMA user_version=1;");
    const insert = db.prepare("INSERT INTO games VALUES(?,?,'manual',?,?,'')");
    for (const [id, program] of [[fixture.first, firstProgram], [fixture.second, secondProgram]]) insert.run(id, '同名游戏记录', path.resolve(program), 'manual:' + path.resolve(program).toLowerCase());
    db.prepare('INSERT INTO entry_data VALUES(?,?,?)').run(fixture.first, 'legacy-note', '保留旧资料');
  } finally { db.close(); }
  await writeFile(fixtureFile, JSON.stringify(fixture)); process.exit(0);
}
assert.ok(['save', 'restore-delete', 'final'].includes(phase));
const fixture = JSON.parse(await readFile(fixtureFile, 'utf8'));
const checks = [], clients = [];
const check = (name, value) => { assert.ok(value, name); checks.push(name); };
const pause = ms => new Promise(resolve => setTimeout(resolve, ms));
async function until(operation, name) {
  for (let i = 0; i < 100; i++) { if (await operation()) return; await pause(100); }
  throw new Error('Timed out: ' + name);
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
  send(method, params = {}) { return new Promise((resolve, reject) => { const id = ++this.next; const timer = setTimeout(() => { this.pending.delete(id); reject(new Error(method + ' timed out')); }, 12000); this.pending.set(id, { resolve, reject, timer }); this.socket.send(JSON.stringify({ id, method, params })); }); }
  async evaluate(expression) { const result = await this.send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true }); if (result.exceptionDetails) throw new Error(result.exceptionDetails.exception?.description ?? result.exceptionDetails.text); return result.result.value; }
  call(method, params) { const request = JSON.stringify({ version: 1, method, ...(params ? { params } : {}) }); return this.evaluate(`new Promise(resolve=>window.gamemateQuery({request:${JSON.stringify(request)},persistent:false,onSuccess:r=>resolve({ok:true,data:JSON.parse(r)}),onFailure:(code,message)=>resolve({ok:false,code,message})}))`); }
  wait(expression) { return until(() => this.evaluate(expression), expression); }
  async click(selector) {
    const point = await this.evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)throw new Error('Missing selector');e.scrollIntoView({block:'center'});const r=e.getBoundingClientRect();return {x:r.x+r.width/2,y:r.y+r.height/2}})()`);
    for (const type of ['mousePressed', 'mouseReleased']) await this.send('Input.dispatchMouseEvent', { type, ...point, button: 'left', clickCount: 1 });
  }
  async fill(selector, text) {
    await this.click(selector);
    for (const type of ['keyDown', 'keyUp']) await this.send('Input.dispatchKeyEvent', { type, key: 'a', code: 'KeyA', modifiers: 2, windowsVirtualKeyCode: 65 });
    await this.send('Input.insertText', { text });
  }
  async compose(selector, text) {
    await this.click(selector);
    for (const type of ['keyDown', 'keyUp']) await this.send('Input.dispatchKeyEvent', { type, key: 'a', code: 'KeyA', modifiers: 2, windowsVirtualKeyCode: 65 });
    await this.send('Input.imeSetComposition', { text, selectionStart: text.length, selectionEnd: text.length });
  }
  async screenshot(name) { await writeFile(path.join(output, name), Buffer.from((await this.send('Page.captureScreenshot', { format: 'png' })).data, 'base64')); }
}
async function connect(fragment) {
  let target;
  await until(async () => { try { const pages = await (await fetch(`http://127.0.0.1:${portText}/json/list`, { signal: AbortSignal.timeout(1000) })).json(); target = pages.find(page => page.url === 'https://app.xin-gamemate.invalid/index.html' + fragment); return !!target; } catch { return false; } }, 'real CEF document');
  const socket = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((resolve, reject) => { socket.addEventListener('open', resolve, { once: true }); socket.addEventListener('error', reject, { once: true }); });
  const client = new Client(socket); clients.push(client); await client.send('Runtime.enable'); await client.send('Page.enable'); return client;
}
let main, companion;
const list = async id => { const result = await main.call('records.list', { id }); assert.ok(result.ok, result.message); return result.data; };
async function saved(client) { await client.wait(`document.querySelector('.record-save-state')?.textContent==='已保存'`); }
async function openMainRecords() {
  await main.click('.game-title');
  await main.wait(`!!document.querySelector('.theater-view .records-overview')`);
}
async function reveal(pid, id) {
  const result = spawnSync(firstProgram, ['--reveal', String(hostPid), String(pid)], { windowsHide: true, timeout: 7000 }); assert.equal(result.status, 0);
  await companion.wait(`location.hash===${JSON.stringify('#companion/' + id)} && !!document.querySelector('.records-overview')`);
}
try {
  main = await connect(''); await main.wait(`document.querySelector('.app-shell')?.dataset.hostState==='ready'`);
  companion = await connect('#entry');
  const db = new DatabaseSync(path.join(profile, 'library.sqlite3'));
  try {
    check('version one profile upgrades through normal host startup', db.prepare('PRAGMA user_version').get().user_version === 5);
    if (phase === 'final') {
      check('removed entry remains absent after another full restart', !(await main.call('library.list')).data.some(game => game.id === fixture.first));
      check('other same-name entry retains its memo after removal and restart', (await list(fixture.second))[0].body === '第二份安装的独立进度');
      check('removed entry has no typed or generic child data', db.prepare('SELECT count(*) AS n FROM game_records WHERE game_id=?').get(fixture.first).n === 0 && db.prepare('SELECT count(*) AS n FROM entry_data WHERE game_id=?').get(fixture.first).n === 0);
      await openMainRecords(); await main.click('.record-memos button'); await main.compose('textarea', '移除条目期间尚未提交的输入');
      check('entry removal completes while another editor has a draft', (await main.call('library.remove', { id: fixture.second })).ok);
      await main.wait(`document.querySelector('.records-load-error')?.textContent.includes('记录已清空') && !document.querySelector('.record-editor')`);
      check('entry removal clears live records and unsaved editor caches', true);
      check('a deleted entry cannot be recreated by a new-record request', !(await main.call('records.save', { id: fixture.second, recordId: randomUUID(), kind: 'memo', title: '', body: 'late', completed: false, revision: 0 })).ok);
    } else {
      check('upgrade preserves existing generic entry data', (await main.call('data.read', { id: fixture.first, key: 'legacy-note' })).data.value === '保留旧资料');
      await openMainRecords();
      if (phase === 'save') {
        check('empty records offer both add paths', await main.evaluate(`!!document.querySelector('input[aria-label="新待办内容"]') && document.querySelector('[aria-label="备忘录"]').textContent.includes('新建备忘录')`));
        await main.fill('input[aria-label="新待办内容"]', '寻找地下墓穴的第二把钥匙'); await main.click('button[aria-label="添加待办"]');
        await main.wait(`document.querySelectorAll('.record-todo').length===1 && document.querySelector('.records-status').textContent.includes('已自动保存')`);
        fixture.todo = (await list(fixture.first))[0].id;
        await main.click('.record-todo-title'); await main.fill('textarea', '寻找第二把钥匙\n返回赐福点整理装备'); await saved(main);
        check('todo can be edited through the real UI', (await list(fixture.first))[0].title === '寻找第二把钥匙\n返回赐福点整理装备');
        await main.click('.record-editor-heading .text-button'); await main.click('.record-todo input[type="checkbox"]');
        await main.wait(`!!document.querySelector('.records-completed') && !document.querySelector('.records-completed').open`);
        check('completed todo is retained in the complete context', (await list(fixture.first))[0].completed);
        await main.click('.records-completed summary'); await main.click('.records-completed .record-todo input[type="checkbox"]');
        await main.wait(`document.querySelectorAll('.records-completed').length===0`);
        check('completed todo can be restored to pending', !(await list(fixture.first))[0].completed);
        await main.click('.record-todo input[type="checkbox"]');
        await main.click('[aria-label="备忘录"] header .text-button');
        await main.fill('input[aria-label="备忘录标题"]', '地底探索路线');
        fixture.body = '第一层：从赐福向东，经过石桥。\n第二层：保留两把石剑钥匙。\n原样文本：<script>不是代码</script> "引号" \\ 路线';
        await main.fill('textarea', fixture.body); await saved(main);
        fixture.memo = (await list(fixture.first)).find(item => item.kind === 'memo').id;
        check('memo paste preserves Unicode, newlines and literal markup', (await list(fixture.first)).find(item => item.id === fixture.memo).body === fixture.body);
        check('editor is keyboard focused and has no rich-text controls', await main.evaluate(`document.activeElement===document.querySelector('textarea') && !document.querySelector('[contenteditable]')`));
        await main.screenshot('memo-editor.png');
        await main.click('.record-editor-heading .text-button'); await main.screenshot('main-records.png');
        check('memo preview renders as text rather than HTML', await main.evaluate(`!document.querySelector('.records-panel script')`));
        await reveal(firstPid, fixture.first);
        check('companion first reveal shows the same saved records', await companion.evaluate(`document.querySelector('.companion-nav [aria-current]')?.textContent==='记录' && document.querySelector('.record-memo-title')?.textContent==='地底探索路线'`));
        await companion.fill('input[aria-label="新待办内容"]', '找到地图碎片'); await companion.click('button[aria-label="添加待办"]');
        await main.wait(`document.querySelector('.records-overview').textContent.includes('找到地图碎片')`);
        check('companion changes appear in the open main editor', true);
        await main.click('.record-memos button'); await companion.click('.record-memos button');
        const remote = fixture.body + '\n伴侣窗口补充：先打开捷径。';
        await companion.fill('textarea', remote); await saved(companion);
        await main.wait(`document.querySelector('textarea').value===${JSON.stringify(remote)}`);
        check('main and companion share the latest memo body', true);

        for (const action of ['latest', 'replace']) {
          const local = remote + '\n主界面草稿 ' + action;
          await main.compose('textarea', local);
          await companion.fill('textarea', remote + '\n另一窗口更新 ' + action); await saved(companion);
          await main.send('Input.insertText', { text: local }); await main.wait(`!!document.querySelector('.record-save-error')`);
          check(`concurrent ${action} edit preserves the local draft`, await main.evaluate(`document.querySelector('textarea').value===${JSON.stringify(local)}`));
          check(`concurrent ${action} edit cannot silently overwrite`, (await list(fixture.first)).find(item => item.id === fixture.memo).body === remote + '\n另一窗口更新 ' + action);
          await main.screenshot('conflict-' + action + '.png');
          await main.click('.record-save-error .secondary-button:' + (action === 'latest' ? 'first-child' : 'last-child'));
          await saved(main);
          if (action === 'replace') { fixture.body = local; check('explicit draft replacement saves without discarding newer state silently', (await list(fixture.first)).find(item => item.id === fixture.memo).body === local); }
          else check('use latest discards only the unsaved local draft', await main.evaluate(`document.querySelector('textarea').value===${JSON.stringify(remote + '\n另一窗口更新 ' + action)}`));
        }
        await companion.wait(`document.querySelector('textarea').value===${JSON.stringify(fixture.body)}`);
        const preserved = fixture.body + '\n删除期间的草稿'; await main.compose('textarea', preserved);
        await companion.click('.record-delete'); await companion.click('.record-delete-confirm .secondary-button');
        check('cancel single-record removal preserves saved text', (await list(fixture.first)).some(item => item.id === fixture.memo));
        await companion.click('.record-delete'); await companion.click('.record-delete-confirm .danger-button');
        await companion.wait(`!!document.querySelector('.records-overview')`);
        await main.send('Input.insertText', { text: preserved }); await main.wait(`document.querySelector('.record-save-error')?.textContent.includes('另存为新记录')`);
        check('late edit cannot revive a record deleted in the other window', !(await list(fixture.first)).some(item => item.id === fixture.memo));
        await main.click('.record-save-error .secondary-button:last-child'); await saved(main);
        fixture.memo = (await list(fixture.first)).find(item => item.kind === 'memo').id;
        check('user can explicitly save the preserved draft as a new record', (await list(fixture.first)).find(item => item.id === fixture.memo).body === preserved);

        db.exec('BEGIN IMMEDIATE');
        try {
          fixture.body = preserved + '\n保存失败后仍保留的编辑';
          await main.fill('textarea', fixture.body); await main.wait(`!!document.querySelector('.record-save-error')`);
          check('locked database retains the unsaved editor content', await main.evaluate(`document.querySelector('textarea').value===${JSON.stringify(fixture.body)}`));
          check('failed save preserves the last committed memo', (await list(fixture.first)).find(item => item.id === fixture.memo).body === preserved);
          await main.screenshot('save-failure.png');
          await main.click('.theater-back'); await main.wait(`!document.querySelector('.theater-view')`);
          await openMainRecords(); await main.click('.record-memos button');
          check('closing and reopening the records view retains failed drafts', await main.evaluate(`document.querySelector('textarea').value===${JSON.stringify(fixture.body)} && !!document.querySelector('.record-save-error')`));
        } finally { db.exec('ROLLBACK'); }
        await main.click('.record-save-error .text-button'); await saved(main);
        check('manual retry commits the original draft', (await list(fixture.first)).find(item => item.id === fixture.memo).body === fixture.body);

        await main.send('Emulation.setDeviceMetricsOverride', { width: 390, height: 600, deviceScaleFactor: 1, mobile: false });
        check('narrow record editor fits without horizontal overflow', await main.evaluate(`document.querySelector('.records-panel').scrollWidth<=document.querySelector('.records-panel').clientWidth && document.documentElement.scrollWidth<=innerWidth`));
        await main.screenshot('records-390.png'); await main.send('Emulation.clearDeviceMetricsOverride');
        await reveal(secondPid, fixture.second);
        check('second same-name entry starts with independent records', (await list(fixture.second)).length === 0);
        await companion.click('[aria-label="备忘录"] header .text-button'); await companion.fill('textarea', '第二份安装的独立进度'); await saved(companion);
        check('same-name installations never mix records', (await list(fixture.first)).find(item => item.id === fixture.memo).body === fixture.body && (await list(fixture.second))[0].body === '第二份安装的独立进度');
        await reveal(firstPid, fixture.first); await companion.screenshot('companion-records.png');
        await companion.click('.companion-nav button:nth-child(3)'); await companion.click('button[aria-label="最小化为悬浮图标"]');
        const result = spawnSync(firstProgram, ['--reveal', String(hostPid), String(firstPid)], { windowsHide: true, timeout: 7000 }); assert.equal(result.status, 0);
        await companion.wait(`!!document.querySelector('.companion-ai') && !document.querySelector('.floating-entry')`);
        check('later reveal restores the previous companion page', true);
        await companion.click('.companion-nav button:nth-child(2)');
        await companion.fill('input[aria-label="搜索攻略"]', '路线验收');
        await companion.click('.companion-search [type="submit"]');
        const webTargets = async () => (await (await fetch(`http://127.0.0.1:${portText}/json/list`)).json()).filter(target => target.url.startsWith('https://www.baidu.com/s?'));
        await until(async () => (await webTargets()).some(target => decodeURIComponent(target.url).includes('同名游戏记录')), 'original game name search');
        const oldPage = (await webTargets()).find(target => decodeURIComponent(target.url).includes('同名游戏记录'));
        check('rename succeeds while a companion search is already open', (await main.call('library.rename', { id: fixture.first, name: '独立名称同步验收' })).ok);
        await main.wait(`document.querySelector('.theater-title-block h1').textContent==='独立名称同步验收'`);
        await companion.wait(`document.querySelector('.companion-shell')?.getAttribute('aria-label')==='独立名称同步验收的游戏伴侣'`);
        check('rename preserves the active companion page and search draft', await companion.evaluate(`document.querySelector('.companion-nav [aria-current]').textContent==='搜索'&&document.querySelector('input[aria-label="搜索攻略"]').value==='路线验收'`));
        check('rename preserves the current web target and URL', (await webTargets()).some(target => target.id===oldPage.id&&target.url===oldPage.url));
        await companion.click('.companion-search [type="submit"]');
        await until(async () => (await webTargets()).some(target => decodeURIComponent(target.url).includes('独立名称同步验收')), 'renamed game search prefix');
        check('the next guide search uses the renamed game prefix', true);
        await main.call('library.rename', { id: fixture.first, name: '同名游戏记录' });
        await companion.call('browser.action', { action: 'close' });
        await companion.click('.companion-nav button:nth-child(3)');
        for (const params of [{ id: '../private' }, { id: fixture.first, extra: true }]) check('invalid list parameters are rejected', !(await main.call('records.list', params)).ok);
        check('stale record removal is rejected by the host', (await main.call('records.remove', { id: fixture.first, recordId: fixture.memo, revision: 1 })).code === 409);
        const largeIds = [randomUUID(), randomUUID()];
        for (const recordId of largeIds) check('individual large record saves through the normal bridge', (await main.call('records.save', { id: fixture.first, recordId, kind: 'memo', title: '', body: '中'.repeat(15000), completed: false, revision: 0 })).ok);
        const largeRecords = (await list(fixture.first)).filter(item => largeIds.includes(item.id));
        check('complete bridge context exceeds 64 KiB without truncation', largeRecords.length === 2 && largeRecords.every(item => item.body.length === 15000) && Buffer.byteLength(JSON.stringify(largeRecords)) > 65536);
        for (const recordId of largeIds) check('large-record fixture can be removed independently', (await main.call('records.remove', { id: fixture.first, recordId, revision: 1 })).ok);
        await writeFile(fixtureFile, JSON.stringify(fixture));
      } else {
        const records = await list(fixture.first);
        check('memo original content restores after full host restart', records.find(item => item.id === fixture.memo).body === fixture.body);
        check('completed todo restores and remains in full context', records.find(item => item.id === fixture.todo).completed);
        check('other same-name entry restores independently', (await list(fixture.second))[0].body === '第二份安装的独立进度');
        await reveal(firstPid, fixture.first);
        check('software restart resets first reveal to records', await companion.evaluate(`document.querySelector('.companion-nav [aria-current]').textContent==='记录'`));
        await companion.screenshot('records-restored.png');
        await main.click('.theater-back'); await main.wait(`!document.querySelector('.theater-view')`);
        await main.click('.game-more'); await main.click('.game-menu:popover-open [data-action="remove"]'); await main.wait(`!!document.querySelector('dialog .danger-button')`);
        await main.click('dialog .secondary-button'); await main.wait(`!document.querySelector('dialog')`);
        check('cancel entry removal preserves all records', (await list(fixture.first)).length === records.length);
        await main.click('.game-more'); await main.wait(`!!document.querySelector('.game-menu:popover-open [data-action="remove"]')`); await main.click('.game-menu:popover-open [data-action="remove"]'); await main.wait(`!!document.querySelector('dialog .danger-button')`); await main.click('dialog .danger-button'); await main.wait(`!document.querySelector('dialog') && document.querySelectorAll('.game-card').length===1`);
        check('entry removal clears typed records transactionally', db.prepare('SELECT count(*) AS n FROM game_records WHERE game_id=?').get(fixture.first).n === 0);
        check('deleted game rejects late saves', !(await main.call('records.save', { id: fixture.first, recordId: fixture.memo, kind: 'memo', title: 'late', body: 'late', completed: false, revision: 0 })).ok);
        check('removal leaves other entry records intact', (await list(fixture.second)).length === 1);
      }
    }
    check('database has no foreign-key violations', db.prepare('PRAGMA foreign_key_check').all().length === 0);
    check('record text is absent from diagnostic logs', !(await readFile(path.join(profile, 'logs/host.log'), 'utf8')).includes('石剑钥匙'));
    check('records workflow causes no uncaught UI errors', clients.every(client => client.exceptions.length === 0));
  } finally { db.close(); }
  await writeFile(path.join(output, phase + '.json'), JSON.stringify({ phase, verifiedAt: new Date().toISOString(), checks }, null, 2));
  await main.call('app.quit'); console.log(`${phase}: ${checks.length} real CEF records checks passed`);
} catch (error) {
  await main?.screenshot(phase + '-failure.png').catch(() => {});
  const targets = await fetch(`http://127.0.0.1:${portText}/json/list`).then(r => r.json()).catch(() => []);
  const companionLabel = await companion?.evaluate(`document.querySelector('.companion-shell')?.getAttribute('aria-label')`).catch(() => null);
  await writeFile(path.join(output, phase + '-failure.json'), JSON.stringify({ error: error.stack, checks, companionLabel, targets }, null, 2)); throw error;
} finally {
  for (const client of clients) { client.socket.close(); for (const task of client.pending.values()) clearTimeout(task.timer); }
}
