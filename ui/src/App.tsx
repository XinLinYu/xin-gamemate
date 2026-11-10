import { useCallback, useEffect, useId, useImperativeHandle, useLayoutEffect, useRef, useState } from 'react';
import type { ReactNode, Ref } from 'react';
import { flushSync } from 'react-dom';
import { Check, ChevronDown, ChevronRight, CircleAlert, CircleCheck, CircleHelp, Compass, Download, FolderOpen, Gamepad2, LayoutGrid, Link2, List, LoaderCircle, Minus, MousePointer2, MousePointer2Off, NotebookPen, PanelLeftClose, PanelLeftOpen, Pin, Play, Plus, RefreshCw, Search, Settings, SlidersHorizontal, Sparkles, Square, SquareStack, Trash2, X } from 'lucide-react';
import { callHost, HostError } from './host';
import type { AssociationCandidate, GameDetails, GameEntry, HostInfo, Preferences, OverlayStatus, PlaySession, SessionStatus, SteamStatus } from './host';
import { CompanionBrowser } from './CompanionBrowser';
import { ShortcutSettings } from './ShortcutSettings';
import { GameRecords } from './GameRecords';
import { GameMenu } from './GameMenu';
import type { GameAction } from './GameMenu';
import appLogo from './assets/xingamemate-icon.png';
import { Toast, useFeedback } from './Toast';

const sourceName = (source: GameEntry['source']) => source === 'steam' ? 'Steam' : '手动添加';
const errorText = (reason: unknown) => reason instanceof Error ? reason.message : '操作未能完成，请重试。';
const overlayStages: Record<string, string> = { presentation_entry: '等待呈现入口', presentation_queue: '等待呈现队列', first_frame: '等待首帧', render: '画面绘制', open_process: '游戏接入权限', process_identity: '进程身份', architecture: '程序架构', component_file: '组件文件', component_export: '组件入口', load_component: '组件加载', load_parameter: '加载参数', worker_parameter: '画面通道', start_worker: '启动组件', install_hooks: '图形与输入接入', frame_channel: '画面通道', module_identity: '组件版本', prepare: '准备接入' };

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

function CompatibilityBadge({ status }: { status: GameEntry['compatibility'] }) {
  const Icon = status === 'unsupported' ? CircleAlert : status === 'verified' ? CircleCheck : CircleHelp;
  return <span className={'compatibility-badge ' + status}><Icon size={12} aria-hidden="true" />{status === 'unsupported' ? '不支持' : status === 'verified' ? '已验证可用' : '待验证'}</span>;
}

function GameArtwork({ game }: { game: GameEntry }) {
  const [failedCover, setFailedCover] = useState(false);
  useEffect(() => setFailedCover(false), [game.cover]);
  const tone = [...game.name].reduce((total, character) => total + character.codePointAt(0)!, 0) % 4;
  return game.cover && !failedCover ? <img src={game.cover} alt="" loading="lazy" decoding="async" onError={() => setFailedCover(true)} /> : <span className={'cover-fallback tone-' + tone}><Gamepad2 size={40} strokeWidth={1} /><span>{game.name}</span></span>;
}

function GameViewSwitch({ view, disabled, onChange }: { view: Preferences['view']; disabled: boolean; onChange: (view: Preferences['view']) => void }) {
  const ref = useSelectionIndicator(view);
  return <div ref={ref} className="view-switch" role="group" aria-label="游戏显示方式"><button aria-label="封面网格" title="封面网格" aria-pressed={view === 'grid'} disabled={disabled} onClick={() => onChange('grid')}><LayoutGrid size={18} /></button><button aria-label="紧凑列表" title="紧凑列表" aria-pressed={view === 'list'} disabled={disabled} onClick={() => onChange('list')}><List size={19} /></button></div>;
}

function GameCard({ game, running, opening, disabled, onOpen, onDetails, onAction }: { game: GameEntry; running: boolean; opening: boolean; disabled: boolean; onOpen: () => void; onDetails: () => void; onAction: (action: GameAction) => void }) {
  return <article className="game-card" aria-label={game.name}>
    <button className="game-cover" aria-label={'打开游戏：' + game.name} disabled={disabled} aria-busy={opening} onClick={onOpen}>
      <GameArtwork game={game} />
      <span className="open-game">{opening ? <LoaderCircle size={17} className="spin" /> : <Play size={17} />}<span>{opening ? '正在打开' : '打开游戏'}</span></span>
    </button>
    <div className="game-caption"><div className="game-label"><h2>{game.pinned && <Pin size={11} className="pin-mark" aria-label="已置顶" />}<button className="game-title" title={'查看详情：' + game.name} aria-label={'查看详情：' + game.name} disabled={disabled} onClick={onDetails}>{game.name}</button></h2><div className="game-metadata"><span className="game-source">{sourceName(game.source)}</span><CompatibilityBadge status={game.compatibility} />{running && <span className="running-badge"><Play size={10} aria-hidden="true" />运行中</span>}</div></div><GameMenu game={game} disabled={disabled} onAction={onAction} /></div>
  </article>;
}

type LaunchState = { status: 'requested' | 'failed'; message: string };

