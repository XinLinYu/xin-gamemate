// Deep Full-Chain Business Logic, Interaction & Responsive Visual Regression Audit
// Runs in REAL CEF + REAL WinHTTP SSE loopback on an isolated profile across Dark/Light themes and 400x330 / 390x720 / 640x480 / 1280x1000 viewports.
import assert from 'node:assert/strict';
import http from 'node:http';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { DatabaseSync } from 'node:sqlite';
import { randomUUID } from 'node:crypto';
import { spawnSync } from 'node:child_process';
import path from 'node:path';

const [phase, profile, output, portText, hostPid, firstPid, secondPid, firstProgram, secondProgram] = process.argv.slice(2);
await mkdir(output, { recursive: true });
const fixtureFile = path.join(output, 'fixture.json');

const SECRETS = {
  ds: 'sk-audit-deepseek-fixture-20261127',
  glm: 'sk-audit-glm-fixture-20261127',
  small: 'sk-audit-small-fixture-20261127',
  noWeb: 'sk-audit-noweb-fixture-20261127',
  ephemeral: 'sk-audit-ephemeral-fixture-20261127',
};

if (phase === 'prepare') {
  await mkdir(profile, { recursive: true });
  const fixture = { first: randomUUID(), second: randomUUID() };
  const db = new DatabaseSync(path.join(profile, 'library.sqlite3'));
  try {
    db.exec(`
      CREATE TABLE games(
        id TEXT PRIMARY KEY, name TEXT NOT NULL, source TEXT NOT NULL,
        launch TEXT NOT NULL, identity TEXT NOT NULL UNIQUE, cover TEXT NOT NULL DEFAULT '',
        source_name TEXT NOT NULL DEFAULT '', custom_name TEXT NOT NULL DEFAULT '',
        pin_order INTEGER NOT NULL DEFAULT 0, metadata_at TEXT NOT NULL DEFAULT ''
      );
      CREATE TABLE preferences(key TEXT PRIMARY KEY, value TEXT NOT NULL);
      CREATE TABLE entry_data(game_id TEXT NOT NULL REFERENCES games(id) ON DELETE CASCADE, key TEXT NOT NULL, value TEXT NOT NULL, PRIMARY KEY(game_id, key));
      CREATE TABLE game_records(id TEXT NOT NULL, game_id TEXT NOT NULL REFERENCES games(id) ON DELETE CASCADE, kind TEXT NOT NULL, title TEXT NOT NULL, body TEXT NOT NULL, completed INTEGER NOT NULL DEFAULT 0, revision INTEGER NOT NULL DEFAULT 1, position INTEGER NOT NULL DEFAULT 0, PRIMARY KEY(game_id, id));
      CREATE TABLE credentials(id TEXT PRIMARY KEY, protected BLOB NOT NULL);
      CREATE TABLE model_configs(id TEXT PRIMARY KEY, name TEXT NOT NULL, provider TEXT NOT NULL, model TEXT NOT NULL, base_url TEXT NOT NULL, context_window INTEGER NOT NULL, output_reserve INTEGER NOT NULL, verify_status TEXT NOT NULL DEFAULT 'unverified', verify_message TEXT NOT NULL DEFAULT '', verified_at TEXT NOT NULL DEFAULT '', config_revision INTEGER NOT NULL DEFAULT 1, position INTEGER NOT NULL DEFAULT 0);
      PRAGMA user_version=4;
    `);
    const ins = db.prepare(`INSERT INTO games(id,name,source,launch,identity,source_name,custom_name) VALUES(?,?,'manual',?,?,?,?)`);
    ins.run(fixture.first, '艾尔登法环·二周目', path.resolve(firstProgram), 'manual:' + path.resolve(firstProgram).toLowerCase(), 'ELDEN RING', '艾尔登法环·二周目');
    ins.run(fixture.second, '空记录游戏测试', path.resolve(secondProgram), 'manual:' + path.resolve(secondProgram).toLowerCase(), 'Muse Dash', '空记录游戏测试');
    const insRec = db.prepare(`INSERT INTO game_records(id,game_id,kind,title,body,completed,revision,position) VALUES(?,?,?,?,?,?,1,?)`);
    insRec.run(randomUUID(), fixture.first, 'todo', '已完成：击败接肢葛瑞克', '', 1, 0);
    insRec.run(randomUUID(), fixture.first, 'todo', '待办：收集古龙岩失色锻造石', '', 0, 1);
    insRec.run(randomUUID(), fixture.first, 'memo', '配装备忘', '右手名刀月隐+10，左手陨石杖，护符带亚历山大碎片。', 0, 2);
  } finally {
    db.close();
  }
  await writeFile(fixtureFile, JSON.stringify(fixture));
  process.exit(0);
}

const fixture = JSON.parse(await readFile(fixtureFile, 'utf8'));
const checks = [];
const clients = [];
const check = (name, cond) => { assert.ok(cond, name); checks.push(name); };
const pause = ms => new Promise(r => setTimeout(r, ms));

async function until(fn, label, maxAttempts = 120) {
  for (let i = 0; i < maxAttempts; i++) {
    if (await fn()) return;
    await pause(100);
  }
  throw new Error('Timed out: ' + label);
}

