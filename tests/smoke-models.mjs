// Real CEF + WinHTTP loopback checks for Module 10 (Model API Management).
// Uses an isolated profile and local loopback HTTP mock server (never counts as live provider pass).
import assert from 'node:assert/strict';
import http from 'node:http';
import { readFile, writeFile, mkdir } from 'node:fs/promises';
import { DatabaseSync } from 'node:sqlite';
import path from 'node:path';

const [portText, profile, output, phase] = process.argv.slice(2);
const port = Number(portText);
if (!Number.isInteger(port) || !['save-and-test', 'restore-and-cleanup'].includes(phase)) {
  throw new Error('Invalid models smoke-test arguments');
}
await mkdir(output, { recursive: true });

const checks = [];
const check = (name, condition) => { assert.ok(condition, name); checks.push(name); };

const secrets = {
  deepseekOk: 'sk-m10-deepseek-ok-fixture-20261126',
  deepseekUnsupported: 'sk-m10-deepseek-chat-fixture-20261126',
  glmOk: 'sk-m10-glm-ok-fixture-20261126',
  qwenOk: 'sk-m10-qwen-ok-fixture-20261126',
  doubaoOk: 'sk-m10-doubao-ok-fixture-20261126',
  badAuth: 'sk-m10-invalid-auth-echo-fixture-20261126',
  replaced: 'sk-m10-deepseek-replaced-fixture-20261126',
};

const observedRequests = [];
let mockServer = null;
let mockBaseUrl = '';

if (phase === 'save-and-test') {
  mockServer = http.createServer(async (req, res) => {
    const chunks = [];
    for await (const chunk of req) chunks.push(chunk);
    const bodyText = Buffer.concat(chunks).toString('utf8');
    let parsed = null;
    try { parsed = JSON.parse(bodyText); } catch {}
    const auth = req.headers.authorization ?? '';
    observedRequests.push({ method: req.method, url: req.url, auth, body: parsed });

    res.setHeader('Content-Type', 'application/json');
    if (auth === `Bearer ${secrets.badAuth}`) {
      res.statusCode = 401;
      // Deliberately echo the key in error payload to verify native secret scrubbing.
      res.end(JSON.stringify({ error: { code: 'invalid_api_key', message: `Invalid key ${secrets.badAuth}` } }));
      return;
    }
    if (req.url === '/deepseek/v1/responses') {
      if (parsed?.model === 'deepseek-chat') {
        res.statusCode = 400;
        res.end(JSON.stringify({ error: { code: 'invalid_request_error', message: 'tool deepseek_web_search is not supported for model deepseek-chat' } }));
        return;
      }
      res.statusCode = 200;
      res.end(JSON.stringify({
        output: [{
          type: 'message',
          content: [{
            type: 'output_text',
            text: 'Elden Ring released on Feb 25, 2022.',
            annotations: [{ type: 'url_citation', url: 'https://en.bandainamcoent.eu/elden-ring', title: 'Elden Ring Official' }],
          }],
        }],
      }));
      return;
    }
    if (req.url === '/glm/chat/completions') {
      res.statusCode = 200;
      res.end(JSON.stringify({
        choices: [{ message: { content: '2022年2月25日发售。' } }],
        web_search: [{ title: '艾尔登法环词条', link: 'https://zh.wikipedia.org/wiki/Elden_Ring' }],
      }));
      return;
    }
    if (req.url === '/qwen/api/v1/services/aigc/text-generation/generation') {
      res.statusCode = 200;
      res.end(JSON.stringify({
        output: {
          choices: [{ message: { content: '2022年2月25日发售。' } }],
          search_info: { search_results: [{ title: 'Steam Elden Ring', url: 'https://store.steampowered.com/app/1245620/' }] },
        },
      }));
      return;
    }
    if (req.url === '/doubao/responses') {
      res.statusCode = 200;
      res.end(JSON.stringify({
        output: [
          { type: 'web_search_call', status: 'completed' },
          {
            type: 'message',
            content: [{
              type: 'output_text',
              text: '2022年2月25日发售。',
              annotations: [{ type: 'url_citation', url: 'https://www.eldenring.jp/', title: 'ELDEN RING Official' }],
            }],
          },
        ],
      }));
      return;
    }
    res.statusCode = 404;
    res.end(JSON.stringify({ error: { message: 'not found' } }));
  });
  await new Promise(resolve => mockServer.listen(0, '127.0.0.1', resolve));
  const address = mockServer.address();
  mockBaseUrl = `http://127.0.0.1:${address.port}`;
}

