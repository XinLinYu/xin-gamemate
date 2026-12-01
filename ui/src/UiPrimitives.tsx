import { useCallback, useEffect, useId, useImperativeHandle, useLayoutEffect, useRef, useState } from 'react';
import type { ReactNode, Ref } from 'react';
import { CircleAlert, CircleCheck, CircleHelp, X } from 'lucide-react';
import type { GameEntry } from './host';
import { monogramInitial, monogramTone } from './ambientColor';

export const PROVIDER_LABELS: Record<string, string> = {
  deepseek: 'DeepSeek',
  glm: '智谱 GLM',
  qwen: '通义千问',
  doubao: '豆包 / 火山方舟',
};

export function providerLabel(provider: string): string {
  return PROVIDER_LABELS[provider] ?? (provider || '模型');
}

export interface ModalHandle {
  close: () => void;
}

export function Modal({
  ref: handle,
  title,
  children,
  busy,
  className = '',
  fallbackFocusSelector,
  onClose,
}: {
  ref?: Ref<ModalHandle>;
  title: string;
  children: ReactNode;
  busy?: boolean;
  className?: string;
  fallbackFocusSelector?: string;
  onClose: () => void;
}) {
  const ref = useRef<HTMLDialogElement>(null);
  const titleId = useId();
  const [closing, setClosing] = useState(false);
  const timer = useRef<number | undefined>(undefined);
  const opener = useRef<HTMLElement | null>(null);

  const close = useCallback(() => {
    if (timer.current !== undefined) return;
    setClosing(true);
    timer.current = window.setTimeout(() => {
      ref.current?.close();
      if (opener.current?.isConnected) {
        opener.current.focus();
        onClose();
        return;
      }
      if (fallbackFocusSelector) document.querySelector<HTMLElement>(fallbackFocusSelector)?.focus();
      onClose();
    }, 150);
  }, [fallbackFocusSelector, onClose]);

  useImperativeHandle(handle, () => ({ close }), [close]);

  useLayoutEffect(() => {
    const dialog = ref.current;
    if (!dialog) return;
    opener.current = document.activeElement instanceof HTMLElement ? document.activeElement : null;
    dialog.showModal();
    return () => {
      window.clearTimeout(timer.current);
      dialog.close();
    };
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

export function CompatibilityBadge({ status, size = 11 }: { status: GameEntry['compatibility']; size?: number }) {
  const Icon = status === 'unsupported' ? CircleAlert : status === 'verified' ? CircleCheck : CircleHelp;
  const label = status === 'unsupported' ? '不支持' : status === 'verified' ? '已验证可用' : '待验证';
  return <span className={'compatibility-badge ' + status}>
    <Icon size={size} aria-hidden="true" />
    {label}
  </span>;
}

export function GameArtwork({ game, showFallbackName = true }: { game: GameEntry; showFallbackName?: boolean }) {
  const [failedCover, setFailedCover] = useState(false);
  useEffect(() => setFailedCover(false), [game.cover]);
  const tone = monogramTone(game.name);
  if (game.cover && !failedCover) {
    return <img src={game.cover} alt="" loading="lazy" decoding="async" onError={() => setFailedCover(true)} />;
  }
  return <span className={'cover-fallback tone-' + tone}>
    <span className="cover-monogram" aria-hidden="true">{monogramInitial(game.name)}</span>
    {showFallbackName && <span className="cover-fallback-name">{game.name}</span>}
  </span>;
}

export function ImageLightbox({
  image,
  mainWindow = false,
  onClose,
}: {
  image: { url: string; width: number; height: number };
  mainWindow?: boolean;
  onClose: () => void;
}) {
  useEffect(() => {
    const onKeyDown = (event: KeyboardEvent) => {
      if (event.key === 'Escape') onClose();
    };
    window.addEventListener('keydown', onKeyDown);
    return () => window.removeEventListener('keydown', onKeyDown);
  }, [onClose]);

  return <div
    className={'ai-lightbox-modal' + (mainWindow ? ' is-main-window' : '')}
    role="dialog"
    aria-modal="true"
    aria-label="查看大图"
    onClick={onClose}
  >
    <div className="ai-lightbox-card" onClick={event => event.stopPropagation()}>
      <header className="ai-lightbox-head">
        <span>{image.width} × {image.height}</span>
        <button type="button" className="icon-button" aria-label="关闭大图" onClick={onClose}>
          <X size={14} />
        </button>
      </header>
      <div className="ai-lightbox-body">
        <img src={image.url} alt="游戏截图大图" />
      </div>
    </div>
  </div>;
}
