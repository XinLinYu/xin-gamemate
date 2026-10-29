// Run only against an isolated --gamemate-test host. Records the packaged
// browser's media capability and a public Bilibili player's initialization.
import { writeFile } from 'node:fs/promises';
import { execFile, spawn } from 'node:child_process';
import { promisify } from 'node:util';
import path from 'node:path';

const [port, output, mode, graphicsPath] = process.argv.slice(2);
const play = mode === '--play';
if (!/^\d+$/.test(port) || !output || (mode && (!play || !graphicsPath))) throw Error('Usage: node tests/probe-media.mjs <debug-port> <output-json> [--play <graphics-test-exe>]');
let target;
for (let attempt = 0; attempt < 200; ++attempt) {
  try { target = (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find(page => page.url === 'https://app.xin-gamemate.invalid/index.html'); } catch {}
  if (target) break;
  await new Promise(resolve => setTimeout(resolve, 100));
}
if (!target) throw Error('The isolated CEF host did not start. Check its exit code and host.log.');
async function connect(target) {
  if (!target) throw Error('The expected CEF page was not created.');
  const socket = new WebSocket(target.webSocketDebuggerUrl), pending = new Map(), mediaProperties = []; let next = 0;
  await new Promise((resolve, reject) => { socket.addEventListener('open', resolve, { once: true }); socket.addEventListener('error', reject, { once: true }); });
  socket.addEventListener('message', event => {
    const message = JSON.parse(event.data), request = pending.get(message.id);
    if (message.method === 'Media.playerPropertiesChanged') mediaProperties.push(...message.params.properties.filter(item => /codec|decoder|track|resolution/i.test(item.name)));
    if (!request) return;
    pending.delete(message.id); clearTimeout(request.timer);
    message.error ? request.reject(Error(message.error.message)) : request.resolve(message.result);
  });
  const send = (method, params) => new Promise((resolve, reject) => {
    const id = ++next, timer = setTimeout(() => { pending.delete(id); reject(Error(method + ' timed out.')); }, 15000);
    pending.set(id, { resolve, reject, timer }); socket.send(JSON.stringify({ id, method, params }));
  });
  const evaluate = async (expression, userGesture = false) => {
    const result = await send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true, userGesture });
    if (result.exceptionDetails) throw Error(result.exceptionDetails.exception?.description ?? result.exceptionDetails.text);
    return result.result.value;
  };
  const call = (method, params) => evaluate(`new Promise((resolve,reject)=>window.gamemateQuery({request:${JSON.stringify(JSON.stringify({version:1,method,...(params?{params}:{})}))},persistent:false,onSuccess:value=>resolve(JSON.parse(value)),onFailure:(code,message)=>reject(Error(message))}))`);
  return { send, evaluate, call, mediaProperties, close() { socket.close(); for (const request of pending.values()) clearTimeout(request.timer); } };
}
const main = await connect(target);
let web, graphics;
try {
  for(let attempt=0;attempt<100;++attempt){if(await main.evaluate(`typeof window.gamemateQuery==='function'`))break;await new Promise(resolve=>setTimeout(resolve,100));}
  await main.call('app.info');
  const result = await main.evaluate(`(()=>{const video=document.createElement('video');return {ua:navigator.userAgent,codecs:Object.fromEntries(['video/mp4; codecs="avc1.42E01E"','audio/mp4; codecs="mp4a.40.2"','video/webm; codecs="vp8"','video/webm; codecs="vp9"','video/mp4; codecs="av01.0.04M.08"'].map(type=>[type,{canPlay:video.canPlayType(type),mse:MediaSource.isTypeSupported(type)}]))}})()`);
  if (play) {
    graphics = spawn(path.resolve(graphicsPath), ['--serve', '0'], { windowsHide: true, stdio: 'ignore' });
    await new Promise((resolve, reject) => { graphics.once('spawn', resolve); graphics.once('error', reject); });
    let recognized = false;
    for(let attempt=0;attempt<200;++attempt){
      recognized=(await main.call('session.status')).entries.some(entry=>entry.status==='running');
      if(recognized)break;await new Promise(resolve=>setTimeout(resolve,100));
    }
    if(!recognized)throw Error('The explicitly imported graphics fixture was not recognized.');
    const run = promisify(execFile);
    try { await run(path.resolve(graphicsPath), ['--focus', String(graphics.pid)], { windowsHide: true }); }
    catch (error) {
      if(error.code!==3)throw error;
      await writeFile(output + '.focus-required.json', JSON.stringify({pid:graphics.pid,program:path.resolve(graphicsPath)}));
      console.log('Waiting for the explicit graphics verification window to be clicked; no playback checks will be skipped.');
      let foreground=false;
      for(let attempt=0;attempt<360;++attempt){
        if(graphics.exitCode!==null)throw Error('The graphics verification window was closed before playback checks.');
        try { await run(path.resolve(graphicsPath), ['--foreground', String(graphics.pid)], {windowsHide:true});foreground=true;break; }
        catch (focusError) { if(focusError.code!==3)throw focusError; }
        await new Promise(resolve=>setTimeout(resolve,500));
      }
      if(!foreground)throw Error('Click the graphics verification window to run the playback checks.');
    }
  }
  let companionTarget;
  for(let attempt=0;attempt<200;++attempt){
    const list=await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
    companionTarget=list.find(page=>play ? page.url.includes('#companion/') : page.url.endsWith('#entry'));
    if(companionTarget)break;await new Promise(resolve=>setTimeout(resolve,100));
  }
  const companion=await connect(companionTarget);
  try {
    for(let attempt=0;attempt<100;++attempt){if(await companion.evaluate(`typeof window.gamemateQuery==='function'`))break;await new Promise(resolve=>setTimeout(resolve,100));}
    await companion.call('app.info');
    if (play) {
      await companion.call('window.show');
      for(let attempt=0;attempt<100;++attempt){if(await companion.evaluate(`!!document.querySelector('.companion-nav')`))break;await new Promise(resolve=>setTimeout(resolve,100));}
      await companion.evaluate(`document.querySelectorAll('.companion-nav button')[1].click()`);
    }
    await companion.call('browser.bounds',{x:0,y:0,width:600,height:450});
    await companion.call('browser.open',{source:'bilibili',query:'Muse Dash'});
    let page;
    for(let attempt=0;attempt<100;++attempt){page=(await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find(item=>!item.url.startsWith('https://app.xin-gamemate.invalid'));if(page)break;await new Promise(resolve=>setTimeout(resolve,100));}
    web=await connect(page);
    await web.send('Page.enable');
    if(play)await web.send('Media.enable');
    await web.send('Page.addScriptToEvaluateOnNewDocument',{source:`window.__mediaProbe=[];const record=(api,type,result)=>{if(!window.__mediaProbe.some(item=>item.api===api&&item.type===type))window.__mediaProbe.push({api,type,result})};const play=HTMLMediaElement.prototype.canPlayType;HTMLMediaElement.prototype.canPlayType=function(type){const result=play.call(this,type);record('canPlayType',type,result);return result};const supported=MediaSource.isTypeSupported;MediaSource.isTypeSupported=function(type){const result=supported.call(this,type);record('isTypeSupported',type,result);return result};const add=MediaSource.prototype.addSourceBuffer;MediaSource.prototype.addSourceBuffer=function(type){record('addSourceBuffer',type,MediaSource.isTypeSupported(type));return add.call(this,type)}`});
    await web.send('Page.navigate',{url:'https://www.bilibili.com/video/BV1hd4y1G7Xj/'});
    await new Promise(resolve=>setTimeout(resolve,12000));
    result.bilibili=await web.evaluate(`(()=>{const dash=window.__playinfo__?.data?.dash;return {url:location.origin+location.pathname,html5Error:document.body.innerText.includes('不支持 HTML5'),siteBlock:document.title.includes('412')||document.body.innerText.includes('访问限制'),mediaTypes:window.__mediaProbe??[],videoCodecs:dash?.video?.map(track=>track.codecs),audioCodecs:dash?.audio?.map(track=>track.codecs),media:[...document.querySelectorAll('video')].map(video=>({readyState:video.readyState,networkState:video.networkState,error:video.error?{code:video.error.code,message:video.error.message}:null}))}})()`);
    if (play && !result.bilibili.html5Error && !result.bilibili.siteBlock) {
      result.bilibili.playback = await web.evaluate(`(async()=>{
        const video=document.querySelector('video'); if(!video)return {passed:false,reason:'No video element was created'};
        video.scrollIntoView({block:'center'});video.muted=true;await video.play();
        const before={time:video.currentTime,frames:video.getVideoPlaybackQuality().totalVideoFrames};
        await new Promise(resolve=>setTimeout(resolve,1800));
        const advanced=video.currentTime>before.time+0.3 && video.getVideoPlaybackQuality().totalVideoFrames>before.frames+3;
        video.pause();const paused=video.paused;
        const seekTo=Math.min(video.currentTime+2,video.duration-1);
        const sought=Number.isFinite(seekTo)&&seekTo>=0 ? await new Promise(resolve=>{
          const timer=setTimeout(()=>resolve(false),4000);video.addEventListener('seeked',()=>{clearTimeout(timer);resolve(Math.abs(video.currentTime-seekTo)<0.5)},{once:true});video.currentTime=seekTo;
        }) : false;
        const resumeFrom=video.currentTime;await video.play();await new Promise(resolve=>setTimeout(resolve,700));
        const resumed=video.currentTime>resumeFrom+0.1;video.pause();
        return {passed:advanced&&paused&&sought&&resumed&&!video.error,advanced,paused,sought,resumed,time:video.currentTime,duration:video.duration,
          frames:video.getVideoPlaybackQuality().totalVideoFrames,width:video.videoWidth,height:video.videoHeight,audioBytes:video.webkitAudioDecodedByteCount,error:video.error?{code:video.error.code,message:video.error.message}:null};
      })()`, true);
      result.bilibili.playerProperties = web.mediaProperties;
      await writeFile(output + '.bilibili.png', Buffer.from((await web.send('Page.captureScreenshot',{format:'png'})).data,'base64'));
    }
  } catch(error) { result.websiteProbeError=error.message; } finally { companion.close(); }
  await writeFile(output, JSON.stringify(result, null, 2));
  console.log(JSON.stringify(result, null, 2));
} finally {
  try { await main.evaluate(`window.gamemateQuery({request:JSON.stringify({version:1,method:'app.quit'}),persistent:false,onSuccess:()=>{},onFailure:()=>{}});true`); } catch {}
  web?.close(); main.close(); graphics?.kill();
}
