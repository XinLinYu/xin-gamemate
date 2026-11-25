import { Fragment, useEffect, useId, useState } from 'react';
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

export function KeycapCombo({ value }: { value: string }) {
  const keys = value.split('+').filter(Boolean);
  return <span className="keycap-visual" aria-hidden="true">
    {keys.map((key, index) => <Fragment key={key + '-' + index}>
      {index > 0 && <span className="keycap-plus">+</span>}
      <span className="keycap">{key}</span>
    </Fragment>)}
  </span>;
}

function ShortcutRow({ label, value, loaded, available, error, disabled, save }: { label: string; value: string; loaded: boolean; available: boolean; error: string; disabled: boolean; save: (value: string) => Promise<boolean> }) {
  const id = useId();
  const [draft, setDraft] = useState<string | null>(null);
  const [listening, setListening] = useState(false);
  const [saving, setSaving] = useState(false);
  const display = draft ?? value;
  const dirty = draft !== null && draft !== value;
  const invalid = loaded && !available;
  return <div className="setting-row shortcut-row">
    <div>
      <label htmlFor={id}>
        {label}
        {loaded && available && !dirty && <span className="setting-status-ok">已生效</span>}
        {invalid && <span className="setting-status-err">未生效</span>}
      </label>
      <p id={id + '-help'}>
        {listening ? '按下新组合键，按 Esc 取消' : dirty ? '当前生效：' + value : invalid ? (error || '快捷键可能被其他软件占用，请更换或重试') : '点击右侧键帽录入新组合'}
      </p>
    </div>
    <div className="shortcut-editor">
      <div className={'keycap-field' + (listening ? ' is-listening' : '') + (invalid ? ' is-invalid' : '')}>
        <input id={id} aria-describedby={id + '-help'} aria-invalid={invalid || undefined} readOnly value={display} disabled={disabled || saving}
          onFocus={() => setListening(true)} onBlur={() => setListening(false)}
          onKeyDown={event => {
            if (event.key === 'Tab' && !event.ctrlKey && !event.altKey && !event.metaKey) return;
            event.preventDefault();
            if (event.key === 'Escape') { setDraft(null); event.currentTarget.blur(); return; }
            const next = shortcutFromEvent(event);
            if (next && !event.repeat) setDraft(next);
          }} />
        {listening && !dirty ? <span className="keycap-listening-hint" aria-hidden="true">请按下新组合键…</span> : <KeycapCombo value={display} />}
      </div>
      <button type="button" className="secondary-button" disabled={disabled || saving || (draft === null && !invalid)} onClick={() => {
        setSaving(true);
        void save(draft ?? value).then(success => { if (success) setDraft(null); }).finally(() => setSaving(false));
      }}>{saving ? '保存中' : !invalid ? '保存' : '重试'}</button>
    </div>
  </div>;
}

export function ShortcutList({ disabled }: { disabled: boolean }) {
  const [settings, setSettings] = useState<ShortcutPreferences | null>(null);
  const [error, setError] = useFeedback();
  useEffect(() => {
    if (disabled) return;
    let current = true;
    void callHost<ShortcutPreferences>('settings.get').then(value => { if (current) setSettings(value); }).catch(reason => { if (current) setError(reason instanceof Error ? reason.message : '快捷键信息暂时无法读取，请稍后重试。'); });
    return () => { current = false; };
  }, [disabled, setError]);

  async function save(key: 'toggleShortcut' | 'modeShortcut', value: string) {
    setError('');
    try {
      await callHost('settings.set', { key, value });
      setSettings(await callHost<ShortcutPreferences>('settings.get'));
      return true;
    } catch (reason) {
      setError(reason instanceof Error ? reason.message : '快捷键未能保存，请重试。');
      return false;
    }
  }

  return <>
    {error && <Toast key={error.id} tone="error" message={error.message} onDismiss={() => setError('')} />}
    <div className="settings-list">
      <ShortcutRow label="唤出／收起伴侣" value={settings?.toggleShortcut ?? 'Ctrl+Alt+Space'} loaded={!!settings} available={settings?.toggleAvailable ?? true} error={settings?.toggleError ?? ''} disabled={disabled || !settings} save={value => save('toggleShortcut', value)} />
      <ShortcutRow label="操作／陪伴模式" value={settings?.modeShortcut ?? 'Ctrl+Alt+M'} loaded={!!settings} available={settings?.modeAvailable ?? true} error={settings?.modeError ?? ''} disabled={disabled || !settings} save={value => save('modeShortcut', value)} />
    </div>
  </>;
}

export function ShortcutSettings({ disabled }: { disabled: boolean }) {
  return <section className="settings-group">
    <h2>全局快捷键</h2>
    <ShortcutList disabled={disabled} />
  </section>;
}