function GameDetailsDialog({ game, opening, launch, runtime, runtimeError, overlay, onOpen, onRemove, onRecords, onClose }: { game: GameEntry; opening: boolean; launch?: LaunchState; runtime?: PlaySession; runtimeError: string; overlay: OverlayStatus | null; onOpen: () => void; onRemove: () => void; onRecords: () => void; onClose: () => void }) {
  const modal = useRef<ModalHandle>(null);
  const afterClose = useRef<'remove' | 'records' | null>(null);
  const [details, setDetails] = useState<GameDetails | null>(null);
  const [error, setError] = useState('');
  const [attempt, setAttempt] = useState(0);
  const [failedCover, setFailedCover] = useState(false);
  const connection = overlay?.entryId === game.id ? overlay : null;
  useEffect(() => {
    let current = true;
    setError(''); setDetails(null);
    void callHost<GameDetails>('library.get', { id: game.id }).then(value => { if (current) setDetails(value); }).catch(reason => { if (current) setError(errorText(reason)); });
    return () => { current = false; };
  }, [game.id, attempt]);
  return <Modal ref={modal} title="游戏详情" className="game-details-modal" busy={opening} onClose={() => { if (afterClose.current === 'remove') onRemove(); else if (afterClose.current === 'records') onRecords(); else onClose(); }}>
    <div className="game-details-heading"><div className="details-cover">{game.cover && !failedCover ? <img src={game.cover} alt="" onError={() => setFailedCover(true)} /> : <Gamepad2 size={34} strokeWidth={1.3} />}</div><div><span className="game-source">{sourceName(game.source)}</span><h3>{game.name}</h3><CompatibilityBadge status={details?.compatibility ?? game.compatibility} /></div></div>
    {!details ? error ? <div className="details-load-error"><p className="dialog-error" role="alert"><CircleAlert size={17} />{error}</p><button className="secondary-button" onClick={() => setAttempt(value => value + 1)}>重新加载详情</button></div> : <div className="dialog-empty" role="status" aria-busy="true"><LoaderCircle size={22} className="spin" />正在载入详情</div> : <>
      <dl className="game-details-facts"><div><dt>游戏来源</dt><dd>{sourceName(details.source)}</dd></div><div><dt>启动入口</dt><dd className="launch-entry">{details.launchEntry}</dd></div></dl>
      <section className={'compatibility-details ' + details.compatibility} aria-label="伴侣兼容状态"><CompatibilityBadge status={details.compatibility} /><p>{details.compatibilityReason}</p><small>{details.compatibilityConditions}</small></section>
    </>}
    <section className="launch-status" aria-label="游戏启动状态" aria-live="polite"><dl className="game-details-facts"><div><dt>启动请求</dt><dd className={launch?.status === 'failed' ? 'launch-failed' : ''}>{opening ? '正在发送' : launch?.status === 'requested' ? '已发出' : launch?.status === 'failed' ? '发送失败' : '本次尚未发送'}</dd></div><div><dt>实际运行</dt><dd>{runtime?.status === 'running' ? '运行中' : runtime?.status === 'exited' ? '已退出' : '尚未确认'}</dd></div></dl><p>{runtimeError || launch?.message || '启动请求可能先打开平台或启动器，不能据此确认游戏已运行。'}</p></section>
    {connection && <section className="launch-status" aria-label="伴侣接入状态">
      <dl className="game-details-facts"><div><dt>伴侣接入</dt><dd>{connection.phase === 'attached' ? '已绘制游戏内画面' : connection.phase === 'attaching' ? '正在接入' : connection.phase === 'waiting' ? '等待游戏画面' : connection.phase === 'failed' ? '接入失败' : '未接入'}</dd></div>{connection.api > 0 && <div><dt>图形接口</dt><dd>{connection.api === 100 ? 'Vulkan' : 'DirectX ' + connection.api}</dd></div>}</dl>
      {(connection.phase === 'failed' || connection.phase === 'waiting') && <>
        <p className={connection.phase === 'failed' ? 'dialog-error' : undefined} role={connection.phase === 'failed' ? 'alert' : 'status'}>{connection.phase === 'failed' && <CircleAlert size={16} />}{connection.error}</p>
        <p>{connection.phase === 'waiting' ? '收到可覆盖的游戏画面后会自动继续；如已进入游戏仍无入口，切回游戏按 ' + connection.toggleShortcut + ' 重试。' : '切回游戏，按 ' + connection.toggleShortcut + ' 重新接入；也可切出后再返回游戏重试。'}</p>
        <small>阶段：{overlayStages[connection.failureStage] ?? connection.failureStage} · 代码：0x{(connection.failureCode >>> 0).toString(16).toUpperCase()} · 呈现调用：{connection.presentCalls}</small>
      </>}
    </section>}
    {overlay?.vulkanError && <p className="dialog-error" role="alert"><CircleAlert size={16} />{overlay.vulkanError}</p>}
    <div className="modal-footer"><button className="text-button details-remove" disabled={opening} onClick={() => { afterClose.current = 'remove'; modal.current?.close(); }}><Trash2 size={15} />移除游戏</button><div className="details-actions"><button className="secondary-button" disabled={opening || !details} onClick={() => { afterClose.current = 'records'; modal.current?.close(); }}><NotebookPen size={16} />记录</button><button className="primary-button" disabled={opening || !details} onClick={onOpen}>{opening ? <LoaderCircle size={17} className="spin" /> : <Play size={17} />}{opening ? '正在打开' : '打开游戏'}</button></div></div>
  </Modal>;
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
  const [detailGame, setDetailGame] = useState<GameEntry | null>(null);
  const [recordGame, setRecordGame] = useState<GameEntry | null>(null);
  const [launches, setLaunches] = useState<Record<string, LaunchState>>({});
  const [sessions, setSessions] = useState<SessionStatus>({ entries: [], currentId: '', error: '', canCorrect: false });
  const [overlay, setOverlay] = useState<OverlayStatus | null>(null);
  const [addMode, setAddMode] = useState<'choose' | 'steam' | 'manual' | null>(null);
  const [candidates, setCandidates] = useState<GameEntry[]>([]);
  const [selected, setSelected] = useState<string[]>([]);
  const [manualName, setManualName] = useState('');
  const [adding, setAdding] = useState(false);
  const [scanState, setScanState] = useState<'scanning' | 'results' | 'error'>('results');
  const [pickingFile, setPickingFile] = useState(false);
  const [scanIssues, setScanIssues] = useState<string[]>([]);
  const [refreshing, setRefreshing] = useState(false);
  const [metadataFailed, setMetadataFailed] = useState(false);
  const [dialogError, setDialogError] = useFeedback();
  const [removeGame, setRemoveGame] = useState<GameEntry | null>(null);
  const [renameGame, setRenameGame] = useState<GameEntry | null>(null);
  const [renameName, setRenameName] = useState('');
  const [maximized, setMaximized] = useState(false);
  const [closePrompt, setClosePrompt] = useState(false);
  const [rememberClose, setRememberClose] = useState(false);
  const [closeError, setCloseError] = useFeedback();
  const addModal = useRef<ModalHandle>(null);
  const removeModal = useRef<ModalHandle>(null);
  const renameModal = useRef<ModalHandle>(null);
  const closeModal = useRef<ModalHandle>(null);
  const closeAction = useRef<'cancel' | 'hide' | 'quit'>('cancel');
  const sourceRef = useSelectionIndicator(page + filter);
  const scanning = scanState === 'scanning';
  const busy = adding || scanning || pickingFile;

  const load = useCallback(async () => {
    setLoading(true); setError('');
    try {
      const [host, entries, settings] = await Promise.all([callHost<HostInfo>('app.info'), callHost<GameEntry[]>('library.list'), callHost<Preferences>('settings.get')]);
      setInfo(host); setMaximized(host.maximized); setGames(entries); setPreferences(settings);
      setRefreshing(true);
      void callHost('library.refreshSteam').catch(() => { setRefreshing(false); setMetadataFailed(true); });
    } catch (reason) { setInfo(null); setError(errorText(reason)); }
    finally { setLoading(false); }
  }, []);
  useEffect(() => { void load(); }, [load]);
  useEffect(() => {
    if (!renameGame) return;
    const input = document.querySelector<HTMLInputElement>('#rename-game-name');
    input?.focus(); input?.select();
  }, [renameGame]);
  useEffect(() => {
    let current = true;
    const changed = (event: Event) => {
      const detail = (event as CustomEvent<{ metadataComplete: boolean; metadataFailed: boolean }>).detail;
      if (detail?.metadataComplete) { setRefreshing(false); setMetadataFailed(detail.metadataFailed); }
      void Promise.all([callHost<GameEntry[]>('library.list'), callHost<SteamStatus>('library.steamStatus')]).then(([entries, status]) => {
        if (!current) return;
        setGames(entries); setScanIssues(status.issues);
        setCandidates(previous => previous.map(entry => status.entries.find(item => item.id === entry.id) ?? entry));
        setDetailGame(previous => previous ? entries.find(entry => entry.id === previous.id) ?? previous : null);
        setRecordGame(previous => previous ? entries.find(entry => entry.id === previous.id) ?? previous : null);
      }).catch(reason => { if (current) setError(errorText(reason)); });
    };
    window.addEventListener('gamemate-library-changed', changed);
    return () => { current = false; window.removeEventListener('gamemate-library-changed', changed); };
  }, [setError, setNotice]);
  useEffect(() => {
    if (!info || loading) return;
    let current = true;
    const read = () => { void Promise.all([callHost<SessionStatus>('session.status'), callHost<OverlayStatus>('overlay.status')]).then(([value, connection]) => { if (current) { setSessions(value); setOverlay(connection); } }).catch(reason => { if (current) setSessions(previous => ({ ...previous, entries: [], error: errorText(reason) })); }); };
    read(); const timer = window.setInterval(read, 1000);
    return () => { current = false; clearInterval(timer); };
  }, [info !== null, loading]);
  useEffect(() => {
    const stateChanged = (event: Event) => setMaximized((event as CustomEvent<{ maximized: boolean }>).detail.maximized);
    const requested = (event: Event) => {
      setInfo(previous => previous ? { ...previous, trayAvailable: (event as CustomEvent<{ trayAvailable: boolean }>).detail.trayAvailable } : previous);
      closeAction.current = 'cancel'; setRememberClose(false); setCloseError(''); setClosePrompt(true);
    };
    const windowError = () => setError('窗口操作未能完成，请重试。');
    window.addEventListener('gamemate-window-state', stateChanged);
    window.addEventListener('gamemate-close-request', requested);
    window.addEventListener('gamemate-window-error', windowError);
    return () => { window.removeEventListener('gamemate-window-state', stateChanged); window.removeEventListener('gamemate-close-request', requested); window.removeEventListener('gamemate-window-error', windowError); };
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
      if (key === 'view' && page === 'library' && addMode !== 'steam') await transitionLibrary(update).updateCallbackDone;
      else update();
    }
    catch (reason) { setError(errorText(reason)); }
    finally { setSaving(false); }
  }

  async function openGame(game: GameEntry) {
    if (openingId) return;
    setOpeningId(game.id); setError('');
    try {
      const result = await callHost<{ launchRequested: boolean; message?: string }>('library.open', { id: game.id });
      setLaunches(previous => ({ ...previous, [game.id]: { status: 'requested', message: result.message ?? '' } }));
      setNotice('已发送“' + game.name + '”的启动请求');
    }
    catch (reason) { const message = errorText(reason); setLaunches(previous => ({ ...previous, [game.id]: { status: 'failed', message } })); setError(message); }
    finally { setOpeningId(''); }
  }

  function startAdding() { if (busy) return; setDialogError(''); setCandidates([]); setSelected([]); setAddMode('choose'); }
  async function scanSteam() {
    if (busy) return;
    setAddMode('steam'); setScanState('scanning'); setDialogError(''); setCandidates([]); setSelected([]); setScanIssues([]);
    try { setCandidates(await callHost<GameEntry[]>('library.scanSteam')); setScanIssues((await callHost<SteamStatus>('library.steamStatus')).issues); setScanState('results'); }
    catch (reason) { setDialogError(errorText(reason)); setScanState('error'); }
  }
  async function pickSteamLibrary() {
    if (busy) return;
    setPickingFile(true); setDialogError('');
    try {
      const entries = await callHost<GameEntry[] | null>('library.pickSteam');
      if (entries) { setCandidates(entries); setSelected([]); setScanState('results'); setScanIssues((await callHost<SteamStatus>('library.steamStatus')).issues); }
    } catch (reason) { setDialogError(errorText(reason)); }
    finally { setPickingFile(false); }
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
    try { setGames(await callHost<GameEntry[]>('library.remove', { id: removeGame.id })); removeModal.current?.close(); setNotice('已移除“' + removeGame.name + '”及其伴侣资料'); }
    catch (reason) { setDialogError(errorText(reason)); }
    finally { setAdding(false); }
  }
  async function manageGame(game: GameEntry, action: GameAction) {
    setDialogError('');
    if (action === 'remove') { setRemoveGame(game); return; }
    if (action === 'rename') { setRenameGame(game); setRenameName(game.name); return; }
    try {
      if (action === 'pin') { setGames(await callHost<GameEntry[]>('library.pin', { id: game.id, pinned: !game.pinned })); setNotice(game.pinned ? '已取消置顶' : '已置顶“' + game.name + '”'); }
      else { await callHost('library.directory', { id: game.id }); setNotice('已打开游戏目录'); }
    } catch (reason) { setError(errorText(reason)); }
  }
  async function renameSelected() {
    if (!renameGame || adding) return;
    setAdding(true); setDialogError('');
    try { setGames(await callHost<GameEntry[]>('library.rename', { id: renameGame.id, name: renameName.trim() })); renameModal.current?.close(); setNotice('游戏名称已更新'); }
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
        <header className="library-header"><div className="library-heading"><h1>游戏库</h1>{refreshing ? <span className="metadata-progress" role="status"><LoaderCircle size={13} className="spin" />正在补全游戏资料</span> : metadataFailed && <button className="metadata-progress metadata-retry" title="部分游戏资料暂未取得，点击重试；已有资料仍可使用" onClick={() => { setMetadataFailed(false); setRefreshing(true); void callHost('library.refreshSteam').catch(() => { setRefreshing(false); setMetadataFailed(true); }); }}><CircleAlert size={13} />补全未完成</button>}</div><div className="library-actions">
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
          <GameViewSwitch view={preferences.view} disabled={!ready || saving} onChange={view => { void savePreference('view', view); }} />
        </div>
      </> : <header className="library-header"><h1>设置</h1></header>}

      {error && <Toast key={'error-' + error.id} tone="error" message={error.message} onDismiss={() => setError('')} dismissLabel="关闭错误提示" action={{ label: '重新加载', run: () => { void load(); } }} />}
      {!error && notice && <Toast key={'notice-' + notice.id} message={notice.message} onDismiss={() => setNotice('')} />}

      {page === 'library' ? <div className="library-results">
        {loading ? <div className="games-grid" aria-label="正在载入游戏库" aria-busy="true">{Array.from({ length: 8 }, (_, index) => <div className="game-skeleton" key={index} />)}</div> : !info ? <section className="empty-state"><CircleAlert size={31} strokeWidth={1.4} /><h2>游戏库暂时无法加载</h2><button className="secondary-button" onClick={() => { void load(); }}>重新连接</button></section> : games.length === 0 ? <section className="empty-state"><div className="empty-icon"><Gamepad2 size={35} strokeWidth={1.4} /></div><h2>添加你的第一款游戏</h2><p>从 Steam 导入，或添加本机游戏。</p><div className="empty-actions"><button className="primary-button" disabled={busy} onClick={() => { void scanSteam(); }}><Download size={17} />从 Steam 导入</button><button className="secondary-button" disabled={busy} onClick={() => { void pickManual(); }}><FolderOpen size={17} />手动添加</button></div></section> : visible.length === 0 ? <section className="empty-state"><Search size={31} strokeWidth={1.4} /><h2>没有找到游戏</h2><p>试试其他名称，或查看全部游戏。</p><button className="secondary-button" onClick={() => { setSearch(''); setFilter('all'); }}>显示全部</button></section> : <section className={preferences.view === 'grid' ? 'games-grid' : 'games-list'} aria-label="游戏列表">{visible.map(game => <GameCard key={game.id} game={game} running={sessions.entries.some(session => session.id === game.id && session.status === 'running')} opening={openingId === game.id} disabled={!!openingId} onOpen={() => { void openGame(game); }} onDetails={() => setDetailGame(game)} onAction={action => { void manageGame(game, action); }} />)}</section>}
      </div> : <div className="settings-page">
        <section className="settings-group"><h2>游戏库</h2><div className="setting-row"><div><label htmlFor="library-view">显示方式</label><p>记住你选择的视图。</p></div><PreferenceSelect id="library-view" value={preferences.view} disabled={!ready || saving} onChange={value => { void savePreference('view', value as Preferences['view']); }}><option value="grid">封面网格</option><option value="list">紧凑列表</option></PreferenceSelect></div></section>
        <section className="settings-group"><h2>窗口</h2><div className="setting-row"><div><label htmlFor="close-action">关闭主界面时</label><p>可随时恢复为每次询问。</p></div><PreferenceSelect id="close-action" value={preferences.closeAction} disabled={!ready || saving} onChange={value => { void savePreference('closeAction', value as Preferences['closeAction']); }}><option value="ask">每次询问</option><option value="hide" disabled={!info?.trayAvailable}>隐藏到托盘</option><option value="quit">彻底退出</option></PreferenceSelect></div></section>
        <ShortcutSettings disabled={!ready || saving} />
        <section className="settings-group about-group"><img src={appLogo} width={36} height={36} alt="" /><div><h2>Xin GameMate</h2><p>{info ? '版本 v' + info.version : '尚未连接桌面程序'}</p></div></section>
      </div>}
    </main>

    {addMode && <Modal ref={addModal} title={addMode === 'steam' ? '从 Steam 导入' : addMode === 'manual' ? '添加本机游戏' : '添加游戏'} className={addMode === 'steam' ? 'steam-modal' : ''} busy={busy} onClose={() => setAddMode(null)}>
      <div className={addMode === 'steam' ? 'steam-body' : undefined}>
      {addMode === 'steam' && !scanning && scanIssues.length > 0 && <details className="scan-issues"><summary><CircleAlert size={15} />{candidates.length ? '部分位置未完成扫描' : '扫描未完成'} · {scanIssues.length} 项</summary><ul>{scanIssues.map((issue, index) => <li key={index}>{issue}</li>)}</ul></details>}
      {dialogError && <Toast key={dialogError.id} tone="error" message={dialogError.message} onDismiss={() => setDialogError('')} />}
      {addMode === 'choose' ? <div className="import-choices"><button className="import-choice" disabled={busy} onClick={() => { void scanSteam(); }}><Download size={23} /><span><strong>从 Steam 导入</strong><small>选择本机已安装的游戏</small></span><ChevronRight size={18} /></button><button className="import-choice" disabled={busy} onClick={() => { void pickManual(); }}><FolderOpen size={23} /><span><strong>手动添加</strong><small>选择程序或快捷方式</small></span>{pickingFile ? <LoaderCircle size={18} className="spin" /> : <ChevronRight size={18} />}</button></div> : addMode === 'steam' ? <div className="steam-stage" key={scanning ? 'scanning' : candidates.length ? 'candidates' : 'empty'} aria-busy={scanning}>
        {scanning ? <div className="dialog-empty" role="status"><LoaderCircle size={24} className="spin" /><p>正在扫描已安装的游戏</p></div> : candidates.length === 0 ? <div className="dialog-empty"><Gamepad2 size={32} strokeWidth={1.3} /><p>{scanState === 'error' ? '扫描未完成' : '未找到已安装的 Steam 游戏'}</p><button className="secondary-button" disabled={busy} onClick={() => { void pickManual(); }}><FolderOpen size={16} />手动添加</button></div> : <>
          <div className="steam-controls"><label className="select-all"><input type="checkbox" checked={available.length > 0 && selected.length === available.length} ref={element => { if (element) element.indeterminate = selected.length > 0 && selected.length < available.length; }} disabled={busy || available.length === 0} onChange={event => setSelected(event.target.checked ? available.map(game => game.id) : [])} />全选</label><span className="selection-count" aria-live="polite">{selected.length} / {available.length}</span><GameViewSwitch view={preferences.view} disabled={busy || saving} onChange={view => { void savePreference('view', view); }} /></div>
          <div className={'candidate-list ' + (preferences.view === 'grid' ? 'games-grid' : 'games-list')} role="group" aria-label="检测到的 Steam 游戏">{candidates.map(game => <button key={game.id} className="game-card candidate-card" aria-label={game.name} aria-pressed={game.imported || selected.includes(game.id)} disabled={busy || game.imported} title={game.imported ? game.name + ' · 已在游戏库' : game.name} onClick={() => setSelected(previous => previous.includes(game.id) ? previous.filter(id => id !== game.id) : [...previous, game.id])}><span className="game-cover"><GameArtwork game={game} /></span><span className="game-caption"><span className="game-label"><span className="candidate-title">{game.name}</span><span className="game-source">{game.imported ? '已在游戏库' : 'Steam'}</span></span></span><span className="selection-mark" aria-hidden="true"><Check size={14} /></span></button>)}</div>
        </>}
      </div> : <div className="manual-form"><label htmlFor="game-name">游戏名称</label><input id="game-name" value={manualName} autoFocus maxLength={120} disabled={busy || candidates[0]?.imported} onChange={event => setManualName(event.target.value)} /><p>{candidates[0]?.imported ? '这款游戏已在游戏库中。' : '保留所选程序或快捷方式的启动方式。'}</p><button className="text-button" disabled={busy} onClick={() => { void pickManual(); }}>重新选择文件</button></div>}
      </div>
      {addMode !== 'choose' && <div className="modal-footer">{addMode === 'steam' ? <div className="scan-actions"><button className="secondary-button" disabled={busy} onClick={() => { void scanSteam(); }}><RefreshCw size={16} />重新扫描</button><button className="secondary-button" disabled={busy} onClick={() => { void pickSteamLibrary(); }}>{pickingFile ? <LoaderCircle size={16} className="spin" /> : <FolderOpen size={16} />}选择库目录</button></div> : <button className="secondary-button" disabled={busy} onClick={() => addModal.current?.close()}>返回</button>}<button className="primary-button" disabled={busy || selected.length === 0 || (addMode === 'manual' && !manualName.trim())} onClick={() => { void importSelected(); }}>{adding ? <LoaderCircle size={17} className="spin" /> : <Plus size={17} />}{addMode === 'steam' ? '导入' + (selected.length ? ' ' + selected.length + ' 款游戏' : '') : '添加游戏'}</button></div>}
    </Modal>}

    {detailGame && <GameDetailsDialog game={detailGame} opening={openingId === detailGame.id} launch={launches[detailGame.id]} runtime={sessions.entries.find(session => session.id === detailGame.id)} runtimeError={sessions.error} overlay={overlay} onOpen={() => { void openGame(detailGame); }} onClose={() => setDetailGame(null)} onRecords={() => { setRecordGame(detailGame); setDetailGame(null); }} onRemove={() => { setDetailGame(null); setDialogError(''); setRemoveGame(detailGame); }} />}
    {renameGame && <Modal ref={renameModal} title="重命名游戏" busy={adding} onClose={() => setRenameGame(null)}><form onSubmit={event => { event.preventDefault(); void renameSelected(); }}><div className="manual-form"><label htmlFor="rename-game-name">游戏名称</label><input id="rename-game-name" value={renameName} autoFocus maxLength={120} required disabled={adding} onChange={event => setRenameName(event.target.value)} /><p>仅修改本软件中的名称，不修改 Steam 或游戏文件。</p></div>{dialogError && <Toast key={dialogError.id} tone="error" message={dialogError.message} onDismiss={() => setDialogError('')} />}<div className="modal-footer"><button type="button" className="secondary-button" disabled={adding} onClick={() => renameModal.current?.close()}>取消</button><button type="submit" className="primary-button" disabled={adding || !renameName.trim()}>{adding && <LoaderCircle size={16} className="spin" />}保存名称</button></div></form></Modal>}
    {recordGame && <Modal title="游戏记录" className="game-records-modal" onClose={() => setRecordGame(null)}><div className="records-entry-heading"><strong>{recordGame.name}</strong><span>{sourceName(recordGame.source)}</span></div><GameRecords key={recordGame.id} gameId={recordGame.id} /></Modal>}
    {removeGame && <Modal ref={removeModal} title="移除游戏" busy={adding} onClose={() => setRemoveGame(null)}><p className="remove-description">移除“{removeGame.name}”及它的全部伴侣资料？游戏安装文件会保留。</p><p className="remove-source">游戏来源：{sourceName(removeGame.source)}</p><p className="remove-scope">将清空此条目的待办、备忘录、攻略标签页、AI 对话与摘要、窗口设置。</p><p className="remove-preserved">游戏存档、其他游戏资料、共享网页登录状态及软件设置会保留。</p>{dialogError && <Toast key={dialogError.id} tone="error" message={dialogError.message} onDismiss={() => setDialogError('')} />}<div className="modal-footer"><button className="secondary-button" disabled={adding} onClick={() => removeModal.current?.close()}>取消</button><button className="danger-button" disabled={adding} onClick={() => { void removeSelected(); }}>{adding ? <LoaderCircle size={17} className="spin" /> : <Trash2 size={17} />}移除游戏</button></div></Modal>}
    {closePrompt && <Modal ref={closeModal} title="关闭 Xin GameMate" onClose={() => { void resolveClose(); }}><p className="remove-description">隐藏到托盘可保持伴侣运行，也可以彻底退出软件。</p>{!info?.trayAvailable && <p className="dialog-error">系统托盘暂不可用，无法隐藏窗口。</p>}{closeError && <Toast key={closeError.id} tone="error" message={closeError.message} onDismiss={() => setCloseError('')} />}<label className="remember-close"><input type="checkbox" checked={rememberClose} onChange={event => setRememberClose(event.target.checked)} />记住选择</label><div className="modal-footer close-footer"><button className="secondary-button" onClick={() => closeModal.current?.close()}>取消</button><div><button className="secondary-button" onClick={() => { closeAction.current = 'quit'; closeModal.current?.close(); }}>彻底退出</button><button className="primary-button" disabled={!info?.trayAvailable} onClick={() => { closeAction.current = 'hide'; closeModal.current?.close(); }}>隐藏到托盘</button></div></div></Modal>}
  </div>;
}