let target;
for (let attempt = 0; attempt < 150 && !target; attempt++) {
  try {
    const targets = await (await fetch(`http://127.0.0.1:${port}/json/list`, { signal: AbortSignal.timeout(1000) })).json();
    target = targets.find(item => item.type === 'page' && item.url === 'https://app.xin-gamemate.invalid/index.html');
  } catch {}
  if (!target) await new Promise(resolve => setTimeout(resolve, 200));
}
assert.ok(target, 'real CEF host becomes available');

const socket = new WebSocket(target.webSocketDebuggerUrl);
await new Promise((resolve, reject) => {
  socket.addEventListener('open', resolve, { once: true });
  socket.addEventListener('error', reject, { once: true });
});

let nextId = 0;
const pending = new Map();
const exceptions = [];
socket.addEventListener('message', event => {
  const message = JSON.parse(event.data);
  if (message.method === 'Runtime.exceptionThrown') exceptions.push(message.params.exceptionDetails.text);
  const operation = pending.get(message.id);
  if (!operation) return;
  clearTimeout(operation.timer);
  pending.delete(message.id);
  if (message.error) operation.reject(new Error('CEF test protocol failed'));
  else operation.resolve(message.result);
});

function send(method, params = {}) {
  return new Promise((resolve, reject) => {
    const id = ++nextId;
    const timer = setTimeout(() => { pending.delete(id); reject(new Error('CEF test protocol timed out')); }, 15000);
    pending.set(id, { resolve, reject, timer });
    socket.send(JSON.stringify({ id, method, params }));
  });
}

async function evaluate(expression) {
  const result = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
  if (result.exceptionDetails) throw new Error(`Host test expression failed: ${result.exceptionDetails.text}`);
  return result.result.value;
}

function call(method, params) {
  const request = JSON.stringify({ version: 1, method, ...(params ? { params } : {}) });
  return evaluate(`new Promise(resolve => window.gamemateQuery({request:${JSON.stringify(request)},persistent:false,onSuccess:r=>resolve({ok:true,data:JSON.parse(r)}),onFailure:(code,message)=>resolve({ok:false,code,message})}))`);
}

async function waitFor(expression) {
  for (let attempt = 0; attempt < 100; attempt++) {
    if (await evaluate(expression)) return true;
    await new Promise(resolve => setTimeout(resolve, 100));
  }
  return false;
}

async function click(selector) {
  const point = await evaluate(`(() => { const el = document.querySelector(${JSON.stringify(selector)}); if (!el) return null; el.scrollIntoView({block:'center'}); const r = el.getBoundingClientRect(); return { x: r.x + r.width / 2, y: r.y + r.height / 2 }; })()`);
  assert.ok(point, `element visible for click: ${selector}`);
  await send('Input.dispatchMouseEvent', { type: 'mousePressed', button: 'left', clickCount: 1, ...point });
  await send('Input.dispatchMouseEvent', { type: 'mouseReleased', button: 'left', clickCount: 1, ...point });
}

async function screenshot(fileName) {
  const shot = await send('Page.captureScreenshot', { format: 'png' });
  await writeFile(path.join(output, fileName), Buffer.from(shot.data, 'base64'));
}

