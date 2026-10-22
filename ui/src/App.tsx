import { useCallback, useEffect, useId, useImperativeHandle, useLayoutEffect, useRef, useState } from 'react';
import type { ReactNode, Ref } from 'react';
import { flushSync } from 'react-dom';
import { ChevronDown, ChevronRight, CircleAlert, Download, FolderOpen, Gamepad2, LayoutGrid, List, LoaderCircle, Minus, MoreHorizontal, PanelLeftClose, PanelLeftOpen, Play, Plus, Search, Settings, SlidersHorizontal, Square, SquareStack, Trash2, X } from 'lucide-react';
import { callHost } from './host';
import type { GameEntry, HostInfo, Preferences } from './host';
import appLogo from './assets/xingamemate-icon.png';
import { Toast, useFeedback } from './Toast';

const sourceName = (source: GameEntry['source']) => source === 'steam' ? 'Steam' : '手动添加';
const errorText = (reason: unknown) => reason instanceof Error ? reason.message : '操作未能完成，请重试。';

function useSelectionIndicator(selection: string) {
  const ref = useRef<HTMLDivElement>(null);
  useLayoutEffect(() => {
    const group = ref.current;
    if (!group) return;
    const position = () => {
      const selected = group.querySelector<HTMLButtonElement>('[aria-pressed="true"]');
      if (!selected) return;
      group.style.setProperty('--selection-x', selected.offsetLeft + 'px');
      group.style.setProperty('--selection-width', selected.offsetWidth + 'px');
    };
    position();
    const observer = new ResizeObserver(position);
    observer.observe(group);
    return () => observer.disconnect();
  }, [selection]);
  return ref;
}

function transitionLibrary(update: () => void) {
  return document.startViewTransition(() => flushSync(update));
}

interface ModalHandle { close: () => void }

function Modal({ ref: handle, title, children, busy, className = '', onClose }: { ref?: Ref<ModalHandle>; title: string; children: ReactNode; busy?: boolean; className?: string; onClose: () => void }) {
  const ref = useRef<HTMLDialogElement>(null);
  const titleId = useId();
  const [closing, setClosing] = useState(false);
  const timer = useRef<number | undefined>(undefined);
  const opener = useRef<HTMLElement | null>(null);
  const close = () => {
    if (timer.current !== undefined) return;
    setClosing(true);
    timer.current = window.setTimeout(() => {
      ref.current?.close();
      if (!opener.current?.isConnected) document.querySelector<HTMLButtonElement>('button[title="游戏库"]')?.focus();
      onClose();
    }, 180);
  };
  useImperativeHandle(handle, () => ({ close }));
  useLayoutEffect(() => {
    const dialog = ref.current!;
    opener.current = document.activeElement instanceof HTMLElement ? document.activeElement : null;
    dialog.showModal();
    return () => { window.clearTimeout(timer.current); dialog.close(); };
  }, []);
  return <dialog ref={ref} className={'modal ' + className} data-closing={closing} aria-labelledby={titleId} onCancel={event => { event.preventDefault(); if (!busy) close(); }} onClick={event => { if (event.target === event.currentTarget && !busy) close(); }}>
    <section className="modal-content" inert={closing}>
      <header className="modal-header"><h2 id={titleId}>{title}</h2><button className="icon-button" aria-label="关闭对话框" disabled={busy || closing} onClick={close}><X size={19} /></button></header>
      {children}
    </section>
  </dialog>;
}

function PreferenceSelect({ id, value, disabled, onChange, children }: { id: string; value: string; disabled: boolean; onChange: (value: string) => void; children: ReactNode }) {
  return <div className="preference-select"><select id={id} value={value} disabled={disabled} onChange={event => onChange(event.target.value)}>{children}</select><ChevronDown size={14} aria-hidden="true" /></div>;
}

