import { useEffect, useLayoutEffect, useRef, useState } from 'react';
import type { ReactNode } from 'react';
import { ArrowLeft, ArrowRight, Globe, LoaderCircle, RotateCw, Search, X } from 'lucide-react';
import { callHost, HostError } from './host';

interface BrowserState {
  tabs: { id: number; title: string }[];
  selected: number;
  sessionReady: boolean;
  ready: boolean;
  loading: boolean;
  error: string;
  storageError: string;
  canBack: boolean;
  canForward: boolean;
}

const errorText = (reason: unknown) => reason instanceof Error ? reason.message : '网页暂时无法打开，请重试。';

export function CompanionBrowser({
  entryId,
  gameName,
  active,
  navBar,
  windowActions,
}: {
  entryId: string;
  gameName: string;
  active: boolean;
  navBar: ReactNode;
  windowActions: ReactNode;
}) {
  const [query, setQuery] = useState('');
  const [source, setSource] = useState('baidu');
  const [state, setState] = useState<BrowserState | null>(null);
  const [error, setError] = useState('');
  const viewport = useRef<HTMLDivElement>(null);
  const tabStrip = useRef<HTMLDivElement>(null);
  const searchInput = useRef<HTMLInputElement>(null);
  const focusAfterClose = useRef(false);
  const ready = state?.ready ?? false;

  useLayoutEffect(() => {
    const element = viewport.current;
    if (!element || !active) return;
    const position = () => {
      const rect = element.getBoundingClientRect();
      const style = document.documentElement.style;
      for (const [key, value] of Object.entries({ x: rect.x, y: rect.y, right: rect.right, bottom: rect.bottom })) {
        style.setProperty('--web-' + key, (ready ? value : 0) + 'px');
      }
      void callHost('browser.bounds', {
        entryId,
        x: Math.floor(rect.x),
        y: Math.floor(rect.y),
        width: Math.floor(rect.width),
        height: Math.floor(rect.height),
      }).catch(reason => {
        if (!(reason instanceof HostError && reason.code === 409)) setError(errorText(reason));
      });
    };
    position();
    const observer = new ResizeObserver(position);
    observer.observe(element);
    return () => {
      observer.disconnect();
      for (const key of ['x', 'y', 'right', 'bottom']) document.documentElement.style.removeProperty('--web-' + key);
    };
  }, [active, entryId, ready]);

  useEffect(() => {
    let current = true;
    const update = (operation: Promise<BrowserState>) => {
      void operation.then(value => { if (current) setState(value); }).catch(reason => { if (current) setError(errorText(reason)); });
    };
    update(callHost<BrowserState>('browser.action', { entryId, action: active ? 'show' : 'hide' }));
    const timer = active ? window.setInterval(() => update(callHost<BrowserState>('browser.status', { entryId })), 600) : undefined;
    return () => { current = false; clearInterval(timer); };
  }, [active, entryId]);

  useLayoutEffect(() => {
    if (!active) return;
    const current = tabStrip.current?.querySelector<HTMLButtonElement>('[aria-current="page"]');
    current?.scrollIntoView({ block: 'nearest', inline: 'nearest' });
    if (focusAfterClose.current) {
      focusAfterClose.current = false;
      (current ?? searchInput.current)?.focus({ preventScroll: true });
    }
  }, [active, state?.selected, state?.tabs.length]);

  const command = async (method: 'browser.open' | 'browser.action', params: Record<string, unknown>, focus = false) => {
    setError('');
    try {
      const next = await callHost<BrowserState>(method, { entryId, ...params });
      focusAfterClose.current = focus;
      setState(next);
    } catch (reason) {
      setError(errorText(reason));
    }
  };

  const search = async () => {
    const text = [gameName, query.trim()].filter(Boolean).join(' ');
    if (!text) return;
    await command('browser.open', { source, query: text });
  };

  const action = (name: string) => { void command('browser.action', { action: name }); };
  const problem = error || state?.error;

  return <section className="companion-browser" aria-label="攻略搜索" hidden={!active}>
    <header className="companion-header">
      {navBar}
      <form className="companion-search" onSubmit={event => { event.preventDefault(); void search(); }}>
        <div className="companion-browser-tools">
          <button type="button" className="icon-button" aria-label="网页后退" disabled={!state?.canBack} onClick={() => action('back')}><ArrowLeft size={15} /></button>
          <button type="button" className="icon-button" aria-label="网页前进" disabled={!state?.canForward} onClick={() => action('forward')}><ArrowRight size={15} /></button>
          <button type="button" className="icon-button" aria-label="重新加载网页" disabled={!state?.selected} onClick={() => action('reload')}>{state?.loading ? <LoaderCircle className="spin" size={15} /> : <RotateCw size={14} />}</button>
        </div>
        <select aria-label="搜索来源" value={source} onChange={event => setSource(event.target.value)}>
          <option value="baidu">百度</option>
          <option value="google">谷歌</option>
          <option value="bing">必应</option>
          <option value="bilibili">哔哩哔哩</option>
          <option value="youtube">YouTube</option>
        </select>
        <input ref={searchInput} aria-label="搜索攻略" placeholder="搜索攻略关键词…" value={query} maxLength={300} onChange={event => setQuery(event.target.value)} />
        <button className="icon-button companion-search-submit" type="submit" title="在新标签搜索" aria-label="搜索" disabled={!state?.sessionReady || (!query.trim() && !gameName)}><Search size={15} /></button>
      </form>
      {windowActions}
    </header>

    {!!state?.tabs.length && <div className="guide-tabs" role="group" aria-label="攻略标签页" ref={tabStrip}>
      {state.tabs.map(tab => <div className="guide-tab" key={tab.id}>
        <button className="guide-tab-label" type="button" aria-current={tab.id === state.selected ? 'page' : undefined} title={tab.title}
          onClick={() => { void command('browser.action', { action: 'select', tabId: tab.id }); }}>
          <Globe size={12} /><span>{tab.title}</span>
        </button>
        <button className="guide-tab-close" type="button" title="关闭标签页" aria-label={'关闭标签页：' + tab.title}
          onClick={event => { void command('browser.action', { action: 'close', tabId: tab.id }, event.currentTarget === document.activeElement); }}>
          <X size={13} />
        </button>
      </div>)}
    </div>}

    {problem && <p className="browser-error" role="alert">{problem}</p>}
    {state?.storageError && <div className="browser-error browser-storage-error"><span role="alert">{state.storageError}</span><button type="button" onClick={() => action('retry')}>重试</button></div>}

    <div className="web-viewport" ref={viewport} role="region" aria-label="网页内容" aria-busy={state?.loading}>
      {!ready && <div className="dialog-empty">
        {!state || state.loading ? <><LoaderCircle className="spin" size={20} /><p>{state ? '正在打开网页…' : '正在恢复攻略页面…'}</p></> :
          state.selected ? <><Globe size={24} strokeWidth={1.4} /><button className="secondary-button" type="button" onClick={() => action('reload')}>重新加载网页</button></> :
            state.sessionReady && <><Search size={24} strokeWidth={1.4} /><p>搜索 BOSS、支线或任务，自动附带当前游戏名称</p></>}
      </div>}
    </div>
  </section>;
}
