import { useCallback, useEffect, useId, useLayoutEffect, useMemo, useRef, useState } from 'react';
import {
  Check, CircleAlert, CircleCheck, CircleHelp, Eye, EyeOff, KeyRound, LoaderCircle,
  Pencil, Plus, RefreshCw, ShieldCheck, SlidersHorizontal, Star, Trash2, TriangleAlert, X,
} from 'lucide-react';
import { callHost } from './host';
import type { ModelConfig, ModelProviderId, ModelsListResponse, ModelSaveResponse, ModelTestResponse, ProviderSpec } from './host';
import { Toast, useFeedback } from './Toast';

const errorText = (reason: unknown) => reason instanceof Error ? reason.message : '操作未能完成，请重试。';

function formatTokens(count: number): string {
  if (count >= 1000000) return (count / 1000000).toFixed(count % 1000000 === 0 ? 0 : 1) + 'M';
  if (count >= 1000 && count % 1000 === 0) return (count / 1000) + 'K';
  if (count >= 1024 && count % 1024 === 0) return (count / 1024) + 'K';
  if (count >= 1000) return (count / 1000).toFixed(1) + 'K';
  return String(count);
}

function formatVerifiedAt(iso: string): string {
  if (!iso) return '';
  const parsed = new Date(iso);
  if (Number.isNaN(parsed.getTime())) return '';
  return parsed.toLocaleString('zh-CN', { month: '2-digit', day: '2-digit', hour: '2-digit', minute: '2-digit', hour12: false });
}

function VerifyBadge({ status }: { status: ModelConfig['verifyStatus'] }) {
  if (status === 'verified') {
    return <span className="model-verify-badge verified"><CircleCheck size={12} aria-hidden="true" />已验证可用</span>;
  }
  if (status === 'no_web_search') {
    return <span className="model-verify-badge no-web-search"><TriangleAlert size={12} aria-hidden="true" />不支持联网</span>;
  }
  if (status === 'failed') {
    return <span className="model-verify-badge failed"><CircleAlert size={12} aria-hidden="true" />验证失败</span>;
  }
  return <span className="model-verify-badge unverified"><CircleHelp size={12} aria-hidden="true" />未验证</span>;
}

interface EditorState {
  id: string;
  name: string;
  nameTouched: boolean;
  provider: ModelProviderId;
  model: string;
  baseUrl: string;
  contextWindow: string;
  outputReserve: string;
  secret: string;
  showSecret: boolean;
  setDefault: boolean;
  original?: ModelConfig;
}

function createEditorState(providers: ProviderSpec[], providerId: ModelProviderId, existing?: ModelConfig, defaultChecked = false): EditorState {
  const spec = providers.find(item => item.id === providerId) ?? providers[0];
  if (existing) {
    return {
      id: existing.id,
      name: existing.name,
      nameTouched: true,
      provider: existing.provider,
      model: existing.model,
      baseUrl: existing.baseUrl,
      contextWindow: String(existing.contextWindow),
      outputReserve: String(existing.outputReserve),
      secret: '',
      showSecret: false,
      setDefault: existing.isDefault,
      original: existing,
    };
  }
  const preset = spec?.recommendedModels[0];
  return {
    id: '',
    name: preset ? `${spec.id.toUpperCase()} · ${preset.id}` : (spec?.label ?? ''),
    nameTouched: false,
    provider: spec?.id ?? providerId,
    model: preset?.id ?? '',
    baseUrl: spec?.defaultBaseUrl ?? '',
    contextWindow: String(preset?.contextWindow ?? 128000),
    outputReserve: String(preset?.outputReserve ?? 4096),
    secret: '',
    showSecret: false,
    setDefault: defaultChecked,
  };
}