class Client {
  constructor(socket) {
    this.socket = socket;
    this.next = 0;
    this.pending = new Map();
    this.exceptions = [];
    socket.addEventListener('message', event => {
      const msg = JSON.parse(event.data);
      if (msg.method === 'Runtime.exceptionThrown') this.exceptions.push(msg.params.exceptionDetails.text);
      const task = this.pending.get(msg.id);
      if (!task) return;
      clearTimeout(task.timer);
      this.pending.delete(msg.id);
      if (msg.error) task.reject(new Error(msg.error.message));
      else task.resolve(msg.result);
    });
  }
  send(method, params = {}) {
    return new Promise((resolve, reject) => {
      const id = ++this.next;
      const timer = setTimeout(() => { this.pending.delete(id); reject(new Error(method + ' timed out')); }, 15000);
      this.pending.set(id, { resolve, reject, timer });
      this.socket.send(JSON.stringify({ id, method, params }));
    });
  }
  async evaluate(expression) {
    const res = await this.send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (res.exceptionDetails) throw new Error(res.exceptionDetails.exception?.description ?? res.exceptionDetails.text);
    return res.result.value;
  }
  call(method, params) {
    const req = JSON.stringify({ version: 1, method, ...(params ? { params } : {}) });
    return this.evaluate(`new Promise(resolve=>window.gamemateQuery({request:${JSON.stringify(req)},persistent:false,onSuccess:r=>resolve({ok:true,data:JSON.parse(r)}),onFailure:(code,message)=>resolve({ok:false,code,message})}))`);
  }
  wait(expression, maxAttempts = 120) { return until(() => this.evaluate(expression), expression, maxAttempts); }
  async click(selector) {
    const pt = await this.evaluate(`(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)throw new Error('Missing: '+${JSON.stringify(selector)});e.scrollIntoView({block:'center'});const r=e.getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height/2}})()`);
    for (const type of ['mousePressed', 'mouseReleased']) {
      await this.send('Input.dispatchMouseEvent', { type, ...pt, button: 'left', clickCount: 1 });
    }
  }
  async fill(selector, text) {
    await this.click(selector);
    for (const type of ['keyDown', 'keyUp']) {
      await this.send('Input.dispatchKeyEvent', { type, key: 'a', code: 'KeyA', modifiers: 2, windowsVirtualKeyCode: 65 });
    }
    await this.send('Input.insertText', { text });
  }
  async screenshot(name) {
    const shot = await this.send('Page.captureScreenshot', { format: 'png' });
    await writeFile(path.join(output, name), Buffer.from(shot.data, 'base64'));
  }
}

async function connect(fragment) {
  let target;
  await until(async () => {
    try {
      const pages = await (await fetch(`http://127.0.0.1:${portText}/json/list`, { signal: AbortSignal.timeout(1000) })).json();
      target = pages.find(p => p.url === 'https://app.xin-gamemate.invalid/index.html' + fragment);
      return !!target;
    } catch { return false; }
  }, 'CEF target ' + fragment);
  const socket = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((resolve, reject) => {
    socket.addEventListener('open', resolve, { once: true });
    socket.addEventListener('error', reject, { once: true });
  });
  const client = new Client(socket);
  clients.push(client);
  await client.send('Runtime.enable');
  await client.send('Page.enable');
  return client;
}

const observed = [];
const heldStreams = [];
let summaryAttempts = 0;
let ephemeralRelease = null;

