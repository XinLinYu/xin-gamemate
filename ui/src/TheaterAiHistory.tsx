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
} from 'lucide-react';
import { callHost } from './host';
import type { AiConversation, AiTurn } from './host';
import { SafeMarkdown } from './SafeMarkdown';
import { ImageLightbox, providerLabel } from './UiPrimitives';

const errorText = (reason: unknown) => reason instanceof Error ? reason.message : '操作未能完成，请重试。';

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
      if (!nextId) {
        setTurns([]);
        return;
      }
      await loadTurns(nextId);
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
      if (!nextId) {
        setTurns([]);
        return;
      }
      await loadTurns(nextId, true);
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
        <p>正在加载 AI 对话…</p>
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
          <Sparkles size={20} />
          <h3>暂无 AI 对话</h3>
          <p>游戏内在伴侣「AI」页发起的提问与来源引用会同步至此。</p>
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
                <Trash2 size={13} />删除对话
              </button>
            )}
          </div>

          {selectedConv && confirmDelete && (
            <div className="theater-ai-delete-confirm" role="alertdialog" aria-label="确认删除对话">
              <p>
                {selectedConv.generating
                  ? `「${selectedConv.title}」正在生成回答，删除将立即中断并移除记录。`
                  : `删除对话「${selectedConv.title}」？删除后无法恢复。`}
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
              <span>{selectedConv.turnCount} 轮问答{selectedConv.updatedAt ? ' · 更新于 ' + formatShortTime(selectedConv.updatedAt) : ''}</span>
              {selectedConv.generating && (
                <span className="ai-turn-badge streaming"><LoaderCircle size={11} className="spin" />生成中…</span>
              )}
            </div>
          )}

          {loadingTurns ? (
            <div className="dialog-empty" role="status">
              <LoaderCircle size={18} className="spin" />
              <p>正在加载问答…</p>
            </div>
          ) : turns.length === 0 ? (
            <p className="record-empty">暂无提问记录</p>
          ) : (
            <div className="ai-turns theater-ai-turns">
              {selectedConv?.hasSummary && (
                <div className="ai-summary-notice">
                  <History size={12} />
                  <span>较早轮次已生成对话摘要，下方展示完整原文。</span>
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
                        <span className="ai-turn-badge local-only" title="本轮未触发外部联网，基于游戏记录与模型知识回答">未联网</span>
                      )}
                    </header>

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
                        <span className="ai-sources-label"><Globe size={11} />来源 ({turn.sources.length})</span>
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
      {lightbox && <ImageLightbox image={lightbox} mainWindow onClose={() => setLightbox(null)} />}
    </section>
  );
}
