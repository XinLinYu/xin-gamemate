// Real-game IME regression through the normal host, in an isolated app profile.
// The caller supplies the exact running PID and executable; no gameplay input.
import assert from 'node:assert/strict';
import { writeFile } from 'node:fs/promises';
import { execFile } from 'node:child_process';
import { promisify } from 'node:util';
import path from 'node:path';

const [port, entryId, gamePid, gameExe, helper, out] = process.argv.slice(2);
const run = promisify(execFile), sessions = [], delay = ms => new Promise(resolve => setTimeout(resolve, ms));
const physical = (action, ...args) => run(helper, ['--game-' + action, gamePid, gameExe, ...args], { windowsHide: true });
async function wait(action, label) {
  for (let attempt = 0; attempt < 200; ++attempt) { const result = await action(); if (result) return result; await delay(150); }
  throw Error(label);
}
const pages = async () => (await fetch('http://127.0.0.1:' + port + '/json/list')).json();
async function connect(target) {
  const socket = new WebSocket(target.webSocketDebuggerUrl), pending = new Map(); let id = 0;
  await new Promise((resolve, reject) => { socket.addEventListener('open', resolve, { once: true }); socket.addEventListener('error', reject, { once: true }); });
  socket.addEventListener('message', event => {
    const message = JSON.parse(event.data), item = pending.get(message.id); if (!item) return;
    pending.delete(message.id); clearTimeout(item.timer); message.error ? item.reject(Error(message.error.message)) : item.resolve(message.result);
  });
  const send = (method, params = {}) => new Promise((resolve, reject) => {
    const call = ++id, timer = setTimeout(() => { pending.delete(call); reject(Error(method + ' timed out')); }, 20000);
    pending.set(call, { resolve, reject, timer }); socket.send(JSON.stringify({ id: call, method, params }));
  });
  const evaluate = async expression => {
    const result = await send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true });
    if (result.exceptionDetails) throw Error(result.exceptionDetails.exception?.description ?? result.exceptionDetails.text);
    return result.result.value;
  };
  const call = async (method, params) => {
    const request = JSON.stringify(JSON.stringify({ version: 1, method, ...(params ? { params } : {}) }));
    const result = await evaluate('new Promise(resolve=>window.gamemateQuery({request:' + request + ',persistent:false,onSuccess:value=>resolve({ok:true,value:JSON.parse(value)}),onFailure:(code,message)=>resolve({ok:false,code,message})}))');
    if (!result.ok) throw Error(result.message); return result.value;
  };
  const client = { socket, evaluate, call }; sessions.push(client); return client;
}
let main, companion;
const proof = { gameExecutable: gameExe, gamePid: Number(gamePid), checks: [] };
try {
  const target = await wait(async () => { try { return (await pages()).find(page => page.url === 'https://app.xin-gamemate.invalid/index.html'); } catch { return false; } }, 'isolated host did not start');
  main = await connect(target);
  await wait(() => main.evaluate('typeof gamemateQuery==="function"'), 'host bridge missing');
  await physical('focus');
  await wait(async () => (await main.call('session.status')).entries.some(entry => entry.id === entryId && entry.status === 'running'), 'normal recognizer did not associate the real game');
  const page = await wait(async () => (await pages()).find(page => page.url.endsWith('#companion/' + entryId)), 'companion missing');
  companion = await connect(page);
  await wait(async () => { const state = await companion.call('overlay.status'); return state.presents > 0 && state.targetForeground; }, 'native game overlay did not present');
  await companion.evaluate('document.querySelector(".floating-entry")?.click()');
  await wait(() => companion.evaluate('!!document.querySelector(".companion-nav")&&!document.querySelector(".floating-entry")'), 'companion did not expand');
  await companion.evaluate('document.querySelectorAll(".companion-nav button")[1].click()');
  await wait(() => companion.evaluate('!!document.querySelector(".companion-search input")'), 'search input missing');
  await companion.evaluate('(()=>{const input=document.querySelector(".companion-search input");window.__gameImeEvents=[];for(const type of ["compositionstart","compositionupdate","compositionend","input"])input.addEventListener(type,event=>window.__gameImeEvents.push({type:event.type,data:event.data,isComposing:event.isComposing}));Object.getOwnPropertyDescriptor(HTMLInputElement.prototype,"value").set.call(input,"");input.dispatchEvent(new Event("input",{bubbles:true}));})()');
  const field = await companion.evaluate('(()=>{const r=document.querySelector(".companion-search input").getBoundingClientRect();return {x:r.x+12,y:r.y+r.height/2,scale:devicePixelRatio};})()');
  let state = await companion.call('overlay.status');
  await physical('click', String(Math.round(state.left + field.x * field.scale)), String(Math.round(state.top + field.y * field.scale)));
  state = await wait(async () => { const value = await companion.call('overlay.status'); return value.imeActive && value; }, 'real game input context did not activate'); proof.initial = state;
  if ((state.imeState & 8) && (state.imeConversion & 1)) await physical('toggle');
  await physical('type', 'abc');
  await wait(() => companion.evaluate('document.querySelector(".companion-search input").value==="abc"'), 'English initial input failed');
  await physical('toggle'); await physical('type', 'zhongwen');
  await wait(() => companion.evaluate('window.__gameImeEvents.filter(event=>event.type==="compositionupdate").at(-1)?.data?.replaceAll("\u0027","")==="zhongwen"'), 'complete Chinese phonetic input did not arrive');
  state = await wait(async () => { const value = await companion.call('overlay.status'); return value.candidateCount >= 2 && value.candidateWords?.length === value.candidateCount && value; }, 'real game has no visible candidate list'); proof.candidates = state;
  await delay(300); await physical('capture', path.join(out, 'game-candidates.bmp'));
  const chosen = state.candidateWords[1];
  await physical('click', String(state.candidateLeft + Math.round(20 * field.scale)), String(state.candidateTop + Math.round(51 * field.scale)));
  await wait(() => companion.evaluate('document.querySelector(".companion-search input").value===' + JSON.stringify('abc' + chosen)), 'candidate click did not commit the selected word');
  await physical('toggle'); await physical('type', 'abc'); await physical('toggle'); await physical('type', 'ceshi');
  await wait(() => companion.evaluate('window.__gameImeEvents.filter(event=>event.type==="compositionupdate").at(-1)?.data?.replaceAll("\u0027","")==="ceshi"'), 'second Chinese composition did not arrive');
  await wait(async () => (await companion.call('overlay.status')).candidateCount > 0, 'candidate panel did not reopen'); await physical('type', ' ');
  await wait(() => companion.evaluate('window.__gameImeEvents.filter(event=>event.type==="compositionend").length>=2'), 'second Chinese commit missing'); await delay(400);
  proof.final = await companion.evaluate('({value:document.querySelector(".companion-search input").value,events:window.__gameImeEvents})');
  assert.match(proof.final.value, /[\u3400-\u9fff]/u);
  await physical('capture', path.join(out, 'game-committed.bmp'));
  await physical('click', '1', '1');
  proof.handoff = await wait(async () => { const value = await companion.call('overlay.status'); return !value.imeActive && value.targetForeground && value; }, 'game input was not restored');
  proof.checks = ['normal game recognition and native overlay', 'English initial state', 'first Ctrl+Space Chinese composition', 'visible content-sized candidate list', 'mouse commits the second actual candidate', 'English and Chinese toggles repeat', 'Space commits Chinese', 'click outside restores game input and foreground'];
  await writeFile(path.join(out, 'game-ime.json'), JSON.stringify(proof, null, 2));
  console.log('PASS ' + proof.checks.length + ' real-game IME checks: ' + proof.final.value);
} catch (error) {
  proof.error = error.message;
  try { proof.overlay = await companion?.call('overlay.status'); proof.current = await companion?.evaluate('({value:document.querySelector(".companion-search input")?.value,events:window.__gameImeEvents})'); } catch {}
  await writeFile(path.join(out, 'game-ime-failure.json'), JSON.stringify(proof, null, 2)); throw error;
} finally {
  try { await main?.call('app.quit'); } catch {}
  for (const session of sessions) session.socket.close();
}
