// Real CEF bridge checks; the PowerShell launcher reopens the same isolated profile.
import assert from 'node:assert/strict';
import { readFile, writeFile, mkdir } from 'node:fs/promises';
import { DatabaseSync } from 'node:sqlite';
import path from 'node:path';

const [portText, profile, output, phase, first, second] = process.argv.slice(2);
const port = Number(portText);
if (!Number.isInteger(port) || !['prepare', 'save', 'restore-delete', 'restore-cleanup', 'final'].includes(phase)) throw new Error('Invalid data smoke-test arguments');
await mkdir(output, { recursive: true });
if (phase === 'prepare') {
  const database = new DatabaseSync(path.join(profile, 'library.sqlite3'));
  try { database.prepare('UPDATE games SET name=? WHERE id=?').run('本机启动验证', second); }
  finally { database.close(); }
  process.exit(0);
}
const checks = [];
const check = (name, condition) => { assert.ok(condition, name); checks.push(name); };
const records = '第一条记录\n保留换行、引号 " 和反斜线 \\。';
const otherRecords = '另一游戏的独立资料';
const secret = 'module03-host-private-fixture-20261022';
let target;
for (let attempt = 0; attempt < 150 && !target; attempt++) {
  try {
    const targets = await (await fetch(`http://127.0.0.1:${port}/json/list`, { signal: AbortSignal.timeout(1000) })).json();
    target = targets.find(item => item.type === 'page' && item.url === 'https://app.xin-gamemate.invalid/index.html');
  } catch { /* Bound the cold start of the real host. */ }
  if (!target) await new Promise(resolve => setTimeout(resolve, 200));
}
assert.ok(target, 'real CEF host becomes available');
const socket = new WebSocket(target.webSocketDebuggerUrl);
await new Promise((resolve, reject) => { socket.addEventListener('open', resolve, { once: true }); socket.addEventListener('error', reject, { once: true }); });
let nextId = 0;
const pending = new Map();
const exceptions = [];
socket.addEventListener('message', event => {
  const message = JSON.parse(event.data);
  if (message.method === 'Runtime.exceptionThrown') exceptions.push(message.params.exceptionDetails.text);
  const operation = pending.get(message.id);
  if (!operation) return;
  clearTimeout(operation.timer); pending.delete(message.id);
  if (message.error) operation.reject(new Error('CEF test protocol failed')); else operation.resolve(message.result);
});
function send(method, params = {}) {
  return new Promise((resolve, reject) => {
    const id = ++nextId;
    const timer = setTimeout(() => { pending.delete(id); reject(new Error('CEF test protocol timed out')); }, 10000);
    pending.set(id, { resolve, reject, timer }); socket.send(JSON.stringify({ id, method, params }));
  });
}
async function evaluate(expression) {
  const result = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
  if (result.exceptionDetails) throw new Error('Host test expression failed');
  return result.result.value;
}
function call(method, params) {
  const request = JSON.stringify({ version: 1, method, ...(params ? { params } : {}) });
  return evaluate(`new Promise(resolve => window.gamemateQuery({request:${JSON.stringify(request)},persistent:false,onSuccess:r=>resolve({ok:true,data:JSON.parse(r)}),onFailure:(code,message)=>resolve({ok:false,code,message})}))`);
}
async function waitFor(expression) {
  for (let attempt = 0; attempt < 80; attempt++) {
    if (await evaluate(expression)) return true;
    await new Promise(resolve => setTimeout(resolve, 100));
  }
  return false;
}
async function click(selector) {
  const point = await evaluate(`(() => { const r = document.querySelector(${JSON.stringify(selector)}).getBoundingClientRect(); return { x: r.x + r.width / 2, y: r.y + r.height / 2 }; })()`);
  await send('Input.dispatchMouseEvent', { type: 'mousePressed', button: 'left', clickCount: 1, ...point });
  await send('Input.dispatchMouseEvent', { type: 'mouseReleased', button: 'left', clickCount: 1, ...point });
}
try {
  await send('Runtime.enable');
  check('React connects to the normal host entry', await waitFor(`document.querySelector('.app-shell')?.dataset.hostState === 'ready'`));
  const database = new DatabaseSync(path.join(profile, 'library.sqlite3'), { readOnly: true });
  try {
    check('normal host migrates the legacy profile', database.prepare('PRAGMA user_version').get().user_version === 5);
    if (phase === 'save') {
      check('new entry has no saved record', (await call('data.read', { id: first, key: 'records' })).data.value === null);
      check('first entry saves through the real bridge', (await call('data.write', { id: first, key: 'records', value: records })).ok);
      check('other entry saves independently', (await call('data.write', { id: second, key: 'records', value: otherRecords })).ok);
      check('same-name entries are present', database.prepare('SELECT name FROM games WHERE id=?').get(first).name === database.prepare('SELECT name FROM games WHERE id=?').get(second).name);
      check('saved record preserves Unicode and newlines', (await call('data.read', { id: first, key: 'records' })).data.value === records);
      const saved = await call('credentials.save', { id: 'model-main', secret });
      check('credential save returns no secret', saved.ok && Object.keys(saved.data).length === 0);
      const status = await call('credentials.status', { id: 'model-main' });
      check('credential status exposes only presence', status.ok && JSON.stringify(status.data) === '{"saved":true}');
      check('shared setting saves through the host', (await call('settings.set', { key: 'view', value: 'list' })).ok);
      for (const [name, method, params] of [
        ['credential plaintext read', 'credentials.read', { id: 'model-main' }],
        ['credential use from JavaScript', 'credentials.use', { id: 'model-main' }],
        ['unexpected credential fields', 'credentials.status', { id: 'model-main', reveal: true }],
        ['blank credential', 'credentials.save', { id: 'model-main', secret: '' }],
        ['data path traversal', 'data.read', { id: first, key: '../private' }],
        ['entry identity path', 'data.write', { id: '../private', key: 'records', value: 'x' }],
        ['unexpected data fields', 'data.write', { id: first, key: 'records', value: 'x', shared: true }],
      ]) {
        const result = await call(method, params);
        check(`bridge rejects ${name}`, !result.ok && result.code === 400);
      }
      const blob = database.prepare('SELECT protected FROM credentials WHERE id=?').get('model-main').protected;
      check('SQLite stores a DPAPI blob with no plaintext', blob instanceof Uint8Array && blob.length > 32 && !Buffer.from(blob).includes(Buffer.from(secret)));
      check('invalid save preserves existing data', (await call('data.read', { id: first, key: 'records' })).data.value === records);
      check('subframes cannot call privileged data methods', await evaluate(`(async () => { const frame = document.createElement('iframe'); frame.srcdoc = '<p>isolated</p>'; document.body.append(frame); await new Promise(resolve => setTimeout(resolve, 100)); try { return typeof frame.contentWindow.gamemateQuery === 'undefined'; } catch { return true; } finally { frame.remove(); } })()`));
    } else if (phase === 'restore-delete') {
      check('entry data survives a full host restart', (await call('data.read', { id: first, key: 'records' })).data.value === records);
      check('same-name entry remains isolated after restart', (await call('data.read', { id: second, key: 'records' })).data.value === otherRecords);
      check('credential presence survives host restart', (await call('credentials.status', { id: 'model-main' })).data.saved);
      check('shared settings survive host restart', (await call('settings.get')).data.view === 'list');
      const selector = 'button[aria-label="更多操作：本机启动验证"]';
      await click(selector);
      await click('.game-menu:popover-open [data-action="remove"]');
      check('removal requires a visible confirmation', await waitFor(`document.querySelector('dialog')?.textContent.includes('此条目的待办、备忘录、攻略标签页、AI 对话与摘要')`));
      await click('dialog .secondary-button');
      check('cancelling removal closes the prompt', await waitFor(`!document.querySelector('dialog')`));
      check('cancelling removal keeps saved data', (await call('data.read', { id: first, key: 'records' })).data.value === records);
      await click(selector); await click('.game-menu:popover-open [data-action="remove"]'); await click('dialog .danger-button');
      check('confirming removal updates the real library', await waitFor(`!document.querySelector('dialog') && document.querySelectorAll('.game-card').length === 7`));
      check('confirmed removal cascades to all entry records', database.prepare('SELECT count(*) AS n FROM entry_data WHERE game_id=?').get(first).n === 0);
      const late = await call('data.write', { id: first, key: 'records', value: 'late callback' });
      check('late callbacks cannot recreate deleted entry data', !late.ok && late.code === 500);
      check('other entry data survives confirmed removal', (await call('data.read', { id: second, key: 'records' })).data.value === otherRecords);
      check('shared model credential survives entry removal', (await call('credentials.status', { id: 'model-main' })).data.saved);
    } else {
      check('removed entry stays absent after restart', !(await call('library.list')).data.some(game => game.id === first));
      check('other entry data remains available', (await call('data.read', { id: second, key: 'records' })).data.value === otherRecords);
      if (phase === 'restore-cleanup') {
        check('shared credential remains saved after deletion and restart', (await call('credentials.status', { id: 'model-main' })).data.saved);
        check('credential can be removed through the host', (await call('credentials.remove', { id: 'model-main' })).ok);
      }
      check('removed credential is no longer present', !(await call('credentials.status', { id: 'model-main' })).data.saved);
    }
    check('database contains no orphan records', database.prepare('PRAGMA foreign_key_check').all().length === 0);
  } finally { database.close(); }
  check('host log contains no credential fixture', !(await readFile(path.join(profile, 'logs/host.log'), 'utf8')).includes(secret));
  check('CEF log contains no credential fixture', !(await readFile(path.join(profile, 'logs/cef.log'), 'utf8').catch(() => '')).includes(secret));
  check('database file contains no credential plaintext', !(await readFile(path.join(profile, 'library.sqlite3'))).includes(Buffer.from(secret)));
  check('data operations cause no uncaught UI errors', exceptions.length === 0);
  await writeFile(path.join(output, `${phase}.json`), JSON.stringify({ phase, verifiedAt: new Date().toISOString(), checks }, null, 2));
  await call('app.quit');
  console.log(`${phase}: ${checks.length} real host data checks passed`);
} catch (error) {
  await writeFile(path.join(output, `${phase}-failure.json`), JSON.stringify({ phase, error: error.message, checks }, null, 2));
  throw error;
} finally {
  socket.close();
  for (const operation of pending.values()) clearTimeout(operation.timer);
}
