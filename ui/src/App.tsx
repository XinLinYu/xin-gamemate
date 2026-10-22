import { useCallback, useEffect, useRef, useState } from 'react';
import type { ReactNode } from 'react';
import { ArrowDownToLine, Check, ChevronRight, CircleAlert, Download, FolderOpen, Gamepad2, LayoutGrid, List, LoaderCircle, MoreHorizontal, PanelLeftClose, PanelLeftOpen, Play, Plus, RotateCw, Search, Settings, SlidersHorizontal, Trash2, X } from 'lucide-react';
import { callHost } from './host';
import type { GameEntry, HostInfo, Preferences } from './host';
import appLogo from './assets/xingamemate-icon.png';

const sourceName = (source: GameEntry['source']) => source === 'steam' ? 'Steam' : '手动添加';
const errorText = (reason: unknown) => reason instanceof Error ? reason.message : '操作未能完成，请重试。';

function Modal({ title, children, busy, onClose }: { title: string; children: ReactNode; busy?: boolean; onClose: () => void }) {
  const ref = useRef<HTMLDialogElement>(null);
  useEffect(() => { const dialog = ref.current!; dialog.showModal(); return () => dialog.close(); }, []);
  return <dialog ref={ref} className="modal" aria-labelledby="dialog-title" onCancel={event => { event.preventDefault(); if (!busy) onClose(); }} onClick={event => { if (event.target === event.currentTarget && !busy) onClose(); }}>
    <section className="modal-content">
      <header className="modal-header"><h2 id="dialog-title">{title}</h2><button className="icon-button" aria-label="关闭对话框" disabled={busy} onClick={onClose}><X size={19} /></button></header>
      {children}
    </section>
  </dialog>;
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
  const [error, setError] = useState('');
  const [notice, setNotice] = useState('');
  const [page, setPage] = useState<'library' | 'settings'>('library');
  const [collapsed, setCollapsed] = useState(false);
  const [search, setSearch] = useState('');
  const [filter, setFilter] = useState<'all' | GameEntry['source']>('all');
  const [saving, setSaving] = useState(false);
  const [openingId, setOpeningId] = useState('');
  const [addMode, setAddMode] = useState<'choose' | 'steam' | 'manual' | null>(null);
  const [candidates, setCandidates] = useState<GameEntry[]>([]);
  const [selected, setSelected] = useState<string[]>([]);
  const [manualName, setManualName] = useState('');
  const [adding, setAdding] = useState(false);
  const [dialogError, setDialogError] = useState('');
  const [removeGame, setRemoveGame] = useState<GameEntry | null>(null);

  const load = useCallback(async () => {
    setLoading(true); setError('');
    try {
      const [host, entries, settings] = await Promise.all([callHost<HostInfo>('app.info'), callHost<GameEntry[]>('library.list'), callHost<Preferences>('settings.get')]);
      setInfo(host); setGames(entries); setPreferences(settings);
    } catch (reason) { setInfo(null); setError(errorText(reason)); }
    finally { setLoading(false); }
  }, []);
  useEffect(() => { void load(); }, [load]);
  useEffect(() => { if (!notice) return; const timer = window.setTimeout(() => setNotice(''), 5000); return () => window.clearTimeout(timer); }, [notice]);

  async function savePreference<K extends keyof Preferences>(key: K, value: Preferences[K]) {
    setSaving(true); setError('');
    try { await callHost('settings.set', { key, value }); setPreferences(previous => ({ ...previous, [key]: value })); }
    catch (reason) { setError(errorText(reason)); }
    finally { setSaving(false); }
  }

  async function openGame(game: GameEntry) {
    setOpeningId(game.id); setError('');
    try { await callHost('library.open', { id: game.id }); setNotice('已发送“' + game.name + '”的启动请求'); }
    catch (reason) { setError(errorText(reason)); }
    finally { setOpeningId(''); }
  }

  function startAdding() { setDialogError(''); setCandidates([]); setSelected([]); setAddMode('choose'); }
  async function scanSteam() {
    setAddMode('steam'); setAdding(true); setDialogError(''); setCandidates([]); setSelected([]);
    try { setCandidates(await callHost<GameEntry[]>('library.scanSteam')); }
    catch (reason) { setDialogError(errorText(reason)); }
    finally { setAdding(false); }
  }
  async function pickManual() {
    setAdding(true); setDialogError('');
    try {
      const game = await callHost<GameEntry | null>('library.pickManual');
      if (game) { setCandidates([game]); setSelected(game.imported ? [] : [game.id]); setManualName(game.name); setAddMode('manual'); }
    } catch (reason) { setDialogError(errorText(reason)); }
    finally { setAdding(false); }
  }
  async function importSelected() {
    setAdding(true); setDialogError('');
    try {
      const entries = await callHost<GameEntry[]>('library.import', { ids: selected, ...(addMode === 'manual' ? { name: manualName.trim() } : {}) });
      setGames(entries); setAddMode(null); setNotice('已添加 ' + (entries.length - games.length) + ' 款游戏');
    } catch (reason) { setDialogError(errorText(reason)); }
    finally { setAdding(false); }
  }
  async function removeSelected() {
    if (!removeGame) return;
    setAdding(true); setDialogError('');
    try { setGames(await callHost<GameEntry[]>('library.remove', { id: removeGame.id })); setRemoveGame(null); }
    catch (reason) { setDialogError(errorText(reason)); }
    finally { setAdding(false); }
  }

  const normalizedSearch = search.trim().toLocaleLowerCase();
  const visible = games.filter(game => (filter === 'all' || game.source === filter) && game.name.toLocaleLowerCase().includes(normalizedSearch));
  const available = candidates.filter(game => !game.imported);
  const ready = !!info && !loading;

  return <div className={'app-shell' + (collapsed ? ' sidebar-collapsed' : '')} data-host-state={loading ? 'loading' : info ? 'ready' : 'error'}>
    <aside className="sidebar" aria-label="主导航">
      <div className="sidebar-top"><img className="brand-icon" src={appLogo} width={28} height={28} alt="Xin GameMate" /><button className="icon-button collapse-button" aria-label={collapsed ? '展开侧栏' : '收起侧栏'} aria-expanded={!collapsed} onClick={() => setCollapsed(!collapsed)}>{collapsed ? <PanelLeftOpen size={19} /> : <PanelLeftClose size={19} />}</button></div>
      <nav><button className={'nav-item' + (page === 'library' ? ' active' : '')} aria-current={page === 'library' ? 'page' : undefined} title="游戏库" onClick={() => setPage('library')}><Gamepad2 size={21} /><span>游戏库</span></button><button className="nav-item" title="模型配置暂不可用" disabled><SlidersHorizontal size={20} /><span>模型配置</span></button></nav>
      <button className={'nav-item settings-entry' + (page === 'settings' ? ' active' : '')} aria-current={page === 'settings' ? 'page' : undefined} title="设置" onClick={() => setPage('settings')}><Settings size={21} /><span>设置</span></button>
    </aside>

    <main id="main" className="main-content">
      {page === 'library' ? <>
        <header className="library-header"><h1>游戏库</h1><div className="library-actions"><label className="search-field"><Search size={18} /><input type="search" aria-label="搜索游戏" placeholder="搜索游戏" value={search} disabled={!ready} onChange={event => setSearch(event.target.value)} /></label><button className="primary-button" disabled={!ready} onClick={startAdding}><Plus size={18} />添加游戏</button></div></header>
        <div className="library-controls">
          <div className="source-filters" role="group" aria-label="按游戏来源筛选">{([['all', '全部'], ['steam', 'Steam'], ['manual', '手动添加']] as const).map(([value, label]) => <button key={value} className={filter === value ? 'selected' : ''} aria-pressed={filter === value} onClick={() => setFilter(value)}>{label}</button>)}</div>
          <div className="view-switch" role="group" aria-label="游戏显示方式"><button aria-label="封面网格" title="封面网格" aria-pressed={preferences.view === 'grid'} disabled={!ready || saving} onClick={() => { void savePreference('view', 'grid'); }}><LayoutGrid size={18} /></button><button aria-label="紧凑列表" title="紧凑列表" aria-pressed={preferences.view === 'list'} disabled={!ready || saving} onClick={() => { void savePreference('view', 'list'); }}><List size={19} /></button></div>
        </div>
      </> : <header className="library-header"><h1>设置</h1></header>}

      {error && <div className="notice error-notice" role="alert"><CircleAlert size={18} /><span>{error}</span><button className="text-button" onClick={() => { void load(); }}><RotateCw size={15} />重新加载</button><button className="icon-button" aria-label="关闭错误提示" onClick={() => setError('')}><X size={16} /></button></div>}
      {notice && <div className="notice success-notice" role="status"><Check size={17} />{notice}</div>}

      {page === 'library' ? <>
        {loading ? <div className="games-grid" aria-label="正在载入游戏库" aria-busy="true">{Array.from({ length: 8 }, (_, index) => <div className="game-skeleton" key={index} />)}</div> : ready && games.length === 0 ? <section className="empty-state"><div className="empty-icon"><Gamepad2 size={35} strokeWidth={1.4} /></div><h2>添加你的第一款游戏</h2><p>从 Steam 导入，或添加本机游戏。</p><div className="empty-actions"><button className="primary-button" onClick={() => { void scanSteam(); }}><Download size={17} />从 Steam 导入</button><button className="secondary-button" onClick={() => { startAdding(); void pickManual(); }}><FolderOpen size={17} />手动添加</button></div></section> : ready && visible.length === 0 ? <section className="empty-state"><Search size={31} strokeWidth={1.4} /><h2>没有找到游戏</h2><p>试试其他名称，或查看全部游戏。</p><button className="secondary-button" onClick={() => { setSearch(''); setFilter('all'); }}>显示全部</button></section> : <section className={preferences.view === 'grid' ? 'games-grid' : 'games-list'} aria-label="游戏列表">{visible.map(game => <GameCard key={game.id} game={game} opening={openingId === game.id} disabled={!!openingId} onOpen={() => { void openGame(game); }} onRemove={() => { setDialogError(''); setRemoveGame(game); }} />)}</section>}
      </> : <div className="settings-page">
        <section className="settings-group"><h2>游戏库</h2><div className="setting-row"><div><label htmlFor="library-view">显示方式</label><p>记住你选择的视图。</p></div><select id="library-view" value={preferences.view} disabled={!ready || saving} onChange={event => { void savePreference('view', event.target.value as Preferences['view']); }}><option value="grid">封面网格</option><option value="list">紧凑列表</option></select></div></section>
        <section className="settings-group"><h2>窗口</h2><div className="setting-row"><div><label htmlFor="close-action">关闭主界面时</label><p>可随时恢复为每次询问。</p></div><select id="close-action" value={preferences.closeAction} disabled={!ready || saving} onChange={event => { void savePreference('closeAction', event.target.value as Preferences['closeAction']); }}><option value="ask">每次询问</option><option value="hide" disabled={!info?.trayAvailable}>隐藏到托盘</option><option value="quit">彻底退出</option></select></div><div className="setting-row"><span>系统托盘</span><button className="secondary-button" disabled={!info?.trayAvailable || loading} onClick={() => { void callHost('window.hide').catch(reason => setError(errorText(reason))); }}><ArrowDownToLine size={16} />隐藏主界面</button></div></section>
        <section className="settings-group about-group"><img src={appLogo} width={36} height={36} alt="" /><div><h2>Xin GameMate</h2><p>{info ? '版本 v' + info.version : '尚未连接桌面程序'}</p></div></section>
      </div>}
    </main>

    {addMode && <Modal title={addMode === 'steam' ? '从 Steam 导入' : addMode === 'manual' ? '添加本机游戏' : '添加游戏'} busy={adding} onClose={() => setAddMode(null)}>
      {dialogError && <p className="dialog-error" role="alert"><CircleAlert size={17} />{dialogError}</p>}
      {addMode === 'choose' ? <div className="import-choices"><button className="import-choice" disabled={adding} onClick={() => { void scanSteam(); }}><Download size={23} /><span><strong>从 Steam 导入</strong><small>选择本机已安装的游戏</small></span><ChevronRight size={18} /></button><button className="import-choice" disabled={adding} onClick={() => { void pickManual(); }}><FolderOpen size={23} /><span><strong>手动添加</strong><small>选择程序或快捷方式</small></span>{adding ? <LoaderCircle size={18} className="spin" /> : <ChevronRight size={18} />}</button></div> : addMode === 'steam' ? <>
        {adding ? <div className="dialog-empty" role="status"><LoaderCircle size={24} className="spin" /><p>正在扫描已安装的游戏</p></div> : candidates.length === 0 ? <div className="dialog-empty"><Gamepad2 size={32} strokeWidth={1.3} /><p>{dialogError ? '扫描未完成' : '未找到已安装的 Steam 游戏'}</p><button className="secondary-button" onClick={() => { void pickManual(); }}><FolderOpen size={16} />手动添加</button><button className="text-button" onClick={() => { void scanSteam(); }}>重新扫描</button></div> : <><label className="select-all"><input type="checkbox" checked={available.length > 0 && selected.length === available.length} disabled={available.length === 0} onChange={event => setSelected(event.target.checked ? available.map(game => game.id) : [])} />全选<span>{selected.length} / {available.length}</span></label><div className="candidate-list">{candidates.map(game => <label key={game.id} className="candidate-row"><input type="checkbox" checked={game.imported || selected.includes(game.id)} disabled={game.imported} onChange={event => setSelected(previous => event.target.checked ? [...previous, game.id] : previous.filter(id => id !== game.id))} /><span>{game.name}</span><small>{game.imported ? '已在游戏库' : 'Steam'}</small></label>)}</div></>}
      </> : <div className="manual-form"><label htmlFor="game-name">游戏名称</label><input id="game-name" value={manualName} maxLength={120} disabled={adding || candidates[0]?.imported} onChange={event => setManualName(event.target.value)} /><p>{candidates[0]?.imported ? '这款游戏已在游戏库中。' : '保留所选程序或快捷方式的启动方式。'}</p><button className="text-button" disabled={adding} onClick={() => { void pickManual(); }}>重新选择文件</button></div>}
      {addMode !== 'choose' && <div className="modal-footer"><button className="secondary-button" disabled={adding} onClick={() => { setAddMode('choose'); setDialogError(''); }}>返回</button><button className="primary-button" disabled={adding || selected.length === 0 || (addMode === 'manual' && !manualName.trim())} onClick={() => { void importSelected(); }}>{adding ? <LoaderCircle size={17} className="spin" /> : <Plus size={17} />}{addMode === 'steam' ? '导入' + (selected.length ? ' ' + selected.length + ' 款游戏' : '') : '添加游戏'}</button></div>}
    </Modal>}

    {removeGame && <Modal title="移除游戏" busy={adding} onClose={() => setRemoveGame(null)}><p className="remove-description">移除“{removeGame.name}”及它的全部伴侣资料？游戏安装文件会保留。</p>{dialogError && <p className="dialog-error" role="alert">{dialogError}</p>}<div className="modal-footer"><button className="secondary-button" disabled={adding} onClick={() => setRemoveGame(null)}>取消</button><button className="danger-button" disabled={adding} onClick={() => { void removeSelected(); }}>{adding ? <LoaderCircle size={17} className="spin" /> : <Trash2 size={17} />}移除游戏</button></div></Modal>}
  </div>;
}