function Association({ token, onComplete }: { token: string; onComplete?: () => void }) {
  const modal = useRef<ModalHandle>(null);
  const [candidate, setCandidate] = useState<AssociationCandidate | null>(null);
  const [games, setGames] = useState<GameEntry[]>([]);
  const [selected, setSelected] = useState('');
  const [selectedEntry, setSelectedEntry] = useState<GameDetails | null>(null);
  const [confirmed, setConfirmed] = useState(false);
  const [busy, setBusy] = useState(false);
  const [attempt, setAttempt] = useState(0);
  const [dialogVersion, setDialogVersion] = useState(0);
  const [error, setError] = useFeedback();
  useEffect(() => {
    let current = true;
    setCandidate(null); setConfirmed(false); setBusy(false); setError('');
    void Promise.all([callHost('app.info'), callHost<AssociationCandidate>('session.candidate', { token }), callHost<GameEntry[]>('library.list')]).then(([, target, entries]) => {
      if (!current) return;
      setCandidate(target); setGames(entries);
      setSelected(target.suggestions.length === 1 ? target.suggestions[0] : '');
    }).catch(reason => { if (current) setError(errorText(reason)); });
    return () => { current = false; };
  }, [token, attempt]);
  useEffect(() => {
    let current = true; setSelectedEntry(null);
    if (selected) void callHost<GameDetails>('library.get', { id: selected }).then(value => { if (current) setSelectedEntry(value); }).catch(reason => { if (current) setError(errorText(reason)); });
    return () => { current = false; };
  }, [selected]);
  async function cancel() {
    setBusy(true);
    try { await callHost('session.cancel', { token }); onComplete?.(); }
    catch (reason) { setError(errorText(reason)); setDialogVersion(value => value + 1); }
    finally { setBusy(false); }
  }
  async function save() {
    if (!candidate || !confirmed || busy) return;
    setBusy(true); setError('');
    try { await callHost('session.bind', { token, id: selected }); onComplete?.(); }
    catch (reason) { setError(errorText(reason)); }
    finally { setBusy(false); }
  }
  return <div className="association-shell" data-token={token}><Modal ref={modal} key={dialogVersion} title="纠正游戏识别" className="association-modal" busy={busy} onClose={() => { void cancel(); }}>
    {error && <Toast key={error.id} tone="error" message={error.message} onDismiss={() => setError('')} />}
    <div className="association-body">
    {!candidate ? <div className="dialog-empty">{error ? <button className="secondary-button" onClick={() => setAttempt(value => value + 1)}>重新读取当前窗口</button> : <><LoaderCircle size={22} className="spin" /><span role="status">正在读取当前窗口</span></>}</div> : <>
      <p className="association-intro">核对当前程序，将它匹配到正确的已导入游戏条目。</p>
      <dl className="game-details-facts"><div><dt>当前程序</dt><dd>{candidate.name}</dd></div><div><dt>程序位置</dt><dd className="launch-entry">{candidate.executable}</dd></div></dl>
      {candidate.platformClient ? <p className="dialog-error association-warning"><CircleAlert size={17} />当前是平台客户端，请返回实际游戏窗口重新唤出。</p> : <>
        {candidate.launcher && <p className="association-warning">当前窗口可能属于启动器。请确认选择的是实际游戏程序。</p>}
        <div className="association-choice"><label htmlFor="association-game">游戏条目</label><select id="association-game" value={selected} disabled={busy || !games.length} onChange={event => { setSelected(event.target.value); setConfirmed(false); }}><option value="" disabled>请选择游戏</option>{games.map(game => <option key={game.id} value={game.id}>{game.name} · {sourceName(game.source)}</option>)}</select>{selected && <p className="association-entry">{selectedEntry ? selectedEntry.launchEntry : '正在读取条目启动入口'}</p>}</div>
        <label className="association-confirm"><input type="checkbox" checked={confirmed} disabled={busy} onChange={event => setConfirmed(event.target.checked)} />确认当前窗口是实际游戏，而非平台或启动器</label>
      </>}
    </>}
    </div>
    <div className="modal-footer"><button className="secondary-button" disabled={busy} onClick={() => modal.current?.close()}>取消</button><button className="primary-button" disabled={!candidate || candidate.platformClient || !confirmed || busy || !selectedEntry} onClick={() => { void save(); }}>{busy ? <LoaderCircle size={17} className="spin" /> : <Link2 size={17} />}确认纠正</button></div>
  </Modal></div>;
}

