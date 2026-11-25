import { useId, useLayoutEffect, useRef, useState } from 'react';
import { FolderOpen, MoreHorizontal, Pencil, Pin, PinOff, Trash2 } from 'lucide-react';
import type { GameEntry } from './host';

export type GameAction = 'pin' | 'directory' | 'rename' | 'remove';

export function GameMenu({ game, disabled, onAction }: { game: GameEntry; disabled: boolean; onAction: (action: GameAction) => void }) {
  const id = useId();
  const menu = useRef<HTMLDivElement>(null);
  const trigger = useRef<HTMLButtonElement>(null);
  const [open, setOpen] = useState(false);

  const close = () => {
    menu.current?.hidePopover();
    trigger.current?.focus({ preventScroll: true });
  };

  useLayoutEffect(() => {
    if (!open || !menu.current || !trigger.current) return;
    const rect = trigger.current.getBoundingClientRect();
    const element = menu.current;
    element.style.left = Math.max(8, Math.min(rect.right - element.offsetWidth, innerWidth - element.offsetWidth - 8)) + 'px';
    element.style.top = Math.max(8, Math.min(rect.bottom + 6, innerHeight - element.offsetHeight - 8)) + 'px';
    element.querySelector('button')?.focus();
    const dismiss = (event: Event) => { if (!element.contains(event.target as Node)) element.hidePopover(); };
    window.addEventListener('resize', close);
    window.addEventListener('scroll', dismiss, true);
    return () => {
      window.removeEventListener('resize', close);
      window.removeEventListener('scroll', dismiss, true);
    };
  }, [open]);

  const choose = (action: GameAction) => {
    close();
    onAction(action);
  };

  return <>
    <button ref={trigger} type="button" className="icon-button game-more" aria-label={'更多操作：' + game.name} title="更多操作" disabled={disabled} popoverTarget={id} aria-haspopup="menu" aria-expanded={open} aria-controls={id}
      onClick={event => event.stopPropagation()}>
      <MoreHorizontal size={17} />
    </button>
    <div id={id} ref={menu} popover="auto" role="menu" aria-label={game.name + '的操作'} className="game-menu"
      onToggle={event => setOpen(event.newState === 'open')}
      onKeyDown={event => {
        const items = [...event.currentTarget.querySelectorAll('button')];
        const index = items.indexOf(document.activeElement as HTMLButtonElement);
        if (event.key === 'Escape') {
          event.preventDefault();
          event.stopPropagation();
          close();
        } else if (['ArrowDown', 'ArrowUp', 'Home', 'End'].includes(event.key)) {
          event.preventDefault();
          items[event.key === 'Home' ? 0 : event.key === 'End' ? items.length - 1 : (index + (event.key === 'ArrowDown' ? 1 : -1) + items.length) % items.length]?.focus();
        }
      }}>
      <button type="button" role="menuitem" data-action="pin" onClick={() => choose('pin')}>{game.pinned ? <PinOff size={15} /> : <Pin size={15} />}{game.pinned ? '取消置顶' : '置顶'}</button>
      <button type="button" role="menuitem" data-action="directory" onClick={() => choose('directory')}><FolderOpen size={15} />打开游戏目录</button>
      <button type="button" role="menuitem" data-action="rename" onClick={() => choose('rename')}><Pencil size={15} />重命名</button>
      <button type="button" role="menuitem" data-action="remove" className="menu-remove" onClick={() => choose('remove')}><Trash2 size={15} />移除游戏</button>
    </div>
  </>;
}
