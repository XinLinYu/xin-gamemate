import { useCallback, useEffect, useLayoutEffect, useRef, useState } from 'react';

export function useFeedback() {
  const [feedback, setFeedback] = useState<{ id: number; message: string } | null>(null);
  const show = useCallback((message: string) => setFeedback(previous => message ? { id: (previous?.id ?? 0) + 1, message } : null), []);
  return [feedback, show] as const;
}

export function Toast({ message, tone = 'success', onDismiss, action, dismissLabel = '关闭提示' }: { message: string; tone?: 'success' | 'error'; onDismiss: () => void; action?: { label: string; run: () => void }; dismissLabel?: string }) {
  const ref = useRef<HTMLElement>(null);
  const progress = useRef<HTMLDivElement>(null);
  const countdown = useRef<Animation | null>(null);
  const motion = useRef<Animation | null>(null);
  const hovered = useRef(false);
  const closing = useRef(false);
  const previousFocus = useRef<HTMLElement | null>(null);
  const dismiss = useRef(onDismiss);
  dismiss.current = onDismiss;
  const updatePause = () => {
    const paused = hovered.current || !!ref.current?.contains(document.activeElement);
    if (paused) countdown.current?.pause(); else countdown.current?.play();
    if (ref.current) ref.current.dataset.paused = String(paused);
  };
  const close = () => {
    if (closing.current || !ref.current) return;
    closing.current = true;
    countdown.current?.pause();
    const from = getComputedStyle(ref.current).transform;
    motion.current?.cancel();
    ref.current.dataset.closing = 'true';
    motion.current = ref.current.animate([{ transform: from }, { transform: 'translateX(calc(100% + 48px))' }], { duration: 240, easing: 'cubic-bezier(.64, 0, .78, 0)', fill: 'both' });
    motion.current.onfinish = () => dismiss.current();
  };
  useLayoutEffect(() => {
    const element = ref.current!;
    return () => {
      if (element.contains(document.activeElement)) {
        if (previousFocus.current?.isConnected) previousFocus.current.focus();
        else document.querySelector<HTMLButtonElement>('button[title="游戏库"]')?.focus();
      }
    };
  }, []);
  useEffect(() => {
    const element = ref.current!;
    previousFocus.current = document.activeElement instanceof HTMLElement ? document.activeElement : null;
    element.showPopover();
    motion.current = element.animate([{ transform: 'translateX(calc(100% + 48px))' }, { transform: 'translateX(0)' }], { duration: 360, easing: 'cubic-bezier(.22, 1, .36, 1)', fill: 'both' });
    motion.current.onfinish = () => {
      countdown.current = progress.current!.animate([{ transform: 'scaleX(1)' }, { transform: 'scaleX(0)' }], { duration: tone === 'error' ? 10000 : action ? 7000 : 3000, easing: 'linear', fill: 'both' });
      countdown.current.onfinish = close;
      updatePause();
    };
    return () => {
      countdown.current?.cancel(); motion.current?.cancel();
      if (element.matches(':popover-open')) element.hidePopover();
    };
  }, []);
  return <aside ref={ref} popover="manual" className={'toast toast-' + tone} role={tone === 'error' ? 'alert' : 'status'} aria-atomic="true" onPointerEnter={() => { hovered.current = true; updatePause(); }} onPointerLeave={() => { hovered.current = false; updatePause(); }} onFocusCapture={updatePause} onBlurCapture={() => queueMicrotask(updatePause)}>
    <p>{message}</p><div className="toast-actions">{action && <button onClick={action.run}>{action.label}</button>}<button aria-label={dismissLabel} onClick={close}>关闭</button></div><div className="toast-countdown" aria-hidden="true"><div ref={progress} /></div>
  </aside>;
}