function CompanionOpacity({ gameId, value, disabled, onError }: { gameId: string; value: number; disabled: boolean; onError: (message: string) => void }) {
  const [opacity, setOpacity] = useState(value);
  const [saving, setSaving] = useState(false);
  const pending = useRef<number | null>(null);
  const writing = useRef(false);
  const mounted = useRef(true);
  useEffect(() => { mounted.current = true; return () => { mounted.current = false; pending.current = null; }; }, []);
  useEffect(() => { if (!writing.current) setOpacity(value); }, [value]);
  async function change(next: number) {
    setOpacity(next); pending.current = next;
    if (writing.current) return;
    writing.current = true; setSaving(true);
    while (pending.current !== null && mounted.current) {
      const opacity = pending.current; pending.current = null;
      try { await callHost('window.opacity', { id: gameId, opacity }); }
      catch (reason) {
        pending.current = null;
        let restored = value;
        try { restored = (await callHost<OverlayStatus>('overlay.status')).opacity; } catch { /* Keep the last known saved value while disconnected. */ }
        if (mounted.current) { setOpacity(restored); onError(errorText(reason)); }
        break;
      }
    }
    writing.current = false;
    if (mounted.current) setSaving(false);
  }
  return <div className="companion-opacity" aria-busy={saving}>
    <label htmlFor="companion-opacity"><SlidersHorizontal size={14} /><span>透明度</span></label>
    <input id="companion-opacity" type="range" min={30} max={100} step={5} value={opacity} disabled={disabled} aria-valuetext={'可见度 ' + opacity + '%'} onChange={event => { void change(Number(event.target.value)); }} />
    <output htmlFor="companion-opacity" title={'可见度 ' + opacity + '%'}>{opacity}%</output>
  </div>;
}

