// Real host configuration service; an isolated Profile never writes LoaderSettings registry keys.
import assert from 'node:assert/strict';
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import path from 'node:path';
const [mode, port, id, profile, output, executable] = process.argv.slice(2);
const root = path.join(profile, 'vulkan'), file = path.join(root, 'vk_loader_settings.json');
const external = { app_keys: ['C:\\Unimported\\game.exe'], stderr_log: ['error'], layers: [{ name: 'VK_LAYER_external_application', control: 'off' }] };
const global = { stderr_log: ['warn', 'error'], layers: [{ name: 'VK_LAYER_external_global', path: 'C:\\External\\layer.json', control: 'off' }] };
const original = { file_format_version: '1.0.0', settings_array: [external, global] };
if (mode === 'prepare') {
  await mkdir(root, { recursive: true });
  await writeFile(file, JSON.stringify(original, null, 2));
  await writeFile(path.join(root, 'programs.json'), JSON.stringify({ [id]: [executable], 'not-an-imported-entry': ['C:\\Unimported\\game.exe'] }));
  process.exit(0);
}
const checks = [], delay = ms => new Promise(resolve => setTimeout(resolve, ms));
const check = (message, value) => { assert.ok(value, message); checks.push(message); console.log('PASS ' + message); };
async function waitFor(action, label) { for (let i = 0; i < 160; i++) { if (await action()) return; await delay(100); } throw Error(label); }
async function document() { return JSON.parse(await readFile(file, 'utf8')); }
let socket, sequence = 0; const pending = new Map();
async function evaluate(expression) {
  const id = ++sequence;
  const result = await new Promise((resolve, reject) => { const timer = setTimeout(() => { pending.delete(id); reject(Error('CEF response timed out')); }, 10000); pending.set(id, { resolve, reject, timer }); socket.send(JSON.stringify({ id, method: 'Runtime.evaluate', params: { expression, returnByValue: true, awaitPromise: true } })); });
  if (result.exceptionDetails) throw Error(result.exceptionDetails.exception?.description ?? result.exceptionDetails.text); return result.result.value;
}
const call = (method, params) => evaluate(`new Promise((resolve,reject)=>gamemateQuery({request:${JSON.stringify(JSON.stringify({ version: 1, method, ...(params ? { params } : {}) }))},persistent:false,onSuccess:value=>resolve(JSON.parse(value)),onFailure:(code,message)=>reject(Error(message))}))`);
try {
  let target;
  await waitFor(async () => { try { target = (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find(page => page.url === 'https://app.xin-gamemate.invalid/index.html'); return !!target; } catch { return false; } }, 'isolated host did not start');
  socket = new WebSocket(target.webSocketDebuggerUrl); await new Promise((resolve, reject) => { socket.addEventListener('open', resolve, { once: true }); socket.addEventListener('error', reject, { once: true }); });
  socket.addEventListener('message', event => { const result = JSON.parse(event.data), operation = pending.get(result.id); if (!operation) return; pending.delete(result.id); clearTimeout(operation.timer); result.error ? operation.reject(Error(result.error.message)) : operation.resolve(result.result); });
  await waitFor(() => evaluate(`typeof gamemateQuery === 'function'`), 'host bridge unavailable');
  await waitFor(async () => (await document()).settings_array.some(item => item.xin_gamemate_owned), 'configuration service did not generate imported-game settings');
  let settings = await document(), ours = settings.settings_array.find(item => item.xin_gamemate_owned);
  check('only the confirmed imported executable is enabled', ours.app_keys.length === 1 && ours.app_keys[0] === executable);
  check('Layer path points at the shipped manifest, not a guessed DLL entry', ours.layers[0].name === 'VK_LAYER_XinGameMate_overlay' && ours.layers[0].path.endsWith('XinGameMate.Vulkan.json') && ours.layers[0].control === 'on');
  assert.deepEqual(settings.settings_array.filter(item => !item.xin_gamemate_owned), original.settings_array); check('existing application and global settings are preserved', true);
  assert.deepEqual(ours.layers.slice(1), global.layers); assert.deepEqual(ours.stderr_log, global.stderr_log); check('the effective global settings are inherited without enabling excluded layers', !ours.layers.some(item => item.control === 'unordered_layer_location'));
  assert.equal(await readFile(path.join(root, 'loader-settings-before-integration.json'), 'utf8'), JSON.stringify(original, null, 2)); check('the pre-integration document is preserved as a recovery copy', true);
  check('configuration diagnostics are readable from the main window', (await call('overlay.status')).vulkanError === '');
  settings.settings_array.find(item => !item.app_keys).stderr_log = ['error']; await writeFile(file, JSON.stringify(settings, null, 2));
  await waitFor(async () => (await document()).settings_array.find(item => item.xin_gamemate_owned)?.stderr_log.join() === 'error', 'external configuration update was not retained'); check('later changes by another configuration tool are retained and inherited', true);
  const good = await readFile(file, 'utf8'); await writeFile(file, '{"broken":');
  await waitFor(async () => (await call('overlay.status')).vulkanError.includes('JSON'), 'invalid external configuration did not produce a useful error'); check('invalid external JSON is not overwritten', await readFile(file, 'utf8') === '{"broken":');
  await writeFile(file, good); await waitFor(async () => !(await call('overlay.status')).vulkanError, 'restored configuration did not recover'); check('repairing the source configuration clears the error without restarting the host', true);
  await call('library.remove', { id });
  await waitFor(async () => !(await document()).settings_array.some(item => item.xin_gamemate_owned), 'removed game remains enabled');
  settings = await document(); assert.deepEqual(settings.settings_array[0], external); check('removing a game removes only its Layer enablement', !JSON.stringify(settings).includes('VK_LAYER_XinGameMate_overlay'));
  check('unimported metadata cannot become a Layer target', !Object.hasOwn(JSON.parse(await readFile(path.join(root, 'programs.json'), 'utf8')), 'not-an-imported-entry'));
  await writeFile(path.join(output, 'vulkan-config.json'), JSON.stringify({ checks, evidence: 'real host with isolated Profile; no production registry updates' }, null, 2));
  console.log(`Verified ${checks.length} configuration checks.`);
} finally {
  if (socket?.readyState === WebSocket.OPEN) { try { await call('app.quit'); } catch {} socket.close(); }
  for (const operation of pending.values()) clearTimeout(operation.timer);
}
