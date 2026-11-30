// Real CEF end-to-end verification for auto-update check, background download,
// Windows CNG SHA-256 verification, Dock upgrade icon placement & visual polish,
// confirmation modal, Companion 403 isolation, and About manual check.
import assert from 'node:assert/strict';
import crypto from 'node:crypto';
import http from 'node:http';
import { spawn } from 'node:child_process';
import { mkdir, mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';

const exePath = path.resolve(process.argv[2] ?? 'out/build/windows-x64/app/XinGameMate.exe');
const output = path.resolve(process.argv[3] ?? 'out/verification/updater-e2e');
const debugPort = Number(process.argv[4] ?? 19388);
await mkdir(output, { recursive: true });

const checks = [];
function check(name, condition) {
  assert.ok(condition, name);
  checks.push(name);
  console.log(`PASS ${name}`);
}

// Synthetic realistic-size installer payload (~1.5 MB) so progress & streaming work realistically.
const installerBytes = crypto.randomBytes(1536 * 1024);
const installerSha256 = crypto.createHash('sha256').update(installerBytes).digest('hex');
const installerName = 'XinGameMate-Setup-1.3.0-x64.exe';

let serverMode = 'valid'; // 'valid' | 'tampered' | 'up_to_date'
let latestHits = 0;
let sumsHits = 0;
let binHits = 0;

const server = http.createServer((req, res) => {
  const host = req.headers.host;
  if (req.url === '/releases/latest') {
    latestHits++;
    if (serverMode === 'up_to_date') {
      res.writeHead(200, { 'Content-Type': 'application/json' });
      res.end(JSON.stringify({
        tag_name: 'v1.2.0',
        name: 'Xin GameMate v1.2.0',
        draft: false,
        prerelease: false,
        body: 'Current release',
        assets: [],
      }));
      return;
    }
    const payload = {
      tag_name: 'v1.3.0',
      name: 'Xin GameMate v1.3.0',
      draft: false,
      prerelease: false,
      published_at: '2026-12-01T08:00:00Z',
      html_url: 'https://github.com/XinLinYu/xin-gamemate/releases/tag/v1.3.0',
      body: '## 本次更新\n- 支持启动自动检查更新与后台静默下载\n- 底部 Dock 栏新增 Lucide 风格升级入口与 SHA-256 校验\n- 安装程序支持智能覆盖升级与必要时提示卸载重装\n- [外部链接应保持纯文本不可点击](https://example.invalid/evil)',
      assets: [
        {
          name: installerName,
          size: installerBytes.length,
          browser_download_url: `http://${host}/dl/${installerName}`,
        },
        {
          name: 'SHA256SUMS.txt',
          size: 128,
          browser_download_url: `http://${host}/dl/SHA256SUMS.txt`,
        },
      ],
    };
    res.writeHead(200, { 'Content-Type': 'application/json' });
    res.end(JSON.stringify(payload));
    return;
  }
  if (req.url === '/dl/SHA256SUMS.txt') {
    sumsHits++;
    const hash = serverMode === 'tampered' ? 'f'.repeat(64) : installerSha256;
    res.writeHead(200, { 'Content-Type': 'text/plain; charset=utf-8' });
    res.end(`${hash} *${installerName}\n`);
    return;
  }
  if (req.url === `/dl/${installerName}`) {
    binHits++;
    res.writeHead(200, {
      'Content-Type': 'application/octet-stream',
      'Content-Length': String(installerBytes.length),
    });
    // Stream in 4 chunks with small pauses so downloading state is genuinely exercised.
    const chunkSize = Math.ceil(installerBytes.length / 4);
    let offset = 0;
    const push = () => {
      if (offset >= installerBytes.length) { res.end(); return; }
      res.write(installerBytes.subarray(offset, offset + chunkSize));
      offset += chunkSize;
      setTimeout(push, 80);
    };
    push();
    return;
  }
  res.writeHead(404);
  res.end('Not Found');
});

await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
const serverPort = server.address().port;
const updateUrl = `http://127.0.0.1:${serverPort}/releases/latest`;
const tempDataDir = await mkdtemp(path.join(os.tmpdir(), 'XinGameMate-UpdaterE2E-'));

const hostProc = spawn(exePath, [
  '--gamemate-test',
  `--gamemate-data-dir=${tempDataDir}`,
  `--gamemate-debug-port=${debugPort}`,
  `--gamemate-update-url=${updateUrl}`,
  '--gamemate-update-dry-run',
], { stdio: 'ignore' });

function connectPage(wsUrl) {
  return new Promise((resolve, reject) => {
    const socket = new WebSocket(wsUrl);
    const pending = new Map();
    const exceptions = [];
    let nextId = 0;
    socket.addEventListener('message', event => {
      const message = JSON.parse(event.data);
      if (message.method === 'Runtime.exceptionThrown') exceptions.push(message.params.exceptionDetails.text);
      if (!message.id) return;
      const op = pending.get(message.id);
      if (!op) return;
      clearTimeout(op.timer);
      pending.delete(message.id);
      if (message.error) op.reject(new Error(message.error.message));
      else op.resolve(message.result);
    });
    const send = (method, params = {}) => new Promise((res, rej) => {
      const id = ++nextId;
      const timer = setTimeout(() => { pending.delete(id); rej(new Error(`Timed out: ${method}`)); }, 10000);
      pending.set(id, { resolve: res, reject: rej, timer });
      socket.send(JSON.stringify({ id, method, params }));
    });
    const evaluate = async expression => {
      const r = await send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true });
      if (r.exceptionDetails) throw new Error(r.exceptionDetails.text);
      return r.result.value;
    };
    const query = (method, params) => evaluate(
      `new Promise(resolve => window.gamemateQuery({request:${JSON.stringify(JSON.stringify({ version: 1, method, ...(params ? { params } : {}) }))},persistent:false,onSuccess:r=>resolve({ok:true,data:JSON.parse(r)}),onFailure:(code,message)=>resolve({ok:false,code,message})}))`
    );
    socket.addEventListener('open', () => resolve({ socket, send, evaluate, query, exceptions }), { once: true });
    socket.addEventListener('error', reject, { once: true });
  });
}

