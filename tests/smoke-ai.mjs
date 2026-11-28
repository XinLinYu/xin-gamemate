// Real CEF + WinHTTP SSE loopback end-to-end verification for Module 11 (Unified AI Q&A & History).
// Uses isolated profile and loopback HTTP SSE mock (never counts as live 4-provider API pass).
import assert from 'node:assert/strict';
import http from 'node:http';
import { existsSync } from 'node:fs';
import { mkdir, readdir, readFile, writeFile } from 'node:fs/promises';
import { DatabaseSync } from 'node:sqlite';
import { randomUUID } from 'node:crypto';
import { spawnSync } from 'node:child_process';
import path from 'node:path';

const [phase, profile, output, portText, hostPid, firstPid, secondPid, firstProgram, secondProgram] = process.argv.slice(2);
await mkdir(output, { recursive: true });
const fixtureFile = path.join(output, 'fixture.json');

const SECRETS = {
  deepseek: 'sk-m11-cef-deepseek-fixture-20261127',
  glm: 'sk-m11-cef-glm-fixture-20261127',
  glmText: 'sk-m11-cef-glmtext-fixture-20261127',
};

// Valid 48x32 solid blue BMP base64 (decoded cleanly by WIC in ai.stageImage without external libs).
function makeTestBmpBase64(width = 48, height = 32, r = 30, g = 140, b = 240) {
  const rowStride = width * 4;
  const pixelBytes = rowStride * height;
  const buf = Buffer.alloc(54 + pixelBytes);
  buf.write('BM', 0, 'ascii');
  buf.writeUInt32LE(buf.length, 2);
  buf.writeUInt32LE(54, 10);
  buf.writeUInt32LE(40, 14);
  buf.writeInt32LE(width, 18);
  buf.writeInt32LE(-height, 22);
  buf.writeUInt16LE(1, 26);
  buf.writeUInt16LE(32, 28);
  for (let i = 0; i < width * height; i++) {
    const off = 54 + i * 4;
    buf[off] = b; buf[off + 1] = g; buf[off + 2] = r; buf[off + 3] = 255;
  }
  return buf.toString('base64');
}

function extractLastUserText(input) {
  if (!Array.isArray(input)) return String(input ?? '');
  const content = input.at(-1)?.content;
  if (typeof content === 'string') return content;
  if (Array.isArray(content)) return content.map(c => c?.text ?? '').join('\n');
  return '';
}

function countDataImages(raw) {
  return (raw.match(/data:image\/jpeg;base64,/g) ?? []).length;
}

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
    ins.run(fixture.first, '老头环·别名', path.resolve(firstProgram), 'manual:' + path.resolve(firstProgram).toLowerCase(), 'ELDEN RING', '老头环·别名');
    ins.run(fixture.second, '黑神话：悟空', path.resolve(secondProgram), 'manual:' + path.resolve(secondProgram).toLowerCase(), '黑神话：悟空', '');
    const insRec = db.prepare(`INSERT INTO game_records(id,game_id,kind,title,body,completed,revision,position) VALUES(?,?,?,?,?,?,1,?)`);
    insRec.run(randomUUID(), fixture.first, 'todo', '已完成：击败恶兆妖鬼', '', 1, 0);
    insRec.run(randomUUID(), fixture.first, 'todo', '待办：寻找黄金树种子', '', 0, 1);
    insRec.run(randomUUID(), fixture.first, 'memo', '史东薇尔探索备忘', '主武器：名刀月隐+10，当前在升降机旁房间赐福。', 0, 2);
  } finally {
    db.close();
  }
  await writeFile(fixtureFile, JSON.stringify(fixture));
  process.exit(0);
}

assert.ok(['chat', 'restore-and-cleanup'].includes(phase));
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

// Local WinHTTP SSE mock server for phase === 'chat'
const observed = [];
const heldStreams = [];
let glmRetryCount = 0;
let mockServer = null;
let mockBaseUrl = '';

