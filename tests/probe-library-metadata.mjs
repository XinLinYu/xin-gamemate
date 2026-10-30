// Live Steam metadata through the real CEF host; all records and installs are fixtures.
import assert from 'node:assert/strict';
import { mkdir, readFile, writeFile, access } from 'node:fs/promises';
import { DatabaseSync } from 'node:sqlite';
import { randomUUID } from 'node:crypto';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const [phase, outputArg, portText, hostPid] = process.argv.slice(2);
const output = path.resolve(outputArg), profile = path.join(output, 'profile'), fixtureFile = path.join(output, 'fixture.json');
if (phase === 'prepare') {
  const file = path.join(profile, 'library.sqlite3');
  assert.equal(await access(file).then(() => true, () => false), false, 'never overwrite an existing profile');
  const steam = path.join(output, 'Steam 验收库');
  const games = [{ app:2445690,name:'Lost Castle 2',chinese:'失落城堡2' },{app:2947440,name:'SILENT HILL f',chinese:'SILENT HILL f'},{app:1545560,name:'Shadow Gambit: The Cursed Crew',chinese:'影子诡局'}];
  await mkdir(profile, {recursive:true}); await mkdir(path.join(steam,'steamapps'), {recursive:true});
  for (const game of games) {
    game.id = randomUUID(); game.directory = path.join(steam,'steamapps','common',String(game.app));
    await mkdir(game.directory, {recursive:true});
    await writeFile(path.join(steam,'steamapps',`appmanifest_${game.app}.acf`), `"AppState"{"appid""${game.app}""name"${JSON.stringify(game.name)}"installdir""${game.app}""StateFlags""4"}`);
  }
  await writeFile(path.join(steam,'steamapps','appmanifest_broken.acf'), '"AppState"{"name""broken"');
  games[0].extraLibrary=path.join(output,'额外补扫库');
  await mkdir(path.join(games[0].extraLibrary,'steamapps','common','Extra'),{recursive:true});
  await writeFile(path.join(games[0].extraLibrary,'steamapps','appmanifest_312520.acf'),'"AppState"{"appid""312520""name""额外库验收""installdir""Extra""StateFlags""4"}');
  const db = new DatabaseSync(file);
  try {
    db.exec("CREATE TABLE games(id TEXT PRIMARY KEY,name TEXT NOT NULL,source TEXT NOT NULL,launch TEXT NOT NULL,identity TEXT NOT NULL UNIQUE,cover TEXT NOT NULL DEFAULT '');CREATE TABLE preferences(key TEXT PRIMARY KEY,value TEXT NOT NULL);");
    const insert=db.prepare('INSERT INTO games(id,name,source,launch,identity) VALUES(?,?,?,?,?)');
    for(const game of games) insert.run(game.id,game.name,'steam','steam://run/'+game.app,'steam:'+game.directory.toLowerCase());
    insert.run(randomUUID(),'无封面尺寸验证','manual',path.join(profile,'missing.exe'),'manual:missing');
    for(let index=1;index<=8;index++) insert.run(randomUUID(),'固定尺寸验收 '+index,'manual',path.join(profile,`missing-${index}.exe`),'manual:missing-'+index);
    db.prepare('INSERT INTO preferences VALUES(?,?)').run('steamLibraries',steam);
  } finally {db.close();}
  await writeFile(fixtureFile,JSON.stringify(games,null,2)); process.exit(0);
}
const fixture=JSON.parse(await readFile(fixtureFile,'utf8')), checks=[], port=Number(portText);
const check=(name,value)=>{assert.ok(value,name);checks.push(name);};
let target;
for(let i=0;i<100&&!target;i++) {
  try {target=(await(await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find(item=>item.url==='https://app.xin-gamemate.invalid/index.html');} catch {}
  if(!target) await new Promise(r=>setTimeout(r,200));
}
assert.ok(target,'real CEF target');
const socket=new WebSocket(target.webSocketDebuggerUrl); await new Promise((resolve,reject)=>{socket.addEventListener('open',resolve,{once:true});socket.addEventListener('error',reject,{once:true});});
let next=0;const pending=new Map();
socket.addEventListener('message',event=>{const message=JSON.parse(event.data), task=pending.get(message.id);if(!task)return;pending.delete(message.id);clearTimeout(task.timer);message.error?task.reject(new Error(message.error.message)):task.resolve(message.result);});
function send(method,params={},timeout=10000) {return new Promise((resolve,reject)=>{const id=++next,timer=setTimeout(()=>{pending.delete(id);reject(new Error(method+' timed out'));},timeout);pending.set(id,{resolve,reject,timer});socket.send(JSON.stringify({id,method,params}));});}
async function evaluate(expression,timeout){const r=await send('Runtime.evaluate',{expression,returnByValue:true,awaitPromise:true},timeout);if(r.exceptionDetails)throw new Error(r.exceptionDetails.exception?.description??r.exceptionDetails.text);return r.result.value;}
const call=(method,params)=>evaluate(`new Promise(resolve=>window.gamemateQuery({request:${JSON.stringify(JSON.stringify({version:1,method,...(params?{params}:{})}))},persistent:false,onSuccess:r=>resolve({ok:true,data:JSON.parse(r)}),onFailure:(code,message)=>resolve({ok:false,code,message})}))`,method==='library.pickSteam'?60000:10000);
async function until(read,label){for(let i=0;i<120;i++){if(await read())return;await new Promise(r=>setTimeout(r,500));}throw new Error('Timed out: '+label);}
try {
  await until(()=>evaluate(`document.querySelector('.app-shell')?.dataset.hostState==='ready'`),'host ready');
  await call('window.show');
  await until(async()=>{const list=(await call('library.list')).data;return fixture.every(game=>list.some(entry=>entry.id===game.id&&entry.cover&&entry.name.includes(game.chinese)));},'all three official localized portraits');
  let entries=(await call('library.list')).data;
  for(const game of fixture) check('live Steam title and portrait: '+game.app,entries.some(entry=>entry.id===game.id&&entry.name.includes(phase==='restore'&&game.app===2445690?'我想玩的':game.chinese)&&entry.cover));
  await evaluate(`Promise.all([...document.querySelectorAll('.game-cover img')].map(image=>image.decode()))`);
  check('downloaded portraits actually decode in CEF',await evaluate(`document.querySelectorAll('.game-cover img').length===3&&[...document.querySelectorAll('.game-cover img')].every(image=>image.naturalWidth>=300&&image.naturalHeight>image.naturalWidth)`));
  check('bad manifest is reported without losing healthy entries',(await call('library.steamStatus')).data.issues.some(issue=>issue.includes('appmanifest_broken')));
  if(phase==='verify') {
    const rect=await evaluate(`(()=>{const e=document.querySelector('.game-cover img'),r=e.getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height/2,bounds:JSON.stringify(e.closest('.game-card').getBoundingClientRect().toJSON())}})()`);
    check('default native window displays four columns and half of the third row',await evaluate(`(()=>{const cards=[...document.querySelectorAll('.games-grid .game-card')],third=cards[8].getBoundingClientRect();return getComputedStyle(document.querySelector('.games-grid')).gridTemplateColumns.split(' ').length===4&&innerHeight-third.top>=third.height/2})()`));
    await send('Input.dispatchMouseEvent',{type:'mouseMoved',x:rect.x,y:rect.y});
    await until(()=>evaluate(`new DOMMatrix(getComputedStyle(document.querySelector('.game-cover img')).transform).a>1.04`),'hover zoom transition');
    check('hover zoom changes the image but not the card bounds',await evaluate(`JSON.stringify(document.querySelector('.game-cover img').closest('.game-card').getBoundingClientRect().toJSON())===${JSON.stringify(rect.bounds)}`));
    await writeFile(path.join(output,'localized-covers.png'),Buffer.from((await send('Page.captureScreenshot',{format:'png'})).data,'base64'));
    for(const id of [fixture[0].id,fixture[1].id]) check('live profile pin saves',(await call('library.pin',{id,pinned:true})).ok);
    check('rename of an automatically localized entry saves',(await call('library.rename',{id:fixture[0].id,name:'我想玩的失落城堡2'})).ok);
    const picker = fileURLToPath(new URL('./pick-steam-library.ps1',import.meta.url));
    const steam = fixture[0].extraLibrary;
    for(const cancel of [true,false]) {
      let earlyResult;
      const request = call('library.pickSteam').then(value=>{earlyResult=value;return value;});
      void request.catch(()=>{});
      await new Promise(resolve=>setTimeout(resolve,100));
      if(earlyResult) assert.fail('Picker returned before native interaction: '+JSON.stringify(earlyResult));
      const result=spawnSync('pwsh',['-NoProfile','-NonInteractive','-File',picker,'-HostProcessId',hostPid,'-Screenshot',path.join(output,cancel?'picker-cancel.png':'picker-select.png'),...(cancel?['-Cancel']:['-Directory',steam])],{windowsHide:true,timeout:20000,encoding:'utf8'});
      await writeFile(path.join(output,cancel?'picker-cancel.log':'picker-select.log'),JSON.stringify({status:result.status,error:result.error?.message,stdout:result.stdout,stderr:result.stderr},null,2));
      assert.equal(result.status,0,result.stdout+result.stderr);
      const selected = await request;
      check(cancel?'native directory picker cancellation keeps the current library':'native directory picker scans the selected Unicode library path',selected.ok&&(cancel?selected.data===null:selected.data.some(entry=>entry.name==='额外库验收')));
    }
    check('game directory dispatches its actual scanned installation',(await call('library.directory',{id:fixture[0].id})).ok);
    check('missing manual directory gives a real error',!(await call('library.directory',{id:entries.find(entry=>entry.source==='manual').id})).ok);
    await call('library.refreshSteam');await new Promise(r=>setTimeout(r,500));
    entries=(await call('library.list')).data;
    check('metadata refresh preserves a manual alias',entries.find(entry=>entry.id===fixture[0].id).name==='我想玩的失落城堡2');
    await writeFile(path.join(output,'before-restart.json'),JSON.stringify(entries,null,2));
  } else {
    assert.deepEqual(entries,JSON.parse(await readFile(path.join(output,'before-restart.json'),'utf8')));
    check('names, portraits and pin order survive a complete host restart',true);
    check('latest pinned game remains first',entries[0].id===fixture[1].id);
    check('selected supplemental library is scanned again after restart',(await call('library.scanSteam')).data.some(entry=>entry.name==='额外库验收'));
  }
  await writeFile(path.join(output,phase+'.json'),JSON.stringify({checks,entries},null,2));console.log(checks.length+' real CEF '+phase+' metadata checks passed');
} finally {
  try { await call('app.quit'); } catch { /* Keep the original test failure; the launcher owns process recovery. */ }
  socket.close(); for(const operation of pending.values()) clearTimeout(operation.timer); pending.clear();
}
