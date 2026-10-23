import { useEffect, useId, useState } from 'react';
import type { KeyboardEvent } from 'react';
import { callHost } from './host';
import type { ShortcutPreferences } from './host';
import { Toast, useFeedback } from './Toast';

function shortcutFromEvent(event: KeyboardEvent<HTMLInputElement>) {
  const key = /^Key[A-Z]$/.test(event.code) ? event.code.slice(3) : /^Digit[0-9]$/.test(event.code) ? event.code.slice(5) : event.code;
  if (!/^(?:[A-Z0-9]|F(?:[1-9]|1[0-9]|2[0-4])|Space|Enter|Tab|Home|End|PageUp|PageDown|ArrowUp|ArrowDown|ArrowLeft|ArrowRight)$/.test(key)) return '';
  const modifiers = [event.ctrlKey && 'Ctrl', event.altKey && 'Alt', event.shiftKey && 'Shift', event.metaKey && 'Win'].filter(Boolean);
  return modifiers.length ? [...modifiers, key].join('+') : '';
}

function ShortcutRow({ label, value, available, error, disabled, save }: { label: string; value: string; available: boolean; error: string; disabled: boolean; save: (value: string) => Promise<boolean> }) {
  const id = useId();
  const [draft, setDraft] = useState<string | null>(null);
  const [listening, setListening] = useState(false);
  const [saving, setSaving] = useState(false);
  return <div className="setting-row shortcut-row">
    <div><label htmlFor={id}>{label}</label><p id={id + '-help'}>{listening ? '按下新组合，Tab 移到保存，Esc 取消。' : draft && draft !== value ? '当前生效：' + value : available ? '点击后按下快捷键组合。' : error || '当前组合未生效，请更换或重试。'}</p></div>
    <div className="shortcut-editor">
      <input id={id} aria-describedby={id + '-help'} aria-invalid={!available || undefined} readOnly value={draft ?? value} disabled={disabled || saving} onFocus={() => setListening(true)} onBlur={() => setListening(false)} onKeyDown={event => {
        if (event.key === 'Tab' && !event.ctrlKey && !event.altKey && !event.metaKey) return;
        event.preventDefault();
        if (event.key === 'Escape') { setDraft(null); event.currentTarget.blur(); return; }
        const next = shortcutFromEvent(event); if (next && !event.repeat) setDraft(next);
      }} />
      <button className="secondary-button" disabled={disabled || saving || (draft === null && available)} onClick={() => {
        setSaving(true);
        void save(draft ?? value).then(success => { if (success) setDraft(null); }).finally(() => setSaving(false));
      }}>{saving ? '保存中' : available ? '保存' : '重试'}</button>
    </div>
  </div>;
}

export function ShortcutSettings({ disabled }: { disabled: boolean }) {
  const [settings, setSettings] = useState<ShortcutPreferences | null>(null);
  const [error, setError] = useFeedback();
  useEffect(() => {
    if (disabled) return;
    let current = true;
    void callHost<ShortcutPreferences>('settings.get').then(value => { if (current) setSettings(value); }).catch(reason => { if (current) setError(reason instanceof Error ? reason.message : '快捷键设置无法加载。'); });
    return () => { current = false; };
  }, [disabled]);
  async function save(key: 'toggleShortcut' | 'modeShortcut', value: string) {
    setError('');
    try { await callHost('settings.set', { key, value }); setSettings(await callHost<ShortcutPreferences>('settings.get')); return true; }
    catch (reason) { setError(reason instanceof Error ? reason.message : '快捷键未能保存。'); return false; }
  }
  return <section className="settings-group"><h2>快捷键</h2>
    {error && <Toast key={error.id} tone="error" message={error.message} onDismiss={() => setError('')} />}
    <ShortcutRow label="唤出／收起伴侣" value={settings?.toggleShortcut ?? 'Ctrl+Alt+Space'} available={settings?.toggleAvailable ?? false} error={settings?.toggleError ?? ''} disabled={disabled || !settings} save={value => save('toggleShortcut', value)} />
    <ShortcutRow label="操作／陪伴模式" value={settings?.modeShortcut ?? 'Ctrl+Alt+M'} available={settings?.modeAvailable ?? false} error={settings?.modeError ?? ''} disabled={disabled || !settings} save={value => save('modeShortcut', value)} />
  </section>;
}
