import { useCallback, useEffect, useId, useImperativeHandle, useLayoutEffect, useMemo, useRef, useState } from 'react';
import type { CSSProperties, ReactNode, Ref } from 'react';
import { flushSync } from 'react-dom';
import { ArrowUpCircle, Check, ChevronDown, ChevronRight, CircleAlert, CircleCheck, CircleHelp, Compass, Download, FileText, FolderOpen, Gamepad2, LayoutGrid, Link2, List, LoaderCircle, Minus, MousePointer2, MousePointer2Off, NotebookPen, Pin, Play, Plus, RefreshCw, Search, Settings, ShieldAlert, ShieldCheck, SlidersHorizontal, Sparkles, Trash2, X } from 'lucide-react';
import { callHost, HostError } from './host';
import type { AssociationCandidate, GameDetails, GameEntry, HostInfo, OverlayStatus, Preferences, RelaunchElevatedResponse, SessionAccessStatus, SessionStatus, SteamStatus, UpdateInstallResponse, UpdateStatus } from './host';
import { CompanionBrowser } from './CompanionBrowser';
import { CompanionAi } from './CompanionAi';
import { SafeMarkdown } from './SafeMarkdown';
import { ShortcutSettings } from './ShortcutSettings';
import { GameRecords } from './GameRecords';
import { GameMenu } from './GameMenu';
import type { GameAction } from './GameMenu';
import { Onboarding } from './Onboarding';
import { CommandPalette } from './CommandPalette';
import { TheaterView } from './TheaterView';
import type { LaunchState } from './TheaterView';
import { ModelConfigs } from './ModelConfigs';
import { getUiPreferences, updateUiPreferences, useResolvedTheme, useUiPreferences } from './theme';
import type { CompanionThemeMode, MainThemeMode } from './theme';
import { monogramInitial, monogramTone, useAmbientRgb } from './ambientColor';
import appLogo from './assets/xingamemate-icon.png';
import { Toast, useFeedback } from './Toast';

