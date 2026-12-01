import { useEffect, useLayoutEffect, useMemo, useRef, useState } from 'react';
import { Compass, Download, Filter, FolderOpen, LayoutGrid, List, Play, Search, Settings, SlidersHorizontal } from 'lucide-react';
import type { GameEntry, Preferences } from './host';
import { monogramInitial } from './ambientColor';

type PaletteEntry =
  | { id: string; group: 'games'; label: string; game: GameEntry; running: boolean }
  | { id: string; group: 'actions'; label: string; keywords: string; icon: 'steam' | 'manual' | 'view' | 'models' | 'settings' | 'guide'; run: () => void }
  | { id: string; group: 'filters'; label: string; keywords: string; run: () => void };

export function CommandPalette({
  games,
  runningIds,
  view,
  onClose,
  onSelectGame,
  onOpenGame,
  onScanSteam,
  onPickManual,
  onToggleView,
  onOpenModels,
  onOpenSettings,
  onReplayOnboarding,
  onSetFilter,
}: {
  games: GameEntry[];
  runningIds: Set<string>;
  view: Preferences['view'];
  onClose: () => void;
  onSelectGame: (game: GameEntry) => void;
  onOpenGame: (game: GameEntry) => void;
  onScanSteam: () => void;
  onPickManual: () => void;
  onToggleView: () => void;
  onOpenModels: () => void;
  onOpenSettings: () => void;
  onReplayOnboarding: () => void;
  onSetFilter: (filter: 'all' | GameEntry['source']) => void;
}) {
  const [query, setQuery] = useState('');
  const [activeIndex, setActiveIndex] = useState(0);
  const dialogRef = useRef<HTMLDialogElement>(null);
  const inputRef = useRef<HTMLInputElement>(null);
  const opener = useRef<HTMLElement | null>(null);

  useLayoutEffect(() => {
    const dialog = dialogRef.current;
    if (!dialog) return;
    opener.current = document.activeElement instanceof HTMLElement ? document.activeElement : null;
    dialog.showModal();
    inputRef.current?.focus();
    return () => {
      dialog.close();
      if (opener.current?.isConnected) opener.current.focus();
    };
  }, []);

  const items = useMemo<PaletteEntry[]>(() => {
    const q = query.trim().toLocaleLowerCase();
    const match = (text: string) => !q || text.toLocaleLowerCase().includes(q);

    const gameItems: PaletteEntry[] = games
      .filter(game => match(game.name))
      .slice(0, 8)
      .map(game => ({ id: 'game-' + game.id, group: 'games', label: game.name, game, running: runningIds.has(game.id) }));

    const actionItems: PaletteEntry[] = [
      { id: 'act-steam', group: 'actions' as const, label: '从 Steam 扫描导入游戏', keywords: '导入 steam', icon: 'steam' as const, run: onScanSteam },
      { id: 'act-manual', group: 'actions' as const, label: '手动添加本机游戏', keywords: '导入 手动', icon: 'manual' as const, run: onPickManual },
      { id: 'act-view', group: 'actions' as const, label: view === 'grid' ? '切换为紧凑列表视图' : '切换为封面网格视图', keywords: '视图 列表 网格', icon: 'view' as const, run: onToggleView },
      { id: 'act-models', group: 'actions' as const, label: '打开模型配置', keywords: '模型 api ai', icon: 'models' as const, run: onOpenModels },
      { id: 'act-settings', group: 'actions' as const, label: '打开软件设置', keywords: '设置 主题 快捷键', icon: 'settings' as const, run: onOpenSettings },
      { id: 'act-guide', group: 'actions' as const, label: '重温首次使用引导', keywords: '引导 教程', icon: 'guide' as const, run: onReplayOnboarding },
    ].filter(item => match(item.label) || match(item.keywords));

    const filterItems: PaletteEntry[] = [
      { id: 'flt-all', group: 'filters' as const, label: '查看全部游戏', keywords: '筛选 全部', run: () => onSetFilter('all') },
      { id: 'flt-steam', group: 'filters' as const, label: '仅看 Steam 游戏', keywords: '筛选 steam', run: () => onSetFilter('steam') },
      { id: 'flt-manual', group: 'filters' as const, label: '仅看手动添加的游戏', keywords: '筛选 手动', run: () => onSetFilter('manual') },
    ].filter(item => match(item.label) || match(item.keywords));

    return [...gameItems, ...actionItems, ...filterItems];
  }, [games, runningIds, query, view, onScanSteam, onPickManual, onToggleView, onOpenModels, onOpenSettings, onReplayOnboarding, onSetFilter]);

  useEffect(() => {
    setActiveIndex(0);
  }, [query]);

  function execute(item: PaletteEntry, shiftKey = false) {
    onClose();
    if (item.group !== 'games') {
      item.run();
      return;
    }
    if (shiftKey) {
      onOpenGame(item.game);
      return;
    }
    onSelectGame(item.game);
  }

  const groupLabels: Record<PaletteEntry['group'], string> = {
    games: '游戏库',
    actions: '快捷操作',
    filters: '筛选来源',
  };

  const renderedGroups: PaletteEntry['group'][] = ['games', 'actions', 'filters'];

  return <dialog ref={dialogRef} className="cmd-dialog cmd-backdrop" aria-label="快捷命令面板"
    onCancel={event => { event.preventDefault(); onClose(); }}
    onClick={event => { if (event.target === event.currentTarget) onClose(); }}>
    <div className="cmd-panel">
      <div className="cmd-input-row">
        <Search size={16} />
        <input ref={inputRef} value={query} placeholder="搜索游戏或快捷指令…" aria-label="输入游戏名或指令"
          onChange={event => setQuery(event.target.value)}
          onKeyDown={event => {
            if (event.nativeEvent.isComposing || event.keyCode === 229) return;
            if (event.key === 'Escape') {
              event.preventDefault();
              event.stopPropagation();
              onClose();
              return;
            }
            if (event.key === 'ArrowDown' && items.length) {
              event.preventDefault();
              setActiveIndex(index => (index + 1) % items.length);
              return;
            }
            if (event.key === 'ArrowUp' && items.length) {
              event.preventDefault();
              setActiveIndex(index => (index - 1 + items.length) % items.length);
              return;
            }
            if (event.key === 'Home' && items.length) {
              event.preventDefault();
              setActiveIndex(0);
              return;
            }
            if (event.key === 'End' && items.length) {
              event.preventDefault();
              setActiveIndex(items.length - 1);
              return;
            }
            if (event.key === 'Enter' && items[activeIndex]) {
              event.preventDefault();
              execute(items[activeIndex], event.shiftKey);
            }
          }} />
        <kbd className="keycap keycap-sm">Esc</kbd>
      </div>

      <div className="cmd-list" role="listbox" aria-label="命令结果">
        {items.length === 0 ? <div className="cmd-empty">没有匹配的游戏或快捷指令</div> : renderedGroups.map(group => {
          const groupItems = items.filter(item => item.group === group);
          if (!groupItems.length) return null;
          return <div key={group}>
            <div className="cmd-group-title">{groupLabels[group]}</div>
            {groupItems.map(item => {
              const index = items.indexOf(item);
              const active = index === activeIndex;
              return <div key={item.id} role="option" aria-selected={active} className="cmd-item"
                onMouseEnter={() => setActiveIndex(index)}
                onClick={() => execute(item, false)}>
                {item.group === 'games' ? <>
                  <span className="suggestion-thumb">
                    {item.game.cover ? <img src={item.game.cover} alt="" /> : monogramInitial(item.game.name)}
                  </span>
                  <span className="cmd-item-label">{item.label}</span>
                  {item.running && <span className="running-badge"><span className="live-dot" />运行中</span>}
                  <button type="button" className="cmd-quick-launch" title={'打开游戏：' + item.game.name}
                    onClick={event => { event.stopPropagation(); execute(item, true); }}>
                    <Play size={11} />打开
                  </button>
                </> : item.group === 'actions' ? <>
                  {item.icon === 'steam' ? <Download size={15} /> : item.icon === 'manual' ? <FolderOpen size={15} /> : item.icon === 'view' ? (view === 'grid' ? <List size={15} /> : <LayoutGrid size={15} />) : item.icon === 'models' ? <SlidersHorizontal size={15} /> : item.icon === 'settings' ? <Settings size={15} /> : <Compass size={15} />}
                  <span className="cmd-item-label">{item.label}</span>
                </> : <>
                  <Filter size={15} />
                  <span className="cmd-item-label">{item.label}</span>
                </>}
              </div>;
            })}
          </div>;
        })}
      </div>

      <div className="cmd-footer">
        <div>
          <span><kbd>↑</kbd> <kbd>↓</kbd> 选择</span>
          <span><kbd>Enter</kbd> 进入</span>
          <span><kbd>Shift+Enter</kbd> 直接打开游戏</span>
        </div>
        <span><kbd>Ctrl+K</kbd> 随时唤出</span>
      </div>
    </div>
  </dialog>;
}
