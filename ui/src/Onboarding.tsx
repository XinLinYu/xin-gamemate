import { useEffect, useLayoutEffect, useRef, useState } from 'react';
import { flushSync } from 'react-dom';
import { ArrowLeft, ArrowRight, Check, CircleAlert, Download, Eye, EyeOff, FolderOpen, LoaderCircle, Minus, RefreshCw, SlidersHorizontal, Sparkles } from 'lucide-react';
import appLogo from './assets/xingamemate-icon.png';
import { callHost } from './host';
import type { GameEntry, Preferences, SteamStatus } from './host';
import { ShortcutList } from './ShortcutSettings';
import { GameArtwork } from './UiPrimitives';

const STEPS = [
  { id: 1, title: '开始' },
  { id: 2, title: '导入游戏' },
  { id: 3, title: '游戏内伴侣' },
  { id: 4, title: '关闭习惯' },
] as const;

type StepId = 1 | 2 | 3 | 4;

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

  const [sandboxOpen, setSandboxOpen] = useState(false);
  const [sandboxPassive, setSandboxPassive] = useState(false);
  const [sandboxOpacity, setSandboxOpacity] = useState(92);
  const [demoDone, setDemoDone] = useState(false);

  const [chosenClose, setChosenClose] = useState<Preferences['closeAction']>(
    closeAction === 'ask' && trayAvailable ? 'hide' : closeAction,
  );
  const [savingClose, setSavingClose] = useState(false);

  const progressRef = useRef<HTMLElement>(null);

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
    if (typeof document.startViewTransition !== 'function') {
      apply();
      return;
    }
    const transition = document.startViewTransition(() => flushSync(apply));
    void transition.finished.finally(() => {
      delete document.documentElement.dataset.onboardingDir;
    });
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
          <span className="onboarding-step-dot" aria-hidden="true">{step > item.id ? <Check size={10} strokeWidth={2.75} /> : null}</span>
          <span>{item.title}</span>
        </button>
      </div>)}
    </nav>

    <div className={'onboarding-stage' + (step === 2 ? ' is-full' : '')} key={step} data-dir={direction}>
      {step === 1 && <div className="onboarding-inner onboarding-welcome">
        <div className="onboarding-logo-wrap ob-stagger-1">
          <img src={appLogo} width={76} height={76} alt="" />
        </div>
        <h1 className="ob-stagger-1">Xin GameMate</h1>
        <p className="onboarding-lead ob-stagger-2">游戏内随时可唤出的攻略、记录与 AI 伴侣。</p>
        <div className="onboarding-actions ob-stagger-3">
          <button type="button" className="secondary-button" onClick={onFinish}>跳过</button>
          <button type="button" className="primary-button" onClick={() => navigateStep(2)}>导入游戏<ArrowRight size={15} /></button>
        </div>
      </div>}

      {step === 2 && <div className="onboarding-inner onboarding-import">
        <div className="onboarding-step-head ob-stagger-1">
          <div>
            <h2>导入你的游戏</h2>
          </div>
          <div className="onboarding-head-meta">
            {available.length > 0 && <span className="selection-count">已选 {selected.length} / {available.length}</span>}
            {available.length > 0 && <button type="button" className="text-button" disabled={scanning || importing}
              onClick={() => setSelected(allPicked ? [] : available.map(item => item.id))}>
              {allPicked ? '取消全选' : '全选'}
            </button>}
          </div>
        </div>

        {scanError && <p className="dialog-error" role="alert"><CircleAlert size={15} />{scanError}</p>}
        {!scanning && scanIssues.length > 0 && <details className="scan-issues">
          <summary><CircleAlert size={14} />部分游戏库目录未能读取 · {scanIssues.length} 项</summary>
          <ul>{scanIssues.map((issue, index) => <li key={index}>{issue}</li>)}</ul>
        </details>}

        <div className="onboarding-import-body ob-stagger-2">
          {scanning ? <div className="dialog-empty" role="status"><LoaderCircle size={24} className="spin" /><p>正在扫描 Steam 安装库…</p></div> :
            candidates.length === 0 ? <div className="dialog-empty">
              <Download size={28} strokeWidth={1.4} />
              <p>未检测到本机 Steam 游戏，可手动选择目录或游戏程序。</p>
            </div> : <div className="candidate-list games-grid onboarding-candidate-grid" role="group" aria-label="可导入的 Steam 游戏">
              {candidates.map(game => {
                const checked = game.imported || selected.includes(game.id);
                return <button key={game.id} type="button" className="candidate-card" aria-label={game.name} aria-pressed={checked} disabled={importing || game.imported}
                  onClick={() => setSelected(prev => prev.includes(game.id) ? prev.filter(id => id !== game.id) : [...prev, game.id])}>
                  <span className="game-cover"><GameArtwork game={game} /></span>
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
            <h2>游戏内伴侣</h2>
          </div>
        </div>

        <div className={'playground-stage ob-stagger-2' + (sandboxOpen ? ' is-open' : '')}>
          <div className="playground-guide">
            {!sandboxOpen ? '点击右侧悬浮入口展开伴侣' : !sandboxPassive ? '试着调节透明度或进入陪伴模式' : '陪伴模式：画面保持可见，鼠标穿透游戏'}
          </div>
          {!sandboxOpen ? <button type="button" className="floating-entry playground-orb" aria-label="展开模拟伴侣" onClick={() => setSandboxOpen(true)}>
            <img src={appLogo} width={28} height={28} alt="" />
          </button> : <div className={'playground-hud' + (sandboxPassive ? ' is-passive' : '')} style={{ opacity: sandboxOpacity / 100 }}>
            {sandboxPassive ? <div className="playground-hud-passive-bar">
              <button type="button" className="playground-passive-pill" onClick={() => setSandboxPassive(false)}>
                <EyeOff size={11} />陪伴中 · 点击恢复操作
              </button>
            </div> : <div className="playground-hud-top">
              <div className="playground-hud-tabs">
                <strong className="playground-hud-tab-active">记录</strong>
                <span>搜索</span>
                <span>AI</span>
              </div>
              <div className="playground-hud-actions">
                <button type="button" className="icon-button playground-hud-btn" title="进入陪伴模式" onClick={() => setSandboxPassive(true)}><Eye size={13} /></button>
                <button type="button" className="icon-button playground-hud-btn" title="收起为悬浮入口" onClick={() => { setSandboxOpen(false); setSandboxPassive(false); }}><Minus size={13} /></button>
              </div>
            </div>}
            <div className="playground-hud-body">
              <div className="playground-demo-card">
                <button type="button" className={'playground-demo-todo' + (demoDone ? ' is-done' : '')} disabled={sandboxPassive} onClick={() => setDemoDone(v => !v)}>
                  <span className="playground-demo-box">{demoDone && <Check size={10} strokeWidth={2.8} />}</span>
                  <span>第三回隐藏支线：翠笠武师</span>
                </button>
                <div className="playground-demo-tip">
                  <Sparkles size={12} />
                  <span>二阶段落雷可用聚形散气绕后规避</span>
                </div>
              </div>
            </div>
            {!sandboxPassive && <div className="playground-hud-foot">
              <div className="playground-hud-opacity">
                <SlidersHorizontal size={12} className="playground-hud-slider-icon" />
                <input type="range" min={30} max={100} step={5} value={sandboxOpacity} aria-label="模拟伴侣透明度" onChange={event => setSandboxOpacity(Number(event.target.value))} />
                <span className="mono">{sandboxOpacity}%</span>
              </div>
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
            <h2>关闭主界面时</h2>
          </div>
        </div>

        <div className="onboarding-radio-list ob-stagger-2" role="radiogroup" aria-label="关闭主界面时的行为">
          <button type="button" role="radio" aria-checked={chosenClose === 'hide'} disabled={!trayAvailable} className="onboarding-radio-item ob-row-1" onClick={() => setChosenClose('hide')}>
            <div>
              <strong>隐藏到系统托盘</strong>
              <p>{trayAvailable ? '后台待命，进入游戏随时唤出伴侣。' : '当前环境系统托盘暂不可用。'}</p>
            </div>
            {chosenClose === 'hide' && <Check size={17} />}
          </button>
          <button type="button" role="radio" aria-checked={chosenClose === 'ask'} className="onboarding-radio-item ob-row-2" onClick={() => setChosenClose('ask')}>
            <div>
              <strong>每次询问</strong>
              <p>关闭窗口时临时选择隐藏或退出。</p>
            </div>
            {chosenClose === 'ask' && <Check size={17} />}
          </button>
          <button type="button" role="radio" aria-checked={chosenClose === 'quit'} className="onboarding-radio-item ob-row-3" onClick={() => setChosenClose('quit')}>
            <div>
              <strong>彻底退出</strong>
              <p>关闭主界面并退出游戏内伴侣。</p>
            </div>
            {chosenClose === 'quit' && <Check size={17} />}
          </button>
        </div>

        <div className="onboarding-actions ob-stagger-3">
          <button type="button" className="secondary-button" disabled={savingClose} onClick={() => navigateStep(3)}><ArrowLeft size={14} />上一步</button>
          <button type="button" className="primary-button" disabled={savingClose} onClick={() => { void completeOnboarding(); }}>
            {savingClose && <LoaderCircle size={15} className="spin" />}
            进入游戏库
          </button>
        </div>
      </div>}
    </div>
  </section>;
}