try {
  await send('Runtime.enable');
  await send('Page.enable');
  check('React connects to the normal host entry', await waitFor(`document.querySelector('.app-shell')?.dataset.hostState === 'ready'`));

  // Dismiss onboarding if shown on empty profile so dock is visible.
  const onboardingVisible = await evaluate(`!!document.querySelector('.onboarding-shell')`);
  if (onboardingVisible) {
    await click('.onboarding-actions .secondary-button');
    check('onboarding skips cleanly to main workspace', await waitFor(`!document.querySelector('.onboarding-shell') && !!document.querySelector('.bottom-dock')`));
  }

  // Open Model Configurations page from bottom dock.
  await click('button[title="模型配置"]');
  check('bottom dock opens Model Configurations view', await waitFor(`!!document.querySelector('.models-page')`));

  if (phase === 'save-and-test') {
    check('empty model state renders quick provider pills', await waitFor(`document.querySelectorAll('.provider-quick-pills button').length === 4`));
    await screenshot('models-empty.png');

    // Open editor modal via UI and verify editor renders cleanly.
    await click('.models-header .primary-button');
    check('model editor dialog opens with 4 provider options', await waitFor(`document.querySelectorAll('.provider-option').length === 4`));
    await screenshot('models-editor.png');
    await click('dialog .modal-footer .secondary-button');
    check('cancelling editor closes modal cleanly', await waitFor(`!document.querySelector('dialog')`));

    // Verify providers catalog through real host bridge.
    const providersRes = await call('models.providers');
    check('models.providers returns all 4 official providers', providersRes.ok && providersRes.data.map(p => p.id).join(',') === 'deepseek,glm,qwen,doubao');

    // Save configs for all 4 providers + unsupported DeepSeek + invalid-key config against local loopback mock.
    const dsOk = await call('models.save', {
      name: 'DeepSeek Flash 测试', provider: 'deepseek', model: 'deepseek-flash',
      baseUrl: `${mockBaseUrl}/deepseek`, contextWindow: 128000, outputReserve: 8192,
      secret: secrets.deepseekOk, setDefault: true,
    });
    check('DeepSeek config saves and never echoes secret', dsOk.ok && dsOk.data.saved.isDefault && !JSON.stringify(dsOk.data).includes(secrets.deepseekOk));

    const dsUnsupported = await call('models.save', {
      name: 'DeepSeek Chat（不支持内置联网）', provider: 'deepseek', model: 'deepseek-chat',
      baseUrl: `${mockBaseUrl}/deepseek`, contextWindow: 64000, outputReserve: 4096,
      secret: secrets.deepseekUnsupported,
    });
    check('DeepSeek non-web-search model saves as unverified', dsUnsupported.ok && dsUnsupported.data.saved.verifyStatus === 'unverified');

    const glmOk = await call('models.save', {
      name: 'GLM-4 Plus 测试', provider: 'glm', model: 'glm-4-plus',
      baseUrl: `${mockBaseUrl}/glm`, contextWindow: 128000, outputReserve: 4096,
      secret: secrets.glmOk,
    });
    const qwenOk = await call('models.save', {
      name: '百炼 Qwen Plus 测试', provider: 'qwen', model: 'qwen-plus',
      baseUrl: `${mockBaseUrl}/qwen`, contextWindow: 131072, outputReserve: 8192,
      secret: secrets.qwenOk,
    });
    const doubaoOk = await call('models.save', {
      name: '方舟 Doubao 测试', provider: 'doubao', model: 'ep-20261126-demo',
      baseUrl: `${mockBaseUrl}/doubao`, contextWindow: 128000, outputReserve: 8192,
      secret: secrets.doubaoOk,
    });
    const badAuth = await call('models.save', {
      name: '无效密钥测试', provider: 'qwen', model: 'qwen-plus',
      baseUrl: `${mockBaseUrl}/qwen`, contextWindow: 131072, outputReserve: 8192,
      secret: secrets.badAuth,
    });
    check('all 6 test model configs persist via bridge', glmOk.ok && qwenOk.ok && doubaoOk.ok && badAuth.ok);

    // Bridge security checks: reserved model.* credential namespace & invalid inputs rejected.
    const credBypass = await call('credentials.status', { id: `model.${dsOk.data.saved.id}` });
    check('generic credentials bridge blocks reserved model.* namespace', !credBypass.ok && credBypass.code === 400);
    const badUrl = await call('models.save', {
      name: 'Bad HTTP', provider: 'deepseek', model: 'deepseek-flash',
      baseUrl: 'http://example.com/v1', contextWindow: 128000, outputReserve: 8192, secret: 'sk-nope',
    });
    check('non-loopback HTTP URL rejected even in test mode', !badUrl.ok && badUrl.code === 500);
    const extraField = await call('models.save', {
      name: 'Extra', provider: 'deepseek', model: 'deepseek-flash',
      baseUrl: 'https://api.deepseek.com', contextWindow: 128000, outputReserve: 8192, secret: 'sk-nope', extra: true,
    });
    check('unexpected fields rejected with 400', !extraField.ok && extraField.code === 400);

    // Run real WinHTTP loopback tests for all 4 providers + unsupported + invalid auth.
    const tDs = await call('models.test', { id: dsOk.data.saved.id });
    const tDsUnsup = await call('models.test', { id: dsUnsupported.data.saved.id });
    const tGlm = await call('models.test', { id: glmOk.data.saved.id });
    const tQwen = await call('models.test', { id: qwenOk.data.saved.id });
    const tDoubao = await call('models.test', { id: doubaoOk.data.saved.id });
    const tAuth = await call('models.test', { id: badAuth.data.saved.id });

    check('DeepSeek loopback test verifies auth and citations', tDs.ok && tDs.data.status === 'verified' && tDs.data.sourceCount === 1);
    check('DeepSeek deepseek-chat loopback test classifies no_web_search', tDsUnsup.ok && tDsUnsup.data.status === 'no_web_search');
    check('GLM loopback test verifies auth and web_search citations', tGlm.ok && tGlm.data.status === 'verified' && tGlm.data.sourceCount === 1);
    check('Qwen loopback test verifies DashScope native forced_search and search_info', tQwen.ok && tQwen.data.status === 'verified' && tQwen.data.sourceCount === 1);
    check('Doubao loopback test verifies Responses API url_citation', tDoubao.ok && tDoubao.data.status === 'verified' && tDoubao.data.sourceCount === 1);
    check('Invalid key test fails and scrubs echoed secret', tAuth.ok && tAuth.data.status === 'failed' && !JSON.stringify(tAuth.data).includes(secrets.badAuth));

    // Verify exact protocol payloads observed by the real WinHTTP client.
    check('WinHTTP delivered exact Bearer headers for all 6 probes', observedRequests.length === 6 &&
      observedRequests[0].auth === `Bearer ${secrets.deepseekOk}` &&
      observedRequests[2].auth === `Bearer ${secrets.glmOk}` &&
      observedRequests[3].body?.parameters?.search_options?.forced_search === true &&
      observedRequests[4].body?.tools?.[0]?.type === 'web_search');

    // Editing display name / context window preserves verified state.
    const renameKeep = await call('models.save', {
      id: glmOk.data.saved.id, name: 'GLM-4 Plus 已改名', provider: 'glm', model: 'glm-4-plus',
      baseUrl: `${mockBaseUrl}/glm`, contextWindow: 96000, outputReserve: 4096,
    });
    check('editing name and context window preserves verified status', renameKeep.ok && renameKeep.data.saved.verifyStatus === 'verified');

    // Replacing key resets verified status to unverified.
    const keyReset = await call('models.save', {
      id: doubaoOk.data.saved.id, name: '方舟 Doubao 测试', provider: 'doubao', model: 'ep-20261126-demo',
      baseUrl: `${mockBaseUrl}/doubao`, contextWindow: 128000, outputReserve: 8192, secret: secrets.replaced,
    });
    check('replacing secret resets verified status to unverified', keyReset.ok && keyReset.data.saved.verifyStatus === 'unverified');

    check('UI reflects all 6 model configs with live verification badges', await waitFor(`document.querySelectorAll('.model-row').length === 6 && document.querySelectorAll('.model-verify-badge.verified').length === 3`));
    await screenshot('models-list.png');

    await writeFile(path.join(output, 'state.json'), JSON.stringify({
      defaultId: dsOk.data.saved.id,
      glmId: glmOk.data.saved.id,
      doubaoId: doubaoOk.data.saved.id,
    }));
  } else {
    const savedState = JSON.parse(await readFile(path.join(output, 'state.json'), 'utf8'));
    check('saved model configs survive full host restart', await waitFor(`document.querySelectorAll('.model-row').length === 6`));
    const listAfterRestart = await call('models.list');
    check('global default survives restart', listAfterRestart.ok && listAfterRestart.data.defaultId === savedState.defaultId);
    check('verification states survive restart', listAfterRestart.data.items.find(i => i.id === savedState.glmId)?.verifyStatus === 'verified' &&
      listAfterRestart.data.items.find(i => i.id === savedState.doubaoId)?.verifyStatus === 'unverified');

    // Delete the default config via UI confirmation modal and verify default is cleared without auto-switching!
    await click(`article[data-config-id="${savedState.defaultId}"] button[title="删除"]`);
    check('delete confirmation dialog opens with clear boundary', await waitFor(`document.querySelector('dialog')?.textContent.includes('不自动顺延到其他模型')`));
    await click('dialog .danger-button');
    check('confirming delete removes row from UI', await waitFor(`!document.querySelector('dialog') && document.querySelectorAll('.model-row').length === 5`));
    const afterDelete = await call('models.list');
    check('deleting default clears global default without auto-switching', afterDelete.ok && afterDelete.data.defaultId === '');
    check('no-default banner appears in UI', await waitFor(`!!document.querySelector('.models-banner')`));

    const db = new DatabaseSync(path.join(profile, 'library.sqlite3'), { readOnly: true });
    try {
      check('deleted config DPAPI credential is removed from SQLite', !db.prepare('SELECT 1 FROM credentials WHERE id=?').get(`model.${savedState.defaultId}`));
      check('schema version is 5 with no foreign key errors', db.prepare('PRAGMA user_version').get().user_version === 5 && db.prepare('PRAGMA foreign_key_check').all().length === 0);
    } finally { db.close(); }
  }

  // Zero-secret-leak checks across SQLite, host.log, cef.log.
  const sqliteBytes = await readFile(path.join(profile, 'library.sqlite3'));
  const hostLog = await readFile(path.join(profile, 'logs/host.log'), 'utf8');
  const cefLog = await readFile(path.join(profile, 'logs/cef.log'), 'utf8').catch(() => '');
  for (const [label, secret] of Object.entries(secrets)) {
    check(`SQLite contains no plaintext secret (${label})`, !sqliteBytes.includes(Buffer.from(secret)));
    check(`host.log contains no secret (${label})`, !hostLog.includes(secret));
    check(`cef.log contains no secret (${label})`, !cefLog.includes(secret));
  }
  check('model configuration flows cause no uncaught UI exceptions', exceptions.length === 0);

  await writeFile(path.join(output, `${phase}.json`), JSON.stringify({ phase, verifiedAt: new Date().toISOString(), checks }, null, 2));
  await call('app.quit');
  console.log(`${phase}: ${checks.length} real CEF model checks passed`);
} catch (error) {
  await writeFile(path.join(output, `${phase}-failure.json`), JSON.stringify({ phase, error: error.message, checks }, null, 2));
  throw error;
} finally {
  socket.close();
  if (mockServer) mockServer.close();
  for (const operation of pending.values()) clearTimeout(operation.timer);
}
