import { useEffect, useId, useLayoutEffect, useRef, useState } from 'react';
import type { ReactNode } from 'react';
import { ArrowLeft, ArrowRight, ChevronDown, Globe, LoaderCircle, Minus, Monitor, Plus, RotateCw, Search, Smartphone, X } from 'lucide-react';
import { callHost, HostError } from './host';

interface BrowserState {
  tabs: { id: number; title: string; desktop?: boolean }[];
  selected: number;
  desktopMode?: boolean;
  sessionReady: boolean;
  ready: boolean;
  loading: boolean;
  error: string;
  storageError: string;
  canBack: boolean;
  canForward: boolean;
  zoomPercent?: number;
  defaultZoomPercent?: number;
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
  const [zoomMenuOpen, setZoomMenuOpen] = useState(false);
  const zoomPopoverId = useId();
  const zoomTrigger = useRef<HTMLButtonElement>(null);
  const zoomPopover = useRef<HTMLDivElement>(null);
  const viewport = useRef<HTMLDivElement>(null);
  const tabStrip = useRef<HTMLDivElement>(null);
  const searchInput = useRef<HTMLInputElement>(null);
  const focusAfterClose = useRef(false);
  const ready = state?.ready ?? false;

  useLayoutEffect(() => {
    if (!zoomMenuOpen || !zoomPopover.current || !zoomTrigger.current) return;
    const pop = zoomPopover.current;
    const positionPopover = () => {
      const rect = zoomTrigger.current?.getBoundingClientRect();
      if (!rect) return;
      pop.style.left = Math.max(8, Math.min(rect.right - pop.offsetWidth, innerWidth - pop.offsetWidth - 8)) + 'px';
      pop.style.top = Math.max(8, Math.min(rect.bottom + 6, innerHeight - pop.offsetHeight - 8)) + 'px';
    };
    positionPopover();
    window.addEventListener('resize', positionPopover);
    return () => window.removeEventListener('resize', positionPopover);
  }, [zoomMenuOpen]);

  useEffect(() => {
    if (!active && zoomMenuOpen) zoomPopover.current?.hidePopover();
  }, [active, zoomMenuOpen]);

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

  useEffect(() => {
    const onZoomChanged = (event: Event) => {
      const percent = (event as CustomEvent<{ zoomPercent?: number }>).detail?.zoomPercent;
      if (typeof percent === 'number') {
        setState(prev => (prev ? { ...prev, zoomPercent: percent } : prev));
      }
    };
    window.addEventListener('gamemate-browser-zoom', onZoomChanged);
    return () => window.removeEventListener('gamemate-browser-zoom', onZoomChanged);
  }, []);

