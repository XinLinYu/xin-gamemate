import { useEffect, useLayoutEffect, useRef, useState } from 'react';
import { flushSync } from 'react-dom';
import { ArrowLeft, ArrowRight, Check, CircleAlert, Download, FolderOpen, Gamepad2, Layers, LoaderCircle, Lock, Minus, MousePointer2, MousePointer2Off, RefreshCw, SlidersHorizontal } from 'lucide-react';
import appLogo from './assets/xingamemate-icon.png';
import { callHost } from './host';
import type { GameEntry, Preferences, SteamStatus } from './host';
import { monogramInitial, monogramTone } from './ambientColor';
import { ShortcutList } from './ShortcutSettings';

const STEPS = [
  { id: 1, title: '开始' },
  { id: 2, title: '导入游戏' },
  { id: 3, title: '伴侣手感' },
  { id: 4, title: '窗口习惯' },
] as const;

type StepId = 1 | 2 | 3 | 4;

function CandidateArtwork({ game }: { game: GameEntry }) {
  const [failed, setFailed] = useState(false);
  if (game.cover && !failed) {
    return <img src={game.cover} alt="" loading="lazy" decoding="async" onError={() => setFailed(true)} />;
  }
  return <span className={'cover-fallback tone-' + monogramTone(game.name)}>
    <span className="cover-monogram" aria-hidden="true">{monogramInitial(game.name)}</span>
    <span className="cover-fallback-name">{game.name}</span>
  </span>;
}

