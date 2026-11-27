import { useEffect, useRef, useState } from 'react';
import { ArrowLeft, Check, ChevronDown, CircleAlert, CircleCheck, CircleHelp, Copy, FolderOpen, LoaderCircle, NotebookPen, Pencil, Pin, PinOff, Play, Sparkles, Trash2 } from 'lucide-react';
import { callHost } from './host';
import type { GameDetails, GameEntry, OverlayStatus, PlaySession } from './host';
import { GameRecords } from './GameRecords';
import { TheaterAiHistory } from './TheaterAiHistory';
import { monogramInitial, monogramTone } from './ambientColor';
import type { GameAction } from './GameMenu';

export type LaunchState = { status: 'requested' | 'failed'; message: string };

const sourceName = (source: GameEntry['source']) => source === 'steam' ? 'Steam' : '手动添加';
const errorText = (reason: unknown) => reason instanceof Error ? reason.message : '操作未能完成，请重试。';

const overlayStages: Record<string, string> = {
  presentation_entry: '等待画面入口',
  presentation_queue: '等待渲染队列',
  first_frame: '等待首帧',
  render: '画面绘制',
  open_process: '进程访问权限',
  process_identity: '进程识别',
  architecture: '程序架构检查',
  component_file: '组件文件',
  component_export: '组件入口',
  load_component: '组件加载',
  load_parameter: '加载参数',
  worker_parameter: '画面通道参数',
  start_worker: '启动通道',
  install_hooks: '图形与输入接入',
  frame_channel: '画面通道',
  module_identity: '组件版本',
  prepare: '准备接入',
};

function CompatibilityBadge({ status }: { status: GameEntry['compatibility'] }) {
  const Icon = status === 'unsupported' ? CircleAlert : status === 'verified' ? CircleCheck : CircleHelp;
  return <span className={'compatibility-badge ' + status}>
    <Icon size={12} aria-hidden="true" />
    {status === 'unsupported' ? '不支持' : status === 'verified' ? '已验证可用' : '待验证'}
  </span>;
}