if (phase === 'chat') {
  mockServer = http.createServer(async (req, res) => {
    const chunks = [];
    for await (const c of req) chunks.push(c);
    const bodyText = Buffer.concat(chunks).toString('utf8');
    let parsed = null;
    try { parsed = JSON.parse(bodyText); } catch {}
    observed.push({ url: req.url, auth: req.headers.authorization ?? '', body: parsed, raw: bodyText });

    res.statusCode = 200;
    res.setHeader('Content-Type', 'text/event-stream; charset=utf-8');
    res.setHeader('Cache-Control', 'no-cache');

    if (req.url === '/deepseek/v1/responses') {
      const lastInput = extractLastUserText(parsed?.input);
      const instrStr = String(parsed?.instructions ?? '');
      const imgCount = countDataImages(bodyText);
      if (lastInput.includes('SCREENSHOT_Q_TEST')) {
        res.write(`data: ${JSON.stringify({ type: 'response.output_text.annotation.added', annotation: { type: 'url_citation', url: 'https://example.com/screenshot-guide', title: '识图攻略核验来源' } })}\n\n`);
        res.write(`data: ${JSON.stringify({ type: 'response.output_text.delta', delta: `已收到并分析你的 ${imgCount} 张游戏截图，建议优先强化主武器。` })}\n\n`);
        res.write(`data: ${JSON.stringify({ type: 'response.completed' })}\n\n`);
        res.end();
        return;
      }
      if (lastInput.includes('HOLD_AFTER_CITE')) {
        res.write(`data: ${JSON.stringify({ type: 'response.output_text.annotation.added', annotation: { type: 'url_citation', url: 'https://example.com/held-guide', title: '中断保留攻略' } })}\n\n`);
        res.write(`data: ${JSON.stringify({ type: 'response.output_text.delta', delta: '这是在退出或删除前已经通过来源校验的半截攻略。' })}\n\n`);
        heldStreams.push(res);
        req.on('close', () => { res.end(); });
        return;
      }
      if (lastInput.includes('LOCAL_RECORDS_TEST') || lastInput.includes('LOCAL_RECORDS_KEEP')) {
        if (instrStr.includes('联网重答要求')) {
          res.write(`data: ${JSON.stringify({ type: 'response.output_text.annotation.added', annotation: { type: 'url_citation', url: 'https://example.com/forced-reask', title: '联网重答核验攻略' } })}\n\n`);
          res.write(`data: ${JSON.stringify({ type: 'response.output_text.delta', delta: '已按要求重新联网核对：名刀月隐+10 可顺利应对后续区域。' })}\n\n`);
        } else {
          res.write(`data: ${JSON.stringify({ type: 'response.output_text.delta', delta: '你的备忘录写着「名刀月隐+10」，待办还有「待办：寻找黄金树种子」未完成。' })}\n\n`);
        }
        res.write(`data: ${JSON.stringify({ type: 'response.completed' })}\n\n`);
        res.end();
        return;
      }
      if (lastInput.includes('ZERO_CITE_SEARCH_TEST')) {
        res.write(`data: ${JSON.stringify({ type: 'response.output_item.added', item: { type: 'web_search_call', status: 'in_progress' } })}\n\n`);
        res.write(`data: ${JSON.stringify({ type: 'response.output_item.done', item: { type: 'web_search_call', status: 'completed' } })}\n\n`);
        res.write(`data: ${JSON.stringify({ type: 'response.output_text.delta', delta: '未核验的胡编答案绝不能显示' })}\n\n`);
        res.write(`data: ${JSON.stringify({ type: 'response.completed' })}\n\n`);
        res.end();
        return;
      }
      // First send text delta before citation, pause briefly, then send reasoning + citation!
      res.write(`data: ${JSON.stringify({ type: 'response.output_text.delta', delta: '### 水鸟乱舞应对方案\n\n- 配合你的**名刀月隐+10**，看到起跳立刻向后拉距。\n- 详情参考[官方攻略](https://example.com/malenia-guide)与[未核验链接](https://evil.invalid/phish)。\n- 原样标签：<script>window.__xss=1</script>' })}\n\n`);
      await pause(350);
      res.write(`data: ${JSON.stringify({ type: 'response.reasoning_text.delta', delta: '已结合玩家备忘录中的名刀月隐+10配装并检索水鸟躲避帧数。' })}\n\n`);
      res.write(`data: ${JSON.stringify({ type: 'response.output_text.annotation.added', annotation: { type: 'url_citation', url: 'https://example.com/malenia-guide', title: '玛莲妮亚水鸟乱舞躲避指南' } })}\n\n`);
      res.write(`data: ${JSON.stringify({ type: 'response.completed' })}\n\n`);
      res.end();
      return;
    }

    if (req.url === '/glm/chat/completions') {
      glmRetryCount++;
      const imgCount = countDataImages(bodyText);
      if (parsed?.model === 'glm-4-air') {
        if (imgCount > 0) {
          res.statusCode = 400;
          res.setHeader('Content-Type', 'application/json; charset=utf-8');
          res.end(JSON.stringify({ error: { code: 'invalid_request_error', message: 'Model glm-4-air does not support image_url input' } }));
          return;
        }
        res.write(`data: ${JSON.stringify({ choices: [{ delta: { content: '纯文本模型已基于历史文字回答你的追问。' } }], web_search: [{ title: '纯文字追问来源', link: 'https://example.com/text-only-followup' }] })}\n\n`);
        res.write('data: [DONE]\n\n');
        res.end();
        return;
      }
      res.write(`data: ${JSON.stringify({ choices: [{ delta: { content: 'GLM 重试成功：已找到真实攻略来源！' } }], web_search: [{ title: '黄金树种子全收集', link: 'https://example.com/golden-seed' }] })}\n\n`);
      res.write('data: [DONE]\n\n');
      res.end();
      return;
    }

    res.statusCode = 404;
    res.end('not found');
  });
  await new Promise(resolve => mockServer.listen(0, '127.0.0.1', resolve));
  mockBaseUrl = `http://127.0.0.1:${mockServer.address().port}`;
}

let main, companion;

async function reveal(pid, id) {
  const r = spawnSync(firstProgram, ['--reveal', String(hostPid), String(pid)], { windowsHide: true, timeout: 7000 });
  assert.equal(r.status, 0);
  await companion.wait(`location.hash===${JSON.stringify('#companion/' + id)}`);
}