function LocalDialog({
  title,
  busy,
  className = '',
  onClose,
  children,
}: {
  title: string;
  busy?: boolean;
  className?: string;
  onClose: () => void;
  children: React.ReactNode;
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
      if (opener.current?.isConnected) opener.current.focus();
      onClose();
    }, 150);
  }, [onClose]);

  useLayoutEffect(() => {
    const dialog = ref.current!;
    opener.current = document.activeElement instanceof HTMLElement ? document.activeElement : null;
    dialog.showModal();
    return () => { window.clearTimeout(timer.current); dialog.close(); };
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

export function ModelConfigs({
  ready,
  onError,
  onNotice,
}: {
  ready: boolean;
  onError: (message: string) => void;
  onNotice: (message: string) => void;
}) {
  const [providers, setProviders] = useState<ProviderSpec[]>([]);
  const [items, setItems] = useState<ModelConfig[]>([]);
  const [defaultId, setDefaultId] = useState('');
  const [loading, setLoading] = useState(true);
  const [loadFailed, setLoadFailed] = useState(false);
  const [editor, setEditor] = useState<EditorState | null>(null);
  const [saving, setSaving] = useState(false);
  const [removing, setRemoving] = useState<ModelConfig | null>(null);
  const [deleting, setDeleting] = useState(false);
  const [testingId, setTestingId] = useState('');
  const [defaultBusyId, setDefaultBusyId] = useState('');
  const [dialogError, setDialogError] = useFeedback();

  const load = useCallback(async () => {
    setLoading(true);
    setLoadFailed(false);
    try {
      const [catalog, list] = await Promise.all([
        callHost<ProviderSpec[]>('models.providers'),
        callHost<ModelsListResponse>('models.list'),
      ]);
      setProviders(catalog);
      setItems(list.items);
      setDefaultId(list.defaultId);
    } catch (reason) {
      setLoadFailed(true);
      onError(errorText(reason));
    } finally {
      setLoading(false);
    }
  }, [onError]);

  useEffect(() => {
    if (!ready) return;
    void load();
    const refresh = () => {
      void callHost<ModelsListResponse>('models.list')
        .then(list => { setItems(list.items); setDefaultId(list.defaultId); })
        .catch(() => {});
    };
    window.addEventListener('gamemate-models-changed', refresh);
    return () => window.removeEventListener('gamemate-models-changed', refresh);
  }, [ready, load]);

  const providerMap = useMemo(() => new Map(providers.map(spec => [spec.id, spec])), [providers]);

  function openCreate(providerId: ModelProviderId = 'deepseek') {
    if (!providers.length) return;
    setDialogError('');
    setEditor(createEditorState(providers, providerId, undefined, items.length === 0));
  }

  function openEdit(config: ModelConfig) {
    if (!providers.length) return;
    setDialogError('');
    setEditor(createEditorState(providers, config.provider, config));
  }

  function changeProvider(nextProvider: ModelProviderId) {
    setEditor(previous => {
      if (!previous || previous.provider === nextProvider) return previous;
      const spec = providerMap.get(nextProvider);
      if (!spec) return previous;
      const preset = spec.recommendedModels[0];
      return {
        ...previous,
        provider: nextProvider,
        baseUrl: spec.defaultBaseUrl,
        model: previous.original ? previous.model : (preset?.id ?? ''),
        contextWindow: previous.original ? previous.contextWindow : String(preset?.contextWindow ?? 128000),
        outputReserve: previous.original ? previous.outputReserve : String(preset?.outputReserve ?? 4096),
        name: previous.nameTouched ? previous.name : (preset ? `${spec.id.toUpperCase()} · ${preset.id}` : spec.label),
      };
    });
  }

  function applyPreset(preset: ProviderSpec['recommendedModels'][number]) {
    setEditor(previous => {
      if (!previous) return previous;
      return {
        ...previous,
        model: preset.id,
        contextWindow: String(preset.contextWindow),
        outputReserve: String(preset.outputReserve),
        name: previous.nameTouched ? previous.name : `${previous.provider.toUpperCase()} · ${preset.id}`,
      };
    });
  }

  const activeSpec = editor ? providerMap.get(editor.provider) : undefined;
  const editorIsCustomBaseUrl = useMemo(() => {
    if (!editor || !activeSpec) return false;
    const trimmed = editor.baseUrl.trim().replace(/\/+$/, '').toLowerCase();
    if (!trimmed) return false;
    return !activeSpec.regions.some(region => region.baseUrl.replace(/\/+$/, '').toLowerCase() === trimmed);
  }, [editor, activeSpec]);

  const editorWillResetVerification = useMemo(() => {
    if (!editor?.original || editor.original.verifyStatus === 'unverified') return false;
    const orig = editor.original;
    return editor.provider !== orig.provider ||
      editor.model.trim() !== orig.model ||
      editor.baseUrl.trim().replace(/\/+$/, '') !== orig.baseUrl ||
      editor.secret.trim().length > 0;
  }, [editor]);

  async function saveEditor(event: React.FormEvent) {
    event.preventDefault();
    if (!editor || saving) return;
    const name = editor.name.trim();
    const model = editor.model.trim();
    const baseUrl = editor.baseUrl.trim();
    const contextWindow = Number(editor.contextWindow);
    const outputReserve = Number(editor.outputReserve);
    const secret = editor.secret.trim();
    if (!name) { setDialogError('请填写配置名称。'); return; }
    if (!model) { setDialogError('请填写模型标识或接入点 ID。'); return; }
    if (!baseUrl) { setDialogError('请填写服务地址。'); return; }
    if (!Number.isInteger(contextWindow) || contextWindow < 4096 || contextWindow > 4000000) {
      setDialogError('上下文上限需填写 4,096 至 4,000,000 之间的整数。'); return;
    }
    if (!Number.isInteger(outputReserve) || outputReserve < 256 || outputReserve >= contextWindow || outputReserve > 262144) {
      setDialogError('输出预留需在 256 至 262,144 之间，且小于上下文上限。'); return;
    }
    if (!editor.id && !secret) {
      setDialogError('新建配置时请填写 API 密钥。'); return;
    }

    setSaving(true);
    setDialogError('');
    try {
      const payload: Record<string, unknown> = {
        name,
        provider: editor.provider,
        model,
        baseUrl,
        contextWindow,
        outputReserve,
      };
      if (editor.id) payload.id = editor.id;
      if (secret) payload.secret = secret;
      if (!editor.id && editor.setDefault) payload.setDefault = true;

      const result = await callHost<ModelSaveResponse>('models.save', payload);
      setItems(result.items);
      setDefaultId(result.defaultId);
      setEditor(null);
      onNotice(editor.id ? '模型配置已更新' : '模型配置已保存');
    } catch (reason) {
      setDialogError(errorText(reason));
    } finally {
      setSaving(false);
    }
  }

  async function toggleDefault(config: ModelConfig) {
    if (defaultBusyId) return;
    setDefaultBusyId(config.id);
    onError('');
    try {
      const nextId = config.isDefault ? '' : config.id;
      const result = await callHost<ModelsListResponse>('models.setDefault', { id: nextId });
      setItems(result.items);
      setDefaultId(result.defaultId);
      onNotice(nextId ? `已将「${config.name}」设为默认模型` : '已取消默认模型');
    } catch (reason) {
      onError(errorText(reason));
    } finally {
      setDefaultBusyId('');
    }
  }

  async function testConfig(config: ModelConfig) {
    if (testingId) return;
    setTestingId(config.id);
    onError('');
    try {
      const result = await callHost<ModelTestResponse>('models.test', { id: config.id });
      const list = await callHost<ModelsListResponse>('models.list');
      setItems(list.items);
      setDefaultId(list.defaultId);
      if (result.stale) {
        onNotice('配置在测试期间已被修改或移除，本次测试结果未覆盖最新配置。');
      } else if (result.status === 'verified') {
        onNotice(`「${config.name}」验证通过：${result.message}`);
      } else {
        onError(`「${config.name}」${result.status === 'no_web_search' ? '不支持联网' : '验证失败'}：${result.message}`);
      }
    } catch (reason) {
      onError(errorText(reason));
    } finally {
      setTestingId('');
    }
  }

  async function confirmRemove() {
    if (!removing || deleting) return;
    setDeleting(true);
    setDialogError('');
    try {
      const wasDefault = removing.isDefault;
      const removedName = removing.name;
      const result = await callHost<ModelsListResponse>('models.remove', { id: removing.id });
      setItems(result.items);
      setDefaultId(result.defaultId);
      setRemoving(null);
      onNotice(wasDefault ? `已删除「${removedName}」，全局默认模型已清空` : `已删除「${removedName}」`);
    } catch (reason) {
      setDialogError(errorText(reason));
    } finally {
      setDeleting(false);
    }
  }

  return <div className="models-page">
    <header className="models-header">
      <div className="models-heading">
        <h1>模型配置</h1>
        <p className="models-subtitle">
          {items.length > 0 ? `已保存 ${items.length} 条配置 · ` : ''}
          密钥通过本机 Windows DPAPI 加密保护，不进入外部网页或日志
        </p>
      </div>
      <button type="button" className="primary-button" disabled={!ready || loading || !providers.length} onClick={() => openCreate()}>
        <Plus size={15} />添加模型配置
      </button>
    </header>

    {items.length > 0 && !defaultId && <div className="models-banner" role="status">
      <CircleHelp size={15} aria-hidden="true" />
      <span>当前未指定全局默认模型；请为常用配置点击「设为默认」，以免提问前需手动挑选。删除默认配置不会自动切换到其他付费模型。</span>
    </div>}

    {loading ? <div className="dialog-empty" role="status"><LoaderCircle size={20} className="spin" /><p>正在加载模型配置…</p></div> :
      loadFailed ? <section className="empty-state">
        <div className="empty-icon"><CircleAlert size={26} strokeWidth={1.5} /></div>
        <h2>模型配置暂时无法加载</h2>
        <p>请检查应用数据状态后点击重试。</p>
        <button type="button" className="secondary-button" onClick={() => { void load(); }}>重新加载</button>
      </section> : items.length === 0 ? <section className="empty-state models-empty">
        <div className="empty-icon"><SlidersHorizontal size={26} strokeWidth={1.5} /></div>
        <h2>添加你的大模型 API 配置</h2>
        <p>支持 DeepSeek、GLM、Qwen 与 Doubao 四家官方接口，用于游戏内结合待办、备忘录与实时联网攻略问答。</p>
        <div className="empty-actions">
          <button type="button" className="primary-button" disabled={!providers.length} onClick={() => openCreate('deepseek')}><Plus size={15} />添加配置</button>
        </div>
        {providers.length > 0 && <div className="provider-quick-pills" role="group" aria-label="按服务商快速添加">
          {providers.map(spec => <button key={spec.id} type="button" className="chip-button" onClick={() => openCreate(spec.id)}>
            + {spec.label}
          </button>)}
        </div>}
      </section> : <>
        <section className="models-list" aria-label="已保存的模型配置">
          {items.map(config => {
            const spec = providerMap.get(config.provider);
            const isTesting = testingId === config.id;
            const isDefaultBusy = defaultBusyId === config.id;
            const verifiedTime = formatVerifiedAt(config.verifiedAt);
            return <article key={config.id} className="model-row" data-config-id={config.id} data-verify-status={config.verifyStatus}>
              <div className="model-row-main">
                <div className="model-row-title">
                  <h2>{config.name}</h2>
                  <span className="model-provider-tag">{spec?.label ?? config.provider}</span>
                  {config.isDefault && <span className="model-default-tag"><Star size={11} aria-hidden="true" />默认</span>}
                  {config.customBaseUrl && <span className="model-custom-tag" title="非官方默认地址，请确认兼容对应服务商的对话内联网协议">自定义地址</span>}
                </div>
                <div className="model-row-meta">
                  <span className="mono">{config.model}</span>
                  <span>上下文 {formatTokens(config.contextWindow)} / 输出预留 {formatTokens(config.outputReserve)}</span>
                  <span className="model-url-meta" title={config.baseUrl}>{config.baseUrl}</span>
                  <span className="model-key-meta"><KeyRound size={11} aria-hidden="true" />{config.hasCredential ? '密钥已加密保存' : '缺少密钥'}</span>
                </div>
                <div className="model-row-status">
                  <VerifyBadge status={config.verifyStatus} />
                  <span className="model-status-text">
                    {config.verifyMessage || '尚未测试连接与对话内联网能力，测试将发送一次极简真实联网探测请求（产生微量 API 费用）。'}
                  </span>
                  {verifiedTime && <time className="model-verified-time">{verifiedTime}</time>}
                </div>
              </div>

              <div className="model-row-actions">
                <button type="button" className={'secondary-button model-action-btn' + (config.isDefault ? ' is-default' : '')}
                  disabled={!!testingId || isDefaultBusy}
                  onClick={() => { void toggleDefault(config); }}>
                  {isDefaultBusy ? <LoaderCircle size={13} className="spin" /> : <Star size={13} />}
                  <span>{config.isDefault ? '取消默认' : '设为默认'}</span>
                </button>
                <button type="button" className="secondary-button model-action-btn"
                  title="发送一次极简真实联网探测请求，校验鉴权与对话内联网能力（产生微量 API 费用）"
                  disabled={!!testingId || deleting}
                  aria-busy={isTesting}
                  onClick={() => { void testConfig(config); }}>
                  {isTesting ? <LoaderCircle size={13} className="spin" /> : <RefreshCw size={13} />}
                  <span>{isTesting ? '测试中…' : '测试连接'}</span>
                </button>
                <button type="button" className="icon-button" aria-label={'编辑配置：' + config.name} title="编辑"
                  disabled={isTesting} onClick={() => openEdit(config)}>
                  <Pencil size={15} />
                </button>
                <button type="button" className="icon-button danger-icon" aria-label={'删除配置：' + config.name} title="删除"
                  disabled={isTesting} onClick={() => { setDialogError(''); setRemoving(config); }}>
                  <Trash2 size={15} />
                </button>
              </div>
            </article>;
          })}
        </section>
        <p className="model-cost-note">
          提示：点击「测试连接」将向所选服务商发送一次极简真实联网探测请求，产生微量 API 费用；只有收到真实来源引用才会标记为「已验证可用」。修改服务商、模型、地址或密钥后状态会自动重置为「未验证」。
        </p>
      </>}

    {editor && <LocalDialog
      title={editor.id ? '编辑模型配置' : '添加模型配置'}
      className="model-editor-modal"
      busy={saving}
      onClose={() => setEditor(null)}>
      <form className="model-form" onSubmit={event => { void saveEditor(event); }}>
        {dialogError && <Toast key={dialogError.id} tone="error" message={dialogError.message} onDismiss={() => setDialogError('')} />}

        <div className="form-field">
          <label>模型服务商</label>
          <div className="provider-selector" role="radiogroup" aria-label="模型服务商">
            {providers.map(spec => <button key={spec.id} type="button" role="radio"
              aria-checked={editor.provider === spec.id}
              className={'provider-option' + (editor.provider === spec.id ? ' active' : '')}
              disabled={saving}
              onClick={() => changeProvider(spec.id)}>
              {spec.label}
            </button>)}
          </div>
          {activeSpec && <p className="field-hint">{activeSpec.webSearchNote}</p>}
        </div>

        <div className="form-field">
          <label htmlFor="model-config-name">配置名称</label>
          <input id="model-config-name" value={editor.name} maxLength={120} required disabled={saving}
            placeholder="例如 DeepSeek Flash 或 百炼 Qwen Plus"
            onChange={event => setEditor(prev => prev ? { ...prev, name: event.target.value, nameTouched: true } : prev)} />
        </div>

        <div className="form-field">
          <label htmlFor="model-config-id">模型标识 / 接入点 ID</label>
          {activeSpec && activeSpec.recommendedModels.length > 0 && <div className="preset-chips" aria-label="推荐支持联网的模型">
            {activeSpec.recommendedModels.map(preset => <button key={preset.id} type="button"
              className={'chip-button' + (editor.model.trim() === preset.id ? ' active' : '')}
              title={preset.note}
              disabled={saving}
              onClick={() => applyPreset(preset)}>
              {editor.model.trim() === preset.id && <Check size={11} aria-hidden="true" />}
              {preset.id}
            </button>)}
          </div>}
          <input id="model-config-id" className="mono" value={editor.model} maxLength={200} required disabled={saving}
            placeholder={activeSpec?.modelPlaceholder ?? '输入模型 ID'}
            onChange={event => setEditor(prev => prev ? { ...prev, model: event.target.value } : prev)} />
        </div>

        <div className="form-field">
          <label htmlFor="model-config-url">服务地址（Base URL）</label>
          {activeSpec && activeSpec.regions.length > 1 && <div className="preset-chips" aria-label="官方地域端点">
            {activeSpec.regions.map(region => <button key={region.id} type="button"
              className={'chip-button' + (editor.baseUrl.trim().replace(/\/+$/, '') === region.baseUrl ? ' active' : '')}
              disabled={saving}
              onClick={() => setEditor(prev => prev ? { ...prev, baseUrl: region.baseUrl } : prev)}>
              {region.label}
            </button>)}
          </div>}
          <input id="model-config-url" className="mono" value={editor.baseUrl} maxLength={512} required disabled={saving}
            placeholder={activeSpec?.defaultBaseUrl ?? 'https://...'}
            onChange={event => setEditor(prev => prev ? { ...prev, baseUrl: event.target.value } : prev)} />
          {editorIsCustomBaseUrl ? <p className="field-warn">
            <TriangleAlert size={13} aria-hidden="true" />
            已使用自定义服务地址；请求仍按所选服务商协议发送，若代理或端点不兼容该服务商的对话内联网工具，测试将标为「不支持联网」。
          </p> : activeSpec && <p className="field-hint">{activeSpec.baseUrlHint}</p>}
        </div>

        <div className="form-field">
          <label htmlFor="model-config-secret">API 密钥</label>
          <div className="secret-input-wrap">
            <input id="model-config-secret" type={editor.showSecret ? 'text' : 'password'} autoComplete="off" spellCheck={false}
              value={editor.secret} required={!editor.id} disabled={saving}
              placeholder={editor.id ? '已安全保存，留空保持不变；输入新密钥将覆盖' : '粘贴你的 API Key（DPAPI 加密保存于本机）'}
              onChange={event => setEditor(prev => prev ? { ...prev, secret: event.target.value } : prev)} />
            <button type="button" className="icon-button secret-toggle" aria-label={editor.showSecret ? '隐藏密钥' : '显示密钥'}
              disabled={saving} onClick={() => setEditor(prev => prev ? { ...prev, showSecret: !prev.showSecret } : prev)}>
              {editor.showSecret ? <EyeOff size={15} /> : <Eye size={15} />}
            </button>
          </div>
          {editorWillResetVerification && <p className="field-warn">
            <CircleAlert size={13} aria-hidden="true" />
            已修改服务商、模型、地址或密钥，保存后验证状态将自动重置为「未验证」。
          </p>}
        </div>

        <div className="form-row-two">
          <div className="form-field">
            <label htmlFor="model-context-window">上下文上限（tokens）</label>
            <input id="model-context-window" className="mono" type="number" min={4096} max={4000000} step={1024} required disabled={saving}
              value={editor.contextWindow}
              onChange={event => setEditor(prev => prev ? { ...prev, contextWindow: event.target.value } : prev)} />
          </div>
          <div className="form-field">
            <label htmlFor="model-output-reserve">输出预留（tokens）</label>
            <input id="model-output-reserve" className="mono" type="number" min={256} max={262144} step={256} required disabled={saving}
              value={editor.outputReserve}
              onChange={event => setEditor(prev => prev ? { ...prev, outputReserve: event.target.value } : prev)} />
          </div>
        </div>
        <p className="field-hint">用于提问前本地保守估算上下文预算，确保完整待办与备忘录不会被静默截断。</p>

        {!editor.id && <label className="remember-close">
          <input type="checkbox" checked={editor.setDefault} disabled={saving}
            onChange={event => setEditor(prev => prev ? { ...prev, setDefault: event.target.checked } : prev)} />
          保存后设为全局默认模型
        </label>}

        <div className="modal-footer">
          <button type="button" className="secondary-button" disabled={saving} onClick={() => setEditor(null)}>取消</button>
          <button type="submit" className="primary-button" disabled={saving}>
            {saving ? <LoaderCircle size={15} className="spin" /> : <Check size={15} />}
            {editor.id ? '保存修改' : '保存配置'}
          </button>
        </div>
      </form>
    </LocalDialog>}

    {removing && <LocalDialog
      title="删除模型配置"
      busy={deleting}
      onClose={() => setRemoving(null)}>
      <p className="remove-description">确定删除模型配置「{removing.name}」（{removing.model}）吗？</p>
      <div className="remove-boundaries">
        <div className="remove-boundary cleared">
          <h3><Trash2 size={13} />将会清除</h3>
          <p>此条配置元数据与加密保存的专属 API 密钥{removing.isDefault ? '，并清空全局默认选择（不自动顺延到其他模型）' : ''}。</p>
        </div>
        <div className="remove-boundary preserved">
          <h3><ShieldCheck size={13} />完整保留</h3>
          <p>其他模型配置、所有游戏资料及历史 AI 回答中已记录的模型名称；在途请求按发起快照继续完成。</p>
        </div>
      </div>
      {dialogError && <Toast key={dialogError.id} tone="error" message={dialogError.message} onDismiss={() => setDialogError('')} />}
      <div className="modal-footer">
        <button type="button" className="secondary-button" disabled={deleting} onClick={() => setRemoving(null)}>取消</button>
        <button type="button" className="danger-button" disabled={deleting} onClick={() => { void confirmRemove(); }}>
          {deleting ? <LoaderCircle size={15} className="spin" /> : <Trash2 size={15} />}确认删除
        </button>
      </div>
    </LocalDialog>}
  </div>;
}