function GameCard({ game, opening, disabled, onOpen, onRemove }: { game: GameEntry; opening: boolean; disabled: boolean; onOpen: () => void; onRemove: () => void }) {
  const [failedCover, setFailedCover] = useState(false);
  const tone = [...game.name].reduce((total, character) => total + character.codePointAt(0)!, 0) % 4;
  return <article className="game-card" aria-label={game.name}>
    <button className={'game-cover tone-' + tone} aria-label={'打开游戏：' + game.name} disabled={disabled} aria-busy={opening} onClick={onOpen}>
      {game.cover && !failedCover ? <img src={game.cover} alt="" loading="lazy" decoding="async" onError={() => setFailedCover(true)} /> : <span className="cover-fallback"><Gamepad2 size={40} strokeWidth={1} /><span>{game.name}</span></span>}
      <span className="open-game">{opening ? <LoaderCircle size={17} className="spin" /> : <Play size={17} />}<span>{opening ? '正在打开' : '打开游戏'}</span></span>
    </button>
    <div className="game-caption"><div className="game-label"><h2 title={game.name}>{game.name}</h2><span className="game-source">{sourceName(game.source)}</span></div><button className="icon-button game-more" aria-label={'移除游戏：' + game.name} title="移除游戏" disabled={disabled} onClick={onRemove}><MoreHorizontal size={19} /></button></div>
  </article>;
}