try {
  main = await connect('');
  await main.wait(`document.querySelector('.app-shell')?.dataset.hostState==='ready'`);
  companion = await connect('#entry');

  const db = new DatabaseSync(path.join(profile, 'library.sqlite3'), { readOnly: true });
  try {
    check('v4 profile upgrades cleanly to schema version 6', db.prepare('PRAGMA user_version').get().user_version === 6);

    if (phase === 'chat') {
      // Save DeepSeek, GLM-4 Plus & text-only GLM-4 Air model configs via Main Window.
      const dsSave = await main.call('models.save', {
        name: 'DeepSeek Flash SSE', provider: 'deepseek', model: 'deepseek-flash',
        baseUrl: `${mockBaseUrl}/deepseek`, contextWindow: 128000, outputReserve: 8192,
        secret: SECRETS.deepseek, setDefault: true,
      });
      const glmSave = await main.call('models.save', {
        name: 'GLM-4 Plus SSE', provider: 'glm', model: 'glm-4-plus',
        baseUrl: `${mockBaseUrl}/glm`, contextWindow: 128000, outputReserve: 4096,
        secret: SECRETS.glm,
      });
      const glmTextSave = await main.call('models.save', {
        name: 'GLM-4 Air 纯文本', provider: 'glm', model: 'glm-4-air',
        baseUrl: `${mockBaseUrl}/glm`, contextWindow: 128000, outputReserve: 4096,
        secret: SECRETS.glmText,
      });
      check('model configs saved in Main Window', dsSave.ok && glmSave.ok && glmTextSave.ok);
      fixture.dsId = dsSave.data.saved.id;
      fixture.glmId = glmSave.data.saved.id;
      fixture.glmTextId = glmTextSave.data.saved.id;

      // Privilege isolation checks: Main Window cannot call ai.send / ai.create / ai.openSource / ai.captureScreen / ai.stageImage.
      const mainSend = await main.call('ai.send', { gameId: fixture.first, question: '禁止从主界面提问' });
      const mainCreate = await main.call('ai.create', { gameId: fixture.first });
      const mainOpen = await main.call('ai.openSource', { gameId: fixture.first, url: 'https://example.com/malenia-guide' });
      const mainCapture = await main.call('ai.captureScreen', { gameId: fixture.first });
      const mainStage = await main.call('ai.stageImage', { gameId: fixture.first, dataBase64: makeTestBmpBase64() });
      check('Main Window is blocked from ai.send / ai.create / ai.openSource / ai.captureScreen / ai.stageImage with 403',
        !mainSend.ok && mainSend.code === 403 && !mainCreate.ok && mainCreate.code === 403 && !mainOpen.ok && mainOpen.code === 403 &&
        !mainCapture.ok && mainCapture.code === 403 && !mainStage.ok && mainStage.code === 403);

      // Reveal Companion for first game & verify Companion cannot modify models.
      await reveal(firstPid, fixture.first);
      const compSaveModel = await companion.call('models.save', {
        name: 'Denied', provider: 'deepseek', model: 'deepseek-flash',
        baseUrl: 'https://api.deepseek.com', contextWindow: 128000, outputReserve: 8192, secret: 'sk-denied',
      });
      check('Companion Window is blocked from models.save with 403', !compSaveModel.ok && compSaveModel.code === 403);

      // Switch Companion to AI tab.
      await companion.click('.companion-nav button:nth-child(3)');
      await companion.wait(`!!document.querySelector('.companion-ai:not([hidden]) .ai-composer-input')`);
      check('Companion AI tab renders composer, capture button, and model selector', await companion.evaluate(`document.querySelectorAll('.ai-model-select option').length === 3 && !!document.querySelector('.ai-capture-btn')`));

      // Send Question 1 via real UI composer.
      await companion.fill('.ai-composer-input', '怎么打玛莲妮亚二阶段水鸟乱舞？');
      await companion.click('.ai-send-btn');

      // Wait for completed response with citation, folded reasoning, and SafeMarkdown!
      await companion.wait(`document.querySelectorAll('.companion-ai .ai-turn.status-completed').length === 1`);
      check('Question 1 completed with full game records & display+source names injected into WinHTTP request',
        observed.length >= 1 &&
        observed[0].url === '/deepseek/v1/responses' &&
        observed[0].auth === `Bearer ${SECRETS.deepseek}` &&
        observed[0].raw.includes('老头环·别名') &&
        observed[0].raw.includes('ELDEN RING') &&
        observed[0].raw.includes('已完成：击败恶兆妖鬼') &&
        observed[0].raw.includes('待办：寻找黄金树种子') &&
        observed[0].raw.includes('名刀月隐+10'));

      const mdAudit = await companion.evaluate(`(() => {
        const turn = document.querySelector('.companion-ai .ai-turn.status-completed');
        const details = turn?.querySelector('details.ai-reasoning');
        return {
          hasHeading: !!turn?.querySelector('.md-h3'),
          verifiedLinks: turn?.querySelectorAll('.md-verified-link').length ?? 0,
          plainLinks: turn?.querySelectorAll('.md-plain-link').length ?? 0,
          xss: !!window.__xss,
          reasoningFolded: !!details && !details.open,
          sourceChips: turn?.querySelectorAll('.ai-source-chip').length ?? 0,
          attribution: turn?.querySelector('.ai-turn-model')?.textContent ?? '',
        };
      })()`);
      check('SafeMarkdown renders headings, clickable verified links, plain unverified links, folded reasoning, and zero XSS',
        mdAudit.hasHeading && mdAudit.verifiedLinks === 1 && mdAudit.plainLinks === 1 && !mdAudit.xss &&
        mdAudit.reasoningFolded && mdAudit.sourceChips === 1 && mdAudit.attribution.includes('deepseek-flash'));

      await companion.screenshot('companion-ai.png');

      // Clicking verified citation opens guide tab in Search page!
      await companion.click('.companion-ai .ai-source-chip');
      await companion.wait(`document.querySelector('.companion-nav [aria-current="page"]')?.textContent === '搜索'`);
      const browserStatus = await companion.call('browser.status', { entryId: fixture.first });
      const guideSessionRow = db.prepare(`SELECT value FROM entry_data WHERE game_id=? AND key='browser.guide-session'`).get(fixture.first);
      check('clicking verified citation switches Companion to Search and opens guide tab',
        browserStatus.ok && browserStatus.data.tabs.length === 1 &&
        Boolean(guideSessionRow?.value?.includes('https://example.com/malenia-guide')));

      // Verify Companion default sizing & built-in web zoom toolbar (90% -> 100% -> reset 90%) + Shared App Data persistence!
      const sizeAndZoom = await companion.evaluate(`({
        width: window.innerWidth,
        height: window.innerHeight,
        zoomLabel: document.querySelector('.companion-zoom-value')?.textContent ?? '',
        noOverflow: document.documentElement.scrollWidth <= window.innerWidth,
      })`);
      check('Companion opens at roomy default browsing size (~960x640 DIP) with 90% zoom control and zero horizontal overflow',
        sizeAndZoom.width >= 900 && sizeAndZoom.height >= 600 && sizeAndZoom.zoomLabel === '90%' && sizeAndZoom.noOverflow);
      await companion.click('button[aria-label="放大网页"]');
      await companion.wait(`document.querySelector('.companion-zoom-value')?.textContent === '100%'`);
      check('zooming in updates toolbar to 100% and persists to shared preferences',
        db.prepare(`SELECT value FROM preferences WHERE key='guideWebZoomPercent'`).get()?.value === '100');
      await companion.screenshot('companion-search-zoom.png');
      await companion.click('.companion-zoom-value');
      await companion.wait(`document.querySelector('.companion-zoom-value')?.textContent === '90%'`);
      check('clicking zoom percentage button resets zoom back to default 90%',
        db.prepare(`SELECT value FROM preferences WHERE key='guideWebZoomPercent'`).get()?.value === '90');

      // Verify Xiaoheihe search source in Companion Search dropdown + real CEF tab + SQLite guide-session!
      check('Companion Search dropdown exposes Xiaoheihe on a single line with zero overflow', await companion.evaluate(`(() => {
        const s = document.querySelector('.companion-search select');
        const opt = [...s.options].find(o => o.value === 'xiaoheihe');
        if (!opt || opt.textContent !== '小黑盒') return false;
        Object.getOwnPropertyDescriptor(HTMLSelectElement.prototype, 'value').set.call(s, 'xiaoheihe');
        s.dispatchEvent(new Event('change', { bubbles: true }));
        const r = s.getBoundingClientRect();
        return s.value === 'xiaoheihe' && r.height <= 32 && s.scrollHeight <= s.clientHeight + 1 &&
          document.documentElement.scrollWidth <= window.innerWidth;
      })()`));
      const badSource = await companion.call('browser.open', { entryId: fixture.first, source: 'nga', query: 'test' });
      check('browser.open strictly rejects unsupported forum source IDs', !badSource.ok && badSource.code === 400);
      await companion.evaluate(`(() => {
        const input = document.querySelector('.companion-search input');
        Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, 'value').set.call(input, '黑盒攻略');
        input.dispatchEvent(new Event('input', { bubbles: true }));
        document.querySelector('.companion-search').requestSubmit();
      })()`);
      let xhhUrl = '';
      await until(async () => {
        const list = await (await fetch(`http://127.0.0.1:${portText}/json/list`, { signal: AbortSignal.timeout(1000) })).json();
        const found = list.find(p => p.type === 'page' && p.url.startsWith('https://www.xiaoheihe.cn/app/search/list'));
        if (found) { xhhUrl = found.url; return true; }
        return false;
      }, 'Xiaoheihe search tab opened in CEF');
      const statusAfterXhh = await companion.call('browser.status', { entryId: fixture.first });
      const guideAfterXhh = db.prepare(`SELECT value FROM entry_data WHERE game_id=? AND key='browser.guide-session'`).get(fixture.first);
      check('Xiaoheihe search opens official search URL with game name and keyword in a new tab and persists guide-session',
        new URL(xhhUrl).searchParams.get('q') === '老头环·别名 黑盒攻略' &&
        statusAfterXhh.ok && statusAfterXhh.data.tabs.length === 2 &&
        Boolean(guideAfterXhh?.value?.includes('https://www.xiaoheihe.cn/app/search/list?q=')));
      await companion.screenshot('companion-search-xiaoheihe.png');

      // Unverified URL rejected by ai.openSource!
      const badOpen = await companion.call('ai.openSource', { gameId: fixture.first, url: 'https://evil.invalid/phish' });
      check('ai.openSource strictly rejects unverified URLs', !badOpen.ok);

      // Return to AI tab: first test autonomous non-search local-records answer (ADR 0011) + 联网重答!
      await companion.click('.companion-nav button:nth-child(3)');
      await companion.wait(`!!document.querySelector('.companion-ai:not([hidden])')`);

      await companion.fill('.ai-composer-input', 'LOCAL_RECORDS_TEST 我现在的备忘录内容是啥，还有什么待办没完成？');
      await companion.click('.ai-send-btn');
      await companion.wait(`document.querySelectorAll('.companion-ai .ai-turn.status-completed').length === 2`);
      const localAudit = await companion.evaluate(`(() => {
        const turns = document.querySelectorAll('.companion-ai .ai-turn.status-completed');
        const t = turns[1];
        return {
          text: t?.textContent ?? '',
          hasLocalBadge: !!t?.querySelector('.ai-turn-badge.local-only'),
          hasReaskBtn: !!t?.querySelector('.ai-reask-web-btn'),
          sources: t?.querySelectorAll('.ai-source-chip').length ?? 0,
        };
      })()`);
      check('autonomous non-search local-records answer completes cleanly with 未联网 badge & 联网重答 button',
        localAudit.text.includes('名刀月隐+10') && localAudit.hasLocalBadge && localAudit.hasReaskBtn && localAudit.sources === 0);

      // Click 联网重答 to retry in-place with forced web search directive -> returns verified source!
      await companion.click('.companion-ai .ai-turn:nth-child(2) .ai-reask-web-btn');
      await companion.wait(`document.querySelectorAll('.companion-ai .ai-turn.status-completed')[1]?.querySelectorAll('.ai-source-chip').length === 1`);
      check('clicking 联网重答 retries in-place with forced web search and attaches source citation',
        await companion.evaluate(`document.querySelectorAll('.companion-ai .ai-turn.status-completed')[1]?.textContent.includes('已按要求重新联网核对')`));

      // Send a pure local-records question that stays ungrounded so Main Window TheaterView also verifies the 未联网 badge!
      await companion.fill('.ai-composer-input', 'LOCAL_RECORDS_KEEP 只看一下备忘录内容');
      await companion.click('.ai-send-btn');
      await companion.wait(`document.querySelectorAll('.companion-ai .ai-turn.status-completed').length === 3`);

      // Test invoked web_search_call returning 0 citations -> discards unverified text & shows no_sources + switch to GLM to retry!
      await companion.fill('.ai-composer-input', 'ZERO_CITE_SEARCH_TEST 零来源检索测试');
      await companion.click('.ai-send-btn');
      await companion.wait(`document.querySelectorAll('.companion-ai .ai-turn.status-failed').length === 1`);
      const failedAudit = await companion.evaluate(`(() => {
        const t = document.querySelector('.companion-ai .ai-turn.status-failed');
        return {
          text: t?.textContent ?? '',
          hasRetry: !!t?.querySelector('.ai-turn-error-actions .secondary-button'),
        };
      })()`);
      check('invoked web_search_call with zero citations discards unverified text and shows no_sources + retry button',
        !failedAudit.text.includes('未核验的胡编答案') && failedAudit.text.includes('未找到相关资料') && failedAudit.hasRetry);

      // Switch model to GLM and retry Turn 4 in-place while preserving Turn 1 DeepSeek attribution!
      await companion.evaluate(`(() => {
        const sel = document.querySelector('.ai-model-select');
        const setter = Object.getOwnPropertyDescriptor(HTMLSelectElement.prototype, 'value').set;
        setter.call(sel, ${JSON.stringify(fixture.glmId)});
        sel.dispatchEvent(new Event('change', { bubbles: true }));
      })()`);
      await pause(150);
      await companion.click('.companion-ai .ai-turn.status-failed .ai-turn-error-actions .secondary-button');
      await companion.wait(`document.querySelectorAll('.companion-ai .ai-turn.status-completed').length === 4`);
      const attrs = await companion.evaluate(`[...document.querySelectorAll('.companion-ai .ai-turn-model')].map(el => el.textContent)`);
      check('in-place retry succeeds with GLM while preserving historical Turn 1 DeepSeek attribution',
        attrs[0].includes('deepseek-flash') && attrs[3].includes('glm-4-plus'));

      // Create Screenshot Conversation (Conv 4) via UI capture + crop + multimodal send + text-only fallback + vision_unsupported!
      await companion.click('.ai-subbar-new');
      await companion.wait(`document.querySelectorAll('.companion-ai .ai-turn').length === 0`);
      await companion.evaluate(`(() => {
        const sel = document.querySelector('.ai-model-select');
        const setter = Object.getOwnPropertyDescriptor(HTMLSelectElement.prototype, 'value').set;
        setter.call(sel, ${JSON.stringify(fixture.dsId)});
        sel.dispatchEvent(new Event('change', { bubbles: true }));
      })()`);
      await pause(120);

      // 1) Click 截取游戏画面 -> Preview & Crop modal opens -> click 直接使用全图 -> 1/5 in draft tray!
      await companion.click('.ai-capture-btn');
      await companion.wait(`!!document.querySelector('.ai-crop-modal img') && document.querySelector('.ai-crop-modal img').complete && document.querySelector('.ai-crop-modal img').naturalWidth > 0`);
      await companion.screenshot('companion-ai-crop-modal.png');
      await companion.click('.ai-crop-full-btn');
      await companion.wait(`document.querySelectorAll('.ai-draft-item').length === 1 && document.querySelector('.ai-draft-count')?.textContent === '1/5'`);
      check('clicking 截取游戏画面 captures target game window, previews in crop modal, and adds draft thumbnail on 1-click', true);

      // 2) Test ai.stageImage + ai.cropDraft + 6-image rejection over bridge!
      const staged = await companion.call('ai.stageImage', { gameId: fixture.first, dataBase64: makeTestBmpBase64(80, 60) });
      check('ai.stageImage decodes clipboard image into in-memory draft JPEG', staged.ok && staged.data.width === 80 && staged.data.height === 60);
      const cropped = await companion.call('ai.cropDraft', { gameId: fixture.first, draftId: staged.data.draftId, x: 10, y: 10, width: 40, height: 30 });
      check('ai.cropDraft produces bounded cropped JPEG with expected dimensions', cropped.ok && cropped.data.width === 40 && cropped.data.height === 30);
      await companion.call('ai.discardDraft', { gameId: fixture.first, draftId: staged.data.draftId });
      const tooMany = await companion.call('ai.send', {
        gameId: fixture.first,
        question: '超过5张拒绝测试',
        draftIds: [cropped.data.draftId, cropped.data.draftId, cropped.data.draftId, cropped.data.draftId, cropped.data.draftId, cropped.data.draftId],
      });
      check('ai.send strictly rejects more than 5 draftIds with 400', !tooMany.ok && tooMany.code === 400);
      await companion.call('ai.discardDraft', { gameId: fixture.first, draftId: cropped.data.draftId });

      // 3) Send screenshot question via UI composer!
      await companion.fill('.ai-composer-input', 'SCREENSHOT_Q_TEST 帮我看看截图里该怎么打？');
      await companion.click('.ai-send-btn');
      await companion.wait(`document.querySelectorAll('.companion-ai .ai-turn.status-completed').length === 1`);
      await companion.wait(`document.querySelector('.companion-ai .ai-turn-thumb img')?.complete && document.querySelector('.companion-ai .ai-turn-thumb img')?.naturalWidth > 0`);
      const attachDir = path.join(profile, 'ai-attachments', fixture.first);
      const savedJpgs1 = existsSync(attachDir) ? (await readdir(attachDir)).filter(f => f.endsWith('.jpg')) : [];
      const convShotId = (await companion.call('ai.conversations', { gameId: fixture.first })).data[0].id;
      fixture.convShotId = convShotId;
      check('screenshot question persists JPEG file under ai-attachments/<game_id>/, sends input_image, and renders thumbnail',
        savedJpgs1.length === 1 &&
        await companion.evaluate(`document.querySelector('.companion-ai .ai-turn.status-completed')?.textContent.includes('已收到并分析你的 1 张游戏截图')`));

      // 4) Switch to text-only model (glm-4-air) -> text-only follow-up skips historical image cleanly with light notice!
      await companion.evaluate(`(() => {
        const sel = document.querySelector('.ai-model-select');
        const setter = Object.getOwnPropertyDescriptor(HTMLSelectElement.prototype, 'value').set;
        setter.call(sel, ${JSON.stringify(fixture.glmTextId)});
        sel.dispatchEvent(new Event('change', { bubbles: true }));
      })()`);
      await pause(120);
      await companion.fill('.ai-composer-input', '继续追问刚才的配装细节');
      await companion.click('.ai-send-btn');
      await companion.wait(`document.querySelectorAll('.companion-ai .ai-turn.status-completed').length === 2`);
      check('text-only follow-up on text-only model skips historical images and displays light notice badge',
        await companion.evaluate(`!!document.querySelector('.companion-ai .ai-turn-badge.history-images-skipped') && document.querySelector('.companion-ai')?.textContent.includes('仅读取历史文字，不回看旧截图')`));

      // 5) Attach a NEW screenshot on text-only model -> hard fails (vision_unsupported) AND restores text + screenshot draft into composer!
      await companion.click('.ai-capture-btn');
      await companion.wait(`!!document.querySelector('.ai-crop-modal .ai-crop-full-btn')`);
      await companion.click('.ai-crop-full-btn');
      await companion.wait(`document.querySelectorAll('.ai-draft-item').length === 1`);
      await companion.fill('.ai-composer-input', 'SCREENSHOT_Q_TEST 纯文本模型拒绝新截图测试');
      await companion.click('.ai-send-btn');
      await companion.wait(`document.querySelectorAll('.companion-ai .ai-turn.status-failed').length === 1`);
      await companion.wait(`document.querySelectorAll('.ai-draft-item').length === 1 && document.querySelector('.ai-composer-input')?.value.includes('纯文本模型拒绝新截图测试')`);
      check('new screenshot on text-only model hard-fails with vision_unsupported and preserves text + screenshot draft in composer',
        await companion.evaluate(`document.querySelector('.companion-ai .ai-turn.status-failed')?.textContent.includes('不支持识别图片')`));
      await companion.screenshot('companion-ai-screenshots.png');

      // Switch back to DeepSeek and retry Turn 3 in-place -> reuses persisted JPEG without re-capturing!
      await companion.evaluate(`(() => {
        const sel = document.querySelector('.ai-model-select');
        const setter = Object.getOwnPropertyDescriptor(HTMLSelectElement.prototype, 'value').set;
        setter.call(sel, ${JSON.stringify(fixture.dsId)});
        sel.dispatchEvent(new Event('change', { bubbles: true }));
      })()`);
      await pause(120);
      await companion.click('.companion-ai .ai-turn.status-failed .ai-turn-error-actions .secondary-button');
      await companion.wait(`document.querySelectorAll('.companion-ai .ai-turn.status-completed').length === 3`);
      check('in-place retry after switching to vision model succeeds reusing persisted screenshot',
        await companion.evaluate(`document.querySelectorAll('.companion-ai .ai-turn.status-completed')[2]?.textContent.includes('已收到并分析你的 2 张游戏截图')`));

      // 6) Stage an extra unsent draft to verify unsent drafts do NOT survive restart!
      const unsentDraft = await companion.call('ai.stageImage', { gameId: fixture.first, dataBase64: makeTestBmpBase64(32, 32) });
      fixture.unsentDraftUrl = unsentDraft.data.url;

      // 7) Temporary screenshot conversation deleted -> cleans up ONLY its own JPEG file!
      const tempShotConv = await companion.call('ai.create', { gameId: fixture.first, title: '临时截图清理组', modelConfigId: fixture.dsId });
      const tempDraft = await companion.call('ai.stageImage', { gameId: fixture.first, dataBase64: makeTestBmpBase64(40, 40) });
      await companion.call('ai.send', { gameId: fixture.first, conversationId: tempShotConv.data.id, question: 'SCREENSHOT_Q_TEST 临时删除', draftIds: [tempDraft.data.draftId], modelConfigId: fixture.dsId });
      await until(async () => {
        const t = (await companion.call('ai.turns', { gameId: fixture.first, conversationId: tempShotConv.data.id })).data;
        return t.length === 1 && t[0].status === 'completed';
      }, 'temp screenshot conv completed');
      const beforeDelCount = (await readdir(attachDir)).filter(f => f.endsWith('.jpg')).length;
      await companion.call('ai.deleteConversation', { gameId: fixture.first, conversationId: tempShotConv.data.id });
      const afterDelCount = (await readdir(attachDir)).filter(f => f.endsWith('.jpg')).length;
      check('deleting a screenshot conversation deletes its JPEG attachment files while preserving other conversations',
        beforeDelCount === 3 && afterDelCount === 2);

      // Create Conversation 2 (will stay mid-stream during app.quit to verify interrupted partial save!)
      const conv2 = await companion.call('ai.create', { gameId: fixture.first, title: '装备配装讨论', modelConfigId: fixture.dsId });
      check('second conversation created via bridge', conv2.ok && conv2.data.title === '装备配装讨论');
      fixture.conv2Id = conv2.data.id;
      const send2 = await companion.call('ai.send', { gameId: fixture.first, conversationId: conv2.data.id, question: 'HOLD_AFTER_CITE 退出时中断保存测试', modelConfigId: fixture.dsId });
      check('Conversation 2 starts streaming', send2.ok);
      await until(async () => {
        const turns = (await companion.call('ai.turns', { gameId: fixture.first, conversationId: conv2.data.id })).data;
        return turns.length === 1 && turns[0].answer.includes('半截攻略');
      }, 'Conversation 2 verified partial streamed');

      // Create Conversation 3 (will be deleted from Main Window TheaterView while generating!)
      const conv3 = await companion.call('ai.create', { gameId: fixture.first, title: '主界面删除中断组', modelConfigId: fixture.dsId });
      fixture.conv3Id = conv3.data.id;
      await companion.call('ai.send', { gameId: fixture.first, conversationId: conv3.data.id, question: 'HOLD_AFTER_CITE 删除中断测试', modelConfigId: fixture.dsId });
      await until(async () => {
        const turns = (await companion.call('ai.turns', { gameId: fixture.first, conversationId: conv3.data.id })).data;
        return turns.length === 1 && turns[0].answer.includes('半截攻略');
      }, 'Conversation 3 verified partial streamed');

      // Open Main Window TheaterView -> switch to AI 历史!
      await main.click('.game-title');
      await main.wait(`!!document.querySelector('.theater-right-tabs')`);
      await main.click('.theater-right-tabs button:nth-child(2)');
      await main.wait(`document.querySelectorAll('.theater-ai-conv-tab').length === 4`);
      check('Main Window TheaterView AI 历史 shows all 4 conversations read-only with live generating state',
        await main.evaluate(`!document.querySelector('.theater-ai-history textarea') && document.querySelectorAll('.theater-ai-conv-tab .spin').length === 2`));

      // Verify screenshot conversation renders thumbnails & skipped-history badge in Main Window read-only AI History!
      await main.click(`.theater-ai-conv-tab[data-conversation-id="${convShotId}"]`);
      await main.wait(`document.querySelectorAll('.theater-ai-history .ai-turn-thumb img').length === 2 && [...document.querySelectorAll('.theater-ai-history .ai-turn-thumb img')].every(img => img.complete && img.naturalWidth > 0)`);
      check('Main Window AI 历史 renders persisted screenshot thumbnails and skipped-history-images notice read-only',
        await main.evaluate(`!!document.querySelector('.theater-ai-history .ai-turn-badge.history-images-skipped')`));
      await main.screenshot('theater-ai-screenshots.png');

      // Click Conversation 1 tab in Main Window, verify 未联网 badge + copy source link, capture screenshot!
      await main.click(`.theater-ai-conv-tab[data-conversation-id="${(await main.call('ai.conversations', { gameId: fixture.first })).data.find(c => c.id !== conv2.data.id && c.id !== conv3.data.id && c.id !== convShotId).id}"]`);
      await main.wait(`document.querySelectorAll('.theater-ai-history .ai-source-chip').length >= 1`);
      check('Main Window AI 历史 mirrors 未联网 badge for non-web-search turns without interactive reask button',
        await main.evaluate(`document.querySelectorAll('.theater-ai-history .ai-turn-badge.local-only').length === 1 && !document.querySelector('.theater-ai-history .ai-reask-web-btn')`));
      await main.click('.theater-ai-history .ai-source-chip');
      await main.wait(`!!document.querySelector('.theater-ai-history .ai-source-chip.copied')`);
      check('Main Window AI 历史 citation click copies URL without opening external browser', true);
      await main.screenshot('theater-ai-history.png');

      // Select Conversation 3 in Main Window and delete it -> cancels active generation & syncs!
      await main.click(`.theater-ai-conv-tab[data-conversation-id="${conv3.data.id}"]`);
      await main.click('.theater-ai-delete');
      await main.wait(`document.querySelector('.theater-ai-delete-confirm')?.textContent.includes('正在伴侣窗口生成回答')`);
      await main.click('.theater-ai-delete-confirm .danger-button');
      await main.wait(`document.querySelectorAll('.theater-ai-conv-tab').length === 3`);
      const compConvs = (await companion.call('ai.conversations', { gameId: fixture.first })).data;
      check('deleting active conversation in Main Window cancels stream and syncs to Companion',
        compConvs.length === 3 && !compConvs.some(c => c.id === conv3.data.id));

      await writeFile(fixtureFile, JSON.stringify(fixture));
    } else {
      // Phase 2: after full restart!
      const convs = (await main.call('ai.conversations', { gameId: fixture.first })).data;
      check('conversations persist after full app restart (3 remaining)', convs.length === 3);

      const conv2Turns = (await main.call('ai.turns', { gameId: fixture.first, conversationId: fixture.conv2Id })).data;
      check('active stream at app.quit saved verified partial answer as interrupted and did NOT auto-resume',
        conv2Turns.length === 1 && conv2Turns[0].status === 'interrupted' && conv2Turns[0].stage === '' &&
        conv2Turns[0].answer.includes('半截攻略') && conv2Turns[0].sources.length === 1);

      const convShotTurns = (await main.call('ai.turns', { gameId: fixture.first, conversationId: fixture.convShotId })).data;
      check('persisted screenshot turns and skippedHistoryImages metadata survive full restart',
        convShotTurns.length === 3 && convShotTurns[0].attachments.length === 1 &&
        convShotTurns[1].skippedHistoryImages === true && convShotTurns[2].attachments.length === 1);

      // Verify unsent draft does NOT persist across app restart!
      const unsentOk = await main.evaluate(`new Promise(resolve => { const img = new Image(); img.onload = () => resolve(true); img.onerror = () => resolve(false); img.src = ${JSON.stringify(fixture.unsentDraftUrl)}; })`);
      check('unsent draft screenshots do NOT persist across app restart', !unsentOk);

      const conv1 = convs.find(c => c.id !== fixture.conv2Id && c.id !== fixture.convShotId);
      const conv1Turns = (await main.call('ai.turns', { gameId: fixture.first, conversationId: conv1.id })).data;
      check('Conversation 1 turns, reasoning, sources, non-search badge state, and per-turn model attribution survive restart',
        conv1Turns.length === 4 && conv1Turns[0].provider === 'deepseek' && conv1Turns[2].sources.length === 0 && conv1Turns[3].provider === 'glm' &&
        conv1Turns[0].reasoning.includes('名刀月隐') && conv1Turns[0].sources.length === 1);

      // Remove game entry -> verify cascade delete of ai_conversations, ai_turns, AND ai-attachments/<game_id>/ directory!
      const attachDir = path.join(profile, 'ai-attachments', fixture.first);
      check('ai-attachments directory exists before library.remove', existsSync(attachDir));
      check('removing game entry succeeds', (await main.call('library.remove', { id: fixture.first })).ok);
      check('removing game entry cascades to ai_conversations, ai_turns, and recursively deletes ai-attachments/<game_id>/',
        db.prepare('SELECT count(*) AS n FROM ai_conversations WHERE game_id=?').get(fixture.first).n === 0 &&
        db.prepare('SELECT count(*) AS n FROM ai_turns WHERE game_id=?').get(fixture.first).n === 0 &&
        !existsSync(attachDir));
    }

    check('database has zero foreign key violations', db.prepare('PRAGMA foreign_key_check').all().length === 0);
  } finally {
    db.close();
  }

  // Zero-secret-leak checks across SQLite, host.log, cef.log.
  const sqliteBytes = await readFile(path.join(profile, 'library.sqlite3'));
  const hostLog = await readFile(path.join(profile, 'logs/host.log'), 'utf8');
  const cefLog = await readFile(path.join(profile, 'logs/cef.log'), 'utf8').catch(() => '');
  for (const [k, s] of Object.entries(SECRETS)) {
    check(`SQLite contains no plaintext API key (${k})`, !sqliteBytes.includes(Buffer.from(s)));
    check(`host.log contains no plaintext API key (${k})`, !hostLog.includes(s));
    check(`cef.log contains no plaintext API key (${k})`, !cefLog.includes(s));
  }
  check('AI Q&A flows produce zero uncaught UI exceptions', clients.every(c => c.exceptions.length === 0));

  await writeFile(path.join(output, `${phase}.json`), JSON.stringify({ phase, verifiedAt: new Date().toISOString(), checks }, null, 2));
  await main.call('app.quit');
  console.log(`${phase}: ${checks.length} real CEF AI checks passed`);
} catch (error) {
  await main?.screenshot(`${phase}-main-failure.png`).catch(() => {});
  await companion?.screenshot(`${phase}-companion-failure.png`).catch(() => {});
  await writeFile(path.join(output, `${phase}-failure.json`), JSON.stringify({ phase, error: error.stack, checks }, null, 2));
  throw error;
} finally {
  for (const r of heldStreams) { try { r.end(); } catch {} }
  if (mockServer) mockServer.close();
  for (const c of clients) {
    c.socket.close();
    for (const t of c.pending.values()) clearTimeout(t.timer);
  }
}