export function TheaterView({
  game,
  opening,
  launch,
  runtime,
  runtimeError,
  overlay,
  onBack,
  onOpen,
  onAction,
}: {
  game: GameEntry;
  opening: boolean;
  launch?: LaunchState;
  runtime?: PlaySession;
  runtimeError: string;
  overlay: OverlayStatus | null;
  onBack: () => void;
  onOpen: () => void;
  onAction: (action: GameAction) => void;
}) {
  const [details, setDetails] = useState<GameDetails | null>(null);
  const [error, setError] = useState('');
  const [attempt, setAttempt] = useState(0);
  const [failedCover, setFailedCover] = useState(false);
  const [copied, setCopied] = useState(false);
  const [rightTab, setRightTab] = useState<'records' | 'ai'>('records');
  const copyTimer = useRef<number | undefined>(undefined);
  const connection = overlay?.entryId === game.id ? overlay : null;

  useEffect(() => {
    setRightTab('records');
  }, [game.id]);

  useEffect(() => {
    setFailedCover(false);
  }, [game.cover]);

  useEffect(() => {
    let current = true;
    setError('');
    setDetails(null);
    void callHost<GameDetails>('library.get', { id: game.id })
      .then(value => { if (current) setDetails(value); })
      .catch(reason => { if (current) setError(errorText(reason)); });
    return () => { current = false; };
  }, [game.id, attempt]);

  useEffect(() => () => { window.clearTimeout(copyTimer.current); }, []);

  useEffect(() => {
    const onKey = (event: KeyboardEvent) => {
      if (event.key !== 'Escape') return;
      if (document.querySelector('dialog[open], .cmd-backdrop')) return;
      const target = event.target as HTMLElement | null;
      if (target && ['INPUT', 'TEXTAREA', 'SELECT'].includes(target.tagName)) return;
      event.preventDefault();
      onBack();
    };
    window.addEventListener('keydown', onKey);
    return () => window.removeEventListener('keydown', onKey);
  }, [onBack]);

  async function copyLaunchEntry(text: string) {
    try {
      await navigator.clipboard.writeText(text);
    } catch {
      // Fallback selection copy inside embedded Chromium.
      const area = document.createElement('textarea');
      area.value = text;
      area.style.position = 'fixed';
      area.style.opacity = '0';
      document.body.appendChild(area);
      area.select();
      try { document.execCommand('copy'); } catch { /* ignore */ }
      document.body.removeChild(area);
    }
    setCopied(true);
    window.clearTimeout(copyTimer.current);
    copyTimer.current = window.setTimeout(() => setCopied(false), 1600);
  }

  const launchLabel = opening ? '正在发送' : launch?.status === 'requested' ? '已发出' : launch?.status === 'failed' ? '发送失败' : '未发送';
  const runtimeLabel = runtime?.status === 'running' ? '运行中' : runtime?.status === 'exited' ? '已退出' : '未运行';

  return <section className="theater-view game-details-modal" aria-label="游戏详情">
    <header className="theater-hero">
      <div className="theater-nav-row">
        <button type="button" className="theater-back" onClick={onBack}><ArrowLeft size={15} />返回游戏库</button>
        <div className="theater-toolbar-actions">
          <button type="button" className="secondary-button" disabled={opening} onClick={() => onAction('pin')}>
            {game.pinned ? <PinOff size={14} /> : <Pin size={14} />}
            {game.pinned ? '取消置顶' : '置顶'}
          </button>
          <button type="button" className="secondary-button" disabled={opening} onClick={() => onAction('directory')}>
            <FolderOpen size={14} />打开目录
          </button>
          <button type="button" className="secondary-button" disabled={opening} onClick={() => onAction('rename')}>
            <Pencil size={14} />重命名
          </button>
        </div>
      </div>

      <div className="theater-identity">
        <div className="theater-identity-left">
          <div className="theater-cover">
            {game.cover && !failedCover ? <img src={game.cover} alt="" onError={() => setFailedCover(true)} /> :
              <span className={'cover-fallback tone-' + monogramTone(game.name)}>
                <span className="cover-monogram" aria-hidden="true">{monogramInitial(game.name)}</span>
              </span>}
          </div>
          <div className="theater-title-block">
            <div className="theater-meta-line">
              <span className="game-source">{sourceName(game.source)}</span>
              <span>·</span>
              <CompatibilityBadge status={details?.compatibility ?? game.compatibility} />
              {runtime?.status === 'running' && <><span>·</span><span className="running-badge"><span className="live-dot" />运行中</span></>}
            </div>
            <h1>{game.name}</h1>
          </div>
        </div>
        <button type="button" className="primary-button" disabled={opening || !details} onClick={onOpen}>
          {opening ? <LoaderCircle size={16} className="spin" /> : <Play size={16} />}
          {opening ? '正在打开' : '打开游戏'}
        </button>
      </div>
    </header>

    <div className="theater-columns">
      <div className="theater-left">
        <div>
          <h2 className="flat-section-label">启动与运行状态</h2>
          {!details ? (error ? <div className="details-load-error">
            <p className="dialog-error" role="alert"><CircleAlert size={16} />{error}</p>
            <button type="button" className="secondary-button" onClick={() => setAttempt(value => value + 1)}>重新加载详情</button>
          </div> : <div className="dialog-empty" role="status" aria-busy="true"><LoaderCircle size={20} className="spin" /><p>正在加载详情…</p></div>) : <section className="launch-status" aria-label="游戏启动状态" aria-live="polite">
            <dl className="flat-facts">
              <div className="flat-fact-row"><dt>游戏来源</dt><dd>{sourceName(details.source)}</dd></div>
              <div className="flat-fact-row">
                <dt>启动入口</dt>
                <dd className="launch-entry-row">
                  <span className="launch-entry">{details.launchEntry}</span>
                  <button type="button" className={'copy-inline-btn' + (copied ? ' copied' : '')} onClick={() => { void copyLaunchEntry(details.launchEntry); }}>
                    {copied ? <><Check size={11} /> 已复制</> : <><Copy size={11} /> 复制</>}
                  </button>
                </dd>
              </div>
              <div className="flat-fact-row"><dt>启动请求</dt><dd className={launch?.status === 'failed' ? 'launch-failed' : ''}>{launchLabel}</dd></div>
              <div className="flat-fact-row"><dt>实际运行</dt><dd>{runtimeLabel}</dd></div>
            </dl>
            {(runtimeError || launch?.message || (launch?.status === 'requested' && runtime?.status !== 'running')) && <p className="theater-note">
              {runtimeError || launch?.message || '若通过 Steam 或启动器运行，进入游戏画面后将自动识别。'}
            </p>}
          </section>}
        </div>

        {connection && <section aria-label="伴侣接入状态">
          <h2 className="flat-section-label">游戏内伴侣</h2>
          <dl className="flat-facts">
            <div className="flat-fact-row">
              <dt>接入状态</dt>
              <dd>{connection.phase === 'attached' ? '已显示' : connection.phase === 'attaching' ? '正在连接' : connection.phase === 'waiting' ? '等待游戏画面' : connection.phase === 'failed' ? '暂未显示' : '未接入'}</dd>
            </div>
            {connection.api > 0 && <div className="flat-fact-row"><dt>图形接口</dt><dd>{connection.api === 100 ? 'Vulkan' : 'DirectX ' + connection.api}</dd></div>}
          </dl>
          {(connection.phase === 'failed' || connection.phase === 'waiting') && <>
            <p className={connection.phase === 'failed' ? 'dialog-error' : 'theater-note'} style={{ marginTop: 10 }} role={connection.phase === 'failed' ? 'alert' : 'status'}>
              {connection.phase === 'failed' && <CircleAlert size={15} />}
              {connection.phase === 'waiting' ? '尚未检测到游戏画面，进入主界面后会自动出现；也可切回游戏按 ' + connection.toggleShortcut + ' 重试。' : (connection.error || '游戏内伴侣暂未显示，切回游戏按 ' + connection.toggleShortcut + ' 重试。')}
            </p>
            <details className="tech-diagnostics">
              <summary><ChevronDown size={13} />技术诊断信息</summary>
              <div className="tech-diagnostics-body">
                阶段：{overlayStages[connection.failureStage] ?? connection.failureStage}<br />
                代码：0x{(connection.failureCode >>> 0).toString(16).toUpperCase()}<br />
                画面帧数：{connection.presentCalls}
              </div>
            </details>
          </>}
        </section>}

        {overlay?.vulkanError && <p className="dialog-error" role="alert"><CircleAlert size={15} />{overlay.vulkanError}</p>}

        {details && <section className={'compatibility-details ' + details.compatibility} aria-label="伴侣兼容状态">
          <h2 className="flat-section-label">兼容状态</h2>
          <CompatibilityBadge status={details.compatibility} />
          <p>{details.compatibilityReason}</p>
          <small>{details.compatibilityConditions}</small>
        </section>}

        <div className="theater-danger-bar">
          <button type="button" className="text-button details-remove" disabled={opening} onClick={() => onAction('remove')}>
            <Trash2 size={14} />移除游戏
          </button>
        </div>
      </div>

      <div className="theater-right">
        <div className="theater-right-tabs" role="tablist" aria-label="右侧工作区视图">
          <button
            type="button"
            role="tab"
            aria-selected={rightTab === 'records'}
            className={rightTab === 'records' ? 'active' : ''}
            onClick={() => setRightTab('records')}
          >
            <NotebookPen size={14} />记录
          </button>
          <button
            type="button"
            role="tab"
            aria-selected={rightTab === 'ai'}
            className={rightTab === 'ai' ? 'active' : ''}
            onClick={() => setRightTab('ai')}
          >
            <Sparkles size={14} />AI 历史
          </button>
        </div>
        {rightTab === 'records' ? <GameRecords key={game.id} gameId={game.id} /> : <TheaterAiHistory key={game.id} gameId={game.id} />}
      </div>
    </div>
  </section>;
}
