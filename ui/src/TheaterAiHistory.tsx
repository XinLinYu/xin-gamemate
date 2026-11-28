import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import {
  Check,
  ChevronDown,
  CircleAlert,
  Copy,
  Globe,
  History,
  ImageOff,
  LoaderCircle,
  Sparkles,
  Trash2,
  X,
} from 'lucide-react';
import { callHost } from './host';
import type { AiConversation, AiTurn } from './host';
import { SafeMarkdown } from './SafeMarkdown';

const PROVIDER_LABELS: Record<string, string> = {
  deepseek: 'DeepSeek',
  glm: '智谱 GLM',
  qwen: '通义千问',
  doubao: '豆包 / 火山方舟',
};

const errorText = (reason: unknown) => reason instanceof Error ? reason.message : '操作未能完成，请重试。';

function providerLabel(provider: string): string {
  return PROVIDER_LABELS[provider] ?? (provider || '模型');
}

function formatShortTime(iso: string): string {
  if (!iso) return '';
  const date = new Date(iso);
  if (!Number.isNaN(date.getTime())) {
    const pad = (n: number) => String(n).padStart(2, '0');
    return `${pad(date.getMonth() + 1)}/${pad(date.getDate())} ${pad(date.getHours())}:${pad(date.getMinutes())}`;
  }
  const match = /(\d{2})-(\d{2})T(\d{2}):(\d{2})/.exec(iso);
  return match ? `${match[1]}/${match[2]} ${match[3]}:${match[4]}` : '';
}