export function Onboarding({
  trayAvailable,
  closeAction,
  onImported,
  onSaveCloseAction,
  onFinish,
}: {
  trayAvailable: boolean;
  closeAction: Preferences['closeAction'];
  onImported: (entries: GameEntry[]) => void;
  onSaveCloseAction: (action: Preferences['closeAction']) => Promise<void>;
  onFinish: () => void;
}) {
  const [step, setStep] = useState<StepId>(1);
  const [direction, setDirection] = useState<'forward' | 'backward'>('forward');
  const [candidates, setCandidates] = useState<GameEntry[]>([]);
  const [selected, setSelected] = useState<string[]>([]);
  const [scanning, setScanning] = useState(false);
  const [scannedOnce, setScannedOnce] = useState(false);
  const [scanError, setScanError] = useState('');
  const [scanIssues, setScanIssues] = useState<string[]>([]);
  const [importing, setImporting] = useState(false);
  const [pickingManual, setPickingManual] = useState(false);

  // Step 3 interactive companion sandbox
  const [sandboxOpen, setSandboxOpen] = useState(false);
  const [sandboxPassive, setSandboxPassive] = useState(false);
  const [sandboxOpacity, setSandboxOpacity] = useState(92);

  // Step 4 close preference
  const [chosenClose, setChosenClose] = useState<Preferences['closeAction']>(
    closeAction === 'ask' && trayAvailable ? 'hide' : closeAction,
  );
  const [savingClose, setSavingClose] = useState(false);

  const progressRef = useRef<HTMLElement>(null);

  // Keep sliding active underline synced with active step pill via GPU transform
  useLayoutEffect(() => {
    const nav = progressRef.current;
    if (!nav) return;
    const sync = () => {
      const active = nav.querySelector<HTMLButtonElement>('.onboarding-step-pill.active');
      if (!active) return;
      const navRect = nav.getBoundingClientRect();
      const btnRect = active.getBoundingClientRect();
      nav.style.setProperty('--step-x', (btnRect.left - navRect.left) + 'px');
      nav.style.setProperty('--step-width', btnRect.width + 'px');
    };
    sync();
    const observer = new ResizeObserver(sync);
    observer.observe(nav);
    return () => observer.disconnect();
  }, [step]);

  function navigateStep(target: StepId) {
    if (target === step || importing || savingClose) return;
    const nextDir = target > step ? 'forward' : 'backward';
    document.documentElement.dataset.onboardingDir = nextDir;
    const apply = () => {
      setDirection(nextDir);
      setStep(target);
    };
    if (typeof document.startViewTransition === 'function') {
      const transition = document.startViewTransition(() => flushSync(apply));
      void transition.finished.finally(() => {
        delete document.documentElement.dataset.onboardingDir;
      });
    } else {
      apply();
    }
  }

  async function scanSteam() {
    if (scanning || importing) return;
    setScanning(true);
    setScanError('');
    setScanIssues([]);
    try {
      const list = await callHost<GameEntry[]>('library.scanSteam');
      const status = await callHost<SteamStatus>('library.steamStatus');
      setCandidates(list);
      setScanIssues(status.issues);
      setSelected(list.filter(item => !item.imported).map(item => item.id));
    } catch (reason) {
      setScanError(reason instanceof Error ? reason.message : 'Steam 游戏扫描未能完成，请重试。');
    } finally {
      setScanning(false);
      setScannedOnce(true);
    }
  }

  useEffect(() => {
    if (step === 2 && !scannedOnce) void scanSteam();
  }, [step, scannedOnce]);

  async function pickSteamFolder() {
    if (scanning || importing) return;
    setPickingManual(true);
    setScanError('');
    try {
      const entries = await callHost<GameEntry[] | null>('library.pickSteam');
      if (entries) {
        setCandidates(entries);
        setSelected(entries.filter(item => !item.imported).map(item => item.id));
        const status = await callHost<SteamStatus>('library.steamStatus');
        setScanIssues(status.issues);
      }
    } catch (reason) {
      setScanError(reason instanceof Error ? reason.message : '未能读取所选 Steam 库目录。');
    } finally {
      setPickingManual(false);
    }
  }

  async function addManualGame() {
    if (scanning || importing || pickingManual) return;
    setPickingManual(true);
    setScanError('');
    try {
      const picked = await callHost<GameEntry | null>('library.pickManual');
      if (picked && !picked.imported) {
        const updated = await callHost<GameEntry[]>('library.import', { ids: [picked.id], name: picked.name });
        onImported(updated);
      }
    } catch (reason) {
      setScanError(reason instanceof Error ? reason.message : '未能添加所选程序，请重试。');
    } finally {
      setPickingManual(false);
    }
  }

  async function importAndContinue() {
    if (selected.length === 0) {
      navigateStep(3);
      return;
    }
    setImporting(true);
    setScanError('');
    try {
      const entries = await callHost<GameEntry[]>('library.import', { ids: selected });
      onImported(entries);
      navigateStep(3);
    } catch (reason) {
      setScanError(reason instanceof Error ? reason.message : '导入未能完成，请重试。');
    } finally {
      setImporting(false);
    }
  }

  async function completeOnboarding() {
    setSavingClose(true);
    try {
      await onSaveCloseAction(chosenClose);
    } finally {
      setSavingClose(false);
      onFinish();
    }
  }

  const available = candidates.filter(item => !item.imported);
  const allPicked = available.length > 0 && selected.length === available.length;

  return <section className={'onboarding-shell step-' + step} data-dir={direction} aria-label="首次使用引导">
    <div className="onboarding-aura" aria-hidden="true" />
    <nav ref={progressRef} className="onboarding-progress" aria-label="引导步骤">
      {STEPS.map((item, index) => <div key={item.id} className="onboarding-step-node">
        {index > 0 && <span className={'onboarding-step-line' + (step > index ? ' filled' : '')} aria-hidden="true" />}
        <button type="button" data-step={item.id} className={'onboarding-step-pill' + (step === item.id ? ' active' : step > item.id ? ' done' : '')}
          disabled={importing || savingClose} onClick={() => navigateStep(item.id)}>
          <span className="onboarding-step-badge">{step > item.id ? <Check size={11} strokeWidth={2.5} /> : item.id}</span>
          <span>{item.title}</span>
        </button>
      </div>)}
    </nav>

    <div className={'onboarding-stage' + (step === 2 ? ' is-full' : '')} key={step} data-dir={direction}>
      {step === 1 && <div className="onboarding-inner onboarding-welcome">
        <div className="onboarding-logo-wrap ob-stagger-1">
          <img src={appLogo} width={78} height={78} alt="" />
        </div>
        <h1 className="ob-stagger-1">欢迎使用 Xin GameMate</h1>
        <p className="onboarding-lead ob-stagger-2">专注无打扰的游戏伴侣——游玩时随时唤出待办、备忘录与攻略，不切屏、不中断节奏。</p>
        <div className="onboarding-points ob-stagger-2">
          <div className="onboarding-point ob-row-1">
            <Gamepad2 size={18} />
            <div><strong>本机游戏库统一管理</strong><span>自动发现 Steam 游戏或手动添加任意程序，每款游戏资料彼此独立。</span></div>
          </div>
          <div className="onboarding-point ob-row-2">
            <Layers size={18} />
            <div><strong>游戏内悬浮伴侣</strong><span>快捷键即时唤出，切入陪伴模式后点击自动穿透回游戏。</span></div>
          </div>
          <div className="onboarding-point ob-row-3">
            <Lock size={18} />
            <div><strong>本地存储，隐私可控</strong><span>游戏待办、备忘录与攻略会话全部保留在你自己的电脑中。</span></div>
          </div>
        </div>
        <div className="onboarding-actions ob-stagger-3">
          <button type="button" className="secondary-button" onClick={onFinish}>跳过，直接进入游戏库</button>
          <button type="button" className="primary-button" onClick={() => navigateStep(2)}>开始快速配置<ArrowRight size={15} /></button>
        </div>
      </div>}

      {step === 2 && <div className="onboarding-inner onboarding-import">
        <div className="onboarding-step-head ob-stagger-1">
          <div>
            <h2>导入你的首批游戏</h2>
            <p>勾选本机已安装的 Steam 游戏，或手动添加其他本机游戏程序。</p>
          </div>
          <div className="onboarding-head-meta">
            {available.length > 0 && <span className="selection-count">已选 {selected.length} / {available.length} 款</span>}
            {available.length > 0 && <button type="button" className="text-button" disabled={scanning || importing}
              onClick={() => setSelected(allPicked ? [] : available.map(item => item.id))}>
              {allPicked ? '取消全选' : '全选未导入'}
            </button>}
          </div>
        </div>

        {scanError && <p className="dialog-error" role="alert"><CircleAlert size={15} />{scanError}</p>}
        {!scanning && scanIssues.length > 0 && <details className="scan-issues">
          <summary><CircleAlert size={14} />部分游戏库目录未能读取 · {scanIssues.length} 项</summary>
          <ul>{scanIssues.map((issue, index) => <li key={index}>{issue}</li>)}</ul>
        </details>}

        <div className="onboarding-import-body ob-stagger-2">
          {scanning ? <div className="dialog-empty" role="status"><LoaderCircle size={24} className="spin" /><p>正在扫描本机 Steam 游戏库…</p></div> :
            candidates.length === 0 ? <div className="dialog-empty">
              <Download size={28} strokeWidth={1.4} />
              <p>未在本机检测到 Steam 游戏，可手动选择 Steam 库目录或直接添加游戏程序。</p>
            </div> : <div className="candidate-list games-grid onboarding-candidate-grid" role="group" aria-label="可导入的 Steam 游戏">
              {candidates.map(game => {
                const checked = game.imported || selected.includes(game.id);
                return <button key={game.id} type="button" className="candidate-card" aria-label={game.name} aria-pressed={checked} disabled={importing || game.imported}
                  onClick={() => setSelected(prev => prev.includes(game.id) ? prev.filter(id => id !== game.id) : [...prev, game.id])}>
                  <span className="game-cover"><CandidateArtwork game={game} /></span>
                  <span className="candidate-title">{game.name}</span>
                  <span className="game-source">{game.imported ? '已在游戏库' : 'Steam'}</span>
                  <span className="selection-mark" aria-hidden="true"><Check size={13} /></span>
                </button>;
              })}
            </div>}
        </div>

        <div className="onboarding-actions ob-stagger-3">
          <div className="scan-actions">
            <button type="button" className="secondary-button" disabled={scanning || importing} onClick={() => navigateStep(1)}><ArrowLeft size={14} />上一步</button>
            <button type="button" className="secondary-button" disabled={scanning || importing} onClick={() => { void scanSteam(); }}><RefreshCw size={14} />重新扫描</button>
            <button type="button" className="secondary-button" disabled={scanning || importing || pickingManual} onClick={() => { void pickSteamFolder(); }}><FolderOpen size={14} />选择 Steam 目录</button>
            <button type="button" className="secondary-button" disabled={scanning || importing || pickingManual} onClick={() => { void addManualGame(); }}><FolderOpen size={14} />手动添加程序</button>
          </div>
          <button type="button" className="primary-button" disabled={scanning || importing} onClick={() => { void importAndContinue(); }}>
            {importing ? <LoaderCircle size={15} className="spin" /> : null}
            {selected.length > 0 ? `导入 ${selected.length} 款并继续` : '跳过此步'}
            <ArrowRight size={15} />
          </button>
        </div>
      </div>}

      {step === 3 && <div className="onboarding-inner onboarding-sandbox">
        <div className="onboarding-step-head ob-stagger-1">
          <div>
            <h2>提前熟悉游戏内伴侣手感</h2>
            <p>在下方模拟游戏画面中试一次展开、调节透明度与切换陪伴模式，也可按习惯修改快捷键。</p>
          </div>
        </div>

        <div className="playground-stage ob-stagger-2">
          <div className="playground-guide">
            {!sandboxOpen ? '第 1 步：点击中央 44 DIP 悬浮入口展开伴侣' : !sandboxPassive ? '第 2 步：拖动底栏透明度，或点右上角图标切换「陪伴模式」' : '陪伴模式下鼠标点击会直接穿透到游戏，再按快捷键即可恢复操作'}
          </div>
          {!sandboxOpen ? <button type="button" className="floating-entry playground-orb" aria-label="试着展开模拟伴侣" onClick={() => setSandboxOpen(true)}>
            <img src={appLogo} width={28} height={28} alt="" />
          </button> : <div className={'playground-hud' + (sandboxPassive ? ' is-passive' : '')} style={{ opacity: sandboxOpacity / 100 }}>
            {!sandboxPassive && <div className="playground-hud-top">
              <div className="playground-hud-tabs">
                <strong style={{ color: '#74c5ff' }}>记录</strong>
                <span>搜索</span>
                <span>AI</span>
              </div>
              <div style={{ display: 'flex', gap: '4px' }}>
                <button type="button" className="icon-button" style={{ width: 26, height: 26, color: '#eef3fb' }} title="切换陪伴模式" onClick={() => setSandboxPassive(true)}><MousePointer2 size={14} /></button>
                <button type="button" className="icon-button" style={{ width: 26, height: 26, color: '#8b99b0' }} title="收起为悬浮入口" onClick={() => { setSandboxOpen(false); setSandboxPassive(false); }}><Minus size={14} /></button>
              </div>
            </div>}
            <div className="playground-hud-body">
              {sandboxPassive ? <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', gap: '12px' }}>
                <span>陪伴模式已开启：攻略或视频保持可见，操作权完全交回游戏。</span>
                <button type="button" className="secondary-button" style={{ minHeight: 28, padding: '3px 12px', fontSize: 11.5, color: '#74c5ff', borderColor: 'rgba(116,197,255,0.35)' }} onClick={() => setSandboxPassive(false)}><MousePointer2Off size={13} />返回操作</button>
              </div> : <div>待办示例：击败隐藏首领后返回营地整理装备 · 伴侣支持自由拖动与边缘缩放。</div>}
            </div>
            {!sandboxPassive && <div className="playground-hud-foot">
              <div style={{ display: 'flex', alignItems: 'center', gap: '8px', flex: '0 0 230px' }}>
                <SlidersHorizontal size={13} style={{ flexShrink: 0 }} />
                <span style={{ whiteSpace: 'nowrap' }}>透明度</span>
                <input type="range" min={30} max={100} step={5} value={sandboxOpacity} onChange={event => setSandboxOpacity(Number(event.target.value))} style={{ flex: 1, minWidth: 72 }} />
                <span style={{ whiteSpace: 'nowrap', width: 34, textAlign: 'right' }}>{sandboxOpacity}%</span>
              </div>
              <span style={{ whiteSpace: 'nowrap' }}>支持 30%–100%</span>
            </div>}
          </div>}
        </div>

        <div className="playground-shortcuts ob-stagger-3">
          <ShortcutList disabled={false} />
        </div>

        <div className="onboarding-actions ob-stagger-3">
          <button type="button" className="secondary-button" onClick={() => navigateStep(2)}><ArrowLeft size={14} />上一步</button>
          <button type="button" className="primary-button" onClick={() => navigateStep(4)}>下一步<ArrowRight size={15} /></button>
        </div>
      </div>}

      {step === 4 && <div className="onboarding-inner onboarding-close-step">
        <div className="onboarding-step-head ob-stagger-1">
          <div>
            <h2>关闭主界面时的行为</h2>
            <p>后续随时可以在设置中调整。</p>
          </div>
        </div>

        <div className="onboarding-radio-list ob-stagger-2" role="radiogroup" aria-label="关闭主界面时的行为">
          <button type="button" role="radio" aria-checked={chosenClose === 'hide'} disabled={!trayAvailable} className="onboarding-radio-item ob-row-1" onClick={() => setChosenClose('hide')}>
            <div>
              <strong>隐藏到系统托盘{trayAvailable && <span className="rec-tag">推荐</span>}</strong>
              <p>{trayAvailable ? '关闭主窗口后在后台安静待命，进入游戏即可随时唤出伴侣。' : '当前环境系统托盘暂不可用。'}</p>
            </div>
            {chosenClose === 'hide' && <Check size={17} />}
          </button>
          <button type="button" role="radio" aria-checked={chosenClose === 'ask'} className="onboarding-radio-item ob-row-2" onClick={() => setChosenClose('ask')}>
            <div>
              <strong>每次关闭时询问</strong>
              <p>点击关闭按钮时由你临时选择隐藏到托盘或彻底退出。</p>
            </div>
            {chosenClose === 'ask' && <Check size={17} />}
          </button>
          <button type="button" role="radio" aria-checked={chosenClose === 'quit'} className="onboarding-radio-item ob-row-3" onClick={() => setChosenClose('quit')}>
            <div>
              <strong>直接彻底退出</strong>
              <p>关闭主界面时一并退出游戏内伴侣后台进程。</p>
            </div>
            {chosenClose === 'quit' && <Check size={17} />}
          </button>
        </div>

        <div className="onboarding-actions ob-stagger-3">
          <button type="button" className="secondary-button" disabled={savingClose} onClick={() => navigateStep(3)}><ArrowLeft size={14} />上一步</button>
          <button type="button" className="primary-button" disabled={savingClose} onClick={() => { void completeOnboarding(); }}>
            {savingClose && <LoaderCircle size={15} className="spin" />}
            完成并进入游戏库
          </button>
        </div>
      </div>}
    </div>
  </section>;
}
