// Reopen the real host after smoke-host; no browser or library operation is mocked.
import assert from 'node:assert/strict';
import { readFile, writeFile } from 'node:fs/promises';
import path from 'node:path';

const [portText, output, removedId, retainedId] = process.argv.slice(2);
const port = Number(portText);
if (!Number.isInteger(port) || !output || !removedId || !retainedId) throw new Error('Usage: node tests/smoke-library-restore.mjs <port> <output> <removed-id> <retained-id>');
const expected = JSON.parse(await readFile(path.join(output, 'host/library-before-restart.json'), 'utf8'));
let target;
for (let attempt = 0; attempt < 150 && !target; attempt++) {
  try {
    target = (await (await fetch(`http://127.0.0.1:${port}/json/list`, { signal: AbortSignal.timeout(1000) })).json()).find(item => item.url === 'https://app.xin-gamemate.invalid/index.html');
  } catch { /* Bound the real host's cold start. */ }
  if (!target) await new Promise(resolve => setTimeout(resolve, 200));
}
assert.ok(target, 'restarted host exposes its local document');
const socket = new WebSocket(target.webSocketDebuggerUrl);
await new Promise((resolve, reject) => { socket.addEventListener('open', resolve, { once: true }); socket.addEventListener('error', reject, { once: true }); });
let nextId = 0;
const checks = [];
const check = (name, condition) => { assert.ok(condition, name); checks.push(name); };
function evaluate(expression) {
  return new Promise((resolve, reject) => {
    const id = ++nextId;
    const timer = setTimeout(() => { socket.removeEventListener('message', receive); reject(new Error('Restart check timed out')); }, 10000);
    function receive(event) {
      const message = JSON.parse(event.data);
      if (message.id !== id) return;
      clearTimeout(timer); socket.removeEventListener('message', receive);
      if (message.error || message.result.exceptionDetails) reject(new Error('Restart expression failed'));
      else resolve(message.result.result.value);
    }
    socket.addEventListener('message', receive);
    socket.send(JSON.stringify({ id, method: 'Runtime.evaluate', params: { expression, returnByValue: true, awaitPromise: true } }));
  });
}
function call(method, params) {
  const request = JSON.stringify({ version: 1, method, ...(params ? { params } : {}) });
  return evaluate(`new Promise(resolve => window.gamemateQuery({request:${JSON.stringify(request)},persistent:false,onSuccess:r=>resolve({ok:true,data:JSON.parse(r)}),onFailure:(code,message)=>resolve({ok:false,code,message})}))`);
}
try {
  let ready = false;
  for (let attempt = 0; attempt < 100 && !ready; attempt++) {
    ready = await evaluate(`document.querySelector('.app-shell')?.dataset.hostState === 'ready'`);
    if (!ready) await new Promise(resolve => setTimeout(resolve, 100));
  }
  check('restarted library connects through the normal React host entry', ready);
  const entries = await call('library.list');
  assert.deepEqual(entries.data, expected);
  check('all retained IDs, names, sources and covers survive restart', entries.ok);
  check('confirmed removal stays removed after restart', !entries.data.some(entry => entry.id === removedId));
  const deleted = await call('library.get', { id: removedId });
  check('deleted entry details cannot be reopened', !deleted.ok && deleted.message.includes('不在游戏库'));
  const retained = await call('library.get', { id: retainedId });
  check('other entries keep their saved launch information', retained.ok && retained.data.launchEntry.endsWith('missing.exe'));
  check('restart does not turn saved entries into verified or running games', entries.data.every(entry => entry.compatibility === 'unverified'));
  await evaluate(`document.querySelector(${JSON.stringify('button[aria-label="查看详情：' + retained.data.name + '"]')}).click()`);
  let reset = false;
  for (let attempt = 0; attempt < 60 && !reset; attempt++) {
    reset = await evaluate(`!!document.querySelector('.game-details-modal .launch-entry') && document.querySelector('.launch-status').textContent.includes('本次尚未发送') && document.querySelector('.launch-status').textContent.includes('尚未确认')`);
    if (!reset) await new Promise(resolve => setTimeout(resolve, 100));
  }
  check('a new software session clears old request outcomes without claiming a running game', reset);
  await writeFile(path.join(output, 'restore.json'), JSON.stringify({ verifiedAt: new Date().toISOString(), checks }, null, 2));
  console.log(`${checks.length} real CEF library restart checks passed`);
} finally {
  try { await call('app.quit'); } finally { socket.close(); }
}