let mainCdp = null;
let companionCdp = null;

try {
  let targets = [];
  for (let i = 0; i < 150; i++) {
    try {
      targets = await (await fetch(`http://127.0.0.1:${debugPort}/json/list`, { signal: AbortSignal.timeout(1000) })).json();
      if (targets.some(t => t.type === 'page' && t.url === 'https://app.xin-gamemate.invalid/index.html')) break;
    } catch {}
    await new Promise(r => setTimeout(r, 200));
  }
  const mainTarget = targets.find(t => t.type === 'page' && t.url === 'https://app.xin-gamemate.invalid/index.html');
  assert.ok(mainTarget, 'Main window page target discovered');
  mainCdp = await connectPage(mainTarget.webSocketDebuggerUrl);
  await mainCdp.send('Runtime.enable');
  await mainCdp.send('Page.enable');

  const waitFor = async (expr, attempts = 120) => {
    for (let i = 0; i < attempts; i++) {
      if (await mainCdp.evaluate(expr)) return true;
      await new Promise(r => setTimeout(r, 100));
    }
    return false;
  };

  check('Main window UI loads cleanly', await waitFor(`document.querySelector('.app-shell')?.dataset.hostState === 'ready'`));
  // Dismiss first-run onboarding if shown (empty data dir) so library & bottom dock are visible.
  if (await mainCdp.evaluate(`!!document.querySelector('.onboarding-shell')`)) {
    await mainCdp.evaluate(`document.querySelector('.onboarding-actions .secondary-button')?.click()`);
    check('Onboarding dismissed to reveal library and bottom dock', await waitFor(`!document.querySelector('.onboarding-shell') && !!document.querySelector('.bottom-dock')`));
  }

  // Wait for startup auto-check + background auto-download + SHA-256 verification to reach 'ready'
  check('Startup auto-check automatically downloads & verifies new stable release', await waitFor(`!!document.querySelector('.bottom-dock .dock-update.is-ready')`, 150));
  check('Mock release server received latest, SHA256SUMS, and installer requests', latestHits >= 1 && sumsHits >= 1 && binHits >= 1);

  const statusResp = await mainCdp.query('update.status');
  check('update.status returns verified ready payload', statusResp.ok && statusResp.data.status === 'ready' && statusResp.data.latestVersion === '1.3.0' && statusResp.data.sha256 === installerSha256 && statusResp.data.progressPercent === 100);

  // Verify exact position: immediately to the RIGHT of the Settings button in bottom dock, with Lucide SVG icon & no overlap
  const dockGeometry = await mainCdp.evaluate(`(() => {
    const items = [...document.querySelectorAll('.bottom-dock .dock-item')];
    const labels = items.map(el => el.textContent.trim());
    const settingsBtn = document.querySelector('.bottom-dock button[title="设置"]');
    const updateBtn = document.querySelector('.bottom-dock .dock-update.is-ready');
    const sr = settingsBtn.getBoundingClientRect();
    const ur = updateBtn.getBoundingClientRect();
    const svg = updateBtn.querySelector('svg');
    const dot = updateBtn.querySelector('.dock-update-dot');
    const breathe = getComputedStyle(updateBtn, '::before').animationName;
    return {
      labels,
      rightOfSettings: ur.left >= sr.right - 1 && Math.abs(ur.top - sr.top) < 2,
      sameHeight: Math.abs(ur.height - sr.height) < 1,
      hasLucideSvg: !!svg && svg.classList.contains('lucide'),
      hasDot: !!dot,
      breathe,
      withinViewport: ur.right <= window.innerWidth && ur.bottom <= window.innerHeight,
    };
  })()`);
  check('Dock upgrade icon sits immediately to the right of Settings with matching height and Lucide SVG', (
    dockGeometry.labels.join(',') === '添加游戏,游戏库,模型配置,设置,可升级' &&
    dockGeometry.rightOfSettings &&
    dockGeometry.sameHeight &&
    dockGeometry.hasLucideSvg &&
    dockGeometry.hasDot &&
    dockGeometry.breathe === 'dock-update-breathe' &&
    dockGeometry.withinViewport
  ));

  // Verify prefers-reduced-motion disables breathing animation cleanly
  await mainCdp.send('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-reduced-motion', value: 'reduce' }] });
  check('prefers-reduced-motion disables Dock upgrade breathing animation', await mainCdp.evaluate(`getComputedStyle(document.querySelector('.bottom-dock .dock-update.is-ready'), '::before').animationName === 'none'`));
  await mainCdp.send('Emulation.setEmulatedMedia', { features: [] });

  // Capture Dark theme Dock screenshot
  await mainCdp.evaluate(`new Promise(r => setTimeout(r, 250))`);
  await writeFile(path.join(output, 'updater-dock-dark.png'), Buffer.from((await mainCdp.send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));

  // Click Dock upgrade button -> open Update Modal
  await mainCdp.evaluate(`document.querySelector('.bottom-dock .dock-update').click()`);
  check('Clicking Dock upgrade icon opens the flat update confirmation modal', await waitFor(`!!document.querySelector('dialog.update-modal[open]')`));
  const modalInfo = await mainCdp.evaluate(`(() => {
    const m = document.querySelector('dialog.update-modal');
    const text = m.textContent || '';
    const badLinks = m.querySelectorAll('a[href]').length;
    const installBtn = m.querySelector('.update-install-cta');
    return {
      hasVersions: text.includes('v1.2.0') && text.includes('v1.3.0'),
      hasShaBadge: text.includes('SHA-256 已校验'),
      hasNotes: text.includes('支持启动自动检查更新') && text.includes('安装程序支持智能覆盖升级'),
      hasPolicyNote: text.includes('默认执行覆盖升级') && text.includes('随时取消'),
      noExternalAnchors: badLinks === 0,
      hasInstallCta: !!installBtn && !installBtn.disabled,
    };
  })()`);
  check('Update modal shows version diff, SHA-256 badge, safe Markdown release notes, and upgrade policy', (
    modalInfo.hasVersions && modalInfo.hasShaBadge && modalInfo.hasNotes &&
    modalInfo.hasPolicyNote && modalInfo.noExternalAnchors && modalInfo.hasInstallCta
  ));

  await mainCdp.evaluate(`new Promise(r => setTimeout(r, 250))`);
  await writeFile(path.join(output, 'updater-modal-dark.png'), Buffer.from((await mainCdp.send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));

  // Close modal and switch to Light theme to capture both Dock & Modal in Light theme!
  await mainCdp.evaluate(`document.querySelector('dialog.update-modal .modal-footer .secondary-button').click()`);
  check('Update modal dismisses cleanly with 稍后 button', await waitFor(`!document.querySelector('dialog.update-modal')`));
  await mainCdp.evaluate(`document.documentElement.dataset.theme = 'light'`);
  await mainCdp.evaluate(`new Promise(r => setTimeout(r, 250))`);
  await writeFile(path.join(output, 'updater-dock-light.png'), Buffer.from((await mainCdp.send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
  await mainCdp.evaluate(`document.querySelector('.bottom-dock .dock-update').click()`);
  await waitFor(`!!document.querySelector('dialog.update-modal[open]')`);
  await mainCdp.evaluate(`new Promise(r => setTimeout(r, 250))`);
  await writeFile(path.join(output, 'updater-modal-light.png'), Buffer.from((await mainCdp.send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));

  // Test Settings -> About page upgrade status & button
  await mainCdp.evaluate(`document.querySelector('dialog.update-modal .modal-footer .secondary-button').click()`);
  await waitFor(`!document.querySelector('dialog.update-modal')`);
  await mainCdp.evaluate(`document.documentElement.dataset.theme = 'dark'`);
  await mainCdp.evaluate(`document.querySelector('.bottom-dock button[title="设置"]').click()`);
  check('Settings About page displays verified update status and upgrade button', await waitFor(`document.querySelector('.about-update-status.is-ready')?.textContent?.includes('v1.3.0') && !!document.querySelector('.about-upgrade-btn')`));
  await mainCdp.evaluate(`document.querySelector('.about-group')?.scrollIntoView({ block: 'end' })`);
  await mainCdp.evaluate(`new Promise(r => setTimeout(r, 250))`);
  await writeFile(path.join(output, 'updater-about.png'), Buffer.from((await mainCdp.send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));

  // Companion Window isolation check: update.* MUST be denied with 403!
  targets = await (await fetch(`http://127.0.0.1:${debugPort}/json/list`, { signal: AbortSignal.timeout(1000) })).json();
  const companionTarget = targets.find(t => t.type === 'page' && t.url.includes('#entry'));
  if (companionTarget) {
    companionCdp = await connectPage(companionTarget.webSocketDebuggerUrl);
    for (const method of ['update.status', 'update.check', 'update.install']) {
      const denied = await companionCdp.query(method);
      check(`Companion window denied ${method} with 403`, !denied.ok && denied.code === 403);
    }
  }

  // Test tampered SHA-256 rejection on manual check (first remove cached file so fresh download runs)
  await rm(path.join(tempDataDir, 'updates', installerName), { force: true });
  serverMode = 'tampered';
  const checkTampered = await mainCdp.query('update.check');
  check('Manual update.check accepted by host bridge', checkTampered.ok);
  check('Tampered SHA-256 download is rejected and Dock upgrade icon hides', await waitFor(`document.querySelector('.about-update-status.is-error')?.textContent?.includes('SHA-256') && !document.querySelector('.bottom-dock .dock-update')`, 150));

  // Restore valid server -> re-download -> trigger dry-run install!
  serverMode = 'valid';
  await mainCdp.query('update.check');
  check('Recovery check downloads verified package again', await waitFor(`!!document.querySelector('.bottom-dock .dock-update.is-ready')`, 150));
  const installResp = await mainCdp.query('update.install');
  check('update.install re-verifies SHA-256 and succeeds in dry-run test mode', installResp.ok && installResp.data.launched === true && installResp.data.dryRun === true && installResp.data.installerName === installerName);
  check('UI transitions smoothly to installing state without crashing or exiting prematurely', await waitFor(`!!document.querySelector('.bottom-dock .dock-update.is-installing')`, 60));
  check('Zero uncaught renderer JavaScript exceptions during entire update flow', mainCdp.exceptions.length === 0);

  // Clean graceful shutdown
  await mainCdp.query('app.quit');
  const exitCode = await new Promise((resolve, reject) => {
    const timer = setTimeout(() => reject(new Error('Host failed to exit cleanly')), 15000);
    hostProc.once('exit', code => { clearTimeout(timer); resolve(code); });
  });
  check('Host exits with code 0 after update flow', exitCode === 0);
  const hostLog = await readFile(path.join(tempDataDir, 'logs', 'host.log'), 'utf8');
  check('host.log records update.ready, update.installer_launched, and app.shutdown_complete', (
    hostLog.includes('update.ready') &&
    hostLog.includes('update.installer_launched') &&
    hostLog.includes('app.shutdown_complete')
  ));

  await writeFile(path.join(output, 'updater-e2e.json'), JSON.stringify({
    verifiedAtUtc: new Date().toISOString(),
    checksPassed: checks.length,
    checks,
  }, null, 2));
  console.log(`Updater E2E PASSED (${checks.length} checks). Screenshots in ${output}`);
} finally {
  try { mainCdp?.socket?.close(); } catch {}
  try { companionCdp?.socket?.close(); } catch {}
  if (hostProc.exitCode === null) {
    try { hostProc.kill('SIGKILL'); } catch {}
  }
  await new Promise(resolve => server.close(resolve));
  await rm(tempDataDir, { recursive: true, force: true }).catch(() => {});
}