const mockServer = http.createServer(async (req, res) => {
  const chunks = [];
  for await (const c of req) chunks.push(c);
  const bodyText = Buffer.concat(chunks).toString('utf8');
  let parsed = null;
  try { parsed = JSON.parse(bodyText); } catch {}
  observed.push({ url: req.url, auth: req.headers.authorization ?? '', body: parsed, raw: bodyText });

  // Non-streaming model test probes or summarization calls
  if (!parsed?.stream) {
    res.setHeader('Content-Type', 'application/json');
    if (req.url === '/deepseek/v1/responses' && parsed?.model === 'deepseek-chat') {
      res.statusCode = 400;
      res.end(JSON.stringify({ error: { code: 'invalid_request_error', message: 'tool deepseek_web_search is not supported for deepseek-chat' } }));
      return;
    }
    // Summarization endpoint (glm small, no tools!)
    if (req.url === '/small/chat/completions' && !parsed?.tools) {
      summaryAttempts++;
      if (summaryAttempts === 1) {
        res.statusCode = 500;
        res.end(JSON.stringify({ error: { message: 'simulated summary failure' } }));
        return;
      }
      res.statusCode = 200;
      res.end(JSON.stringify({ choices: [{ message: { content: '自动摘要：前几轮讨论了宁姆格福路线与基础武器强化策略。' } }] }));
      return;
    }
    // Test probe success
    if (req.url.includes('/responses')) {
      res.statusCode = 200;
      res.end(JSON.stringify({ output: [{ type: 'message', content: [{ type: 'output_text', text: 'ok', annotations: [{ type: 'url_citation', url: 'https://example.com/probe', title: 'Probe' }] }] }] }));
      return;
    }
    res.statusCode = 200;
    res.end(JSON.stringify({ choices: [{ message: { content: 'ok' } }], web_search: [{ title: 'Probe', link: 'https://example.com/probe' }] }));
    return;
  }

  // Streaming SSE responses
  res.statusCode = 200;
  res.setHeader('Content-Type', 'text/event-stream; charset=utf-8');
  res.setHeader('Cache-Control', 'no-cache');

  if (req.url === '/deepseek/v1/responses') {
    const inputText = JSON.stringify(parsed?.input ?? '');
    if (inputText.includes('HOLD_BEFORE_CITE')) {
      // Searching stage (no text delta yet) -> user stops manually!
      res.write(`data: ${JSON.stringify({ type: 'response.web_search_call.searching' })}\n\n`);
      heldStreams.push(res);
      req.on('close', () => res.end());
      return;
    }
    if (inputText.includes('HOLD_AFTER_CITE')) {
      res.write(`data: ${JSON.stringify({ type: 'response.output_text.annotation.added', annotation: { type: 'url_citation', url: 'https://example.com/partial-stop', title: '手动停止来源' } })}\n\n`);
      res.write(`data: ${JSON.stringify({ type: 'response.output_text.delta', delta: '手动停止前已核验的半截攻略正文。' })}\n\n`);
      heldStreams.push(res);
      req.on('close', () => res.end());
      return;
    }
    if (inputText.includes('EPHEMERAL_SNAPSHOT')) {
      await new Promise(resolve => { ephemeralRelease = resolve; });
      res.write(`data: ${JSON.stringify({ type: 'response.output_text.annotation.added', annotation: { type: 'url_citation', url: 'https://example.com/snapshot-ok', title: '快照完成攻略' } })}\n\n`);
      res.write(`data: ${JSON.stringify({ type: 'response.output_text.delta', delta: '模型配置在途删除后仍凭快照完成。' })}\n\n`);
      res.write(`data: ${JSON.stringify({ type: 'response.completed' })}\n\n`);
      res.end();
      return;
    }
    if (inputText.includes('MARKDOWN_STRESS')) {
      const md = [
        '# 艾尔登法环配装总览',
        '## 武器与战技',
        '### 推荐阶段要点',
        '> 结合你的**名刀月隐+10**与*亚历山大碎片*，居中拉距释放居合。',
        '',
        '- 优先强化：`名刀月隐+10`',
        '- 参考[官方攻略](https://example.com/guide_(v1))与[未核验站](https://evil.invalid/x)和[伪协议](javascript:alert(1))',
        '',
        '1. 一阶段保持中距诱发突刺',
        '2. 二阶段开场向前翻滚躲花',
        '',
        '| 部位 | 推荐 | 备注 |',
        '| --- | --- | --- |',
        '| 主手 | 名刀月隐 | 居合削韧高 |',
        '| 护符 | 亚历山大碎片 | 战技增伤 15% |',
        '',
        '```text',
        'L2 + R2 -> 纵斩居合（高削韧）',
        '```',
        '安全测试：<img src=x onerror="window.__xssImg=1"><script>window.__xssScript=1</script>',
      ].join('\n');
      res.write(`data: ${JSON.stringify({ type: 'response.reasoning_text.delta', delta: '先读取玩家备忘录中的名刀月隐+10与亚历山大碎片，再核对居合削韧表格。' })}\n\n`);
      res.write(`data: ${JSON.stringify({ type: 'response.output_text.annotation.added', annotation: { type: 'url_citation', url: 'https://example.com/guide_(v1)', title: '名刀月隐配装与削韧数据' } })}\n\n`);
      res.write(`data: ${JSON.stringify({ type: 'response.output_text.annotation.added', annotation: { type: 'url_citation', url: 'https://example.com/guide-2', title: '女武神二阶段翻滚时机' } })}\n\n`);
      res.write(`data: ${JSON.stringify({ type: 'response.output_text.delta', delta: md })}\n\n`);
      res.write(`data: ${JSON.stringify({ type: 'response.completed' })}\n\n`);
      res.end();
      return;
    }
    res.write(`data: ${JSON.stringify({ type: 'response.output_text.annotation.added', annotation: { type: 'url_citation', url: 'https://example.com/general', title: '通用攻略来源' } })}\n\n`);
    res.write(`data: ${JSON.stringify({ type: 'response.output_text.delta', delta: '收到提问，已结合当前记录与攻略来源给出建议。' })}\n\n`);
    res.write(`data: ${JSON.stringify({ type: 'response.completed' })}\n\n`);
    res.end();
    return;
  }

  if (req.url === '/small/chat/completions' || req.url === '/glm/chat/completions') {
    const bodyStr = JSON.stringify(parsed?.messages ?? '');
    const longFiller = bodyStr.includes('SEED_LONG_TURN') ? ('攻略细节说明：' + 'A'.repeat(700)) : '简洁攻略结论：已按当前上下文与摘要作答。';
    res.write(`data: ${JSON.stringify({ choices: [{ delta: { content: longFiller } }], web_search: [{ title: '长对话攻略来源', link: 'https://example.com/long-guide' }] })}\n\n`);
    res.write('data: [DONE]\n\n');
    res.end();
    return;
  }

  res.statusCode = 404;
  res.end('not found');
});

await new Promise(resolve => mockServer.listen(0, '127.0.0.1', resolve));
const mockBaseUrl = `http://127.0.0.1:${mockServer.address().port}`;

let main, companion;
async function reveal(pid, id) {
  const r = spawnSync(firstProgram, ['--reveal', String(hostPid), String(pid)], { windowsHide: true, timeout: 7000 });
  assert.equal(r.status, 0);
  await companion.wait(`location.hash===${JSON.stringify('#companion/' + id)} && !!document.querySelector('.companion-nav button:nth-child(3)')`);
}

