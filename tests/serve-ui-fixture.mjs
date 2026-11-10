// Browser-only UI fixture. Does not load CEF, access a game library or launch files.
// Run from the repository root: node tests/serve-ui-fixture.mjs [port]
// POST /release with {method,value,error} to finish a held picker/scan/import.
import { createServer } from 'node:http';
import { readFile } from 'node:fs/promises';
import { randomUUID } from 'node:crypto';
import path from 'node:path';

const port = Number(process.argv[2] ?? 9340);
const root = path.resolve('ui/dist');
const games = Array.from({ length: 9 }, (_, index) => ({ id: randomUUID(), name: (index < 7 ? 'Steam 游戏 ' : '本机游戏 ') + (index + 1), source: index < 7 ? 'steam' : 'manual', cover: '', imported: true, compatibility: 'unverified' }));
const preferences = { view: 'grid', closeAction: 'ask' };
const calls = [];
const pending = [];
const reply = (response, value, error) => { response.writeHead(200, { 'Content-Type': 'application/json' }); response.end(JSON.stringify({ ok: !error, value, error })); };
const body = async request => { let text = ''; for await (const part of request) text += part; return JSON.parse(text); };
const bridge = `<script>
document.title = 'Xin GameMate - isolated UI fixture';
window.gamemateQuery = query => {
  fetch('/bridge' + location.search, {method:'POST',headers:{'Content-Type':'application/json'},body:query.request})
    .then(response => response.json()).then(result => result.ok ? query.onSuccess(JSON.stringify(result.value)) : query.onFailure(500,result.error))
    .catch(() => query.onFailure(500,'界面测试服务未响应'));
  return 1;
};
window.gamemateQueryCancel = () => {};
</script>`;

const server = createServer(async (request, response) => {
  try {
    const url = new URL(request.url, 'http://127.0.0.1');
    if (url.pathname === '/state') { reply(response, { calls, pending: pending.map(item => item.method), games }); return; }
    if (url.pathname === '/release' && request.method === 'POST') {
      const result = await body(request);
      const index = pending.findIndex(item => item.method === result.method);
      if (index < 0) { response.writeHead(409); response.end('No matching pending operation'); return; }
      reply(pending.splice(index, 1)[0].response, result.value, result.error);
      reply(response, true); return;
    }
    if (url.pathname === '/bridge' && request.method === 'POST') {
      const { method, params } = await body(request);
      calls.push(method);
      if (['library.pickManual', 'library.scanSteam', 'library.import'].includes(method) || (method === 'library.get' && url.searchParams.has('holdDetails')) || (method === 'library.open' && url.searchParams.has('holdLaunch'))) { pending.push({ method, response }); return; }
      if (method === 'app.info') reply(response, { version: '0.7.2-alpha', cefVersion: 'UI fixture', trayAvailable: false, windowVisible: true, maximized: false });
      else if (method === 'library.list') reply(response, url.searchParams.has('empty') ? [] : games.map((game, index) => ({ ...game, compatibility: index === 0 && url.searchParams.has('unsupported') ? 'unsupported' : 'unverified' })));
      else if (method === 'library.get') {
        const game = games.find(item => item.id === params.id);
        if (!game) reply(response, null, '该游戏已不在游戏库中，请刷新后重试。');
        else reply(response, { ...game, compatibility: game.id === games[0].id && url.searchParams.has('unsupported') ? 'unsupported' : 'unverified', launchEntry: game.source === 'steam' ? 'steam://run/4242' : 'C:\\UI-fixture\\game.exe', compatibilityReason: '此状态仅用于隔离界面呈现检查。', compatibilityConditions: '测试版本；测试显示模式；测试保护状态。' });
      }
      // These responses exercise presentation only; no files or processes are opened.
      else if (method === 'library.open') reply(response, { launchRequested: true, companionVisible: false });
      else if (method === 'settings.get') reply(response, preferences);
      else if (method === 'session.status') reply(response, { entries: games.map(game => ({ id: game.id, status: 'unconfirmed', processes: 0, generation: 0, firstReveal: true, page: 'records' })), currentId: '', error: '', canCorrect: false });
      else if (method === 'overlay.status') reply(response, { entryId: url.searchParams.has('overlayFailed') ? games[0].id : '', phase: url.searchParams.has('overlayFailed') ? 'failed' : 'idle', error: '覆盖组件已加载，但未绘制伴侣。', failureStage: 'presentation_entry', failureCode: 258, presentCalls: 0, queueSource: 0, queuePending: false, api: 0, presents: 0, toggleShortcut: 'Ctrl+Alt+Space' });
      else if (method === 'settings.set') { preferences[params.key] = params.value; reply(response, null); }
      else reply(response, null, '此隔离界面不执行游戏或系统操作。');
      return;
    }
    const file = path.resolve(root, '.' + (url.pathname === '/' ? '/index.html' : decodeURIComponent(url.pathname)));
    if (!file.startsWith(root + path.sep)) { response.writeHead(404); response.end(); return; }
    const content = await readFile(file);
    const type = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript', '.css': 'text/css', '.png': 'image/png' }[path.extname(file)] ?? 'application/octet-stream';
    response.writeHead(200, { 'Content-Type': type });
    response.end(path.extname(file) === '.html' ? content.toString().replace('</head>', bridge + '</head>') : content);
  } catch { response.writeHead(404); response.end(); }
});
server.listen(port, '127.0.0.1', () => console.log(`Isolated UI fixture: http://127.0.0.1:${port}`));