function Companion({ gameId }: { gameId: string }) {
  const [game, setGame] = useState<GameEntry | null>(null);
  const [page, setPage] = useState<'records' | 'search' | 'ai'>('records');
  const [overlay, setOverlay] = useState<OverlayStatus | null>(null);
  const [session, setSession] = useState<SessionStatus | null>(null);
  const [collapsed, setCollapsed] = useState(false);
  const [error, setError] = useFeedback();
  const [failed, setFailed] = useState(false);
  const minimize = useRef<HTMLButtonElement>(null);
  useLayoutEffect(() => {
    const button = minimize.current;
    if (!button || collapsed) return;
    const report = () => {
      const rect = button.getBoundingClientRect();
      void callHost('window.layout', { x: Math.round(rect.x), y: Math.round(rect.y), width: Math.round(rect.width), height: Math.round(rect.height) }).catch(reason => {
        if (!(reason instanceof HostError && reason.code === 409)) setError(errorText(reason));
      });
    };
    report(); const observer = new ResizeObserver(report); observer.observe(document.documentElement);
    return () => observer.disconnect();
  }, [collapsed, game, page, setError]);
  useEffect(() => {
    setGame(null); setPage('records'); setError(''); setFailed(false); let current = true;
    if (!gameId) { void callHost('app.info').catch(reason => setError(errorText(reason))); return; }
    void Promise.all([callHost('app.info'), callHost<GameEntry>('library.get', { id: gameId }), callHost<{ id: string; page: 'records' | 'search' | 'ai' }>('session.current')]).then(([, entry, currentSession]) => { if (current) { setGame(entry); if (currentSession.id === gameId) setPage(currentSession.page); } }).catch(reason => { if (current) { setFailed(true); setError(errorText(reason)); } });
    return () => { current = false; };
  }, [gameId]);
  useEffect(() => {
    let current = true;
    const changed = () => { if (gameId) void callHost<GameEntry>('library.get', { id: gameId }).then(entry => { if (current) setGame(entry); }).catch(reason => { if (current) setError(errorText(reason)); }); };
    window.addEventListener('gamemate-library-changed', changed);
    return () => { current = false; window.removeEventListener('gamemate-library-changed', changed); };
  }, [gameId, setError]);
  useEffect(() => {
    let current = true;
    const read = () => { void Promise.all([callHost<OverlayStatus>('overlay.status'), callHost<SessionStatus>('session.status')]).then(([value, state]) => { if (current) { setOverlay(value); setCollapsed(value.collapsed); setSession(state); } }).catch(reason => { if (current) setError(errorText(reason)); }); };
    read(); const timer = window.setInterval(read, 600);
    return () => { current = false; clearInterval(timer); };
  }, []);
  useEffect(() => { if (overlay?.error) setError(overlay.error); else if (overlay?.phase === 'attached') setError(''); }, [overlay?.error, overlay?.phase, setError]);
  useEffect(() => { if (overlay?.settingsError) setError(overlay.settingsError); }, [overlay?.settingsError, setError]);
  useEffect(() => {
    const update = (event: Event) => setCollapsed((event as CustomEvent<{ collapsed: boolean }>).detail.collapsed);
    const restore = (event: Event) => setPage((event as CustomEvent<{ page: 'records' | 'search' | 'ai' }>).detail.page);
    const modeChanged = (event: Event) => setOverlay(previous => previous ? { ...previous, interactive: (event as CustomEvent<{ interactive: boolean }>).detail.interactive } : previous);
    const windowError = () => setError('窗口操作未能完成，请重试。');
    const association = (event: Event) => { const token = (event as CustomEvent<{ token: string }>).detail.token; setSession(previous => ({ entries: [], currentId: '', error: '', canCorrect: false, ...previous, associationToken: token })); };
    window.addEventListener('gamemate-companion-state', update);
    window.addEventListener('gamemate-session-page', restore);
    window.addEventListener('gamemate-mode-state', modeChanged);
    window.addEventListener('gamemate-window-error', windowError);
    window.addEventListener('gamemate-association', association);
    return () => { window.removeEventListener('gamemate-companion-state', update); window.removeEventListener('gamemate-session-page', restore); window.removeEventListener('gamemate-mode-state', modeChanged); window.removeEventListener('gamemate-window-error', windowError); window.removeEventListener('gamemate-association', association); };
  }, []);
  function changePage(next: 'records' | 'search' | 'ai') {
    setPage(next);
    void callHost('session.page', { id: gameId, page: next }).catch(reason => setError(errorText(reason)));
  }
  const companionMode = overlay?.interactive === false;
  const toggleShortcut = overlay?.toggleShortcut ?? 'Ctrl+Alt+Space', modeShortcut = overlay?.modeShortcut ?? 'Ctrl+Alt+M';
  const toggleHint = toggleShortcut + (overlay?.toggleAvailable ? '' : '（不可用）'), modeHint = modeShortcut + (overlay?.modeAvailable ? '' : '（不可用）');
  const searching = !!game && page === 'search';
  const windowActions = <div className="companion-window-actions">
    {game && <button type="button" className="icon-button companion-mode" aria-label="伴侣模式" aria-pressed={companionMode} title={!overlay?.modeAvailable ? '模式快捷键不可用，请先在设置中修改' : companionMode ? '返回操作模式（' + modeShortcut + '）' : '进入陪伴模式（' + modeShortcut + '）'} disabled={!overlay?.modeAvailable} onClick={() => { void callHost('overlay.mode', { interactive: companionMode }).catch(reason => setError(errorText(reason))); }}>{companionMode ? <MousePointer2Off size={17} /> : <MousePointer2 size={17} />}</button>}
    <button type="button" ref={minimize} className="icon-button" aria-label="最小化为悬浮图标" title="最小化为悬浮图标" onClick={() => { void callHost('window.minimize').catch(reason => setError(errorText(reason))); }}><Minus size={18} /></button>
  </div>;
  return <>
    <div className="companion-backdrop" aria-hidden="true" />
    <main className={'companion-shell' + (collapsed ? ' is-collapsed' : '') + (companionMode ? ' is-passive' : '')} aria-label={game ? game.name + '的游戏伴侣' : '游戏伴侣'} aria-hidden={collapsed || undefined} inert={collapsed}>
      <div className="companion-drag" aria-hidden="true" />
      {game && <nav className="companion-nav" aria-label="伴侣导航">
        <button type="button" aria-current={page === 'records' ? 'page' : undefined} onClick={() => changePage('records')}><NotebookPen size={16} />记录</button>
        <button type="button" aria-current={page === 'search' ? 'page' : undefined} onClick={() => changePage('search')}><Compass size={16} />搜索</button>
        <button type="button" aria-current={page === 'ai' ? 'page' : undefined} onClick={() => changePage('ai')}><Sparkles size={16} />AI</button>
        <button type="button" className="icon-button association-entry-button" aria-label="纠正游戏识别" title={session?.canCorrect ? '纠正游戏识别' : '切回实际游戏并按 ' + toggleShortcut + ' 唤出后纠正'} disabled={!session?.canCorrect} onClick={() => { void callHost<{ token: string }>('session.correct').then(value => setSession(previous => previous ? { ...previous, associationToken: value.token } : previous)).catch(reason => setError(errorText(reason))); }}><Link2 size={16} /></button>
      </nav>}
      {error && <Toast key={error.id} tone="error" message={error.message} onDismiss={() => setError('')} />}
      <div className="companion-body">
        {!searching && <header className="companion-header companion-page-toolbar">{windowActions}</header>}
        {!game ? failed ? <div className="dialog-empty"><p>伴侣暂时无法加载</p><button className="secondary-button" onClick={() => location.reload()}>重新加载</button></div> : <div className="dialog-empty" role="status"><LoaderCircle size={24} className="spin" />正在打开伴侣</div> : <>
          <div className="companion-records-content" hidden={page !== 'records'}><GameRecords key={game.id} gameId={game.id} passive={companionMode} /></div>
          <CompanionBrowser key={game.id} entryId={game.id} gameName={game.name} active={searching} windowActions={searching ? windowActions : null} />
          {page === 'ai' && <section className="companion-records companion-ai" aria-label="AI 问答"><div><h3>AI 问答暂不可用</h3></div></section>}
        </>}
      </div>
      {game && <footer className="companion-shortcuts">
        <CompanionOpacity key={gameId} gameId={gameId} value={overlay?.opacity ?? 100} disabled={companionMode || !overlay} onError={setError} />
        <small>{companionMode ? <span>{modeHint} 返回操作模式</span> : <><span>{toggleHint} 唤出／收起</span><span>{modeHint} 切换模式</span></>}</small>
      </footer>}
    </main>
    {collapsed && <button className="floating-entry" aria-label="展开游戏伴侣" title={'展开伴侣（' + toggleShortcut + '）'} onClick={() => { void callHost('window.show').catch(reason => setError(errorText(reason))); }}><Gamepad2 size={23} strokeWidth={1.7} /></button>}
    {session?.associationToken && <Association key={session.associationToken} token={session.associationToken} onComplete={() => setSession(previous => previous ? { ...previous, associationToken: '' } : previous)} />}
  </>;
}

export function App() {
  const [hash, setHash] = useState(location.hash);
  useEffect(() => { const update = () => setHash(location.hash); window.addEventListener('hashchange', update); return () => window.removeEventListener('hashchange', update); }, []);
  const companion = /^#companion\/([a-f0-9-]{36})$/i.exec(hash);
  const association = /^#association\/([a-f0-9-]{36})$/i.exec(hash);
  const companionDocument = !!(companion || association || hash === '#entry');
  useLayoutEffect(() => { document.documentElement.classList.toggle('companion-document', companionDocument); }, [companionDocument]);
  if (association) return <Association key={association[1]} token={association[1]} />;
  return companion || hash === '#entry' ? <Companion gameId={companion?.[1] ?? ''} /> : <LibraryApp />;
}