function LibraryApp() {
  const [info, setInfo] = useState<HostInfo | null>(null);
  const [games, setGames] = useState<GameEntry[]>([]);
  const [preferences, setPreferences] = useState<Preferences>({ view: 'grid', closeAction: 'ask' });
  const [loading, setLoading] = useState(true);
  const [error, publishError] = useFeedback();
  const [notice, publishNotice] = useFeedback();
  const setError = useCallback((message: string) => { if (message) publishNotice(''); publishError(message); }, [publishError, publishNotice]);
  const setNotice = useCallback((message: string) => { if (message) publishError(''); publishNotice(message); }, [publishError, publishNotice]);
  const [page, setPage] = useState<'library' | 'settings'>('library');
  const [collapsed, setCollapsed] = useState(false);
  const [search, setSearch] = useState('');
  const [searchOpen, setSearchOpen] = useState(false);
  const [suggestionIndex, setSuggestionIndex] = useState(-1);
  const [filter, setFilter] = useState<'all' | GameEntry['source']>('all');
  const [saving, setSaving] = useState(false);
  const [openingId, setOpeningId] = useState('');
  const [addMode, setAddMode] = useState<'choose' | 'steam' | 'manual' | null>(null);
  const [candidates, setCandidates] = useState<GameEntry[]>([]);
  const [selected, setSelected] = useState<string[]>([]);
  const [manualName, setManualName] = useState('');
  const [adding, setAdding] = useState(false);
  const [scanState, setScanState] = useState<'scanning' | 'results' | 'error'>('results');
  const [pickingFile, setPickingFile] = useState(false);
  const [dialogError, setDialogError] = useFeedback();
  const [removeGame, setRemoveGame] = useState<GameEntry | null>(null);
  const [maximized, setMaximized] = useState(false);
  const [closePrompt, setClosePrompt] = useState(false);
  const [rememberClose, setRememberClose] = useState(false);
  const [closeError, setCloseError] = useFeedback();
  const addModal = useRef<ModalHandle>(null);
  const removeModal = useRef<ModalHandle>(null);
  const closeModal = useRef<ModalHandle>(null);
  const closeAction = useRef<'cancel' | 'hide' | 'quit'>('cancel');
  const sourceRef = useSelectionIndicator(page + filter);
  const viewRef = useSelectionIndicator(page + preferences.view);
  const scanning = scanState === 'scanning';
  const busy = adding || scanning || pickingFile;

  const load = useCallback(async () => {
    setLoading(true); setError('');
    try {
      const [host, entries, settings] = await Promise.all([callHost<HostInfo>('app.info'), callHost<GameEntry[]>('library.list'), callHost<Preferences>('settings.get')]);
      setInfo(host); setMaximized(host.maximized); setGames(entries); setPreferences(settings);
    } catch (reason) { setInfo(null); setError(errorText(reason)); }
    finally { setLoading(false); }
  }, []);
  useEffect(() => { void load(); }, [load]);
  useEffect(() => {
    const stateChanged = (event: Event) => setMaximized((event as CustomEvent<{ maximized: boolean }>).detail.maximized);
    const requested = (event: Event) => {
      setInfo(previous => previous ? { ...previous, trayAvailable: (event as CustomEvent<{ trayAvailable: boolean }>).detail.trayAvailable } : previous);
      closeAction.current = 'cancel'; setRememberClose(false); setCloseError(''); setClosePrompt(true);
    };
    window.addEventListener('gamemate-window-state', stateChanged);
    window.addEventListener('gamemate-close-request', requested);
    return () => { window.removeEventListener('gamemate-window-state', stateChanged); window.removeEventListener('gamemate-close-request', requested); };
  }, []);

  async function resolveClose() {
    const action = closeAction.current;
    setClosePrompt(false);
    try {
      await callHost('window.resolveClose', { action, remember: rememberClose });
      if (action !== 'cancel' && rememberClose) setPreferences(previous => ({ ...previous, closeAction: action }));
    } catch (reason) { closeAction.current = 'cancel'; setCloseError(errorText(reason)); setClosePrompt(true); }
  }

  async function savePreference<K extends keyof Preferences>(key: K, value: Preferences[K]) {
    if (saving || preferences[key] === value) return;
    setSaving(true); setError('');
    try {
      await callHost('settings.set', { key, value });
      const update = () => setPreferences(previous => ({ ...previous, [key]: value }));
      if (key === 'view' && page === 'library') await transitionLibrary(update).updateCallbackDone;
      else update();
    }
    catch (reason) { setError(errorText(reason)); }
    finally { setSaving(false); }
  }

  async function openGame(game: GameEntry) {
    setOpeningId(game.id); setError('');
    try { await callHost('library.open', { id: game.id }); setNotice('已发送“' + game.name + '”的启动请求'); }
    catch (reason) { setError(errorText(reason)); }
    finally { setOpeningId(''); }
  }

  function startAdding() { if (busy) return; setDialogError(''); setCandidates([]); setSelected([]); setAddMode('choose'); }
  async function scanSteam() {
    if (busy) return;
    setAddMode('steam'); setScanState('scanning'); setDialogError(''); setCandidates([]); setSelected([]);
    try { setCandidates(await callHost<GameEntry[]>('library.scanSteam')); setScanState('results'); }
    catch (reason) { setDialogError(errorText(reason)); setScanState('error'); }
  }
  async function pickManual() {
    if (busy) return;
    setPickingFile(true);
    try {
      const game = await callHost<GameEntry | null>('library.pickManual');
      if (game) { setCandidates([game]); setSelected(game.imported ? [] : [game.id]); setManualName(game.name); setDialogError(''); setAddMode('manual'); }
    } catch (reason) { if (addMode) setDialogError(errorText(reason)); else setError(errorText(reason)); }
    finally { setPickingFile(false); }
  }
  async function importSelected() {
    setAdding(true); setDialogError('');
    try {
      const entries = await callHost<GameEntry[]>('library.import', { ids: selected, ...(addMode === 'manual' ? { name: manualName.trim() } : {}) });
      setGames(entries); addModal.current?.close(); setNotice('已添加 ' + (entries.length - games.length) + ' 款游戏');
    } catch (reason) { setDialogError(errorText(reason)); }
    finally { setAdding(false); }
  }
  async function removeSelected() {
    if (!removeGame) return;
    setAdding(true); setDialogError('');
    try { setGames(await callHost<GameEntry[]>('library.remove', { id: removeGame.id })); removeModal.current?.close(); }
    catch (reason) { setDialogError(errorText(reason)); }
    finally { setAdding(false); }
  }

  const normalizedSearch = search.trim().toLocaleLowerCase();
  const visible = games.filter(game => (filter === 'all' || game.source === filter) && game.name.toLocaleLowerCase().includes(normalizedSearch));
  const suggestions = visible.slice(0, 6);
  const showSuggestions = searchOpen && !!normalizedSearch;
  const activeSuggestion = showSuggestions ? suggestions[suggestionIndex] : undefined;
  const available = candidates.filter(game => !game.imported);
  const ready = !!info && !loading;

  function chooseSuggestion(game: GameEntry) {
    setSearch(game.name); setSearchOpen(false); setSuggestionIndex(-1);
  }

  return <div className={'app-shell' + (collapsed ? ' sidebar-collapsed' : '')} data-host-state={loading ? 'loading' : info ? 'ready' : 'error'}>
    <div className="window-chrome"><div className="window-drag-region" aria-hidden="true" /><div className="window-controls" role="group" aria-label="窗口操作">
      <button aria-label="最小化" title="最小化" onClick={() => { void callHost('window.minimize').catch(reason => setError(errorText(reason))); }}><Minus size={15} /></button>
      <button aria-label={maximized ? '还原窗口' : '最大化'} title={maximized ? '还原窗口' : '最大化'} onClick={() => { void callHost('window.toggleMaximize').catch(reason => setError(errorText(reason))); }}>{maximized ? <SquareStack size={13} /> : <Square size={13} />}</button>
      <button className="window-close" aria-label="关闭窗口" title="关闭窗口" onClick={() => { void callHost('window.close').catch(reason => setError(errorText(reason))); }}><X size={17} /></button>
    </div></div>
    <aside className="sidebar" aria-label="主导航">
      <div className="sidebar-top"><img className="brand-icon" src={appLogo} width={32} height={32} alt="" /><span className="brand-name">Xin GameMate</span><button className="icon-button collapse-button" aria-label={collapsed ? '展开侧栏' : '收起侧栏'} aria-expanded={!collapsed} onClick={() => setCollapsed(!collapsed)}>{collapsed ? <PanelLeftOpen size={19} /> : <PanelLeftClose size={19} />}</button></div>
      <nav><button className={'nav-item' + (page === 'library' ? ' active' : '')} aria-current={page === 'library' ? 'page' : undefined} title="游戏库" onClick={() => setPage('library')}><Gamepad2 size={21} /><span>游戏库</span></button><button className="nav-item" title="模型配置暂不可用" disabled><SlidersHorizontal size={20} /><span>模型配置</span></button></nav>
      <button className={'nav-item settings-entry' + (page === 'settings' ? ' active' : '')} aria-current={page === 'settings' ? 'page' : undefined} title="设置" onClick={() => setPage('settings')}><Settings size={21} /><span>设置</span></button>
    </aside>

    <main id="main" className="main-content">
      {page === 'library' ? <>
        <header className="library-header"><h1>游戏库</h1><div className="library-actions">
          <div className="library-search">
            <label className="search-field"><Search size={18} /><input type="search" role="combobox" aria-label="搜索游戏" placeholder="搜索游戏" autoComplete="off" value={search} disabled={!ready} aria-autocomplete="list" aria-expanded={showSuggestions && suggestions.length > 0} aria-controls={showSuggestions && suggestions.length > 0 ? 'game-suggestions' : undefined} aria-activedescendant={activeSuggestion ? 'suggestion-' + activeSuggestion.id : undefined}
              onChange={event => { setSearch(event.target.value); setSearchOpen(true); setSuggestionIndex(-1); }}
              onFocus={() => setSearchOpen(true)} onBlur={() => { setSearchOpen(false); setSuggestionIndex(-1); }}
              onKeyDown={event => {
                if (event.nativeEvent.isComposing || event.keyCode === 229) return;
                if ((event.key === 'ArrowDown' || event.key === 'ArrowUp') && normalizedSearch && suggestions.length) {
                  event.preventDefault(); setSearchOpen(true);
                  setSuggestionIndex(previous => (previous + (event.key === 'ArrowDown' ? 1 : previous < 0 ? 0 : -1) + suggestions.length) % suggestions.length);
                } else if (event.key === 'Enter' && showSuggestions && suggestions.length) {
                  event.preventDefault(); chooseSuggestion(activeSuggestion ?? suggestions[0]);
                } else if (event.key === 'Escape' && searchOpen) {
                  event.preventDefault(); event.stopPropagation(); setSearchOpen(false); setSuggestionIndex(-1);
                }
              }} /></label>
            {showSuggestions && <div className="search-suggestions">
              {suggestions.length ? <div id="game-suggestions" role="listbox" aria-label="匹配的游戏">{suggestions.map((game, index) => <button key={game.id} id={'suggestion-' + game.id} role="option" tabIndex={-1} aria-selected={suggestionIndex === index} title={game.name} onPointerDown={event => event.preventDefault()} onMouseEnter={() => setSuggestionIndex(index)} onClick={() => chooseSuggestion(game)}><Gamepad2 size={17} /><span>{game.name}</span><small>{sourceName(game.source)}</small></button>)}</div> : <p role="status">没有匹配的游戏</p>}
            </div>}
          </div>
          <button className="primary-button" disabled={!ready || busy} onClick={startAdding}><Plus size={18} />添加游戏</button>
        </div></header>
        <div className="library-controls">
          <div ref={sourceRef} className="source-filters" role="group" aria-label="按游戏来源筛选">{([['all', '全部'], ['steam', 'Steam'], ['manual', '手动添加']] as const).map(([value, label]) => <button key={value} className={filter === value ? 'selected' : ''} aria-pressed={filter === value} onClick={() => { if (filter !== value) transitionLibrary(() => { setFilter(value); setSearchOpen(false); setSuggestionIndex(-1); }); }}>{label}</button>)}</div>
          <div ref={viewRef} className="view-switch" role="group" aria-label="游戏显示方式"><button aria-label="封面网格" title="封面网格" aria-pressed={preferences.view === 'grid'} disabled={!ready || saving} onClick={() => { void savePreference('view', 'grid'); }}><LayoutGrid size={18} /></button><button aria-label="紧凑列表" title="紧凑列表" aria-pressed={preferences.view === 'list'} disabled={!ready || saving} onClick={() => { void savePreference('view', 'list'); }}><List size={19} /></button></div>
        </div>
      </> : <header className="library-header"><h1>设置</h1></header>}

      {error && <Toast key={'error-' + error.id} tone="error" message={error.message} onDismiss={() => setError('')} dismissLabel="关闭错误提示" action={{ label: '重新加载', run: () => { void load(); } }} />}
      {!error && notice && <Toast key={'notice-' + notice.id} message={notice.message} onDismiss={() => setNotice('')} />}

      {page === 'library' ? <div className="library-results">
        {loading ? <div className="games-grid" aria-label="正在载入游戏库" aria-busy="true">{Array.from({ length: 8 }, (_, index) => <div className="game-skeleton" key={index} />)}</div> : !info ? <section className="empty-state"><CircleAlert size={31} strokeWidth={1.4} /><h2>游戏库暂时无法加载</h2><button className="secondary-button" onClick={() => { void load(); }}>重新连接</button></section> : games.length === 0 ? <section className="empty-state"><div className="empty-icon"><Gamepad2 size={35} strokeWidth={1.4} /></div><h2>添加你的第一款游戏</h2><p>从 Steam 导入，或添加本机游戏。</p><div className="empty-actions"><button className="primary-button" disabled={busy} onClick={() => { void scanSteam(); }}><Download size={17} />从 Steam 导入</button><button className="secondary-button" disabled={busy} onClick={() => { void pickManual(); }}><FolderOpen size={17} />手动添加</button></div></section> : visible.length === 0 ? <section className="empty-state"><Search size={31} strokeWidth={1.4} /><h2>没有找到游戏</h2><p>试试其他名称，或查看全部游戏。</p><button className="secondary-button" onClick={() => { setSearch(''); setFilter('all'); }}>显示全部</button></section> : <section className={preferences.view === 'grid' ? 'games-grid' : 'games-list'} aria-label="游戏列表">{visible.map(game => <GameCard key={game.id} game={game} opening={openingId === game.id} disabled={!!openingId} onOpen={() => { void openGame(game); }} onRemove={() => { setDialogError(''); setRemoveGame(game); }} />)}</section>}
      </div> : <div className="settings-page">
        <section className="settings-group"><h2>游戏库</h2><div className="setting-row"><div><label htmlFor="library-view">显示方式</label><p>记住你选择的视图。</p></div><PreferenceSelect id="library-view" value={preferences.view} disabled={!ready || saving} onChange={value => { void savePreference('view', value as Preferences['view']); }}><option value="grid">封面网格</option><option value="list">紧凑列表</option></PreferenceSelect></div></section>
        <section className="settings-group"><h2>窗口</h2><div className="setting-row"><div><label htmlFor="close-action">关闭主界面时</label><p>可随时恢复为每次询问。</p></div><PreferenceSelect id="close-action" value={preferences.closeAction} disabled={!ready || saving} onChange={value => { void savePreference('closeAction', value as Preferences['closeAction']); }}><option value="ask">每次询问</option><option value="hide" disabled={!info?.trayAvailable}>隐藏到托盘</option><option value="quit">彻底退出</option></PreferenceSelect></div></section>
        <section className="settings-group about-group"><img src={appLogo} width={36} height={36} alt="" /><div><h2>Xin GameMate</h2><p>{info ? '版本 v' + info.version : '尚未连接桌面程序'}</p></div></section>
      </div>}
    </main>

    {addMode && <Modal ref={addModal} title={addMode === 'steam' ? '从 Steam 导入' : addMode === 'manual' ? '添加本机游戏' : '添加游戏'} className={addMode === 'steam' ? 'steam-modal' : ''} busy={busy} onClose={() => setAddMode(null)}>
      <div className={addMode === 'steam' ? 'steam-body' : undefined}>
      {dialogError && <Toast key={dialogError.id} tone="error" message={dialogError.message} onDismiss={() => setDialogError('')} />}
      {addMode === 'choose' ? <div className="import-choices"><button className="import-choice" disabled={busy} onClick={() => { void scanSteam(); }}><Download size={23} /><span><strong>从 Steam 导入</strong><small>选择本机已安装的游戏</small></span><ChevronRight size={18} /></button><button className="import-choice" disabled={busy} onClick={() => { void pickManual(); }}><FolderOpen size={23} /><span><strong>手动添加</strong><small>选择程序或快捷方式</small></span>{pickingFile ? <LoaderCircle size={18} className="spin" /> : <ChevronRight size={18} />}</button></div> : addMode === 'steam' ? <div className="steam-stage" key={scanning ? 'scanning' : candidates.length ? 'candidates' : 'empty'} aria-busy={scanning}>
        {scanning ? <div className="dialog-empty" role="status"><LoaderCircle size={24} className="spin" /><p>正在扫描已安装的游戏</p></div> : candidates.length === 0 ? <div className="dialog-empty"><Gamepad2 size={32} strokeWidth={1.3} /><p>{scanState === 'error' ? '扫描未完成' : '未找到已安装的 Steam 游戏'}</p><button className="secondary-button" disabled={busy} onClick={() => { void pickManual(); }}><FolderOpen size={16} />手动添加</button><button className="text-button" disabled={busy} onClick={() => { void scanSteam(); }}>重新扫描</button></div> : <><label className="select-all"><input type="checkbox" checked={available.length > 0 && selected.length === available.length} disabled={busy || available.length === 0} onChange={event => setSelected(event.target.checked ? available.map(game => game.id) : [])} />全选<span>{selected.length} / {available.length}</span></label><div className="candidate-list">{candidates.map(game => <label key={game.id} className="candidate-row"><input type="checkbox" checked={game.imported || selected.includes(game.id)} disabled={busy || game.imported} onChange={event => setSelected(previous => event.target.checked ? [...previous, game.id] : previous.filter(id => id !== game.id))} /><span>{game.name}</span><small>{game.imported ? '已在游戏库' : 'Steam'}</small></label>)}</div></>}
      </div> : <div className="manual-form"><label htmlFor="game-name">游戏名称</label><input id="game-name" value={manualName} autoFocus maxLength={120} disabled={busy || candidates[0]?.imported} onChange={event => setManualName(event.target.value)} /><p>{candidates[0]?.imported ? '这款游戏已在游戏库中。' : '保留所选程序或快捷方式的启动方式。'}</p><button className="text-button" disabled={busy} onClick={() => { void pickManual(); }}>重新选择文件</button></div>}
      </div>
      {addMode !== 'choose' && <div className="modal-footer"><button className="secondary-button" disabled={busy} onClick={() => addModal.current?.close()}>返回</button><button className="primary-button" disabled={busy || selected.length === 0 || (addMode === 'manual' && !manualName.trim())} onClick={() => { void importSelected(); }}>{adding ? <LoaderCircle size={17} className="spin" /> : <Plus size={17} />}{addMode === 'steam' ? '导入' + (selected.length ? ' ' + selected.length + ' 款游戏' : '') : '添加游戏'}</button></div>}
    </Modal>}

    {removeGame && <Modal ref={removeModal} title="移除游戏" busy={adding} onClose={() => setRemoveGame(null)}><p className="remove-description">移除“{removeGame.name}”及它的全部伴侣资料？游戏安装文件会保留。</p>{dialogError && <Toast key={dialogError.id} tone="error" message={dialogError.message} onDismiss={() => setDialogError('')} />}<div className="modal-footer"><button className="secondary-button" disabled={adding} onClick={() => removeModal.current?.close()}>取消</button><button className="danger-button" disabled={adding} onClick={() => { void removeSelected(); }}>{adding ? <LoaderCircle size={17} className="spin" /> : <Trash2 size={17} />}移除游戏</button></div></Modal>}
    {closePrompt && <Modal ref={closeModal} title="关闭 Xin GameMate" onClose={() => { void resolveClose(); }}><p className="remove-description">隐藏到托盘可保持伴侣运行，也可以彻底退出软件。</p>{!info?.trayAvailable && <p className="dialog-error">系统托盘暂不可用，无法隐藏窗口。</p>}{closeError && <Toast key={closeError.id} tone="error" message={closeError.message} onDismiss={() => setCloseError('')} />}<label className="remember-close"><input type="checkbox" checked={rememberClose} onChange={event => setRememberClose(event.target.checked)} />记住选择</label><div className="modal-footer close-footer"><button className="secondary-button" onClick={() => closeModal.current?.close()}>取消</button><div><button className="secondary-button" onClick={() => { closeAction.current = 'quit'; closeModal.current?.close(); }}>彻底退出</button><button className="primary-button" disabled={!info?.trayAvailable} onClick={() => { closeAction.current = 'hide'; closeModal.current?.close(); }}>隐藏到托盘</button></div></div></Modal>}
  </div>;
}

