// Run only against an isolated --gamemate-test host. Records the packaged
// browser's media capability and a public Bilibili player's initialization.
import { writeFile } from 'node:fs/promises';

const [port, output] = process.argv.slice(2);
if (!/^\d+$/.test(port) || !output) throw Error('Usage: node tests/probe-media.mjs <debug-port> <output-json>');
let target;
for (let attempt = 0; attempt < 200; ++attempt) {
  try { target = (await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find(page => page.url === 'https://app.xin-gamemate.invalid/index.html'); } catch {}
  if (target) break;
  await new Promise(resolve => setTimeout(resolve, 100));
}
if (!target) throw Error('The isolated CEF host did not start. Check its exit code and host.log.');
async function connect(target) {
  if (!target) throw Error('The expected CEF page was not created.');
  const socket = new WebSocket(target.webSocketDebuggerUrl), pending = new Map(); let next = 0;
  await new Promise((resolve, reject) => { socket.addEventListener('open', resolve, { once: true }); socket.addEventListener('error', reject, { once: true }); });
  socket.addEventListener('message', event => {
    const message = JSON.parse(event.data), request = pending.get(message.id);
    if (!request) return;
    pending.delete(message.id); clearTimeout(request.timer);
    message.error ? request.reject(Error(message.error.message)) : request.resolve(message.result);
  });
  const send = (method, params) => new Promise((resolve, reject) => {
    const id = ++next, timer = setTimeout(() => { pending.delete(id); reject(Error(method + ' timed out.')); }, 15000);
    pending.set(id, { resolve, reject, timer }); socket.send(JSON.stringify({ id, method, params }));
  });
  const evaluate = async expression => {
    const result = await send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true });
    if (result.exceptionDetails) throw Error(result.exceptionDetails.exception?.description ?? result.exceptionDetails.text);
    return result.result.value;
  };
  const call = (method, params) => evaluate(`new Promise((resolve,reject)=>window.gamemateQuery({request:${JSON.stringify(JSON.stringify({version:1,method,...(params?{params}:{})}))},persistent:false,onSuccess:value=>resolve(JSON.parse(value)),onFailure:(code,message)=>reject(Error(message))}))`);
  return { send, evaluate, call, close() { socket.close(); for (const request of pending.values()) clearTimeout(request.timer); } };
}
const main = await connect(target);
let web;
try {
  for(let attempt=0;attempt<100;++attempt){if(await main.evaluate(`typeof window.gamemateQuery==='function'`))break;await new Promise(resolve=>setTimeout(resolve,100));}
  await main.call('app.info');
  const result = await main.evaluate(`(()=>{const video=document.createElement('video');return {ua:navigator.userAgent,codecs:Object.fromEntries(['video/mp4; codecs="avc1.42E01E"','audio/mp4; codecs="mp4a.40.2"','video/webm; codecs="vp8"','video/webm; codecs="vp9"','video/mp4; codecs="av01.0.04M.08"'].map(type=>[type,{canPlay:video.canPlayType(type),mse:MediaSource.isTypeSupported(type)}]))}})()`);
  const list=await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
  const companion=await connect(list.find(page=>page.url.endsWith('#entry')));
  try {
    for(let attempt=0;attempt<100;++attempt){if(await companion.evaluate(`typeof window.gamemateQuery==='function'`))break;await new Promise(resolve=>setTimeout(resolve,100));}
    await companion.call('app.info');
    await companion.call('browser.bounds',{x:0,y:0,width:600,height:450});
    await companion.call('browser.open',{source:'bilibili',query:'Muse Dash'});
    let page;
    for(let attempt=0;attempt<100;++attempt){page=(await (await fetch(`http://127.0.0.1:${port}/json/list`)).json()).find(item=>!item.url.startsWith('https://app.xin-gamemate.invalid'));if(page)break;await new Promise(resolve=>setTimeout(resolve,100));}
    web=await connect(page);
    await web.send('Page.enable');
    await web.send('Page.addScriptToEvaluateOnNewDocument',{source:`window.__mediaProbe=[];const record=(api,type,result)=>{if(!window.__mediaProbe.some(item=>item.api===api&&item.type===type))window.__mediaProbe.push({api,type,result})};const play=HTMLMediaElement.prototype.canPlayType;HTMLMediaElement.prototype.canPlayType=function(type){const result=play.call(this,type);record('canPlayType',type,result);return result};const supported=MediaSource.isTypeSupported;MediaSource.isTypeSupported=function(type){const result=supported.call(this,type);record('isTypeSupported',type,result);return result};const add=MediaSource.prototype.addSourceBuffer;MediaSource.prototype.addSourceBuffer=function(type){record('addSourceBuffer',type,MediaSource.isTypeSupported(type));return add.call(this,type)}`});
    await web.send('Page.navigate',{url:'https://www.bilibili.com/video/BV1hd4y1G7Xj/'});
    await new Promise(resolve=>setTimeout(resolve,12000));
    result.bilibili=await web.evaluate(`(()=>{const dash=window.__playinfo__?.data?.dash;return {url:location.origin+location.pathname,html5Error:document.body.innerText.includes('不支持 HTML5'),siteBlock:document.title.includes('412')||document.body.innerText.includes('访问限制'),mediaTypes:window.__mediaProbe??[],videoCodecs:dash?.video?.map(track=>track.codecs),audioCodecs:dash?.audio?.map(track=>track.codecs),media:[...document.querySelectorAll('video')].map(video=>({readyState:video.readyState,networkState:video.networkState,error:video.error?{code:video.error.code,message:video.error.message}:null}))}})()`);
  } catch(error) { result.websiteProbeError=error.message; } finally { companion.close(); }
  await writeFile(output, JSON.stringify(result, null, 2));
  console.log(JSON.stringify(result, null, 2));
} finally {
  try { await main.evaluate(`window.gamemateQuery({request:JSON.stringify({version:1,method:'app.quit'}),persistent:false,onSuccess:()=>{},onFailure:()=>{}});true`); } catch {}
  web?.close(); main.close();
}