const sourceName = (source: GameEntry['source']) => source === 'steam' ? 'Steam' : '手动添加';
const errorText = (reason: unknown) => reason instanceof Error ? reason.message : '操作未能完成，请重试。';
function formatUpdateBytes(bytes: number): string {
  if (!Number.isFinite(bytes) || bytes <= 0) return '0 B';
  if (bytes < 1024) return `${bytes} B`;
  if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KB`;
  return `${(bytes / (1024 * 1024)).toFixed(1)} MB`;
}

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
    }, 150);
  };
  useImperativeHandle(handle, () => ({ close }));
  useLayoutEffect(() => {
    const dialog = ref.current!;
    opener.current = document.activeElement instanceof HTMLElement ? document.activeElement : null;
    dialog.showModal();
    return () => { window.clearTimeout(timer.current); dialog.close(); };
  }, []);
  return <dialog ref={ref} className={'modal ' + className} data-closing={closing} aria-labelledby={titleId}
    onCancel={event => { event.preventDefault(); if (!busy) close(); }}
    onClick={event => { if (event.target === event.currentTarget && !busy) close(); }}>
    <section className="modal-content" inert={closing}>
      <header className="modal-header">
        <h2 id={titleId}>{title}</h2>
        <button type="button" className="icon-button" aria-label="关闭对话框" disabled={busy || closing} onClick={close}><X size={18} /></button>
      </header>
      {children}
    </section>
  </dialog>;
}

function PreferenceSelect({ id, value, disabled, onChange, children }: { id: string; value: string; disabled: boolean; onChange: (value: string) => void; children: ReactNode }) {
  return <div className="preference-select">
    <select id={id} value={value} disabled={disabled} onChange={event => onChange(event.target.value)}>{children}</select>
    <ChevronDown size={14} aria-hidden="true" />
  </div>;
}

function CompatibilityBadge({ status }: { status: GameEntry['compatibility'] }) {
  const Icon = status === 'unsupported' ? CircleAlert : status === 'verified' ? CircleCheck : CircleHelp;
  return <span className={'compatibility-badge ' + status}>
    <Icon size={11} aria-hidden="true" />
    {status === 'unsupported' ? '不支持' : status === 'verified' ? '已验证可用' : '待验证'}
  </span>;
}

function GameArtwork({ game }: { game: GameEntry }) {
  const [failedCover, setFailedCover] = useState(false);
  useEffect(() => setFailedCover(false), [game.cover]);
  const tone = monogramTone(game.name);
  return game.cover && !failedCover ? <img src={game.cover} alt="" loading="lazy" decoding="async" onError={() => setFailedCover(true)} /> :
    <span className={'cover-fallback tone-' + tone}>
      <span className="cover-monogram" aria-hidden="true">{monogramInitial(game.name)}</span>
      <span className="cover-fallback-name">{game.name}</span>
    </span>;
}

function GameViewSwitch({ view, disabled, onChange }: { view: Preferences['view']; disabled: boolean; onChange: (view: Preferences['view']) => void }) {
  const ref = useSelectionIndicator(view);
  return <div ref={ref} className="view-switch" role="group" aria-label="游戏显示方式">
    <button type="button" aria-label="封面网格" title="封面网格" aria-pressed={view === 'grid'} disabled={disabled} onClick={() => onChange('grid')}><LayoutGrid size={16} /></button>
    <button type="button" aria-label="紧凑列表" title="紧凑列表" aria-pressed={view === 'list'} disabled={disabled} onClick={() => onChange('list')}><List size={17} /></button>
  </div>;
}

function GameCard({
  game,
  view,
  running,
  accessStatus = 'ok',
  opening,
  disabled,
  onFocusGame,
  onOpen,
  onDetails,
  onAction,
}: {
  game: GameEntry;
  view: Preferences['view'];
  running: boolean;
  accessStatus?: SessionAccessStatus;
  opening: boolean;
  disabled: boolean;
  onFocusGame: () => void;
  onOpen: () => void;
  onDetails: () => void;
  onAction: (action: GameAction) => void;
}) {
  const restricted = !running && accessStatus === 'privilege_mismatch';
  const protectedProc = !running && accessStatus === 'protected_process';
  if (view === 'list') {
    return <article className="game-card" aria-label={game.name} onMouseEnter={onFocusGame}>
      <div className="poster-frame">
        <button type="button" className="poster-hit" aria-label={'查看详情：' + game.name} disabled={disabled} onClick={onDetails}>
          <GameArtwork game={game} />
        </button>
      </div>
      <div className="game-caption">
        <h2>
          {game.pinned && <Pin size={11} className="pin-mark" aria-label="已置顶" />}
          <button type="button" className="game-title" title={'查看详情：' + game.name} aria-label={'查看详情：' + game.name} disabled={disabled} onClick={onDetails}>{game.name}</button>
        </h2>
        <div className="game-metadata">
          <span className="game-source">{sourceName(game.source)}</span>
          <CompatibilityBadge status={game.compatibility} />
          {running && <span className="running-badge"><span className="live-dot" />运行中</span>}
          {restricted && <span className="access-badge mismatch"><ShieldAlert size={11} aria-hidden="true" />权限受限</span>}
          {protectedProc && <span className="access-badge protected"><ShieldAlert size={11} aria-hidden="true" />访问受保护</span>}
        </div>
      </div>
      <div className="games-list-actions">
        <button type="button" className="open-game" aria-label={'打开游戏：' + game.name} disabled={disabled} aria-busy={opening} onClick={onOpen}>
          {opening ? <LoaderCircle size={13} className="spin" /> : <Play size={13} />}
          <span>{opening ? '正在打开' : '打开游戏'}</span>
        </button>
        <GameMenu game={game} disabled={disabled} onAction={onAction} />
      </div>
    </article>;
  }

  return <article className="game-card" aria-label={game.name} onMouseEnter={onFocusGame} onFocus={onFocusGame}>
    <div className="poster-frame">
      <button type="button" className="poster-hit" aria-label={'进入详情与记录：' + game.name} disabled={disabled} onClick={onDetails}>
        <GameArtwork game={game} />
        <span className="poster-sheen" aria-hidden="true" />
      </button>
      {(game.pinned || running || restricted || protectedProc) && <div className="poster-badges" aria-hidden="true">
        {running && <span className="poster-tag running"><span className="live-dot" />运行中</span>}
        {restricted && <span className="poster-tag restricted"><ShieldAlert size={10} aria-hidden="true" />权限受限</span>}
        {protectedProc && <span className="poster-tag protected"><ShieldAlert size={10} aria-hidden="true" />访问受保护</span>}
        {game.pinned && <span className="poster-tag">置顶</span>}
      </div>}
      <GameMenu game={game} disabled={disabled} onAction={onAction} />
      <button type="button" className="open-game" aria-label={'打开游戏：' + game.name} disabled={disabled} aria-busy={opening}
        onClick={event => { event.stopPropagation(); onOpen(); }}>
        {opening ? <LoaderCircle size={14} className="spin" /> : <Play size={14} />}
        <span>{opening ? '正在打开' : '打开游戏'}</span>
      </button>
    </div>
    <div className="game-caption">
      <h2>
        {game.pinned && <Pin size={11} className="pin-mark" aria-label="已置顶" />}
        <button type="button" className="game-title" title={'查看详情：' + game.name} aria-label={'查看详情：' + game.name} disabled={disabled} onClick={onDetails}>{game.name}</button>
      </h2>
      <div className="game-metadata">
        <span className="game-source">{sourceName(game.source)}</span>
        <CompatibilityBadge status={game.compatibility} />
        {running && <span className="running-badge"><span className="live-dot" />运行中</span>}
        {restricted && <span className="access-badge mismatch"><ShieldAlert size={11} aria-hidden="true" />权限受限</span>}
        {protectedProc && <span className="access-badge protected"><ShieldAlert size={11} aria-hidden="true" />访问受保护</span>}
      </div>
    </div>
  </article>;
}

function LibraryApp() {
  useResolvedTheme(false);
  const uiPrefs = useUiPreferences();

  const [info, setInfo] = useState<HostInfo | null>(null);
  const [games, setGames] = useState<GameEntry[]>([]);
  const [preferences, setPreferences] = useState<Preferences>({ view: 'grid', closeAction: 'ask' });
  const [loading, setLoading] = useState(true);
  const [error, publishError] = useFeedback();
  const [notice, publishNotice] = useFeedback();
  const setError = useCallback((message: string) => { if (message) publishNotice(''); publishError(message); }, [publishError, publishNotice]);
  const setNotice = useCallback((message: string) => { if (message) publishError(''); publishNotice(message); }, [publishError, publishNotice]);
  const [page, setPage] = useState<'library' | 'models' | 'settings'>('library');
  const [showOnboarding, setShowOnboarding] = useState(false);
  const [paletteOpen, setPaletteOpen] = useState(false);
  const [search, setSearch] = useState('');
  const [searchOpen, setSearchOpen] = useState(false);
  const [suggestionIndex, setSuggestionIndex] = useState(-1);
  const [filter, setFilter] = useState<'all' | GameEntry['source']>('all');
  const [saving, setSaving] = useState(false);
  const [openingIds, setOpeningIds] = useState<string[]>([]);
  const [activeGame, setActiveGame] = useState<GameEntry | null>(null);
  const [hoveredGameId, setHoveredGameId] = useState('');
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
  const [update, setUpdate] = useState<UpdateStatus | null>(null);
  const [updateModalOpen, setUpdateModalOpen] = useState(false);
  const [checkingUpdate, setCheckingUpdate] = useState(false);
  const [installingUpdate, setInstallingUpdate] = useState(false);
  const [updateDialogError, setUpdateDialogError] = useFeedback();
  const [relaunchingElevated, setRelaunchingElevated] = useState(false);

  const shellRef = useRef<HTMLDivElement>(null);
  const addModal = useRef<ModalHandle>(null);
  const removeModal = useRef<ModalHandle>(null);
  const renameModal = useRef<ModalHandle>(null);
  const closeModal = useRef<ModalHandle>(null);
  const updateModal = useRef<ModalHandle>(null);
  const closeAction = useRef<'cancel' | 'hide' | 'quit'>('cancel');
  const initialChecked = useRef(false);
  const restoreFocusGame = useRef('');
  const sourceRef = useSelectionIndicator(page + filter + (activeGame ? 'detail' : 'grid'));

  const scanning = scanState === 'scanning';
  const busy = adding || scanning || pickingFile;

  const load = useCallback(async () => {
    setLoading(true);
    setError('');
    try {
      const [host, entries, settings] = await Promise.all([
        callHost<HostInfo>('app.info'),
        callHost<GameEntry[]>('library.list'),
        callHost<Preferences>('settings.get'),
      ]);
      setInfo(host);
      setMaximized(host.maximized);
      setGames(entries);
      setPreferences(settings);
      if (!initialChecked.current) {
        initialChecked.current = true;
        if (!getUiPreferences().onboardingDone && entries.length === 0) {
          setShowOnboarding(true);
        }
      }
      setRefreshing(true);
      void callHost('library.refreshSteam').catch(() => { setRefreshing(false); setMetadataFailed(true); });
    } catch (reason) {
      setInfo(null);
      setError(errorText(reason));
    } finally {
      setLoading(false);
    }
  }, [setError]);

  useEffect(() => { void load(); }, [load]);

  useEffect(() => {
    if (!renameGame) return;
    const input = document.querySelector<HTMLInputElement>('#rename-game-name');
    input?.focus();
    input?.select();
  }, [renameGame]);

  useEffect(() => {
    if (page !== 'library' || activeGame || !restoreFocusGame.current) return;
    const name = restoreFocusGame.current;
    restoreFocusGame.current = '';
    const button = [...document.querySelectorAll<HTMLButtonElement>('.game-title')]
      .find(item => item.getAttribute('aria-label') === '查看详情：' + name);
    button?.focus();
  }, [page, activeGame]);

  useEffect(() => {
    let current = true;
    const changed = (event: Event) => {
      const detail = (event as CustomEvent<{ metadataComplete: boolean; metadataFailed: boolean }>).detail;
      if (detail?.metadataComplete) {
        setRefreshing(false);
        setMetadataFailed(detail.metadataFailed);
      }
      void Promise.all([callHost<GameEntry[]>('library.list'), callHost<SteamStatus>('library.steamStatus')]).then(([entries, status]) => {
        if (!current) return;
        setGames(entries);
        setScanIssues(status.issues);
        setCandidates(previous => previous.map(entry => status.entries.find(item => item.id === entry.id) ?? entry));
        setActiveGame(previous => previous ? entries.find(entry => entry.id === previous.id) ?? null : null);
      }).catch(reason => { if (current) setError(errorText(reason)); });
    };
    window.addEventListener('gamemate-library-changed', changed);
    return () => { current = false; window.removeEventListener('gamemate-library-changed', changed); };
  }, [setError]);

  useEffect(() => {
    if (!info || loading) return;
    let current = true;
    const read = () => {
      void Promise.all([callHost<SessionStatus>('session.status'), callHost<OverlayStatus>('overlay.status')]).then(([value, connection]) => {
        if (current) { setSessions(value); setOverlay(connection); }
      }).catch(reason => {
        if (current) setSessions(previous => ({ ...previous, entries: [], error: errorText(reason) }));
      });
    };
    read();
    const timer = window.setInterval(read, 1000);
    return () => { current = false; clearInterval(timer); };
  }, [info !== null, loading]);

  useEffect(() => {
    const stateChanged = (event: Event) => setMaximized((event as CustomEvent<{ maximized: boolean }>).detail.maximized);
    const requested = (event: Event) => {
      setInfo(previous => previous ? { ...previous, trayAvailable: (event as CustomEvent<{ trayAvailable: boolean }>).detail.trayAvailable } : previous);
      closeAction.current = 'cancel';
      setRememberClose(false);
      setCloseError('');
      setClosePrompt(true);
    };
    const windowError = () => setError('窗口操作未能完成，请重试。');
    const updateChanged = () => {
      void callHost<UpdateStatus>('update.status').then(snap => {
        setUpdate(snap);
        if (snap.status !== 'checking') setCheckingUpdate(false);
        if (snap.status !== 'installing') setInstallingUpdate(false);
      }).catch(() => { /* Keep previous update state if transient error occurs. */ });
    };
    window.addEventListener('gamemate-window-state', stateChanged);
    window.addEventListener('gamemate-close-request', requested);
    window.addEventListener('gamemate-window-error', windowError);
    window.addEventListener('gamemate-update-changed', updateChanged);
    return () => {
      window.removeEventListener('gamemate-window-state', stateChanged);
      window.removeEventListener('gamemate-close-request', requested);
      window.removeEventListener('gamemate-window-error', windowError);
      window.removeEventListener('gamemate-update-changed', updateChanged);
    };
  }, [setCloseError, setError]);

  useEffect(() => {
    if (!info || loading) return;
    let current = true;
    void callHost<UpdateStatus>('update.status').then(snap => {
      if (!current) return;
      setUpdate(snap);
      if (snap.status !== 'checking') setCheckingUpdate(false);
      if (snap.status !== 'installing') setInstallingUpdate(false);
    }).catch(() => { /* Non-blocking initial status read. */ });
    return () => { current = false; };
  }, [info !== null, loading]);

  // Global Ctrl+K Command Palette Shortcut
  useEffect(() => {
    const onKey = (event: KeyboardEvent) => {
      if (event.isComposing || event.keyCode === 229) return;
      if ((event.ctrlKey || event.metaKey) && !event.altKey && !event.shiftKey && event.key.toLowerCase() === 'k') {
        if (!info || loading || showOnboarding || document.querySelector('dialog[open]')) return;
        event.preventDefault();
        setPaletteOpen(open => !open);
      }
    };
    window.addEventListener('keydown', onKey);
    return () => window.removeEventListener('keydown', onKey);
  }, [info, loading, showOnboarding]);

  async function resolveClose() {
    const action = closeAction.current;
    setClosePrompt(false);
    try {
      await callHost('window.resolveClose', { action, remember: rememberClose });
      if (action !== 'cancel' && rememberClose) setPreferences(previous => ({ ...previous, closeAction: action }));
    } catch (reason) {
      closeAction.current = 'cancel';
      setCloseError(errorText(reason));
      setClosePrompt(true);
    }
  }

  async function savePreference<K extends keyof Preferences>(key: K, value: Preferences[K]) {
    if (saving || preferences[key] === value) return;
    setSaving(true);
    setError('');
    try {
      await callHost('settings.set', { key, value });
      const update = () => setPreferences(previous => ({ ...previous, [key]: value }));
      if (key === 'view' && page === 'library' && !activeGame && addMode !== 'steam') {
        await transitionLibrary(update).updateCallbackDone;
      } else {
        update();
      }
    } catch (reason) {
      setError(errorText(reason));
    } finally {
      setSaving(false);
    }
  }

  async function openGame(game: GameEntry) {
    if (openingIds.includes(game.id)) return;
    setOpeningIds(previous => (previous.includes(game.id) ? previous : [...previous, game.id]));
    setError('');
    try {
      const result = await callHost<{ launchRequested: boolean; message?: string }>('library.open', { id: game.id });
      setLaunches(previous => ({ ...previous, [game.id]: { status: 'requested', message: result.message ?? '' } }));
      setNotice('已发送「' + game.name + '」启动请求');
    } catch (reason) {
      const message = errorText(reason);
      setLaunches(previous => ({ ...previous, [game.id]: { status: 'failed', message } }));
      setError(message);
    } finally {
      setOpeningIds(previous => previous.filter(id => id !== game.id));
    }
  }

  function startAdding() {
    if (busy) return;
    setDialogError('');
    setCandidates([]);
    setSelected([]);
    setAddMode('choose');
  }

  async function scanSteam() {
    if (busy) return;
    setAddMode('steam');
    setScanState('scanning');
    setDialogError('');
    setCandidates([]);
    setSelected([]);
    setScanIssues([]);
    try {
      setCandidates(await callHost<GameEntry[]>('library.scanSteam'));
      setScanIssues((await callHost<SteamStatus>('library.steamStatus')).issues);
      setScanState('results');
    } catch (reason) {
      setDialogError(errorText(reason));
      setScanState('error');
    }
  }

  async function pickSteamLibrary() {
    if (busy) return;
    setPickingFile(true);
    setDialogError('');
    try {
      const entries = await callHost<GameEntry[] | null>('library.pickSteam');
      if (entries) {
        setCandidates(entries);
        setSelected([]);
        setScanState('results');
        setScanIssues((await callHost<SteamStatus>('library.steamStatus')).issues);
      }
    } catch (reason) {
      setDialogError(errorText(reason));
    } finally {
      setPickingFile(false);
    }
  }

  async function pickManual() {
    if (busy) return;
    setPickingFile(true);
    try {
      const game = await callHost<GameEntry | null>('library.pickManual');
      if (game) {
        setCandidates([game]);
        setSelected(game.imported ? [] : [game.id]);
        setManualName(game.name);
        setDialogError('');
        setAddMode('manual');
      }
    } catch (reason) {
      if (addMode) setDialogError(errorText(reason));
      else setError(errorText(reason));
    } finally {
      setPickingFile(false);
    }
  }

  async function importSelected() {
    setAdding(true);
    setDialogError('');
    try {
      const entries = await callHost<GameEntry[]>('library.import', { ids: selected, ...(addMode === 'manual' ? { name: manualName.trim() } : {}) });
      const addedCount = Math.max(0, entries.length - games.length);
      setGames(entries);
      addModal.current?.close();
      setNotice('已添加 ' + addedCount + ' 款游戏');
    } catch (reason) {
      setDialogError(errorText(reason));
    } finally {
      setAdding(false);
    }
  }

  async function removeSelected() {
    if (!removeGame) return;
    setAdding(true);
    setDialogError('');
    try {
      const removedId = removeGame.id;
      const removedName = removeGame.name;
      setGames(await callHost<GameEntry[]>('library.remove', { id: removedId }));
      if (activeGame?.id === removedId) setActiveGame(null);
      removeModal.current?.close();
      setNotice('已移除「' + removedName + '」及伴侣资料');
    } catch (reason) {
      setDialogError(errorText(reason));
    } finally {
      setAdding(false);
    }
  }

  async function manageGame(game: GameEntry, action: GameAction) {
    setDialogError('');
    if (action === 'remove') { setRemoveGame(game); return; }
    if (action === 'rename') { setRenameGame(game); setRenameName(game.name); return; }
    try {
      if (action === 'pin') {
        const updated = await callHost<GameEntry[]>('library.pin', { id: game.id, pinned: !game.pinned });
        setGames(updated);
        if (activeGame?.id === game.id) {
          const next = updated.find(item => item.id === game.id);
          if (next) setActiveGame(next);
        }
        setNotice(game.pinned ? '已取消置顶' : '已置顶「' + game.name + '」');
      } else {
        await callHost('library.directory', { id: game.id });
        setNotice('已打开游戏目录');
      }
    } catch (reason) {
      setError(errorText(reason));
    }
  }

  async function renameSelected() {
    if (!renameGame || adding) return;
    setAdding(true);
    setDialogError('');
    try {
      const updated = await callHost<GameEntry[]>('library.rename', { id: renameGame.id, name: renameName.trim() });
      setGames(updated);
      if (activeGame?.id === renameGame.id) {
        const next = updated.find(item => item.id === renameGame.id);
        if (next) setActiveGame(next);
      }
      renameModal.current?.close();
      setNotice('游戏名称已更新');
    } catch (reason) {
      setDialogError(errorText(reason));
    } finally {
      setAdding(false);
    }
  }

  const runningIds = useMemo(
    () => new Set(sessions.entries.filter(session => session.status === 'running').map(session => session.id)),
    [sessions.entries],
  );
  const accessByGame = useMemo(() => {
    const map = new Map<string, SessionAccessStatus>();
    for (const session of sessions.entries) {
      if (session.accessStatus && session.accessStatus !== 'ok') map.set(session.id, session.accessStatus);
    }
    return map;
  }, [sessions.entries]);
  const hostElevated = !!(info?.elevated || sessions.hostElevated);
  const mismatchGames = useMemo(
    () => games.filter(game => accessByGame.get(game.id) === 'privilege_mismatch'),
    [games, accessByGame],
  );
  const showPrivilegeBanner = !!info && !loading && !hostElevated && (mismatchGames.length > 0 || !!sessions.steamElevated);
  const normalizedSearch = search.trim().toLocaleLowerCase();
  const visible = games.filter(game => (filter === 'all' || game.source === filter) && game.name.toLocaleLowerCase().includes(normalizedSearch));
  const suggestions = visible.slice(0, 6);
  const showSuggestions = searchOpen && !!normalizedSearch;
  const activeSuggestion = showSuggestions ? suggestions[suggestionIndex] : undefined;
  const available = candidates.filter(game => !game.imported);
  const ready = !!info && !loading;

  const ambientTarget = activeGame
    ?? games.find(game => game.id === hoveredGameId)
    ?? games.find(game => runningIds.has(game.id))
    ?? visible[0]
    ?? null;
  const ambientRgb = useAmbientRgb(ambientTarget);

  useEffect(() => {
    shellRef.current?.style.setProperty('--ambient-rgb', ambientRgb);
  }, [ambientRgb]);

  function chooseSuggestion(game: GameEntry) {
    setSearch(game.name);
    setSearchOpen(false);
    setSuggestionIndex(-1);
  }

  function finishOnboarding() {
    updateUiPreferences({ onboardingDone: true });
    setShowOnboarding(false);
    setPage('library');
  }

  async function checkForUpdates() {
    if (!ready || checkingUpdate || update?.status === 'checking' || update?.status === 'downloading') return;
    setCheckingUpdate(true);
    setUpdateDialogError('');
    try {
      const snap = await callHost<UpdateStatus>('update.check');
      setUpdate(snap);
      if (snap.status !== 'checking') setCheckingUpdate(false);
    } catch (reason) {
      setError(errorText(reason));
      setCheckingUpdate(false);
    }
  }

  async function installReadyUpdate() {
    if (installingUpdate || update?.status !== 'ready') return;
    setInstallingUpdate(true);
    setUpdateDialogError('');
    try {
      await callHost<UpdateInstallResponse>('update.install');
      setNotice('已启动安装程序，请按安装向导完成升级；如取消安装可继续使用当前版本。');
      const snap = await callHost<UpdateStatus>('update.status');
      setUpdate(snap);
      if (snap.status !== 'installing') setInstallingUpdate(false);
    } catch (reason) {
      setUpdateDialogError(errorText(reason));
      setInstallingUpdate(false);
    }
  }

  async function relaunchElevated() {
    if (!ready || relaunchingElevated) return;
    setRelaunchingElevated(true);
    setError('');
    try {
      const res = await callHost<RelaunchElevatedResponse>('app.relaunchElevated');
      if (res.alreadyElevated) {
        setNotice('当前已在管理员模式下运行');
      } else if (res.cancelled) {
        setNotice('已取消管理员重启，软件保持普通权限运行');
      } else if (res.relaunching) {
        setNotice('正在以管理员身份重启 Xin GameMate…');
      }
    } catch (reason) {
      setError(errorText(reason));
    } finally {
      setRelaunchingElevated(false);
    }
  }

  const showDockUpdate = update?.status === 'downloading' || update?.status === 'ready' || update?.status === 'installing';

  return <div ref={shellRef} className={'app-shell' + (showOnboarding ? ' is-onboarding' : '')} data-host-state={loading ? 'loading' : info ? 'ready' : 'error'}>
    <div className="ambient-backdrop" aria-hidden="true" />

    <header className="topbar">
      <div className="topbar-brand">
        <img className="brand-icon" src={appLogo} width={28} height={28} alt="" />
        <span className="brand-name">Xin GameMate</span>
        {hostElevated && <span className="admin-mode-badge" title="当前会话临时以管理员模式运行，支持提权及普通权限的 DX11／DX12 游戏；彻底退出后下次正常启动自动恢复普通权限。"><ShieldCheck size={12} aria-hidden="true" />管理员模式</span>}
      </div>

      <div className="topbar-right">
        {!showOnboarding && <div className="library-search">
          <label className="search-field">
            <Search size={15} />
            <input type="search" role="combobox" aria-label="搜索游戏" placeholder="搜索游戏…" autoComplete="off" value={search} disabled={!ready}
              aria-autocomplete="list"
              aria-expanded={showSuggestions && suggestions.length > 0}
              aria-controls={showSuggestions && suggestions.length > 0 ? 'game-suggestions' : undefined}
              aria-activedescendant={activeSuggestion ? 'suggestion-' + activeSuggestion.id : undefined}
              onChange={event => {
                setSearch(event.target.value);
                if (page !== 'library' || activeGame) { setPage('library'); setActiveGame(null); }
                setSearchOpen(true);
                setSuggestionIndex(-1);
              }}
              onFocus={() => setSearchOpen(true)}
              onBlur={() => { setSearchOpen(false); setSuggestionIndex(-1); }}
              onKeyDown={event => {
                if (event.nativeEvent.isComposing || event.keyCode === 229) return;
                if ((event.key === 'ArrowDown' || event.key === 'ArrowUp') && normalizedSearch && suggestions.length) {
                  event.preventDefault();
                  setSearchOpen(true);
                  setSuggestionIndex(previous => (previous + (event.key === 'ArrowDown' ? 1 : previous < 0 ? 0 : -1) + suggestions.length) % suggestions.length);
                } else if (event.key === 'Enter' && showSuggestions && suggestions.length) {
                  event.preventDefault();
                  chooseSuggestion(activeSuggestion ?? suggestions[0]);
                } else if (event.key === 'Escape' && searchOpen) {
                  event.preventDefault();
                  event.stopPropagation();
                  setSearchOpen(false);
                  setSuggestionIndex(-1);
                }
              }} />
            {!search && <button type="button" className="cmd-hint-btn" title="打开快捷命令面板 (Ctrl+K)" disabled={!ready} onClick={() => setPaletteOpen(true)}>Ctrl+K</button>}
          </label>
          {showSuggestions && <div className="search-suggestions">
            {suggestions.length ? <div id="game-suggestions" role="listbox" aria-label="匹配的游戏">
              {suggestions.map((game, index) => <button key={game.id} type="button" id={'suggestion-' + game.id} role="option" tabIndex={-1} aria-selected={suggestionIndex === index} title={game.name}
                onPointerDown={event => event.preventDefault()}
                onMouseEnter={() => setSuggestionIndex(index)}
                onClick={() => chooseSuggestion(game)}>
                <em className="suggestion-thumb" aria-hidden="true">
                  {game.cover ? <img src={game.cover} alt="" /> : monogramInitial(game.name)}
                </em>
                <span>{game.name}</span>
                <small>{sourceName(game.source)}</small>
              </button>)}
            </div> : <p role="status">没有匹配的游戏</p>}
          </div>}
        </div>}

        <div className="window-controls" role="group" aria-label="窗口操作">
          <button type="button" aria-label="最小化" title="最小化" onClick={() => { void callHost('window.minimize').catch(reason => setError(errorText(reason))); }}>
            <svg width="12" height="12" viewBox="0 0 12 12" fill="none" aria-hidden="true">
              <path d="M1.5 6.5h9" stroke="currentColor" strokeWidth="1.15" strokeLinecap="round" />
            </svg>
          </button>
          <button type="button" aria-label={maximized ? '还原窗口' : '最大化'} title={maximized ? '还原窗口' : '最大化'} onClick={() => { void callHost('window.toggleMaximize').catch(reason => setError(errorText(reason))); }}>
            {maximized ? <svg width="12" height="12" viewBox="0 0 12 12" fill="none" aria-hidden="true">
              <rect x="1.75" y="3.75" width="6.5" height="6.5" rx="1.25" stroke="currentColor" strokeWidth="1.15" />
              <path d="M3.75 3.75V2.75a1 1 0 0 1 1-1h4.5a1 1 0 0 1 1 1v4.5a1 1 0 0 1-1 1h-1" stroke="currentColor" strokeWidth="1.15" strokeLinecap="round" />
            </svg> : <svg width="12" height="12" viewBox="0 0 12 12" fill="none" aria-hidden="true">
              <rect x="2" y="2" width="8" height="8" rx="1.5" stroke="currentColor" strokeWidth="1.15" />
            </svg>}
          </button>
          <button type="button" className="window-close" aria-label="关闭窗口" title="关闭窗口" onClick={() => { void callHost('window.close').catch(reason => setError(errorText(reason))); }}>
            <svg width="12" height="12" viewBox="0 0 12 12" fill="none" aria-hidden="true">
              <path d="M2.25 2.25l7.5 7.5M9.75 2.25l-7.5 7.5" stroke="currentColor" strokeWidth="1.15" strokeLinecap="round" />
            </svg>
          </button>
        </div>
      </div>
    </header>

    {error && <Toast key={'error-' + error.id} tone="error" message={error.message} onDismiss={() => setError('')} dismissLabel="关闭错误提示" action={{ label: '重新加载', run: () => { void load(); } }} />}
    {!error && notice && <Toast key={'notice-' + notice.id} message={notice.message} onDismiss={() => setNotice('')} />}

    {showOnboarding ? <Onboarding
      trayAvailable={!!info?.trayAvailable}
      closeAction={preferences.closeAction}
      onImported={entries => setGames(entries)}
      onSaveCloseAction={async action => { await savePreference('closeAction', action); }}
      onFinish={finishOnboarding}
    /> : <main id="main" className="main-content">
      {page === 'library' ? (activeGame ? <TheaterView
        game={activeGame}
        opening={openingIds.includes(activeGame.id)}
        launch={launches[activeGame.id]}
        runtime={sessions.entries.find(session => session.id === activeGame.id)}
        runtimeError={sessions.error}
        overlay={overlay}
        hostElevated={hostElevated}
        steamElevated={!!sessions.steamElevated}
        relaunchingElevated={relaunchingElevated}
        onRelaunchElevated={() => { void relaunchElevated(); }}
        onBack={() => { restoreFocusGame.current = activeGame.name; setActiveGame(null); }}
        onOpen={() => { void openGame(activeGame); }}
        onAction={action => { void manageGame(activeGame, action); }}
      /> : <>
        <div className="library-toolbar">
          <div ref={sourceRef} className="source-filters" role="group" aria-label="按游戏来源筛选">
            {([['all', '全部'], ['steam', 'Steam'], ['manual', '手动添加']] as const).map(([value, label]) => <button key={value} type="button" className={filter === value ? 'selected' : ''} aria-pressed={filter === value}
              onClick={() => { if (filter !== value) transitionLibrary(() => { setFilter(value); setSearchOpen(false); setSuggestionIndex(-1); }); }}>{label}</button>)}
          </div>
          <GameViewSwitch view={preferences.view} disabled={!ready || saving} onChange={view => { void savePreference('view', view); }} />
        </div>
        <header className="library-header">
          <div className="library-heading">
            <h1>游戏库</h1>
            {ready && games.length > 0 && <span className="library-summary">{visible.length} 款游戏</span>}
            {runningIds.size > 0 && <span className="library-running-pill"><span className="live-dot" />{runningIds.size} 款运行中</span>}
            {refreshing ? <span className="metadata-progress" role="status"><LoaderCircle size={13} className="spin" />正在同步封面与名称</span> :
              metadataFailed && <button type="button" className="metadata-progress metadata-retry" title="部分游戏封面暂未同步，点击重试" onClick={() => { setMetadataFailed(false); setRefreshing(true); void callHost('library.refreshSteam').catch(() => { setRefreshing(false); setMetadataFailed(true); }); }}><CircleAlert size={13} />部分资料未同步，点击重试</button>}
          </div>
        </header>

        {showPrivilegeBanner && <section className="privilege-banner" role="status" aria-label="权限不匹配提示">
          <div className="privilege-banner-icon" aria-hidden="true"><ShieldAlert size={18} /></div>
          <div className="privilege-banner-body">
            <strong>
              {mismatchGames.length > 0
                ? `检测到「${mismatchGames[0].name}」${mismatchGames.length > 1 ? `等 ${mismatchGames.length} 款游戏` : ''}正以管理员权限运行，悬浮入口暂无法显示`
                : '检测到当前 Steam 正以管理员权限运行，由其启动的游戏将无法显示悬浮入口'}
            </strong>
            <p>
              优先建议以普通权限重启 Steam／游戏（DX11／DX12／Vulkan 全部可用）；如因加速器或游戏本身必须管理员运行，也可临时以管理员身份重启 Xin GameMate（支持 DX11／DX12，提权运行的 Vulkan 游戏受系统限制仍需普通权限）。
            </p>
          </div>
          <div className="privilege-banner-actions">
            <button type="button" className="primary-button" disabled={relaunchingElevated} onClick={() => { void relaunchElevated(); }}>
              {relaunchingElevated ? <LoaderCircle size={14} className="spin" /> : <ShieldAlert size={14} />}
              <span>{relaunchingElevated ? '等待授权…' : '以管理员身份重启'}</span>
            </button>
          </div>
        </section>}

        <div className="library-results">
          {loading ? <div className="games-grid" aria-label="正在载入游戏库" aria-busy="true">
            {Array.from({ length: 8 }, (_, index) => <div className="game-skeleton-item" key={index}>
              <div className="game-skeleton" />
              <div className="game-skeleton-line" />
              <div className="game-skeleton-line short" />
            </div>)}
          </div> : !info ? <section className="empty-state">
            <div className="empty-icon"><CircleAlert size={26} strokeWidth={1.5} /></div>
            <h2>游戏库暂时无法加载</h2>
            <p>请检查应用运行状态后点击重试。</p>
            <button type="button" className="secondary-button" onClick={() => { void load(); }}>重新加载</button>
          </section> : games.length === 0 ? <section className="empty-state">
            <div className="empty-icon"><Gamepad2 size={28} strokeWidth={1.4} /></div>
            <h2>添加你的第一款游戏</h2>
            <p>导入本机已安装的 Steam 游戏，或手动添加任意游戏程序。</p>
            <div className="empty-actions">
              <button type="button" className="primary-button" disabled={busy} onClick={() => { void scanSteam(); }}><Download size={15} />从 Steam 导入</button>
              <button type="button" className="secondary-button" disabled={busy} onClick={() => { void pickManual(); }}><FolderOpen size={15} />手动添加</button>
            </div>
          </section> : visible.length === 0 ? <section className="empty-state">
            <div className="empty-icon"><Search size={24} strokeWidth={1.5} /></div>
            <h2>没有找到相关游戏</h2>
            <p>试试其他关键词，或清除筛选查看全部游戏。</p>
            <button type="button" className="secondary-button" onClick={() => { setSearch(''); setFilter('all'); }}>显示全部</button>
          </section> : <section className={preferences.view === 'grid' ? 'games-grid' : 'games-list'} aria-label="游戏列表">
            {visible.map(game => {
              const opening = openingIds.includes(game.id);
              return <GameCard key={game.id} game={game} view={preferences.view}
                running={runningIds.has(game.id)}
                accessStatus={accessByGame.get(game.id) ?? 'ok'}
                opening={opening}
                disabled={opening}
                onFocusGame={() => setHoveredGameId(game.id)}
                onOpen={() => { void openGame(game); }}
                onDetails={() => setActiveGame(game)}
                onAction={action => { void manageGame(game, action); }} />;
            })}
          </section>}
        </div>
      </>) : page === 'models' ? <ModelConfigs ready={ready} onError={setError} onNotice={setNotice} /> : <div className="settings-page">
        <h1>设置</h1>
        <section className="settings-group">
          <h2>外观与显示</h2>
          <div className="settings-list">
            <div className="setting-row">
              <div><label htmlFor="main-theme">主界面主题</label></div>
              <PreferenceSelect id="main-theme" value={uiPrefs.mainTheme} disabled={false} onChange={value => updateUiPreferences({ mainTheme: value as MainThemeMode })}>
                <option value="dark">深色（默认）</option>
                <option value="light">浅色</option>
                <option value="system">跟随系统</option>
              </PreferenceSelect>
            </div>
            <div className="setting-row">
              <div><label htmlFor="companion-theme">伴侣窗口主题</label></div>
              <PreferenceSelect id="companion-theme" value={uiPrefs.companionTheme} disabled={false} onChange={value => updateUiPreferences({ companionTheme: value as CompanionThemeMode })}>
                <option value="dark">深色（默认）</option>
                <option value="light">浅色</option>
                <option value="follow">跟随主界面</option>
              </PreferenceSelect>
            </div>
            <div className="setting-row">
              <div><label htmlFor="library-view">游戏库默认视图</label></div>
              <PreferenceSelect id="library-view" value={preferences.view} disabled={!ready || saving} onChange={value => { void savePreference('view', value as Preferences['view']); }}>
                <option value="grid">封面网格</option>
                <option value="list">紧凑列表</option>
              </PreferenceSelect>
            </div>
          </div>
        </section>

        <section className="settings-group">
          <h2>窗口与托盘</h2>
          <div className="settings-list">
            <div className="setting-row">
              <div><label htmlFor="close-action">关闭主界面时</label></div>
              <PreferenceSelect id="close-action" value={preferences.closeAction} disabled={!ready || saving} onChange={value => { void savePreference('closeAction', value as Preferences['closeAction']); }}>
                <option value="ask">每次询问</option>
                <option value="hide" disabled={!info?.trayAvailable}>隐藏到托盘</option>
                <option value="quit">彻底退出</option>
              </PreferenceSelect>
            </div>
          </div>
        </section>

        <ShortcutSettings disabled={!ready || saving} />

        <section className="settings-group">
          <h2>运行权限</h2>
          <div className="settings-list">
            <div className="setting-row">
              <div>
                <label>{hostElevated ? '当前运行在管理员模式（仅限本次会话）' : '当前运行在普通用户权限（默认推荐）'}</label>
                <p>
                  {hostElevated
                    ? '当前支持已提权及普通权限的 DX11／DX12 游戏；提权运行的 Vulkan 游戏受系统安全机制限制仍需以普通权限运行。彻底退出软件后，下次正常启动会自动恢复普通权限。'
                    : '优先建议以普通权限运行 Steam 与游戏（DX11／DX12／Vulkan 全部可用）。如使用加速器以管理员拉起 Steam 或游戏必须提权运行，可临时以管理员身份重启本软件（支持 DX11／DX12，不修改快捷方式）。'}
                </p>
              </div>
              {hostElevated ? (
                <span className="admin-mode-badge"><ShieldCheck size={12} aria-hidden="true" />管理员模式</span>
              ) : (
                <button type="button" className="secondary-button" disabled={!ready || relaunchingElevated} onClick={() => { void relaunchElevated(); }}>
                  {relaunchingElevated ? <LoaderCircle size={14} className="spin" /> : <ShieldAlert size={14} />}
                  <span>{relaunchingElevated ? '等待授权…' : '以管理员身份重启'}</span>
                </button>
              )}
            </div>
          </div>
        </section>

        <section className="settings-group">
          <h2>使用引导</h2>
          <div className="settings-list">
            <div className="setting-row">
              <div>
                <label>首次使用引导</label>
                <p>再次体验导入游戏与游戏内伴侣交互演示</p>
              </div>
              <button type="button" className="secondary-button" disabled={!ready} onClick={() => setShowOnboarding(true)}>重温引导</button>
            </div>
          </div>
        </section>

        <section className="settings-group about-group">
          <div className="about-identity">
            <img src={appLogo} width={36} height={36} alt="" />
            <div>
              <h2>Xin GameMate</h2>
              <p>{info ? '版本 v' + info.version : '正在连接…'}</p>
              {info && <p className="about-cef">CEF {info.cefVersion.split('+')[0]}</p>}
              {update && (
                update.status === 'checking' ? <p className="about-update-status">正在检查更新…</p> :
                update.status === 'downloading' ? <p className="about-update-status is-active">正在后台下载 v{update.latestVersion}（{update.progressPercent}%）</p> :
                update.status === 'ready' ? <p className="about-update-status is-ready">新版本 v{update.latestVersion} 已就绪（已通过 SHA-256 校验）</p> :
                update.status === 'installing' ? <p className="about-update-status is-ready">正在运行 v{update.latestVersion} 安装程序…</p> :
                update.status === 'up_to_date' && (update.manual || update.checkedAt) ? <p className="about-update-status">已是最新版本</p> :
                update.status === 'error' && update.manual && update.error ? <p className="about-update-status is-error">{update.error}</p> : null
              )}
            </div>
          </div>
          <div className="about-actions">
            {showDockUpdate && update ? (
              <button type="button" className="secondary-button about-upgrade-btn" disabled={!ready} onClick={() => { setUpdateDialogError(''); setUpdateModalOpen(true); }}>
                <ArrowUpCircle size={14} /><span>{update.status === 'ready' ? `升级到 v${update.latestVersion}` : update.status === 'installing' ? '查看安装进度' : `下载中 ${update.progressPercent}%`}</span>
              </button>
            ) : (
              <button type="button" className="secondary-button" disabled={!ready || checkingUpdate || update?.status === 'checking'} onClick={() => { void checkForUpdates(); }}>
                <RefreshCw size={14} className={checkingUpdate || update?.status === 'checking' ? 'spin' : undefined} />
                <span>{checkingUpdate || update?.status === 'checking' ? '正在检查…' : '检查更新'}</span>
              </button>
            )}
            <button type="button" className="secondary-button" disabled={!ready} onClick={() => { void callHost('app.openLicenses').catch(reason => setError(errorText(reason))); }}>
              <FileText size={14} /><span>查看开源许可</span>
            </button>
            <button type="button" className="secondary-button" disabled={!ready} onClick={() => { void callHost('app.openLogs').catch(reason => setError(errorText(reason))); }}>
              <FolderOpen size={14} /><span>打开日志目录</span>
            </button>
          </div>
        </section>
      </div>}
    </main>}

    {!showOnboarding && <nav className="bottom-dock" aria-label="主导航">
      <button type="button" className="dock-item dock-primary" title="添加游戏" disabled={!ready || busy} onClick={startAdding}>
        <Plus size={16} /><span>添加游戏</span>
      </button>
      <span className="dock-sep" aria-hidden="true" />
      <button type="button" className={'dock-item' + (page === 'library' ? ' active' : '')} aria-current={page === 'library' ? 'page' : undefined} title="游戏库"
        onClick={() => { setPage('library'); setActiveGame(null); }}>
        <Gamepad2 size={16} /><span>游戏库</span>
      </button>
      <button type="button" className={'dock-item' + (page === 'models' ? ' active' : '')} aria-current={page === 'models' ? 'page' : undefined} title="模型配置"
        disabled={!ready}
        onClick={() => { setPage('models'); setActiveGame(null); }}>
        <SlidersHorizontal size={15} /><span>模型配置</span>
      </button>
      <span className="dock-sep" aria-hidden="true" />
      <button type="button" className={'dock-item' + (page === 'settings' ? ' active' : '')} aria-current={page === 'settings' ? 'page' : undefined} title="设置"
        onClick={() => { setPage('settings'); setActiveGame(null); }}>
        <Settings size={16} /><span>设置</span>
      </button>
      {showDockUpdate && update && <button
        type="button"
        className={'dock-item dock-update' + (update.status === 'ready' ? ' is-ready' : update.status === 'installing' ? ' is-installing' : ' is-downloading')}
        style={update.status === 'downloading' ? { '--update-progress': `${Math.max(4, Math.min(100, update.progressPercent))}%` } as CSSProperties : undefined}
        title={update.status === 'downloading'
          ? `正在后台下载新版本 v${update.latestVersion}（${update.progressPercent}%）`
          : update.status === 'installing'
            ? `正在安装新版本 v${update.latestVersion}`
            : `新版本 v${update.latestVersion} 已下载并校验完成，点击立即升级`}
        aria-label={update.status === 'downloading'
          ? `正在下载新版本 v${update.latestVersion}，进度 ${update.progressPercent}%`
          : update.status === 'installing'
            ? `正在安装新版本 v${update.latestVersion}`
            : `升级到新版本 v${update.latestVersion}`}
        onClick={() => { setUpdateDialogError(''); setUpdateModalOpen(true); }}
      >
        {update.status === 'installing'
          ? <LoaderCircle size={16} className="spin" />
          : <ArrowUpCircle size={16} className="dock-update-icon" />}
        <span>{update.status === 'downloading' ? `更新 ${update.progressPercent}%` : update.status === 'installing' ? '升级中…' : '可升级'}</span>
        {update.status === 'ready' && <i className="dock-update-dot" aria-hidden="true" />}
      </button>}
    </nav>}

    {paletteOpen && <CommandPalette
      games={games}
      runningIds={runningIds}
      view={preferences.view}
      onClose={() => setPaletteOpen(false)}
      onSelectGame={game => { setPage('library'); setActiveGame(game); }}
      onOpenGame={game => { void openGame(game); }}
      onScanSteam={() => { void scanSteam(); }}
      onPickManual={() => { void pickManual(); }}
      onToggleView={() => { void savePreference('view', preferences.view === 'grid' ? 'list' : 'grid'); }}
      onOpenModels={() => { setPage('models'); setActiveGame(null); }}
      onOpenSettings={() => { setPage('settings'); setActiveGame(null); }}
      onReplayOnboarding={() => setShowOnboarding(true)}
      onSetFilter={next => { setPage('library'); setActiveGame(null); setFilter(next); }}
    />}

    {addMode && <Modal ref={addModal} title={addMode === 'steam' ? '从 Steam 导入' : addMode === 'manual' ? '添加本机游戏' : '添加游戏'} className={addMode === 'steam' ? 'steam-modal' : ''} busy={busy} onClose={() => setAddMode(null)}>
      <div className={addMode === 'steam' ? 'steam-body' : undefined}>
        {addMode === 'steam' && !scanning && scanIssues.length > 0 && <details className="scan-issues">
          <summary><CircleAlert size={14} />{candidates.length ? '部分游戏库目录未能读取' : '扫描未完成'} · {scanIssues.length} 项</summary>
          <ul>{scanIssues.map((issue, index) => <li key={index}>{issue}</li>)}</ul>
        </details>}
        {dialogError && <Toast key={dialogError.id} tone="error" message={dialogError.message} onDismiss={() => setDialogError('')} />}
        {addMode === 'choose' ? <div className="import-choices">
          <button type="button" className="import-choice" disabled={busy} onClick={() => { void scanSteam(); }}>
            <Download size={20} />
            <span><strong>从 Steam 导入</strong><small>扫描本机已安装的 Steam 游戏并自动同步封面</small></span>
            <ChevronRight size={16} />
          </button>
          <button type="button" className="import-choice" disabled={busy} onClick={() => { void pickManual(); }}>
            <FolderOpen size={20} />
            <span><strong>手动添加本机游戏</strong><small>选择任意游戏程序或桌面快捷方式</small></span>
            {pickingFile ? <LoaderCircle size={16} className="spin" /> : <ChevronRight size={16} />}
          </button>
        </div> : addMode === 'steam' ? <div className="steam-stage" key={scanning ? 'scanning' : candidates.length ? 'candidates' : 'empty'} aria-busy={scanning}>
          {scanning ? <div className="dialog-empty" role="status"><LoaderCircle size={22} className="spin" /><p>正在扫描本机已安装的 Steam 游戏…</p></div> :
            candidates.length === 0 ? <div className="dialog-empty">
              <Gamepad2 size={28} strokeWidth={1.3} />
              <p>{scanState === 'error' ? '扫描未能完成，请重试' : '未在本机检测到 Steam 游戏'}</p>
              <button type="button" className="secondary-button" disabled={busy} onClick={() => { void pickManual(); }}><FolderOpen size={15} />手动添加</button>
            </div> : <>
              <div className="steam-controls">
                <label className="select-all">
                  <input type="checkbox" checked={available.length > 0 && selected.length === available.length}
                    ref={element => { if (element) element.indeterminate = selected.length > 0 && selected.length < available.length; }}
                    disabled={busy || available.length === 0}
                    onChange={event => setSelected(event.target.checked ? available.map(game => game.id) : [])} />
                  全选
                </label>
                <span className="selection-count" aria-live="polite">{selected.length} / {available.length}</span>
                <GameViewSwitch view={preferences.view} disabled={busy || saving} onChange={view => { void savePreference('view', view); }} />
              </div>
              <div className={'candidate-list ' + (preferences.view === 'grid' ? 'games-grid' : 'games-list')} role="group" aria-label="检测到的 Steam 游戏">
                {candidates.map(game => <button key={game.id} type="button" className="candidate-card" aria-label={game.name} aria-pressed={game.imported || selected.includes(game.id)} disabled={busy || game.imported}
                  title={game.imported ? game.name + ' · 已在游戏库' : game.name}
                  onClick={() => setSelected(previous => previous.includes(game.id) ? previous.filter(id => id !== game.id) : [...previous, game.id])}>
                  <span className="game-cover"><GameArtwork game={game} /></span>
                  <span className="candidate-title">{game.name}</span>
                  <span className="game-source">{game.imported ? '已在游戏库' : 'Steam'}</span>
                  <span className="selection-mark" aria-hidden="true"><Check size={13} /></span>
                </button>)}
              </div>
            </>}
        </div> : <div className="manual-form">
          <label htmlFor="game-name">游戏名称</label>
          <input id="game-name" value={manualName} autoFocus maxLength={120} disabled={busy || candidates[0]?.imported} onChange={event => setManualName(event.target.value)} />
          <p>{candidates[0]?.imported ? '这款游戏已在游戏库中。' : '将直接按所选程序或快捷方式启动游戏。'}</p>
          <button type="button" className="text-button" disabled={busy} onClick={() => { void pickManual(); }}>重新选择文件</button>
        </div>}
      </div>
      {addMode !== 'choose' && <div className="modal-footer">
        {addMode === 'steam' ? <div className="scan-actions">
          <button type="button" className="secondary-button" disabled={busy} onClick={() => { void scanSteam(); }}><RefreshCw size={14} />重新扫描</button>
          <button type="button" className="secondary-button" disabled={busy} onClick={() => { void pickSteamLibrary(); }}>{pickingFile ? <LoaderCircle size={14} className="spin" /> : <FolderOpen size={14} />}选择库目录</button>
        </div> : <button type="button" className="secondary-button" disabled={busy} onClick={() => addModal.current?.close()}>取消</button>}
        <button type="button" className="primary-button" disabled={busy || selected.length === 0 || (addMode === 'manual' && !manualName.trim())} onClick={() => { void importSelected(); }}>
          {adding ? <LoaderCircle size={15} className="spin" /> : <Plus size={15} />}
          {addMode === 'steam' ? '导入' + (selected.length ? ' ' + selected.length + ' 款游戏' : '') : '添加游戏'}
        </button>
      </div>}
    </Modal>}

    {renameGame && <Modal ref={renameModal} title="重命名游戏" busy={adding} onClose={() => setRenameGame(null)}>
      <form onSubmit={event => { event.preventDefault(); void renameSelected(); }}>
        <div className="manual-form">
          <label htmlFor="rename-game-name">游戏名称</label>
          <input id="rename-game-name" value={renameName} autoFocus maxLength={120} required disabled={adding} onChange={event => setRenameName(event.target.value)} />
          <p>仅修改 Xin GameMate 中的显示名称，不会改动游戏原文件。</p>
        </div>
        {dialogError && <Toast key={dialogError.id} tone="error" message={dialogError.message} onDismiss={() => setDialogError('')} />}
        <div className="modal-footer">
          <button type="button" className="secondary-button" disabled={adding} onClick={() => renameModal.current?.close()}>取消</button>
          <button type="submit" className="primary-button" disabled={adding || !renameName.trim()}>{adding && <LoaderCircle size={14} className="spin" />}保存名称</button>
        </div>
      </form>
    </Modal>}

    {removeGame && <Modal ref={removeModal} title="移除游戏" busy={adding} onClose={() => setRemoveGame(null)}>
      <p className="remove-description">确定从游戏库移除「{removeGame.name}」吗？游戏安装文件会完整保留。</p>
      <p className="remove-source">游戏来源：{sourceName(removeGame.source)}</p>
      <div className="remove-boundaries">
        <div className="remove-boundary cleared">
          <h3><Trash2 size={13} />将会清除</h3>
          <p>此条目的待办、备忘录、攻略标签页、AI 对话与摘要、伴侣窗口设置。</p>
        </div>
        <div className="remove-boundary preserved">
          <h3><ShieldCheck size={13} />完整保留</h3>
          <p>游戏本体、游戏存档、其他游戏资料、共享网页登录状态及软件设置。</p>
        </div>
      </div>
      {dialogError && <Toast key={dialogError.id} tone="error" message={dialogError.message} onDismiss={() => setDialogError('')} />}
      <div className="modal-footer">
        <button type="button" className="secondary-button" disabled={adding} onClick={() => removeModal.current?.close()}>取消</button>
        <button type="button" className="danger-button" disabled={adding} onClick={() => { void removeSelected(); }}>{adding ? <LoaderCircle size={15} className="spin" /> : <Trash2 size={15} />}移除游戏</button>
      </div>
    </Modal>}

    {closePrompt && <Modal ref={closeModal} title="关闭 Xin GameMate" onClose={() => { void resolveClose(); }}>
      <p className="remove-description">隐藏到托盘后，进入游戏时仍可随时唤出伴侣。</p>
      {!info?.trayAvailable && <p className="dialog-error"><CircleAlert size={15} />当前环境系统托盘暂不可用，无法隐藏窗口。</p>}
      {closeError && <Toast key={closeError.id} tone="error" message={closeError.message} onDismiss={() => setCloseError('')} />}
      <label className="remember-close">
        <input type="checkbox" checked={rememberClose} onChange={event => setRememberClose(event.target.checked)} />记住我的选择
      </label>
      <div className="modal-footer close-footer">
        <button type="button" className="secondary-button" onClick={() => closeModal.current?.close()}>取消</button>
        <div>
          <button type="button" className="secondary-button" onClick={() => { closeAction.current = 'quit'; closeModal.current?.close(); }}>彻底退出</button>
          <button type="button" className="primary-button" disabled={!info?.trayAvailable} onClick={() => { closeAction.current = 'hide'; closeModal.current?.close(); }}>隐藏到托盘</button>
        </div>
      </div>
    </Modal>}

    {updateModalOpen && update && <Modal
      ref={updateModal}
      title={update.status === 'downloading' ? '正在下载软件更新' : update.status === 'installing' ? '正在安装软件更新' : '发现新版本'}
      className="update-modal"
      busy={installingUpdate}
      onClose={() => setUpdateModalOpen(false)}
    >
      <div className="update-modal-body">
        <div className={'update-version-strip' + (update.status === 'ready' || update.status === 'installing' ? ' is-ready' : '')}>
          <div className="update-version-icon" aria-hidden="true">
            {update.status === 'installing' ? <LoaderCircle size={20} className="spin" /> : <ArrowUpCircle size={20} />}
          </div>
          <div className="update-version-info">
            <h3>{update.releaseName || `Xin GameMate v${update.latestVersion}`}</h3>
            <p className="mono">v{update.currentVersion} → v{update.latestVersion}</p>
          </div>
          {update.status === 'ready' || update.status === 'installing' ? (
            <span className="update-verified-pill"><ShieldCheck size={13} />SHA-256 已校验</span>
          ) : (
            <span className="update-progress-pill mono">{update.progressPercent}%</span>
          )}
        </div>

        {update.status === 'downloading' && <div className="update-download-box">
          <div className="update-progress-track" role="progressbar" aria-valuenow={update.progressPercent} aria-valuemin={0} aria-valuemax={100}>
            <div className="update-progress-fill" style={{ width: `${Math.max(2, Math.min(100, update.progressPercent))}%` }} />
          </div>
          <div className="update-progress-meta">
            <span>后台自动下载中，完成后会自动校验完整性</span>
            <span className="mono">{formatUpdateBytes(update.downloadedBytes)}{update.totalBytes > 0 ? ` / ${formatUpdateBytes(update.totalBytes)}` : ''}</span>
          </div>
        </div>}

        {(update.status === 'ready' || update.status === 'installing') && <dl className="flat-facts update-facts">
          <div className="flat-fact-row"><dt>安装包</dt><dd className="mono">{update.installerName}</dd></div>
          <div className="flat-fact-row"><dt>文件大小</dt><dd className="mono">{formatUpdateBytes(update.totalBytes || update.downloadedBytes)}</dd></div>
          {update.sha256 && <div className="flat-fact-row"><dt>SHA-256</dt><dd className="mono update-hash" title={update.sha256}>{update.sha256.slice(0, 16)}…{update.sha256.slice(-8)}</dd></div>}
        </dl>}

        {update.releaseNotes.trim() && <div className="update-notes-section">
          <h4>更新内容</h4>
          <div className="update-notes-scroll">
            <SafeMarkdown content={update.releaseNotes} sources={[]} />
          </div>
        </div>}

        <div className="update-policy-note">
          <ShieldCheck size={14} aria-hidden="true" />
          <p>
            本机已安装时将默认执行覆盖升级，完整保留游戏库、待办备忘、AI 对话与模型配置（绝不影响游戏本体或存档）；
            如跨大版本或变更安装路径需先卸载旧版，安装程序会在执行前提醒，您可随时取消。
            {!update.installedBuild && ' 当前为便携版环境，安装后仍会自动沿用现有用户资料。'}
          </p>
        </div>

        {updateDialogError && <Toast key={updateDialogError.id} tone="error" message={updateDialogError.message} onDismiss={() => setUpdateDialogError('')} />}
      </div>

      <div className="modal-footer">
        <button type="button" className="secondary-button" disabled={installingUpdate} onClick={() => updateModal.current?.close()}>稍后</button>
        {update.status === 'ready' && <button type="button" className="primary-button update-install-cta" disabled={installingUpdate} onClick={() => { void installReadyUpdate(); }}>
          {installingUpdate ? <LoaderCircle size={15} className="spin" /> : <ArrowUpCircle size={15} />}
          <span>立即安装更新</span>
        </button>}
        {update.status === 'installing' && <button type="button" className="primary-button" disabled>
          <LoaderCircle size={15} className="spin" />
          <span>安装程序运行中…</span>
        </button>}
      </div>
    </Modal>}
  </div>;
}

function Association({ token, onComplete }: { token: string; onComplete?: () => void }) {
  useResolvedTheme(true);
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
      setCandidate(target);
      setGames(entries);
      setSelected(target.suggestions.length === 1 ? target.suggestions[0] : '');
    }).catch(reason => { if (current) setError(errorText(reason)); });
    return () => { current = false; };
  }, [token, attempt, setError]);

  useEffect(() => {
    let current = true;
    setSelectedEntry(null);
    if (selected) {
      void callHost<GameDetails>('library.get', { id: selected })
        .then(value => { if (current) setSelectedEntry(value); })
        .catch(reason => { if (current) setError(errorText(reason)); });
    }
    return () => { current = false; };
  }, [selected, setError]);

  async function cancel() {
    setBusy(true);
    try { await callHost('session.cancel', { token }); onComplete?.(); }
    catch (reason) { setError(errorText(reason)); setDialogVersion(value => value + 1); }
    finally { setBusy(false); }
  }

  async function save() {
    if (!candidate || !confirmed || busy) return;
    setBusy(true);
    setError('');
    try { await callHost('session.bind', { token, id: selected }); onComplete?.(); }
    catch (reason) { setError(errorText(reason)); }
    finally { setBusy(false); }
  }

  return <div className="association-shell" data-token={token}>
    <Modal ref={modal} key={dialogVersion} title="纠正游戏识别" className="association-modal" busy={busy} onClose={() => { void cancel(); }}>
      {error && <Toast key={error.id} tone="error" message={error.message} onDismiss={() => setError('')} />}
      <div className="association-body">
        {!candidate ? <div className="dialog-empty">
          {error ? <button type="button" className="secondary-button" onClick={() => setAttempt(value => value + 1)}>重新读取当前窗口</button> :
            <><LoaderCircle size={20} className="spin" /><span role="status">正在识别当前窗口…</span></>}
        </div> : <>
          <p className="association-intro">选择当前画面对应的游戏，以便关联正确的记录与攻略。</p>
          <dl className="flat-facts">
            <div className="flat-fact-row"><dt>当前程序</dt><dd>{candidate.name}</dd></div>
            <div className="flat-fact-row"><dt>程序位置</dt><dd className="launch-entry">{candidate.executable}</dd></div>
          </dl>
          {candidate.platformClient ? <p className="dialog-error association-warning"><CircleAlert size={15} />当前是平台客户端，请返回游戏画面后再重新唤出。</p> : <>
            {candidate.launcher && <p className="association-warning">当前窗口可能属于游戏启动器，请确认选择的是游戏本体程序。</p>}
            <div className="association-choice">
              <label htmlFor="association-game">关联到游戏</label>
              <select id="association-game" value={selected} disabled={busy || !games.length} onChange={event => { setSelected(event.target.value); setConfirmed(false); }}>
                <option value="" disabled>请选择游戏</option>
                {games.map(game => <option key={game.id} value={game.id}>{game.name} · {sourceName(game.source)}</option>)}
              </select>
              {selected && <p className="association-entry">{selectedEntry ? selectedEntry.launchEntry : '正在读取启动入口…'}</p>}
            </div>
            <label className="association-confirm">
              <input type="checkbox" checked={confirmed} disabled={busy} onChange={event => setConfirmed(event.target.checked)} />
              确认当前为游戏本体画面（非平台客户端或启动器）
            </label>
          </>}
        </>}
      </div>
      <div className="modal-footer">
        <button type="button" className="secondary-button" disabled={busy} onClick={() => modal.current?.close()}>取消</button>
        <button type="button" className="primary-button" disabled={!candidate || candidate.platformClient || !confirmed || busy || !selectedEntry} onClick={() => { void save(); }}>
          {busy ? <LoaderCircle size={15} className="spin" /> : <Link2 size={15} />}确认纠正
        </button>
      </div>
    </Modal>
  </div>;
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
    setOpacity(next);
    pending.current = next;
    if (writing.current) return;
    writing.current = true;
    setSaving(true);
    while (pending.current !== null && mounted.current) {
      const targetOpacity = pending.current;
      pending.current = null;
      try {
        await callHost('window.opacity', { id: gameId, opacity: targetOpacity });
      } catch (reason) {
        pending.current = null;
        let restored = value;
        try { restored = (await callHost<OverlayStatus>('overlay.status')).opacity; } catch { /* Keep last known value. */ }
        if (mounted.current) { setOpacity(restored); onError(errorText(reason)); }
        break;
      }
    }
    writing.current = false;
    if (mounted.current) setSaving(false);
  }

  return <div className="companion-opacity" aria-busy={saving}>
    <label htmlFor="companion-opacity"><SlidersHorizontal size={13} /><span>透明度</span></label>
    <input id="companion-opacity" type="range" min={30} max={100} step={5} value={opacity} disabled={disabled} aria-valuetext={'可见度 ' + opacity + '%'}
      onChange={event => { void change(Number(event.target.value)); }} />
    <output htmlFor="companion-opacity" title={'可见度 ' + opacity + '%'}>{opacity}%</output>
  </div>;
}

function Companion({ gameId }: { gameId: string }) {
  useResolvedTheme(true);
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
      void callHost('window.layout', {
        x: Math.round(rect.x),
        y: Math.round(rect.y),
        width: Math.round(rect.width),
        height: Math.round(rect.height),
      }).catch(reason => {
        if (!(reason instanceof HostError && reason.code === 409)) setError(errorText(reason));
      });
    };
    report();
    const observer = new ResizeObserver(report);
    observer.observe(document.documentElement);
    return () => observer.disconnect();
  }, [collapsed, game, page, setError]);

  useEffect(() => {
    setGame(null); setPage('records'); setError(''); setFailed(false);
    let current = true;
    if (!gameId) { void callHost('app.info').catch(reason => setError(errorText(reason))); return; }
    void Promise.all([
      callHost('app.info'),
      callHost<GameEntry>('library.get', { id: gameId }),
      callHost<{ id: string; page: 'records' | 'search' | 'ai' }>('session.current'),
    ]).then(([, entry, currentSession]) => {
      if (current) {
        setGame(entry);
        if (currentSession.id === gameId) setPage(currentSession.page);
      }
    }).catch(reason => {
      if (current) { setFailed(true); setError(errorText(reason)); }
    });
    return () => { current = false; };
  }, [gameId, setError]);

  useEffect(() => {
    let current = true;
    const changed = () => {
      if (gameId) {
        void callHost<GameEntry>('library.get', { id: gameId })
          .then(entry => { if (current) setGame(entry); })
          .catch(reason => { if (current) setError(errorText(reason)); });
      }
    };
    window.addEventListener('gamemate-library-changed', changed);
    return () => { current = false; window.removeEventListener('gamemate-library-changed', changed); };
  }, [gameId, setError]);

  useEffect(() => {
    let current = true;
    const read = () => {
      void Promise.all([callHost<OverlayStatus>('overlay.status'), callHost<SessionStatus>('session.status')])
        .then(([value, state]) => { if (current) { setOverlay(value); setCollapsed(value.collapsed); setSession(state); } })
        .catch(reason => { if (current) setError(errorText(reason)); });
    };
    read();
    const timer = window.setInterval(read, 600);
    return () => { current = false; clearInterval(timer); };
  }, [setError]);

  useEffect(() => {
    if (overlay?.error) setError(overlay.error);
    else if (overlay?.phase === 'attached') setError('');
  }, [overlay?.error, overlay?.phase, setError]);

  useEffect(() => {
    if (overlay?.settingsError) setError(overlay.settingsError);
  }, [overlay?.settingsError, setError]);

  useEffect(() => {
    const update = (event: Event) => setCollapsed((event as CustomEvent<{ collapsed: boolean }>).detail.collapsed);
    const restore = (event: Event) => setPage((event as CustomEvent<{ page: 'records' | 'search' | 'ai' }>).detail.page);
    const modeChanged = (event: Event) => setOverlay(previous => previous ? { ...previous, interactive: (event as CustomEvent<{ interactive: boolean }>).detail.interactive } : previous);
    const windowError = () => setError('窗口操作未能完成，请重试。');
    const association = (event: Event) => {
      const token = (event as CustomEvent<{ token: string }>).detail.token;
      setSession(previous => ({ entries: [], currentId: '', error: '', canCorrect: false, ...previous, associationToken: token }));
    };
    window.addEventListener('gamemate-companion-state', update);
    window.addEventListener('gamemate-session-page', restore);
    window.addEventListener('gamemate-mode-state', modeChanged);
    window.addEventListener('gamemate-window-error', windowError);
    window.addEventListener('gamemate-association', association);
    return () => {
      window.removeEventListener('gamemate-companion-state', update);
      window.removeEventListener('gamemate-session-page', restore);
      window.removeEventListener('gamemate-mode-state', modeChanged);
      window.removeEventListener('gamemate-window-error', windowError);
      window.removeEventListener('gamemate-association', association);
    };
  }, [setError]);

  function changePage(next: 'records' | 'search' | 'ai') {
    setPage(next);
    void callHost('session.page', { id: gameId, page: next }).catch(reason => setError(errorText(reason)));
  }

  const companionMode = overlay?.interactive === false;
  const toggleShortcut = overlay?.toggleShortcut ?? 'Ctrl+Alt+0';
  const modeShortcut = overlay?.modeShortcut ?? 'Ctrl+Alt+M';
  const toggleHint = toggleShortcut + (overlay?.toggleAvailable ? '' : '（不可用）');
  const modeHint = modeShortcut + (overlay?.modeAvailable ? '' : '（不可用）');
  const searching = !!game && page === 'search';

  const navBar = game ? <nav className="companion-nav" aria-label="伴侣导航">
    <button type="button" title="游戏记录" aria-current={page === 'records' ? 'page' : undefined} onClick={() => changePage('records')}><NotebookPen size={14} /><span>记录</span></button>
    <button type="button" title="攻略搜索" aria-current={page === 'search' ? 'page' : undefined} onClick={() => changePage('search')}><Compass size={14} /><span>搜索</span></button>
    <button type="button" title="AI 问答" aria-current={page === 'ai' ? 'page' : undefined} onClick={() => changePage('ai')}><Sparkles size={14} /><span>AI</span></button>
    <button type="button" className="association-entry-button" aria-label="纠正游戏识别"
      title={session?.canCorrect ? '纠正游戏识别' : '切回游戏按 ' + toggleShortcut + ' 唤出后可纠正识别'}
      disabled={!session?.canCorrect}
      onClick={() => {
        void callHost<{ token: string }>('session.correct')
          .then(value => setSession(previous => previous ? { ...previous, associationToken: value.token } : previous))
          .catch(reason => setError(errorText(reason)));
      }}><Link2 size={14} /></button>
  </nav> : null;

  const windowActions = <div className="companion-window-actions">
    {game && <button type="button" className="icon-button companion-mode" aria-label="伴侣模式" aria-pressed={companionMode}
      title={!overlay?.modeAvailable ? '模式快捷键不可用，请在设置中修改' : companionMode ? '返回操作模式（' + modeShortcut + '）' : '进入陪伴模式（' + modeShortcut + '）'}
      disabled={!overlay?.modeAvailable}
      onClick={() => { void callHost('overlay.mode', { interactive: companionMode }).catch(reason => setError(errorText(reason))); }}>
      {companionMode ? <MousePointer2Off size={15} /> : <MousePointer2 size={15} />}
    </button>}
    <button type="button" ref={minimize} className="icon-button" aria-label="最小化为悬浮图标" title="收起为悬浮入口"
      onClick={() => { void callHost('window.minimize').catch(reason => setError(errorText(reason))); }}>
      <Minus size={16} />
    </button>
  </div>;

  return <>
    {!collapsed && <div className="companion-backdrop" aria-hidden="true" />}
    <main className={'companion-shell' + (collapsed ? ' is-collapsed' : '') + (companionMode ? ' is-passive' : '')}
      aria-label={game ? game.name + '的游戏伴侣' : '游戏伴侣'} aria-hidden={collapsed || undefined} inert={collapsed}>
      <div className="companion-drag" aria-hidden="true" />
      {companionMode && !collapsed && <div className="passive-badge">陪伴中 · {modeHint} 返回</div>}
      {error && <Toast key={error.id} tone="error" message={error.message} onDismiss={() => setError('')} />}

      <div className="companion-body">
        {!searching && <header className="companion-header companion-page-toolbar">
          {navBar}
          <div className="companion-drag-spacer" aria-hidden="true" />
          {windowActions}
        </header>}

        {!game ? (failed ? <div className="dialog-empty"><p>伴侣暂时无法加载</p><button type="button" className="secondary-button" onClick={() => location.reload()}>重新加载</button></div> :
          <div className="dialog-empty" role="status"><LoaderCircle size={20} className="spin" /><p>正在准备伴侣…</p></div>) : <>
          <div className="companion-records-content" hidden={page !== 'records'}>
            <GameRecords key={game.id} gameId={game.id} passive={companionMode} />
          </div>
          <CompanionBrowser key={game.id} entryId={game.id} gameName={game.name} active={searching} navBar={searching ? navBar : null} windowActions={searching ? windowActions : null} />
          <CompanionAi key={'ai-' + game.id} gameId={game.id} gameName={game.name} active={page === 'ai'} passive={companionMode} onOpenSearch={() => changePage('search')} />
        </>}
      </div>

      {game && <footer className="companion-shortcuts">
        <CompanionOpacity key={gameId} gameId={gameId} value={overlay?.opacity ?? 100} disabled={companionMode || !overlay} onError={setError} />
        <small>
          {companionMode ? <span>{modeHint} 返回操作模式</span> : <>
            <span className="companion-shortcut-toggle">{toggleHint} 唤出／收起</span>
            <span className="companion-shortcut-mode">{modeHint} <span className="companion-shortcut-mode-full">陪伴模式</span><span className="companion-shortcut-mode-short">陪伴</span></span>
          </>}
        </small>
      </footer>}
    </main>

    {collapsed && <button type="button" className="floating-entry" aria-label="展开游戏伴侣" title={'展开伴侣（' + toggleShortcut + '）'}
      onClick={() => { void callHost('window.show').catch(reason => setError(errorText(reason))); }}>
      <img src={appLogo} width={28} height={28} alt="" />
    </button>}

    {session?.associationToken && <Association key={session.associationToken} token={session.associationToken} onComplete={() => setSession(previous => previous ? { ...previous, associationToken: '' } : previous)} />}
  </>;
}

export function App() {
  const [hash, setHash] = useState(location.hash);
  useEffect(() => {
    const update = () => setHash(location.hash);
    window.addEventListener('hashchange', update);
    return () => window.removeEventListener('hashchange', update);
  }, []);
  const companion = /^#companion\/([a-f0-9-]{36})$/i.exec(hash);
  const association = /^#association\/([a-f0-9-]{36})$/i.exec(hash);
  const companionDocument = !!(companion || association || hash === '#entry');
  useLayoutEffect(() => { document.documentElement.classList.toggle('companion-document', companionDocument); }, [companionDocument]);
  if (association) return <Association key={association[1]} token={association[1]} />;
  return companion || hash === '#entry' ? <Companion gameId={companion?.[1] ?? ''} /> : <LibraryApp />;
}