function Companion({ gameId }: { gameId: string }) {
  const [game, setGame] = useState<GameEntry | null>(null);
  const [error, setError] = useState('');
  useEffect(() => {
    setGame(null); setError(''); let current = true;
    void Promise.all([callHost('app.info'), callHost<GameEntry>('library.get', { id: gameId })]).then(([, entry]) => { if (current) setGame(entry); }).catch(reason => { if (current) setError(errorText(reason)); });
    return () => { current = false; };
  }, [gameId]);
  return <main className="companion-shell"><header className="companion-header"><img src={appLogo} width={28} height={28} alt="" /><div><h1>{game?.name ?? '游戏伴侣'}</h1>{game && <span className="game-source">{sourceName(game.source)}</span>}</div><button className="icon-button" aria-label="收起伴侣" title="收起伴侣" onClick={() => { void callHost('window.hide').catch(reason => setError(errorText(reason))); }}><X size={19} /></button></header>{error ? <p className="dialog-error" role="alert">{error}</p> : !game ? <div className="dialog-empty" role="status"><LoaderCircle size={24} className="spin" />正在打开伴侣</div> : <section className="companion-records"><h2>记录</h2><div><h3>待办事项</h3><p>暂无待办事项</p></div><div><h3>备忘录</h3><p>暂无备忘录</p></div></section>}</main>;
}

export function App() {
  const [hash, setHash] = useState(location.hash);
  useEffect(() => { const update = () => setHash(location.hash); window.addEventListener('hashchange', update); return () => window.removeEventListener('hashchange', update); }, []);
  const companion = /^#companion\/([a-f0-9-]{36})$/i.exec(hash);
  return companion ? <Companion gameId={companion[1]} /> : <LibraryApp />;
}
