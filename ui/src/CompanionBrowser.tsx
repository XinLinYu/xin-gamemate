import { useEffect, useLayoutEffect, useRef, useState } from 'react';
import { ArrowLeft, ArrowRight, LoaderCircle, RotateCw, Search } from 'lucide-react';
import { callHost } from './host';

interface BrowserState { loading: boolean; error: string; canBack: boolean; canForward: boolean }
export function CompanionBrowser({ gameName, active }: { gameName: string; active: boolean }) {
  const [query, setQuery] = useState('');
  const [source, setSource] = useState('baidu');
  const [opened, setOpened] = useState(false);
  const [state, setState] = useState<BrowserState>({ loading: false, error: '', canBack: false, canForward: false });
  const viewport = useRef<HTMLDivElement>(null);
  const error = (reason: unknown) => setState(previous => ({ ...previous, loading: false, error: reason instanceof Error ? reason.message : '网页暂时无法打开。' }));
  useLayoutEffect(() => {
    const element = viewport.current;
    if (!element || !active) return;
    const position = () => {
      const rect = element.getBoundingClientRect();
      const style = document.documentElement.style;
      for (const [key, value] of Object.entries({ x: rect.x, y: rect.y, right: rect.right, bottom: rect.bottom })) style.setProperty('--web-' + key, (opened ? value : 0) + 'px');
      void callHost('browser.bounds', { x: Math.floor(rect.x), y: Math.floor(rect.y), width: Math.floor(rect.width), height: Math.floor(rect.height) }).catch(error);
    };
    position();
    const observer = new ResizeObserver(position);
    observer.observe(element);
    return () => { observer.disconnect(); for (const key of ['x', 'y', 'right', 'bottom']) document.documentElement.style.removeProperty('--web-' + key); };
  }, [active, opened]);
  useEffect(() => {
    void callHost('browser.action', { action: active ? 'show' : 'hide' }).catch(error);
    return () => { void callHost('browser.action', { action: 'hide' }).catch(() => {}); };
  }, [active]);
  useEffect(() => {
    let current = true;
    const timer = window.setInterval(() => { void callHost<BrowserState>('browser.status').then(value => { if (current) setState(value); }).catch(reason => { if (current) error(reason); }); }, 600);
    return () => { current = false; clearInterval(timer); };
  }, []);
  const search = async () => {
    const text = [gameName, query.trim()].filter(Boolean).join(' ');
    if (!text) return;
    setState(previous => ({ ...previous, loading: true, error: '' }));
    try { await callHost('browser.open', { source, query: text }); setOpened(true); } catch (reason) { error(reason); }
  };
  return <section className="companion-browser" aria-label="攻略搜索" hidden={!active}>
    <form className="companion-search" onSubmit={event => { event.preventDefault(); void search(); }}>
      <div className="companion-browser-tools"><button type="button" className="icon-button" aria-label="网页后退" disabled={!state.canBack} onClick={() => { void callHost('browser.action', { action: 'back' }).catch(error); }}><ArrowLeft size={16} /></button><button type="button" className="icon-button" aria-label="网页前进" disabled={!state.canForward} onClick={() => { void callHost('browser.action', { action: 'forward' }).catch(error); }}><ArrowRight size={16} /></button><button type="button" className="icon-button" aria-label="重新加载网页" disabled={!opened} onClick={() => { void callHost('browser.action', { action: 'reload' }).catch(error); }}>{state.loading ? <LoaderCircle className="spin" size={16} /> : <RotateCw size={16} />}</button></div>
      <select aria-label="搜索来源" value={source} onChange={event => setSource(event.target.value)}><option value="baidu">百度</option><option value="google">谷歌</option><option value="bing">必应</option><option value="bilibili">哔哩哔哩</option><option value="youtube">YouTube</option></select>
      <input aria-label="搜索攻略" placeholder="搜索攻略或视频" value={query} maxLength={300} onChange={event => setQuery(event.target.value)} />
      <button className="icon-button" type="submit" title="搜索" aria-label="搜索" disabled={!query.trim() && !gameName}><Search size={17} /></button>
    </form>
    {state.error && <p className="browser-error" role="alert">{state.error}</p>}
    <div className="web-viewport" ref={viewport} role="region" aria-label="网页内容">{!opened && <div className="dialog-empty"><Search size={28} strokeWidth={1.4} /><p>选择来源，查阅当前游戏的攻略。</p></div>}</div>
  </section>;
}