try {
  main = await connect('');
  await main.wait(`document.querySelector('.app-shell')?.dataset.hostState==='ready'`);
  companion = await connect('#entry');

  // 1. Companion AI empty-models state
  await reveal(firstPid, fixture.first);
  await companion.click('.companion-nav button:nth-child(3)');
  await companion.wait(`!!document.querySelector('.companion-ai:not([hidden])')`);
  check('Companion AI shows clear no-model warning and disables send when 0 models exist',
    await companion.evaluate(`document.querySelector('.ai-inline-banner.warn')?.textContent.includes('尚未配置大模型') && document.querySelector('.ai-send-btn')?.disabled === true`));

  // 2. Save models in Main Window & verify no-default rule (NEVER silently pick another paid model!)
  const ds = (await main.call('models.save', { name: 'DeepSeek 主力', provider: 'deepseek', model: 'deepseek-flash', baseUrl: `${mockBaseUrl}/deepseek`, contextWindow: 128000, outputReserve: 8192, secret: SECRETS.ds, setDefault: true })).data.saved;
  const glm = (await main.call('models.save', { name: 'GLM 付费备用', provider: 'glm', model: 'glm-4-plus', baseUrl: `${mockBaseUrl}/glm`, contextWindow: 128000, outputReserve: 4096, secret: SECRETS.glm })).data.saved;
  const small = (await main.call('models.save', { name: '小窗口摘要模型', provider: 'glm', model: 'glm-small', baseUrl: `${mockBaseUrl}/small`, contextWindow: 4096, outputReserve: 1024, secret: SECRETS.small })).data.saved;
  const noWeb = (await main.call('models.save', { name: 'DeepSeek 无联网', provider: 'deepseek', model: 'deepseek-chat', baseUrl: `${mockBaseUrl}/deepseek`, contextWindow: 64000, outputReserve: 4096, secret: SECRETS.noWeb })).data.saved;
  const ephem = (await main.call('models.save', { name: '在途删除测试模型', provider: 'deepseek', model: 'deepseek-flash', baseUrl: `${mockBaseUrl}/deepseek`, contextWindow: 128000, outputReserve: 8192, secret: SECRETS.ephemeral })).data.saved;

  const probeNoWeb = await main.call('models.test', { id: noWeb.id });
  const probeDs = await main.call('models.test', { id: ds.id });
  check('models.test classifies DeepSeek deepseek-chat as no_web_search and deepseek-flash as verified',
    probeNoWeb.ok && probeNoWeb.data.status === 'no_web_search' && probeDs.ok && probeDs.data.status === 'verified');

  // Clear default model -> verify Companion AI NEVER silently falls back to GLM!
  await main.call('models.setDefault', { id: '' });
  await companion.wait(`document.querySelector('.ai-inline-banner.warn')?.textContent.includes('当前未设置默认模型')`);
  check('clearing global default forces manual pick in Companion AI instead of silently selecting another paid model',
    await companion.evaluate(`document.querySelector('.ai-model-select')?.value === '' && document.querySelector('.ai-send-btn')?.disabled === true`));

  // Restore default model -> Companion AI updates live!
  await main.call('models.setDefault', { id: ds.id });
  await companion.wait(`document.querySelector('.ai-model-select')?.value === ${JSON.stringify(ds.id)} && !document.querySelector('.ai-inline-banner.warn')`);
  check('restoring global default updates Companion AI selector live', true);

  // 3. Test no_web_search blocking in Companion UI
  await companion.evaluate(`(() => { const s=document.querySelector('.ai-model-select'); Object.getOwnPropertyDescriptor(HTMLSelectElement.prototype,'value').set.call(s,${JSON.stringify(noWeb.id)}); s.dispatchEvent(new Event('change',{bubbles:true})); })()`);
  await companion.wait(`document.querySelector('.ai-inline-banner.warn')?.textContent.includes('不支持对话内联网检索')`);
  check('selecting no_web_search model blocks sending in Companion UI', await companion.evaluate(`document.querySelector('.ai-send-btn')?.disabled === true`));
  // Switch back to ds
  await companion.evaluate(`(() => { const s=document.querySelector('.ai-model-select'); Object.getOwnPropertyDescriptor(HTMLSelectElement.prototype,'value').set.call(s,${JSON.stringify(ds.id)}); s.dispatchEvent(new Event('change',{bubbles:true})); })()`);
  await companion.wait(`!document.querySelector('.ai-inline-banner.warn')`);

  // 4. Test IME composition Enter & Shift+Enter newline & Enter submit on composer!
  await companion.fill('.ai-composer-input', '第一行问题');
  await companion.evaluate(`(() => {
    const ta = document.querySelector('.ai-composer-input');
    ta.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter', isComposing: true, keyCode: 229, bubbles: true, cancelable: true }));
  })()`);
  await pause(150);
  check('IME composing Enter does NOT prematurely submit question', await companion.evaluate(`document.querySelectorAll('.companion-ai .ai-turn').length === 0 && document.querySelector('.ai-composer-input').value === '第一行问题'`));

  await companion.click('.ai-composer-input');
  await companion.send('Input.dispatchKeyEvent', { type: 'keyDown', key: 'Enter', code: 'Enter', modifiers: 8, windowsVirtualKeyCode: 13, text: '\r' });
  await companion.send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Enter', code: 'Enter', modifiers: 8, windowsVirtualKeyCode: 13 });
  await pause(100);
  check('Shift+Enter inserts newline without submitting', await companion.evaluate(`document.querySelectorAll('.companion-ai .ai-turn').length === 0`));

  // 5. Full SafeMarkdown stress test + screenshot (Dark 640x480)
  await companion.fill('.ai-composer-input', 'MARKDOWN_STRESS 完整排版与安全渲染验证');
  await companion.send('Input.dispatchKeyEvent', { type: 'keyDown', key: 'Enter', code: 'Enter', windowsVirtualKeyCode: 13 });
  await companion.send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Enter', code: 'Enter', windowsVirtualKeyCode: 13 });
  await companion.wait(`document.querySelectorAll('.companion-ai .ai-turn.status-completed').length === 1`);
  const mdCheck = await companion.evaluate(`(() => {
    const body = document.querySelector('.companion-ai .md-body');
    return {
      h1: !!body?.querySelector('.md-h1'),
      h2: !!body?.querySelector('.md-h2'),
      h3: !!body?.querySelector('.md-h3'),
      quote: !!body?.querySelector('.md-quote'),
      ul: !!body?.querySelector('ul.md-list'),
      ol: !!body?.querySelector('ol.md-list'),
      table: !!body?.querySelector('table.md-table'),
      codeBlock: !!body?.querySelector('pre.md-code-block'),
      inlineCode: !!body?.querySelector('code'),
      verifiedLinks: body?.querySelectorAll('.md-verified-link').length ?? 0,
      plainLinks: body?.querySelectorAll('.md-plain-link').length ?? 0,
      noStrayParen: !body?.textContent?.includes('伪协议)'),
      noXss: !window.__xssImg && !window.__xssScript && !body?.querySelector('img') && !body?.querySelector('script'),
      noOverflow: document.documentElement.scrollWidth <= window.innerWidth,
      sources: document.querySelectorAll('.companion-ai .ai-source-chip').length,
      reasoningClosed: document.querySelector('details.ai-reasoning')?.open === false,
    };
  })()`);
  check('SafeMarkdown renders H1/H2/H3, blockquote, ul/ol, table, code block, inline code, verified-only links, folded reasoning, zero XSS, zero overflow',
    mdCheck.h1 && mdCheck.h2 && mdCheck.h3 && mdCheck.quote && mdCheck.ul && mdCheck.ol && mdCheck.table &&
    mdCheck.codeBlock && mdCheck.inlineCode && mdCheck.verifiedLinks === 1 && mdCheck.plainLinks === 2 &&
    mdCheck.noStrayParen && mdCheck.noXss && mdCheck.noOverflow && mdCheck.sources === 2 && mdCheck.reasoningClosed);
  await companion.screenshot('audit-companion-ai-dark-640.png');

  // 6. Manual 停止生成 via REAL UI click: Phase A (buffering -> discard) & Phase B (after citation -> keep partial) + 编辑重问
  await companion.fill('.ai-composer-input', 'HOLD_BEFORE_CITE 缓冲期手动停止');
  await companion.click('.ai-send-btn');
  await companion.wait(`document.querySelector('.ai-stage-row')?.textContent.includes('正在联网检索攻略') && document.querySelector('.ai-send-btn')?.textContent.includes('停止生成')`);
  check('buffering phase shows searching stage and hides unverified text',
    await companion.evaluate(`!document.querySelector('.companion-ai').textContent.includes('绝不能在停止后保留')`));
  await companion.click('.ai-send-btn');
  await companion.wait(`document.querySelectorAll('.companion-ai .ai-turn.status-interrupted').length === 1`);
  check('manual stop during buffering discards unverified text and keeps question',
    await companion.evaluate(`(() => {
      const t = document.querySelector('.companion-ai .ai-turn.status-interrupted');
      return t && !t.textContent.includes('绝不能在停止后保留') && !t.querySelector('.md-body') && !!t.querySelector('.ai-turn-error-actions');
    })()`));

  await companion.fill('.ai-composer-input', 'HOLD_AFTER_CITE 来源后手动停止');
  await companion.click('.ai-send-btn');
  await companion.wait(`document.querySelector('.companion-ai').textContent.includes('手动停止前已核验的半截攻略正文')`);
  await companion.click('.ai-send-btn');
  await companion.wait(`document.querySelectorAll('.companion-ai .ai-turn.status-interrupted').length === 2`);
  check('manual stop after citation preserves verified partial text and source chip',
    await companion.evaluate(`(() => {
      const list = document.querySelectorAll('.companion-ai .ai-turn.status-interrupted');
      const second = list[1];
      return second && second.textContent.includes('手动停止前已核验的半截攻略正文') && second.querySelectorAll('.ai-source-chip').length === 1;
    })()`));

  // Click 编辑重问 on the interrupted turn
  await companion.click('.companion-ai .ai-turn.status-interrupted .ai-turn-error-actions .text-button');
  check('点击编辑重问回填原问题并聚焦输入框',
    await companion.evaluate(`document.querySelector('.ai-composer-input')?.value === 'HOLD_BEFORE_CITE 缓冲期手动停止' && document.activeElement === document.querySelector('.ai-composer-input')`));

  // 7. Real UI Conversation Popover: Create, Rename (with IME check), Cancel/Confirm Delete, + Narrow 400x330 Check!
  await companion.click('.ai-subbar-new');
  await companion.wait(`document.querySelector('.ai-conv-trigger-title')?.textContent === '新对话'`);
  await companion.click('.ai-conv-trigger');
  await companion.wait(`document.querySelectorAll('.ai-conv-item').length === 2`);
  await companion.click('.ai-conv-item:first-child button[title="重命名"]');
  await companion.wait(`!!document.querySelector('.ai-conv-rename-form input')`);
  await companion.fill('.ai-conv-rename-form input', 'Boss 配装研究');
  await companion.click('.ai-conv-rename-form button[type="submit"]');
  await companion.wait(`document.querySelector('.ai-conv-trigger-title')?.textContent === 'Boss 配装研究'`);
  check('inline rename updates conversation title via real UI', true);

  // Test minimum supported 400x330 companion viewport with popover open!
  await companion.send('Emulation.setDeviceMetricsOverride', { width: 400, height: 330, deviceScaleFactor: 1, mobile: false });
  await pause(120);
  await companion.screenshot('audit-companion-ai-popover-400.png');
  check('narrow 400x330 Companion AI + open popover has zero horizontal overflow',
    await companion.evaluate(`(() => {
      const pop = document.querySelector('.ai-conv-popover');
      const pr = pop?.getBoundingClientRect();
      return document.documentElement.scrollWidth <= window.innerWidth && pr && pr.right <= window.innerWidth + 1;
    })()`));

  // Cancel delete -> Confirm delete of renamed empty conversation
  await companion.click('.ai-conv-item:first-child button[title="删除对话"]');
  await companion.wait(`!!document.querySelector('.ai-conv-delete-confirm')`);
  await companion.click('.ai-conv-delete-confirm .secondary-button');
  await companion.wait(`!document.querySelector('.ai-conv-delete-confirm') && document.querySelectorAll('.ai-conv-item').length === 2`);
  await companion.click('.ai-conv-item:first-child button[title="删除对话"]');
  await companion.click('.ai-conv-delete-confirm .danger-button');
  await companion.wait(`document.querySelectorAll('.ai-conv-item').length === 1`);
  await companion.click('.ai-conv-trigger'); // close popover
  check('cancel & confirm single-conversation delete work cleanly via Companion UI', true);
  await companion.send('Emulation.clearDeviceMetricsOverride');

  // 8. Companion Passive Mode on AI tab!
  await companion.call('overlay.mode', { interactive: false });
  await companion.wait(`document.querySelector('.companion-shell')?.classList.contains('is-passive')`);
  const passiveAudit = await companion.evaluate(`(() => {
    const hidden = sel => { const el = document.querySelector(sel); return !el || getComputedStyle(el).display === 'none'; };
    return {
      subbarHidden: hidden('.ai-subbar'),
      composerHidden: hidden('.ai-composer'),
      retryHidden: hidden('.ai-turn-error-actions'),
      answerVisible: !!document.querySelector('.companion-ai .md-body'),
    };
  })()`);
  check('Companion passive mode hides subbar/composer/retry while keeping verified AI content readable',
    passiveAudit.subbarHidden && passiveAudit.composerHidden && passiveAudit.retryHidden && passiveAudit.answerVisible);
  await companion.screenshot('audit-companion-ai-passive.png');
  await companion.call('overlay.mode', { interactive: true });
  await companion.wait(`!document.querySelector('.companion-shell')?.classList.contains('is-passive')`);

  // 9. Mid-flight model deletion + cross-game background isolation!
  const ephemConv = (await companion.call('ai.create', { gameId: fixture.first, title: '在途删配置测试', modelConfigId: ephem.id })).data;
  await companion.call('ai.send', { gameId: fixture.first, conversationId: ephemConv.id, question: 'EPHEMERAL_SNAPSHOT 跨游戏与删配置验证', modelConfigId: ephem.id });
  await until(() => typeof ephemeralRelease === 'function', 'ephemeral stream entered');
  // Delete the model config in Main Window AND switch Companion to Game 2 while Game 1's stream is still in-flight!
  await main.call('models.remove', { id: ephem.id });
  await reveal(secondPid, fixture.second);
  ephemeralRelease();
  await until(async () => {
    const t = (await main.call('ai.turns', { gameId: fixture.first, conversationId: ephemConv.id })).data;
    return t.length === 1 && t[0].status === 'completed';
  }, 'ephemeral stream completed on snapshot');
  check('deleting model config mid-flight & switching to Game 2 still completes Game 1 turn on snapshot with zero cross-game leakage',
    (await main.call('ai.conversations', { gameId: fixture.second })).data.length === 0);

  // 10. Game 2: Empty records hint, records_too_large pre-flight stop, and On-Demand Summarization (fail -> retry -> succeed)!
  await companion.click('.companion-nav button:nth-child(3)');
  await companion.wait(`!!document.querySelector('.companion-ai:not([hidden]) .ai-empty-records-hint')`);
  check('Game 2 with zero records shows gentle empty-records hint and still allows questioning',
    await companion.evaluate(`document.querySelector('.ai-empty-records-hint')?.textContent.includes('当前游戏暂无待办或备忘录')`));

  // records_too_large via REAL CEF + WinHTTP (assert ZERO outbound HTTP calls!)
  const hugeId = randomUUID();
  await main.call('records.save', { id: fixture.second, recordId: hugeId, kind: 'memo', title: '超长备忘', body: 'Z'.repeat(14000), completed: false, revision: 0 });
  const obsBeforeHuge = observed.length;
  const hugeSend = await companion.call('ai.send', { gameId: fixture.second, question: '超容测试问题', modelConfigId: small.id });
  await until(async () => {
    const turns = (await main.call('ai.turns', { gameId: fixture.second, conversationId: hugeSend.data.conversation.id })).data;
    return turns.length === 1 && turns[0].status === 'failed';
  }, 'records_too_large failed');
  const hugeTurn = (await main.call('ai.turns', { gameId: fixture.second, conversationId: hugeSend.data.conversation.id })).data[0];
  check('records_too_large stops before sending with ZERO outbound HTTP requests',
    hugeTurn.errorCode === 'records_too_large' && observed.length === obsBeforeHuge);
  await main.call('records.remove', { id: fixture.second, recordId: hugeId, revision: 1 });
  // Retry hugeTurn in-place now that memo is removed -> succeeds!
  await companion.call('ai.retry', { gameId: fixture.second, conversationId: hugeSend.data.conversation.id, turnId: hugeTurn.id, modelConfigId: small.id });
  await until(async () => (await main.call('ai.turns', { gameId: fixture.second, conversationId: hugeSend.data.conversation.id })).data[0].status === 'completed', 'retried turn after shrinking records');
  check('retrying records_too_large turn after removing oversized memo succeeds in-place', true);

  // On-demand summarization via REAL CEF + WinHTTP (seed 4 completed turns that stay under budget, then 5th triggers summary_failed -> retry -> summary success!)
  const longConv = (await companion.call('ai.create', { gameId: fixture.second, title: '长对话摘要验证', modelConfigId: small.id })).data;
  for (let i = 1; i <= 4; i++) {
    await companion.call('ai.send', { gameId: fixture.second, conversationId: longConv.id, question: `SEED_LONG_TURN 第${i}轮：` + 'Q'.repeat(300), modelConfigId: small.id });
    await until(async () => {
      const ts = (await main.call('ai.turns', { gameId: fixture.second, conversationId: longConv.id })).data;
      return ts.length === i && ts[i - 1].status === 'completed';
    }, 'seed long turn ' + i);
  }
  // 5th heavy turn exceeds 4096-1024-1024 net budget -> 1st summary fails!
  await companion.call('ai.send', { gameId: fixture.second, conversationId: longConv.id, question: '第5轮触发摘要失败测试：' + 'R'.repeat(1200), modelConfigId: small.id });
  await until(async () => {
    const ts = (await main.call('ai.turns', { gameId: fixture.second, conversationId: longConv.id })).data;
    return ts.length === 5 && ts[4].status === 'failed';
  }, 'summary_failed');
  const sumFailTurn = (await main.call('ai.turns', { gameId: fixture.second, conversationId: longConv.id })).data[4];
  const convAfterSumFail = (await main.call('ai.conversations', { gameId: fixture.second })).data.find(c => c.id === longConv.id);
  check('on-demand summary failure stops with summary_failed and leaves old summary intact',
    sumFailTurn.errorCode === 'summary_failed' && !convAfterSumFail.hasSummary);

  // Retry 5th turn -> 2nd summary succeeds (web search OFF) -> completes and preserves all 5 raw turns!
  await companion.call('ai.retry', { gameId: fixture.second, conversationId: longConv.id, turnId: sumFailTurn.id, modelConfigId: small.id });
  await until(async () => {
    const ts = (await main.call('ai.turns', { gameId: fixture.second, conversationId: longConv.id })).data;
    return ts.length === 5 && ts[4].status === 'completed';
  }, 'summary succeeded and turn 5 completed');
  const convAfterSumOk = (await main.call('ai.conversations', { gameId: fixture.second })).data.find(c => c.id === longConv.id);
  const lastSummaryReq = observed.filter(r => r.url === '/small/chat/completions' && !r.body?.stream).at(-1);
  check('on-demand summary runs with web search OFF, persists hasSummary, and preserves all 5 raw turns',
    convAfterSumOk.hasSummary && convAfterSumOk.turnCount === 5 && !lastSummaryReq?.body?.tools);

  // 11. Companion Search transparency + single-line bilibili/youtube select in Dark & Light themes at 400x330!
  await companion.click('.companion-nav button:nth-child(2)');
  await companion.wait(`!!document.querySelector('.companion-browser:not([hidden])')`);
  await companion.send('Emulation.setDeviceMetricsOverride', { width: 400, height: 330, deviceScaleFactor: 1, mobile: false });
  await companion.evaluate(`(() => { const s=document.querySelector('.companion-search select'); Object.getOwnPropertyDescriptor(HTMLSelectElement.prototype,'value').set.call(s,'bilibili'); s.dispatchEvent(new Event('change',{bubbles:true})); })()`);
  await pause(120);
  const darkSearchCheck = await companion.evaluate(`(() => {
    const rootBg = getComputedStyle(document.documentElement).backgroundColor;
    const bodyBg = getComputedStyle(document.body).backgroundColor;
    const sel = document.querySelector('.companion-search select');
    const sr = sel.getBoundingClientRect();
    return { rootBg, bodyBg, h: sr.height, noOverflow: document.documentElement.scrollWidth <= window.innerWidth };
  })()`);
  check('Dark Companion Search 400x330 has transparent root/body canvas and single-line bilibili select',
    darkSearchCheck.rootBg === 'rgba(0, 0, 0, 0)' && darkSearchCheck.bodyBg === 'rgba(0, 0, 0, 0)' && darkSearchCheck.h <= 32 && darkSearchCheck.noOverflow);

  // 12. Dark & Light Theme Visual Audit on BOTH Companion and Main Window (TheaterView AI History + ModelConfigs + 390px Narrow)!
  await main.click('.game-title');
  await main.wait(`!!document.querySelector('.theater-right-tabs')`);
  await main.click('.theater-right-tabs button:nth-child(2)');
  await main.wait(`document.querySelectorAll('.theater-ai-conv-tab').length >= 1`);
  await main.screenshot('audit-theater-ai-dark-1280.png');
  check('Main Window Dark TheaterView AI History has zero horizontal overflow',
    await main.evaluate(`document.documentElement.scrollWidth <= window.innerWidth`));

  // Narrow Main Window 390x720 TheaterView AI History
  await main.send('Emulation.setDeviceMetricsOverride', { width: 390, height: 720, deviceScaleFactor: 1, mobile: false });
  await pause(120);
  await main.screenshot('audit-theater-ai-narrow-390.png');
  check('Main Window Narrow 390x720 TheaterView AI History fits with zero horizontal overflow',
    await main.evaluate(`document.documentElement.scrollWidth <= window.innerWidth`));
  await main.send('Emulation.clearDeviceMetricsOverride');

  // Switch BOTH Main Window & Companion to Light theme!
  await main.evaluate(`(() => {
    localStorage.setItem('xin-gamemate-ui-prefs', JSON.stringify({ mainTheme: 'light', companionTheme: 'light', onboardingDone: true }));
    window.dispatchEvent(new StorageEvent('storage', { key: 'xin-gamemate-ui-prefs', newValue: localStorage.getItem('xin-gamemate-ui-prefs') }));
    document.documentElement.setAttribute('data-theme', 'light');
  })()`);
  await companion.evaluate(`document.documentElement.setAttribute('data-theme', 'light')`);
  await pause(150);

  // Light theme Companion Search 400x330
  const lightSearchCheck = await companion.evaluate(`(() => ({
    theme: document.documentElement.getAttribute('data-theme'),
    rootBg: getComputedStyle(document.documentElement).backgroundColor,
    bodyBg: getComputedStyle(document.body).backgroundColor,
    selH: document.querySelector('.companion-search select').getBoundingClientRect().height,
  }))()`);
  check('Light Companion Search 400x330 keeps transparent canvas and single-line bilibili select',
    lightSearchCheck.theme === 'light' && lightSearchCheck.rootBg === 'rgba(0, 0, 0, 0)' &&
    lightSearchCheck.bodyBg === 'rgba(0, 0, 0, 0)' && lightSearchCheck.selH <= 32);
  await companion.screenshot('audit-companion-search-light-400.png');

  // Light theme Companion AI 640x480 on Game 1 (select the MARKDOWN_STRESS conversation to verify light table/code/quote contrast!)
  await companion.send('Emulation.clearDeviceMetricsOverride');
  await reveal(firstPid, fixture.first);
  await companion.click('.companion-nav button:nth-child(3)');
  await companion.wait(`!!document.querySelector('.companion-ai:not([hidden]) .ai-conv-trigger')`);
  await companion.click('.ai-conv-trigger');
  await companion.wait(`document.querySelectorAll('.ai-conv-item').length >= 2`);
  await companion.click('.ai-conv-item:nth-child(2) .ai-conv-select');
  await companion.wait(`!!document.querySelector('.companion-ai:not([hidden]) .md-table')`);
  await companion.screenshot('audit-companion-ai-light-640.png');

  // Light theme Main Window TheaterView AI History (select MARKDOWN_STRESS tab to verify light-mode Markdown + summary on Game 2!)
  await main.click('.theater-ai-conv-tab:nth-child(2)');
  await main.wait(`!!document.querySelector('.theater-ai-history .md-table')`);
  await main.screenshot('audit-theater-ai-light-1280.png');
  await main.click('.theater-back');
  await main.wait(`!document.querySelector('.theater-view')`);
  // Open Game 2 TheaterView AI History to verify summary notice banner renders cleanly in Main Window!
  await main.click('button[aria-label="查看详情：空记录游戏测试"]');
  await main.wait(`!!document.querySelector('.theater-right-tabs')`);
  await main.click('.theater-right-tabs button:nth-child(2)');
  await main.wait(`!!document.querySelector('.theater-ai-history .ai-summary-notice')`);
  check('Main Window AI History displays summary notice banner while showing all 5 raw turns',
    await main.evaluate(`document.querySelectorAll('.theater-ai-history .ai-turn').length === 5 && document.querySelector('.theater-ai-history .ai-summary-notice')?.textContent.includes('摘要')`));
  await main.click('.theater-back');
  await main.wait(`!document.querySelector('.theater-view')`);
  await main.click('button[title="模型配置"]');
  await main.wait(`document.querySelectorAll('.model-row').length >= 4`);
  await main.screenshot('audit-models-light-1280.png');
  check('Light theme Main Window Model Configurations renders cleanly with zero overflow',
    await main.evaluate(`document.documentElement.scrollWidth <= window.innerWidth`));

  // Zero secrets leaked anywhere
  const sqliteBytes = await readFile(path.join(profile, 'library.sqlite3'));
  const hostLog = await readFile(path.join(profile, 'logs/host.log'), 'utf8');
  for (const [k, s] of Object.entries(SECRETS)) {
    check(`Zero plaintext secret in SQLite (${k})`, !sqliteBytes.includes(Buffer.from(s)));
    check(`Zero plaintext secret in host.log (${k})`, !hostLog.includes(s));
  }
  check('Full deep audit produced ZERO uncaught UI exceptions', clients.every(c => c.exceptions.length === 0));

  await writeFile(path.join(output, 'audit-results.json'), JSON.stringify({ verifiedAt: new Date().toISOString(), count: checks.length, checks }, null, 2));
  await main.call('app.quit');
  console.log(`audit: ${checks.length} deep end-to-end checks passed`);
} catch (error) {
  await main?.screenshot('audit-main-failure.png').catch(() => {});
  await companion?.screenshot('audit-companion-failure.png').catch(() => {});
  await writeFile(path.join(output, 'audit-failure.json'), JSON.stringify({ error: error.stack, checks }, null, 2));
  throw error;
} finally {
  for (const r of heldStreams) { try { r.end(); } catch {} }
  mockServer.close();
  for (const c of clients) {
    c.socket.close();
    for (const t of c.pending.values()) clearTimeout(t.timer);
  }
}