  useEffect(() => {
    if (!active) return;
    const onKeyDown = (event: KeyboardEvent) => {
      if (!event.ctrlKey || event.altKey || event.metaKey) return;
      if (event.key === '+' || event.key === '=' || event.code === 'NumpadAdd') {
        event.preventDefault();
        void callHost<BrowserState>('browser.action', { entryId, action: 'zoomIn' }).then(setState).catch(reason => setError(errorText(reason)));
      } else if (event.key === '-' || event.key === '_' || event.code === 'NumpadSubtract') {
        event.preventDefault();
        void callHost<BrowserState>('browser.action', { entryId, action: 'zoomOut' }).then(setState).catch(reason => setError(errorText(reason)));
      } else if (event.key === '0' || event.code === 'Numpad0') {
        event.preventDefault();
        void callHost<BrowserState>('browser.action', { entryId, action: 'zoomReset' }).then(setState).catch(reason => setError(errorText(reason)));
      }
    };
    window.addEventListener('keydown', onKeyDown);
    return () => window.removeEventListener('keydown', onKeyDown);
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
  const zoomPercent = state?.zoomPercent ?? 100;
  const defaultZoomPercent = state?.defaultZoomPercent ?? 100;
  const isCustomZoom = zoomPercent !== defaultZoomPercent;
  const desktopMode = state?.desktopMode ?? true;

  return <section className="companion-browser" aria-label="攻略搜索" hidden={!active}>
    <header className="companion-header">
      {navBar}
      <div className="companion-drag-spacer companion-browser-drag-spacer" aria-hidden="true" />
      <form className="companion-search" onSubmit={event => { event.preventDefault(); void search(); }}>
        <div className="companion-browser-tools">
          <button type="button" className="icon-button" aria-label="网页后退" disabled={!state?.canBack} onClick={() => action('back')}><ArrowLeft size={15} /></button>
          <button type="button" className="icon-button" aria-label="网页前进" disabled={!state?.canForward} onClick={() => action('forward')}><ArrowRight size={15} /></button>
          <button type="button" className="icon-button" aria-label="重新加载网页" disabled={!state?.selected} onClick={() => action('reload')}>{state?.loading ? <LoaderCircle className="spin" size={15} /> : <RotateCw size={14} />}</button>
        </div>
        <div className="companion-source-select">
          <select aria-label="搜索来源" value={source} onChange={event => setSource(event.target.value)}>
            <option value="baidu">百度</option>
            <option value="google">谷歌</option>
            <option value="bing">必应</option>
            <option value="bilibili">哔哩哔哩</option>
            <option value="youtube">YouTube</option>
            <option value="xiaoheihe">小黑盒</option>
          </select>
          <ChevronDown size={12} aria-hidden="true" />
        </div>
        <input ref={searchInput} aria-label="搜索攻略" placeholder="搜索攻略关键词…" value={query} maxLength={300} onChange={event => setQuery(event.target.value)} />
        <button className="icon-button companion-search-submit" type="submit" title="在新标签搜索" aria-label="搜索" disabled={!state?.sessionReady || (!query.trim() && !gameName)}><Search size={15} /></button>
        <button
          type="button"
          className={'icon-button companion-view-mode' + (desktopMode ? ' is-desktop' : '')}
          aria-label={desktopMode ? '当前为桌面版网页，点击切换移动版' : '当前为移动版网页，点击切换桌面版'}
          aria-pressed={desktopMode}
          title={desktopMode ? '当前：桌面版网页（点击切换为移动版）' : '当前：移动版网页（点击切回桌面版）'}
          disabled={!state}
          onClick={() => action('toggleViewMode')}
        >
          {desktopMode ? <Monitor size={14} /> : <Smartphone size={14} />}
        </button>
        <div className={'companion-zoom-control' + (isCustomZoom ? ' is-custom' : '')} role="group" aria-label="网页缩放">
          <button type="button" className="icon-button companion-zoom-step" aria-label="缩小网页" title="缩小网页（Ctrl+-）" disabled={zoomPercent <= 60} onClick={() => action('zoomOut')}><Minus size={12} /></button>
          <button ref={zoomTrigger} type="button" className="companion-zoom-value" popoverTarget={zoomPopoverId} aria-haspopup="dialog" aria-expanded={zoomMenuOpen}
            aria-label={`网页缩放 ${zoomPercent}%`} title="调整网页缩放（Ctrl+滚轮 / Ctrl+± / Ctrl+0）">
            <span>{zoomPercent}%</span>
            <ChevronDown size={10} className="companion-zoom-caret" aria-hidden="true" />
          </button>
          <button type="button" className="icon-button companion-zoom-step" aria-label="放大网页" title="放大网页（Ctrl++）" disabled={zoomPercent >= 150} onClick={() => action('zoomIn')}><Plus size={12} /></button>
        </div>
        <div id={zoomPopoverId} ref={zoomPopover} popover="auto" role="dialog" aria-label="网页缩放调节" className="companion-zoom-popover"
          onToggle={event => setZoomMenuOpen(event.newState === 'open')}>
          <button type="button" className="icon-button" aria-label="缩小网页" disabled={zoomPercent <= 60} onClick={() => action('zoomOut')}><Minus size={13} /></button>
          <button type="button" className="companion-zoom-reset-btn" disabled={!isCustomZoom} title="还原默认缩放（Ctrl+0）" onClick={() => action('zoomReset')}>{zoomPercent}%</button>
          <button type="button" className="icon-button" aria-label="放大网页" disabled={zoomPercent >= 150} onClick={() => action('zoomIn')}><Plus size={13} /></button>
        </div>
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