export function TheaterAiHistory({ gameId }: { gameId: string }) {
  const [conversations, setConversations] = useState<AiConversation[]>([]);
  const [selectedId, setSelectedId] = useState('');
  const [turns, setTurns] = useState<AiTurn[]>([]);
  const [loading, setLoading] = useState(true);
  const [loadingTurns, setLoadingTurns] = useState(false);
  const [error, setError] = useState('');
  const [confirmDelete, setConfirmDelete] = useState(false);
  const [deleting, setDeleting] = useState(false);
  const [copiedUrl, setCopiedUrl] = useState('');
  const [lightbox, setLightbox] = useState<{ url: string; width: number; height: number } | null>(null);

  const selectedIdRef = useRef(selectedId);
  selectedIdRef.current = selectedId;
  const copyTimer = useRef<number | undefined>(undefined);

  useEffect(() => () => { window.clearTimeout(copyTimer.current); }, []);
  useEffect(() => {
    if (!lightbox) return;
    const onKeyDown = (event: KeyboardEvent) => {
      if (event.key === 'Escape') setLightbox(null);
    };
    window.addEventListener('keydown', onKeyDown);
    return () => window.removeEventListener('keydown', onKeyDown);
  }, [lightbox]);

  const loadTurns = useCallback(async (conversationId: string, showSpinner = false) => {
    if (!conversationId) {
      setTurns([]);
      return;
    }
    if (showSpinner) setLoadingTurns(true);
    try {
      const list = await callHost<AiTurn[]>('ai.turns', { gameId, conversationId });
      if (selectedIdRef.current === conversationId) setTurns(list);
    } catch (reason) {
      if (selectedIdRef.current === conversationId) setError(errorText(reason));
    } finally {
      if (showSpinner) setLoadingTurns(false);
    }
  }, [gameId]);

  const loadAll = useCallback(async () => {
    setError('');
    try {
      const list = await callHost<AiConversation[]>('ai.conversations', { gameId });
      setConversations(list);
      const nextId = selectedIdRef.current && list.some(c => c.id === selectedIdRef.current)
        ? selectedIdRef.current
        : (list[0]?.id ?? '');
      setSelectedId(nextId);
      selectedIdRef.current = nextId;
      if (nextId) await loadTurns(nextId);
      else setTurns([]);
    } catch (reason) {
      setError(errorText(reason));
    } finally {
      setLoading(false);
    }
  }, [gameId, loadTurns]);

  useEffect(() => {
    setLoading(true);
    setConfirmDelete(false);
    setConversations([]);
    setSelectedId('');
    selectedIdRef.current = '';
    setTurns([]);
    void loadAll();
  }, [gameId, loadAll]);

  useEffect(() => {
    const onAiChanged = (event: Event) => {
      const detail = (event as CustomEvent<{ gameId: string; conversationId: string }>).detail;
      if (detail?.gameId && detail.gameId !== gameId) return;
      void loadAll();
    };
    window.addEventListener('gamemate-ai-changed', onAiChanged);
    return () => window.removeEventListener('gamemate-ai-changed', onAiChanged);
  }, [gameId, loadAll]);

  const selectedConv = useMemo(
    () => conversations.find(item => item.id === selectedId) ?? null,
    [conversations, selectedId],
  );

  async function copyUrl(url: string) {
    try {
      await navigator.clipboard.writeText(url);
    } catch {
      const area = document.createElement('textarea');
      area.value = url;
      area.style.position = 'fixed';
      area.style.opacity = '0';
      document.body.appendChild(area);
      area.select();
      try { document.execCommand('copy'); } catch { /* ignore */ }
      document.body.removeChild(area);
    }
    setCopiedUrl(url);
    window.clearTimeout(copyTimer.current);
    copyTimer.current = window.setTimeout(() => setCopiedUrl(''), 1800);
  }

  async function handleDelete() {
    if (!selectedConv || deleting) return;
    setDeleting(true);
    setError('');
    try {
      await callHost('ai.deleteConversation', { gameId, conversationId: selectedConv.id });
      setConfirmDelete(false);
      const remaining = conversations.filter(item => item.id !== selectedConv.id);
      setConversations(remaining);
      const nextId = remaining[0]?.id ?? '';
      setSelectedId(nextId);
      selectedIdRef.current = nextId;
      if (nextId) await loadTurns(nextId, true);
      else setTurns([]);
    } catch (reason) {
      setError(errorText(reason));
    } finally {
      setDeleting(false);
    }
  }

  if (loading) {
    return (
      <div className="dialog-empty" role="status" aria-busy="true">
        <LoaderCircle size={20} className="spin" />
        <p>正在加载 AI 对话历史…</p>
      </div>
    );
  }

  return (
    <section className="theater-ai-history" aria-label="AI 历史记录" data-entry-id={gameId}>
      {error && (
        <div className="ai-inline-banner error" role="alert">
          <CircleAlert size={14} />
          <span>{error}</span>
          <button type="button" className="text-button" onClick={() => { void loadAll(); }}>重试</button>
        </div>
      )}

      {conversations.length === 0 ? (
        <div className="theater-ai-empty">
          <Sparkles size={22} />
          <h3>还没有这个游戏的 AI 对话记录</h3>
          <p>进入游戏后在伴侣窗口「AI」页发起提问，完整对话与来源引用会自动同步到这里供随时回看。</p>
        </div>
      ) : (
        <>
          <div className="theater-ai-head">
            <div className="theater-ai-conv-tabs" role="tablist" aria-label="对话分组">
              {conversations.map(conv => (
                <button
                  key={conv.id}
                  type="button"
                  role="tab"
                  aria-selected={conv.id === selectedId}
                  className={'theater-ai-conv-tab' + (conv.id === selectedId ? ' active' : '')}
                  title={conv.title}
                  data-conversation-id={conv.id}
                  onClick={() => {
                    setConfirmDelete(false);
                    setSelectedId(conv.id);
                    selectedIdRef.current = conv.id;
                    void loadTurns(conv.id, true);
                  }}
                >
                  {conv.generating && <LoaderCircle size={11} className="spin" />}
                  <span>{conv.title}</span>
                  <small>{conv.turnCount}</small>
                </button>
              ))}
            </div>

            {selectedConv && !confirmDelete && (
              <button
                type="button"
                className="text-button theater-ai-delete"
                onClick={() => setConfirmDelete(true)}
              >
                <Trash2 size={13} />删除这组对话
              </button>
            )}
          </div>

          {selectedConv && confirmDelete && (
            <div className="theater-ai-delete-confirm" role="alertdialog" aria-label="确认删除对话">
              <p>
                {selectedConv.generating
                  ? `「${selectedConv.title}」正在伴侣窗口生成回答，删除将立即中断本次生成并永久移除记录。`
                  : `确定删除对话「${selectedConv.title}」吗？删除后无法恢复。`}
              </p>
              <div>
                <button type="button" className="secondary-button" disabled={deleting} onClick={() => setConfirmDelete(false)}>取消</button>
                <button type="button" className="danger-button" disabled={deleting} onClick={() => { void handleDelete(); }}>
                  {deleting ? <LoaderCircle size={13} className="spin" /> : <Trash2 size={13} />}确认删除
                </button>
              </div>
            </div>
          )}

          {selectedConv && (
            <div className="theater-ai-meta-bar">
              <span>只读回看 · {selectedConv.turnCount} 轮问答{selectedConv.updatedAt ? ' · 更新于 ' + formatShortTime(selectedConv.updatedAt) : ''}</span>
              {selectedConv.generating && (
                <span className="ai-turn-badge streaming"><LoaderCircle size={11} className="spin" />伴侣生成中…</span>
              )}
            </div>
          )}

          {loadingTurns ? (
            <div className="dialog-empty" role="status">
              <LoaderCircle size={18} className="spin" />
              <p>正在加载问答内容…</p>
            </div>
          ) : turns.length === 0 ? (
            <p className="record-empty">这组对话还没有提问记录。</p>
          ) : (
            <div className="ai-turns theater-ai-turns">
              {selectedConv?.hasSummary && (
                <div className="ai-summary-notice">
                  <History size={12} />
                  <span>此对话已自动整理较早对话摘要，下方展示完整原始历史。</span>
                </div>
              )}
              {turns.map(turn => (
                <article key={turn.id} className={`ai-turn status-${turn.status}`} data-turn-id={turn.id}>
                  <div className="ai-turn-user">
                    <span className="ai-turn-role">你</span>
                    <div className="ai-turn-user-body">
                      <div className="ai-turn-question">{turn.question}</div>
                      {turn.attachments && turn.attachments.length > 0 && (
                        <div className="ai-turn-attachments" aria-label={`附带 ${turn.attachments.length} 张游戏截图`}>
                          {turn.attachments.map((att, idx) => (
                            <button
                              key={att.id}
                              type="button"
                              className="ai-turn-thumb"
                              title={`查看截图 ${idx + 1} (${att.width}×${att.height})`}
                              onClick={() => setLightbox({ url: att.url, width: att.width, height: att.height })}
                            >
                              <img src={att.url} alt={`游戏截图 ${idx + 1}`} />
                            </button>
                          ))}
                        </div>
                      )}
                    </div>
                  </div>
                  <div className="ai-turn-assistant">
                    <header className="ai-turn-meta">
                      <span className="ai-turn-model" title={turn.modelName || turn.model}>
                        {providerLabel(turn.provider)} · {turn.model}
                      </span>
                      {turn.status === 'streaming' && <span className="ai-turn-badge streaming"><LoaderCircle size={11} className="spin" />生成中</span>}
                      {turn.status === 'interrupted' && <span className="ai-turn-badge interrupted">已中断</span>}
                      {turn.status === 'failed' && <span className="ai-turn-badge failed">未完成</span>}
                      {turn.skippedHistoryImages && (
                        <span className="ai-turn-badge history-images-skipped" title="当时使用的纯文本模型仅读取历史文字，未回看旧截图">
                          <ImageOff size={10} />未回看旧截图
                        </span>
                      )}
                      {turn.status === 'completed' && turn.sources.length === 0 && (
                        <span className="ai-turn-badge local-only" title="本轮未触发外部联网，基于当时游戏记录与模型知识回答">未联网</span>
                      )}
                    </header>

                    {turn.skippedHistoryImages && (
                      <p className="ai-history-skip-note">
                        <ImageOff size={11} />本轮使用纯文本模型，仅读取历史文字，未回看旧截图。
                      </p>
                    )}

                    {turn.reasoning && (
                      <details className="ai-reasoning">
                        <summary><ChevronDown size={12} />思考过程</summary>
                        <pre className="ai-reasoning-text">{turn.reasoning}</pre>
                      </details>
                    )}

                    {turn.answer && (
                      <SafeMarkdown
                        content={turn.answer}
                        sources={turn.sources}
                        onOpenVerifiedLink={url => { void copyUrl(url); }}
                      />
                    )}

                    {turn.sources.length > 0 && (
                      <div className="ai-sources" aria-label="来源引用">
                        <span className="ai-sources-label"><Globe size={11} />来源 ({turn.sources.length}) · 点击复制链接</span>
                        <div className="ai-sources-list">
                          {turn.sources.map((source, idx) => {
                            const isCopied = copiedUrl === source.url;
                            return (
                              <button
                                key={source.url + '-' + idx}
                                type="button"
                                className={'ai-source-chip' + (isCopied ? ' copied' : '')}
                                title={source.url}
                                onClick={() => { void copyUrl(source.url); }}
                              >
                                {isCopied ? <Check size={11} /> : <Copy size={11} />}
                                <span>{isCopied ? '已复制链接' : (source.title || source.url)}</span>
                              </button>
                            );
                          })}
                        </div>
                      </div>
                    )}

                    {(turn.status === 'failed' || turn.status === 'interrupted') && turn.errorMessage && (
                      <p className="theater-ai-turn-note"><CircleAlert size={13} />{turn.errorMessage}</p>
                    )}
                  </div>
                </article>
              ))}
            </div>
          )}
        </>
      )}
      {lightbox && (
        <div
          className="ai-lightbox-modal is-main-window"
          role="dialog"
          aria-modal="true"
          aria-label="查看大图"
          onClick={() => setLightbox(null)}
        >
          <div className="ai-lightbox-card" onClick={event => event.stopPropagation()}>
            <header className="ai-lightbox-head">
              <span>{lightbox.width} × {lightbox.height}</span>
              <button type="button" className="icon-button" aria-label="关闭大图" onClick={() => setLightbox(null)}>
                <X size={14} />
              </button>
            </header>
            <div className="ai-lightbox-body">
              <img src={lightbox.url} alt="游戏截图大图" />
            </div>
          </div>
        </div>
      )}
    </section>
  );
}