function Companion({ gameId }: { gameId: string }) {
  const [game, setGame] = useState<GameEntry | null>(null);
  const [error, setError] = useFeedback();
  const [failed, setFailed] = useState(false);
  useEffect(() => {
    setGame(null); setError(''); setFailed(false); let current = true;
    void Promise.all([callHost('app.info'), callHost<GameEntry>('library.get', { id: gameId })]).then(([, entry]) => { if (current) setGame(entry); }).catch(reason => { if (current) { setFailed(true); setError(errorText(reason)); } });
    return () => { current = false; };
  }, [gameId]);
  return <main className="companion-shell"><header className="companion-header"><img src={appLogo} width={28} height={28} alt="" /><div><h1>{game?.name ?? '游戏伴侣'}</h1>{game && <span className="game-source">{sourceName(game.source)}</span>}</div><button className="icon-button" aria-label="收起伴侣" title="收起伴侣" onClick={() => { void callHost('window.hide').catch(reason => setError(errorText(reason))); }}><X size={19} /></button></header>{error && <Toast key={error.id} tone="error" message={error.message} onDismiss={() => setError('')} />}{!game ? failed ? <div className="dialog-empty"><p>伴侣暂时无法加载</p><button className="secondary-button" onClick={() => location.reload()}>重新加载</button></div> : <div className="dialog-empty" role="status"><LoaderCircle size={24} className="spin" />正在打开伴侣</div> : <section className="companion-records"><h2>记录</h2><div><h3>待办事项</h3><p>暂无待办事项</p></div><div><h3>备忘录</h3><p>暂无备忘录</p></div></section>}</main>;
}

export function App() {
  const [hash, setHash] = useState(location.hash);
  useEffect(() => { const update = () => setHash(location.hash); window.addEventListener('hashchange', update); return () => window.removeEventListener('hashchange', update); }, []);
  const companion = /^#companion\/([a-f0-9-]{36})$/i.exec(hash);
  return companion ? <Companion gameId={companion[1]} /> : <LibraryApp />;
}
